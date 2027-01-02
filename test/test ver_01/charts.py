"""Render one PNG per Week 8 test from benchmark data or a new report."""

import argparse
import csv
from io import BytesIO
from pathlib import Path
from statistics import mean, quantiles

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator

TEST_DIR = Path(__file__).resolve().parent
ROOT = TEST_DIR.parent.parent
DOCT = ROOT / "doct" / "test ver_01"
RESULTS = TEST_DIR / "build" / "results"
REFERENCE = TEST_DIR / "reference_data" / "git_2583721_benchmark.csv"
SIZES = (16, 32, 64, 128)
NAMES = {1: "normal", 2: "replay", 3: "crc16", 4: "gcm_aad"}
PROCESSING_CHART = "05_processing_layers.png"
TITLES = {
    1: "Truyền lệnh bình thường",
    2: "Từ chối gói phát lại",
    3: "Phát hiện lỗi CRC-16",
    4: "Xác thực AES-GCM và AAD",
}
GROUPS = {
    2: {"same_session": "Cùng phiên", "old_session": "Phiên trước"},
    3: {str(size): f"{size} B" for size in SIZES},
    4: {"ciphertext": "Đổi bit bản mã", "seq_plus_100": "Tăng SeqID thêm 100"},
}
INK, MUTED = "#20252D", "#495361"
BLUE, ORANGE, YELLOW = "#4472C4", "#ED7D31", "#FFC000"
SKY, GREEN, RED = "#5B9BD5", "#70AD47", "#C0504D"
TIMING_COLORS = {2: ORANGE, 3: YELLOW, 4: RED}


def chart_path(output, case):
    return output / f"{case:02d}_{NAMES[case]}.png"


def make_canvas(case, detail):
    fig, axes = plt.subplots(1, 2, figsize=(11.5, 4.7))
    fig.subplots_adjust(left=0.08, right=0.97, top=0.73, bottom=0.22, wspace=0.34)
    fig.text(0.08, 0.91, f"Bài {case:02d} · {TITLES[case]}", fontsize=21, weight="bold", color=INK)
    fig.text(0.08, 0.84, detail, fontsize=11, color=MUTED)
    for ax in axes:
        ax.spines[["top", "right", "left"]].set_visible(False)
        ax.spines["bottom"].set_color("#C5D2DE")
        ax.tick_params(length=0, colors=MUTED, pad=8)
        ax.grid(axis="y", color="#E3E6E9", linestyle="--", linewidth=0.7)
        ax.set_axisbelow(True)
    return fig, axes


def save_chart(fig, target, source):
    fig.text(0.08, 0.055, source, fontsize=9, color=MUTED)
    target.parent.mkdir(parents=True, exist_ok=True)
    with BytesIO() as buffer:
        try:
            fig.savefig(buffer, format="png", dpi=170, facecolor="white")
            temporary = target.with_suffix(".png.tmp")
            temporary.write_bytes(buffer.getvalue())
            temporary.replace(target)
        finally:
            plt.close(fig)
    return target


