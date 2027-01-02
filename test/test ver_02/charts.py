"""Charts for real measurements from the second test suite."""

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

from measurements import SWEEP_MILESTONES


BLUE, ORANGE, RED, GREEN = "#4472C4", "#ED7D31", "#C0504D", "#70AD47"
LOSS_LABEL = "Tỉ lệ mất gói"


def save(fig, output):
    fig.savefig(output, dpi=160, facecolor="white")
    plt.close(fig)


def distance_charts(rows, details, output):
    fig, ax = plt.subplots(figsize=(max(9, len(rows) * 0.95), 5), layout="constrained")
    positions = range(len(rows))
    labels = [f"{r['distance_m']:g} m\n#{r['session']}" for r in rows]
    average = ax.bar([x - .19 for x in positions], [r["rtt_mean_ms"] or 0 for r in rows],
                     .38, color=BLUE, label="RTT trung bình")
    p95 = ax.bar([x + .19 for x in positions], [r["rtt_p95_ms"] or 0 for r in rows],
                 .38, color=ORANGE, label="RTT P95")
    for x, row in zip(positions, rows):
        if row["rtt_mean_ms"] is None:
            ax.annotate("—", (x, 0), xytext=(0, 5), textcoords="offset points", ha="center")
        if row["status"] != "COMPLETE":
            labels[x] += " *"
    loss_ax = ax.twinx()
    loss_ax.plot(positions, [r["loss_pct"] for r in rows], color=RED, marker="o", label=LOSS_LABEL)
    loss_ax.set(ylabel=f"{LOSS_LABEL} (%)", ylim=(-5, 108))
    if len(rows) <= 12:
        for bars, key in ((average, "rtt_mean_ms"), (p95, "rtt_p95_ms")):
            display = [f"{row[key]:.1f}" if row[key] is not None else "" for row in rows]
            ax.bar_label(bars, labels=display, padding=3, fontsize=8)
        for x, row in zip(positions, rows):
            loss = row["loss_pct"]
            if loss is not None:
                loss_ax.annotate(f"{loss:.1f}%", (x, loss), xytext=(5, 6), ha="left",
                                 textcoords="offset points", color=RED, fontsize=8)
    ax.margins(y=.14)
    ax.set(xticks=list(positions), xticklabels=labels, ylabel="RTT (ms)",
           title="Độ trễ và tỉ lệ mất gói theo khoảng cách")
    if len(rows) == 1:
        ax.set_xlim(-1.25, 1.25)
    ax.set_axisbelow(True)
    ax.grid(axis="y", linestyle=":", alpha=.5)
    first, first_labels = ax.get_legend_handles_labels()
    second, second_labels = loss_ax.get_legend_handles_labels()
    ax.legend(first + second, first_labels + second_labels, loc="upper left")
    save(fig, output / "01_distance.png")

    for row in rows:
        groups = [group for group in details if group["session"] == row["session"]]
        payload_chart(row, groups, output / f"02_payload_session_{row['session']}.png")

def grouped_bars(axis, rows, specs, decimals=1):
    positions = range(len(rows))
    width = .72 / len(specs)
    for index, (key, label, color) in enumerate(specs):
        values = [row[key] for row in rows]
        offsets = [x + (index - (len(specs) - 1) / 2) * width for x in positions]
        bars = axis.bar(offsets, [value if value is not None else 0 for value in values],
                        width * .92, color=color, label=label)
        text = ["—" if value is None else f"{value:.{decimals}f}" for value in values]
        axis.bar_label(bars, labels=text, padding=3, fontsize=8)
    axis.margins(y=.18)
    axis.set_axisbelow(True)
    axis.grid(axis="y", linestyle=":", alpha=.5)


def payload_chart(row, groups, output):
    fig, axes = plt.subplots(1, 3, figsize=(13, 4.4), layout="constrained")
    fig.suptitle(f"{row['distance_m']:g} m · phiên {row['session']} · Kết quả theo payload", weight="bold")
    grouped_bars(axes[0], groups, (("enc_mean_us", "ENC", BLUE), ("dec_mean_us", "DEC", ORANGE)))
    grouped_bars(axes[1], groups, (("rtt_mean_ms", "TB", BLUE), ("rtt_p50_ms", "P50", GREEN),
                                  ("rtt_p95_ms", "P95", ORANGE)))
    grouped_bars(axes[2], groups, (("loss_pct", LOSS_LABEL, RED),))
    axes[0].set(title="Thời gian mã hóa và giải mã", ylabel="µs")
    axes[1].set(title="Thời gian khứ hồi", ylabel="ms")
    axes[2].set(title=LOSS_LABEL, ylabel="%", ylim=(0, 112))
    for ax in axes[:2]:
        ax.legend(ncols=3, loc="upper left")
    for axis in axes:
        axis.set(xticks=range(len(groups)), xticklabels=[f"{g['payload_b']} B" for g in groups])
    axes[2].set_xticklabels([f"{g['payload_b']} B\n{g['echoes']}/{g['submitted']} OK" for g in groups])
    save(fig, output)


def sweep_chart(runs, output):
    fig, ax = plt.subplots(figsize=(10, 5.5), layout="constrained")
    chosen = set(SWEEP_MILESTONES)
    for _, rows, stop in runs:
        if rows:
            chosen.add(rows[-1]["payload_b"])
        if "payload_b" in stop:
            chosen.add(int(stop["payload_b"]))
    selected = sorted(chosen)
    indexed = [{row["payload_b"]: row for row in rows} for _, rows, _ in runs]
    plot_rows = []
    for size in selected:
        entry = {}
        for index, mapping in enumerate(indexed):
            row = mapping.get(size)
            entry[str(index)] = 100 * row["echoes"] / row["attempts"] if row else None
        plot_rows.append(entry)
    colors = (GREEN, ORANGE)
    grouped_bars(ax, plot_rows, [(str(i), label, colors[i]) for i, (label, _, _) in enumerate(runs)], 0)
    for _, _, stop in runs:
        if stop.get("reason") == "FRAME_LIMIT":
            blocked = int(stop["payload_b"])
            ax.axvline(selected.index(blocked) - .5, color=RED, linestyle="--",
                       label=f"Chặn từ {blocked} B payload ({stop['required_frame_b']} B khung)")
            break
    ax.set(title="Tỉ lệ nhận echo khi quét giới hạn kích thước", ylabel="Echo / lượt thử (%)",
           xlabel="Kích thước payload (B)  ·  — chưa thử hoặc bị chặn khi đóng khung",
           xticks=range(len(selected)), xticklabels=selected, ylim=(0, 116))
    ax.legend(loc="lower left")
    save(fig, output / "03_size_sweep.png")


def ram_chart(rows, labels, output):
    fig, ax = plt.subplots(figsize=(9, 4.8), layout="constrained")
    grouped_bars(ax, rows, (("GS", "GS", BLUE), ("UAV", "UAV", ORANGE)), 0)
    ax.set(title="Heap nội còn trống theo giai đoạn", ylabel="Byte",
           xticks=range(len(labels)), xticklabels=labels)
    ax.ticklabel_format(axis="y", style="plain")
    ax.legend(ncols=2, loc="upper right")
    save(fig, output / "04_ram.png")
