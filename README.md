# 📡 UAV Secure Link — Giao thức truyền lệnh mã hóa AES qua ESP-NOW

> **UAV-2** là bài tập lớn môn **Vi xử lý** về giao thức truyền lệnh mã hóa AES giữa hai vi điều khiển. Nhóm triển khai phương án RF bằng **ESP-NOW** giữa **Ground Station (ESP32-S3)** và **UAV Simulator (ESP32)**. Khung lệnh dùng **AES-128-GCM** và **CRC-16**. Bo mô phỏng trả echo để trạm mặt đất đo độ trễ khứ hồi (RTT).

Repo chứa firmware cho hai bo, thành phần giao thức dùng chung và hai bộ kiểm thử, đo đạc. **UAV Simulator** là bo nhận trên bàn thử, dùng để kiểm tra đường truyền và xử lý gói tin. [Đề bài môn Vi xử lý, mục UAV-2](https://docs.google.com/document/d/1IAzLv03VukGBquifWKl1TQUHbS4sqHrM3UVJ3x4bBYg/edit?tab=t.0) · [Báo cáo đo đạc](https://docs.google.com/document/d/19awJ8jSkJFBb2iOr9Ij_dip3ZQZdsDM7zHOqCdTgjJA/edit?tab=t.k511w28uexhj#heading=h.ezgkgupv4u0m)

---

## ✨ Điểm nổi bật

- **Liên kết trực tiếp giữa hai bo.** Firmware đăng ký địa chỉ MAC của bo bên kia và dùng cùng kênh Wi-Fi cho ESP-NOW.
- **Khung lệnh xác thực ở tầng ứng dụng.** Thành phần `secure_proto` dùng AES-128-GCM qua mbedTLS để mã hóa và xác thực lệnh. CRC-16 giúp phát hiện lỗi khung.
- **Đo trên phần cứng.** Ground Station đo RTT qua gói phản hồi. Bộ đo mở rộng thu thêm RSSI, tỉ lệ thiếu phản hồi, kích thước khung và heap nội.
- **Tự động hóa thu dữ liệu.** Script Python điều phối lượt đo qua cổng serial và xuất log, bảng số liệu hoặc biểu đồ theo từng bài.

## 🧭 Kiến trúc

```text
Ground Station (ESP32-S3)                     UAV Simulator (ESP32)
  Tạo lệnh                                      Kiểm tra và mở khung
  Đóng khung với secure_proto ── ESP-NOW ────►  Xử lý tải thử nghiệm
  Ghi RTT và trạng thái       ◄── ESP-NOW ────  Trả echo theo số thứ tự
```

| Thành phần | Vai trò |
| --- | --- |
| **Ground Station** | Quản lý phiên gửi, tạo số thứ tự, gửi lệnh và ghép phản hồi với gói đã phát để tính RTT. |
| **UAV Simulator** | Nhận khung, kiểm tra định dạng và xác thực nội dung lệnh, rồi phản hồi khi xử lý thành công. |
| **`secure_proto`** | Định nghĩa khung và dùng mbedTLS cho mã hóa, xác thực và giải mã ở hai đầu. |
| **Máy tính thu log** | Dùng cổng COM của từng bo để nạp firmware và đọc log serial. |

Đề bài cho phép dùng UART hoặc RF giữa hai vi điều khiển. Trong bản triển khai này, lệnh và echo giữa hai bo đi qua ESP-NOW. USB/serial nối từng bo với máy tính để nạp firmware và thu log.

Firmware demo trên `main` gửi tải thử nghiệm **4 byte**. Các bộ đo dùng firmware và kịch bản riêng. Báo cáo trình bày cấu hình đo mở rộng, gồm phép so sánh triển khai AES và đo theo cự ly. RTT là thời gian **khứ hồi** và chỉ thống kê trên các gói có echo.

## 🧰 Phần cứng và công cụ

| Thành phần | Cấu hình |
| --- | --- |
| Ground Station | ESP32-S3, dự án ESP-IDF tại `ground_station/`, cổng ví dụ **COM11** |
| UAV Simulator | ESP32, dự án ESP-IDF tại `uav_simulator/`, cổng ví dụ **COM7** |
| Đường vô tuyến | ESP-NOW 2,4 GHz, mặc định kênh 1 trong firmware demo |
| Build và nạp | ESP-IDF **5.4.5**, `idf.py`, hai cáp USB có truyền dữ liệu |
| Tổng hợp phép đo | Python trong môi trường ESP-IDF, pyserial và Matplotlib |

## 🛠️ Build và chạy demo

### Chuẩn bị

Mở ESP-IDF PowerShell 5.4.5, kiểm tra bằng `idf.py --version` rồi clone repo.

```powershell
git clone https://github.com/HuyUKid/uav-secure-link.git
Set-Location uav-secure-link
```

- Kiểm tra cổng COM trong Device Manager. Thay các cổng ví dụ bằng cổng của hai bo đang dùng.
- Nếu đổi bo, cập nhật MAC máy bên kia trong [firmware Ground Station](ground_station/main/ground_station.c) và [firmware UAV Simulator](uav_simulator/main/uav_simulator.c).
- Tạo khóa lab dùng chung một lần từ gốc repo. Hai firmware đọc cùng tệp cục bộ `secure_proto/link_key.local.h`, đã được loại khỏi Git.

```powershell
if (!(Test-Path -LiteralPath 'secure_proto/link_key.local.h')) {
    python -c "from pathlib import Path; import secrets; Path('secure_proto/link_key.local.h').write_text('#pragma once\n#include <stdint.h>\nstatic const uint8_t link_key[16] = {' + ', '.join(hex(x) for x in secrets.token_bytes(16)) + '};\n', encoding='utf-8')"
}
```

### Nạp và kiểm tra truyền nhận

1. Trong terminal ESP-IDF thứ nhất, chạy từ gốc repo để build và nạp UAV Simulator. Chờ log `RX_READY`.

   ```powershell
   idf.py -C uav_simulator -p COM7 build flash monitor
   ```

2. Trong terminal ESP-IDF thứ hai, chạy từ gốc repo để build và nạp Ground Station.

   ```powershell
   idf.py -C ground_station -p COM11 build flash monitor
   ```

Khi truyền nhận thành công, UAV in tải thử nghiệm và Ground Station in `SEQ #… | RTT = … us`. Thoát monitor bằng **Ctrl+]** để nhả cổng COM trước khi chạy script đo.

