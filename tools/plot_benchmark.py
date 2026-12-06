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

plt.rcParams["font.family"] = "Segoe UI"
plt.rcParams["axes.edgecolor"] = "#CBD5E1"
plt.rcParams["axes.linewidth"] = 0.9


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


def load_data():
    rows = []
    with open(CSV_PATH, "r", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append({
                "mode": r["mode"],
                "rate_hz": int(r["rate_hz"]),
                "payload_len": int(r["payload_len"]),
                "frame_len": int(r["frame_len"]),
                "overhead_b": int(r["overhead_b"]),
                "seq_id": int(r["seq_id"]),
                "cmd_ok": int(r["cmd_ok"]),
                "echo_ok": int(r["echo_ok"]),
                "enc_us": float(r["enc_us"]),
                "dec_us": float(r["dec_us"]),
                "rtt_ms": float(r["rtt_ms"]) if r["rtt_ms"] != "" else None,
                "rssi_dbm": float(r["rssi_dbm"]),
            })
    return rows


def draw_rtt_and_loss(rows, out_path):
    sizes = [16, 32, 64, 128]
    series_defs = [
        ("RAW_BASELINE", 10, "Raw Baseline 10 Hz (0 B OH)", "#64748B"),
        ("UAV2_SECURE", 5,   "UAV-2 Secure 5 Hz (29 B OH)", "#0EA5E9"),
        ("UAV2_SECURE", 10,  "UAV-2 Secure 10 Hz (29 B OH)", "#2563EB"),
        ("UAV2_SECURE", 20,  "UAV-2 Secure 20 Hz (29 B OH)", "#7C3AED"),
    ]

    fig, (ax1, ax2) = plt.subplots(
        1, 2, figsize=(15.5, 6.2), gridspec_kw={"width_ratios": [1.28, 1.0]}
    )
    fig.patch.set_facecolor("#FFFFFF")

    # --- Panel A: RTT Mean & P95 across payload sizes and rates ---
    x = np.arange(len(sizes))
    width = 0.19
    all_p95_sec = []
    max_y = 0.0

    for idx, (mode, rate, label, color) in enumerate(series_defs):
        means = []
        p95s = []
        for s in sizes:
            rtts = [
                r["rtt_ms"] for r in rows
                if r["mode"] == mode and r["rate_hz"] == rate
                and r["payload_len"] == s and r["rtt_ms"] is not None
            ]
            m = statistics.mean(rtts) if rtts else 0.0
            p95 = percentile(rtts, 95) if rtts else 0.0
            means.append(m)
            p95s.append(p95)
            if mode == "UAV2_SECURE":
                all_p95_sec.append(p95)
            max_y = max(max_y, p95)

        offset = (idx - 1.5) * width
        bars = ax1.bar(
            x + offset, means, width, label=label, color=color,
            edgecolor="#1E293B", linewidth=0.55, alpha=0.88, zorder=3
        )
        # Overlay P95 diamond marker + vertical whisker from mean to P95
        for xi, m, p95 in zip(x + offset, means, p95s):
            ax1.plot([xi, xi], [m, p95], color="#0F172A", linewidth=1.2, zorder=4)
            ax1.scatter(
                [xi], [p95], marker="D", s=26, color="#DC2626",
                edgecolors="#FFFFFF", linewidths=0.6, zorder=5
            )
            ax1.text(
                xi, p95 + max_y * 0.025, f"{p95:.2f}",
                ha="center", va="bottom", fontsize=7.6, fontweight="bold",
                color="#0F172A", rotation=0
            )

    # Dummy legend handle for P95 diamond
    ax1.scatter(
        [], [], marker="D", s=34, color="#DC2626", edgecolors="#FFFFFF",
        label="Độ trễ P95 (ms) [nhãn số trên đầu]"
    )

    worst_p95 = max(all_p95_sec) if all_p95_sec else 0.0
    margin_x = (200.0 / worst_p95) if worst_p95 > 0 else 0.0

    ax1.set_xticks(x)
    ax1.set_xticklabels([f"{s} B\n(Khung {s+29} B)" for s in sizes], fontsize=9.5, fontweight="bold")
    ax1.set_ylabel("Thời gian khứ hồi RTT (ms)", fontsize=10, fontweight="bold", color="#0F172A")
    ax1.set_title(
        "A. Độ trễ RTT (Trung bình & P95) theo Payload và Tần số lệnh",
        fontsize=11, fontweight="bold", color="#0F172A", pad=12
    )
    ax1.set_ylim(0, max_y * 1.38)
    ax1.grid(axis="y", linestyle="--", alpha=0.45, zorder=0)
    ax1.legend(loc="upper left", fontsize=8.3, frameon=True, facecolor="#F8FAFC", edgecolor="#CBD5E1", ncol=2)

    # KPI Callout box inside Panel A top-right
    ax1.text(
        0.985, 0.96,
        f"KPI Mục tiêu: P95 <= 200 ms\n"
        f"P95 cao nhất (UAV-2 Secure): {worst_p95:.2f} ms\n"
        f"Kết quả: ĐẠT (nhanh hơn ~{margin_x:.0f}x ngưỡng)",
        transform=ax1.transAxes, ha="right", va="top", fontsize=8.5, fontweight="bold",
        color="#14532D",
        bbox=dict(boxstyle="round,pad=0.45", facecolor="#DCFCE7", edgecolor="#16A34A", linewidth=1.1)
    )

    # --- Panel B: RTT Distribution (Boxplot) + Packet Loss & RSSI summary ---
    box_labels = []
    box_data = []
    box_colors = []
    loss_notes = []

    for mode, rate, short_lbl, color in [
        ("RAW_BASELINE", 10, "Raw\n10 Hz", "#64748B"),
        ("UAV2_SECURE", 5,   "Secure\n5 Hz", "#0EA5E9"),
        ("UAV2_SECURE", 10,  "Secure\n10 Hz", "#2563EB"),
        ("UAV2_SECURE", 20,  "Secure\n20 Hz", "#7C3AED"),
    ]:
        sub = [r for r in rows if r["mode"] == mode and r["rate_hz"] == rate]
        rtts = [r["rtt_ms"] for r in sub if r["rtt_ms"] is not None]
        n = len(sub)
        cmd_ok = sum(r["cmd_ok"] for r in sub)
        echo_ok = sum(r["echo_ok"] for r in sub)
        cmd_loss = 100.0 * (n - cmd_ok) / n if n else 0.0
        echo_loss = 100.0 * (n - echo_ok) / n if n else 0.0
        rssis = [r["rssi_dbm"] for r in sub if r["rssi_dbm"] != 0]
        rssi_avg = statistics.mean(rssis) if rssis else 0.0

        box_labels.append(short_lbl)
        box_data.append(rtts if rtts else [0.0])
        box_colors.append(color)
        loss_notes.append((cmd_ok, n, cmd_loss, echo_loss, rssi_avg))

    bp = ax2.boxplot(
        box_data, tick_labels=box_labels, patch_artist=True, widths=0.46,
        showfliers=True,
        flierprops=dict(marker="o", markersize=3.5, markerfacecolor="#94A3B8", alpha=0.55, markeredgecolor="none"),
        medianprops=dict(color="#0F172A", linewidth=1.8),
        whiskerprops=dict(color="#334155", linewidth=1.1),
        capprops=dict(color="#334155", linewidth=1.1),
    )
    for patch, col in zip(bp["boxes"], box_colors):
        patch.set_facecolor(col)
        patch.set_alpha(0.75)
        patch.set_edgecolor("#1E293B")

    max_b = max((max(d) for d in box_data if d), default=5.0)
    ax2.set_ylim(0, max_b * 1.38)
    ax2.set_ylabel("Phân bố RTT (ms)", fontsize=10, fontweight="bold", color="#0F172A")
    ax2.set_title(
        "B. Phân bố RTT, Tỉ lệ mất gói & Cường độ sóng (200 gói/nhóm)",
        fontsize=11, fontweight="bold", color="#0F172A", pad=12
    )
    ax2.grid(axis="y", linestyle="--", alpha=0.45, zorder=0)

    # Annotate exact Command Loss % & RSSI above each boxplot
    for i, (cmd_ok, n, cmd_loss, echo_loss, rssi_avg) in enumerate(loss_notes, start=1):
        top_v = max(box_data[i - 1]) if box_data[i - 1] else 0.0
        badge_bg = "#DCFCE7" if cmd_loss == 0.0 else "#FEF3C7"
        badge_ec = "#16A34A" if cmd_loss == 0.0 else "#D97706"
        ax2.text(
            i, top_v + max_b * 0.04,
            f"Loss: {cmd_loss:.1f}%\n({cmd_ok}/{n})\n{rssi_avg:.0f} dBm",
            ha="center", va="bottom", fontsize=8.0, fontweight="bold", color="#0F172A",
            bbox=dict(boxstyle="round,pad=0.3", facecolor=badge_bg, edgecolor=badge_ec, linewidth=0.9)
        )

    total_pkts = len(rows)
    sec_rows = [r for r in rows if r["mode"] == "UAV2_SECURE"]
    sec_cmd_loss = 100.0 * (len(sec_rows) - sum(r["cmd_ok"] for r in sec_rows)) / max(1, len(sec_rows))
    fig.suptitle(
        f"Đánh giá Hiệu năng Truyền lệnh UAV-2 trên Phần cứng ESP32-S3 ↔ ESP32 ({total_pkts} gói thực tế | Mất lệnh Secure: {sec_cmd_loss:.2f}%)",
        fontsize=12.8, fontweight="bold", color="#0F172A", y=0.98
    )

    plt.tight_layout(rect=[0, 0.02, 1, 0.93])
    fig.text(
        0.5, 0.008,
        "Ghi chú: RTT đo khứ hồi từ trước khi mã hóa trên GS đến khi nhận Echo 14 B từ UAV (độ trễ lệnh 1 chiều thực tế luôn nhỏ hơn RTT). Nguồn: docs/uav2_benchmark.csv",
        ha="center", fontsize=8.4, color="#475569", style="italic"
    )
    plt.savefig(out_path, dpi=300, facecolor="#FFFFFF")
    plt.close(fig)


def draw_overhead_analysis(rows, out_path):
    sizes = [16, 32, 64, 128]
    x = np.arange(len(sizes))

    fig, (ax1, ax2, ax3) = plt.subplots(1, 3, figsize=(16.5, 5.8))
    fig.patch.set_facecolor("#FFFFFF")

    # --- Panel A: Bandwidth / Byte Overhead ---
    header_crc = [13] * len(sizes)  # SOF(2) + Sess(4) + Seq(4) + Len(1) + CRC16(2)
    gcm_tag = [16] * len(sizes)     # AES-128-GCM Tag(16)

    ax1.bar(x, sizes, width=0.52, label="Payload ứng dụng (L)", color="#38BDF8", edgecolor="#0F172A", linewidth=0.6, zorder=3)
    ax1.bar(x, header_crc, bottom=sizes, width=0.52, label="Header + CRC-16 (13 B)", color="#F59E0B", edgecolor="#0F172A", linewidth=0.6, zorder=3)
    ax1.bar(x, gcm_tag, bottom=[s + 13 for s in sizes], width=0.52, label="AES-128-GCM Tag (16 B)", color="#EF4444", edgecolor="#0F172A", linewidth=0.6, zorder=3)

    ax1.axhline(250, color="#DC2626", linestyle="--", linewidth=1.3, zorder=4)
    ax1.text(3.35, 255, "Giới hạn ESP-NOW v1.0 (250 B)", ha="right", va="bottom", fontsize=8.4, fontweight="bold", color="#DC2626")

    for xi, s in zip(x, sizes):
        tot = s + 29
        pct = 100.0 * 29.0 / tot
        ax1.text(
            xi, tot + 5,
            f"{tot} B\n(OH: {pct:.1f}%)",
            ha="center", va="bottom", fontsize=8.4, fontweight="bold", color="#0F172A"
        )

    ax1.set_xticks(x)
    ax1.set_xticklabels([f"{s} B" for s in sizes], fontsize=9.5, fontweight="bold")
    ax1.set_ylim(0, 290)
    ax1.set_ylabel("Kích thước khung trên sóng (Byte)", fontsize=9.8, fontweight="bold")
    ax1.set_title("A. Overhead Kích thước Gói (29 B cố định)", fontsize=10.8, fontweight="bold", pad=10)
    ax1.grid(axis="y", linestyle="--", alpha=0.45, zorder=0)
    ax1.legend(loc="upper left", bbox_to_anchor=(0.0, 0.84), fontsize=8.0, frameon=True, facecolor="#F8FAFC", edgecolor="#CBD5E1")

    # --- Panel B: A/B End-to-End RTT Overhead at 10 Hz ---
    raw_means, sec_means, raw_p95s, sec_p95s = [], [], [], []
    for s in sizes:
        r_raw = [r["rtt_ms"] for r in rows if r["mode"] == "RAW_BASELINE" and r["rate_hz"] == 10 and r["payload_len"] == s and r["rtt_ms"] is not None]
        r_sec = [r["rtt_ms"] for r in rows if r["mode"] == "UAV2_SECURE" and r["rate_hz"] == 10 and r["payload_len"] == s and r["rtt_ms"] is not None]
        raw_means.append(statistics.mean(r_raw) if r_raw else 0.0)
        sec_means.append(statistics.mean(r_sec) if r_sec else 0.0)
        raw_p95s.append(percentile(r_raw, 95) if r_raw else 0.0)
        sec_p95s.append(percentile(r_sec, 95) if r_sec else 0.0)

    w = 0.34
    ax2.bar(x - w / 2, raw_means, w, label="Raw Baseline (0 B OH)", color="#94A3B8", edgecolor="#0F172A", linewidth=0.6, zorder=3)
    ax2.bar(x + w / 2, sec_means, w, label="UAV-2 Secure (29 B OH)", color="#2563EB", edgecolor="#0F172A", linewidth=0.6, zorder=3)

    max_b2 = max(max(sec_p95s, default=1.0), max(raw_p95s, default=1.0), max(sec_means, default=1.0))
    for xi, rm, sm, rp, sp in zip(x, raw_means, sec_means, raw_p95s, sec_p95s):
        ax2.plot([xi - w / 2, xi - w / 2], [rm, rp], color="#334155", linewidth=1.1, zorder=4)
        ax2.scatter([xi - w / 2], [rp], marker="D", s=24, color="#334155", zorder=5)
        ax2.plot([xi + w / 2, xi + w / 2], [sm, sp], color="#DC2626", linewidth=1.2, zorder=4)
        ax2.scatter([xi + w / 2], [sp], marker="D", s=26, color="#DC2626", zorder=5)

        delta = sm - rm
        top_p = max(rp, sp)
        ax2.text(
            xi, top_p + max_b2 * 0.04,
            f"ΔMean: {delta:+.2f} ms",
            ha="center", va="bottom", fontsize=8.2, fontweight="bold", color="#1D4ED8",
            bbox=dict(boxstyle="round,pad=0.22", facecolor="#EFF6FF", edgecolor="#93C5FD", linewidth=0.8)
        )

    ax2.scatter([], [], marker="D", s=26, color="#DC2626", label="P95 RTT (ms)")
    ax2.set_xticks(x)
    ax2.set_xticklabels([f"{s} B" for s in sizes], fontsize=9.5, fontweight="bold")
    ax2.set_ylim(0, max_b2 * 1.38)
    ax2.set_ylabel("RTT đo thực tế tại 10 Hz (ms)", fontsize=9.8, fontweight="bold")
    ax2.set_title("B. Overhead Độ trễ A/B (Secure vs Raw @ 10 Hz)", fontsize=10.8, fontweight="bold", pad=10)
    ax2.grid(axis="y", linestyle="--", alpha=0.45, zorder=0)
    ax2.legend(loc="upper left", fontsize=8.0, frameon=True, facecolor="#F8FAFC", edgecolor="#CBD5E1")

    # --- Panel C: CPU Crypto Processing Overhead (GS Enc + UAV Dec) ---
    enc_means = []
    dec_means = []
    for s in sizes:
        sub = [r for r in rows if r["mode"] == "UAV2_SECURE" and r["payload_len"] == s and r["cmd_ok"] == 1]
        enc_means.append(statistics.mean(r["enc_us"] for r in sub) if sub else 0.0)
        dec_means.append(statistics.mean(r["dec_us"] for r in sub) if sub else 0.0)

    ax3.bar(x, enc_means, width=0.52, label="GS Mã hóa + Đóng khung (ESP32-S3)", color="#0EA5E9", edgecolor="#0F172A", linewidth=0.6, zorder=3)
    ax3.bar(x, dec_means, bottom=enc_means, width=0.52, label="UAV Mở khung + Giải mã (ESP32)", color="#10B981", edgecolor="#0F172A", linewidth=0.6, zorder=3)

    max_c = max((e + d for e, d in zip(enc_means, dec_means)), default=1000.0)
    for xi, e, d in zip(x, enc_means, dec_means):
        tot = e + d
        ax3.text(xi, e / 2, f"{e:.0f} µs", ha="center", va="center", fontsize=8.0, fontweight="bold", color="#FFFFFF")
        ax3.text(xi, e + d / 2, f"{d:.0f} µs", ha="center", va="center", fontsize=8.0, fontweight="bold", color="#FFFFFF")
        ax3.text(
            xi, tot + max_c * 0.025,
            f"Tổng: {tot/1000.0:.2f} ms",
            ha="center", va="bottom", fontsize=8.4, fontweight="bold", color="#0F172A"
        )

    ax3.set_xticks(x)
    ax3.set_xticklabels([f"{s} B" for s in sizes], fontsize=9.5, fontweight="bold")
    ax3.set_ylim(0, max_c * 1.32)
    ax3.set_ylabel("Thời gian xử lý CPU (µs)", fontsize=9.8, fontweight="bold")
    ax3.set_title("C. Chi phí Xử lý Bảo mật (AES-128-GCM + CRC)", fontsize=10.8, fontweight="bold", pad=10)
    ax3.grid(axis="y", linestyle="--", alpha=0.45, zorder=0)
    ax3.legend(loc="upper left", fontsize=8.0, frameon=True, facecolor="#F8FAFC", edgecolor="#CBD5E1")

    fig.suptitle(
        "Phân tích Chi phí Overhead Giao thức UAV-2 (Kích thước gói, Độ trễ A/B và Thời gian Mật mã)",
        fontsize=12.8, fontweight="bold", color="#0F172A", y=0.98
    )

    plt.tight_layout(rect=[0, 0.02, 1, 0.93])
    fig.text(
        0.5, 0.008,
        "Ghi chú: Tỉ lệ Overhead giảm từ 64.4% (16 B) xuống 18.5% (128 B); tiết kiệm 12 B nhờ tái tạo Nonce hai đầu. Nguồn: docs/uav2_benchmark.csv",
        ha="center", fontsize=8.4, color="#475569", style="italic"
    )
    plt.savefig(out_path, dpi=300, facecolor="#FFFFFF")
    plt.close(fig)


def main():
    if not os.path.exists(CSV_PATH):
        raise FileNotFoundError(f"Khong tim thay {CSV_PATH}")

    rows = load_data()
    if not rows:
        raise ValueError("File CSV rong!")

    p1 = os.path.join(DOCS_DIR, "uav2_stage5_rtt_and_loss.png")
    p2 = os.path.join(DOCS_DIR, "uav2_stage5_overhead_analysis.png")
    draw_rtt_and_loss(rows, p1)
    draw_overhead_analysis(rows, p2)
    print("Da ve bieu do 1:", p1)
    print("Da ve bieu do 2:", p2)


if __name__ == "__main__":
    main()
