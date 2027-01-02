"""Serial capture and statistics for the ESP-NOW report."""

import math
import statistics
from threading import Event, Thread


def capture(args, run, issues):
    import serial

    ready, done, stop, gs_active = Event(), Event(), Event(), Event()
    with serial.Serial() as gs, serial.Serial() as uav:
        for port, number in ((gs, args.gs_port), (uav, args.uav_port)):
            port.port = number
            port.baudrate = 115200
            port.timeout = 0.25
            port.dtr = port.rts = False
            port.open()
            port.reset_input_buffer()

        def read(node, port):
            try:
                with (run / (node + ".log")).open("w", encoding="utf-8", buffering=1) as out:
                    pending = bytearray()
                    while not stop.is_set():
                        pending.extend(port.read_until())
                        if not pending.endswith(b"\n"):
                            continue
                        message = pending.decode("utf-8", errors="replace").strip()
                        pending.clear()
                        if node == "gs" and not gs_active.is_set():
                            continue
                        out.write(message + "\n")
                        if node == "uav" and message == "TEST_READY,UAV":
                            ready.set()
                        if message.startswith(("TEST_READY,", "TEST_START,", "TEST_DONE,", "TEST_ABORT,")):
                            print(f"{node}: {message}", flush=True)
                        if node == "gs" and message.startswith(("TEST_DONE,", "TEST_ABORT,")):
                            done.set()
            except OSError as exc:
                issues.append(f"{node}: {exc}")
                done.set()
                ready.set()

        threads = [Thread(target=read, args=(node, port)) for node, port in (("gs", gs), ("uav", uav))]
        for thread in threads:
            thread.start()
        try:
            if args.reset:
                from esptool.reset import HardReset

                HardReset(uav)()
            else:
                print("Reset UAV using its EN button.", flush=True)
            if not ready.wait(args.timeout) or issues:
                issues.append("UAV ready marker missing")
                return
            gs_active.set()
            if args.reset:
                HardReset(gs, uses_usb=True)()
            else:
                print("Reset GS using its EN button.", flush=True)
            if not done.wait(args.timeout):
                issues.append("GS completion marker missing")
            stop.wait(0.5)
        finally:
            stop.set()
            for thread in threads:
                thread.join()


def stats(values):
    values = sorted(value for value in values if value >= 0)
    if not values:
        return {"n": 0}
    return {"n": len(values), "mean": statistics.mean(values), "median": statistics.median(values),
            "p95": values[math.ceil(0.95 * len(values)) - 1], "max": values[-1],
            "stdev": statistics.stdev(values) if len(values) > 1 else None}
