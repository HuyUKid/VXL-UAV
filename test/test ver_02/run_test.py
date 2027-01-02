"""Build, capture and graph distance, size sweep or RAM measurements."""

import argparse
from contextlib import ExitStack
from decimal import Decimal, InvalidOperation
import os
from pathlib import Path
import subprocess
import sys
import time

from distance_report import DOCT, START, generate, read_log, run_directory
from measurements import SWEEP_MILESTONES, fields, ram_report, sweep_report


SUITE = Path(__file__).resolve().parent
FIRMWARE = SUITE / "firmware"
DISTANCE_SERIES_CM = (500, 1000, 2000, 4000, 6000, 8000, 10000)
CASE_LABELS = {"distance": "Đo khoảng cách", "sweep": "Quét kích thước", "ram": "Đo heap"}


def centimeters(value):
    try:
        cm = Decimal(value) * 100
        if cm.is_finite() and 1 <= cm <= 10000 and cm == cm.to_integral_value():
            return int(cm)
    except (InvalidOperation, ValueError):
        pass
    raise argparse.ArgumentTypeError("Khoảng cách từ 0,01 đến 100 m, chính xác đến cm.")


def build_and_flash(args):
    idf_path = os.environ.get("IDF_PATH")
    if not idf_path:
        raise ValueError("Hãy kích hoạt môi trường ESP-IDF trước.")
    idf = Path(idf_path) / "tools" / "idf.py"
    boards = (("uav", "esp32", args.uav_port), ("gs", "esp32s3", args.gs_port))
    for role, _, port in boards:
        print(f"[Build] {role.upper()} ({port}) · {CASE_LABELS[args.case]}", flush=True)
        project = FIRMWARE / role
        build = project / "build"
        command = [
            sys.executable, str(idf), "--no-ccache", "-C", str(project), "-B", str(build),
            "-D", f"SDKCONFIG={build / 'sdkconfig'}", "-D", f"TEST02_MODE={args.case}",
        ]
        if args.case == "distance" and role == "gs":
            command += ["-D", f"GS_DISTANCE_CM={0 if args.all_meters else args.meters}"]
        subprocess.run([*command, "build"], check=True)
    for role, target, port in boards:
        print(f"[Nạp firmware] {role.upper()} ({port})", flush=True)
        subprocess.run([
            sys.executable, "-m", "esptool", "--chip", target, "--port", port, "--baud", "460800",
            "--after", "no_reset", "write_flash", "@flash_args",
        ], cwd=FIRMWARE / role / "build", check=True)


def serial_stream(stack, port):
    import serial

    stream = serial.Serial(baudrate=115200, timeout=0)
    stream.port = port
    stream.dtr = stream.rts = False
    stack.enter_context(stream)
    return stream


def start_board(stream, label, auto_reset):
    stream.reset_input_buffer()
    if auto_reset:
        from esptool.reset import HardReset

        HardReset(stream, uses_usb=(label == "GS"))()
    else:
        print(f"Nhấn EN/RESET trên bo {label}.", flush=True)


def quit_key_pressed():
    if os.name != "nt" or not sys.stdin.isatty():
        return False

    import msvcrt

    if not msvcrt.kbhit():
        return False
    return msvcrt.getwch().lower() == "q"


def show_serial_line(node, line, distance_cm, verbose):
    boot_markers = ("Ground Station is running", "GS: NVS FLASH INITIALIZED",
                    "GS: WIFI STARTED", "ESPNOW_READY:", "GS: PEER_ADDED", "UAV: RX_READY")
    test_markers = ("GS: DIST_START ", "GS: DIST_END ", "GS: SWEEP_START ",
                    "GS: SWEEP_STOP ", "GS: SWEEP_ABORT ", "RAM: stage=")
    if not verbose and not line.startswith(("W (", "E (")) and not any(
        marker in line for marker in boot_markers + test_markers
    ):
        if node == "gs" and "GS: DIST_PACKET " in line:
            seq = fields(line).get("seq", "")
            if not seq.isdecimal():
                return
            seq = int(seq)
            if seq != 1 and seq % 25 != 0:
                return
        elif node == "gs" and "GS: SWEEP_RESULT " in line:
            size = fields(line).get("payload_b", "")
            if not size.isdecimal() or int(size) not in SWEEP_MILESTONES:
                return
        else:
            return
    if distance_cm is not None and "GS: DIST_START " in line:
        line = f"{line} | Mốc đo {distance_cm / 100:g} m"
    print(f"[{node.upper()}] {line}", flush=True)