def plot_normal(groups, source, output=DOCT):
    fig, (latency, frames) = make_canvas(1, "200 gói · 50 gói mỗi cỡ tải · Nhịp mục tiêu 10 Hz")
    places = range(len(groups))
    sizes = [g["payload_b"] for g in groups]
    for field, side, color, label in (("mean", -0.19, BLUE, "Trung bình"), ("p95", 0.19, ORANGE, "P95")):
        values = [g["rtt_us"].get(field) for g in groups]
        bars = latency.bar([x + side for x in places],
                           [v / 1000 if v is not None else 0 for v in values], 0.34,
                           color=color, label=label)
        latency.bar_label(bars, labels=[f"{v / 1000:.2f}" if v is not None else "—" for v in values],
                          padding=3, fontsize=10, color=INK)
    latency.set(title="Độ trễ khứ hồi (ms)", xlabel="Tải ứng dụng")
    latency.set_xticks(list(places), [f"{size} B" for size in sizes])
    latency.margins(y=0.32)
    latency.legend(frameon=False, loc="upper left", ncols=2, fontsize=9)

    frames.bar(list(places), sizes, 0.6, color=BLUE, label="Tải ứng dụng")
    frames.bar(list(places), 13, 0.6, bottom=sizes, color=YELLOW, label="Header + CRC (13 B)")
    bars = frames.bar(list(places), 16, 0.6, bottom=[size + 13 for size in sizes],
                      color=ORANGE, label="Thẻ GCM (16 B)")
    frames.bar_label(bars, labels=[f"{g['frame_b']} B\n({g['overhead_b'] / g['frame_b']:.1%} overhead)"
                                   for g in groups], padding=3, color=INK, fontsize=9)
    frames.axhline(250, color=RED, linestyle="--", linewidth=1.2, label="Giới hạn ESP-NOW (250 B)")
    loss_labels = [f"Mất {g['packet_loss_pct']:.1f}%" if g["packet_loss_pct"] is not None else "Mất —"
                   for g in groups]
    frames.set(title="Kích thước khung (B) và mất gói")
    frames.set_xticks(list(places), [f"{size} B\n{loss}" for size, loss in zip(sizes, loss_labels)])
    frames.set_ylim(0, 320)
    frames.legend(frameon=False, loc="upper left", ncols=2, fontsize=8)
    return save_chart(fig, chart_path(output, 1), source)


def plot_rejection(case, groups, source, output=DOCT):
    passed = sum(g["passed"] for g in groups)
    total = sum(g["total"] for g in groups)
    fig, (counts, timings) = make_canvas(case, f"{passed}/{total} ca trả về đúng mã từ chối kỳ vọng")
    places = range(len(groups))
    labels = [GROUPS[case][g["group"]] for g in groups]
    attempts = counts.bar([p - 0.19 for p in places], [g["total"] for g in groups], 0.34,
                          color=SKY, label="Tổng số ca")
    counts.bar_label(attempts, padding=4, color=INK)
    bars = counts.bar([p + 0.19 for p in places], [g["passed"] for g in groups], 0.34,
                      color=GREEN, label="Từ chối đúng mã")
    counts.bar_label(bars, labels=[f"{g['passed']}/{g['total']}" for g in groups], padding=4, color=INK)
    counts.set(title="Kết quả theo nhóm", ylabel="Số ca")
    counts.yaxis.set_major_locator(MaxNLocator(integer=True))
    counts.set_ylim(0, max(g["total"] for g in groups) * 1.37)
    counts.legend(frameon=False, fontsize=9, loc="upper left", ncols=2)

    times = [g["mean_us"] for g in groups]
    bars = timings.bar(list(places), [v if v is not None else 0 for v in times], 0.55,
                       color=TIMING_COLORS[case])
    timings.bar_label(bars, labels=[f"{v:.1f}" if v is not None else "—" for v in times],
                      padding=4, color=INK)
    timings.set(title="Thời gian xử lý trung bình (µs)")
    timings.margins(y=0.22)
    for ax in (counts, timings):
        ax.set_xticks(list(places), labels)
    return save_chart(fig, chart_path(output, case), source)


def plot_processing(timings, source, detail, output):
    fig, ax = plt.subplots(figsize=(10, 5))
    fig.subplots_adjust(left=0.10, right=0.97, top=0.76, bottom=0.23)
    fig.text(0.08, 0.91, "Thời gian xử lý trung bình theo lớp", fontsize=21, weight="bold", color=INK)
    fig.text(0.08, 0.84, detail, fontsize=11, color=MUTED)
    cases = (3, 2, 4, 1)
    values = [timings.get(case) for case in cases]
    bars = ax.bar(range(len(cases)), [v if v is not None else 0 for v in values], 0.59,
                  color=[YELLOW, ORANGE, RED, GREEN])
    ax.bar_label(bars, labels=[f"{v:.1f} µs" if v is not None else "Thiếu số liệu" for v in values],
                 padding=4, color=INK)
    ax.set_xticks(range(len(cases)), [
        "Lớp 1 · CRC-16\nLỗi đường truyền", "Lớp 2 · Replay\nGói phát lại",
        "Lớp 3 · AES-GCM / AAD\nXác thực thất bại", "Gói hợp lệ\nXác thực thành công",
    ])
    ax.set_ylabel("Thời gian (µs)")
    ax.set_ylim(0, max([1, *(v for v in values if v is not None)]) * 1.23)
    ax.spines[["top", "right", "left"]].set_visible(False)
    ax.spines["bottom"].set_color("#C5D2DE")
    ax.tick_params(length=0, colors=MUTED, pad=8)
    ax.grid(axis="y", color="#E3E6E9", linestyle="--", linewidth=0.7)
    ax.set_axisbelow(True)
    return save_chart(fig, output / PROCESSING_CHART, source)


