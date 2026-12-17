# UAV_VXL — Hệ thống Truyền Lệnh Bảo Mật UAV-2 qua ESP-NOW (ESP-IDF)

Dự án xây dựng kênh truyền lệnh điều khiển bảo mật giữa **Ground Station** và **UAV Simulator** trên nền tảng **ESP-IDF (C)** sử dụng sóng không dây trực tiếp **ESP-NOW** (không cần router), tích hợp:
- Đóng khung bản tin cố định **29 byte overhead** (hỗ trợ payload `16–128 B`, tổng khung `45–157 B ≤ 250 B` giới hạn ESP-NOW v1.0).
- Kiểm tra lỗi đường truyền **CRC-16/CCITT-FALSE**.
- Mã hóa & xác thực tầng ứng dụng **AES-128-GCM** (`mbedTLS`) bảo vệ đồng thời dữ liệu và **Header AAD (9 B)**, tự tái tạo **Nonce (12 B)** ở hai đầu.
- Cơ chế **Anti-Replay** kết hợp `SessionID` lưu trong bộ nhớ NVS và số thứ tự `SeqID`.
- Kiến trúc tách riêng tầng ứng dụng (`payload_source` / `payload_handler`) để dễ mở rộng cắm cảm biến góc nghiêng/IMU (`0x02`) mà không cần sửa phần đóng khung hay mật mã.

---

## 1. Cấu trúc thư mục

```text
VXL-UAV/
├── components/secure_proto/   # Thư viện dùng chung: link_config.h, proto_frame, proto_crypto
├── ground_station/            # Firmware trạm mặt đất (ESP32-S3, chạy 4 bài test KPI 500 gói)
├── uav_simulator/             # Firmware mô phỏng UAV (ESP32, lọc & giải mã 4 lớp bảo mật)
├── tools/
│   ├── run_benchmark.py       # Tự động thu 500 gói từ 2 mạch, cập nhật CSV & gọi vẽ biểu đồ
│   └── plot_benchmark.py      # Vẽ 4 biểu đồ đánh giá KPI từ docs/uav2_benchmark.csv
├── docs/
│   ├── uav2_benchmark.csv     # File dữ liệu thực nghiệm duy nhất (500 dòng, 18 cột)
│   ├── bieu_do_1_do_tre_rtt.png
│   ├── bieu_do_2_overhead_goi_tin.png
│   ├── bieu_do_3_ket_qua_chan_tan_cong.png
│   ├── bieu_do_4_thoi_gian_xu_ly_uav.png
│   └── uav2_protocol_animation.html  # Trang web trình chiếu tương tác (mở offline bằng Chrome/Edge)
├── run_test.bat               # Nút chạy nhanh 1 chạm trên Windows (~35 giây)
└── README.md
```

---

## 2. Cấu trúc khung bản tin (Overhead = 29 Byte)

```text
[0..1] SOF (AA 55) | [2..5] SessionID (LE) | [6..9] SeqID (LE) | [10] Len (16..128)
| [11..10+L] Ciphertext | [11+L..26+L] GCM Tag (16 B) | [27+L..28+L] CRC-16 (LE)
```

- **Header AAD (`9 B`):** `SessionID (4 B) + SeqID (4 B) + Len (1 B)`
- **Nonce (`12 B`, tự tái tạo hai đầu):** `SessionID (4 B) + SeqID (4 B) + "UAV2" (4 B)`

---

## 3. Yêu cầu chuẩn bị trên Windows

1. **Phần cứng:** 2 mạch ESP32 (hiện đang cấu hình cho **ESP32-S3-N16R8** làm Ground Station và **ESP32-D0WD-V3** làm UAV Simulator) cùng 2 dây cáp USB truyền dữ liệu.
2. **Phần mềm:**
   - **ESP-IDF v5.4+** (cài qua *ESP-IDF Windows Installer*, mở bằng shortcut **ESP-IDF 5.4 CMD** hoặc **ESP-IDF 5.4 PowerShell**).
   - **Python 3** có sẵn `matplotlib` để vẽ biểu đồ (nếu chưa có thì cài bằng `pip install matplotlib`).
   - Driver USB-UART tương ứng (ví dụ **Silicon Labs CP210x** cho ESP32 thường; mạch ESP32-S3 cắm cổng `USB` gốc dùng trực tiếp USB-Serial/JTAG).

---

## 4. Hướng dẫn chạy code chi tiết trên Windows

### Bước 1: Kiểm tra cổng COM của 2 mạch

