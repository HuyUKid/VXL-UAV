"""Build and run all four Week 8 tests on the connected ESP32 boards."""

import argparse
from importlib.util import find_spec
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from charts import DOCT, NAMES, RESULTS, ROOT, TEST_DIR, TITLES, chart_path, plot_processing

BUILDS = TEST_DIR / "build" / "suite_firmware"
RUN_NUMBER = re.compile(r"run_(\d{2,})")


def build_firmware(idf, project, target, output, case=None):
    output.mkdir(parents=True, exist_ok=True)
    config = output / "sdkconfig"
    command = [
        sys.executable, str(idf), "--no-ccache", "-C", str(project), "-B", str(output),
        "-D", f"IDF_TARGET={target}", "-D", f"SDKCONFIG={config}",
    ]
    if case is None:
        defaults = project / "sdkconfig"
        exists = config.is_file()
        current = (config if exists else defaults).read_text(encoding="utf-8")
        # Supply more stack to the instrumented UAV build in this suite only.
        updated = re.sub(r"^(CONFIG_(?:ESP_)?MAIN_TASK_STACK_SIZE)=(\d+)$",
                         lambda match: f"{match[1]}={max(6144, int(match[2]))}",
                         current, flags=re.MULTILINE)
        if not exists or updated != current:
            config.write_text(updated, encoding="utf-8")
    else:
        command.extend(["-D", f"TEST8_CASE={case}"])
    subprocess.run([*command, "build"], cwd=ROOT, check=True)


def flash_firmware(output, port, target):
    # Keep the chip in the loader until serial capture is open.
    subprocess.run([
        sys.executable, "-m", "esptool", "--chip", target, "--port", port, "--baud", "460800",
        "--after", "no_reset", "write_flash", "@flash_args",
    ], cwd=output, check=True)


def run_report(case, args, output, charts):
    if case == 1:
        command = [
            str(TEST_DIR / "report_normal.py"), "--output", str(output), "--charts-dir", str(charts),
            "capture", "--gs-port", args.gs_port, "--uav-port", args.uav_port,
        ]
    else:
        command = [
            str(TEST_DIR / "report_rejection.py"), str(case), "--output", str(output),
            "--charts-dir", str(charts), "--port", args.gs_port,
        ]
    command.extend(["--timeout", str(args.timeout)])
    if not args.manual_reset:
        command.append("--reset")
    return subprocess.run([sys.executable, "-u", *command], cwd=ROOT, check=False).returncode


def processing_mean(case, summary):
    if case == 1:
        return summary["uav_processing_us"].get("mean")
    timed = [group for group in summary["groups"] if group["timed"]]
    if timed:
        return sum(group["mean_us"] * group["timed"] for group in timed) / sum(g["timed"] for g in timed)
    return None


def create_run_dirs(charts_root, logs_root):
    charts_root.mkdir(parents=True, exist_ok=True)
    logs_root.mkdir(parents=True, exist_ok=True)
    numbers = [int(match[1]) for root in (charts_root, logs_root) for entry in root.iterdir()
               if (match := RUN_NUMBER.fullmatch(entry.name))]
    number = max(numbers, default=0)
    while True:
        number += 1
        name = f"run_{number:02d}"
        charts = charts_root / name
        logs = logs_root / name
        if charts.exists():
            continue
        try:
            logs.mkdir()
        except FileExistsError:
            continue
        charts.mkdir()
        return charts, logs


def run_suite(args, uav, ground):
    charts, logs = create_run_dirs(DOCT, RESULTS)
    results, timings = [], {}
    for case, firmware in ground.items():
        print(f"\n[Bài {case:02d}] {TITLES[case]}", flush=True)
        result = {"case": case, "status": "incomplete"}
        try:
            if case == 1:
                flash_firmware(uav, args.uav_port, "esp32")
            flash_firmware(firmware, args.gs_port, "esp32s3")
            output = logs / f"{case:02d}_{NAMES[case]}"
            exit_code = run_report(case, args, output, charts)
            image = chart_path(charts, case)
            summary_path = output / "summary.json"
            summary = json.loads(summary_path.read_text(encoding="utf-8")) if summary_path.is_file() else {}
            if image.is_file():
                result.update(status="complete" if exit_code == 0 else "failed", chart=image.name)
                timing = processing_mean(case, summary)
                if timing is not None:
                    timings[case] = timing
            else:
                result["issue"] = " · ".join(summary.get("issues", [])) or "Thiếu log hoặc biểu đồ."
        except (OSError, subprocess.CalledProcessError) as exc:
            result["issue"] = str(exc)
            print(f"Bài {case} gặp lỗi: {exc}", file=sys.stderr, flush=True)
        results.append(result)
    (logs / "suite_summary.json").write_text(
        json.dumps(results, ensure_ascii=False, indent=2) + "\n", encoding="utf-8",
    )
    if len(ground) == len(NAMES) and timings:
        plot_processing(timings, "Nguồn: log lượt chạy · Thời gian UAV có thể gồm ghi NVS",
                        "Bài 2–4 đo parser trên GS ESP32-S3 · Bài 1 đo xử lý trên UAV ESP32", charts)
    print(f"\nẢnh: {charts}\nLog và tổng hợp: {logs}", flush=True)
    return int(any(result["status"] != "complete" for result in results))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gs-port", default="COM11")
    parser.add_argument("--uav-port", default="COM7")
    parser.add_argument("--case", type=int, choices=tuple(NAMES), help="Run one test instead of all four")
    parser.add_argument("--timeout", type=float, default=75, help="Seconds to wait for each serial milestone")
    parser.add_argument("--manual-reset", action="store_true", help="Prompt for EN/RESET instead of USB reset")
    parser.add_argument("--build-only", action="store_true", help="Build firmware without opening serial ports")
    args = parser.parse_args()
    cases = (args.case,) if args.case else tuple(NAMES)
    if (1 in cases and args.gs_port.upper() == args.uav_port.upper()) or args.timeout <= 0:
        parser.error("Chọn hai cổng khác nhau và timeout dương.")
    idf = Path(os.environ.get("IDF_PATH", "")) / "tools" / "idf.py"
    if not idf.is_file():
        parser.error("Hãy mở ESP-IDF PowerShell 5.4.5 trước khi chạy.")
    if not args.build_only:
        missing = [name for name in ("serial", "esptool") if find_spec(name) is None]
        if missing:
            parser.error(f"Thiếu module Python {', '.join(missing)} trong môi trường ESP-IDF.")
        from serial.tools.list_ports import comports

        detected = {port.device.upper() for port in comports()}
        ports = {args.gs_port.upper()}
        if 1 in cases:
            ports.add(args.uav_port.upper())
        missing = ports - detected
        if missing:
            parser.error(f"Không thấy cổng {', '.join(sorted(missing))}.")

    uav = BUILDS / "uav_test"
    ground = {case: BUILDS / f"gs_case{case}" for case in cases}
    try:
        if 1 in cases:
            build_firmware(idf, TEST_DIR / "firmware" / "uav_simulator", "esp32", uav)
        for case, output in ground.items():
            print(f"\nBuild Ground Station cho bài {case:02d}", flush=True)
            build_firmware(idf, TEST_DIR, "esp32s3", output, case)
        if args.build_only:
            print(f"Firmware: {BUILDS}")
            return 0
        return run_suite(args, uav, ground)
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"Không thể hoàn tất: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
