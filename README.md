# UAV_VXL

Hệ thống truyền lệnh điều khiển bảo mật giữa **Ground Station** và **UAV Simulator** trên nền tảng **ESP-IDF (C)** sử dụng **ESP-NOW** kết hợp đóng khung **29-byte overhead**, **CRC-16/CCITT-FALSE**, mã hóa xác thực **AES-128-GCM** (`mbedTLS`) và cơ chế chống phát lại (**Anti-Replay** dùng `SessionID` lưu NVS + `SeqID`).

## Cấu trúc thư mục

- `components/secure_proto/`: Thư viện dùng chung cho cả 2 mạch (cấu hình liên kết, đóng/mở khung `proto_frame`, mã hóa/xác thực `proto_crypto` bằng AES-128-GCM).
- `ground_station/`: Firmware cho trạm mặt đất (**ESP32-S3-N16R8**, `esp32s3`) — tách riêng tầng nguồn dữ liệu `payload_source` và bộ đo hiệu năng / đối chứng Overhead (800 gói).
- `uav_simulator/`: Firmware cho bộ mô phỏng UAV (**ESP32-D0WD-V3**, `esp32`) — kiểm tra 4 lớp bảo mật (`Framing/CRC → Anti-Replay → AES-128-GCM → Commit & Handler`) và tách riêng tầng xử lý lệnh `payload_handler` để dễ cắm thêm cảm biến góc nghiêng/IMU.
- `tools/`: Script tự động thu dữ liệu trực tiếp từ 2 mạch ESP32 (`run_benchmark.py`), tự cập nhật file CSV duy nhất và vẽ lại bộ biểu đồ đánh giá (`plot_benchmark.py`).
- `run_test.bat`: Chạy nhanh 1 chạm trên Windows để đo lại trên 2 mạch và tự động cập nhật `docs/uav2_benchmark.csv` + biểu đồ.
- `docs/`: File dữ liệu thực nghiệm duy nhất (`uav2_benchmark.csv`), các sơ đồ kiến trúc, biểu đồ đánh giá 300-DPI và trang web trình chiếu tương tác (`uav2_protocol_animation.html`).

## Cấu trúc khung bản tin (Overhead cố định 29 byte)

```text
[0..1] SOF (0xAA 0x55) | [2..5] SessionID (LE) | [6..9] SeqID (LE) | [10] Len (16..128)
| [11..10+L] Ciphertext | [11+L..26+L] GCM Tag (16 B) | [27+L..28+L] CRC-16/CCITT-FALSE (LE)
```

- **Header AAD (9 B):** `SessionID (4 B) + SeqID (4 B) + Len (1 B)`
- **Nonce (12 B, tự tái tạo hai đầu):** `SessionID (4 B) + SeqID (4 B) + "UAV2" (4 B)`
- **Tổng chiều dài khung:** `45 .. 157 B` (`<= 250 B` giới hạn ESP-NOW v1.0)

## Hướng dẫn biên dịch, nạp & chạy đo lại (ESP-IDF v5.4.5)

```bash
# 1. Ground Station (ESP32-S3)
cd ground_station
idf.py set-target esp32s3
idf.py build
idf.py -p COM8 flash

# 2. UAV Simulator (ESP32)
cd uav_simulator
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash

# 3. Chạy đo thực tế 800 gói -> tự cập nhật docs/uav2_benchmark.csv & vẽ lại biểu đồ
run_test.bat
```

*(Cập nhật địa chỉ MAC và khóa Pre-Shared Key trong `components/secure_proto/include/link_config.h` khi thay đổi phần cứng.)*
