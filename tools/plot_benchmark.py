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

# Phong cach Matplotlib / Excel co ban, 1 hinh = 1 bieu do don gian
plt.rcParams["font.family"] = "Arial"
plt.rcParams["font.size"] = 10
plt.rcParams["axes.linewidth"] = 0.8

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


def style_axes(ax):
    ax.grid(True, axis="y", linestyle="--", alpha=0.45, color="#CCCCCC")
    ax.set_axisbelow(True)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)


def load_rows():
    rows = []
    with open(CSV_PATH, "r", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append({
                "test_name": r["test_name"],
                "case_type": r["case_type"],
                "payload_len": int(r["payload_len"]),
                "frame_len": int(r["frame_len"]),
                "overhead_b": int(r["overhead_b"]),
                "enc_us": float(r["enc_us"]),
                "dec_us": float(r["dec_us"]),
                "rtt_ms": float(r["rtt_ms"]) if r["rtt_ms"] != "" else None,
                "uav_result": r["uav_result"],
                "pass": int(r["pass"]),
            })
    return rows


# BIEU DO 1: Do tre RTT trung binh va P95 theo kich thuoc Payload (tai 10 Hz)
def plot_1_latency(rows, out_path):
    sizes = [16, 32, 64, 128]
    means, p95s = [], []
    for s in sizes:
        rtts = [r["rtt_ms"] for r in rows if r["test_name"] == "VALID_CMD" and r["payload_len"] == s and r["rtt_ms"] is not None]
        means.append(statistics.mean(rtts) if rtts else 0.0)
        p95s.append(percentile(rtts, 95) if rtts else 0.0)

    x = np.arange(len(sizes))
    w = 0.34
    fig, ax = plt.subplots(figsize=(7.4, 4.5))
    ax.bar(x - w / 2, means, w, label="Độ trễ RTT trung bình (ms)", color=C_BLUE)
    ax.bar(x + w / 2, p95s,  w, label="Độ trễ RTT P95 (ms)", color=C_ORANGE)

    max_v = max(max(p95s, default=1.0), max(means, default=1.0))
    for xi, m, p95 in zip(x, means, p95s):
        ax.text(xi - w / 2, m + max_v * 0.02, f"{m:.2f}", ha="center", va="bottom", fontsize=8.8)
        ax.text(xi + w / 2, p95 + max_v * 0.02, f"{p95:.2f}", ha="center", va="bottom", fontsize=8.8)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload (Byte)")
    ax.set_ylabel("Thời gian khứ hồi RTT (ms)")
    ax.set_title("Độ trễ RTT trung bình và P95 tại tốc độ 10 Hz (Mục tiêu P95 <= 200 ms)", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.28)
    ax.legend(loc="upper left", fontsize=8.8)
    style_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# BIEU DO 2: Overhead kich thuoc goi (29 B co dinh vs 250 B ESP-NOW)
def plot_2_overhead(out_path):
    sizes = [16, 32, 64, 128]
    x = np.arange(len(sizes))
    fig, ax = plt.subplots(figsize=(7.4, 4.5))
    ax.bar(x, sizes, width=0.46, label="Payload ứng dụng (16 - 128 B)", color=C_BLUE)
    ax.bar(x, [13] * 4, bottom=sizes, width=0.46, label="Header + CRC-16 (13 B)", color=C_YELLOW)
    ax.bar(x, [16] * 4, bottom=[s + 13 for s in sizes], width=0.46, label="Thẻ xác thực GCM Tag (16 B)", color=C_ORANGE)

    ax.axhline(250, color=C_RED, linestyle="--", linewidth=1.3, label="Giới hạn gói ESP-NOW v1.0 (250 B)")

    for xi, s in zip(x, sizes):
        tot = s + 29
        pct = 100.0 * 29.0 / tot
        ax.text(xi, tot + 5, f"{tot} B\n(OH: {pct:.1f}%)", ha="center", va="bottom", fontsize=8.5)

    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes])
    ax.set_xlabel("Kích thước Payload ứng dụng")
    ax.set_ylabel("Tổng kích thước khung trên sóng (Byte)")
    ax.set_title("Kích thước khung truyền và Overhead cố định 29 Byte/gói", fontweight="bold", pad=10)
    ax.set_ylim(0, 295)
    ax.legend(loc="upper left", bbox_to_anchor=(0.0, 0.83), fontsize=8.5)
    style_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# BIEU DO 3: Ket qua chan loi & tan cong (Replay, CRC, Sua goi AEAD)
