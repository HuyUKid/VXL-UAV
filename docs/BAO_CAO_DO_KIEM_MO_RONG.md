# Báo cáo Đo kiểm Mở rộng Hệ thống Truyền Lệnh Bảo Mật UAV-2

Tài liệu này tổng hợp thiết kế bài đo, số liệu thực nghiệm và nhận xét chi tiết cho **6 biểu đồ mở rộng (`Biểu đồ 5 – 10`)**, bổ sung cho bộ 4 bài kiểm thử cơ bản (`Biểu đồ 1 – 4`).

---

## 1. Nội dung & Thiết kế các Bài Test Mở rộng

### 1.1. Cấu hình hệ thống thử nghiệm
- **Ground Station (GS):** `ESP32-S3-N16R8` (`Xtensa LX7` 240 MHz, hỗ trợ AES + GDMA, MAC `68:EE:8F:4C:57:94`), LED RGB WS2812 (`GPIO 48/38` qua RMT): nháy xanh lá khi `VALID_CMD` đạt, xanh dương khi chặn tấn công (`REPLAY`/`CRC`/`AUTH`), đỏ khi mất gói/lỗi.
- **UAV Simulator (UAV):** `ESP32-D0WD-V3` (`Xtensa LX6` 240 MHz, bộ tăng tốc AES phần cứng, MAC `48:AF:F3:DB:AE:98`), LED xanh dương (`GPIO 2`) nháy 5 Hz khi nhận chuỗi gói hợp lệ liên tiếp và tắt ngay khi hụt `SeqID` hoặc quá `300 ms` mất sóng.
- **Kênh truyền & Khung bản tin:** `ESP-NOW` (Wi-Fi Channel `1`, `WIFI_PS_NONE`), overhead cố định **`29 B/gói`** (`SOF 2 B + SessionID 4 B + SeqID 4 B + Len 1 B + GCM Tag 16 B + CRC-16 2 B`).
- **Stack tác vụ chính:** `CONFIG_ESP_MAIN_TASK_STACK_SIZE = 6144 B`.

### 1.2. Danh sách các bài đo đã thực hiện
1. **Đo theo khoảng cách (`5 m`, `10 m`, `20 m` L1/L2, `60 m`, `100 m LOS`):** mỗi mốc phát `200` gói `VALID_CMD` (`10 Hz`, 4 mức `16, 32, 64, 128 B`) và `300` gói tấn công (`REPLAY`, `CRC_ERROR`, `AUTH_TAMPER`) để đo tỉ lệ mất gói, RTT trung bình / P95 / Max, jitter và tỉ lệ chặn tấn công.
2. **Đo chi tiết thời gian ngoại vi & RSSI (`20 m` & `60 m LOS`):** đo thời gian khởi tạo 1 lần (`NVS`, `WiFi + ESP-NOW`, `RMT LED`, `AES_CTX`, `NVS R/W`) và thời gian từng công đoạn trên mỗi gói (`payload_us`, `enc_us`, `tx_call_us`, `tx_cb_us`, `echo_wait_us`, `dec_us`, `led_rmt_us`, `serial_us`) cùng cường độ tín hiệu `rssi_dbm`.
3. **Bài 5 — Quét giới hạn kích thước gói (`16 → 240 B` payload):** nâng trần khung lên `PROTO_MAX_PAYLOAD_LEN = 221 B` (`250 B` frame, ngưỡng tối đa của `ESP-NOW v1.0`), phát lần lượt `16, 32, 64, 128, 160, 192, 221 B` (`10` gói/mức) và kiểm tra từ chối vượt chuẩn tại `222 B`, `240 B` (`5` gói/mức) ở cả bàn thử (`0.5 m`), `20 m LOS` và `60 m LOS`.
4. **Đo tiêu thụ RAM tĩnh & Heap động:** dùng `idf.py size` (RAM tĩnh `.text/.data/.bss`) kết hợp `RAM_STAT` tại `BOOT`, `AFTER_WIFI_CRYPTO`, `AFTER_VALID`, `AFTER_ALL` (`free_heap`, `min_free_heap`, `largest_block`, `stack_hwm`).
5. **Đối chiếu `mbedTLS HW AES` vs `mbedTLS SW AES`:** biên dịch 2 bản firmware giống hệt nhau chỉ đảo cờ `CONFIG_MBEDTLS_HARDWARE_AES=y` / `n`, đo trên toàn dải `16–221 B` (`50` gói/mức từ `16–128 B`, `10` gói/mức từ `160–221 B`) kèm dung lượng Flash và tốc độ `proto_crypto_init`.
6. **Bài 6 — Test tổng hợp 4 chế độ (`SW_C`, `SW_ASM`, `HW_C`, `HW_ASM`) tại `60 m LOS`:**
   - Gộp cả 4 thuật toán vào **1 firmware duy nhất** trên cả 2 mạch (`BENCH_SELFTEST = PASS`, tự kiểm chứng 4 chế độ sinh khung byte y hệt nhau và giải mã đúng tuyệt đối):
     - `SW_C`: AES-128-GCM + GHASH + CRC-16 viết bằng **C thuần** (tính toán từng byte/bit, không bảng tra, không Assembly).
     - `SW_ASM`: AES-128 T-table + 4-bit Shoup GHASH + LUT CRC-16 tối ưu bằng **Xtensa Inline Assembly** (dùng chung cho cả LX6 và LX7).
     - `HW_C`: Tăng tốc phần cứng `mbedTLS HW AES-GCM` + CRC-16 **C thuần**.
     - `HW_ASM`: Tăng tốc phần cứng `mbedTLS HW AES-GCM` + CRC-16 LUT tối ưu **Xtensa Inline Assembly**.
   - Đồng bộ chế độ giải mã ở phía UAV theo dải `SeqID` (`10000 / 20000 / 30000 / 40000`) nên không bị lệch pha ngay cả khi rớt gói ở `60 m`. Phát `15` gói × `5` cỡ (`16, 32, 64, 128, 221 B`) × `4` chế độ = `300` gói không dây, sau đó chạy thêm microbenchmark CPU (`50` vòng lặp mã hóa/giải mã, `500` vòng lặp CRC-16) trên GS.

