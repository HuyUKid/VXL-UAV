"""Capture or analyze an ESP32 serial log for Week 8 tests 2, 3, and 4."""

import argparse
from collections import Counter
import csv
from datetime import datetime
import json
from pathlib import Path
import re
import time

from charts import DOCT, GROUPS, RESULTS, SIZES, plot_rejection, rejection_groups

FIELDS = ("group", "sample", "payload_b", "expected", "actual", "processing_us", "passed")
STATUS = {2: 5, 3: 3, 4: 4}
RESULT = re.compile(r"TEST8_RESULT,(\d+),(\d+),(\d+),(PASS|FAIL)")
CASE = re.compile(r"TEST8_CASE,([a-z0-9_]+),(\d+),(\d+),(\d+),(-?\d+),(-?\d+),([01])")


def capture(port, case, timeout, path, reset):
    import serial

    with serial.Serial(baudrate=115200, timeout=0.2) as stream:
        stream.dtr = stream.rts = False
        stream.port = port
        stream.open()
        stream.reset_input_buffer()
        pending = bytearray()
        with path.open("w", encoding="utf-8", buffering=1) as log:
            if reset:
                from esptool.reset import HardReset

                print("Đang reset Ground Station qua USB.", flush=True)
                HardReset(stream, uses_usb=True)()
            else:
                print("Nhấn nút EN/RESET trên Ground Station để bắt đầu.", flush=True)
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                pending.extend(stream.read_until())
                if not pending.endswith(b"\n"):
                    continue
                line = pending.decode("utf-8", errors="replace").strip()
                pending.clear()
                log.write(line + "\n")
                if line.startswith(("TEST8_REBOOT,", "TEST8_SESSIONS,", "TEST8_ERROR,", "TEST8_RESULT,")):
                    print(line, flush=True)
                match = RESULT.fullmatch(line)
                if match:
                    if int(match[1]) != case:
                        raise ValueError(f"Bo đang chạy bài {match[1]}. Hãy nạp firmware bài {case}.")
                    return
            if pending:
                log.write(pending.decode("utf-8", errors="replace"))
    raise ValueError("Hết thời gian chờ TEST8_RESULT. Xem log serial đã lưu.")


def analyze(case, path):
    rows, issues, results, sessions, aad = [], [], [], [], []
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        match = CASE.fullmatch(line)
        if match:
            group, *numbers = match.groups()
            sample, size, expected, actual, elapsed, passed = map(int, numbers)
            if case == 3 and group == "crc":
                group = str(size)
            if group not in GROUPS[case] or expected != STATUS[case] or passed != (actual == expected):
                issues.append(f"Dòng kết quả không khớp bài {case}: {line}")
            rows.append(dict(zip(FIELDS, (group, sample, size, expected, actual, elapsed, passed))))
        elif (match := RESULT.fullmatch(line)):
            results.append((*map(int, match.groups()[:3]), match[4]))
        elif line.startswith("TEST8_SESSIONS,"):
            sessions.append(tuple(map(int, line.split(",")[1:])))
        elif line.startswith("TEST8_AAD,"):
            aad.append(tuple(map(int, line.split(",")[1:])))
        elif line.startswith(("TEST8_RESULT,", "TEST8_CASE,")):
            issues.append(f"Dòng log không hợp lệ: {line}")

    counts = Counter(row["group"] for row in rows)
    groups = rejection_groups(case, rows)
    passed = sum(g["passed"] for g in groups)
    expected_groups = {group: 100 // len(groups) for group in GROUPS[case]}
    if case == 2:
        samples = {(group, i) for group in GROUPS[case] for i in range(1, 51)}
    elif case == 3:
        samples = {(str(SIZES[(i - 1) % len(SIZES)]), i) for i in range(1, 101)}
    else:
        samples = {("ciphertext" if i <= 50 else "seq_plus_100", i) for i in range(1, 101)}
    if counts != expected_groups or {(r["group"], r["sample"]) for r in rows} != samples:
        issues.append("Thiếu ca thử, sai nhóm hoặc log bị trùng.")
    expected_result = (case, passed, 100, "PASS" if passed == 100 else "FAIL")
    if results != [expected_result]:
        issues.append("TEST8_RESULT thiếu hoặc không khớp với 100 dòng kết quả.")
    if case == 2 and (len(sessions) != 1 or len(sessions[0]) != 2 or
                      sessions[0][1] != sessions[0][0] + 1):
        issues.append("Thiếu cặp phiên NVS liên tiếp sau khởi động lại.")
    if case == 4 and (len(aad) != 1 or len(aad[0]) != 2 or aad[0][1] != 50 or
                      not 0 <= aad[0][0] <= 50 or groups[1]["passed"] > aad[0][0]):
        issues.append("Thiếu hoặc sai kết quả kiểm tra riêng AAD.")
    summary = {"test": case, "status": "incomplete" if issues else "complete",
               "passed": passed, "expected_total": 100, "groups": groups, "issues": issues}
    if case == 2:
        summary["session_transitions"] = sessions
    if case == 4:
        summary["aad_fixed_nonce"] = aad
    return rows, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", type=int, choices=(2, 3, 4))
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--port")
    inputs.add_argument("--log", type=Path)
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--reset", action="store_true", help="Reset Ground Station via esptool")
    parser.add_argument("--output", type=Path, help="Directory for serial log, CSV and JSON")
    parser.add_argument("--charts-dir", type=Path, help="Directory for this run's PNG")
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    run = datetime.now().strftime("%Y%m%d_%H%M%S_%f") + f"_test{args.case:02d}"
    output = args.output or (RESULTS / run)
    charts_dir = args.charts_dir or (DOCT / f"run_{run}")
    output.mkdir(parents=True)
    try:
        log = args.log or (output / "gs.log")
        if args.port:
            capture(args.port, args.case, args.timeout, log, args.reset)
        rows, summary = analyze(args.case, log)
        with (output / "cases.csv").open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=FIELDS)
            writer.writeheader()
            writer.writerows(rows)
        if summary["status"] == "complete":
            source = "Nguồn: log parser ESP32 · " + datetime.now().strftime("%Y-%m-%d %H:%M")
            if args.case == 4:
                aad_passed, aad_total = summary["aad_fixed_nonce"][0]
                source += f" · AAD với nonce gốc {aad_passed}/{aad_total}"
            print(f"Biểu đồ: {plot_rejection(args.case, summary['groups'], source, charts_dir)}")
    except (OSError, ValueError) as exc:
        summary = {"test": args.case, "status": "incomplete", "issues": [str(exc)]}
    rendered = json.dumps(summary, indent=2, ensure_ascii=False)
    (output / "summary.json").write_text(rendered + "\n", encoding="utf-8")
    print(rendered)
    print(f"Kết quả: {output}")
    return int(summary["status"] != "complete" or summary.get("passed") != 100)


if __name__ == "__main__":
    raise SystemExit(main())
