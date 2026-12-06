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
    # 1. Nhom kiem thu & kieu tan cong
    "pkt_idx",
    "test_group",
    "case_type",
    "rate_hz",
    # 2. 7 thanh phan ben trong Frame tren song
    "sof_hex",
    "session_id",
    "seq_id",
    "payload_len",
    "cipher_hex",
    "tag_hex",
    "crc16_hex",
    # 3. Tieu chi danh gia Hieu nang, Overhead & Bao mat
    "frame_len",
    "overhead_b",
    "overhead_pct",
    "enc_us",
    "dec_us",
    "rtt_ms",
    "rssi_dbm",
    "expected_result",
    "uav_result",
    "blocked_layer",
    "pass",
]

STATUS_MAP = {
    0: "OK",
    2: "BAD_SOF",
    3: "BAD_LENGTH",
    4: "CRC_ERROR",
    5: "REPLAY",
    6: "AUTH_FAILED",
}


def code_to_layer(is_raw, code):
    if is_raw:
        return "RAW_OK" if code == 0 else "LOST"
    if code == 0:
        return "L4_ACCEPTED"
    if code in (2, 3, 4):
        return "L1_FRAME_CRC"
    if code == 5:
        return "L2_REPLAY"
    if code == 6:
        return "L3_AES_GCM"
    return "L1_INVALID"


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


def print_summary(rows):
    # 1. Performance & Overhead summary
    perf_rows = [r for r in rows if r["test_group"] in ("PERF_RAW", "PERF_SECURE")]
    perf_groups = {}
    for r in perf_rows:
        perf_groups.setdefault((r["test_group"], r["rate_hz"], r["payload_len"]), []).append(r)

    print("\n================ 1. HIEU NANG & OVERHEAD (800 GOI) ================")
    hdr = f"{'Group':<12} {'Hz':>3} {'L(B)':>4} {'Frm':>4} {'OH%':>6} {'Loss':>7} {'Enc(us)':>8} {'Dec(us)':>8} {'RTT_Avg':>8} {'RTT_P95':>8}"
    print(hdr)
    print("-" * len(hdr))
    for key in sorted(perf_groups.keys(), key=lambda x: (0 if x[0] == "PERF_RAW" else 1, x[1], x[2])):
        g = perf_groups[key]
        grp, hz, plen = key
        flen = g[0]["frame_len"]
        oh_pct = g[0]["overhead_pct"]
        ok = sum(1 for r in g if r["uav_result"] == "OK")
        loss = 100.0 * (len(g) - ok) / len(g)
        enc_m = statistics.mean(r["enc_us"] for r in g)
        dec_vals = [r["dec_us"] for r in g if r["dec_us"] > 0]
        dec_m = statistics.mean(dec_vals) if dec_vals else 0.0
        rtts = [float(r["rtt_ms"]) for r in g if r["rtt_ms"] != ""]
        rtt_m = statistics.mean(rtts) if rtts else 0.0
        rtt_p95 = percentile(rtts, 95) if rtts else 0.0
        print(
            f"{grp:<12} {hz:>3} {plen:>4} {flen:>4} {oh_pct:>5.1f}% {loss:>6.2f}% "
            f"{enc_m:>8.1f} {dec_m:>8.1f} {rtt_m:>7.3f}ms {rtt_p95:>7.3f}ms"
        )

    # 2. Security & Attack summary
    sec_rows = [r for r in rows if r["test_group"] not in ("PERF_RAW", "PERF_SECURE") and r["case_type"] != "VALID_CMD"]
    sec_by_case = {}
    for r in sec_rows:
        sec_by_case.setdefault((r["test_group"], r["case_type"]), []).append(r)

    print("\n================ 2. BAO MAT & TAN CONG (380 GOI LOI/TAN CONG) ================")
    hdr2 = f"{'Group':<14} {'Attack / Fault Case':<21} {'Count':>5} {'Pass':>5} {'Rate':>7} {'Layer':<13} {'Dec_Avg(us)':>11}"
    print(hdr2)
    print("-" * len(hdr2))
    for (grp, ctype) in sorted(sec_by_case.keys()):
        g = sec_by_case[(grp, ctype)]
        n = len(g)
        passed = sum(r["pass"] for r in g)
        rate = 100.0 * passed / n if n else 0.0
        layer = g[0]["blocked_layer"]
        dec_vals = [r["dec_us"] for r in g if r["dec_us"] > 0]
        dec_m = statistics.mean(dec_vals) if dec_vals else 0.0
        print(f"{grp:<14} {ctype:<21} {n:>5} {passed:>5} {rate:>6.1f}% {layer:<13} {dec_m:>11.1f}")

    total_pass = sum(r["pass"] for r in rows)
    print(f"\nTONG KET CHUNG: {total_pass}/{len(rows)} goi dat dung ky vong ({100.0 * total_pass / max(1, len(rows)):.2f}%)")


