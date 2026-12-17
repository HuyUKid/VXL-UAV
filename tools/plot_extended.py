"""Plot extended UAV-2 charts (distance, peripherals + RSSI, packet limit, RAM)."""

import csv
import os
import statistics
import sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

from plot_benchmark import (
    C_BLUE,
    C_GREEN,
    C_ORANGE,
    C_RED,
    C_SKY,
    DOCS_DIR,
    percentile,
    style_axes,
)


def read_csv_dicts(path):
    """Read a CSV file into a list of dicts."""
    with open(path, "r", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def plot_5_distance(out_path):
    """Plot RTT mean/P95 and packet loss across measured distances."""
    rows = [r for r in read_csv_dicts(os.path.join(DOCS_DIR, "uav2_distance_summary.csv")) if r["payload_scope"] == "ALL"]
    rows.sort(key=lambda r: (float(r["distance_m"]), r["run_id"]))

    dist_counts = {}
    for r in rows:
        k = (r["distance_m"], r["env"])
        dist_counts[k] = dist_counts.get(k, 0) + 1

    seen = {}
    labels, rtt_means, rtt_p95s, losses = [], [], [], []
    for r in rows:
        k = (r["distance_m"], r["env"])
        seen[k] = seen.get(k, 0) + 1
        suffix = f" (L{seen[k]})" if dist_counts[k] > 1 else ""
        labels.append(f"{r['distance_m']} m\n{r['env']}{suffix}")
        rtt_means.append(float(r["rtt_mean_ms"]) if r["rtt_mean_ms"] else 0.0)
        rtt_p95s.append(float(r["rtt_p95_ms"]) if r["rtt_p95_ms"] else 0.0)
        losses.append(float(r["loss_pct"]))

    x = np.arange(len(labels))
    w = 0.34
    fig, ax = plt.subplots(figsize=(8.2, 4.7))
    b1 = ax.bar(x - w / 2, rtt_means, w, label="RTT trung bình (ms)", color=C_BLUE)
    b2 = ax.bar(x + w / 2, rtt_p95s, w, label="RTT P95 (ms)", color=C_ORANGE)

    max_rtt = max(max(rtt_p95s, default=1.0), max(rtt_means, default=1.0))
    ax.set_ylim(0, max_rtt * 1.28)
    for bar, val in list(zip(b1, rtt_means)) + list(zip(b2, rtt_p95s)):
        ax.text(
            bar.get_x() + bar.get_width() / 2,
            val + max_rtt * 0.02,
            f"{val:.1f}",
            ha="center",
            va="bottom",
            fontsize=8.5,
        )

    ax.set_xticks(x)
    ax.set_xticklabels(labels)
    ax.set_ylabel("Độ trễ RTT (ms)")
    ax.set_title("Biểu đồ 5: Độ trễ RTT và tỉ lệ mất gói theo khoảng cách (200 gói VALID_CMD/mốc)", pad=12, fontweight="bold")
    style_axes(ax)

    ax2 = ax.twinx()
    ax2.plot(x, losses, color=C_RED, marker="o", linewidth=2.0, markersize=6, label="Tỉ lệ mất gói (%)")
    ax2.set_ylim(-10, 122)
    ax2.set_ylabel("Tỉ lệ mất gói (%)", color=C_RED)
    ax2.tick_params(axis="y", colors=C_RED)
    ax2.spines["top"].set_visible(False)
    for xi, lv in zip(x, losses):
        if lv >= 85:
            ax2.text(xi, lv + 4.5, f"{lv:.1f}%", color=C_RED, ha="center", va="bottom", fontsize=8.5, fontweight="bold")
        else:
            ax2.text(xi + 0.16, lv - 6.5, f"{lv:.1f}%", color=C_RED, ha="center", va="top", fontsize=8.5, fontweight="bold")

    h1, l1 = ax.get_legend_handles_labels()
    h2, l2 = ax2.get_legend_handles_labels()
    ax.legend(h1 + h2, l1 + l2, frameon=True, facecolor="white", edgecolor="#DDDDDD", loc="upper left")

    fig.tight_layout()
    fig.savefig(out_path, dpi=300)
    plt.close(fig)


def plot_6_peripherals(out_path):
    """Plot per-peripheral execution times and RSSI distribution at 20 m LOS."""
    rows = read_csv_dicts(os.path.join(DOCS_DIR, "uav2_profile_20m_LOS_periph.csv"))
    ok_rows = [r for r in rows if int(r["echo_ok"]) == 1]
    valid_rows = [r for r in rows if r["test_name"] == "VALID_CMD"]

    metrics = [
        ("Tạo payload (payload_us)", [float(r["payload_us"]) for r in valid_rows], C_SKY),
        ("LED RGB RMT (led_rmt_us)", [float(r["led_rmt_us"]) for r in rows], C_GREEN),
        ("UAV 4-lớp + giải mã (dec_us)", [float(r["dec_us"]) for r in ok_rows if float(r["dec_us"]) > 0], C_BLUE),
        ("API esp_now_send (tx_call_us)", [float(r["tx_call_us"]) for r in rows], C_SKY),
        ("AES-128-GCM + CRC (enc_us)", [float(r["enc_us"]) for r in rows], C_BLUE),
        ("USB-Serial printf (serial_us)", [float(r["serial_us"]) for r in rows], C_ORANGE),
        ("Chờ Echo sau TX CB (echo_wait_us)", [float(r["echo_wait_us"]) for r in ok_rows], C_ORANGE),
        ("Radio TX + MAC ACK (tx_cb_us)", [float(r["tx_cb_us"]) for r in rows], C_RED),
    ]
    names = [m[0] for m in metrics]
    means = [statistics.mean(m[1]) for m in metrics]
    p95s = [percentile(m[1], 95) for m in metrics]
    colors = [m[2] for m in metrics]

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12.2, 4.9), gridspec_kw={"width_ratios": [1.35, 1.0]})
    y = np.arange(len(names))
    ax1.barh(y, means, height=0.58, color=colors)
    ax1.set_xscale("log")
    ax1.set_xlim(50, max(means) * 4.5)
    ax1.set_yticks(y)
    ax1.set_yticklabels(names, fontsize=9)
    ax1.set_xlabel("Thời gian trung bình (µs, thang log)")
    ax1.set_title("Thời gian từng khối ngoại vi/gói tại 20 m", fontweight="bold")
    ax1.grid(True, axis="x", linestyle="--", alpha=0.45, color="#CCCCCC")
    ax1.set_axisbelow(True)
    ax1.spines["top"].set_visible(False)
    ax1.spines["right"].set_visible(False)
    for yi, m_val, p_val in zip(y, means, p95s):
        lbl = f"{m_val:.1f} µs (P95: {p_val:.0f})" if m_val < 1500 else f"{m_val/1000:.2f} ms (P95: {p_val/1000:.1f} ms)"
        ax1.text(m_val * 1.12, yi, lbl, va="center", fontsize=8.2)

    rssis = [int(r["rssi_dbm"]) for r in ok_rows if int(r["rssi_dbm"]) != 0]
    bins = np.arange(min(rssis) - 0.5, max(rssis) + 1.5, 1.0)
    ax2.hist(rssis, bins=bins, color=C_BLUE, edgecolor="white", alpha=0.9)
    rssi_mean = statistics.mean(rssis)
    ax2.axvline(rssi_mean, color=C_RED, linestyle="--", linewidth=1.8, label=f"TB: {rssi_mean:.1f} dBm")
    ax2.set_xlabel("Cường độ tín hiệu thu RSSI (dBm)")
    ax2.set_ylabel("Số gói phản hồi")
    ax2.set_title(f"Phân bố RSSI tại 20 m LOS (n = {len(rssis)} gói)", fontweight="bold")
    style_axes(ax2)
    ax2.legend(frameon=True, facecolor="white", edgecolor="#DDDDDD", loc="upper left")
    ax2.text(
        0.97, 0.88,
        f"Min: {min(rssis)} dBm\nMax: {max(rssis)} dBm",
        transform=ax2.transAxes, ha="right", va="top", fontsize=8.8,
        bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8F9FA", edgecolor="#DDDDDD"),
    )

    fig.suptitle(
        "Biểu đồ 6: Phân rã thời gian ngoại vi & RSSI tại 20 m LOS (Init: Wi-Fi+ESPNOW 116.2 ms | NVS 7.7 ms | NVS R/W 9.6 ms)",
        fontsize=10.5,
        fontweight="bold",
        y=0.98,
    )
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    fig.savefig(out_path, dpi=300)
    plt.close(fig)