---

## 2. Kết quả & Nhận xét chi tiết cho từng Biểu đồ

### Biểu đồ 5 — Độ trễ RTT và tỉ lệ mất gói theo khoảng cách

![Biểu đồ 5: Độ trễ RTT và tỉ lệ mất gói theo khoảng cách](bieu_do_5_khoang_cach.png)

| Mốc đo (`200` gói `VALID_CMD`) | Thành công | Mất gói (%) | RTT TB (ms) | RTT P95 (ms) | RTT Max (ms) | Jitter (ms) | Chặn Replay / CRC / Auth |
|---|---:|---:|---:|---:|---:|---:|---|
| `5 m LOS` | 200/200 | 0.00% | 5.915 | 10.584 | 41.249 | 3.554 | 100 / 100 / 100 |
| `10 m LOS` | 200/200 | 0.00% | 6.476 | 11.022 | 22.364 | 2.503 | 100 / 100 / 100 |
| `20 m LOS (L1)` | 197/200 | 1.50% | 6.914 | 11.302 | 52.497 | 6.282 | 99 / 100 / 100 |
| `20 m LOS (L2)` | 197/200 | 1.50% | 14.761 | 34.577 | 65.229 | 10.366 | 98 / 75 / 77 *(100% gói tới được)* |
| `60 m LOS` | 167/200 | 16.50% | 18.734 | 51.575 | 78.473 | 15.374 | 99 / 100 / 93 *(100% gói tới được)* |
| `100 m LOS` | 1/200 | 99.50% | 69.743 | 69.743 | 69.743 | — | 5 / 93 / 97 |

**Nhận xét:**
- Trong dải **`5–20 m LOS`**, liên kết ESP-NOW rất ổn định (`0.0–1.5%` loss), RTT trung bình **`5.9–14.8 ms`** và P95 **`10.6–34.6 ms`**, thấp hơn rất nhiều so với ngưỡng đề bài (`≤ 200 ms`).
- Ở **`60 m LOS`** (`RSSI ≈ -83.6 dBm`), tỉ lệ rớt gói tăng lên **`16.50%`** và tăng rõ theo kích thước payload (`16 B`: `10%`, `32 B`: `4%`, `64 B`: `16%`, `128 B`: `36%`) vì gói dài dễ dính nhiễu kênh hơn; tuy vậy RTT P95 đạt **`51.58 ms`** (vẫn dưới ngưỡng `200 ms` gần 4 lần).
- Ở **`100 m LOS`**, đường truyền chạm rìa vùng phủ sóng của anten PCB (`99.5%` rớt ở pha `VALID_CMD`, độ trễ gói lọt vọt lên `69.7 ms` do retry liên tục).

