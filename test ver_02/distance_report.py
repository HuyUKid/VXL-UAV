"""Create a distance measurement table from captured ESP-IDF monitor logs."""

import argparse
import csv
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from statistics import mean


START = re.compile(r"GS: DIST_START session=(\d+) distance_cm=(\d+) planned=(\d+)")
HOST_DISTANCE = re.compile(r"^HOST_DISTANCE session=(\d+) distance_cm=(\d+)\r?$", re.MULTILINE)
PACKET = re.compile(
    r"GS: DIST_PACKET session=(\d+) seq=(\d+) payload_b=(\d+) frame_b=(\d+) "
    r"enc_us=(\d+) submitted=([01]) echo=([01]) rtt_us=(-?\d+)"
)
END = re.compile(r"GS: DIST_END session=(\d+) reason=(\w+)")
UAV_VALID = re.compile(r"UAV: TIMING SESSION (\d+) SEQ #(\d+) \|.*?\| DEC (\d+) us")
UAV_RSSI = re.compile(r"UAV: LINK SESSION (\d+) SEQ #(\d+) \| RSSI (-?\d+) dBm")
SIZES = (16, 32, 64, 128)
ROOT = Path(__file__).resolve().parent.parent
DOCT = ROOT / "doct" / "test ver_02"
RUN_NAME = re.compile(r"run_(\d+)")


def run_directory(root):
    root.mkdir(parents=True, exist_ok=True)
    index = max((int(match[1]) for path in root.iterdir()
                 if (match := RUN_NAME.fullmatch(path.name))), default=0)
    while True:
        index += 1
        path = root / f"run_{index:02d}"
        try:
            path.mkdir()
            return path
        except FileExistsError:
            continue


@dataclass
class Packet:
    payload: int
    frame: int
    encrypt_us: int
    sent: bool
    rtt_us: int | None


@dataclass
class Run:
    session: int
    distance_cm: int
    planned: int
    packets: dict[int, Packet] = field(default_factory=dict)
    end_reason: str = "MISSING_END"


def read_log(path):
    data = path.read_bytes()
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        return data.decode("utf-16", errors="replace")
    return data.decode("utf-8-sig", errors="replace")


def read_runs(paths):
    runs = {}
    for path in paths:
        log = read_log(path)
        distances = {int(session): int(cm) for session, cm in HOST_DISTANCE.findall(log)}
        for match in START.finditer(log):
            session, distance_cm, planned = map(int, match.groups())
            if distance_cm == 0:
                distance_cm = distances.get(session, 0)
                if not 1 <= distance_cm <= 10000:
                    raise ValueError(f"Thiếu mốc đo do tool ghi cho phiên {session}: {path}")
            if session in runs:
                raise ValueError(f"Trùng mã phiên {session} trong log GS: {path}")
            runs[session] = Run(session, distance_cm, planned)
        for match in PACKET.finditer(log):
            session, seq, payload, frame, enc, submitted, echo, rtt_us = map(int, match.groups())
            if session in runs:
                runs[session].packets[seq] = Packet(payload, frame, enc, bool(submitted), rtt_us if echo else None)
        for match in END.finditer(log):
            session, reason = match.groups()
            if int(session) in runs:
                runs[int(session)].end_reason = reason
    if not runs:
        raise ValueError("Không tìm thấy DIST_START trong log GS. Hãy lưu log từ lúc GS khởi động.")
    return sorted(runs.values(), key=lambda run: (run.distance_cm, run.session))


def read_uav(paths):
    valid, rssi = {}, {}
    for path in paths:
        log = read_log(path)
        for match in UAV_VALID.finditer(log):
            session, seq, decrypt_us = map(int, match.groups())
            valid[session, seq] = decrypt_us
        for match in UAV_RSSI.finditer(log):
            session, seq, dbm = map(int, match.groups())
            rssi[session, seq] = dbm
    return valid, rssi


