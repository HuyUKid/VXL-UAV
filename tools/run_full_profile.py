"""Run full UAV-2 profiling (KPI, peripheral timings, RSSI, packet limit, RAM) and save CSVs."""

import argparse
import csv
import os
import statistics
import sys
import threading
import time
from datetime import datetime
import serial

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

from run_distance_test import (
    DOCS_DIR,
    RAW_COLUMNS,
    RAW_CSV,
    SUMMARY_COLUMNS,
    SUMMARY_CSV,
    append_csv_rows,
    compute_scope_row,
    open_port_with_retry,
    percentile,
    reset_gs,
)

PERIPH_COLUMNS = [
    "pkt_idx",
    "test_name",
    "payload_len",
    "payload_us",
    "enc_us",
    "tx_call_us",
    "tx_cb_us",
    "echo_wait_us",
    "dec_us",
    "led_rmt_us",
    "serial_us",
    "rssi_dbm",
    "echo_ok",
]

LIMIT_COLUMNS = [
    "payload_len",
    "frame_len",
    "proto_err",
    "espnow_err",
    "echo_ok",
    "uav_result",
    "enc_us",
    "dec_us",
    "rtt_ms",
]

RAM_COLUMNS = [
    "node",
    "stage",
    "free_heap_b",
    "min_free_heap_b",
    "largest_block_b",
    "stack_hwm_b",
]


def uav_reader_thread(uav_port, stop_evt, uav_lines, ready_evt):
    """Read optional UAV serial port (when plugged into PC) for RAM_STAT."""
    ser = serial.Serial(uav_port, 115200, timeout=0.1)
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.12)
    ser.setRTS(False)
    time.sleep(0.05)
    try:
        while not stop_evt.is_set():
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            uav_lines.append(line)
            if "CSV_UAV_HEADER" in line:
                ready_evt.set()
    finally:
        ser.close()