def summarize_limit(path):
    """Return ordered payload sizes, success rates (%), mean enc_us, and mean dec_us."""
    rows = read_csv_dicts(path)
    sizes = sorted(set(int(r["payload_len"]) for r in rows))
    rates, encs, decs = [], [], []
    for sz in sizes:
        g = [r for r in rows if int(r["payload_len"]) == sz]
        ok = [r for r in g if int(r["echo_ok"]) == 1 and r["uav_result"] == "OK"]
        rates.append(100.0 * len(ok) / len(g))
        encs.append(statistics.mean(float(r["enc_us"]) for r in ok) if ok else None)
        decs.append(statistics.mean(float(r["dec_us"]) for r in ok if float(r["dec_us"]) > 0) if ok else None)
    return sizes, rates, encs, decs


def plot_7_limit(out_path):
    """Plot packet-size limit delivery rate (0.5m vs 20m) and crypto scaling."""
    sizes, rate_05, enc_05, dec_05 = summarize_limit(os.path.join(DOCS_DIR, "uav2_packet_limit.csv"))
    _, rate_20, _, _ = summarize_limit(os.path.join(DOCS_DIR, "uav2_profile_20m_LOS_limit.csv"))

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.6, 4.6))
    x = np.arange(len(sizes))
    w = 0.36
    ax1.bar(x - w / 2, rate_05, w, label="Tại bàn (0.5 m)", color=C_GREEN)
    ax1.bar(x + w / 2, rate_20, w, label="Ngoài thực địa (20 m LOS)", color=C_ORANGE)
    idx_221 = sizes.index(221)
    ax1.axvline(idx_221 + 0.5, color=C_RED, linestyle="--", linewidth=1.6, label="Trần 221 B payload (250 B khung)")
    ax1.set_xticks(x)
    ax1.set_xticklabels([str(s) for s in sizes], fontsize=8.8)
    ax1.set_ylim(0, 118)
    ax1.set_xlabel("Kích thước Payload (Byte)")
    ax1.set_ylabel("Tỉ lệ nhận thành công (%)")
    ax1.set_title("Tỉ lệ nhận thành công tới ngưỡng 250 B & vùng chặn", fontweight="bold")
    style_axes(ax1)
    ax1.legend(frameon=True, facecolor="white", edgecolor="#DDDDDD", loc="lower left", fontsize=8.5)

    valid_idx = [i for i, e in enumerate(enc_05) if e is not None]
    vx = [sizes[i] for i in valid_idx]
    ve = [enc_05[i] for i in valid_idx]
    vd = [dec_05[i] for i in valid_idx]
    ax2.plot(vx, ve, marker="o", linewidth=2.0, color=C_BLUE, label="GS Mã hóa + CRC (enc_us)")
    ax2.plot(vx, vd, marker="s", linewidth=2.0, color=C_GREEN, label="UAV 4-lớp + Giải mã (dec_us)")
    for xi, ei, di in zip(vx, ve, vd):
        ax2.text(xi, ei + 16, f"{ei:.0f}", ha="center", fontsize=8, color=C_BLUE)
        ax2.text(xi, di - 32, f"{di:.0f}", ha="center", fontsize=8, color=C_GREEN)
    ax2.set_ylim(180, max(ve) * 1.15)
    ax2.set_xlabel("Kích thước Payload hợp lệ (Byte)")
    ax2.set_ylabel("Thời gian xử lý (µs)")
    ax2.set_title("Thời gian AES-128-GCM theo kích thước (0.5 m)", fontweight="bold")
    style_axes(ax2)
    ax2.legend(frameon=True, facecolor="white", edgecolor="#DDDDDD", loc="upper left", fontsize=8.8)

    fig.suptitle("Biểu đồ 7: Khảo sát giới hạn kích thước gói tin (16 → 221 B hợp lệ, 222–240 B bị chặn BAD_LENGTH)", fontsize=10.5, fontweight="bold", y=0.98)
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    fig.savefig(out_path, dpi=300)
    plt.close(fig)


