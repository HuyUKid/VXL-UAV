# Bộ 4 bài kiểm thử ESP-NOW

| Bài | Cách kiểm thử | Kết quả cần xem |
| --- | --- | --- |
| 1 · Truyền bình thường | Gửi 200 gói ở 10 Hz, mỗi cỡ tải 16, 32, 64 và 128 B có 50 gói. | RTT trung bình, P95, mất gói và overhead 29 B/gói. |
| 2 · Replay | Thử 50 gói trùng trong phiên và 50 gói thuộc phiên cũ sau khi khởi động lại. | 100/100 gói trả `FRAME_REPLAY`. |
| 3 · CRC-16 | Đảo một bit dữ liệu trong 100 gói, chia đều bốn cỡ tải. | 25/25 gói mỗi cỡ trả `FRAME_BAD_CRC`. |
| 4 · AES-GCM và AAD | Sửa 50 bản mã và 50 SeqID, rồi tính lại CRC. | 100/100 gói trả `FRAME_GCM_FAILED`. Kiểm tra riêng AAD đạt 50/50 khi giữ nonce gốc. |

## Chạy từng bài

Từ thư mục gốc trong ESP-IDF PowerShell, đóng Serial Monitor rồi chạy dòng của bài cần kiểm tra. Bài 1 cần hai bo. Bài 2–4 chạy parser trên Ground Station.

```powershell
python ".\test\test ver_01\run_test.py" --case 1 --gs-port COM11 --uav-port COM7
python ".\test\test ver_01\run_test.py" --case 2 --gs-port COM11
python ".\test\test ver_01\run_test.py" --case 3 --gs-port COM11
python ".\test\test ver_01\run_test.py" --case 4 --gs-port COM11
```

Lệnh bỏ `--case` sẽ chạy cả bộ. Nếu cần reset bằng tay, thêm `--manual-reset`.

## Kết quả

- Ảnh từng bài nằm trong `doct/test ver_01/run_XX/`. Chạy cả bộ còn có `05_processing_layers.png` khi thu được số liệu thời gian xử lý.
- Log, CSV và JSON nằm trong `test/test ver_01/build/results/run_XX/`. Xem `suite_summary.json` để biết trạng thái của mỗi bài.
