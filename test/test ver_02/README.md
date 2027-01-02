# Bộ 3 bài đo ESP-NOW ver_02

| Bài | Cách đo | Kết quả |
| --- | --- | --- |
| Khoảng cách | 200 lượt/mốc, 50 lượt cho mỗi payload 16, 32, 64 và 128 B. | RTT, tỉ lệ mất gói tại GS, RSSI và ENC/DEC theo mốc và payload. |
| Quét kích thước | Bắt đầu từ 4 B, tăng 1 B mỗi mức cho đến điểm dừng. | Tỉ lệ echo, kích thước khung và lý do dừng. |
| RAM | Đo heap nội trước Wi-Fi, khi liên kết sẵn sàng và sau echo đầu tiên. | Bảng và ảnh so sánh GS với UAV. |

## Chạy từng bài

Mở ESP-IDF PowerShell ở thư mục gốc và đóng Serial Monitor. Mặc định GS dùng COM11, UAV dùng COM7. Nếu thiếu thư viện, chạy lệnh cài ở dưới một lần.

```powershell
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
# & $idfPython -m pip install matplotlib pyserial
& $idfPython '.\test\test ver_02\run_test.py' distance --meters 5
& $idfPython '.\test\test ver_02\run_test.py' distance --meters 10
& $idfPython '.\test\test ver_02\run_test.py' distance --all-meters
& $idfPython '.\test\test ver_02\run_test.py' sweep
& $idfPython '.\test\test ver_02\run_test.py' ram
```

Chọn một dòng để chạy. Đổi số sau `--meters` để đo riêng 20, 40, 60, 80 hoặc 100 m. Tool hiện tiến trình build, nạp, khởi động và đo. Thêm `--verbose` để xem toàn bộ log serial.

Reset UAV khi được nhắc. Khi UAV sẵn sàng, đặt hai bo đúng mốc rồi nhấn **RST** trên GS. Với `--all-meters`, tool nạp mỗi bo một lần, lần lượt nhắc các mốc **5, 10, 20, 40, 60, 80, 100 m**. Mỗi lần reset, GS chờ USB kết nối lại rồi khởi tạo Wi-Fi và ESP-NOW. Giữ UAV chạy và chỉ reset GS ở các mốc tiếp theo. Nhấn **Q** hoặc **Ctrl+C** để dừng và xuất các mốc đã lưu.

## Kết quả

- Mỗi lệnh tạo một `doct/test ver_02/run_XX/` có log, bảng Markdown/CSV và ảnh PNG. Với `--all-meters`, cả dãy dùng một `run_XX`, log từng mốc nằm trong thư mục con và báo cáo tổng nằm ở ngay thư mục lượt chạy.
- Mở `distance.md`, `sweep.md` hoặc `ram.md` để xem kết quả. Tỉ lệ mất gói tại GS là tỉ lệ gói đã gửi mà GS thiếu echo. RTT tính trên gói có echo.
- Có thể thêm `--compare-gs 'đường-dẫn/gs.log'` vào lệnh `sweep` để đối chiếu với một lượt trước.

## Thu log khoảng cách bằng hai máy

Chạy mỗi lệnh trên máy nối với bo tương ứng. Đổi `GS_DISTANCE_CM` theo khoảng cách thật, ví dụ `10000` là 100 m. Trong hai monitor, bật lưu log bằng **Ctrl+T** rồi **Ctrl+L**, sau đó reset GS khi UAV đã sẵn sàng.

```powershell
idf.py -C 'test/test ver_02/firmware/uav' -B build/test02-uav -D TEST02_MODE=distance -p COM7 flash monitor
idf.py -C 'test/test ver_02/firmware/gs' -B build/test02-gs -D TEST02_MODE=distance -D GS_DISTANCE_CM=10000 -p COM11 flash monitor
```

Gom log về một máy rồi chạy báo cáo. Có thể truyền nhiều file sau mỗi lựa chọn `--gs` và `--uav`.

```powershell
& $idfPython '.\test\test ver_02\distance_report.py' --gs '.\gs.txt' --uav '.\uav.txt'
```
