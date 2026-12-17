"""Measure UAV-2 Ground Station metrics over COM5 at a given distance and append CSV logs."""

import argparse
import csv
import math
import os
import statistics
import subprocess
import sys
import time
from datetime import datetime
import serial

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS_DIR = os.path.join(PROJECT_ROOT, "docs")
RAW_CSV = os.path.join(DOCS_DIR, "uav2_distance_raw.csv")
SUMMARY_CSV = os.path.join(DOCS_DIR, "uav2_distance_summary.csv")

BAUD = 115200

RAW_COLUMNS = [
    "run_id",
    "timestamp",
    "distance_m",
    "env",
    "note",
    "pkt_idx",
    "test_name",
    "case_type",
    "sof_hex",
    "session_id",
    "seq_id",
    "payload_len",
    "cipher_hex",
    "tag_hex",
    "crc16_hex",
    "frame_len",
    "overhead_b",
    "enc_us",
    "dec_us",
    "rtt_ms",
    "expected",
    "uav_result",
    "pass",
    "echo_ok",
]

SUMMARY_COLUMNS = [
    "run_id",
    "timestamp",
    "distance_m",
    "env",
    "note",
    "payload_scope",
    "sent",
    "recv_ok",
    "loss_pct",
    "enc_mean_us",
    "dec_mean_us",
    "rtt_mean_ms",
    "rtt_p50_ms",
    "rtt_p95_ms",
    "rtt_max_ms",
    "jitter_std_ms",
    "replay_pass",
    "replay_lost",
    "crc_pass",
    "crc_lost",
    "auth_pass",
    "auth_lost",
]