def capture(args, output, uav_ready=False, distance_cm=None):
    from serial import SerialException

    with ExitStack() as stack:
        devices = {node: serial_stream(stack, port) for node, port in
                   (("gs", args.gs_port), ("uav", args.uav_port))}
        logs = {node: stack.enter_context((output / f"{node}.log").open("w", encoding="utf-8", buffering=1))
                for node in devices}
        buffers = {node: bytearray() for node in devices}
        reconnect = {}
        ready = uav_ready
        gs_done = uav_done = False
        aborted = False
        done_at = None
        if ready:
            start_board(devices["gs"], "GS", args.auto_reset)
        else:
            start_board(devices["uav"], "UAV", args.auto_reset)
        deadline = time.monotonic() + args.timeout
        while time.monotonic() < deadline:
            if args.all_meters and quit_key_pressed():
                raise KeyboardInterrupt
            for node, stream in devices.items():
                if node == "gs" and not ready:
                    continue
                pending = buffers[node]
                if node in reconnect:
                    started, next_attempt = reconnect[node]
                    now = time.monotonic()
                    if now < next_attempt:
                        continue
                    try:
                        stream.dtr = stream.rts = False
                        stream.open()
                    except SerialException as error:
                        if now - started >= 10:
                            raise OSError(f"Không mở lại được {stream.port} sau reset.") from error
                        reconnect[node] = (started, now + .1)
                        continue
                    del reconnect[node]
                    print(f"Đã kết nối lại {stream.port}.", flush=True)
                try:
                    pending.extend(stream.read(4096))
                except SerialException:
                    stream.close()
                    pending.clear()
                    now = time.monotonic()
                    reconnect[node] = (now, now + .1)
                    print(f"{stream.port} tạm ngắt. Đang chờ kết nối lại...", flush=True)
                    continue
                while (newline := pending.find(b"\n")) >= 0:
                    line = pending[:newline].decode("utf-8", errors="replace").rstrip("\r")
                    del pending[:newline + 1]
                    if node == "uav" or ready:
                        logs[node].write(line + "\n")
                        show_serial_line(node, line, distance_cm, args.verbose)
                    if node == "uav" and "UAV: RX_READY" in line and not ready:
                        print(f"UAV đã sẵn sàng trên {args.uav_port}. Chờ GS trên {args.gs_port}.",
                              flush=True)
                        buffers["gs"].clear()
                        start_board(devices["gs"], "GS", args.auto_reset)
                        ready = True
                        deadline = time.monotonic() + args.timeout
                    if node == "gs" and ready:
                        aborted |= ("GS: SWEEP_ABORT " in line
                                    or ("GS: DIST_END " in line and "reason=COMPLETE" not in line))
                        gs_done |= {
                            "distance": "GS: DIST_END " in line,
                            "sweep": "GS: SWEEP_STOP " in line or "GS: SWEEP_ABORT " in line,
                            "ram": "RAM: stage=AFTER_FIRST_ECHO " in line,
                        }[args.case]
                    if node == "uav" and "RAM: stage=AFTER_FIRST_ECHO " in line:
                        uav_done = True
            if gs_done and (args.case != "ram" or uav_done):
                if done_at is None:
                    done_at = time.monotonic()
                if time.monotonic() - done_at > .4:
                    return not aborted
            time.sleep(.02)
    if not ready:
        print(f"Thiếu RX_READY trên {args.uav_port}. Kiểm tra cổng UAV và nhấn EN/RESET.",
              file=sys.stderr)
    elif (output / "gs.log").stat().st_size == 0:
        print(f"UAV đã gửi RX_READY nhưng không có log GS trên {args.gs_port}. "
              "Chờ lời nhắc của tool rồi nhấn EN/RESET trên GS.", file=sys.stderr)
    else:
        print("Hết thời gian chờ dấu kết thúc. Đã lưu phần log thu được.", file=sys.stderr)
    return False


