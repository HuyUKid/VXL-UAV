# VXL-UAV · Truyền nhận ESP-NOW

Ground Station gửi lệnh cho UAV Simulator qua ESP-NOW. UAV trả echo để Ground Station đo thời gian khứ hồi (RTT).

| Bo | Firmware | Cổng ví dụ |
| --- | --- | --- |
| Ground Station · ESP32-S3 | `ground_station` | COM11 |
| UAV Simulator · ESP32 | `uav_simulator` | COM7 |

## Chuẩn bị

Cài **ESP-IDF 5.4.5** và mở **ESP-IDF PowerShell 5.4.5**. Nếu dùng terminal VS Code, kích hoạt ESP-IDF trong từng terminal rồi chạy `idf.py --version` để kiểm tra. Bắt đầu ở thư mục gốc dự án.

Đổi cổng COM và địa chỉ MAC peer nếu dùng cặp bo khác. Mỗi cặp firmware dùng chung khóa 16 byte trong `secure_proto/link_key.local.h`. Nếu chưa có file khóa, tạo một lần bằng lệnh sau:

```powershell
if (!(Test-Path -LiteralPath 'secure_proto/link_key.local.h')) {
    python -c "from pathlib import Path; import secrets; Path('secure_proto/link_key.local.h').write_text('#pragma once\n#include <stdint.h>\nstatic const uint8_t link_key[16] = {' + ', '.join(hex(x) for x in secrets.token_bytes(16)) + '};\n', encoding='utf-8')"
}
```


## Chạy truyền nhận giữa hai bo

Trong terminal UAV đã kích hoạt ESP-IDF, chạy lệnh sau từ thư mục gốc rồi chờ log `RX_READY`:

```powershell
Set-Location uav_simulator
idf.py -p COM7 flash monitor
```

Trong terminal GS đã kích hoạt ESP-IDF, chạy từ thư mục gốc:

```powershell
Set-Location ground_station
idf.py -p COM11 flash monitor
```

GS in `SEQ #… | RTT = … us`. UAV in payload `11 22 33 44` và kết quả echo.

Hai firmware chính giữ mã đo kích thước khung, thời gian đóng gói/xử lý và callback/RSSI. GS cũng giữ chế độ quét giới hạn cho nhiệm vụ 3. Bộ đo và xuất ảnh mở rộng nằm trong `test/test ver_02`.

## Chạy bộ 4 bài kiểm thử

Thoát hai monitor bằng **Ctrl+]** để nhả cổng COM. Trong terminal đã kích hoạt ESP-IDF, quay về thư mục gốc dự án rồi chạy:

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_01\run_test.py' --gs-port COM11 --uav-port COM7
```

Nếu thiếu Matplotlib, chạy `& $idfPython -m pip install matplotlib`. Ảnh được tạo khi chạy trong `doct/test ver_01/run_XX/`. Xem [cách chạy từng bài và đọc kết quả](test/test%20ver_01/README.md). Để quay lại chế độ truyền nhận thường, nạp lại firmware thường cho cả hai bo.

## Chạy bộ đo mở rộng

Từ thư mục gốc trong terminal ESP-IDF, đóng các monitor đang giữ COM7 và COM11. Chọn bài cần chạy.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_02\run_test.py' distance --meters 5
& $idfPython '.\test\test ver_02\run_test.py' distance --all-meters
& $idfPython '.\test\test ver_02\run_test.py' sweep
& $idfPython '.\test\test ver_02\run_test.py' ram
```

`--meters` đo một mốc. `--all-meters` nạp một lần rồi đo 5, 10, 20, 40, 60, 80 và 100 m. Sau mỗi lần đổi vị trí, nhấn RST trên GS khi tool nhắc. Terminal hiển thị tiến trình. Thêm `--verbose` để xem toàn bộ log serial.

Mỗi lần chạy lệnh tạo một `doct/test ver_02/run_XX/`. Với `--all-meters`, cả dãy dùng chung thư mục lượt chạy, có log riêng từng mốc và một báo cáo tổng. Xem [cách đo và đọc từng báo cáo](test/test%20ver_02/README.md).
