"""Plot HW vs SW AES-128-GCM comparison chart (bieu_do_9_aes_hw_vs_sw.png)."""

import csv
import os
import sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

from plot_benchmark import C_BLUE, C_ORANGE, DOCS_DIR, style_axes


def read_csv_dicts(path):
    """Read a CSV file into a list of dicts."""
    with open(path, "r", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def main():
    summary = read_csv_dicts(os.path.join(DOCS_DIR, "uav2_aes_hw_vs_sw_summary.csv"))
    meta = read_csv_dicts(os.path.join(DOCS_DIR, "uav2_aes_hw_vs_sw_meta.csv"))

    plens = [int(r["payload_len"]) for r in summary]
    labels = [f"{p} B" for p in plens]
    hw_enc = [float(r["hw_enc_us"]) for r in summary]
    sw_enc = [float(r["sw_enc_us"]) for r in summary]
    spd_e = [float(r["enc_speedup_x"]) for r in summary]

    hw_dec = [float(r["hw_dec_us"]) for r in summary]
    sw_dec = [float(r["sw_dec_us"]) for r in summary]
    spd_d = [float(r["dec_speedup_x"]) for r in summary]

    hw_rtt = [float(r["hw_rtt_ms"]) for r in summary]
    sw_rtt = [float(r["sw_rtt_ms"]) for r in summary]

    x = np.arange(len(plens))
    w = 0.36
    fig, axes = plt.subplots(1, 3, figsize=(16.0, 5.6))

    # Panel 1: GS Encrypt + Pack (ESP32-S3)
    ax1 = axes[0]
    b1 = ax1.bar(x - w / 2, hw_enc, w, label="HW AES (ESP32-S3 + GDMA)", color=C_BLUE)
    b2 = ax1.bar(x + w / 2, sw_enc, w, label="SW AES (mbedTLS phần mềm)", color=C_ORANGE)
    ymax1 = max(max(sw_enc), max(hw_enc))
    ax1.set_ylim(0, ymax1 * 1.28)
    for xi, (bh, bs, vh, vs, sp) in enumerate(zip(b1, b2, hw_enc, sw_enc, spd_e)):
        ax1.text(bh.get_x() + bh.get_width() / 2, vh + ymax1 * 0.015, f"{vh:.0f}", ha="center", va="bottom", fontsize=7.5)
        ax1.text(bs.get_x() + bs.get_width() / 2, vs + ymax1 * 0.015, f"{vs:.0f}", ha="center", va="bottom", fontsize=7.5)
        top_y = max(vh, vs) + ymax1 * 0.085
        sp_color = "#1B7837" if sp >= 1.0 else "#B2182B"
        ax1.text(xi, top_y, f"{sp:.2f}x", ha="center", va="bottom", fontsize=8.0, fontweight="bold", color=sp_color)
    ax1.set_xticks(x)
    ax1.set_xticklabels(labels, fontsize=8.5)
    ax1.set_xlabel("Kích thước payload (byte)")
    ax1.set_ylabel("Thời gian (µs)")
    ax1.set_title("GS (ESP32-S3): Mã hóa + đóng khung", fontweight="bold", pad=10)
    style_axes(ax1)
    ax1.legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=8.0)

    # Panel 2: UAV Unpack + Decrypt (ESP32)
    ax2 = axes[1]
    b3 = ax2.bar(x - w / 2, hw_dec, w, label="HW AES (ESP32 AES engine)", color=C_BLUE)
    b4 = ax2.bar(x + w / 2, sw_dec, w, label="SW AES (mbedTLS phần mềm)", color=C_ORANGE)
    ymax2 = max(max(sw_dec), max(hw_dec))
    ax2.set_ylim(0, ymax2 * 1.28)
    for xi, (bh, bs, vh, vs, sp) in enumerate(zip(b3, b4, hw_dec, sw_dec, spd_d)):
        ax2.text(bh.get_x() + bh.get_width() / 2, vh + ymax2 * 0.015, f"{vh:.0f}", ha="center", va="bottom", fontsize=7.5)
        ax2.text(bs.get_x() + bs.get_width() / 2, vs + ymax2 * 0.015, f"{vs:.0f}", ha="center", va="bottom", fontsize=7.5)
        top_y = max(vh, vs) + ymax2 * 0.085
        ax2.text(xi, top_y, f"{sp:.2f}x", ha="center", va="bottom", fontsize=8.0, fontweight="bold", color="#1B7837")
    ax2.set_xticks(x)
    ax2.set_xticklabels(labels, fontsize=8.5)
    ax2.set_xlabel("Kích thước payload (byte)")
    ax2.set_ylabel("Thời gian (µs)")
    ax2.set_title("UAV (ESP32): Kiểm CRC + replay + giải mã", fontweight="bold", pad=10)
    style_axes(ax2)
    ax2.legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=8.0)

    # Panel 3: RTT Mean + Init/Flash summary
    ax3 = axes[2]
    ax3.plot(x, hw_rtt, marker="o", linewidth=2.2, markersize=6, color=C_BLUE, label="HW AES RTT TB (ms)")
    ax3.plot(x, sw_rtt, marker="s", linewidth=2.2, markersize=6, color=C_ORANGE, label="SW AES RTT TB (ms)")
    ymax3 = max(max(sw_rtt), max(hw_rtt))
    ax3.set_ylim(0, ymax3 * 1.38)
    for xi, (vh, vs) in enumerate(zip(hw_rtt, sw_rtt)):
        if vs >= vh:
            ax3.text(xi, vs + ymax3 * 0.03, f"{vs:.2f}", ha="center", va="bottom", fontsize=7.5, color=C_ORANGE)
            ax3.text(xi, vh - ymax3 * 0.045, f"{vh:.2f}", ha="center", va="top", fontsize=7.5, color=C_BLUE)
        else:
            ax3.text(xi, vh + ymax3 * 0.03, f"{vh:.2f}", ha="center", va="bottom", fontsize=7.5, color=C_BLUE)
            ax3.text(xi, vs - ymax3 * 0.045, f"{vs:.2f}", ha="center", va="top", fontsize=7.5, color=C_ORANGE)

    gs_hw = next((r for r in meta if r["mode"] == "HW" and r["node"] == "GS"), {})
    gs_sw = next((r for r in meta if r["mode"] == "SW" and r["node"] == "GS"), {})
    uav_hw = next((r for r in meta if r["mode"] == "HW" and r["node"] == "UAV"), {})
    uav_sw = next((r for r in meta if r["mode"] == "SW" and r["node"] == "UAV"), {})
    note_txt = (
        f"Init AES_CTX: HW {gs_hw.get('crypto_init_us','?')} µs vs SW {gs_sw.get('crypto_init_us','?')} µs (4.18x)\n"
        f"Flash tiết kiệm (HW vs SW): GS -{(int(gs_sw.get('flash_b',0))-int(gs_hw.get('flash_b',0)))/1024:.1f} KB, "
        f"UAV -{(int(uav_sw.get('flash_b',0))-int(uav_hw.get('flash_b',0)))/1024:.1f} KB\n"
        f"Chênh lệch RTT gồm jitter sóng ~1–2 ms"
    )
    ax3.text(
        0.03,
        0.04,
        note_txt,
        transform=ax3.transAxes,
        fontsize=7.6,
        va="bottom",
        ha="left",
        bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8FAFC", edgecolor="#CBD5E1"),
    )
    ax3.set_xticks(x)
    ax3.set_xticklabels(labels, fontsize=8.5)
    ax3.set_xlabel("Kích thước payload (byte)")
    ax3.set_ylabel("Độ trễ khứ hồi RTT (ms)")
    ax3.set_title("RTT toàn tuyến theo chế độ AES", fontweight="bold", pad=10)
    style_axes(ax3)
    ax3.legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=8.0)

    fig.suptitle(
        "Biểu đồ 9: So sánh hiệu năng AES-128-GCM Phần cứng (HW) vs Phần mềm (SW) trên ESP32-S3 & ESP32",
        fontsize=12.2,
        fontweight="bold",
        y=0.98,
    )
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    out_path = os.path.join(DOCS_DIR, "bieu_do_9_aes_hw_vs_sw.png")
    fig.savefig(out_path, dpi=300)
    plt.close(fig)
    print(f"Saved: {out_path}")


if __name__ == "__main__":
    main()
