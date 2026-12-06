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

# 18 cot gon sach: 3 cot bai test + 7 thanh phan Frame + 8 chi tieu danh gia de bai
CSV_COLUMNS = [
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
]

STATUS_MAP = {
    0: "OK",
    2: "BAD_SOF",
    3: "BAD_LENGTH",
    4: "CRC_ERROR",
    5: "REPLAY",
    6: "AUTH_FAILED",
}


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
    gs_port, uav_port = None, None
    for p in list_ports.comports():
        hwid = (p.hwid or "").lower()
        desc = (p.description or "").lower()
        if p.vid == 0x303A or "303a" in hwid:
            gs_port = p.device
        elif p.vid == 0x10C4 or "cp210" in desc or "10c4" in hwid:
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
    cmd = (
        [sys.executable, ESPTOOL_PY] if os.path.exists(ESPTOOL_PY)
        else [sys.executable, "-m", "esptool"]
    ) + ["--chip", "esp32s3", "-p", gs_port, "--before", "default_reset", "--after", "hard_reset", "chip_id"]
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    if res.returncode != 0:
        print("Warning: esptool reset:", res.stderr.strip() or res.stdout.strip())


def open_gs_with_retry(gs_port, timeout_s=10.0):
    t0 = time.time()
    last_err = None
    while time.time() - t0 < timeout_s:
        try:
            return serial.Serial(gs_port, BAUD, timeout=0.15)
        except Exception as e:
            last_err = e
            time.sleep(0.25)
    raise RuntimeError(f"Khong mo duoc {gs_port}: {last_err}")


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
            chk = subprocess.run([py, "-c", "import matplotlib"], capture_output=True, text=True, timeout=8)
            if chk.returncode == 0:
                return py
        except Exception:
            continue
    return None


def print_summary(rows):
    valid = [r for r in rows if r["test_name"] == "VALID_CMD"]
    print("\n================ 1. BAI TEST 1: HIEU NANG & OVERHEAD (10 Hz) ================")
    print(f"{'Payload':>7} {'Frame':>6} {'Overhead':>12} {'Loss':>7} {'Enc(us)':>8} {'Dec(us)':>8} {'RTT_TB':>8} {'RTT_P95':>8}")
    print("-" * 74)
    for plen in [16, 32, 64, 128]:
        g = [r for r in valid if r["payload_len"] == plen]
        if not g:
            continue
        ok = sum(1 for r in g if r["uav_result"] == "OK")
        loss = 100.0 * (len(g) - ok) / len(g)
        enc_m = statistics.mean(r["enc_us"] for r in g)
        dec_m = statistics.mean(r["dec_us"] for r in g if r["dec_us"] > 0)
        rtts = [float(r["rtt_ms"]) for r in g if r["rtt_ms"] != ""]
        oh_pct = 100.0 * 29.0 / (plen + 29)
        print(
            f"{plen:>5} B {plen+29:>4} B {f'29B ({oh_pct:.1f}%)':>12} {loss:>6.1f}% "
            f"{enc_m:>8.1f} {dec_m:>8.1f} {statistics.mean(rtts):>7.2f}ms {percentile(rtts, 95):>7.2f}ms"
        )

    print("\n================ 2. BAI TEST 2, 3, 4: BAO MAT & LOI ================")
    print(f"{'Bai test':<13} {'Kieu mo phong':<18} {'So goi':>6} {'Chan dung':>10} {'Ti le':>8} {'UAV_TB(us)':>11}")
    print("-" * 74)
    for tname, ctype in [
        ("REPLAY", "REPLAY_SAME_SESS"),
        ("REPLAY", "REPLAY_OLD_SESS"),
        ("CRC_ERROR", "CRC_BITFLIP"),
        ("AUTH_TAMPER", "TAMPER_CIPHER"),
        ("AUTH_TAMPER", "TAMPER_AAD"),
    ]:
        g = [r for r in rows if r["test_name"] == tname and r["case_type"] == ctype]
        if not g:
            continue
        p = sum(r["pass"] for r in g)
        decs = [r["dec_us"] for r in g if r["dec_us"] > 0]
        print(
            f"{tname:<13} {ctype:<18} {len(g):>6} {p:>10} {100.0*p/len(g):>7.1f}% "
            f"{(statistics.mean(decs) if decs else 0.0):>11.1f}"
        )

    tot_pass = sum(r["pass"] for r in rows)
    print(f"\nTONG KET: {tot_pass}/{len(rows)} goi dat dung ky vong ({100.0*tot_pass/max(1,len(rows)):.2f}%)")