def rejection_groups(case, rows):
    groups = []
    for key in GROUPS[case]:
        samples = [row for row in rows if row["group"] == key]
        times = [row["processing_us"] for row in samples if row["passed"] and row["processing_us"] >= 0]
        groups.append({"group": key, "total": len(samples), "passed": sum(row["passed"] for row in samples),
                       "timed": len(times), "mean_us": mean(times) if times else None})
    return groups


def render_reference(output):
    with REFERENCE.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    benchmarks = [row for row in rows if row["test_name"] == "VALID_CMD"]
    source = "Nguồn: CSV tham chiếu Git 2583721 · Dữ liệu đo lưu trữ"
    normal = []
    for size in SIZES:
        samples = [r for r in benchmarks if int(r["payload_len"]) == size]
        good = [r for r in samples if r["uav_result"] == "OK"]
        frames = {int(r["frame_len"]) for r in samples}
        overheads = {int(r["overhead_b"]) for r in samples}
        if len(samples) != 50 or len(frames) != 1 or len(overheads) != 1:
            raise ValueError(f"Invalid reference set for payload {size} B")
        rtt = [float(r["rtt_ms"]) * 1000 for r in good if r["rtt_ms"]]
        normal.append({"payload_b": size, "frame_b": frames.pop(), "overhead_b": overheads.pop(),
                       "packet_loss_pct": 100 * (len(samples) - len(good)) / len(samples),
                       "rtt_us": {"mean": mean(rtt), "p95": quantiles(rtt, n=100, method="inclusive")[94]}
                       if len(rtt) > 1 else ({"mean": rtt[0]} if rtt else {})})
    print(plot_normal(normal, source + " · P95 nội suy tuyến tính", output))
    valid_times = [float(r["dec_us"]) for r in benchmarks if r["uav_result"] == "OK" and r["dec_us"]]
    timings = {1: mean(valid_times)} if valid_times else {}

    specs = {
        2: ("REPLAY", "REPLAY", {"REPLAY_SAME_SESS": "same_session", "REPLAY_OLD_SESS": "old_session"}),
        3: ("CRC_ERROR", "CRC_ERROR", None),
        4: ("AUTH_TAMPER", "AUTH_FAILED", {"TAMPER_CIPHER": "ciphertext", "TAMPER_AAD": "seq_plus_100"}),
    }
    for case, (name, expected, group_map) in specs.items():
        cases = [{"group": group_map[r["case_type"]] if group_map else r["payload_len"],
                  "passed": int(r["pass"]) == 1 and r["uav_result"] == r["expected"] == expected,
                  "processing_us": float(r["dec_us"]) if r["dec_us"] else -1}
                 for r in rows if r["test_name"] == name]
        groups = rejection_groups(case, cases)
        if any(g["total"] != 100 // len(groups) for g in groups):
            raise ValueError(f"Invalid reference group counts for test {case}")
        print(plot_rejection(case, groups, source, output))
        times = [r["processing_us"] for r in cases if r["passed"] and r["processing_us"] >= 0]
        if times:
            timings[case] = mean(times)
    print(plot_processing(timings, source, "Thời gian xử lý tại UAV Simulator trong lượt đo tham chiếu", output))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", choices=["reference"], help="Regenerate the charts from the archived CSV")
    parser.add_argument("--output", type=Path, default=DOCT / "reference")
    args = parser.parse_args()
    render_reference(args.output)