---

### Biểu đồ 6 — Thời gian thực thi các ngoại vi & phân bố RSSI tại `20 m LOS`

![Biểu đồ 6: Thời gian thực thi các phần ngoại vi và phân bố RSSI](bieu_do_6_thoi_gian_ngoai_vi.png)

- **Khởi tạo 1 lần khi boot (`GS`):** `Wi-Fi + ESP-NOW = 116.2 ms`, `NVS flash init = 7.7 ms`, `NVS đọc/ghi SessionID = 9.6 ms`, `LED RGB RMT = 952 µs`, `AES_CTX init = 116 µs`.
- **Chi phí trên mỗi gói tại `20 m LOS` (`RSSI` trung bình `-82.7 dBm`, dải `-95 .. -74 dBm`, `n = 447`):**
  - Tạo payload: **`118.7 µs`** (P95 `123.0 µs`)
  - Điều khiển LED RGB RMT: **`195.0 µs`** (P95 `202.3 µs`)
  - Giải mã + kiểm 4 lớp trên UAV: **`260.4 µs`** (P95 `491.0 µs`)
  - Gọi API `esp_now_send`: **`506.8 µs`** (P95 `528.0 µs`)
  - Mã hóa AES-128-GCM + đóng khung + CRC trên GS: **`538.8 µs`** (P95 `687.0 µs`)
  - In log USB-Serial (`printf`): **`980.4 µs`** (P95 `1158.1 µs`)
  - Chờ echo sau `TX callback`: **`6.70 ms`** (P95 `26.38 ms`)
  - **Phát sóng + chờ MAC ACK/retry (`tx_cb_us`):** **`12.00 ms`** (P95 **`29.29 ms`**)

**Nhận xét:**
- Toàn bộ xử lý mật mã + ngoại vi (AES-GCM, CRC-16, tạo payload, RMT LED) trên MCU chỉ tốn **~`1,1–1,5 ms`**, hoàn toàn không phải điểm nghẽn.
- Yếu tố chi phối chính (>80% RTT) ở cự ly xa là **tầng vô tuyến MAC 802.11 / ESP-NOW (`tx_cb_us` + `echo_wait_us`)** khi phải tự động phát lại ở mức PHY khi `RSSI` xuống vùng `-82 .. -95 dBm`. Ngoài ra `printf` qua USB-Serial tốn gần `1 ms/gói`, có thể tắt khi bay thực tế để tiết kiệm chu kỳ CPU.

---

### Biểu đồ 7 — Quét giới hạn kích thước gói (`16 → 240 B`)

![Biểu đồ 7: Quét giới hạn kích thước gói](bieu_do_7_gioi_han_kich_thuoc.png)

| Payload (`B`) | Frame (`B`) | Tại bàn `0.5 m` (OK/Gửi, RTT) | Tại `20 m LOS` (OK/Gửi, RTT) | Tại `60 m LOS` (OK/Gửi, RTT) | Ghi chú |
|---:|---:|---|---|---|----|
| 16 | 45 | 10/10 (`7.01 ms`) | 9/10 (`16.11 ms`) | 10/10 (`16.20 ms`) | Đạt |
| 32 | 61 | 10/10 (`10.26 ms`) | 5/10 (`16.31 ms`) | 10/10 (`21.22 ms`) | Đạt |
| 64 | 93 | 10/10 (`7.13 ms`) | 6/10 (`23.03 ms`) | 10/10 (`18.70 ms`) | Đạt |
| 128 | 157 | 10/10 (`8.26 ms`) | 7/10 (`20.76 ms`) | 10/10 (`25.72 ms`) | Đạt |
| 160 | 189 | 10/10 (`9.18 ms`) | 3/10 (`36.06 ms`) | 10/10 (`19.74 ms`) | Mở rộng vượt 128 B |
| 192 | 221 | 10/10 (`9.97 ms`) | 0/10 (`LOST`) | 10/10 (`26.86 ms`) | Nhạy nhiễu kênh |
| **221** | **250** | **10/10 (`9.57 ms`)** | 0/10 (`LOST`) | 10/10 (`17.33 ms`) | **Trần cứng ESP-NOW v1.0** |
| **222** | **251** | **0/5 (`BAD_LENGTH`)** | **0/5 (`BAD_LENGTH`)** | **0/5 (`BAD_LENGTH`)** | **Chết cứng ngay tại tầng giao thức** |
| **240** | **269** | **0/5 (`BAD_LENGTH`)** | **0/5 (`BAD_LENGTH`)** | **0/5 (`BAD_LENGTH`)** | **Bị từ chối** |

