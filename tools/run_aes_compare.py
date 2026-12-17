"""Measure HW vs SW AES-128-GCM performance on GS (COM5) and UAV (COM6)."""

import argparse
import csv
import os
import statistics
import sys
import threading
import time

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

from run_distance_test import DOCS_DIR, open_port_with_retry, reset_gs
from run_full_profile import uav_reader_thread, write_csv

RAW_AES_CSV = os.path.join(DOCS_DIR, "uav2_aes_hw_vs_sw_raw.csv")
META_AES_CSV = os.path.join(DOCS_DIR, "uav2_aes_hw_vs_sw_meta.csv")
SUMMARY_AES_CSV = os.path.join(DOCS_DIR, "uav2_aes_hw_vs_sw_summary.csv")

RAW_AES_COLS = [
    "mode",
    "source",
    "payload_len",
    "frame_len",
    "enc_us",
    "dec_us",
    "rtt_ms",
    "echo_ok",
    "uav_result",
]

META_AES_COLS = [
    "mode",
    "node",
    "crypto_init_us",
    "boot_heap_b",
    "after_wifi_heap_b",
    "after_valid_heap_b",
    "min_free_heap_b",
    "stack_hwm_b",
    "static_ram_b",
    "flash_b",
]

SUMMARY_AES_COLS = [
    "payload_len",
    "frame_len",
    "n_hw",
    "n_sw",
    "hw_enc_us",
    "sw_enc_us",
    "enc_speedup_x",
    "hw_dec_us",
    "sw_dec_us",
    "dec_speedup_x",
    "hw_rtt_ms",
    "sw_rtt_ms",
    "rtt_delta_ms",
]


def load_other_mode_rows(path, mode):
    """Read existing CSV rows not belonging to `mode` so HW and SW coexist."""
    if not os.path.isfile(path):
        return []
    with open(path, "r", newline="", encoding="utf-8") as f:
        return [r for r in csv.DictReader(f) if r.get("mode") != mode]


def build_meta_row(mode, node, ram_list, crypto_init_us, static_ram_b, flash_b):
    """Aggregate RAM_STAT snapshots for one node into a single metadata row."""
    by_stage = {r["stage"]: r for r in ram_list if r["node"] == node}
    boot = by_stage.get("BOOT", {})
    after_wifi = by_stage.get("AFTER_WIFI_CRYPTO", {})
    after_valid = by_stage.get("AFTER_VALID", {})
    all_min = [int(r["min_free_heap_b"]) for r in ram_list if r["node"] == node]
    all_hwm = [int(r["stack_hwm_b"]) for r in ram_list if r["node"] == node]
    return {
        "mode": mode,
        "node": node,
        "crypto_init_us": crypto_init_us if node == "GS" else "",
        "boot_heap_b": boot.get("free_heap_b", ""),
        "after_wifi_heap_b": after_wifi.get("free_heap_b", ""),
        "after_valid_heap_b": after_valid.get("free_heap_b", ""),
        "min_free_heap_b": min(all_min) if all_min else "",
        "stack_hwm_b": min(all_hwm) if all_hwm else "",
        "static_ram_b": static_ram_b,
        "flash_b": flash_b,
    }


