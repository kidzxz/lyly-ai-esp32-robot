# Lyly — AI ESP32 Robot

**Lyly** là dự án chế tạo robot đồng hành và tuần tra thông minh sử dụng nền tảng **ESP32-S3** và **ESP32-C3**, hướng tới các tính năng:
- Điều khiển di chuyển qua WiFi (Web UI) và tự động tuần tra tránh vật cản.
- Truyền hình ảnh trực tiếp từ camera **OV5640 (5MP)**.
- Trò chuyện AI bằng giọng nói (Mic I2S `INMP441` + Amp I2S `MAX98357`).
- Hiển thị biểu cảm trên màn hình **OLED 0.96"** và tương tác chạm (`TTP223`).
- Giám sát môi trường (`AHT20 + BMP280`, `BH1750`), pin (`INA219`), chuyển động (`MPU-6050`, `PIR HC-SR501`).
- Điều khiển thiết bị gia dụng trong nhà (TV, quạt, điều hòa) qua module **thu phát hồng ngoại 360°**.

---

## Cấu trúc thư mục

- [`COMPONENTS.md`](./COMPONENTS.md) — Danh sách quản lý linh kiện (BOM) và trạng thái mua sắm.
- [`lyly_esp32s3/`](./lyly_esp32s3/) — Firmware hợp nhất trên **ESP32-S3 N16R8 CAM**: chạy đồng thời Camera **OV5640**, cảm biến I2C/Digital và thu âm Mic **INMP441**.
- [`lyly_brain/`](./lyly_brain/) — Bộ não AI (FastAPI + Gemini API Free Tier + Edge-TTS + SQLite) kèm Web UI có đôi mắt biểu cảm, Camera live, Voice/Text Chat và chế độ Trông nhà (Guard Mode).
- [`robot_car/`](./robot_car/) — Firmware điều khiển xe 4 bánh cơ bản trên **ESP32-C3 Super Mini** + **L298N** (WiFi AP + Web UI).
- [`esp32s3_cam_test/`](./esp32s3_cam_test/) — Firmware kiểm tra riêng camera **OV5640** trên ESP32-S3.
- [`lyly_sensor_test/`](./lyly_sensor_test/) — Firmware tự quét I2C & kiểm tra riêng từng cảm biến.

---

## Cài đặt & nạp code

### 1. Cấu hình WiFi (không commit mật khẩu lên Git)
Trước khi biên dịch `esp32s3_cam_test`, sao chép file mẫu cấu hình và điền thông tin WiFi 2.4GHz của bạn:

```bash
cp esp32s3_cam_test/secrets.example.h esp32s3_cam_test/secrets.h
```

File `secrets.h` đã được loại trừ trong `.gitignore` để đảm bảo không lộ thông tin nhạy cảm.

### 2. Biên dịch & nạp bằng `arduino-cli`

**ESP32-C3 Super Mini (`robot_car`):**
```bash
arduino-cli compile --upload -p <PORT> \
  --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc \
  robot_car
```

**ESP32-S3 N16R8 CAM (`esp32s3_cam_test`):**
```bash
arduino-cli compile --upload -p <PORT> \
  --fqbn esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi \
  esp32s3_cam_test
```

---

## Lộ trình phát triển

- [x] Giai đoạn 0: Xe robot 4 bánh điều khiển WiFi trên ESP32-C3 + L298N
- [x] Giai đoạn 1: Kiểm tra phần cứng ESP32-S3 N16R8 & stream camera OV5640
- [ ] Giai đoạn 2: Tích hợp bus I2C (OLED, VL53L0X, AHT20+BMP280, INA219, BH1750, MPU-6050)
- [ ] Giai đoạn 3: Kết nối UART giữa ESP32-S3 và ESP32-C3 + chế độ tự động tuần tra
- [ ] Giai đoạn 4: Tích hợp Voice AI (INMP441 + MAX98357) và điều khiển hồng ngoại 360°
- [ ] Giai đoạn 5: Hoàn thiện vỏ robot và tối ưu nguồn 2S 18650
