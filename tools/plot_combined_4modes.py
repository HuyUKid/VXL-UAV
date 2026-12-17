"""Plot 4-mode comparison (SW_C, SW_ASM, HW_C, HW_ASM) at 60 m LOS."""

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

from plot_benchmark import C_BLUE, C_GREEN, C_ORANGE, C_RED, DOCS_DIR, style_axes

MODES = ["SW_C", "SW_ASM", "HW_C", "HW_ASM"]
MODE_COLORS = {
    "SW_C": C_RED,
    "SW_ASM": C_GREEN,
    "HW_C": C_ORANGE,
    "HW_ASM": C_BLUE,
}
MODE_LABELS = {
    "SW_C": "SW_C (C thuần, không ASM)",
    "SW_ASM": "SW_ASM (T-table + Shoup + Xtensa ASM)",
    "HW_C": "HW_C (AES HW + CRC C thuần)",
    "HW_ASM": "HW_ASM (AES HW + CRC Xtensa ASM)",
}


def read_csv_dicts(path):
    """Read a CSV file into a list of dicts."""
    with open(path, "r", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def plot_grouped_log(ax, sizes, by_mode, field, title, ylabel):
    """Draw grouped bars on log Y scale with rotated numeric labels."""
    x = np.arange(len(sizes))
    w = 0.19
    offsets = [-1.5 * w, -0.5 * w, 0.5 * w, 1.5 * w]
    all_vals = []
    for idx, m in enumerate(MODES):
        vals = [float(by_mode[(m, s)][field]) for s in sizes]
        all_vals.extend(vals)
        bars = ax.bar(x + offsets[idx], vals, w, color=MODE_COLORS[m], label=MODE_LABELS[m])
        for b, v in zip(bars, vals):
            lbl = f"{v:.0f}" if v >= 100 else f"{v:.1f}"
            ax.text(
                b.get_x() + b.get_width() / 2,
                v * 1.12,
                lbl,
                ha="center",
                va="bottom",
                fontsize=6.8,
                rotation=90,
            )
    ax.set_yscale("log")
    ax.set_ylim(max(50.0, min(all_vals) * 0.55), max(all_vals) * 3.8)
    ax.set_xticks(x)
    ax.set_xticklabels([f"{s} B" for s in sizes], fontsize=8.5)
    ax.set_xlabel("Kích thước payload (byte)")
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontweight="bold", pad=10)
    style_axes(ax)


def main():
    modes_sum = read_csv_dicts(os.path.join(DOCS_DIR, "uav2_combined_60m_LOS_modes_summary.csv"))
    micro = read_csv_dicts(os.path.join(DOCS_DIR, "uav2_combined_60m_LOS_micro.csv"))

    by_mode = {(r["mode"], int(r["payload_len"])): r for r in modes_sum}
    sizes = sorted(set(int(r["payload_len"]) for r in modes_sum))

    micro_map = {(r["mode"], int(r["payload_len"])): r for r in micro}
    m_sizes = sorted(set(int(r["payload_len"]) for r in micro))

    fig, axes = plt.subplots(1, 3, figsize=(16.8, 5.8))

    plot_grouped_log(
        axes[0],
        sizes,
        by_mode,
        "enc_mean_us",
        "GS (ESP32-S3): Mã hóa + đóng khung (60 m LOS)",
        "Thời gian (µs, thang log)",
    )
    axes[0].legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=7.4)

    plot_grouped_log(
        axes[1],
        sizes,
        by_mode,
        "dec_mean_us",
        "UAV (ESP32): Kiểm CRC + replay + giải mã (60 m LOS)",
        "Thời gian (µs, thang log)",
    )
    axes[1].legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=7.4)

    # Panel 3: CRC-16 Pure C vs Xtensa ASM (500 iters) + Warm CPU speedup annotation
    ax3 = axes[2]
    crc_c = [float(micro_map[("SW_C", s)]["crc_us"]) for s in m_sizes]
    crc_asm = [float(micro_map[("SW_ASM", s)]["crc_us"]) for s in m_sizes]
    x3 = np.arange(len(m_sizes))
    w3 = 0.34
    b_c = ax3.bar(x3 - w3 / 2, crc_c, w3, color=C_RED, label="CRC-16 C thuần (bit-by-bit)")
    b_a = ax3.bar(x3 + w3 / 2, crc_asm, w3, color=C_BLUE, label="CRC-16 LUT + Xtensa ASM")
    ymax3 = max(crc_c)
    ax3.set_ylim(0, ymax3 * 1.38)
    for xi, (bc, ba, vc, va) in enumerate(zip(b_c, b_a, crc_c, crc_asm)):
        ax3.text(bc.get_x() + bc.get_width() / 2, vc + ymax3 * 0.02, f"{vc:.1f}", ha="center", va="bottom", fontsize=7.8)
        ax3.text(ba.get_x() + ba.get_width() / 2, va + ymax3 * 0.02, f"{va:.2f}", ha="center", va="bottom", fontsize=7.8)
        ax3.text(xi, vc + ymax3 * 0.11, f"{vc / va:.1f}x", ha="center", va="bottom", fontsize=8.2, fontweight="bold", color="#1B7837")

    sw_c_221 = float(micro_map[("SW_C", 221)]["enc_us"])
    sw_a_221 = float(micro_map[("SW_ASM", 221)]["enc_us"])
    hw_c_221 = float(micro_map[("HW_C", 221)]["enc_us"])
    hw_a_221 = float(micro_map[("HW_ASM", 221)]["enc_us"])
    note = (
        f"Microbench GS (50 lần lặp, 221 B):\n"
        f"• SW_C {sw_c_221:.0f} µs -> SW_ASM {sw_a_221:.0f} µs ({sw_c_221 / sw_a_221:.1f}x)\n"
        f"• HW_C {hw_c_221:.0f} µs -> HW_ASM {hw_a_221:.0f} µs ({hw_c_221 / hw_a_221:.2f}x)"
    )
    ax3.text(
        0.03,
        0.72,
        note,
        transform=ax3.transAxes,
        fontsize=7.6,
        va="top",
        ha="left",
        bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8FAFC", edgecolor="#CBD5E1"),
    )
    ax3.set_xticks(x3)
    ax3.set_xticklabels([f"{s} B" for s in m_sizes], fontsize=8.5)
    ax3.set_xlabel("Kích thước payload (byte)")
    ax3.set_ylabel("Thời gian CRC-16 (µs)")
    ax3.set_title("CRC-16: C thuần vs Xtensa Assembly (GS)", fontweight="bold", pad=10)
    style_axes(ax3)
    ax3.legend(loc="upper left", frameon=True, facecolor="white", edgecolor="#DDDDDD", fontsize=7.6)

    fig.suptitle(
        "Biểu đồ 10: So sánh tổng hợp 4 chế độ (SW_C, SW_ASM, HW_C, HW_ASM) tại cự ly 60 m LOS",
        fontsize=12.2,
        fontweight="bold",
        y=0.98,
    )
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    out_path = os.path.join(DOCS_DIR, "bieu_do_10_so_sanh_4_che_do_asm.png")
    fig.savefig(out_path, dpi=300)
    plt.close(fig)
    print(f"Saved: {out_path}")


if __name__ == "__main__":
    main()