Cắm cả 2 mạch ESP32 vào máy tính, mở **PowerShell** và chạy lệnh sau để xem đúng số cổng `COM`:

```powershell
Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match 'COM\d+' } | Select-Object Name, DeviceID
```

*(Hoặc kiểm tra trong **Device Manager → Ports (COM & LPT)**.)*
Ví dụ trên máy thử nghiệm:
- **Ground Station (`ESP32-S3`, cổng USB gốc):** `COM8`
- **UAV Simulator (`ESP32`, chip CP210x):** `COM5`

---

### Bước 2: Lấy địa chỉ MAC của 2 mạch ESP32

Mở **ESP-IDF 5.4 CMD** (hoặc **ESP-IDF 5.4 PowerShell**) từ Start Menu và chạy `esptool` để đọc địa chỉ MAC gốc của từng mạch (không cần nạp code trước):

```bat
REM Lấy địa chỉ MAC của Ground Station (thay COM8 bằng cổng thực tế)
python -m esptool --chip esp32s3 -p COM8 read_mac

REM Lấy địa chỉ MAC của UAV Simulator (thay COM5 bằng cổng thực tế)
python -m esptool --chip esp32 -p COM5 read_mac
```

*(Nếu không rõ tên chip, bạn có thể bỏ `--chip ...` để `esptool` tự nhận: `python -m esptool -p COM8 read_mac`.)*

Kết quả sẽ có dòng dạng `MAC: 68:ee:8f:4c:57:94`. Hãy cập nhật đúng 6 byte địa chỉ MAC của 2 mạch vào tệp `components/secure_proto/include/link_config.h`:

```c
#define WIFI_CHANNEL        1
#define GS_MAC_ADDR         { 0x68, 0xEE, 0x8F, 0x4C, 0x57, 0x94 }
#define UAV_MAC_ADDR        { 0x48, 0xAF, 0xF3, 0xDB, 0xAE, 0x98 }
```

*(Lưu ý: cả 2 mạch phải dùng chung `WIFI_CHANNEL` và khóa bí mật 16 byte `PROTO_AES_PSK_INIT` trong cùng tệp này.)*

---

### Bước 3: Biên dịch (Build) và Nạp firmware (Flash)

Trong cửa sổ **ESP-IDF 5.4 CMD** (thay `D:\VXL-UAV` bằng đường dẫn thư mục dự án trên máy bạn và thay `COM8`/`COM5` theo bước 1):

**1. Nạp Ground Station (`ESP32-S3`):**
```bat
cd /d D:\VXL-UAV\ground_station
idf.py set-target esp32s3
idf.py build
idf.py -p COM8 flash
```

**2. Nạp UAV Simulator (`ESP32`):**
```bat
cd /d D:\VXL-UAV\uav_simulator
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash
```

> **Mẹo nếu dùng CMD Windows bình thường (không mở qua shortcut ESP-IDF):** chạy thêm 1 dòng nạp môi trường trước khi dùng `idf.py`:
> ```bat
> call C:\Espressif\idf_cmd_init.bat <id_moi_truong_esp_idf>
> ```
> *(Nếu bạn dùng ESP32 thường thay cho ESP32-S3 ở Ground Station, hãy đổi `set-target esp32` và bỏ dòng `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y` trong `ground_station/sdkconfig.defaults`.)*

---

### Bước 4: Chạy 4 bài kiểm thử (500 gói), tự động cập nhật CSV và vẽ biểu đồ

Sau khi nạp xong 2 mạch, đảm bảo **không mở cổng COM ở cửa sổ monitor nào khác** và **đóng file `docs/uav2_benchmark.csv` nếu đang mở trong Excel**, sau đó chạy:

- **Cách 1 — Chạy nhanh 1 chạm (khuyên dùng):** bấm đúp tệp `run_test.bat` hoặc gõ trong CMD/PowerShell:
  ```bat
  run_test.bat
  ```
- **Cách 2 — Chạy trực tiếp bằng Python của ESP-IDF** (tự động nhận cổng COM):
  ```powershell
  C:\Espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe tools\run_benchmark.py
  ```
  Nếu muốn chỉ định thủ công cổng COM:
  ```powershell
  C:\Espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe tools\run_benchmark.py --gs-port COM8 --uav-port COM5
  ```
- **Chỉ vẽ lại 4 biểu đồ từ dữ liệu CSV hiện có** (không cần cắm mạch):
  ```powershell
  python tools\plot_benchmark.py
  ```