**Nhận xét:**
- Có hai loại giới hạn rõ rệt: **(1) Giới hạn cứng của giao thức ESP-NOW v1.0** là `250 B` khung (`221 B` payload + `29 B` overhead) — chỉ cần tăng lên `222 B` (`251 B` frame) là bị từ chối ngay (`BAD_LENGTH`). **(2) Giới hạn thực dụng theo chất lượng kênh RF**: khi môi trường 2.4 GHz bị nhiễu (như lần quét tại `20 m`), gói `160–221 B` rớt mạnh (`3/10` → `0/10`) do airtime dài. Vì vậy gói lệnh điều khiển UAV nên giữ trong dải **`16–64 B`**.

---

### Biểu đồ 8 — Tiêu thụ RAM tĩnh và Heap động

![Biểu đồ 8: RAM Heap động còn trống qua các giai đoạn](bieu_do_8_tieu_thu_ram.png)

- **RAM tĩnh (`idf.py size` bản tiêu chuẩn 4 bài + LED + limit):**
  - `GS (ESP32-S3)`: `DIRAM = 114,795 / 341,760 B` (`33.59%`, gồm `.data 20,736 B`, `.bss 16,128 B`, `.text IRAM-in-DIRAM`), Image `747,624 B`.
  - `UAV (ESP32)`: `DRAM = 34,880 / 180,736 B` (`19.30%`, `.data 17,408 B`, `.bss 17,472 B`), Image `744,336 B`.
- **Heap động (`RAM_STAT`):**
  - `GS`: `325,700 B` (`BOOT`) → `274,712 B` (`AFTER_WIFI_CRYPTO`, Wi-Fi + ESP-NOW + AES chiếm **`~51.0 KB`**) → `274,124 B` (`AFTER_VALID`) → `268,732 B` (`AFTER_ALL`).
  - `UAV`: `277,096 B` (`BOOT`) → `212,700 B` (`AFTER_WIFI_CRYPTO`, Wi-Fi + ESP-NOW + AES chiếm **`~64.4 KB`**) → `212,512 B` (`AFTER_VALID` đến `AFTER_LIMIT` đứng im, **0 byte rò rỉ**).

**Nhận xét:**
- Giao thức bảo mật chỉ tốn vài trăm byte cho ngữ cảnh `mbedtls_gcm_context` + trạng thái replay; phần lớn RAM động (~`51–64 KB`) nằm ở driver Wi-Fi/ESP-NOW. Sau toàn bộ chuỗi test, cả hai chip đều còn dư **`> 212–268 KB` Heap**, thừa sức tích hợp thêm IMU, PID và telemetry thực tế.
- Khi nâng cấp lên bản 4 chế độ + `STACK = 6144 B`, `stack_hwm` còn dư rộng (`2,660–2,804 B` trên GS và `3,228 B` trên UAV), tránh nguy cơ tràn stack khi gọi các hàm mật mã.

---

### Biểu đồ 9 — So sánh `mbedTLS HW AES` và `mbedTLS SW AES`

![Biểu đồ 9: So sánh hiệu năng AES-128-GCM Phần cứng vs Phần mềm](bieu_do_9_aes_hw_vs_sw.png)

| Payload (`B`) | Frame (`B`) | GS Mã hóa HW (`µs`) | GS Mã hóa SW (`µs`) | Tăng tốc GS | UAV Giải mã HW (`µs`) | UAV Giải mã SW (`µs`) | Tăng tốc UAV | RTT HW (`ms`) | RTT SW (`ms`) |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 16 | 45 | 538.8 | 476.3 | **0.88x** | 284.6 | 648.9 | **2.28x** | 7.588 | 6.472 |
| 32 | 61 | 561.6 | 550.0 | **0.98x** | 311.2 | 755.3 | **2.43x** | 6.883 | 7.082 |
| 64 | 93 | 600.0 | 693.4 | **1.16x** | 366.0 | 937.9 | **2.56x** | 5.734 | 8.137 |
| 128 | 157 | 677.8 | 982.4 | **1.45x** | 479.7 | 1281.2 | **2.67x** | 7.459 | 9.046 |
| 160 | 189 | 713.0 | 1125.1 | **1.58x** | 530.5 | 1447.0 | **2.73x** | 8.489 | 10.212 |
| 192 | 221 | 750.5 | 1269.2 | **1.69x** | 585.6 | 1618.3 | **2.76x** | 10.174 | 9.991 |
| 221 | 250 | 804.2 | 1403.7 | **1.75x** | 636.8 | 1788.2 | **2.81x** | 8.892 | 10.565 |