def write_csv(path, columns, rows):
    """Write rows with header to a standalone CSV file."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=columns)
        w.writeheader()
        w.writerows(rows)


def main():
    parser = argparse.ArgumentParser(description="Chay do day du KPI, ngoai vi, RSSI, limit, RAM.")
    parser.add_argument("--dist", default="20", help="Khoang cach (m)")
    parser.add_argument("--env", default="LOS", help="Moi truong (LOS/NLOS)")
    parser.add_argument("--port", default="COM5", help="Cong COM Ground Station")
    parser.add_argument("--uav-port", default="", help="Cong COM UAV (bo trong neu UAV dung pin roi)")
    parser.add_argument("--note", default="full_profile", help="Ghi chu")
    args = parser.parse_args()

    now = datetime.now()
    run_id = now.strftime("%Y%m%d_%H%M%S")
    ts = now.strftime("%Y-%m-%d %H:%M:%S")
    tag = f"{args.dist}m_{args.env}".replace(" ", "_")

    uav_lines = []
    stop_uav = threading.Event()
    uav_ready = threading.Event()
    t_uav = None
    if args.uav_port:
        print(f"[0/4] Mo cong UAV ({args.uav_port})...")
        t_uav = threading.Thread(
            target=uav_reader_thread,
            args=(args.uav_port, stop_uav, uav_lines, uav_ready),
            daemon=True,
        )
        t_uav.start()
        uav_ready.wait(timeout=6.0)

    print(f"[1/4] Reset {args.port} va chay do day du tai {args.dist} m ({args.env})...")
    reset_gs(args.port)
    ser = open_port_with_retry(args.port, timeout_s=10.0)

    lines = []
    init_info = None
    raw_dicts = []
    parsed = []
    periph_rows = []
    limit_rows = []
    ram_rows = []
    done = False
    t_read = time.time()

    try:
        while time.time() - t_read < 85.0:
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
            elif line.startswith("PERIPH_INIT,"):
                p = line.split(",")
                if len(p) >= 7:
                    init_info = {
                        "nvs_init_us": int(p[2]),
                        "wifi_espnow_init_us": int(p[3]),
                        "led_rmt_init_us": int(p[4]),
                        "crypto_init_us": int(p[5]),
                        "nvs_rw_us": int(p[6]),
                    }
            elif line.startswith("RAM_STAT,"):
                p = line.split(",")
                if len(p) >= 7:
                    ram_rows.append({
                        "node": p[1],
                        "stage": p[2],
                        "free_heap_b": int(p[3]),
                        "min_free_heap_b": int(p[4]),
                        "largest_block_b": int(p[5]),
                        "stack_hwm_b": int(p[6]),
                    })
            elif line.startswith("PERIPH_ROW,"):
                p = line.split(",")
                if len(p) >= 14:
                    periph_rows.append({
                        "pkt_idx": int(p[1]),
                        "test_name": p[2],
                        "payload_len": int(p[3]),
                        "payload_us": int(p[4]),
                        "enc_us": int(p[5]),
                        "tx_call_us": int(p[6]),
                        "tx_cb_us": int(p[7]),
                        "echo_wait_us": int(p[8]),
                        "dec_us": int(p[9]),
                        "led_rmt_us": int(p[10]),
                        "serial_us": int(p[11]),
                        "rssi_dbm": int(p[12]),
                        "echo_ok": int(p[13]),
                    })
            elif line.startswith("LIMIT_ROW,"):
                p = line.split(",")
                if len(p) >= 10:
                    limit_rows.append({
                        "payload_len": int(p[1]),
                        "frame_len": int(p[2]),
                        "proto_err": p[3],
                        "espnow_err": p[4],
                        "echo_ok": int(p[5]),
                        "uav_result": p[6],
                        "enc_us": int(p[7]),
                        "dec_us": int(p[8]),
                        "rtt_ms": float(p[9]),
                    })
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

    if t_uav is not None:
        time.sleep(1.0)
        stop_uav.set()
        t_uav.join(timeout=3.0)
        for line in uav_lines:
            if line.startswith("RAM_STAT,"):
                p = line.split(",")
                if len(p) >= 7:
                    ram_rows.append({
                        "node": p[1],
                        "stage": p[2],
                        "free_heap_b": int(p[3]),
                        "min_free_heap_b": int(p[4]),
                        "largest_block_b": int(p[5]),
                        "stack_hwm_b": int(p[6]),
                    })

    if not parsed:
        print("ERROR: Khong thu duoc CSV_ROW nao.")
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
        summary_rows.append(
            compute_scope_row(
                run_id, ts, args.dist, args.env, args.note, f"{plen}B",
                [r for r in valid_all if r["plen"] == plen], sec_stats,
            )
        )
    summary_rows.append(
        compute_scope_row(run_id, ts, args.dist, args.env, args.note, "ALL", valid_all, sec_stats)
    )

    periph_csv = os.path.join(DOCS_DIR, f"uav2_profile_{tag}_periph.csv")
    limit_csv = os.path.join(DOCS_DIR, f"uav2_profile_{tag}_limit.csv")
    ram_csv = os.path.join(DOCS_DIR, f"uav2_profile_{tag}_ram.csv")

    append_csv_rows(RAW_CSV, RAW_COLUMNS, raw_dicts)
    append_csv_rows(SUMMARY_CSV, SUMMARY_COLUMNS, summary_rows)
    write_csv(periph_csv, PERIPH_COLUMNS, periph_rows)
    write_csv(limit_csv, LIMIT_COLUMNS, limit_rows)
    write_csv(ram_csv, RAM_COLUMNS, ram_rows)

    print(f"\n[2/4] KPI KHOANG CACH {args.dist}m ({args.env}) (DONE={done}, CSV_ROW={len(parsed)}):")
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

    print("\n[3/4] THOI GIAN NGOAI VI & RSSI:")
    if init_info:
        print(
            f"  Init (us): NVS={init_info['nvs_init_us']}, WiFi+ESPNOW={init_info['wifi_espnow_init_us']}, "
            f"RMT_LED={init_info['led_rmt_init_us']}, AES_CTX={init_info['crypto_init_us']}, NVS_RW={init_info['nvs_rw_us']}"
        )
    ok_periph = [r for r in periph_rows if r["echo_ok"] == 1]
    for col in ["payload_us", "enc_us", "tx_call_us", "tx_cb_us", "echo_wait_us", "dec_us", "led_rmt_us", "serial_us"]:
        src = [r[col] for r in periph_rows] if col in ("payload_us", "enc_us", "tx_call_us", "tx_cb_us", "led_rmt_us", "serial_us") else [r[col] for r in ok_periph]
        if col == "payload_us":
            src = [r[col] for r in periph_rows if r["test_name"] == "VALID_CMD"]
        if src:
            print(f"  {col:<14}: mean={statistics.mean(src):>7.1f} us | p95={percentile(src, 95):>7.1f} us | max={max(src):>6} us")
    rssis = [r["rssi_dbm"] for r in ok_periph if r["rssi_dbm"] != 0]
    if rssis:
        print(f"  rssi_dbm      : mean={statistics.mean(rssis):>7.1f} dBm | min={min(rssis)} dBm | max={max(rssis)} dBm (n={len(rssis)})")

    print("\n[4/4] LIMIT & RAM:")
    for sz in sorted(set(r["payload_len"] for r in limit_rows)):
        g = [r for r in limit_rows if r["payload_len"] == sz]
        ok = [r for r in g if r["echo_ok"] == 1 and r["uav_result"] == "OK"]
        if ok:
            print(f"  L={sz:>3}B (frame={g[0]['frame_len']:>3}B): {len(ok)}/{len(g)} OK | rtt={statistics.mean(r['rtt_ms'] for r in ok):.2f}ms")
        else:
            print(f"  L={sz:>3}B (frame={g[0]['frame_len']:>3}B): 0/{len(g)} FAIL ({g[0]['proto_err']} / {g[0]['uav_result']})")
    for r in ram_rows:
        print(f"  RAM {r['node']:<3} {r['stage']:<18}: free={r['free_heap_b']} B, min={r['min_free_heap_b']} B, largest={r['largest_block_b']} B, stack_hwm={r['stack_hwm_b']} B")

    print(f"\nSaved files:\n  - {SUMMARY_CSV}\n  - {RAW_CSV}\n  - {periph_csv}\n  - {limit_csv}\n  - {ram_csv}")


if __name__ == "__main__":
    main()