Sau khoảng **35 giây**, toàn bộ **500 gói** sẽ hoàn tất, tự động cập nhật `docs/uav2_benchmark.csv` (18 cột) và vẽ mới 4 biểu đồ đơn lẻ trong thư mục `docs/`.

---

### Bước 5: Xem log trực tiếp (Monitor) trên từng mạch *(tùy chọn)*

Trong **ESP-IDF 5.4 CMD** (nhấn `Ctrl + ]` để thoát monitor):

```bat
REM Xem log Ground Station
cd /d D:\VXL-UAV\ground_station
idf.py -p COM8 monitor

REM Xem log UAV Simulator
cd /d D:\VXL-UAV\uav_simulator
idf.py -p COM5 monitor
```

---

## 5. Tóm tắt 4 bài test & Kết quả thực nghiệm (500/500 gói đạt)

1. **Bài 1 — Truyền lệnh bình thường (`VALID_CMD`, 200 gói @ `10 Hz`):** `50` gói × 4 mức tải `16, 32, 64, 128 B` → tỉ lệ mất gói **`0,0%`**, độ trễ khứ hồi `RTT` trung bình **`4,95 – 8,04 ms`**, **`P95 = 7,03 – 13,75 ms`** (`≤ 200 ms`), overhead cố định **`29 B/gói`** (`64,4% → 18,5%`).
2. **Bài 2 — Chống phát lại (`REPLAY`, 100 gói):** `50` gói lặp lại trong phiên + `50` gói dùng mã phiên cũ → UAV chặn **`100/100` (`100%`)** tại Lớp 2 (trung bình `170,0 µs`).
3. **Bài 3 — Lỗi đường truyền (`CRC_ERROR`, 100 gói):** tự đảo `1 bit` dữ liệu trước khi gửi → UAV chặn **`100/100` (`100%`)** tại Lớp 1 (trung bình `123,5 µs`).
4. **Bài 4 — Tấn công sửa gói (`AUTH_TAMPER`, 100 gói):** sửa `1 bit` bản mã (`50` gói) và sửa `SeqID` trong Header AAD (`50` gói) kèm tính lại CRC-16 hợp lệ → UAV chặn **`100/100` (`100%`)** tại Lớp 3 AES-128-GCM (trung bình `545,9 µs`).

*(Mở tệp `docs/uav2_protocol_animation.html` trực tiếp bằng Chrome/Edge để xem mô phỏng trực quan khung 29 byte, luồng mã hóa AES-128-GCM/GMAC/AAD và hoạt ảnh đóng/mở gói 2 cột.)*

---

## 6. Báo cáo đo kiểm mở rộng (Biểu đồ 5–10)

Xem đầy đủ nội dung bài test, số liệu thực nghiệm và nhận xét chi tiết cho **Biểu đồ 5–10** tại [docs/BAO_CAO_DO_KIEM_MO_RONG.md](docs/BAO_CAO_DO_KIEM_MO_RONG.md):

- **Biểu đồ 5 (`bieu_do_5_khoang_cach.png`):** Đo RTT & tỉ lệ mất gói theo cự ly `5 m`, `10 m`, `20 m`, `60 m`, `100 m LOS`.
- **Biểu đồ 6 (`bieu_do_6_thoi_gian_ngoai_vi.png`):** Thời gian thực thi từng ngoại vi (`NVS`, `WiFi/ESP-NOW`, `RMT LED`, `AES`, `Serial`, `TX CB`) & phân bố `RSSI` tại `20 m LOS`.
- **Biểu đồ 7 (`bieu_do_7_gioi_han_kich_thuoc.png`):** Quét giới hạn kích thước payload `16–240 B` (ngưỡng chuẩn `221 B / 250 B frame` vs mất gói kênh truyền).
- **Biểu đồ 8 (`bieu_do_8_tieu_thu_ram.png`):** Tiêu thụ RAM tĩnh (`DIRAM`/`DRAM`) và Heap động qua các giai đoạn trên GS & UAV.
- **Biểu đồ 9 (`bieu_do_9_aes_hw_vs_sw.png`):** Đối chiếu `mbedTLS HW AES` vs `mbedTLS SW AES` (`16–221 B`, thời gian `init`, dung lượng Flash/RAM).
- **Biểu đồ 10 (`bieu_do_10_so_sanh_4_che_do_asm.png`):** Test tổng hợp 4 chế độ (`SW_C`, `SW_ASM`, `HW_C`, `HW_ASM`) tại `60 m LOS` + microbenchmark CPU C thuần vs Xtensa Inline Assembly.

