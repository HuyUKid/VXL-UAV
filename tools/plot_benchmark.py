import csv
import math
import os
import statistics
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS_DIR = os.path.join(PROJECT_ROOT, "docs")
CSV_PATH = os.path.join(DOCS_DIR, "uav2_benchmark.csv")
STAGE4_GS_LOG = os.path.join(DOCS_DIR, "stage4_gs_log.txt")
STAGE4_UAV_LOG = os.path.join(DOCS_DIR, "stage4_uav_log.txt")

# Phong cach Matplotlib / Excel co ban, don gian, de doc trong bao cao
plt.rcParams["font.family"] = "Arial"
plt.rcParams["font.size"] = 10
plt.rcParams["axes.linewidth"] = 0.8

# Bang mau Excel Office co dien
C_GRAY   = "#A5A5A5"
C_BLUE   = "#4472C4"
C_ORANGE = "#ED7D31"
C_GREEN  = "#70AD47"
C_SKY    = "#5B9BD5"
C_YELLOW = "#FFC000"
C_RED    = "#C0504D"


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


def load_perf_and_sec_data():
    """Doc du lieu tu uav2_benchmark.csv (ho tro ca ban 12 cot va ban hop nhat 22 cot)."""
    perf_rows = []
    sec_rows = []

    with open(CSV_PATH, "r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        cols = reader.fieldnames or []
        is_unified = "test_group" in cols

        for r in reader:
            if is_unified:
                tgrp = r["test_group"]
                if tgrp in ("PERF_RAW", "PERF_SECURE"):
                    perf_rows.append({
                        "mode": "RAW_BASELINE" if tgrp == "PERF_RAW" else "UAV2_SECURE",
                        "rate_hz": int(r["rate_hz"]),
                        "payload_len": int(r["payload_len"]),
                        "frame_len": int(r["frame_len"]),
                        "overhead_b": int(r["overhead_b"]),
                        "cmd_ok": 1 if r["uav_result"] == "OK" else 0,
                        "enc_us": float(r["enc_us"]),
                        "dec_us": float(r["dec_us"]),
                        "rtt_ms": float(r["rtt_ms"]) if r["rtt_ms"] != "" else None,
                        "rssi_dbm": float(r["rssi_dbm"]),
                    })
                else:
                    sec_rows.append({
                        "test_group": tgrp,
                        "case_type": r["case_type"],
                        "dec_us": float(r["dec_us"]),
                        "blocked_layer": r["blocked_layer"],
                        "pass": int(r["pass"]),
                    })
            else:
                perf_rows.append({
                    "mode": r["mode"],
                    "rate_hz": int(r["rate_hz"]),
                    "payload_len": int(r["payload_len"]),
                    "frame_len": int(r["frame_len"]),
                    "overhead_b": int(r["overhead_b"]),
                    "cmd_ok": int(r["cmd_ok"]),
                    "enc_us": float(r["enc_us"]),
                    "dec_us": float(r["dec_us"]),
                    "rtt_ms": float(r["rtt_ms"]) if r["rtt_ms"] != "" else None,
                    "rssi_dbm": float(r["rssi_dbm"]),
                })

    # Neu file CSV chua chua cac dong tan cong (chua chay lai ban 22 cot), doc tu log thuc te Giai doan 4
    if not sec_rows and os.path.exists(STAGE4_GS_LOG) and os.path.exists(STAGE4_UAV_LOG):
        tx_list = []
        with open(STAGE4_GS_LOG, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("CSV_TX,"):
                    p = line.strip().split(",")
                    if len(p) >= 15:
                        tx_list.append({
                            "suite": p[2],
                            "case_type": p[3],
                            "expected": p[4],
                        })
        rx_list = []
        with open(STAGE4_UAV_LOG, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("CSV_RX,"):
                    p = line.strip().split(",")
                    if len(p) >= 15:
                        rx_list.append({
                            "proc_us": float(p[11]),
                            "result": p[12],
                            "layer": p[13],
                        })
        for tx, rx in zip(tx_list, rx_list):
            suite_map = {
                "S1_REPLAY": "ATTACK_REPLAY",
                "S2_CRC": "FAULT_CRC",
                "S3_AUTH": "ATTACK_AUTH",
                "S4_INVALID": "FAULT_INVALID",
            }
            sec_rows.append({
                "test_group": suite_map.get(tx["suite"], tx["suite"]),
                "case_type": tx["case_type"],
                "dec_us": rx["proc_us"],
                "blocked_layer": rx["layer"],
                "pass": 1 if rx["result"] == tx["expected"] else 0,
            })

    return perf_rows, sec_rows


def style_basic_axes(ax):
    ax.grid(True, axis="y", linestyle="--", alpha=0.45, color="#CCCCCC")
    ax.set_axisbelow(True)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)


# ---------------------------------------------------------------------------
# BIEU DO 1: Do tre RTT trung binh (ms)
# ---------------------------------------------------------------------------
def plot_1_rtt_mean(perf_rows, out_path):
    sizes = [16, 32, 64, 128]
    series = [
        ("RAW_BASELINE", 10, "Raw 10 Hz (0 B OH)", C_GRAY),
        ("UAV2_SECURE",  5,  "UAV-2 Secure 5 Hz",  C_SKY),
        ("UAV2_SECURE",  10, "UAV-2 Secure 10 Hz", C_BLUE),
        ("UAV2_SECURE",  20, "UAV-2 Secure 20 Hz", C_ORANGE),
    ]
    x = np.arange(len(sizes))
    w = 0.19

    fig, ax = plt.subplots(figsize=(7.6, 4.6))
    max_v = 0.0
    for idx, (mode, rate, label, col) in enumerate(series):
        vals = []
        for s in sizes:
            rtts = [r["rtt_ms"] for r in perf_rows if r["mode"] == mode and r["rate_hz"] == rate and r["payload_len"] == s and r["rtt_ms"] is not None]
            m = statistics.mean(rtts) if rtts else 0.0
            vals.append(m)
            max_v = max(max_v, m)
        bars = ax.bar(x + (idx - 1.5) * w, vals, w, label=label, color=col)
        for b, v in zip(bars, vals):
            ax.text(b.get_x() + b.get_width() / 2, v + 0.12, f"{v:.2f}", ha="center", va="bottom", fontsize=8)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload (Byte)")
    ax.set_ylabel("Độ trễ khứ hồi RTT trung bình (ms)")
    ax.set_title("Độ trễ RTT trung bình theo kích thước Payload và tần số gửi", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.25)
    ax.legend(loc="upper left", fontsize=8.5, ncol=2)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 2: Do tre RTT P95 (ms)
# ---------------------------------------------------------------------------
def plot_2_rtt_p95(perf_rows, out_path):
    sizes = [16, 32, 64, 128]
    series = [
        ("RAW_BASELINE", 10, "Raw 10 Hz (0 B OH)", C_GRAY),
        ("UAV2_SECURE",  5,  "UAV-2 Secure 5 Hz",  C_SKY),
        ("UAV2_SECURE",  10, "UAV-2 Secure 10 Hz", C_BLUE),
        ("UAV2_SECURE",  20, "UAV-2 Secure 20 Hz", C_ORANGE),
    ]
    x = np.arange(len(sizes))
    w = 0.19

    fig, ax = plt.subplots(figsize=(7.6, 4.6))
    max_v = 0.0
    for idx, (mode, rate, label, col) in enumerate(series):
        vals = []
        for s in sizes:
            rtts = [r["rtt_ms"] for r in perf_rows if r["mode"] == mode and r["rate_hz"] == rate and r["payload_len"] == s and r["rtt_ms"] is not None]
            p95 = percentile(rtts, 95) if rtts else 0.0
            vals.append(p95)
            max_v = max(max_v, p95)
        bars = ax.bar(x + (idx - 1.5) * w, vals, w, label=label, color=col)
        for b, v in zip(bars, vals):
            ax.text(b.get_x() + b.get_width() / 2, v + 0.18, f"{v:.2f}", ha="center", va="bottom", fontsize=8)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload (Byte)")
    ax.set_ylabel("Độ trễ khứ hồi RTT P95 (ms)")
    ax.set_title("Độ trễ RTT P95 theo kích thước Payload và tần số (KPI <= 200 ms)", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.28)
    ax.legend(loc="upper left", fontsize=8.5, ncol=2)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 3: Overhead kich thuoc goi (29 B co dinh vs 250 B ESP-NOW)
# ---------------------------------------------------------------------------
def plot_3_byte_overhead(out_path):
    sizes = [16, 32, 64, 128]
    x = np.arange(len(sizes))
    hdr_crc = [13] * 4
    gcm_tag = [16] * 4

    fig, ax = plt.subplots(figsize=(7.4, 4.6))
    ax.bar(x, sizes, width=0.48, label="Payload ứng dụng (L)", color=C_BLUE)
    ax.bar(x, hdr_crc, bottom=sizes, width=0.48, label="Header + CRC-16 (13 B)", color=C_YELLOW)
    ax.bar(x, gcm_tag, bottom=[s + 13 for s in sizes], width=0.48, label="AES-128-GCM Tag (16 B)", color=C_ORANGE)

    ax.axhline(250, color=C_RED, linestyle="--", linewidth=1.3, label="Giới hạn ESP-NOW v1.0 (250 B)")

    for xi, s in zip(x, sizes):
        tot = s + 29
        pct = 100.0 * 29.0 / tot
        ax.text(xi, tot + 5, f"{tot} B\n(OH: {pct:.1f}%)", ha="center", va="bottom", fontsize=8.5)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload ứng dụng")
    ax.set_ylabel("Tổng kích thước khung truyền (Byte)")
    ax.set_title("Cơ cấu kích thước khung UAV-2 và tỉ lệ Overhead cố định 29 Byte", fontweight="bold", pad=10)
    ax.set_ylim(0, 295)
    ax.legend(loc="upper left", bbox_to_anchor=(0.0, 0.83), fontsize=8.5)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 4: So sanh do tre A/B tai 10 Hz (Raw vs UAV-2 Secure)
# ---------------------------------------------------------------------------
def plot_4_ab_latency_overhead(perf_rows, out_path):
    sizes = [16, 32, 64, 128]
    x = np.arange(len(sizes))
    raw_m, sec_m = [], []
    for s in sizes:
        rr = [r["rtt_ms"] for r in perf_rows if r["mode"] == "RAW_BASELINE" and r["rate_hz"] == 10 and r["payload_len"] == s and r["rtt_ms"] is not None]
        sr = [r["rtt_ms"] for r in perf_rows if r["mode"] == "UAV2_SECURE" and r["rate_hz"] == 10 and r["payload_len"] == s and r["rtt_ms"] is not None]
        raw_m.append(statistics.mean(rr) if rr else 0.0)
        sec_m.append(statistics.mean(sr) if sr else 0.0)

    w = 0.34
    fig, ax = plt.subplots(figsize=(7.4, 4.6))
    b1 = ax.bar(x - w / 2, raw_m, w, label="Raw Baseline (không mã hóa, 0 B OH)", color=C_GRAY)
    b2 = ax.bar(x + w / 2, sec_m, w, label="UAV-2 Secure (AES-GCM + CRC, 29 B OH)", color=C_BLUE)

    max_v = max(max(sec_m, default=1.0), max(raw_m, default=1.0))
    for xi, r_val, s_val in zip(x, raw_m, sec_m):
        ax.text(xi - w / 2, r_val + 0.12, f"{r_val:.2f}", ha="center", va="bottom", fontsize=8.5)
        ax.text(xi + w / 2, s_val + 0.12, f"{s_val:.2f}\n(+{s_val - r_val:.2f})", ha="center", va="bottom", fontsize=8.2)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload (Byte)")
    ax.set_ylabel("Độ trễ khứ hồi RTT trung bình tại 10 Hz (ms)")
    ax.set_title("So sánh độ trễ A/B tại 10 Hz: Truyền thô và Truyền bảo mật UAV-2", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.32)
    ax.legend(loc="upper left", fontsize=8.5)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 5: Thoi gian xu ly mat ma tren GS va UAV (us)
# ---------------------------------------------------------------------------
def plot_5_crypto_time(perf_rows, out_path):
    sizes = [16, 32, 64, 128]
    x = np.arange(len(sizes))
    enc_m, dec_m = [], []
    for s in sizes:
        sub = [r for r in perf_rows if r["mode"] == "UAV2_SECURE" and r["payload_len"] == s and r["cmd_ok"] == 1]
        enc_m.append(statistics.mean(r["enc_us"] for r in sub) if sub else 0.0)
        dec_m.append(statistics.mean(r["dec_us"] for r in sub) if sub else 0.0)

    w = 0.34
    fig, ax = plt.subplots(figsize=(7.4, 4.6))
    ax.bar(x - w / 2, enc_m, w, label="Ground Station mã hóa + đóng khung (ESP32-S3)", color=C_BLUE)
    ax.bar(x + w / 2, dec_m, w, label="UAV mở khung + xác thực + giải mã (ESP32)", color=C_GREEN)

    max_v = max(max(enc_m, default=1.0), max(dec_m, default=1.0))
    for xi, e, d in zip(x, enc_m, dec_m):
        ax.text(xi - w / 2, e + 15, f"{e:.0f} µs", ha="center", va="bottom", fontsize=8.5)
        ax.text(xi + w / 2, d + 15, f"{d:.0f} µs", ha="center", va="bottom", fontsize=8.5)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload (Byte)")
    ax.set_ylabel("Thời gian xử lý CPU trung bình (µs)")
    ax.set_title("Thời gian xử lý bảo mật AES-128-GCM + CRC-16 trên hai mạch", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.25)
    ax.legend(loc="upper left", fontsize=8.5)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 6: Ket qua phat hien & chan cac nhom tan cong / loi mo phong
# ---------------------------------------------------------------------------
def plot_6_security_rejection(sec_rows, out_path):
    groups = [
        ("ATTACK_REPLAY", "Tấn công phát lại\n(Replay)"),
        ("FAULT_CRC",     "Lỗi đường truyền\n(CRC-16)"),
        ("ATTACK_AUTH",   "Sửa gói / Sai khóa\n(AES-GCM)"),
        ("FAULT_INVALID", "Khung sai cấu trúc\n(SOF / Len)"),
    ]
    labels, sent_cnts, blk_cnts = [], [], []
    for key, lbl in groups:
        sub = [r for r in sec_rows if r["test_group"] == key and r["case_type"] != "VALID_CMD"]
        labels.append(lbl)
        sent_cnts.append(len(sub))
        blk_cnts.append(sum(r["pass"] for r in sub))

    x = np.arange(len(labels))
    w = 0.34
    fig, ax = plt.subplots(figsize=(7.6, 4.6))
    ax.bar(x - w / 2, sent_cnts, w, label="Tổng số gói lỗi/tấn công đã gửi", color=C_SKY)
    ax.bar(x + w / 2, blk_cnts,  w, label="Số gói UAV phát hiện & chặn đúng lớp", color=C_GREEN)

    max_v = max(sent_cnts, default=100)
    for xi, s, b in zip(x, sent_cnts, blk_cnts):
        pct = (100.0 * b / s) if s > 0 else 0.0
        ax.text(xi - w / 2, s + 2, f"{s}", ha="center", va="bottom", fontsize=8.8)
        ax.text(xi + w / 2, b + 2, f"{b} ({pct:.0f}%)", ha="center", va="bottom", fontsize=8.8)

    ax.set_xticks(x)
    ax.set_xticklabels(labels)
    ax.set_ylabel("Số lượng gói tin (gói)")
    ax.set_title("Kết quả phát hiện và chặn các nhóm lỗi & tấn công mô phỏng", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.38)
    ax.legend(loc="upper right", fontsize=8.5)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# ---------------------------------------------------------------------------
# BIEU DO 7: Thoi gian xu ly trung binh tren UAV theo 4 lop bao ve (us)
# ---------------------------------------------------------------------------
def plot_7_layer_proc_time(perf_rows, sec_rows, out_path):
    layers = [
        ("L1: Sai cấu trúc\n(SOF / Len)", [r["dec_us"] for r in sec_rows if r["test_group"] == "FAULT_INVALID" and r["case_type"] != "VALID_CMD" and r["dec_us"] > 0], C_GRAY),
        ("L1: Lỗi CRC-16\n(Nhiễu đường truyền)", [r["dec_us"] for r in sec_rows if r["test_group"] == "FAULT_CRC" and r["case_type"] != "VALID_CMD" and r["dec_us"] > 0], C_YELLOW),
        ("L2: Chống phát lại\n(Replay)", [r["dec_us"] for r in sec_rows if r["test_group"] == "ATTACK_REPLAY" and r["case_type"] != "VALID_CMD" and r["dec_us"] > 0], C_ORANGE),
        ("L3: Xác thực lỗi\n(AES-GCM Fail)", [r["dec_us"] for r in sec_rows if r["test_group"] == "ATTACK_AUTH" and r["case_type"] != "VALID_CMD" and r["dec_us"] > 0], C_RED),
        ("L4: Gói hợp lệ\n(Giải mã xong)", [r["dec_us"] for r in perf_rows if r["mode"] == "UAV2_SECURE" and r["cmd_ok"] == 1 and r["dec_us"] > 0], C_GREEN),
    ]

    x = np.arange(len(layers))
    labels = [item[0] for item in layers]
    means = [statistics.mean(item[1]) if item[1] else 0.0 for item in layers]
    cols = [item[2] for item in layers]

    fig, ax = plt.subplots(figsize=(7.8, 4.6))
    bars = ax.bar(x, means, width=0.52, color=cols)
    max_v = max(means, default=500.0)
    for b, v in zip(bars, means):
        ax.text(b.get_x() + b.get_width() / 2, v + max_v * 0.02, f"{v:.1f} µs", ha="center", va="bottom", fontsize=8.8)

    ax.set_xticks(x)
    ax.set_xticklabels(labels, fontsize=8.8)
    ax.set_ylabel("Thời gian xử lý trung bình trên UAV (µs)")
    ax.set_title("Thời gian xử lý trung bình của UAV theo 4 lớp bảo vệ", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.22)
    style_basic_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


def main():
    if not os.path.exists(CSV_PATH):
        raise FileNotFoundError(f"Khong tim thay {CSV_PATH}")

    perf_rows, sec_rows = load_perf_and_sec_data()
    if not perf_rows:
        raise ValueError("Khong co du lieu hieu nang trong CSV!")

    outputs = [
        (os.path.join(DOCS_DIR, "bieu_do_1_rtt_trung_binh.png"),         lambda p: plot_1_rtt_mean(perf_rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_2_rtt_p95.png"),                lambda p: plot_2_rtt_p95(perf_rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_3_overhead_kich_thuoc.png"),    lambda p: plot_3_byte_overhead(p)),
        (os.path.join(DOCS_DIR, "bieu_do_4_so_sanh_raw_vs_secure.png"),  lambda p: plot_4_ab_latency_overhead(perf_rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_5_thoi_gian_ma_hoa_giai_ma.png"), lambda p: plot_5_crypto_time(perf_rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_6_ket_qua_chan_tan_cong.png"),  lambda p: plot_6_security_rejection(sec_rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_7_thoi_gian_xu_ly_4_lop.png"),  lambda p: plot_7_layer_proc_time(perf_rows, sec_rows, p)),
    ]

    for path, fn in outputs:
        fn(path)
        print("Da ve:", path)


if __name__ == "__main__":
    main()
