# Danh sách quản lý linh kiện — Lyly AI Robot (BOM)

> Cập nhật lần cuối: `2026-12-19`  
> Tổng số mục: **24** (**18 đã có & ổn** · **1 lỗi phần cứng (BH1750)** · **5 đang chờ ship**)

---

## 1. Vi điều khiển (MCU)

| STT | Tên linh kiện | SL | Trạng thái | Vai trò dự kiến |
| :-: | :--- | :-: | :---: | :--- |
| 1 | ESP32-S3 N16R8 CAM OV5640 5MP (16MB Flash, 8MB PSRAM, WiFi, BLE, USB OTG, microSD) | 1 | Đã test OK | Bộ não chính: Camera OV5640, Voice AI, cảm biến I2C, OLED, IR |
| 2 | Kit phát triển WiFi + Bluetooth ESP32-C3 Super Mini | 1 | Đã test OK | Tiểu não vận động: điều khiển cầu H & động cơ |
| 3 | Kit ESP32 WiFi + Bluetooth CH340/CP2102 30P (30 chân) | 1 | Đã có | Dự phòng / thử nghiệm mở rộng / tay cầm điều khiển |

## 2. Khung xe & Điều khiển động cơ

| STT | Tên linh kiện | SL | Trạng thái | Vai trò dự kiến |
| :-: | :--- | :-: | :---: | :--- |
| 4 | Bộ khung xe Robot 2 tầng 4 bánh bằng Mica trong suốt | 1 | Đã có | Khung thử nghiệm & lắp ráp prototype |
| 5 | Module điều khiển động cơ L298N (bản tiêu chuẩn) | 1 | Đã có | Lái động cơ trên khung thử nghiệm Mica |
| 6 | Module Driver L298N Mini (điều khiển 2 động cơ DC đảo chiều, điều tốc) | 2 | Đang chờ ship | Lái 4 động cơ DC nhỏ gọn trong khung robot chính |

## 3. Nguồn điện & Dây nối

| STT | Tên linh kiện | SL | Trạng thái | Vai trò dự kiến |
| :-: | :--- | :-: | :---: | :--- |
| 7 | Hộp đựng pin Lithium 18650 2 cell mắc nối tiếp có công tắc & dây dẫn | 1 | Đã có | Nguồn 2S (7.4V – 8.4V) cho toàn bộ robot |
| 8 | Mạch bảo vệ sạc xả pin Lithium 18650 2S 7.4V/8.4V 3A (BMS) | 1 | Đã có | Bảo vệ quá sạc, quá xả, ngắn mạch pin 2S |
| 9 | Mạch hạ áp Mini 560 (3.3V/5V/9V/12V, đầu ra 5A DC Buck) | 2 | Đã có | Tách 2 nhánh nguồn 5V sạch: 1 nhánh cho ESP32/Camera/Loa, 1 nhánh cho động cơ |
| 10 | Module mạch hạ áp 5V sang 3.3V AMS1117 | 1 | Đã có | Cấp nguồn 3.3V phụ cho cảm biến nếu cần |
| 11 | Dây đồng 1 lõi 0.6mm cắm testboard nối mạch PCB (màu đỏ) | 2m | Đã có | Đi dây nguồn dương cố định trên mạch |
| 12 | Dây đồng 1 lõi 0.6mm cắm testboard nối mạch PCB (màu đen) | 2m | Đã có | Đi dây GND cố định trên mạch |

## 4. Âm thanh, Hiển thị & Lưu trữ

| STT | Tên linh kiện | SL | Trạng thái | Vai trò dự kiến |
| :-: | :--- | :-: | :---: | :--- |
| 13 | Mic kỹ thuật số I2S INMP441 | 1 | Đã test OK | Thu giọng nói trò chuyện AI (I2S: `SCK=42, WS=41, SD=21`) |
| 14 | Module khuếch đại âm thanh MAX98357 BGA I2S 3W (2.5–5.5V) | 1 | Đang chờ ship | Khuếch đại âm thanh ra loa (I2S) |
| 15 | Màn hình OLED 0.96 inch I2C | 1 | Đang chờ ship | Hiển thị đôi mắt biểu cảm & trạng thái robot (I2C) |
| 16 | Module thẻ MicroSD giao tiếp SPI | 1 | Đã có | Lưu trữ bổ sung (lưu ý ESP32-S3 CAM cũng đã tích hợp khe microSD) |

## 5. Cảm biến & Điều khiển thiết bị gia dụng

| STT | Tên linh kiện | SL | Trạng thái | Giao tiếp / Ghi chú |
| :-: | :--- | :-: | :---: | :--- |
| 17 | Module cảm biến đo khoảng cách Laser GY-VL53L0X V2 ToF 2M | 1 | Đang chờ ship | I2C (`0x29`) — tránh vật cản khi tuần tra |
| 18 | Cảm biến AHT20 + BMP280 (nhiệt độ, độ ẩm & áp suất) | 1 | Đã test OK | I2C (`0x38` / `0x77`) — thông tin môi trường |
| 19 | Mạch cảm biến dòng điện & điện áp INA219 | 1 | Đã test OK | I2C (`0x40`) — theo dõi % pin & dòng tiêu thụ |
| 20 | Module cảm biến cường độ ánh sáng BH1750 GY-302 | 1 | Lỗi (hỏng chip) | Nguồn 3.3V & chân DVI 3.3V đủ nhưng chip không phản hồi I2C (DOA) |
| 21 | Module cảm biến gia tốc, con quay hồi chuyển 3 trục MPU-6050 | 1 | Đã test OK | I2C (`0x68`) — phát hiện nghiêng/lật, hỗ trợ giữ hướng |
| 22 | Cảm biến chuyển động PIR HC-SR501 | 1 | Đã test OK | Digital GPIO (`GPIO 14`, nguồn `5V`) — phát hiện người khi đứng yên canh gác |
| 23 | Module nút nhấn cảm biến chạm TTP223 | 5 | Đã có (chưa hàn chân) | Digital GPIO (`GPIO 47`) — tương tác chạm/vuốt đầu robot |
| 24 | Bộ thu phát hồng ngoại 360° không góc chết (4 LED phát + 1 mắt thu) | 1 | Đang chờ ship | 2 chân GPIO (`REC` / `SND`, cấp `3.3V`) — điều khiển TV, quạt, điều hòa |

---

## Tổng kết tiến độ linh kiện

- **Đã test hoạt động OK (7 mục):** ESP32-S3 OV5640, ESP32-C3, INMP441, AHT20+BMP280, INA219, MPU-6050, PIR HC-SR501.
- **Đã có, chưa test (11 mục):** ESP32 30P, khung Mica 2 tầng, L298N, hộp pin 2S, BMS 2S, 2× Mini 560, AMS1117, dây đỏ/đen, module MicroSD, 5× TTP223 *(chưa hàn chân)*.
- **Lỗi phần cứng (1 mục):** BH1750 GY-302 *(hỏng chip I2C từ nhà sản xuất)*.
- **Đang chờ ship (5 mục):** 2× L298N Mini, GY-VL53L0X V2, MAX98357, OLED 0.96" I2C, Bộ thu phát hồng ngoại 360°.
- **Lưu ý bổ sung nếu cần:** 2 viên pin `18650` (dòng xả ≥ 5A), loa mini `4Ω 3W` (nếu không tận dụng loa có sẵn), và dây nối mềm (Dupont) cho các khớp chuyển động.
