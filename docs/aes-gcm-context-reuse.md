# Đề xuất tái sử dụng context AES-GCM trên hai ESP

Mình đề xuất giữ lại context AES-GCM trong lúc chương trình chạy, thay vì khởi tạo và hủy sau mỗi gói. Mục tiêu là giảm phần chuẩn bị bị lặp lại khi khóa không đổi.

Tài liệu này phân tích code ở commit [`996ff63`](https://github.com/HuyUKid/VXL-UAV/tree/996ff634a00e917f59f838047a5d8925de871548), kèm bản sửa mẫu để nhóm ghép và thử. PR chỉ thêm tài liệu, chưa thay firmware. Chưa có kết quả đo tốc độ trên hai board cho đề xuất này.

## 1. Code hiện tại đang làm gì?

Hai firmware cùng dùng `components/secure_proto/proto_crypto.c`:

| Board | Hàm của project | Hàm mbedTLS |
|---|---|---|
| Ground Station, ESP32-S3 | `proto_encrypt_and_pack()` | `mbedtls_gcm_crypt_and_tag()` |
| UAV Simulator, ESP32 | `proto_unpack_and_decrypt()` | `mbedtls_gcm_auth_decrypt()` |

Trong mỗi lần thực sự xử lý GCM, code đều chạy:

```text
Tạo context cục bộ → init → setkey → xử lý một gói → free
```

Ở [phía gửi](https://github.com/HuyUKid/VXL-UAV/blob/996ff634a00e917f59f838047a5d8925de871548/components/secure_proto/proto_crypto.c#L66), context được tạo sau khi chuẩn bị nonce, AAD và frame. Mã hóa xong, context bị hủy, rồi mới đóng khung và tính CRC.

Ở [phía nhận](https://github.com/HuyUKid/VXL-UAV/blob/996ff634a00e917f59f838047a5d8925de871548/components/secure_proto/proto_crypto.c#L131), code kiểm tra khung, CRC và replay trước. Nếu qua các bước này mới tạo context, đặt khóa, xác thực và giải mã. Context cũng bị hủy sau đó.

Khóa `AES_KEY` ở cả hai board hiện là hằng số. Nonce và AAD thay đổi theo từng gói. Vì vậy, phần phụ thuộc khóa có thể được giữ lại, còn phần phụ thuộc gói vẫn phải làm lại.

## 2. Điểm chưa hợp lý về hiệu năng

Cách hiện tại không sai về cách gọi API và việc tạo context mới cũng không tự gây rò rỉ bộ nhớ. Điểm cần cải thiện là bỏ đi phần chuẩn bị còn dùng được cho gói tiếp theo.

GCM có phần mã hóa bằng AES và phần xác thực GHASH. Với cùng một khóa, giá trị `H = AES_K(0^128)` và bảng dùng để nhân trong GHASH không phụ thuộc vào plaintext, nonce hay AAD của từng gói.

Trong [backend AES-GCM của ESP-IDF 5.4](https://github.com/espressif/esp-idf/blob/v5.4/components/mbedtls/port/aes/esp_aes_gcm.c#L411), `H` và bảng GHASH được tạo khi context còn ở trạng thái khởi tạo. Nếu giữ context sau một lần xử lý thành công, những lần tiếp theo có thể dùng lại dữ liệu này. Nếu luôn `free` rồi `init`, dữ liệu đó phải được tạo lại.

Với payload 16–128 byte, công việc chuẩn bị có thể chiếm một phần đáng kể so với xử lý payload. Chưa đo riêng nên chưa thể kết luận phần này chiếm bao nhiêu phần trăm thời gian.

Lưu ý về phần cứng: dùng mbedTLS không có nghĩa là AES chạy thuần phần mềm. ESP-IDF có cấu hình tăng tốc AES; cấu hình mặc định và cấu hình firmware đã nạp cần được phân biệt. Repo đang bỏ qua `sdkconfig`, nên phải kiểm tra bản build thực tế. Đề xuất này giảm chi phí quanh các lần xử lý GCM, không thay backend AES và không biến GHASH thành phần cứng. [Cấu hình của ESP-IDF 5.4](https://github.com/espressif/esp-idf/blob/v5.4/components/mbedtls/Kconfig#L388).

## 3. Cách xử lý đề xuất

Mỗi board giữ một `proto_crypto_ctx_t` riêng:

```text
Khởi động → init + setkey một lần
                     ↓
          Gói 1: nonce/AAD mới → GCM
          Gói 2: nonce/AAD mới → GCM
          Gói n: nonce/AAD mới → GCM
                     ↓
          Dừng dùng context → free
```

Các thay đổi cần ghép cùng nhau:

1. Trong `proto_crypto.h`, thêm kiểu context và hàm khởi tạo/giải phóng; đổi tham số đầu của hai hàm xử lý từ `key` sang `ctx`.
2. Trong `proto_crypto.c`, bỏ context cục bộ và chuỗi `init/setkey/free` ở từng gói; gọi GCM bằng `ctx->gcm`.
3. Trong mỗi `main.c`, khai báo context có thời gian sống đủ dài, khởi tạo trước khi xử lý gói và sửa tất cả chỗ gọi sang truyền context.
4. Ground Station giải phóng context sau khi hoàn tất các bài test. UAV giữ context trong vòng lặp nhận; chỉ giải phóng khi dừng xử lý hoặc đổi khóa.

Giữ nguyên định dạng frame, nonce 12 byte, AAD 9 byte, tag 16 byte, CRC và thứ tự kiểm tra replay. Chỉ cập nhật trạng thái replay sau khi xác thực thành công như bản hiện tại.

## 4. Code mẫu để ghép

Bản diff dưới đây áp dụng cho commit nêu ở đầu tài liệu. Chỉ sửa bốn file được liệt kê; đây là mẫu tích hợp, chưa phải firmware đã thử trên board. Nếu code nhóm đã đổi, cần đối chiếu trước khi ghép.

```diff
--- a/components/secure_proto/include/proto_crypto.h
+++ b/components/secure_proto/include/proto_crypto.h
@@ -6,6 +6,7 @@
 #include <stdint.h>
 #include "link_config.h"
 #include "proto_frame.h"
+#include "mbedtls/gcm.h"
 
 /*
  * MODULE BAO MAT AES-128-GCM (mbedTLS) & CHONG REPLAY
@@ -17,6 +18,17 @@
  */
 
 #define PROTO_NONCE_LEN  12
+
+/* Khoi tao bang {0}; moi context chi duoc mot task su dung tai mot thoi diem. */
+typedef struct {
+    mbedtls_gcm_context gcm;
+    bool ready;
+} proto_crypto_ctx_t;
+
+/* Tra 0 khi thanh cong, ma loi mbedTLS khi that bai. */
+int proto_crypto_init(proto_crypto_ctx_t *ctx,
+                      const uint8_t key[PROTO_AES_KEY_LEN]);
+void proto_crypto_free(proto_crypto_ctx_t *ctx);
 
 /* Trang thai chong Replay luu o phia UAV Simulator */
 typedef struct {
@@ -35,10 +47,10 @@
  * [HAM 2 - BEN GUI] Ma hoa payload bang AES-128-GCM, tao Tag 16 byte (co AAD bao ve Header),
  * roi dong khung 29 + L byte va tinh CRC-16.
  *
- * - Dau vao: key (16 B), session_id, seq_id, plaintext & payload_len (16..128 B)
+ * - Dau vao: ctx (da init va setkey), session_id, seq_id, plaintext & payload_len (16..128 B)
  * - Dau ra : out_buf (khung hoan chinh san sang gui ESP-NOW), out_len (29 + L byte)
  */
-proto_err_t proto_encrypt_and_pack(const uint8_t key[PROTO_AES_KEY_LEN],
+proto_err_t proto_encrypt_and_pack(proto_crypto_ctx_t *ctx,
                                    uint32_t session_id,
                                    uint32_t seq_id,
                                    const uint8_t *plaintext,
@@ -54,11 +66,11 @@
  *   3. Xac thuc GCM Tag + AAD va giai ma AES-128-GCM (neu sai -> bao AUTH_FAILED)
  *   4. CHI cap nhat replay_state SAU KHI xac thuc thanh cong (chong tan cong gia mao seq cao)
  *
- * - Dau vao: key (16 B), raw_buf & raw_len (nhan tu ESP-NOW), replay_state
+ * - Dau vao: ctx (da init va setkey), raw_buf & raw_len (nhan tu ESP-NOW), replay_state
  * - Dau ra : out_plain_frame (chua plaintext da giai ma khi tra ve PROTO_OK)
  *            out_new_session (tuy chon, != NULL -> tra ve true neu vua chuyen sang SessionID moi)
  */
-proto_err_t proto_unpack_and_decrypt(const uint8_t key[PROTO_AES_KEY_LEN],
+proto_err_t proto_unpack_and_decrypt(proto_crypto_ctx_t *ctx,
                                      const uint8_t *raw_buf,
                                      size_t raw_len,
                                      proto_replay_state_t *replay_state,
--- a/components/secure_proto/proto_crypto.c
+++ b/components/secure_proto/proto_crypto.c
@@ -2,6 +2,33 @@
 
 #include <string.h>
 #include "mbedtls/gcm.h"
+
+int proto_crypto_init(proto_crypto_ctx_t *ctx,
+                      const uint8_t key[PROTO_AES_KEY_LEN])
+{
+    if (ctx == NULL || key == NULL || ctx->ready) {
+        return MBEDTLS_ERR_GCM_BAD_INPUT;
+    }
+
+    mbedtls_gcm_init(&ctx->gcm);
+    int ret = mbedtls_gcm_setkey(&ctx->gcm, MBEDTLS_CIPHER_ID_AES,
+                                 key, PROTO_AES_KEY_LEN * 8);
+    if (ret != 0) {
+        mbedtls_gcm_free(&ctx->gcm);
+        return ret;
+    }
+    ctx->ready = true;
+    return 0;
+}
+
+void proto_crypto_free(proto_crypto_ctx_t *ctx)
+{
+    if (ctx != NULL && ctx->ready) {
+        mbedtls_gcm_free(&ctx->gcm);
+        ctx->ready = false;
+    }
+}
+
 
 static void write_u32_le(uint8_t *buf, uint32_t val)
 {
@@ -35,7 +62,7 @@
     out_nonce[11] = '2';
 }
 
-proto_err_t proto_encrypt_and_pack(const uint8_t key[PROTO_AES_KEY_LEN],
+proto_err_t proto_encrypt_and_pack(proto_crypto_ctx_t *ctx,
                                    uint32_t session_id,
                                    uint32_t seq_id,
                                    const uint8_t *plaintext,
@@ -44,7 +71,7 @@
                                    size_t out_buf_size,
                                    size_t *out_len)
 {
-    if (key == NULL || plaintext == NULL || out_buf == NULL || out_len == NULL) {
+    if (ctx == NULL || !ctx->ready || plaintext == NULL || out_buf == NULL || out_len == NULL) {
         return PROTO_ERR_INVALID_ARG;
     }
     if (payload_len < PROTO_MIN_PAYLOAD_LEN || payload_len > PROTO_MAX_PAYLOAD_LEN) {
@@ -63,24 +90,16 @@
     enc_frame.seq_id = seq_id;
     enc_frame.payload_len = payload_len;
 
-    mbedtls_gcm_context gcm;
-    mbedtls_gcm_init(&gcm);
-
-    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, PROTO_AES_KEY_LEN * 8);
-    if (ret == 0) {
-        /* Luu y: dung buffer input (plaintext) va output (enc_frame.payload) tach biet
-         * de tuong thich bo tang toc phan cung AES cua ESP32 / ESP32-S3. */
-        ret = mbedtls_gcm_crypt_and_tag(&gcm,
-                                        MBEDTLS_GCM_ENCRYPT,
-                                        payload_len,
-                                        nonce, sizeof(nonce),
-                                        aad, sizeof(aad),
-                                        plaintext,
-                                        enc_frame.payload,
-                                        PROTO_TAG_LEN,
-                                        enc_frame.tag);
-    }
-    mbedtls_gcm_free(&gcm);
+    /* Tach buffer input/output nhu ban hien tai. */
+    int ret = mbedtls_gcm_crypt_and_tag(&ctx->gcm,
+                                       MBEDTLS_GCM_ENCRYPT,
+                                       payload_len,
+                                       nonce, sizeof(nonce),
+                                       aad, sizeof(aad),
+                                       plaintext,
+                                       enc_frame.payload,
+                                       PROTO_TAG_LEN,
+                                       enc_frame.tag);
 
     if (ret != 0) {
         return PROTO_ERR_AUTH_FAIL;
@@ -90,14 +109,14 @@
     return proto_frame_pack(&enc_frame, out_buf, out_buf_size, out_len);
 }
 
-proto_err_t proto_unpack_and_decrypt(const uint8_t key[PROTO_AES_KEY_LEN],
+proto_err_t proto_unpack_and_decrypt(proto_crypto_ctx_t *ctx,
                                      const uint8_t *raw_buf,
                                      size_t raw_len,
                                      proto_replay_state_t *replay_state,
                                      proto_frame_t *out_plain_frame,
                                      bool *out_new_session)
 {
-    if (key == NULL || raw_buf == NULL || replay_state == NULL || out_plain_frame == NULL) {
+    if (ctx == NULL || !ctx->ready || raw_buf == NULL || replay_state == NULL || out_plain_frame == NULL) {
         return PROTO_ERR_INVALID_ARG;
     }
     if (out_new_session != NULL) {
@@ -128,20 +147,13 @@
     out_plain_frame->payload_len = enc_frame.payload_len;
     memcpy(out_plain_frame->tag, enc_frame.tag, PROTO_TAG_LEN);
 
-    mbedtls_gcm_context gcm;
-    mbedtls_gcm_init(&gcm);
-
-    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, PROTO_AES_KEY_LEN * 8);
-    if (ret == 0) {
-        ret = mbedtls_gcm_auth_decrypt(&gcm,
-                                       enc_frame.payload_len,
-                                       nonce, sizeof(nonce),
-                                       aad, sizeof(aad),
-                                       enc_frame.tag, PROTO_TAG_LEN,
-                                       enc_frame.payload,        /* ciphertext */
-                                       out_plain_frame->payload  /* plaintext */);
-    }
-    mbedtls_gcm_free(&gcm);
+    int ret = mbedtls_gcm_auth_decrypt(&ctx->gcm,
+                                      enc_frame.payload_len,
+                                      nonce, sizeof(nonce),
+                                      aad, sizeof(aad),
+                                      enc_frame.tag, PROTO_TAG_LEN,
+                                      enc_frame.payload,
+                                      out_plain_frame->payload);
 
     if (ret != 0) {
         /* Xoa sach buffer de khong bao gio ro ri du lieu chua xac thuc */
--- a/ground_station/main/main.c
+++ b/ground_station/main/main.c
@@ -23,6 +23,7 @@
 
 static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
 static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;
+static proto_crypto_ctx_t g_crypto = {0};
 
 /* Goi phan hoi 12 byte tu UAV -> GS de do RTT va nhan ket qua kiem tra */
 #define ECHO_MAGIC_0      0xBB
@@ -262,7 +263,7 @@
             payload_build_demo(*io_seq, plen, plain);
 
             int64_t t0 = esp_timer_get_time();
-            proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
+            proto_encrypt_and_pack(&g_crypto, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
             int64_t t1 = esp_timer_get_time();
 
             /* Luu lai goi hop le cuoi cung de dung cho Bai test 2 (Replay) */
@@ -301,7 +302,7 @@
         payload_build_demo(old_seq, plen, plain);
 
         int64_t t0 = esp_timer_get_time();
-        proto_encrypt_and_pack(AES_KEY, old_sess, old_seq, plain, plen, frame, sizeof(frame), &flen);
+        proto_encrypt_and_pack(&g_crypto, old_sess, old_seq, plain, plen, frame, sizeof(frame), &flen);
         int64_t t1 = esp_timer_get_time();
 
         send_and_record("REPLAY", "REPLAY_OLD_SESS", frame, flen, t0, t1 - t0, PROTO_ERR_REPLAY, true);
@@ -326,7 +327,7 @@
         payload_build_demo(*io_seq, plen, plain);
 
         int64_t t0 = esp_timer_get_time();
-        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
+        proto_encrypt_and_pack(&g_crypto, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
         int64_t t1 = esp_timer_get_time();
 
         /* Tu dao 1 bit trong phan Ciphertext de mo phong nhieu tren song */
@@ -355,7 +356,7 @@
         payload_build_demo(*io_seq, plen, plain);
 
         int64_t t0 = esp_timer_get_time();
-        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
+        proto_encrypt_and_pack(&g_crypto, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
         int64_t t1 = esp_timer_get_time();
 
         frame[PROTO_HEADER_LEN + (i % plen)] ^= 0x04;
@@ -372,7 +373,7 @@
         payload_build_demo(*io_seq, plen, plain);
 
         int64_t t0 = esp_timer_get_time();
-        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
+        proto_encrypt_and_pack(&g_crypto, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
         int64_t t1 = esp_timer_get_time();
 
         write_u32_le(&frame[6], (*io_seq) + 100U);
@@ -388,6 +389,12 @@
 {
     ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - 4 BAI TEST KPI UAV-2 (500 GOI) ===");
     init_wifi_and_espnow();
+
+    int crypto_ret = proto_crypto_init(&g_crypto, AES_KEY);
+    if (crypto_ret != 0) {
+        ESP_LOGE(TAG, "Khoi tao AES-GCM that bai: %d", crypto_ret);
+        return;
+    }
 
     uint32_t session_id = load_and_increment_session_id();
     uint32_t seq_id = 0;
@@ -402,7 +409,7 @@
         seq_id++;
         payload_build_demo(seq_id, 16, plain);
         int64_t t0 = esp_timer_get_time();
-        proto_encrypt_and_pack(AES_KEY, session_id, seq_id, plain, 16, frame, sizeof(frame), &flen);
+        proto_encrypt_and_pack(&g_crypto, session_id, seq_id, plain, 16, frame, sizeof(frame), &flen);
         send_and_record("WARMUP", "WARMUP", frame, flen, t0, 0, PROTO_OK, false);
         vTaskDelay(pdMS_TO_TICKS(100));
     }
@@ -417,4 +424,5 @@
 
     printf("=== UAV2_TEST_DONE (TOTAL=%lu) ===\n", (unsigned long)g_pkt_idx);
     ESP_LOGI(TAG, "HOAN TAT 4 BAI TEST (%lu goi).", (unsigned long)g_pkt_idx);
-}
+    proto_crypto_free(&g_crypto);
+}
--- a/uav_simulator/main/main.c
+++ b/uav_simulator/main/main.c
@@ -22,6 +22,7 @@
 
 static const uint8_t GS_MAC[MAC_ADDR_LEN] = GS_MAC_ADDR;
 static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;
+static proto_crypto_ctx_t g_crypto = {0};
 
 #define ECHO_MAGIC_0 0xBB
 #define ECHO_MAGIC_1 0x66
@@ -140,6 +141,12 @@
     ESP_LOGI(TAG, "=== UAV SIMULATOR (ESP32) - NHAN VA KIEM TRA 4 LOP BAO MAT ===");
     init_wifi_and_espnow();
 
+    int crypto_ret = proto_crypto_init(&g_crypto, AES_KEY);
+    if (crypto_ret != 0) {
+        ESP_LOGE(TAG, "Khoi tao AES-GCM that bai: %d", crypto_ret);
+        return;
+    }
+
     proto_replay_state_t replay_state = {
         .last_session_id = load_last_session_id(),
         .last_seq_id     = 0
@@ -166,7 +173,7 @@
         bool new_session = false;
 
         int64_t t0 = esp_timer_get_time();
-        proto_err_t err = proto_unpack_and_decrypt(AES_KEY,
+        proto_err_t err = proto_unpack_and_decrypt(&g_crypto,
                                                    pkt.data, pkt.len,
                                                    &replay_state,
                                                    &plain_frame,
```

Các điểm cần giữ khi dùng mẫu:

- Context phải được khởi tạo bằng `{0}`. Không sao chép struct context sang một biến khác, không gọi `init` lần hai khi còn `ready`.
- Dùng các hàm GCM xử lý trọn gói như trong mẫu. Thư viện khởi tạo lại trạng thái của từng thông điệp; không tự sửa các trường nội bộ để giữ nonce hoặc GHASH đang tính dở từ gói trước.
- Một context chỉ được một task sử dụng tại một thời điểm. Code hiện tại xử lý tuần tự; nếu sau này có nhiều task gửi/nhận, dùng context riêng cho từng task hoặc khóa toàn bộ lần gọi bằng mutex.
- Khi đổi khóa, dừng dùng context, gọi `proto_crypto_free()` rồi `proto_crypto_init()` với khóa mới. Mẫu không hỗ trợ đổi khóa chỉ bằng cách sửa `AES_KEY` trong lúc chạy.
- Giữ buffer input và output tách biệt. Phía nhận vẫn dùng `mbedtls_gcm_auth_decrypt()` và không đưa plaintext cho ứng dụng khi tag sai.
- Sau gói sai tag, cần thử ngay một gói hợp lệ để kiểm tra context tiếp tục hoạt động. Với lỗi backend khác, cần xem mã lỗi mbedTLS và xử lý trước khi tiếp tục; mã `PROTO_ERR_AUTH_FAIL` hiện chưa phân biệt các nguyên nhân này.
- Giữ nguyên cách cấp SessionID/SeqID để nonce không lặp dưới cùng khóa. Tái sử dụng context không cho phép tái sử dụng nonce. Khi đổi firmware để so sánh, đừng tùy tiện xóa NVS làm SessionID quay về giá trị cũ.

## 5. Về lý thuyết, bản sửa giúp được gì?

| Phần việc | Bản hiện tại | Sau khi ghép mẫu |
|---|---|---|
| Khởi tạo và hủy context | Mỗi gói đi tới GCM | Một lần khi bắt đầu/kết thúc sử dụng |
| Đặt khóa vào context | Mỗi gói đi tới GCM | Một lần khi khởi tạo hoặc đổi khóa |
| Chuẩn bị H và bảng GHASH | Lặp lại do tạo context mới | Có thể dùng lại với cùng khóa trong backend đã đối chiếu |
| Tạo nonce/AAD, xác thực từng gói | Mỗi gói | Vẫn mỗi gói |
| Định dạng gói, số byte truyền | 29 byte overhead | Không đổi |

Nếu phần chuẩn bị chiếm thời gian đáng kể, thời gian mã hóa ở GS và xác thực/giải mã ở UAV sẽ giảm, CPU có thêm thời gian cho việc khác. Phần tiết kiệm phụ thuộc phiên bản IDF, cấu hình và board. MbedTLS vẫn quản lý việc chiếm bộ AES và nạp khóa xuống phần cứng; giữ context không có nghĩa là khóa nằm mãi trong bộ AES.

Đổi lại, context chiếm bộ nhớ trong suốt lúc dùng thay vì chỉ trong một lần gọi. Nó cũng có trạng thái dùng chung nên phải quản lý thời gian sống và truy cập giữa các task đúng cách.

Ở mức 10 gói/giây hiện tại, khác biệt khi sử dụng có thể nhỏ. Chưa thể ghi “nhanh hơn X%”, “giảm điện năng” hay “giảm RTT X ms” khi chưa đo. Lợi ích cần chứng minh trước hết là giảm thời gian CPU xử lý GCM; RTT còn phụ thuộc truyền sóng và lập lịch task.

## 6. Cách kiểm tra sau khi ghép

### Kiểm tra kết quả và trạng thái context

- Build cả `ground_station` với target `esp32s3` và `uav_simulator` với target `esp32`.
- Với bộ đầu vào kiểm thử cố định gồm khóa, SessionID, SeqID, AAD và plaintext, so sánh toàn bộ ciphertext và tag giữa bản cũ và bản mới. Chỉ dùng các nonce cố định này trong kiểm thử riêng, không phát lại như gói mới của hệ thống đang chạy.
- Thử liên tiếp payload 16, 32, 64, 128 byte bằng cùng context, mỗi gói một SeqID mới; kiểm tra plaintext khôi phục đúng từng byte.
- Chạy lại đủ bốn bài test hiện có. CRC sai và replay vẫn phải bị loại trước GCM; sửa ciphertext/AAD vẫn phải bị chặn ở xác thực.
- Thêm chuỗi: gói hợp lệ → gói sai tag nhưng CRC đúng → gói hợp lệ có SeqID mới. Gói cuối phải được nhận và trạng thái replay chỉ tiến sau gói hợp lệ.
- Thử đổi SessionID; thử giải phóng/khởi tạo lại context và đổi khóa đồng bộ hai đầu. Kiểm tra gọi xử lý khi context chưa sẵn sàng trả lỗi.

### Đo trước/sau

`enc_us` hiện đo cả `proto_encrypt_and_pack()`, gồm tạo nonce/AAD, GCM, đóng khung và CRC. `dec_us` lấy từ thời gian của `proto_unpack_and_decrypt()`, gồm mở khung, CRC, replay và GCM. Không gọi hai cột này là thời gian AES riêng.

Để biết phần cải thiện đến từ đâu, đo thêm ngay quanh lời gọi `mbedtls_gcm_crypt_and_tag()` và `mbedtls_gcm_auth_decrypt()`. Ở bản cũ, ghi thêm thời gian chuẩn bị `init/setkey` và thu dọn `free`; việc tạo H/bảng có thể nằm trong lời gọi GCM đầu tiên. Ở bản mới, ghi riêng chi phí khởi tạo một lần, đo riêng gói GCM đầu tiên rồi mới tổng hợp các gói sau warm-up.

So sánh trên cùng board, cùng phiên bản IDF, CPU clock, mức tối ưu compiler, cấu hình tăng tốc AES và mức log. Dùng gói hợp lệ để so sánh đủ đường xử lý; không trộn gói bị loại trước GCM vào trung bình giải mã. Với mỗi payload, đo ít nhất 50 gói như bài hiện có, ghi trung bình và P95; lặp lại nếu kết quả dao động nhiều.

Lưu đồng thời thời gian GCM riêng và thời gian toàn hàm để biết tối ưu có ích bao nhiêu cho chương trình. Khi tính phần trăm giảm, dùng `(thời gian cũ - thời gian mới) / thời gian cũ × 100%` trên cùng loại phép đo. Đối chiếu lại hành vi trên đúng phiên bản IDF nhóm dùng vì README hiện cho phép v5.4 trở lên.

## 7. Nhớ giữ bản code cũ để ghi nhật ký

Trước khi ghép mẫu, nhớ lưu bản code cũ bằng commit; có thể đặt thêm tag như `baseline-gcm-before-reuse` trỏ tới commit đó. Sau khi ghép và thử xong, lưu bản mới thành commit riêng để xem được phần thay đổi và quay lại khi cần.

Đừng ghi đè file đo cũ. Script `tools/run_benchmark.py` đang cập nhật `docs/uav2_benchmark.csv` và gọi vẽ lại biểu đồ, nên hãy sao lưu CSV, log và biểu đồ hiện tại trước khi chạy bản mới. Đặt tên riêng cho dữ liệu trước/sau, kèm commit tương ứng, IDF, cấu hình build và ngày đo; giữ cả `sdkconfig` thực tế dù file này không được Git theo dõi.

Trong nhật ký nhóm, ghi ngắn gọn: bản cũ làm gì, đã sửa chỗ nào, kết quả kiểm tra đúng/sai, số đo trước/sau và nhận xét. Nếu chưa nhanh hơn hoặc có lỗi thì ghi đúng kết quả đó, đừng chỉ giữ lần chạy đẹp nhất.

## Nguồn đối chiếu

- [Luồng hiện tại trong proto_crypto.c](https://github.com/HuyUKid/VXL-UAV/blob/996ff634a00e917f59f838047a5d8925de871548/components/secure_proto/proto_crypto.c).
- [ESP-IDF 5.4: tạo H và bảng GHASH theo trạng thái context](https://github.com/espressif/esp-idf/blob/v5.4/components/mbedtls/port/aes/esp_aes_gcm.c#L411), [đường xử lý từng thông điệp](https://github.com/espressif/esp-idf/blob/v5.4/components/mbedtls/port/aes/esp_aes_gcm.c#L617).
- [ESP-IDF 5.4: cấu hình tăng tốc AES/GCM](https://github.com/espressif/esp-idf/blob/v5.4/components/mbedtls/Kconfig#L388).

