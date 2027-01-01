# VXL-UAV · Truyền nhận ESP-NOW

Ground Station gửi lệnh cho UAV Simulator qua ESP-NOW. UAV trả echo để Ground Station đo thời gian khứ hồi (RTT).

| Bo | Firmware | Cổng ví dụ |
| --- | --- | --- |
| Ground Station · ESP32-S3 | `ground_station` | COM11 |
| UAV Simulator · ESP32 | `uav_simulator` | COM7 |

## Chuẩn bị

Mở **ESP-IDF PowerShell 5.4.5** ở thư mục gốc. Chạy phần thiết lập này trong mỗi terminal để gọi đúng Python của ESP-IDF:

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
$idfScript = Join-Path $env:IDF_PATH 'tools\idf.py'
```

Đổi cổng COM và địa chỉ MAC peer nếu dùng cặp bo khác. Hai bo dùng chung khóa 16 byte trong `secure_proto/link_key.local.h`. Nếu chưa có file khóa, tạo một lần như sau:

```powershell
if (!(Test-Path -LiteralPath 'secure_proto/link_key.local.h')) {
    & $idfPython -c "from pathlib import Path; import secrets; Path('secure_proto/link_key.local.h').write_text('#pragma once\n#include <stdint.h>\nstatic const uint8_t link_key[16] = {' + ', '.join(hex(x) for x in secrets.token_bytes(16)) + '};\n', encoding='utf-8')"
}
```

Các lệnh bên dưới dành cho bản Week 8 có thư mục `secure_proto` và `test ver_01`.

## Chạy truyền nhận giữa hai bo

Trong terminal UAV, nạp firmware và chờ log `RX_READY`:

```powershell
& $idfPython $idfScript -C uav_simulator -p COM7 flash monitor
```

Trong terminal GS:

```powershell
& $idfPython $idfScript -C ground_station -p COM11 flash monitor
```

GS in `SEQ #… | RTT = … us`. UAV in payload `11 22 33 44` và kết quả echo.

## Chạy bộ 4 bài kiểm thử

Thoát hai monitor bằng **Ctrl+]** để nhả cổng COM. Nếu thiếu Matplotlib, cài bằng `& $idfPython -m pip install matplotlib`.

```powershell
& $idfPython ".\test ver_01\run_test.py" --gs-port COM11 --uav-port COM7
```

Ảnh được tạo khi chạy trong `doct/run_XX/`. Xem [cách chạy từng bài và đọc kết quả](test%20ver_01/README.md). Để quay lại chế độ truyền nhận thường, nạp lại firmware thường cho cả hai bo.
