"""Capture combined UAV-2 KPI, peripherals, limit, RAM, and 4-mode (SW_C/SW_ASM/HW_C/HW_ASM) data."""

import argparse
import csv
import os
import statistics
import sys
import threading
import time
from datetime import datetime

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
from run_full_profile import LIMIT_COLUMNS, PERIPH_COLUMNS, RAM_COLUMNS, uav_reader_thread, write_csv

MODE_RAW_COLS = [
    "mode",
    "payload_len",
    "frame_len",
    "enc_us",
    "dec_us",
    "rtt_ms",
    "rssi_dbm",
    "echo_ok",
    "uav_result",
]

MODE_SUMMARY_COLS = [
    "mode",
    "payload_len",
    "frame_len",
    "sent",
    "recv_ok",
    "loss_pct",
    "enc_mean_us",
    "dec_mean_us",
    "rtt_mean_ms",
    "rtt_p95_ms",
    "rssi_mean_dbm",
]

MICRO_COLS = ["node", "mode", "payload_len", "enc_us", "dec_us", "crc_us"]


def main():
    parser = argparse.ArgumentParser(description="Chay do tong hop KPI + ngoai vi + 4 che do SW/HW & C/ASM.")
    parser.add_argument("--dist", default="60", help="Khoang cach (m)")
    parser.add_argument("--env", default="LOS", help="Moi truong (LOS/NLOS)")
    parser.add_argument("--port", default="COM5", help="Cong COM Ground Station")
    parser.add_argument("--uav-port", default="", help="Cong COM UAV (bo trong neu dung pin roi)")
    parser.add_argument("--note", default="combined_4modes", help="Ghi chu")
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
        print(f"[0/5] Mo cong UAV ({args.uav_port})...")
        t_uav = threading.Thread(
            target=uav_reader_thread,
            args=(args.uav_port, stop_uav, uav_lines, uav_ready),
            daemon=True,
        )
        t_uav.start()
        uav_ready.wait(timeout=6.0)

    print(f"[1/5] Reset {args.port} va chay test tong hop tai {args.dist} m ({args.env})...")
    reset_gs(args.port)
    ser = open_port_with_retry(args.port, timeout_s=10.0)

    lines = []
    init_info = None
    raw_dicts = []
    parsed = []
    periph_rows = []
    limit_rows = []
    ram_rows = []
    mode_rows = []
    micro_rows = []
    selftest_status = {}
    done = False
    t_read = time.time()

    try:
        while time.time() - t_read < 150.0:
            if not lines and (time.time() - t_read) > 12.0:
                print(f"ERROR: Khong nhan duoc du lieu tu {args.port} sau 12s.")
                sys.exit(1)
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            lines.append(line)
            if line.startswith("PROGRESS,"):
                print("     ", line.replace("PROGRESS,", ""))
            elif line.startswith("BENCH_SELFTEST,"):
                p = line.split(",")
                if len(p) >= 3:
                    selftest_status[p[1]] = p[2]
                    print(f"      Self-test {p[1]}: {p[2]}")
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
            elif line.startswith("MODE_ROW,"):
                p = line.split(",")
                if len(p) >= 10:
                    mode_rows.append({
                        "mode": p[1],
                        "payload_len": int(p[2]),
                        "frame_len": int(p[3]),
                        "enc_us": int(p[4]),
                        "dec_us": int(p[5]),
                        "rtt_ms": float(p[6]),
                        "rssi_dbm": int(p[7]),
                        "echo_ok": int(p[8]),
                        "uav_result": p[9],
                    })
            elif line.startswith("MICRO_BENCH,"):
                p = line.split(",")
                if len(p) >= 7:
                    micro_rows.append({
                        "node": p[1],
                        "mode": p[2],
                        "payload_len": int(p[3]),
                        "enc_us": float(p[4]),
                        "dec_us": float(p[5]),
                        "crc_us": float(p[6]),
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

    mode_summary = []
    for mname in ["SW_C", "SW_ASM", "HW_C", "HW_ASM"]:
        for plen in [16, 32, 64, 128, 221]:
            g = [r for r in mode_rows if r["mode"] == mname and r["payload_len"] == plen]
            if not g:
                continue
            ok = [r for r in g if r["echo_ok"] == 1 and r["uav_result"] == "OK"]
            rssis = [r["rssi_dbm"] for r in ok if r["rssi_dbm"] != 0]
            mode_summary.append({
                "mode": mname,
                "payload_len": plen,
                "frame_len": g[0]["frame_len"],
                "sent": len(g),
                "recv_ok": len(ok),
                "loss_pct": f"{100.0 * (len(g) - len(ok)) / len(g):.1f}",
                "enc_mean_us": f"{statistics.mean(r['enc_us'] for r in g):.1f}",
                "dec_mean_us": f"{statistics.mean(r['dec_us'] for r in ok):.1f}" if ok else "",
                "rtt_mean_ms": f"{statistics.mean(r['rtt_ms'] for r in ok):.3f}" if ok else "",
                "rtt_p95_ms": f"{percentile([r['rtt_ms'] for r in ok], 95):.3f}" if ok else "",
                "rssi_mean_dbm": f"{statistics.mean(rssis):.1f}" if rssis else "",
            })

    modes_raw_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_modes_raw.csv")
    modes_sum_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_modes_summary.csv")
    micro_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_micro.csv")
    periph_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_periph.csv")
    limit_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_limit.csv")
    ram_csv = os.path.join(DOCS_DIR, f"uav2_combined_{tag}_ram.csv")

    append_csv_rows(RAW_CSV, RAW_COLUMNS, raw_dicts)
    append_csv_rows(SUMMARY_CSV, SUMMARY_COLUMNS, summary_rows)
    write_csv(modes_raw_csv, MODE_RAW_COLS, mode_rows)
    write_csv(modes_sum_csv, MODE_SUMMARY_COLS, mode_summary)
    write_csv(micro_csv, MICRO_COLS, micro_rows)
    write_csv(periph_csv, PERIPH_COLUMNS, periph_rows)
    write_csv(limit_csv, LIMIT_COLUMNS, limit_rows)
    write_csv(ram_csv, RAM_COLUMNS, ram_rows)

    print(f"\n[2/5] KPI KHOANG CACH {args.dist}m ({args.env}) (DONE={done}):")
    for s in summary_rows:
        print(
            f"  {s['payload_scope']:<5}: {s['recv_ok']}/{s['sent']} (loss {s['loss_pct']}%) | "
            f"rtt_mean={s['rtt_mean_ms'] or 'N/A'}ms p95={s['rtt_p95_ms'] or 'N/A'}ms"
        )

    print("\n[3/5] KET QUA 4 CHE DO QUA SONG (SW_C / SW_ASM / HW_C / HW_ASM):")
    print(f"{'Mode':<7} {'L(B)':>4} {'OK/S':>6} {'Enc(us)':>8} {'Dec(us)':>8} {'RTT(ms)':>8} {'RSSI':>6}")
    for r in mode_summary:
        print(
            f"{r['mode']:<7} {r['payload_len']:>4} {r['recv_ok']}/{r['sent']:<3} "
            f"{r['enc_mean_us']:>8} {r['dec_mean_us'] or 'N/A':>8} "
            f"{r['rtt_mean_ms'] or 'N/A':>8} {r['rssi_mean_dbm'] or 'N/A':>6}"
        )

    print("\n[4/5] MICROBENCH CPU (GS ESP32-S3, 50 iters):")
    for r in micro_rows:
        print(f"  {r['mode']:<7} L={r['payload_len']:>3}B: enc={r['enc_us']:>7.2f}us dec={r['dec_us']:>7.2f}us crc={r['crc_us']:>6.2f}us")

    print("\n[5/5] RAM & INIT:")
    if init_info:
        print(f"  Init (us): NVS={init_info['nvs_init_us']}, WiFi={init_info['wifi_espnow_init_us']}, LED={init_info['led_rmt_init_us']}, Crypto={init_info['crypto_init_us']}")
    for r in ram_rows:
        print(f"  {r['node']:<3} {r['stage']:<18}: free={r['free_heap_b']}B min={r['min_free_heap_b']}B stack_hwm={r['stack_hwm_b']}B")


if __name__ == "__main__":
    main()
