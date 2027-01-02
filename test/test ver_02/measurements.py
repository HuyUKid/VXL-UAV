"""Parse captured ESP-IDF monitor output for the size sweep and RAM tests."""

import csv
import re

from distance_report import read_log


SWEEP_MILESTONES = (4, 16, 32, 64, 128, 160, 192, 221)
RAM_STAGES = {
    "BEFORE_WIFI": "Trước Wi-Fi",
    "LINK_READY": "Liên kết sẵn sàng",
    "AFTER_FIRST_ECHO": "Sau echo đầu tiên",
}


def fields(line):
    return dict(re.findall(r"(\w+)=([\w-]+)", line))


def write_csv(path, rows, columns):
    with path.open("w", encoding="utf-8-sig", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=columns)
        writer.writeheader()
        writer.writerows(rows)


def read_sweep(gs):
    rows, stop = [], {}
    overhead = None
    for line in read_log(gs).splitlines():
        if "GS: SWEEP_START " in line:
            rows, stop = [], {}
            overhead = int(fields(line)["overhead_b"])
        elif "GS: SWEEP_RESULT " in line and overhead is not None:
            row = {key: int(value) for key, value in fields(line).items()}
            row["frame_b"] = row["payload_b"] + overhead
            rows.append(row)
        elif ("GS: SWEEP_STOP " in line or "GS: SWEEP_ABORT " in line) and overhead is not None:
            stop = fields(line)
    if overhead is None:
        raise ValueError(f"Thiếu SWEEP_START trong log GS: {gs}")
    return rows, stop


def sweep_report(gs, output, compare=None):
    from charts import sweep_chart

    rows, stop = read_sweep(gs)
    runs = [("Lượt hiện tại", rows, stop)]
    if compare:
        other_rows, other_stop = read_sweep(compare)
        runs.append(("Lượt đối chiếu", other_rows, other_stop))
    output.mkdir(parents=True, exist_ok=True)
    write_csv(output / "sweep.csv", rows,
              ("payload_b", "frame_b", "attempts", "api_accepted", "mac_ok", "echoes"))
    notes = [f"- {key}: {value}" for key, value in stop.items()] or ["Thiếu log kết thúc."]
    if compare:
        write_csv(output / "sweep_compare.csv", other_rows,
                  ("payload_b", "frame_b", "attempts", "api_accepted", "mac_ok", "echoes"))
        notes.append(f"- Log đối chiếu: {compare.name}")
    notes += ["", "| Payload (B) | Khung (B) | Echo / Lượt thử |",
              "| ---: | ---: | ---: |"]
    for row in rows:
        if row["payload_b"] in SWEEP_MILESTONES or row is rows[-1]:
            notes.append(f"| {row['payload_b']} | {row['frame_b']} | {row['echoes']}/{row['attempts']} |")
    notes += ["", "[Biểu đồ tỉ lệ nhận echo](03_size_sweep.png)", "",
              "Ảnh chọn các mốc tiêu biểu và điểm dừng. Bảng CSV giữ mọi kích thước đã thử."]
    (output / "sweep.md").write_text("# Kết quả quét kích thước\n\n" + "\n".join(notes) + "\n",
                                     encoding="utf-8")
    sweep_chart(runs, output)


def ram_report(gs, uav, output):
    from charts import ram_chart

    values = {}
    for board, path in (("GS", gs), ("UAV", uav)):
        for line in read_log(path).splitlines():
            if "RAM: stage=" not in line:
                continue
            row = fields(line)
            stage = row.get("stage")
            if stage in RAM_STAGES and "heap_free_b" in row:
                values[board, stage] = int(row["heap_free_b"])
    if not values:
        raise ValueError("Thiếu các dòng RAM trong log GS và UAV.")

    rows = [
        {"stage": stage, "GS": values.get(("GS", stage)), "UAV": values.get(("UAV", stage))}
        for stage in RAM_STAGES
    ]
    output.mkdir(parents=True, exist_ok=True)
    write_csv(output / "ram.csv",
              ({"stage": row["stage"], "gs_heap_free_b": row["GS"], "uav_heap_free_b": row["UAV"]}
               for row in rows),
              ("stage", "gs_heap_free_b", "uav_heap_free_b"))
    lines = ["# Heap nội còn trống", "", "| Giai đoạn | GS (B) | UAV (B) |", "| --- | ---: | ---: |"]
    for row in rows:
        label = RAM_STAGES[row["stage"]]
        gs_value = "—" if row["GS"] is None else str(row["GS"])
        uav_value = "—" if row["UAV"] is None else str(row["UAV"])
        lines.append(f"| {label} | {gs_value} | {uav_value} |")
    lines += ["", "![Biểu đồ heap theo giai đoạn](04_ram.png)", ""]
    (output / "ram.md").write_text("\n".join(lines), encoding="utf-8")
    ram_chart(rows, list(RAM_STAGES.values()), output)