def summarize(run, uav, payload=None):
    selected = {seq: p for seq, p in run.packets.items() if payload is None or p.payload == payload}
    planned = run.planned if payload is None else run.planned // len(SIZES)
    submitted = {seq for seq, p in selected.items() if p.sent}
    samples = [p.rtt_us for p in selected.values() if p.sent and p.rtt_us is not None]
    echoes = len(samples)
    sample_count = len(submitted)
    ordered = sorted(samples)
    p95 = ordered[(95 * echoes + 99) // 100 - 1] if echoes else None

    uav_ok = rssi_mean = decrypt_mean = None
    if uav is not None:
        valid, rssi = uav
        received = {(run.session, seq) for seq in submitted} & valid.keys()
        uav_ok = len(received)
        levels = [rssi[key] for key in received if key in rssi]
        rssi_mean = mean(levels) if levels else None
        decrypt_mean = mean(valid[key] for key in received) if received else None

    status = run.end_reason
    if status == "COMPLETE" and (set(run.packets) != set(range(1, run.planned + 1)) or len(selected) != planned):
        status = "MISSING_PACKETS"

    return {
        "distance_m": run.distance_cm / 100,
        "session": run.session,
        "payload_b": payload,
        "frame_b": next(iter(selected.values())).frame if payload and selected else None,
        "planned": planned,
        "attempted": len(selected),
        "submitted": sample_count,
        "echoes": echoes,
        "loss_pct": 100 * (sample_count - echoes) / sample_count if sample_count else None,
        "rtt_mean_ms": mean(samples) / 1000 if samples else None,
        "rtt_p50_ms": ordered[(50 * echoes + 99) // 100 - 1] / 1000 if samples else None,
        "rtt_p95_ms": p95 / 1000 if p95 is not None else None,
        "rtt_max_ms": ordered[-1] / 1000 if samples else None,
        "uav_ok": uav_ok,
        "rssi_mean_dbm": rssi_mean,
        "enc_mean_us": mean(p.encrypt_us for p in selected.values()) if selected else None,
        "dec_mean_us": decrypt_mean,
        "status": status,
    }


def format_number(value, decimals=2):
    return "—" if value is None else f"{value:.{decimals}f}".replace(".", ",")


def write_csv(rows, path):
    with path.open("w", encoding="utf-8-sig", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def write_report(rows, details, output):
    output.mkdir(parents=True, exist_ok=True)
    write_csv(rows, output / "distance.csv")
    write_csv(details, output / "distance_payloads.csv")

    lines = [
        "# Kết quả đo khoảng cách ESP-NOW",
        "",
        "[Biểu đồ RTT và tỉ lệ mất gói theo khoảng cách](01_distance.png)",
        "",
        "| Mốc đo (m) | Phiên | OK / Gửi | Tỉ lệ mất gói (%) | RTT TB (ms) | RTT P95 (ms) | "
        "RTT Max (ms) | UAV nhận | RSSI TB (dBm) | Trạng thái |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |",
    ]
    for row in rows:
        status = (
            f"{row['status']} ({row['attempted']}/{row['planned']} lượt, "
            f"{row['attempted'] - row['submitted']} lỗi gửi)"
        )
        cells = [
            f"{row['distance_m']:g}".replace(".", ","), str(row["session"]),
            f"{row['echoes']}/{row['submitted']}",
            *(format_number(row[key]) for key in (
                "loss_pct", "rtt_mean_ms", "rtt_p95_ms", "rtt_max_ms"
            )),
            "—" if row["uav_ok"] is None else str(row["uav_ok"]),
            format_number(row["rssi_mean_dbm"], 1), status,
        ]
        lines.append("| " + " | ".join(cells) + " |")
    for row in rows:
        lines += [
            "",
            f"## {row['distance_m']:g} m · phiên {row['session']}",
            "",
            f"[Biểu đồ theo payload](02_payload_session_{row['session']}.png)",
            "",
            "| Payload (B) | Khung (B) | OK / Gửi | Tỉ lệ mất gói (%) | ENC TB (µs) | "
            "DEC TB (µs) | RTT TB (ms) | RTT P50 / P95 (ms) | Số lượt |",
            "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
        groups = [group for group in details if group["session"] == row["session"]]
        for group in [*groups, row]:
            cells = [
                str(group["payload_b"] or "**Tổng**"), str(group["frame_b"] or "—"),
                f"{group['echoes']}/{group['submitted']}", format_number(group["loss_pct"]),
                format_number(group["enc_mean_us"], 1), format_number(group["dec_mean_us"], 1),
                format_number(group["rtt_mean_ms"]),
                f"{format_number(group['rtt_p50_ms'])} / {format_number(group['rtt_p95_ms'])}",
                f"{group['attempted']}/{group['planned']}",
            ]
            lines.append("| " + " | ".join(cells) + " |")
    lines += [
        "",
        "Gửi là số gói được API ESP-NOW chấp nhận. OK là số gói có echo tại GS.",
        "Tỉ lệ mất gói tại GS = (Gửi − OK) / Gửi × 100%. Gói có thể mất ở chiều đi hoặc chiều echo.",
        "Mốc thiếu lượt đo được ghi ở cột trạng thái.",
        "P50 và P95 dùng hạng gần nhất. Dấu — biểu thị thiếu mẫu hoặc thiếu log.",
        "UAV nhận và RSSI được đối chiếu theo mã phiên và số thứ tự từ log UAV.",
        "",
    ]
    (output / "distance.md").write_text("\n".join(lines), encoding="utf-8")


def generate(gs_paths, uav_paths, output):
    from charts import distance_charts

    runs = read_runs(gs_paths)
    uav = read_uav(uav_paths) if uav_paths else None
    rows = [summarize(run, uav) for run in runs]
    details = [summarize(run, uav, payload) for run in runs for payload in SIZES]
    write_report(rows, details, output)
    distance_charts(rows, details, output)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gs", nargs="+", type=Path, required=True, help="Log của GS")
    parser.add_argument("--uav", nargs="+", type=Path, help="Log của UAV")
    parser.add_argument("--output", type=Path, help="Thư mục báo cáo. Mặc định tạo một run_XX mới.")
    args = parser.parse_args()

    try:
        output = args.output or run_directory(DOCT)
        generate(args.gs, args.uav, output)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")

    print(output / "distance.md")
    print(output / "distance.csv")


if __name__ == "__main__":
    main()