def plot_8_ram(out_path):
    """Plot dynamic Free Heap across lifecycle stages for GS (ESP32-S3) and UAV (ESP32)."""
    gs_rows = {r["stage"]: int(r["free_heap_b"]) / 1024.0 for r in read_csv_dicts(os.path.join(DOCS_DIR, "uav2_profile_20m_LOS_ram.csv"))}
    uav_rows = {r["stage"]: int(r["free_heap_b"]) / 1024.0 for r in read_csv_dicts(os.path.join(DOCS_DIR, "uav2_ram_stats.csv")) if r["node"] == "UAV"}

    stages = [
        ("BOOT", "Khởi động\n(BOOT)"),
        ("AFTER_WIFI_CRYPTO", "Sau bật Wi-Fi\n& Crypto"),
        ("AFTER_VALID", "Sau 200 gói\nVALID_CMD"),
        ("AFTER_ALL", "Sau toàn bộ\n580 gói"),
    ]
    gs_vals = [gs_rows[s[0]] for s in stages]
    uav_vals = [uav_rows.get(s[0], uav_rows["AFTER_LIMIT"]) for s in stages]

    x = np.arange(len(stages))
    w = 0.34
    fig, ax = plt.subplots(figsize=(8.2, 4.7))
    b1 = ax.bar(x - w / 2, gs_vals, w, label="Ground Station (ESP32-S3)", color=C_BLUE)
    b2 = ax.bar(x + w / 2, uav_vals, w, label="UAV Simulator (ESP32)", color=C_ORANGE)

    max_v = max(max(gs_vals), max(uav_vals))
    ax.set_ylim(0, max_v * 1.22)
    for bar, val in list(zip(b1, gs_vals)) + list(zip(b2, uav_vals)):
        ax.text(bar.get_x() + bar.get_width() / 2, val + 5, f"{val:.1f} KB", ha="center", va="bottom", fontsize=8.5)

    ax.set_xticks(x)
    ax.set_xticklabels([s[1] for s in stages])
    ax.set_ylabel("Free Heap còn trống (KB)")
    ax.set_title("Biểu đồ 8: RAM Heap động còn trống qua các giai đoạn (không rò rỉ bộ nhớ)", pad=12, fontweight="bold")
    style_axes(ax)
    ax.legend(frameon=True, facecolor="white", edgecolor="#DDDDDD", loc="upper right")
    ax.text(
        0.5, 0.05,
        f"Wi-Fi + ESP-NOW chiếm: GS ~{gs_vals[0]-gs_vals[1]:.1f} KB | UAV ~{uav_vals[0]-uav_vals[1]:.1f} KB  •  RAM tĩnh DRAM/DIRAM: GS 36.0 KB (.data+.bss) / UAV 34.1 KB",
        transform=ax.transAxes, ha="center", va="bottom", fontsize=8.3,
        bbox=dict(boxstyle="round,pad=0.35", facecolor="#F8F9FA", edgecolor="#DDDDDD"),
    )

    fig.tight_layout()
    fig.savefig(out_path, dpi=300)
    plt.close(fig)


def main():
    os.makedirs(DOCS_DIR, exist_ok=True)
    outputs = [
        (plot_5_distance, os.path.join(DOCS_DIR, "bieu_do_5_khoang_cach.png")),
        (plot_6_peripherals, os.path.join(DOCS_DIR, "bieu_do_6_thoi_gian_ngoai_vi.png")),
        (plot_7_limit, os.path.join(DOCS_DIR, "bieu_do_7_gioi_han_kich_thuoc.png")),
        (plot_8_ram, os.path.join(DOCS_DIR, "bieu_do_8_tieu_thu_ram.png")),
    ]
    for fn, path in outputs:
        fn(path)
        print(f"Saved: {path} ({os.path.getsize(path)} B)")


if __name__ == "__main__":
    main()