def prepare_distance_log(args, gs, distance_cm):
    start = START.search(read_log(gs))
    if start is None:
        raise ValueError(f"Thiếu DIST_START trong {gs}.")
    expected = 0 if args.all_meters else args.meters
    if int(start[2]) != expected:
        raise ValueError("Firmware GS không khớp chế độ hoặc mốc đã chọn. Hãy nạp lại GS.")
    if args.all_meters:
        with gs.open("a", encoding="utf-8") as log:
            log.write(f"HOST_DISTANCE session={start[1]} distance_cm={distance_cm}\n")


def run_case(args):
    output = run_directory(DOCT)
    print(f"[{CASE_LABELS[args.case]}] Lưu kết quả vào {output}", flush=True)
    distances = DISTANCE_SERIES_CM if args.all_meters else (args.meters,)
    measured = []
    try:
        for index, distance_cm in enumerate(distances):
            logs = output
            if args.all_meters:
                logs = output / f"moc_{index + 1:02d}_{distance_cm}cm"
                logs.mkdir()
                print(f"Mốc {index + 1}/{len(distances)}: đặt hai bo cách nhau {distance_cm / 100:g} m.",
                      flush=True)
                if os.name == "nt" and sys.stdin.isatty():
                    print("Nhấn Q trong terminal để dừng dãy đo.", flush=True)
            complete = capture(args, logs, uav_ready=index > 0,
                               distance_cm=distance_cm if args.all_meters else None)
            gs, uav = logs / "gs.log", logs / "uav.log"
            if gs.stat().st_size == 0 and args.case != "ram":
                print(f"Chưa có số liệu cho lượt đo trong {logs} vì log GS trống.", file=sys.stderr)
                return 1
            if args.case == "distance":
                prepare_distance_log(args, gs, distance_cm)
                measured.append(logs)
            elif args.case == "sweep":
                print("Đang tạo báo cáo quét kích thước...", flush=True)
                sweep_report(gs, output, args.compare_gs)
                print(f"Báo cáo: {output / 'sweep.md'}", flush=True)
            else:
                print("Đang tạo báo cáo heap...", flush=True)
                ram_report(gs, uav, output)
                print(f"Báo cáo: {output / 'ram.md'}", flush=True)
            if not complete:
                return 1
    except KeyboardInterrupt:
        print("\nĐã dừng thu log và đóng cổng COM.", file=sys.stderr, flush=True)
        return 130
    finally:
        if measured:
            print("Đang tạo bảng và biểu đồ từ các mốc đã lưu...", flush=True)
            generate([logs / "gs.log" for logs in measured],
                     [logs / "uav.log" for logs in measured], output)
            print(f"Báo cáo: {output / 'distance.md'}", flush=True)
    return 0


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", choices=("distance", "sweep", "ram"))
    distance_options = parser.add_mutually_exclusive_group()
    distance_options.add_argument("--meters", type=centimeters)
    distance_options.add_argument("--all-meters", action="store_true",
                                  help="Đo lần lượt 5, 10, 20, 40, 60, 80 và 100 m")
    parser.add_argument("--compare-gs", type=Path, help="Log GS của một lượt sweep để vẽ cột đối chiếu")
    parser.add_argument("--gs-port", default="COM11")
    parser.add_argument("--uav-port", default="COM7")
    parser.add_argument("--capture-only", action="store_true", help="Dùng firmware test đã nạp")
    parser.add_argument("--auto-reset", action="store_true", help="Thử reset hai bo qua cổng serial")
    parser.add_argument("--verbose", action="store_true", help="Hiện toàn bộ log serial của hai bo")
    parser.add_argument("--timeout", type=float, default=360, help="Số giây chờ mỗi bo")
    args = parser.parse_args()
    if (args.case == "distance") != (args.meters is not None or args.all_meters):
        parser.error("Chỉ bài distance cần --meters hoặc --all-meters.")
    if args.all_meters and args.auto_reset:
        parser.error("--all-meters chờ nhấn RST trên GS tại từng mốc.")
    if args.compare_gs and (args.case != "sweep" or not args.compare_gs.is_file()):
        parser.error("--compare-gs cần đường dẫn log GS đã có và chỉ dùng với sweep.")
    if args.timeout <= 0 or args.gs_port.casefold() == args.uav_port.casefold():
        parser.error("Cần hai cổng riêng và timeout lớn hơn 0.")

    try:
        import matplotlib  # Check the report dependency before starting hardware work.
        import serial
        if not args.capture_only:
            build_and_flash(args)
        return run_case(args)
    except (ImportError, ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    sys.exit(main())
