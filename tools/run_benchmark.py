import argparse
import csv
import math
import os
import shutil
import statistics
import subprocess
import sys
import threading
import time
import serial
from serial.tools import list_ports

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS_DIR = os.path.join(PROJECT_ROOT, "docs")
CSV_PATH = os.path.join(DOCS_DIR, "uav2_benchmark.csv")
PLOT_SCRIPT = os.path.join(PROJECT_ROOT, "tools", "plot_benchmark.py")

BAUD = 115200
ESPTOOL_PY = r"C:\Espressif\frameworks\esp-idf-v5.4.5\components\esptool_py\esptool\esptool.py"

CSV_COLUMNS = [
    "mode",        # RAW_BASELINE or UAV2_SECURE
    "rate_hz",     # Target command rate: 5, 10, 20 Hz
    "payload_len", # Application payload size: 16, 32, 64, 128 B
    "frame_len",   # Total wire frame length: L (Raw) or 29+L (Secure)
    "overhead_b",  # Protocol byte overhead: 0 (Raw) or 29 (Secure)
    "seq_id",      # Packet sequence number
    "cmd_ok",      # 1 if UAV received & accepted command, 0 if lost (GS->UAV)
    "echo_ok",     # 1 if GS received 14B RTT echo within 40 ms, 0 if timeout
    "enc_us",      # GS encrypt + pack time (us)
    "dec_us",      # UAV unpack + auth + decrypt time (us)
    "rtt_ms",      # Measured round-trip latency (ms), empty if echo_ok=0
    "rssi_dbm",    # RF signal strength at UAV (dBm)
]