## 🧪 Kiểm thử và đo đạc

| Bộ | Dùng khi | Hướng dẫn |
| --- | --- | --- |
| **ver_01** | Cần kiểm tra truyền nhận bình thường và hành vi từ chối khung không hợp lệ | [Bộ bốn bài kiểm thử](test/test%20ver_01/README.md) |
| **ver_02** | Cần đo theo khoảng cách, quét kích thước tải hoặc theo dõi heap nội | [Bộ ba bài đo mở rộng](test/test%20ver_02/README.md) |

### Chuẩn bị trước khi chạy

Từ gốc repo trong ESP-IDF PowerShell, đóng Serial Monitor trên cả hai bo và tạo khóa lab theo bước chuẩn bị ở trên. Nếu đổi bo, cập nhật `peer_addr` trong firmware của bộ kiểm thử đang dùng.

- **ver_01** · [Ground Station](test/test%20ver_01/firmware/ground_station/main/ground_station.c) · [UAV Simulator](test/test%20ver_01/firmware/uav_simulator/main/uav_simulator.c)
- **ver_02** · [Ground Station](test/test%20ver_02/firmware/gs/main/ground_station.c) · [UAV Simulator](test/test%20ver_02/firmware/uav/main/uav_simulator.c)

Nếu môi trường ESP-IDF thiếu thư viện báo cáo hoặc serial, cài bằng chính Python của môi trường đó.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython -m pip install matplotlib pyserial
```

Các lệnh bên dưới sẽ build và nạp firmware kiểm thử. Sau lượt chạy, [nạp lại firmware demo](#nạp-và-kiểm-tra-truyền-nhận) cho cả hai bo để trở về chế độ truyền nhận thường.

### Chạy cả bốn bài ver_01

Dùng cả hai bo cho lượt chạy đầy đủ. Bài 1 đo truyền nhận qua ESP-NOW. Bài 2–4 kiểm tra xử lý khung trên Ground Station.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_01\run_test.py' --gs-port COM11 --uav-port COM7
```

Bỏ tùy chọn `--case` để chạy cả bốn bài. Thêm `--manual-reset` nếu cần nhấn nút reset theo lời nhắc. Xem trạng thái từng bài trong `test/test ver_01/build/results/run_XX/suite_summary.json` và biểu đồ trong `doct/test ver_01/run_XX/`.

### Chạy bài đo ver_02

Ví dụ dưới đây chạy bài đo tại **5 m**. Chờ lời nhắc, nhấn reset trên UAV rồi trên Ground Station khi hai bo đã ở đúng vị trí.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_02\run_test.py' distance --meters 5 --gs-port COM11 --uav-port COM7
```

Mở `distance.md` trong `doct/test ver_02/run_XX/` để xem báo cáo của lượt đo.

## 📁 Cấu trúc repo

```text
ground_station/          Firmware trạm mặt đất và mã thu số liệu
uav_simulator/           Firmware nút nhận mô phỏng và trả echo
secure_proto/            Định dạng khung và tích hợp mbedTLS dùng chung
test/
├── test ver_01/         Kiểm thử truyền nhận và xử lý khung
└── test ver_02/         Đo khoảng cách, quét kích thước tải và RAM
```