def write_summary_if_ready(all_raw):
    """Compute HW vs SW comparison summary if both HW and SW measurements exist."""
    hw_rows = [r for r in all_raw if r["mode"] == "HW"]
    sw_rows = [r for r in all_raw if r["mode"] == "SW"]
    if not hw_rows or not sw_rows:
        return False

    targets = [
        (16, "VALID_CMD"),
        (32, "VALID_CMD"),
        (64, "VALID_CMD"),
        (128, "VALID_CMD"),
        (160, "LIMIT"),
        (192, "LIMIT"),
        (221, "LIMIT"),
    ]
    summary = []
    for plen, src in targets:
        hw_g = [r for r in hw_rows if int(r["payload_len"]) == plen and r["source"] == src]
        sw_g = [r for r in sw_rows if int(r["payload_len"]) == plen and r["source"] == src]
        if not hw_g or not sw_g:
            continue
        frame_len = int(hw_g[0]["frame_len"])
        hw_ok = [r for r in hw_g if int(r["echo_ok"]) == 1]
        sw_ok = [r for r in sw_g if int(r["echo_ok"]) == 1]

        hw_enc = statistics.mean(float(r["enc_us"]) for r in hw_g)
        sw_enc = statistics.mean(float(r["enc_us"]) for r in sw_g)
        enc_sp = (sw_enc / hw_enc) if hw_enc > 0 else 0.0

        hw_dec = statistics.mean(float(r["dec_us"]) for r in hw_ok) if hw_ok else 0.0
        sw_dec = statistics.mean(float(r["dec_us"]) for r in sw_ok) if sw_ok else 0.0
        dec_sp = (sw_dec / hw_dec) if hw_dec > 0 else 0.0

        hw_rtt = statistics.mean(float(r["rtt_ms"]) for r in hw_ok) if hw_ok else 0.0
        sw_rtt = statistics.mean(float(r["rtt_ms"]) for r in sw_ok) if sw_ok else 0.0

        summary.append({
            "payload_len": plen,
            "frame_len": frame_len,
            "n_hw": len(hw_ok),
            "n_sw": len(sw_ok),
            "hw_enc_us": f"{hw_enc:.1f}",
            "sw_enc_us": f"{sw_enc:.1f}",
            "enc_speedup_x": f"{enc_sp:.2f}",
            "hw_dec_us": f"{hw_dec:.1f}",
            "sw_dec_us": f"{sw_dec:.1f}",
            "dec_speedup_x": f"{dec_sp:.2f}",
            "hw_rtt_ms": f"{hw_rtt:.3f}",
            "sw_rtt_ms": f"{sw_rtt:.3f}",
            "rtt_delta_ms": f"{(sw_rtt - hw_rtt):.3f}",
        })

    write_csv(SUMMARY_AES_CSV, SUMMARY_AES_COLS, summary)
    print(f"\n=== SUMMARY HW vs SW AES ({SUMMARY_AES_CSV}) ===")
    print(f"{'L(B)':>5} {'Frm':>4} {'HW_Enc':>8} {'SW_Enc':>8} {'Spd_E':>6} {'HW_Dec':>8} {'SW_Dec':>8} {'Spd_D':>6} {'HW_RTT':>8} {'SW_RTT':>8}")
    for s in summary:
        print(
            f"{s['payload_len']:>5} {s['frame_len']:>4} "
            f"{s['hw_enc_us']:>8} {s['sw_enc_us']:>8} {s['enc_speedup_x']:>5}x "
            f"{s['hw_dec_us']:>8} {s['sw_dec_us']:>8} {s['dec_speedup_x']:>5}x "
            f"{s['hw_rtt_ms']:>8} {s['sw_rtt_ms']:>8}"
        )
    return True