def percentile(values, p):
    """Return linear-interpolated percentile p (0..100) for a non-empty sequence."""
    if not values:
        return 0.0
    s = sorted(values)
    k = (len(s) - 1) * (p / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return float(s[int(k)])
    return float(s[f] * (c - k) + s[c] * (k - f))


def reset_gs(port):
    """Trigger an RTC watchdog reset on ESP32-S3 USB-Serial/JTAG."""
    subprocess.run(
        [
            sys.executable,
            "-m",
            "esptool",
            "--chip",
            "esp32s3",
            "-p",
            port,
            "--before",
            "default_reset",
            "--after",
            "watchdog_reset",
            "read_mac",
        ],
        capture_output=True,
        text=True,
        timeout=30,
    )


def open_port_with_retry(port, timeout_s=10.0):
    """Open serial port with retries while USB-Serial/JTAG re-enumerates."""
    t0 = time.time()
    last_err = None
    while time.time() - t0 < timeout_s:
        try:
            return serial.Serial(port, BAUD, timeout=0.15)
        except Exception as err:
            last_err = err
            time.sleep(0.25)
    raise RuntimeError(f"Khong mo duoc {port}: {last_err}")


def append_csv_rows(path, columns, dicts):
    """Append dict rows to CSV, writing header only when file does not exist or is empty."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    need_header = (not os.path.exists(path)) or (os.path.getsize(path) == 0)
    with open(path, "a", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=columns)
        if need_header:
            writer.writeheader()
        writer.writerows(dicts)


def compute_scope_row(run_id, ts, dist, env, note, scope, group, sec_stats):
    """Build one summary row dict for a VALID_CMD subset."""
    ok_rows = [r for r in group if r["echo_ok"] == 1 and r["uav_result"] == "OK"]
    sent = len(group)
    recv_ok = len(ok_rows)
    loss_pct = (100.0 * (sent - recv_ok) / sent) if sent else 100.0
    rtts = [r["rtt_ms"] for r in ok_rows]
    encs = [r["enc_us"] for r in group]
    decs = [r["dec_us"] for r in ok_rows if r["dec_us"] > 0]

    return {
        "run_id": run_id,
        "timestamp": ts,
        "distance_m": dist,
        "env": env,
        "note": note,
        "payload_scope": scope,
        "sent": sent,
        "recv_ok": recv_ok,
        "loss_pct": f"{loss_pct:.2f}",
        "enc_mean_us": f"{statistics.mean(encs):.1f}" if encs else "",
        "dec_mean_us": f"{statistics.mean(decs):.1f}" if decs else "",
        "rtt_mean_ms": f"{statistics.mean(rtts):.3f}" if rtts else "",
        "rtt_p50_ms": f"{percentile(rtts, 50):.3f}" if rtts else "",
        "rtt_p95_ms": f"{percentile(rtts, 95):.3f}" if rtts else "",
        "rtt_max_ms": f"{max(rtts):.3f}" if rtts else "",
        "jitter_std_ms": f"{statistics.stdev(rtts):.3f}" if len(rtts) >= 2 else "",
        "replay_pass": sec_stats["REPLAY"][0],
        "replay_lost": sec_stats["REPLAY"][1],
        "crc_pass": sec_stats["CRC_ERROR"][0],
        "crc_lost": sec_stats["CRC_ERROR"][1],
        "auth_pass": sec_stats["AUTH_TAMPER"][0],
        "auth_lost": sec_stats["AUTH_TAMPER"][1],
    }


def main():
    parser = argparse.ArgumentParser(description="Do khoang cach UAV-2 qua COM5 va luu CSV.")
    parser.add_argument("--dist", required=True, help="Khoang cach (vd: 5, 10, 20)")
    parser.add_argument("--env", default="LOS", help="Moi truong (vd: LOS, NLOS)")
    parser.add_argument("--port", default="COM5", help="Cong COM Ground Station")
    parser.add_argument("--note", default="", help="Ghi chu them")
    args = parser.parse_args()

    now = datetime.now()
    run_id = now.strftime("%Y%m%d_%H%M%S")
    ts = now.strftime("%Y-%m-%d %H:%M:%S")

    print(f"[1/3] Reset {args.port} va chay do tai {args.dist} m ({args.env})...")
    reset_gs(args.port)
    ser = open_port_with_retry(args.port, timeout_s=10.0)

    lines = []
    raw_dicts = []
    parsed = []
    done = False
    t_read = time.time()
    try:
        while time.time() - t_read < 50.0:
            if not lines and (time.time() - t_read) > 10.0:
                print("ERROR: Khong nhan duoc du lieu tu COM5 sau 10 giay.")
                sys.exit(1)
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            lines.append(line)
            if line.startswith("PROGRESS,"):
                print("     ", line.replace("PROGRESS,", ""))
            elif line.startswith("CSV_ROW,"):
                p = line.split(",")
                if len(p) >= 20:
                    raw_dicts.append({
                        "run_id": run_id,
                        "timestamp": ts,
                        "distance_m": args.dist,
                        "env": args.env,
                        "note": args.note,
                        "pkt_idx": int(p[1]),
                        "test_name": p[2],
                        "case_type": p[3],
                        "sof_hex": p[4],
                        "session_id": int(p[5]),
                        "seq_id": int(p[6]),
                        "payload_len": int(p[7]),
                        "cipher_hex": p[8],
                        "tag_hex": p[9],
                        "crc16_hex": p[10],
                        "frame_len": int(p[11]),
                        "overhead_b": int(p[12]),
                        "enc_us": int(p[13]),
                        "dec_us": int(p[14]),
                        "rtt_ms": p[15],
                        "expected": p[16],
                        "uav_result": p[17],
                        "pass": int(p[18]),
                        "echo_ok": int(p[19]),
                    })
                    parsed.append({
                        "test_name": p[2],
                        "plen": int(p[7]),
                        "enc_us": int(p[13]),
                        "dec_us": int(p[14]),
                        "rtt_ms": float(p[15]),
                        "uav_result": p[17],
                        "pass": int(p[18]),
                        "echo_ok": int(p[19]),
                    })
            elif "UAV2_TEST_DONE" in line:
                done = True
                break
    finally:
        ser.close()

    if not parsed:
        print("ERROR: Khong thu duoc dong CSV_ROW nao.")
        sys.exit(1)

    sec_stats = {}
    for tname in ["REPLAY", "CRC_ERROR", "AUTH_TAMPER"]:
        g = [r for r in parsed if r["test_name"] == tname]
        sec_stats[tname] = (
            sum(r["pass"] for r in g),
            sum(1 for r in g if r["uav_result"] == "LOST"),
        )

    valid_all = [r for r in parsed if r["test_name"] == "VALID_CMD"]
    summary_rows = []
    for plen in [16, 32, 64, 128]:
        g = [r for r in valid_all if r["plen"] == plen]
        summary_rows.append(
            compute_scope_row(run_id, ts, args.dist, args.env, args.note, f"{plen}B", g, sec_stats)
        )
    summary_rows.append(
        compute_scope_row(run_id, ts, args.dist, args.env, args.note, "ALL", valid_all, sec_stats)
    )

    append_csv_rows(RAW_CSV, RAW_COLUMNS, raw_dicts)
    append_csv_rows(SUMMARY_CSV, SUMMARY_COLUMNS, summary_rows)

    print(f"\n[2/3] Hoan tat (DONE={done}, CSV_ROW={len(parsed)}). Ket qua tai {args.dist}m ({args.env}):")
    print(f"{'Scope':<8} {'OK/Sent':>8} {'Loss':>7} {'Enc(us)':>8} {'Dec(us)':>8} {'RTT_TB':>8} {'RTT_P95':>8} {'Max':>8} {'Jitter':>8}")
    print("-" * 78)
    for s in summary_rows:
        print(
            f"{s['payload_scope']:<8} {s['recv_ok']}/{s['sent']:<5} {s['loss_pct']:>6}% "
            f"{(s['enc_mean_us'] or 'N/A'):>8} {(s['dec_mean_us'] or 'N/A'):>8} "
            f"{(s['rtt_mean_ms'] or 'N/A'):>8} {(s['rtt_p95_ms'] or 'N/A'):>8} "
            f"{(s['rtt_max_ms'] or 'N/A'):>8} {(s['jitter_std_ms'] or 'N/A'):>8}"
        )
    print(
        f"Security: REPLAY={sec_stats['REPLAY'][0]}/100 (LOST={sec_stats['REPLAY'][1]}), "
        f"CRC={sec_stats['CRC_ERROR'][0]}/100 (LOST={sec_stats['CRC_ERROR'][1]}), "
        f"AUTH={sec_stats['AUTH_TAMPER'][0]}/100 (LOST={sec_stats['AUTH_TAMPER'][1]})"
    )
    print(f"[3/3] Da luu vao:\n  - {SUMMARY_CSV}\n  - {RAW_CSV}")


if __name__ == "__main__":
    main()