def main():
    parser = argparse.ArgumentParser(description="Chay 4 bai test KPI UAV-2 (500 goi), cap nhat CSV va ve 4 bieu do.")
    parser.add_argument("--gs-port", help="Cong COM Ground Station (tu dong tim neu bo trong)")
    parser.add_argument("--uav-port", help="Cong COM UAV Simulator (tu dong tim neu bo trong)")
    parser.add_argument("--no-plot", action="store_true", help="Khong ve lai bieu do")
    args = parser.parse_args()

    auto_gs, auto_uav = auto_detect_ports()
    gs_port = args.gs_port or auto_gs
    uav_port = args.uav_port or auto_uav
    os.makedirs(DOCS_DIR, exist_ok=True)

    uav_lines, gs_lines = [], []
    stop_uav = threading.Event()
    uav_ready = threading.Event()

    print(f"[1/4] Dang mo UAV Simulator ({uav_port}) va reset...")
    t_uav = threading.Thread(target=read_uav_thread, args=(uav_port, stop_uav, uav_lines, uav_ready), daemon=True)
    t_uav.start()
    uav_ready.wait(timeout=8.0)
    print("      UAV Simulator da san sang!")

    print(f"[2/4] Dang reset Ground Station ({gs_port}) va chay 4 bai test (500 goi, ~35 giay)...")
    reset_gs_esptool(gs_port)
    gs_ser = open_gs_with_retry(gs_port, timeout_s=10.0)

    done = False
    t0 = time.time()
    try:
        while time.time() - t0 < 120.0:
            raw = gs_ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            gs_lines.append(line)
            if line.startswith("PROGRESS,"):
                print("     ", line.replace("PROGRESS,", ""))
            elif "UAV2_TEST_DONE" in line:
                done = True
                break
    finally:
        gs_ser.close()

    time.sleep(1.2)
    stop_uav.set()
    t_uav.join(timeout=3.0)

    if not done:
        print("ERROR: Chua nhan duoc UAV2_TEST_DONE!")
        sys.exit(1)

    uav_map = {}
    for line in uav_lines:
        if not line.startswith("CSV_UAV,"):
            continue
        p = line.split(",")
        if len(p) >= 5:
            uav_map[int(p[2])] = (int(p[3]), int(p[4]))

    rows = []
    for line in gs_lines:
        if not line.startswith("CSV_ROW,"):
            continue
        p = line.split(",")
        if len(p) < 20:
            continue

        seq_id = int(p[6])
        dec_us = int(p[14])
        echo_ok = int(p[19])
        rtt_ms_str = p[15] if echo_ok == 1 else ""
        expected = p[16]
        uav_res = p[17]
        pass_flag = int(p[18])

        if echo_ok == 0 and seq_id in uav_map:
            dec_us, st_code = uav_map[seq_id]
            uav_res = STATUS_MAP.get(st_code, "INVALID")
            pass_flag = 1 if uav_res == expected else 0

        rows.append({
            "pkt_idx": int(p[1]),
            "test_name": p[2],
            "case_type": p[3],
            "sof_hex": p[4],
            "session_id": int(p[5]),
            "seq_id": seq_id,
            "payload_len": int(p[7]),
            "cipher_hex": p[8],
            "tag_hex": p[9],
            "crc16_hex": p[10],
            "frame_len": int(p[11]),
            "overhead_b": int(p[12]),
            "enc_us": int(p[13]),
            "dec_us": dec_us,
            "rtt_ms": rtt_ms_str,
            "expected": expected,
            "uav_result": uav_res,
            "pass": pass_flag,
        })

    tmp_csv = CSV_PATH + ".tmp"
    with open(tmp_csv, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=CSV_COLUMNS)
        w.writeheader()
        w.writerows(rows)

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
                print(f"\n[CANH BAO] File {CSV_PATH} dang bi khoa (dang mo trong Excel).")
                if sys.stdin.isatty():
                    input("  -> Hay dong file trong Excel roi nhan Enter de thu ghi lai...")
                else:
                    print(f"  -> Du lieu moi duoc giu tam tai: {tmp_csv}")
                    sys.exit(2)

    print(f"\n[3/4] Da cap nhat file CSV duy nhat ({len(rows)} dong, {len(CSV_COLUMNS)} cot): {CSV_PATH}")
    print_summary(rows)

    if not args.no_plot and os.path.exists(PLOT_SCRIPT):
        plot_py = find_plot_python()
        if plot_py:
            print("\n[4/4] Dang ve lai 4 bieu do don gian...")
            subprocess.run([plot_py, PLOT_SCRIPT], check=False)


if __name__ == "__main__":
    main()
