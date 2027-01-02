# 📡 UAV Secure Link — Truyền lệnh UAV qua ESP-NOW

> **UAV-02** là bài tập lớn về truyền lệnh giữa **Ground Station (ESP32-S3)** và **UAV Simulator (ESP32)**. Hai bo giao tiếp qua ESP-NOW, dùng AES-128-GCM ở tầng ứng dụng cho khung lệnh. Bo mô phỏng gửi phản hồi để trạm mặt đất đo độ trễ khứ hồi (RTT).

Repo chứa firmware cho hai bo, thành phần giao thức dùng chung và hai bộ kiểm thử, đo đạc. **UAV Simulator** là bo nhận trên bàn thử, dùng để kiểm tra đường truyền và xử lý gói tin. [Báo cáo UAV-02](https://docs.google.com/document/d/19awJ8jSkJFBb2iOr9Ij_dip3ZQZdsDM7zHOqCdTgjJA/edit?tab=t.k511w28uexhj#heading=h.ezgkgupv4u0m)

---

## ✨ Điểm nổi bật

- **Liên kết trực tiếp giữa hai bo.** Firmware đăng ký địa chỉ MAC của bo bên kia và dùng cùng kênh Wi-Fi cho ESP-NOW.
- **Khung lệnh xác thực ở tầng ứng dụng.** Thành phần `secure_proto` dùng mbedTLS cho AES-128-GCM và CRC-16 để phát hiện lỗi khung.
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
| **Máy tính thu log** | Nạp firmware qua USB, đọc serial và chạy script cho từng bộ đo. |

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

### Chạy cả bốn bài ver_01

Đóng Serial Monitor trên cả hai bo. Từ gốc repo trong ESP-IDF PowerShell, chạy:

~~~powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_01\run_test.py' --gs-port COM11 --uav-port COM7
~~~

Bỏ tùy chọn `--case` để runner chạy lần lượt cả bốn bài. Sau lượt chạy, xem trạng thái từng bài trong `test/test ver_01/build/results/run_XX/suite_summary.json`.

### Chạy bài đo ver_02

Ví dụ chạy bài đo tại **5 m** từ gốc repo trong ESP-IDF PowerShell, sau khi đóng hai monitor.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
& $idfPython '.\test\test ver_02\run_test.py' distance --meters 5 --gs-port COM11 --uav-port COM7
```

Bộ đo mở rộng lưu báo cáo trong `doct/test ver_02/run_XX/`. Sau lượt đo, nạp lại firmware demo cho cả hai bo để quay về chế độ truyền nhận thường.

## 📁 Cấu trúc repo

```text
ground_station/          Firmware trạm mặt đất và mã thu số liệu
uav_simulator/           Firmware nút nhận mô phỏng và trả echo
secure_proto/            Định dạng khung và tích hợp mbedTLS dùng chung
test/
├── test ver_01/         Kiểm thử truyền nhận và xử lý khung
└── test ver_02/         Đo khoảng cách, quét kích thước tải và RAM
```
