# smartojt-iot

Phần IoT của **SmartOJT – A Three-Party On-the-Job Training Management Platform with IoT Attendance Verification**.

Kiosk điểm danh bằng QR: ESP32 + màn hình ILI9341 (+ RTC DS1307 ở trung tâm).
Một **ESP32 trung tâm** giữ giờ và khóa bí mật, cứ 30 giây tạo mã QR mới cho **từng kiosk**.
Các **ESP32 kiosk** chỉ nhận mã của mình và hiện lên màn hình. Sinh viên quét bằng app, backend kiểm tra chữ ký.

## Mã QR

```
OJT|<KIOSK_ID>|<step>|<hmac16>
```

- `step` = unix time / 30 (đổi mỗi 30 giây)
- `hmac16` = 16 ký tự hex đầu của HMAC-SHA256(`OJT|<KIOSK_ID>|<step>`, khóa bí mật của kiosk)
- Kiosk không giữ khóa, không tự tạo mã. Mã hết hạn mà chưa có mã mới thì kiosk ẩn QR ("MAT KET NOI").

## Các phiên bản

| Thư mục | Cách kết nối | Trạng thái |
|---|---|---|
| `softap-sim/` | **ESP32 trung tâm tự phát Wi-Fi** `SmartOJT-NET`, kiosk vào Wi-Fi đó, hỏi mã qua UDP | Mô phỏng Wokwi: trung tâm + KIOSK-02 đạt 10/10, trung tâm + KIOSK-03 đạt 10/10 |
| `mqtt-sim/` | Tất cả vào **router Wi-Fi**, trao đổi qua MQTT | Mô phỏng 1 trung tâm + 2 kiosk chạy cùng lúc: 19/19 (2 lần) |
| `espnow-sim/` | **ESP-NOW**: không cần router, gửi sóng trực tiếp | Mô phỏng trung tâm + 1 kiosk, có test tắt/bật trung tâm |
| `iot-sim/` | Mô phỏng thiết bị trên trình duyệt (MQTT over WebSocket) + `verify_tcp.py` kiểm tra độc lập | Tham khảo |
| `esp-gateway/`, `esp-node/`, `mqtt-gateway/`, `mqtt-node/`, `wokwi-kiosk/` | Bản cũ để dán vào wokwi.com | Tham khảo |

Chưa chạy trên phần cứng thật. Wokwi giới hạn **2 board mỗi mô phỏng**, nên bản phát Wi-Fi và ESP-NOW chỉ thử được trung tâm + 1 kiosk mỗi lần.
Hướng làm thật dự kiến: ESP32 trung tâm + **W5500** cắm dây vào router, các kiosk vào Wi-Fi của router.

## Đấu dây

| Linh kiện | Chân ESP32 |
|---|---|
| ILI9341 (HSPI) | SCK 14, MOSI 13, CS 15, DC 27, RST 33, LED 32, VCC 3V3 |
| DS1307 (I2C, chỉ trung tâm) | SDA 21, SCL 22 |
| W5500 (VSPI, dự kiến) | SCK 18, MISO 19, MOSI 23, CS 5, INT 4, RST 25 |

## Biên dịch và chạy mô phỏng (Windows)

1. Tải [arduino-cli](https://arduino.github.io/arduino-cli/) vào `tools/arduino-cli/arduino-cli.exe`, tạo `tools/arduino-cli.yaml`:
   ```yaml
   directories:
     data: C:/Users/<ban>/.arduino15
     user: <thu-muc-repo>/tools/arduino-user
   board_manager:
     additional_urls:
       - https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
2. Cài bộ ESP32 và thư viện:
   ```powershell
   tools\arduino-cli\arduino-cli.exe --config-file tools\arduino-cli.yaml core update-index
   tools\arduino-cli\arduino-cli.exe --config-file tools\arduino-cli.yaml core install esp32:esp32
   tools\arduino-cli\arduino-cli.exe --config-file tools\arduino-cli.yaml lib install "Adafruit ILI9341" "Adafruit GFX Library" RTClib PubSubClient
   ```
3. Biên dịch: `powershell -File softap-sim\build.ps1 -KioskId KIOSK-02` (tương tự với `mqtt-sim`, `espnow-sim`).
4. Mở thư mục mô phỏng (chứa `wokwi.toml`) trong VS Code / Antigravity có tiện ích **Wokwi** (>= 5.0, cần giấy phép Wokwi), mở `diagram.json`, bấm Play.
5. Kiểm tra tự động (đọc Serial qua cổng RFC2217 4000/4001/4002):
   ```powershell
   python softap-sim\test_all.py KIOSK-02
   python mqtt-sim\test_all.py
   ```
   Gõ `OFF` / `ON` vào Serial của trung tâm để mô phỏng mất nguồn / cấp nguồn lại.

## Lưu ý bảo mật

Khóa `secret-kiosk-0N`, mật khẩu Wi-Fi `ojt-demo-2026` và broker công cộng `broker.hivemq.com` **chỉ để demo**.
Khi làm thật: khóa do backend cấp, broker riêng có TLS, Wi-Fi dùng mật khẩu riêng.
