# UAV_VXL

Hệ thống truyền lệnh điều khiển bảo mật giữa **Ground Station** và **UAV Simulator** trên nền tảng **ESP-IDF (C)** sử dụng **ESP-NOW** kết hợp đóng khung **29-byte overhead**, **CRC-16/CCITT-FALSE**, mã hóa xác thực **AES-128-GCM** (`mbedTLS`) và chống phát lại (**Anti-Replay** dùng `SessionID` lưu NVS + `SeqID`).

## Cấu trúc thư mục

- `components/secure_proto/`: Thư viện giao thức dùng chung (khung 29 B, CRC-16, AES-128-GCM, AAD & Nonce).
- `ground_station/`: Firmware trạm mặt đất (**ESP32-S3-N16R8**, `esp32s3`) chạy 4 bài test KPI đề bài (500 gói) và tách riêng `payload_source`.
- `uav_simulator/`: Firmware mô phỏng UAV (**ESP32-D0WD-V3**, `esp32`) kiểm tra 4 lớp bảo mật và tách riêng `payload_handler` để dễ cắm cảm biến góc nghiêng/IMU.
- `tools/`: Script tự động chạy 4 bài test trên 2 mạch (`run_benchmark.py`), cập nhật `docs/uav2_benchmark.csv` (18 cột) và vẽ 4 biểu đồ đơn giản (`plot_benchmark.py`).
- `run_test.bat`: Chạy nhanh 1 chạm trên Windows (~35 giây) để đo lại và tự cập nhật CSV + 4 biểu đồ.
- `docs/`: File dữ liệu duy nhất `uav2_benchmark.csv`, 4 biểu đồ đánh giá KPI, sơ đồ giao thức và trang web trình chiếu tương tác (`uav2_protocol_animation.html`).

## 4 bài test bám sát KPI đề bài UAV-2 (500 gói)

1. **Bài 1 — Truyền lệnh bình thường (`VALID_CMD`, 200 gói @ `10 Hz`):** `50` gói × 4 mức tải `16, 32, 64, 128 B` → đo `RTT trung bình`, `P95 (≤ 200 ms)`, `mất gói (%)`, `overhead (29 B/gói)`.
2. **Bài 2 — Chống phát lại (`REPLAY`, 100 gói):** `50` gói phát lại trong phiên + `50` gói dùng mã phiên cũ → kiểm chứng chặn `100%`.
3. **Bài 3 — Lỗi đường truyền (`CRC_ERROR`, 100 gói):** tự đảo `1 bit` dữ liệu trước khi gửi → kiểm chứng chặn `100%`.
4. **Bài 4 — Tấn công sửa gói (`AUTH_TAMPER`, 100 gói):** tự sửa gói rồi tính lại CRC-16 mới (`50` sửa Ciphertext + `50` sửa Header AAD) → kiểm chứng `AES-128-GCM + AAD`.

## Chạy nhanh

```bat
run_test.bat
```