def plot_3_security(rows, out_path):
    tests = [
        ("REPLAY",      "Tấn công phát lại\n(Replay)"),
        ("CRC_ERROR",   "Lỗi đường truyền\n(CRC-16)"),
        ("AUTH_TAMPER", "Tấn công sửa gói\n(AES-GCM + AAD)"),
    ]
    labels, sent_vals, blk_vals = [], [], []
    for tname, lbl in tests:
        sub = [r for r in rows if r["test_name"] == tname]
        labels.append(lbl)
        sent_vals.append(len(sub))
        blk_vals.append(sum(r["pass"] for r in sub))

    x = np.arange(len(labels))
    w = 0.32
    fig, ax = plt.subplots(figsize=(7.2, 4.5))
    ax.bar(x - w / 2, sent_vals, w, label="Số gói lỗi / tấn công gửi đi", color=C_SKY)
    ax.bar(x + w / 2, blk_vals,  w, label="Số gói UAV phát hiện & chặn", color=C_GREEN)

    max_v = max(sent_vals, default=100)
    for xi, s, b in zip(x, sent_vals, blk_vals):
        pct = 100.0 * b / s if s else 0.0
        ax.text(xi - w / 2, s + 2, f"{s}", ha="center", va="bottom", fontsize=8.8)
        ax.text(xi + w / 2, b + 2, f"{b} ({pct:.0f}%)", ha="center", va="bottom", fontsize=8.8)

    ax.set_xticks(x)
    ax.set_xticklabels(labels)
    ax.set_ylabel("Số lượng gói tin (gói)")
    ax.set_title("Tỉ lệ phát hiện và từ chối gói lỗi / tấn công (Mục tiêu 100%)", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.35)
    ax.legend(loc="upper right", fontsize=8.5)
    style_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


# BIEU DO 4: Thoi gian xu ly trung binh tren UAV theo tung lop bao ve (us)
def plot_4_uav_layers(rows, out_path):
    layers = [
        ("Lớp 1: Lỗi CRC-16\n(Nhiễu sóng)", [r["dec_us"] for r in rows if r["test_name"] == "CRC_ERROR" and r["dec_us"] > 0], C_YELLOW),
        ("Lớp 2: Chống phát lại\n(Replay)", [r["dec_us"] for r in rows if r["test_name"] == "REPLAY" and r["dec_us"] > 0], C_ORANGE),
        ("Lớp 3: Sửa gói\n(AES-GCM lỗi)", [r["dec_us"] for r in rows if r["test_name"] == "AUTH_TAMPER" and r["dec_us"] > 0], C_RED),
        ("Lớp 4: Gói hợp lệ\n(Giải mã xong)", [r["dec_us"] for r in rows if r["test_name"] == "VALID_CMD" and r["dec_us"] > 0], C_GREEN),
    ]

    x = np.arange(len(layers))
    labels = [item[0] for item in layers]
    means = [statistics.mean(item[1]) if item[1] else 0.0 for item in layers]
    cols = [item[2] for item in layers]

    fig, ax = plt.subplots(figsize=(7.4, 4.5))
    bars = ax.bar(x, means, width=0.48, color=cols)
    max_v = max(means, default=500.0)
    for b, v in zip(bars, means):
        ax.text(b.get_x() + b.get_width() / 2, v + max_v * 0.025, f"{v:.1f} µs", ha="center", va="bottom", fontsize=9)

    ax.set_xticks(x)
    ax.set_xticklabels(labels, fontsize=9)
    ax.set_ylabel("Thời gian xử lý trung bình trên UAV (µs)")
    ax.set_title("Thời gian xử lý trung bình của UAV theo từng lớp bảo vệ", fontweight="bold", pad=10)
    ax.set_ylim(0, max_v * 1.24)
    style_axes(ax)
    plt.tight_layout()
    plt.savefig(out_path, dpi=180)
    plt.close(fig)


def main():
    if not os.path.exists(CSV_PATH):
        raise FileNotFoundError(f"Khong tim thay {CSV_PATH}")

    rows = load_rows()
    if not rows:
        raise ValueError("File CSV rong!")

    outputs = [
        (os.path.join(DOCS_DIR, "bieu_do_1_do_tre_rtt.png"),            lambda p: plot_1_latency(rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_2_overhead_goi_tin.png"),      lambda p: plot_2_overhead(p)),
        (os.path.join(DOCS_DIR, "bieu_do_3_ket_qua_chan_tan_cong.png"), lambda p: plot_3_security(rows, p)),
        (os.path.join(DOCS_DIR, "bieu_do_4_thoi_gian_xu_ly_uav.png"),   lambda p: plot_4_uav_layers(rows, p)),
    ]
    for path, fn in outputs:
        fn(path)
        print("Da ve:", path)


if __name__ == "__main__":
    main()