def main():
    parser = argparse.ArgumentParser(
        description="Run unified UAV-2 hardware test (Performance + Overhead + Security), update single CSV, and plot charts."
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

    print(f"[2/4] Dang reset Ground Station ({gs_port}) va chay bo kiem thu hop nhat (~115 giay)...")
    reset_gs_esptool(gs_port)
    gs_ser = open_gs_with_retry(gs_port, timeout_s=10.0)

    done = False
    t0 = time.time()
    try:
        while time.time() - t0 < 240.0:
            raw = gs_ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            gs_lines.append(line)
            if line.startswith("PROGRESS,"):
                print("     ", line.replace("PROGRESS,", ""))
            elif "UNIFIED_TEST_DONE" in line:
                done = True
                break
    finally:
        gs_ser.close()

    time.sleep(1.5)
    stop_uav.set()
    t_uav.join(timeout=3.0)

    if not done:
        print("ERROR: Chua nhan duoc UNIFIED_TEST_DONE truoc timeout!")
        sys.exit(1)

    # Index UAV log for fallback reconciliation if any 14B return echo timed out
    uav_map = {}
    for line in uav_lines:
        if not line.startswith("CSV_UAV,"):
            continue
        p = line.split(",")
        if len(p) < 8:
            continue
        uav_map[(int(p[2]), int(p[3]))] = {
            "dec_us": int(p[5]),
            "rssi_dbm": int(p[6]),
            "status_code": int(p[7]),
        }

    rows = []
    for line in gs_lines:
        if not line.startswith("CSV_ROW,"):
            continue
        p = line.split(",")
        if len(p) < 24:
            continue

        test_group = p[2]
        is_raw = (test_group == "PERF_RAW")
        seq_id = int(p[7])
        echo_ok = int(p[23])
        dec_us = int(p[16])
        rtt_ms_str = p[17] if echo_ok == 1 else ""
        rssi_dbm = int(p[18])
        expected_res = p[19]
        uav_res = p[20]
        blocked_layer = p[21]
        pass_flag = int(p[22])

        # Reconcile from UAV log if return echo dropped even though UAV received & processed packet
        if echo_ok == 0:
            uinfo = uav_map.get((0 if is_raw else 1, seq_id))
            if uinfo:
                code = uinfo["status_code"]
                uav_res = STATUS_MAP.get(code, "INVALID")
                blocked_layer = code_to_layer(is_raw, code)
                dec_us = uinfo["dec_us"]
                rssi_dbm = uinfo["rssi_dbm"]
                pass_flag = 1 if uav_res == expected_res else 0

        rows.append({
            "pkt_idx": int(p[1]),
            "test_group": test_group,
            "case_type": p[3],
            "rate_hz": int(p[4]),
            "sof_hex": p[5],
            "session_id": int(p[6]),
            "seq_id": seq_id,
            "payload_len": int(p[8]),
            "cipher_hex": p[9],
            "tag_hex": p[10],
            "crc16_hex": p[11],
            "frame_len": int(p[12]),
            "overhead_b": int(p[13]),
            "overhead_pct": float(p[14]),
            "enc_us": int(p[15]),
            "dec_us": dec_us,
            "rtt_ms": rtt_ms_str,
            "rssi_dbm": rssi_dbm,
            "expected_result": expected_res,
            "uav_result": uav_res,
            "blocked_layer": blocked_layer,
            "pass": pass_flag,
        })

    tmp_csv = CSV_PATH + ".tmp"
    with open(tmp_csv, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=CSV_COLUMNS)
        writer.writeheader()
        writer.writerows(rows)

    saved_ok = False
    while not saved_ok:
        try:
            os.replace(tmp_csv, CSV_PATH)
            saved_ok = True
        except PermissionError:
            try:
                shutil.copyfile(tmp_csv, CSV_PATH)
                os.remove(tmp_csv)
                saved_ok = True
            except PermissionError:
                print(f"\n[CANH BAO] File {CSV_PATH} dang bi khoa (co the dang mo trong Excel).")
                if sys.stdin.isatty():
                    input("  -> Hay dong file trong Excel roi nhan Enter de thu ghi lai...")
                else:
                    print(f"  -> Du lieu moi van duoc giu an toan tai: {tmp_csv}")
                    sys.exit(2)

    print(f"\n[3/4] Da cap nhat file CSV duy nhat ({len(rows)} dong, {len(CSV_COLUMNS)} cot): {CSV_PATH}")
    print_summary(rows)

    if not args.no_plot and os.path.exists(PLOT_SCRIPT):
        plot_py = find_plot_python()
        if plot_py:
            print(f"\n[4/4] Dang ve lai 3 bieu do danh gia tu {os.path.basename(CSV_PATH)}...")
            res = subprocess.run([plot_py, PLOT_SCRIPT], check=False)
            if res.returncode != 0:
                print("Canh bao: ve bieu do that bai (exit code", res.returncode, ")")
        else:
            print("\n[4/4] Khong tim thay Python co matplotlib de ve bieu do.")


if __name__ == "__main__":
    main()