- **Khởi tạo & Flash:** `AES_CTX init` trên GS đạt **`117 µs`** (HW) vs **`489 µs`** (SW, chậm hơn **`4.18x`**); Flash HW nhỏ hơn SW **`5.7 KB`** trên GS (`748,420` vs `754,240 B`) và **`7.6 KB`** trên UAV (`744,340` vs `752,136 B`) do không phải lưu bảng tra T-table/GHASH `.rodata`. Heap động tương đương nhau (`~128–436 B` sai khác).

**Nhận xét:**
- Trên **`ESP32-S3` (GS)**: phần cứng AES-GCM dùng GDMA + ngắt nên có độ trễ khởi động cố định (~`400 µs`). Vì vậy ở gói rất nhỏ (`16–32 B`), SW ngang/nhanh nhẹ hơn (`0.88x–0.98x`); từ **`64 B` trở lên** HW vượt lên rõ rệt đạt **`1.75x`** ở `221 B`.
- Trên **`ESP32` (UAV)**: HW AES nhanh hơn SW trên toàn bộ dải kích thước (**`2.28x – 2.81x`**), giúp giải mã gói `221 B` giữ ở `636.8 µs` thay vì `1.79 ms`, giảm tải trực tiếp cho vòng điều khiển trên chip UAV.

---

### Biểu đồ 10 — So sánh tổng hợp 4 chế độ (`SW_C`, `SW_ASM`, `HW_C`, `HW_ASM`) tại `60 m LOS`

![Biểu đồ 10: So sánh tổng hợp 4 chế độ tại cự ly 60 m LOS](bieu_do_10_so_sanh_4_che_do_asm.png)

**A. Đo thực tế truyền qua sóng ESP-NOW ở `60 m LOS` (`15` gói/cỡ/chế độ):**

| Chế độ | `16 B` Enc / Dec (`µs`) | `32 B` Enc / Dec (`µs`) | `64 B` Enc / Dec (`µs`) | `128 B` Enc / Dec (`µs`) | `221 B` Enc / Dec (`µs`) | OK / Gửi | RSSI TB (`dBm`) |
|---|---:|---:|---:|---:|---:|---:|---:|
| **`SW_C`** (C thuần, không ASM) | 1123.0 / 1245.9 | 1508.9 / 1704.2 | 2281.9 / 2579.6 | 3810.5 / 4389.1 | 6154.8 / 7100.4 | 72/75 | -86.5 |
| **`SW_ASM`** (T-table + Shoup + Xtensa ASM) | **191.5 / 157.3** | **212.6 / 173.1** | **249.8 / 223.6** | **335.5 / 319.2** | **449.8 / 466.4** | 69/75 | -85.3 |
| **`HW_C`** (AES HW + CRC C thuần) | 544.7 / 328.8 | 563.1 / 341.7 | 603.7 / 394.6 | 682.7 / 504.9 | 805.4 / 664.3 | 75/75 | -82.2 |
| **`HW_ASM`** (AES HW + CRC Xtensa ASM) | 524.8 / 283.3 | 528.7 / 294.7 | 546.9 / 328.9 | 586.9 / 390.1 | 654.3 / 485.4 | 75/75 | -82.8 |

**B. Microbenchmark CPU thuần trên GS (`ESP32-S3`, `50` vòng lặp enc/dec, `500` vòng lặp CRC-16):**

| Chế độ | `16 B` Enc / Dec / CRC (`µs`) | `64 B` Enc / Dec / CRC (`µs`) | `128 B` Enc / Dec / CRC (`µs`) | `221 B` Enc / Dec / CRC (`µs`) |
|---|---:|---:|---:|---:|
| **`SW_C`** | 1010.22 / 1002.20 / 30.65 | 2168.70 / 2176.38 / 65.32 | 3695.58 / 3671.22 / 110.22 | 6022.30 / 6061.44 / 178.08 |
| **`SW_ASM`** | **55.40 / 56.76 / 3.90** | **114.02 / 117.30 / 7.79** | **194.58 / 197.94 / 13.00** | **316.72 / 319.82 / 20.56** |
| **`HW_C`** | 161.50 / 158.32 / 30.64 | 217.60 / 217.78 / 65.32 | 296.24 / 296.00 / 110.11 | 416.70 / 418.04 / 178.71 |
| **`HW_ASM`** | 132.12 / 131.46 / 3.88 | 161.80 / 165.38 / 7.99 | 198.64 / 204.24 / 13.00 | 261.08 / 261.06 / 20.56 |