def main():
    parser = argparse.ArgumentParser(description="Do so sanh HW AES vs SW AES.")
    parser.add_argument("--mode", required=True, choices=["HW", "SW"])
    parser.add_argument("--port", default="COM5")
    parser.add_argument("--uav-port", default="COM6")
    parser.add_argument("--gs-static-ram", type=int, default=0)
    parser.add_argument("--gs-flash", type=int, default=0)
    parser.add_argument("--uav-static-ram", type=int, default=0)
    parser.add_argument("--uav-flash", type=int, default=0)
    args = parser.parse_args()

    uav_lines = []
    stop_uav = threading.Event()
    uav_ready = threading.Event()
    t_uav = None
    if args.uav_port:
        print(f"[1/3] Khoi dong UAV ({args.uav_port}) cho che do {args.mode} AES...")
        t_uav = threading.Thread(
            target=uav_reader_thread,
            args=(args.uav_port, stop_uav, uav_lines, uav_ready),
            daemon=True,
        )
        t_uav.start()
        uav_ready.wait(timeout=6.0)

    print(f"[2/3] Reset GS ({args.port}) va thu thap du lieu {args.mode} AES...")
    reset_gs(args.port)
    ser = open_port_with_retry(args.port, timeout_s=10.0)

    lines = []
    raw_rows = []
    ram_rows = []
    crypto_init_us = 0
    done = False
    t_read = time.time()

    try:
        while time.time() - t_read < 90.0:
            if not lines and (time.time() - t_read) > 10.0:
                print(f"ERROR: Khong nhan duoc du lieu tu {args.port} sau 10s.")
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
                if len(p) >= 6:
                    crypto_init_us = int(p[5])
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
            elif line.startswith("CSV_ROW,"):
                p = line.split(",")
                if len(p) >= 20 and p[2] == "VALID_CMD":
                    raw_rows.append({
                        "mode": args.mode,
                        "source": "VALID_CMD",
                        "payload_len": int(p[7]),
                        "frame_len": int(p[11]),
                        "enc_us": int(p[13]),
                        "dec_us": int(p[14]),
                        "rtt_ms": float(p[15]),
                        "echo_ok": int(p[19]),
                        "uav_result": p[17],
                    })
            elif line.startswith("LIMIT_ROW,"):
                p = line.split(",")
                if len(p) >= 10:
                    plen = int(p[1])
                    if plen in (160, 192, 221):
                        raw_rows.append({
                            "mode": args.mode,
                            "source": "LIMIT",
                            "payload_len": plen,
                            "frame_len": int(p[2]),
                            "enc_us": int(p[7]),
                            "dec_us": int(p[8]),
                            "rtt_ms": float(p[9]),
                            "echo_ok": int(p[5]),
                            "uav_result": p[6],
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

    if not done or not raw_rows:
        print(f"ERROR: Thieu du lieu cho {args.mode} (done={done}, rows={len(raw_rows)}).")
        sys.exit(1)

    meta_new = [
        build_meta_row("SW" if args.mode == "SW" else "HW", "GS", ram_rows, crypto_init_us, args.gs_static_ram, args.gs_flash),
        build_meta_row("SW" if args.mode == "SW" else "HW", "UAV", ram_rows, 0, args.uav_static_ram, args.uav_flash),
    ]

    all_raw = load_other_mode_rows(RAW_AES_CSV, args.mode) + raw_rows
    all_meta = load_other_mode_rows(META_AES_CSV, args.mode) + meta_new
    write_csv(RAW_AES_CSV, RAW_AES_COLS, all_raw)
    write_csv(META_AES_CSV, META_AES_COLS, all_meta)

    print(f"\n[3/3] Da luu {len(raw_rows)} mau ({args.mode} AES). crypto_init_us={crypto_init_us}")
    for m in meta_new:
        print(f"  {m['node']:<3} stack_hwm={m['stack_hwm_b']}B min_heap={m['min_free_heap_b']}B static_ram={m['static_ram_b']}B flash={m['flash_b']}B")
    for plen in [16, 32, 64, 128, 160, 192, 221]:
        src = "VALID_CMD" if plen <= 128 else "LIMIT"
        g = [r for r in raw_rows if r["payload_len"] == plen and r["source"] == src]
        ok = [r for r in g if r["echo_ok"] == 1]
        enc_m = statistics.mean(r["enc_us"] for r in g) if g else 0.0
        dec_m = statistics.mean(r["dec_us"] for r in ok) if ok else 0.0
        rtt_m = statistics.mean(r["rtt_ms"] for r in ok) if ok else 0.0
        print(f"  L={plen:>3}B: ok={len(ok)}/{len(g)} enc={enc_m:.1f}us dec={dec_m:.1f}us rtt={rtt_m:.3f}ms")

    write_summary_if_ready(all_raw)


if __name__ == "__main__":
    main()
