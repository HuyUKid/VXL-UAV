"""Capture or analyze the Week 8 normal ESP-NOW test."""

import argparse
from collections import Counter
import csv
from datetime import datetime
import json
from pathlib import Path
import re

from charts import DOCT, RESULTS, plot_normal
from normal_measurement import capture, stats

SIZES = (16, 32, 64, 128)
COUNT = 50 * len(SIZES)
TX_FIELDS = "session seq payload_b frame_b pack_status send_error sent_at_us rtt_us".split()
UAV_FATAL = re.compile(r"stack overflow|Guru Meditation|brownout detector|task watchdog", re.IGNORECASE)


def read_rows(path, marker, width):
    with path.open(encoding="utf-8-sig", errors="replace") as stream:
        rows = []
        for number, line in enumerate(stream, 1):
            if not line.startswith(marker + ","):
                continue
            try:
                values = tuple(map(int, line.strip().split(",")[1:]))
                if len(values) != width:
                    raise ValueError
            except ValueError as exc:
                raise ValueError(f"{path}:{number}: invalid {marker} record") from exc
            rows.append(values)
    return rows


def summarize(gs_log, uav_log, output, issues):
    starts = read_rows(gs_log, "TEST_START", 2)
    ends = read_rows(gs_log, "TEST_DONE", 2)
    tx = [dict(zip(TX_FIELDS, row)) for row in read_rows(gs_log, "TEST8_TX", len(TX_FIELDS))]
    rx = read_rows(uav_log, "TEST_RX", 7)
    if len(starts) != 1 or starts[0][1] != COUNT or ends != starts:
        issues.append("Missing or inconsistent start/end markers for one 200-packet run")
    session = starts[0][0] if len(starts) == 1 else None
    ordered = sorted(tx, key=lambda row: row["seq"])
    if ([row["seq"] for row in ordered] != list(range(1, COUNT + 1)) or
            [row["payload_b"] for row in ordered] != [size for size in SIZES for _ in range(50)] or
            any(row["session"] != session or row["frame_b"] - row["payload_b"] != 29 for row in tx)):
        issues.append("TX records must contain 50 packets of each size, with 29-byte overhead")

    accepted = {}
    for sid, seq, status, _, processing_us, *_ in rx:
        if sid == session and status == 0:
            accepted.setdefault(seq, processing_us)
    submitted = {row["seq"] for row in tx if row["pack_status"] == 0 and row["send_error"] == 0
                 and row["sent_at_us"] > 0}
    echoed = {row["seq"] for row in tx if row["rtt_us"] >= 0}
    if not echoed <= accepted.keys() or not accepted.keys() <= submitted:
        issues.append("The UAV acceptance log and the GS packet log disagree")
    if len(submitted) != COUNT:
        issues.append(f"Only {len(submitted)} of {COUNT} packets were submitted to ESP-NOW")
    uav_lines = uav_log.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    ready = [index for index, line in enumerate(uav_lines) if line == "TEST_READY,UAV"]
    after_ready = uav_lines[ready[0] + 1:] if ready else uav_lines
    resets = sum(line.startswith("rst:0x") for line in after_ready)
    failures = [line for line in after_ready if UAV_FATAL.search(line)]
    uav_stable = bool(ready) and len(ready) == 1 and resets == 0 and not failures
    if not ready:
        issues.append("Missing UAV readiness marker")
    if len(ready) > 1 or resets or failures:
        issues.append(f"UAV restarted or crashed during capture ({resets} reset markers, {len(failures)} fatal lines)")

    for row in tx:
        row["uav_accepted"] = row["seq"] in accepted
    with (output / "packets.csv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=TX_FIELDS + ["uav_accepted"])
        writer.writeheader()
        writer.writerows(ordered)

    groups = []
    for size in SIZES:
        rows = [row for row in ordered if row["payload_b"] == size]
        attempted = {row["seq"] for row in rows}
        sent = attempted & submitted
        received = sent & accepted.keys()
        groups.append({
            "payload_b": size,
            "frame_b": size + 29,
            "overhead_b": 29,
            "attempts": len(rows),
            "sent": len(sent),
            "uav_accepted_unique": len(received),
            "packet_loss_pct": 100 * (len(sent) - len(received)) / len(sent) if sent and uav_stable else None,
            "rtt_us": stats(row["rtt_us"] for row in rows if row["seq"] in received),
        })
    times = [row["sent_at_us"] for row in ordered if row["seq"] in submitted]
    offsets = [right - left for left, right in zip(times, times[1:])]
    summary = {
        "status": "complete" if not issues else "incomplete",
        "session": session,
        "target_hz": 10,
        "actual_mean_hz": (len(times) - 1) * 1_000_000 / (times[-1] - times[0])
        if len(times) >= 2 and times[-1] > times[0] else None,
        "send_interval_us": stats(offsets),
        "uav_processing_us": stats(accepted[seq] for seq in submitted & accepted.keys()),
        "uav_stable": uav_stable,
        "uav_resets_after_ready": resets,
        "uav_first_fatal": failures[0] if failures else None,
        "rx_status_counts": dict(Counter(status for sid, _, status, *_ in rx if sid == session)),
        "groups": groups,
        "issues": issues,
    }
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="Directory for serial logs, CSV and JSON")
    parser.add_argument("--charts-dir", type=Path, help="Directory for this run's PNG")
    modes = parser.add_subparsers(dest="mode", required=True)
    live = modes.add_parser("capture")
    live.add_argument("--gs-port", required=True)
    live.add_argument("--uav-port", required=True)
    live.add_argument("--timeout", type=float, default=75)
    live.add_argument("--reset", action="store_true", help="Reset boards via esptool")
    offline = modes.add_parser("logs")
    offline.add_argument("--gs-log", type=Path, required=True)
    offline.add_argument("--uav-log", type=Path, required=True)
    args = parser.parse_args()
    if args.mode == "capture" and (args.gs_port == args.uav_port or args.timeout <= 0):
        parser.error("Specify distinct serial ports and a positive timeout")

    run = datetime.now().strftime("%Y%m%d_%H%M%S_%f") + "_test01"
    output = args.output or (RESULTS / run)
    charts_dir = args.charts_dir or (DOCT / f"run_{run}")
    output.mkdir(parents=True)
    issues = []
    try:
        if args.mode == "capture":
            capture(args, output, issues)
            gs_log, uav_log = output / "gs.log", output / "uav.log"
        else:
            gs_log, uav_log = args.gs_log, args.uav_log
        summary = summarize(gs_log, uav_log, output, issues)
    except (OSError, ValueError) as exc:
        summary = {"status": "incomplete", "issues": [*issues, str(exc)]}
    rendered = json.dumps(summary, indent=2)
    (output / "summary.json").write_text(rendered + "\n", encoding="utf-8")
    print(rendered)
    print(f"Results in {output}")
    if summary["status"] != "complete":
        return 1
    source = f"Nguồn: log GS và UAV · Phiên {summary['session']} · P95 nearest rank"
    print(f"Biểu đồ: {plot_normal(summary['groups'], source, charts_dir)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