def percentile(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    k = (len(s) - 1) * (p / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return float(s[int(k)])
    return float(s[f] * (c - k) + s[c] * (k - f))


def auto_detect_ports():
    gs_port = None
    uav_port = None
    for p in list_ports.comports():
        vid = p.vid
        desc = (p.description or "").lower()
        hwid = (p.hwid or "").lower()
        if vid == 0x303A or "303a" in hwid:
            gs_port = p.device
        elif vid == 0x10C4 or "cp210" in desc or "10c4" in hwid:
            uav_port = p.device
    return gs_port or "COM8", uav_port or "COM5"


def read_uav_thread(uav_port, stop_evt, uav_lines, ready_evt):
    ser = serial.Serial(uav_port, BAUD, timeout=0.1)
    # Clean hardware reset for CP210x ESP32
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


def reset_gs_esptool(gs_port):
    if os.path.exists(ESPTOOL_PY):
        cmd = [
            sys.executable, ESPTOOL_PY,
            "--chip", "esp32s3",
            "-p", gs_port,
            "--before", "default_reset",
            "--after", "hard_reset",
            "chip_id",
        ]
    else:
        cmd = [
            sys.executable, "-m", "esptool",
            "--chip", "esp32s3",
            "-p", gs_port,
            "--before", "default_reset",
            "--after", "hard_reset",
            "chip_id",
        ]
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    if res.returncode != 0:
        print("Warning: esptool reset output:", res.stderr.strip() or res.stdout.strip())


def open_gs_with_retry(gs_port, timeout_s=10.0):
    t0 = time.time()
    last_err = None
    while time.time() - t0 < timeout_s:
        try:
            return serial.Serial(gs_port, BAUD, timeout=0.15)
        except Exception as e:
            last_err = e
            time.sleep(0.25)
    raise RuntimeError(f"Cannot open {gs_port} after reset: {last_err}")


def find_plot_python():
    candidates = [
        shutil.which("python"),
        r"C:\Users\Admin\AppData\Local\Programs\Python\Python313\python.exe",
        sys.executable,
    ]
    for py in candidates:
        if not py or not os.path.exists(py):
            continue
        try:
            chk = subprocess.run(
                [py, "-c", "import matplotlib"],
                capture_output=True, text=True, timeout=8,
            )
            if chk.returncode == 0:
                return py
        except Exception:
            continue
    return None


def print_summary_table(rows):
    groups = {}
    for r in rows:
        key = (r["mode"], r["rate_hz"], r["payload_len"])
        groups.setdefault(key, []).append(r)

    print("\n================ KET QUA BENCHMARK GIAI DOAN 5 ================")
    header = (
        f"{'Mode':<12} {'Hz':>3} {'L(B)':>4} {'Frm':>4} {'OH%':>6} "
        f"{'CmdLoss':>8} {'Enc(us)':>8} {'Dec(us)':>8} {'RTT_Avg':>8} {'RTT_P95':>8} {'RSSI':>5}"
    )
    print(header)
    print("-" * len(header))

    order_modes = {"RAW_BASELINE": 0, "UAV2_SECURE": 1}
    for key in sorted(groups.keys(), key=lambda x: (order_modes.get(x[0], 9), x[1], x[2])):
        g = groups[key]
        mode, rate, plen = key
        flen = g[0]["frame_len"]
        oh_pct = 100.0 * g[0]["overhead_b"] / flen
        n = len(g)
        cmd_ok = sum(r["cmd_ok"] for r in g)
        cmd_loss = 100.0 * (n - cmd_ok) / n
        enc_avg = statistics.mean(r["enc_us"] for r in g)
        dec_vals = [r["dec_us"] for r in g if r["cmd_ok"] == 1 or r["echo_ok"] == 1]
        dec_avg = statistics.mean(dec_vals) if dec_vals else 0.0
        rtts = [float(r["rtt_ms"]) for r in g if r["echo_ok"] == 1 and r["rtt_ms"] != ""]
        rtt_avg = statistics.mean(rtts) if rtts else 0.0
        rtt_p95 = percentile(rtts, 95) if rtts else 0.0
        rssis = [r["rssi_dbm"] for r in g if r["rssi_dbm"] != 0]
        rssi_avg = statistics.mean(rssis) if rssis else 0.0

        print(
            f"{mode:<12} {rate:>3} {plen:>4} {flen:>4} {oh_pct:>5.1f}% "
            f"{cmd_loss:>7.2f}% {enc_avg:>8.1f} {dec_avg:>8.1f} "
            f"{rtt_avg:>7.3f}ms {rtt_p95:>7.3f}ms {rssi_avg:>5.1f}"
        )

    # A/B latency overhead at 10 Hz
    print("\n--- SO SANH A/B OVERHEAD TAI 10 Hz (UAV2_SECURE vs RAW_BASELINE) ---")
    for plen in [16, 32, 64, 128]:
        raw_g = groups.get(("RAW_BASELINE", 10, plen), [])
        sec_g = groups.get(("UAV2_SECURE", 10, plen), [])
        if not raw_g or not sec_g:
            continue
        raw_rtts = [float(r["rtt_ms"]) for r in raw_g if r["echo_ok"] == 1 and r["rtt_ms"] != ""]
        sec_rtts = [float(r["rtt_ms"]) for r in sec_g if r["echo_ok"] == 1 and r["rtt_ms"] != ""]
        if not raw_rtts or not sec_rtts:
            continue
        d_avg = statistics.mean(sec_rtts) - statistics.mean(raw_rtts)
        d_p95 = percentile(sec_rtts, 95) - percentile(raw_rtts, 95)
        crypto_ms = (
            statistics.mean(r["enc_us"] for r in sec_g)
            + statistics.mean(r["dec_us"] for r in sec_g if r["cmd_ok"] == 1)
        ) / 1000.0
        print(
            f"  L={plen:>3} B | Raw RTT={statistics.mean(raw_rtts):.3f} ms -> "
            f"Secure RTT={statistics.mean(sec_rtts):.3f} ms | "
            f"Delta Mean={d_avg:+.3f} ms (P95 {d_p95:+.3f} ms) | "
            f"Crypto(Enc+Dec)={crypto_ms:.3f} ms"
        )


def main():
    parser = argparse.ArgumentParser(
        description="Run Stage 5 UAV-2 hardware benchmark, update single CSV, and redraw charts."
    )
    parser.add_argument("--gs-port", help="Ground Station ESP32-S3 COM port (auto-detect if omitted)")
    parser.add_argument("--uav-port", help="UAV Simulator ESP32 COM port (auto-detect if omitted)")
    parser.add_argument("--no-plot", action="store_true", help="Skip regenerating charts")
    args = parser.parse_args()

    auto_gs, auto_uav = auto_detect_ports()
    gs_port = args.gs_port or auto_gs
    uav_port = args.uav_port or auto_uav

    os.makedirs(DOCS_DIR, exist_ok=True)

    uav_lines = []
    gs_lines = []
    stop_uav = threading.Event()
    uav_ready = threading.Event()

    print(f"[1/4] Dang mo cong UAV Simulator ({uav_port}) va reset...")
    t_uav = threading.Thread(
        target=read_uav_thread, args=(uav_port, stop_uav, uav_lines, uav_ready), daemon=True
    )
    t_uav.start()
    if uav_ready.wait(timeout=8.0):
        print("      UAV Simulator da san sang!")
    else:
        print("      Canh bao: chua thay header UAV sau 8s, tiep tuc thu...")

    print(f"[2/4] Dang reset Ground Station ({gs_port}) va bat dau thu 800 goi (~95 giay)...")
    reset_gs_esptool(gs_port)
    gs_ser = open_gs_with_retry(gs_port, timeout_s=10.0)

    done = False
    t0 = time.time()
    try:
        while time.time() - t0 < 200.0:
            raw = gs_ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            gs_lines.append(line)
            if line.startswith("CSV_GROUP,"):
                p = line.split(",")
                print(
                    f"      Nhom {int(p[1]):>2}/16 | {p[2]:<12} | {p[3]:>2}Hz (thuc={p[4]}Hz) "
                    f"| L={p[5]:>3}B (frame={p[6]:>3}B) | echo={p[10]}/{p[8]}"
                )
            elif "STAGE5_BENCH_DONE" in line:
                done = True
                break
    finally:
        gs_ser.close()

    time.sleep(1.5)
    stop_uav.set()
    t_uav.join(timeout=3.0)

    if not done:
        print("ERROR: Chua nhan duoc tin hieu STAGE5_BENCH_DONE!")
        sys.exit(1)

    # Index UAV received packets by (mode, seq_id) to measure exact GS->UAV command delivery
    uav_map = {}
    for line in uav_lines:
        if not line.startswith("CSV_UAV_BENCH,"):
            continue
        p = line.split(",")
        if len(p) < 10:
            continue
        mode = p[2]
        seq_id = int(p[4])
        uav_map[(mode, seq_id)] = {
            "dec_us": int(p[7]),
            "rssi_dbm": int(p[8]),
            "ok": 1 if p[9] == "OK" else 0,
        }

    # Build lean 12-column dataset
    rows = []
    for line in gs_lines:
        if not line.startswith("CSV_BENCH,"):
            continue
        p = line.split(",")
        if len(p) < 17:
            continue
        mode = p[3]
        rate_hz = int(p[4])
        payload_len = int(p[5])
        frame_len = int(p[6])
        overhead_b = int(p[7])
        seq_id = int(p[9])
        echo_ok = int(p[11])
        enc_us = int(p[12])
        dec_us = int(p[13])
        rtt_us = int(p[14])
        rssi_dbm = int(p[15])

        uinfo = uav_map.get((mode, seq_id))
        cmd_ok = 1 if (echo_ok == 1 or (uinfo and uinfo["ok"] == 1)) else 0
        if dec_us == 0 and uinfo:
            dec_us = uinfo["dec_us"]
        if rssi_dbm == 0 and uinfo:
            rssi_dbm = uinfo["rssi_dbm"]

        rows.append({
            "mode": mode,
            "rate_hz": rate_hz,
            "payload_len": payload_len,
            "frame_len": frame_len,
            "overhead_b": overhead_b,
            "seq_id": seq_id,
            "cmd_ok": cmd_ok,
            "echo_ok": echo_ok,
            "enc_us": enc_us,
            "dec_us": dec_us,
            "rtt_ms": f"{rtt_us / 1000.0:.3f}" if echo_ok == 1 else "",
            "rssi_dbm": rssi_dbm,
        })

    # Write SINGLE clean CSV atomically (temp file -> replace)
    tmp_csv = CSV_PATH + ".tmp"
    with open(tmp_csv, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=CSV_COLUMNS)
        writer.writeheader()
        writer.writerows(rows)
    os.replace(tmp_csv, CSV_PATH)

    print(f"\n[3/4] Da cap nhat file CSV duy nhat ({len(rows)} dong): {CSV_PATH}")
    print_summary_table(rows)

    if not args.no_plot and os.path.exists(PLOT_SCRIPT):
        plot_py = find_plot_python()
        if plot_py:
            print(f"\n[4/4] Dang ve lai cac bieu do danh gia tu {os.path.basename(CSV_PATH)}...")
            res = subprocess.run([plot_py, PLOT_SCRIPT], check=False)
            if res.returncode != 0:
                print("Canh bao: ve bieu do that bai (exit code", res.returncode, ")")
        else:
            print("\n[4/4] Khong tim thay Python co matplotlib de ve bieu do.")


if __name__ == "__main__":
    main()