**Nhận xét:**
1. **Hiệu quả tối ưu Assembly + Bảng tra (`SW_ASM` vs `SW_C`):** Ở code C thuần không tối ưu (`SW_C`), mã hóa/giải mã mất tới `6.0–7.1 ms` ở gói `221 B` (tốn đáng kể ngân sách CPU ở `10–50 Hz`). Khi chuyển sang T-table AES + 4-bit Shoup GHASH + LUT CRC-16 viết bằng **Xtensa Inline Assembly (`SW_ASM`)**, tốc độ tăng vọt **`13.7x – 15.2x`** khi chạy thực tế qua sóng và **`18.2x – 19.0x`** khi warm cache (`6022 → 316.7 µs` ở `221 B`).
2. **Tại sao `SW_ASM` vượt cả `HW_C` ở gói `≤ 221 B`:** Vì `SW_ASM` giữ sẵn `rk_words` và bảng `ghash_hh/hl` đã tính trước trong RAM nên không tốn chi phí gọi GDMA, xử lý ngắt và tái sinh khóa phụ `H` mỗi lần gọi `mbedtls_gcm_crypt_and_tag` như `HW_C` (đặc biệt khi cache vừa bị quét bởi Wi-Fi/Serial giữa các gói `55 ms`, `HW_C` mất `545–805 µs` còn `SW_ASM` chỉ mất `191–450 µs`). Tuy nhiên phần mềm bảng tra có đánh đổi thêm ~`5 KB` bảng RAM/Flash tĩnh và nhạy cảm hơn với cache-timing nếu xét mô hình tấn công vật lý.
3. **Tối ưu phần cứng kết hợp Assembly (`HW_ASM` vs `HW_C`):** Chỉ riêng thay hàm CRC-16 bit-by-bit sang bảng tra + Xtensa ASM (`proto_crc16_ccitt_asm`) giúp tính CRC nhanh hơn **`7.9x – 8.7x`** (`178.1 → 20.56 µs` ở `221 B`), kéo tổng thời gian `HW_ASM` giảm **`151 µs`** khi mã hóa (`805.4 → 654.3 µs`) và **`179 µs`** khi giải mã (`664.3 → 485.4 µs`) ở gói `221 B` mà vẫn giữ nguyên lớp bảo mật bằng phần cứng AES-GCM.

---

## 3. Danh mục file dữ liệu CSV gốc trong `docs/`
- `uav2_distance_summary.csv`, `uav2_distance_raw.csv` — KPI tổng hợp và dữ liệu từng gói các mốc `5 m`, `10 m`, `20 m` (L1/L2), `60 m`, `100 m LOS`.
- `uav2_profile_20m_LOS_periph.csv`, `uav2_profile_20m_LOS_limit.csv`, `uav2_profile_20m_LOS_ram.csv` — Hồ sơ chi tiết ngoại vi, RSSI, giới hạn gói và RAM tại `20 m LOS`.
- `uav2_packet_limit.csv`, `uav2_ram_stats.csv` — Quét giới hạn `16–240 B` và RAM 2 nút tại bàn (`0.5 m`).
- `uav2_aes_hw_vs_sw_summary.csv`, `uav2_aes_hw_vs_sw_meta.csv`, `uav2_aes_hw_vs_sw_raw.csv` — Dữ liệu đối chiếu `mbedTLS HW AES` vs `SW AES`.
- `uav2_combined_60m_LOS_modes_summary.csv`, `uav2_combined_60m_LOS_modes_raw.csv`, `uav2_combined_60m_LOS_micro.csv`, `uav2_combined_60m_LOS_periph.csv`, `uav2_combined_60m_LOS_limit.csv`, `uav2_combined_60m_LOS_ram.csv` — Bộ dữ liệu tổng hợp `Bài 1–6` và 4 chế độ (`SW_C`, `SW_ASM`, `HW_C`, `HW_ASM`) tại `60 m LOS`.
