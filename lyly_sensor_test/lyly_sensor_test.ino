#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESP_I2S.h>
#include <math.h>
#include "secrets.h"

// ==========================================================
// QUY HOẠCH CHÂN CHUẨN CHO LYLY (ESP32-S3 N16R8 CAM)
// Tránh toàn bộ chân Camera (4-13, 15-18), PSRAM (35-37), USB (19-20)
// ==========================================================
#define I2C_SDA_PIN  1    // Chung cho: AHT20+BMP280, INA219, BH1750, MPU6050 (+ OLED, VL53L0X)
#define I2C_SCL_PIN  2

#define MIC_SCK_PIN  42   // INMP441 SCK (BCLK)
#define MIC_WS_PIN   41   // INMP441 WS  (LRCLK)
#define MIC_SD_PIN   21   // INMP441 SD  (DOUT)  (nối L/R -> GND)

#define TTP223_PIN   47   // Cảm biến chạm TTP223 (I/O) - nguồn 3.3V
#define PIR_PIN      14   // Cảm biến chuyển động PIR HC-SR501 (OUT) - nguồn 5V

WebServer server(80);
I2SClass i2sMic;
bool micReady = false;

// ==========================================================
// Trạng thái & dữ liệu đọc được từ các cảm biến
// ==========================================================
struct SensorData {
  // AHT20 (0x38)
  bool hasAHT20 = false;
  float ahtTemp = 0, ahtHum = 0;

  // BMP280 (0x76 / 0x77)
  bool hasBMP280 = false;
  uint8_t bmpAddr = 0;
  float bmpTemp = 0, bmpPress = 0;

  // BH1750 (0x23 / 0x5C)
  bool hasBH1750 = false;
  uint8_t bhAddr = 0;
  float lux = 0;

  // INA219 (0x40)
  bool hasINA219 = false;
  float busV = 0, shuntMv = 0, currentMa = 0;

  // MPU-6050 (0x68)
  bool hasMPU6050 = false;
  float ax = 0, ay = 0, az = 0, pitch = 0, roll = 0, mpuTemp = 0;

  // Digital
  bool touch = false;
  bool motion = false;

  // INMP441 Mic
  int micLevel = 0;     // 0 - 100
  int micPeak = 0;

  String i2cList = "";
} data;

// Cờ khởi tạo động cho từng cảm biến (tự reset khi rút ra / cắm lại)
bool ahtInited = false;
bool bhInited  = false;
bool inaInited = false;
bool mpuInited = false;
int  emptyI2cScans = 0;

// Hiệu chuẩn BMP280
struct {
  uint16_t T1; int16_t T2, T3;
  uint16_t P1; int16_t P2, P3, P4, P5, P6, P7, P8, P9;
  bool calLoaded = false;
} bmpCal;

void resetAllSensorFlags() {
  ahtInited = false;
  bmpCal.calLoaded = false;
  bhInited  = false;
  inaInited = false;
  mpuInited = false;
}

void recoverI2C() {
  Wire.end();
  delay(20);
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(100000);
  resetAllSensorFlags();
}

bool i2cPing(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool i2cReadRegs(uint8_t addr, uint8_t reg, uint8_t* buf, size_t len) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, (uint8_t)len) != len) return false;
  for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}

// --- AHT20 (0x38) ---
void readAHT20() {
  if (!ahtInited) {
    Wire.beginTransmission(0x38);
    Wire.write(0xBE); Wire.write(0x08); Wire.write(0x00);
    Wire.endTransmission();
    delay(15);
    ahtInited = true;
  }
  Wire.beginTransmission(0x38);
  Wire.write(0xAC); Wire.write(0x33); Wire.write(0x00);
  if (Wire.endTransmission() != 0) { ahtInited = false; return; }
  delay(80);
  if (Wire.requestFrom((uint8_t)0x38, (uint8_t)6) == 6) {
    uint8_t b[6];
    for (int i = 0; i < 6; i++) b[i] = Wire.read();
    uint32_t rawH = ((uint32_t)b[1] << 12) | ((uint32_t)b[2] << 4) | (b[3] >> 4);
    uint32_t rawT = (((uint32_t)b[3] & 0x0F) << 16) | ((uint32_t)b[4] << 8) | b[5];
    data.ahtHum = rawH * 100.0f / 1048576.0f;
    data.ahtTemp = (rawT * 200.0f / 1048576.0f) - 50.0f;
  } else {
    ahtInited = false;
  }
}

// --- BMP280 (0x76 / 0x77) ---
void readBMP280(uint8_t addr) {
  if (!bmpCal.calLoaded) {
    uint8_t c[24];
    if (!i2cReadRegs(addr, 0x88, c, 24)) return;
    bmpCal.T1 = c[0] | (c[1] << 8);
    bmpCal.T2 = c[2] | (c[3] << 8);
    bmpCal.T3 = c[4] | (c[5] << 8);
    bmpCal.P1 = c[6] | (c[7] << 8);
    bmpCal.P2 = c[8] | (c[9] << 8);
    bmpCal.P3 = c[10] | (c[11] << 8);
    bmpCal.P4 = c[12] | (c[13] << 8);
    bmpCal.P5 = c[14] | (c[15] << 8);
    bmpCal.P6 = c[16] | (c[17] << 8);
    bmpCal.P7 = c[18] | (c[19] << 8);
    bmpCal.P8 = c[20] | (c[21] << 8);
    bmpCal.P9 = c[22] | (c[23] << 8);

    Wire.beginTransmission(addr);
    Wire.write(0xF4); Wire.write(0x27); // Normal mode, x1 oversampling
    Wire.endTransmission();
    Wire.beginTransmission(addr);
    Wire.write(0xF5); Wire.write(0xA0);
    Wire.endTransmission();
    bmpCal.calLoaded = true;
    delay(20);
  }
  uint8_t d[6];
  if (!i2cReadRegs(addr, 0xF7, d, 6)) return;
  int32_t adc_P = ((int32_t)d[0] << 12) | ((int32_t)d[1] << 4) | (d[2] >> 4);
  int32_t adc_T = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);

  int32_t var1 = ((((adc_T >> 3) - ((int32_t)bmpCal.T1 << 1))) * ((int32_t)bmpCal.T2)) >> 11;
  int32_t var2 = (((((adc_T >> 4) - ((int32_t)bmpCal.T1)) * ((adc_T >> 4) - ((int32_t)bmpCal.T1))) >> 12) * ((int32_t)bmpCal.T3)) >> 14;
  int32_t t_fine = var1 + var2;
  data.bmpTemp = ((t_fine * 5 + 128) >> 8) / 100.0f;

  int64_t p1 = ((int64_t)t_fine) - 128000;
  int64_t p2 = p1 * p1 * (int64_t)bmpCal.P6;
  p2 = p2 + ((p1 * (int64_t)bmpCal.P5) << 17);
  p2 = p2 + (((int64_t)bmpCal.P4) << 35);
  p1 = ((p1 * p1 * (int64_t)bmpCal.P3) >> 8) + ((p1 * (int64_t)bmpCal.P2) << 12);
  p1 = (((((int64_t)1) << 47) + p1)) * ((int64_t)bmpCal.P1) >> 33;
  if (p1 != 0) {
    int64_t p = 1048576 - adc_P;
    p = (((p << 31) - p2) * 3125) / p1;
    p1 = (((int64_t)bmpCal.P9) * (p >> 13) * (p >> 13)) >> 25;
    p2 = (((int64_t)bmpCal.P8) * p) >> 19;
    p = ((p + p1 + p2) >> 8) + (((int64_t)bmpCal.P7) << 4);
    data.bmpPress = (p / 256.0f) / 100.0f; // hPa
  }
}

// --- BH1750 (0x23 / 0x5C) ---
void readBH1750(uint8_t addr) {
  if (!bhInited) {
    Wire.beginTransmission(addr); Wire.write(0x01); Wire.endTransmission(); // Power On
    delay(10);
    Wire.beginTransmission(addr); Wire.write(0x07); Wire.endTransmission(); // Reset data register
    delay(10);
    Wire.beginTransmission(addr); Wire.write(0x10); Wire.endTransmission(); // Cont H-Res Mode
    bhInited = true;
    delay(180);
  }
  if (Wire.requestFrom(addr, (uint8_t)2) == 2) {
    uint16_t raw = ((uint16_t)Wire.read() << 8) | Wire.read();
    data.lux = raw / 1.2f;
  } else {
    bhInited = false;
  }
}

// --- INA219 (0x40) ---
void readINA219() {
  if (!inaInited) {
    Wire.beginTransmission(0x40);
    Wire.write(0x00); Wire.write(0x39); Wire.write(0x9F); // 32V, ±320mV, 12-bit
    Wire.endTransmission();
    inaInited = true;
  }
  uint8_t b[2];
  if (i2cReadRegs(0x40, 0x02, b, 2)) {
    uint16_t rawBus = ((uint16_t)b[0] << 8) | b[1];
    data.busV = ((rawBus >> 3) * 4) / 1000.0f;
  } else {
    inaInited = false;
  }
  if (i2cReadRegs(0x40, 0x01, b, 2)) {
    int16_t rawShunt = (int16_t)(((uint16_t)b[0] << 8) | b[1]);
    data.shuntMv = rawShunt * 0.01f;
    data.currentMa = data.shuntMv / 0.1f; // R_shunt = 0.1 Ohm (R100)
  }
}

// --- MPU-6050 (0x68) ---
void readMPU6050() {
  if (!mpuInited) {
    Wire.beginTransmission(0x68);
    Wire.write(0x6B); Wire.write(0x00); // Wake up
    Wire.endTransmission();
    mpuInited = true;
    delay(20);
  }
  uint8_t d[14];
  if (!i2cReadRegs(0x68, 0x3B, d, 14)) { mpuInited = false; return; }
  int16_t rawAx = (d[0] << 8) | d[1];
  int16_t rawAy = (d[2] << 8) | d[3];
  int16_t rawAz = (d[4] << 8) | d[5];
  int16_t rawT  = (d[6] << 8) | d[7];

  data.ax = rawAx / 16384.0f;
  data.ay = rawAy / 16384.0f;
  data.az = rawAz / 16384.0f;
  data.mpuTemp = rawT / 340.0f + 36.53f;
  data.roll  = atan2(data.ay, data.az) * 180.0f / PI;
  data.pitch = atan2(-data.ax, sqrt(data.ay * data.ay + data.az * data.az)) * 180.0f / PI;
}

// --- INMP441 Mic (I2S) ---
void readMic() {
  if (!micReady) return;
  static int32_t samples[256];
  size_t n = i2sMic.readBytes((char*)samples, sizeof(samples));
  int count = n / sizeof(int32_t);
  if (count <= 0) return;

  int64_t sum = 0;
  for (int i = 0; i < count; i++) sum += (samples[i] >> 14);
  int32_t mean = sum / count;

  int32_t peak = 0;
  for (int i = 0; i < count; i++) {
    int32_t v = abs((samples[i] >> 14) - mean);
    if (v > peak) peak = v;
  }
  data.micPeak = peak;
  data.micLevel = constrain(map(peak, 0, 4000, 0, 100), 0, 100);
}

void scanAndReadAll() {
  String found = "";
  for (uint8_t addr = 1; addr < 127; addr++) {
    if (i2cPing(addr)) {
      if (found.length()) found += ", ";
      char hex[8];
      snprintf(hex, sizeof(hex), "0x%02X", addr);
      found += hex;
    }
  }
  data.i2cList = found.length() ? found : "Chua phat hien thiet bi I2C";

  // Nếu quét trống nhiều lần liên tiếp, tự khởi động lại bus I2C để chống treo khi cắm nóng
  if (found.length() == 0) {
    emptyI2cScans++;
    if (emptyI2cScans >= 5) {
      emptyI2cScans = 0;
      recoverI2C();
    }
  } else {
    emptyI2cScans = 0;
  }

  data.hasAHT20 = i2cPing(0x38);
  if (data.hasAHT20) readAHT20(); else ahtInited = false;

  if (i2cPing(0x77)) { data.hasBMP280 = true; data.bmpAddr = 0x77; }
  else if (i2cPing(0x76)) { data.hasBMP280 = true; data.bmpAddr = 0x76; }
  else { data.hasBMP280 = false; bmpCal.calLoaded = false; }
  if (data.hasBMP280) readBMP280(data.bmpAddr);

  if (i2cPing(0x23)) { data.hasBH1750 = true; data.bhAddr = 0x23; }
  else if (i2cPing(0x5C)) { data.hasBH1750 = true; data.bhAddr = 0x5C; }
  else { data.hasBH1750 = false; bhInited = false; }
  if (data.hasBH1750) readBH1750(data.bhAddr);

  data.hasINA219 = i2cPing(0x40);
  if (data.hasINA219) readINA219(); else inaInited = false;

  data.hasMPU6050 = i2cPing(0x68);
  if (data.hasMPU6050) readMPU6050(); else mpuInited = false;

  data.touch  = digitalRead(TTP223_PIN) == HIGH;
  data.motion = digitalRead(PIR_PIN) == HIGH;
  readMic();
}

// ==========================================================
// Web Dashboard trực quan theo thời gian thực
// ==========================================================
const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="vi">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Lyly — Kiểm tra cảm biến</title>
<style>
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; background: #0f172a; color: #f8fafc; margin: 0; padding: 18px; }
  h2 { text-align: center; margin: 0 0 6px; }
  .sub { text-align: center; color: #94a3b8; font-size: 13px; margin-bottom: 18px; }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(240px, 1fr)); gap: 12px; max-width: 960px; margin: 0 auto; }
  .card { background: #1e293b; border-radius: 14px; padding: 14px 16px; border: 1px solid #334155; }
  .card.ok { border-color: #22c55e; }
  .title { font-weight: 700; font-size: 15px; margin-bottom: 8px; display: flex; justify-content: space-between; }
  .badge { font-size: 11px; padding: 2px 8px; border-radius: 999px; background: #334155; color: #cbd5e1; }
  .badge.on { background: #14532d; color: #86efac; }
  .badge.alert { background: #7f1d1d; color: #fca5a5; }
  .val { font-size: 14px; line-height: 1.7; color: #e2e8f0; }
  .bar-bg { background: #0f172a; height: 14px; border-radius: 999px; overflow: hidden; margin-top: 8px; }
  .bar { height: 100%; background: linear-gradient(90deg, #22c55e, #eab308, #ef4444); width: 0%; transition: width 0.15s; }
</style>
</head>
<body>
  <h2>Lyly — Sensor Diagnostics</h2>
  <div class="sub">I2C Bus (SDA=GPIO1, SCL=GPIO2): <strong id="i2c">...</strong></div>
  <div class="grid">
    <div class="card" id="c_aht"><div class="title">AHT20 (Nhiệt độ & Độ ẩm) <span class="badge" id="b_aht">--</span></div><div class="val" id="v_aht">Chưa kết nối</div></div>
    <div class="card" id="c_bmp"><div class="title">BMP280 (Áp suất) <span class="badge" id="b_bmp">--</span></div><div class="val" id="v_bmp">Chưa kết nối</div></div>
    <div class="card" id="c_bh"><div class="title">BH1750 (Ánh sáng) <span class="badge" id="b_bh">--</span></div><div class="val" id="v_bh">Chưa kết nối</div></div>
    <div class="card" id="c_ina"><div class="title">INA219 (Điện áp / Dòng) <span class="badge" id="b_ina">--</span></div><div class="val" id="v_ina">Chưa kết nối</div></div>
    <div class="card" id="c_mpu"><div class="title">MPU-6050 (Gia tốc / Góc) <span class="badge" id="b_mpu">--</span></div><div class="val" id="v_mpu">Chưa kết nối</div></div>
    <div class="card" id="c_dig"><div class="title">TTP223 & PIR HC-SR501 <span class="badge on">GPIO</span></div><div class="val" id="v_dig">--</div></div>
    <div class="card ok"><div class="title">Mic I2S INMP441 <span class="badge on" id="b_mic">I2S</span></div><div class="val" id="v_mic">Đỉnh: 0</div><div class="bar-bg"><div class="bar" id="mic_bar"></div></div></div>
  </div>
<script>
async function poll() {
  try {
    const d = await (await fetch('/api/sensors', {cache:'no-store'})).json();
    document.getElementById('i2c').textContent = d.i2c;

    setCard('aht', d.aht.ok, d.aht.ok ? `Nhiệt độ: <b>${d.aht.t.toFixed(1)} °C</b><br>Độ ẩm: <b>${d.aht.h.toFixed(1)} %</b>` : 'Chưa phát hiện (0x38)');
    setCard('bmp', d.bmp.ok, d.bmp.ok ? `Áp suất: <b>${d.bmp.p.toFixed(1)} hPa</b><br>Nhiệt độ: <b>${d.bmp.t.toFixed(1)} °C</b>` : 'Chưa phát hiện (0x76/0x77)');
    setCard('bh',  d.bh.ok,  d.bh.ok  ? `Cường độ: <b>${d.bh.lux.toFixed(1)} lux</b>` : 'Chưa phát hiện (0x23)');
    setCard('ina', d.ina.ok, d.ina.ok ? `Điện áp: <b>${d.ina.v.toFixed(2)} V</b><br>Dòng điện: <b>${d.ina.ma.toFixed(1)} mA</b>` : 'Chưa phát hiện (0x40)');
    setCard('mpu', d.mpu.ok, d.mpu.ok ? `Pitch: <b>${d.mpu.pitch.toFixed(1)}°</b> | Roll: <b>${d.mpu.roll.toFixed(1)}°</b><br>A: (${d.mpu.ax.toFixed(2)}, ${d.mpu.ay.toFixed(2)}, ${d.mpu.az.toFixed(2)}) g` : 'Chưa phát hiện (0x68)');

    document.getElementById('v_dig').innerHTML =
      `Chạm TTP223 (GPIO47): <span class="badge ${d.touch?'alert':''}">${d.touch?'ĐANG CHẠM!':'Không chạm'}</span><br>` +
      `PIR HC-SR501 (GPIO14): <span class="badge ${d.motion?'alert':''}">${d.motion?'PHÁT HIỆN NGƯỜI!':'Yên tĩnh'}</span>`;

    document.getElementById('v_mic').textContent = `Mức âm thanh: ${d.mic.level}% (peak=${d.mic.peak})`;
    document.getElementById('mic_bar').style.width = d.mic.level + '%';
  } catch(e) {}
}
function setCard(id, ok, html) {
  document.getElementById('c_' + id).classList.toggle('ok', ok);
  const b = document.getElementById('b_' + id);
  b.textContent = ok ? 'OK' : 'OFF';
  b.classList.toggle('on', ok);
  document.getElementById('v_' + id).innerHTML = html;
}
setInterval(poll, 450);
poll();
</script>
</body>
</html>
)rawliteral";

void handleApi() {
  char buf[768];
  snprintf(buf, sizeof(buf),
    "{\"i2c\":\"%s\","
    "\"aht\":{\"ok\":%s,\"t\":%.2f,\"h\":%.2f},"
    "\"bmp\":{\"ok\":%s,\"t\":%.2f,\"p\":%.2f},"
    "\"bh\":{\"ok\":%s,\"lux\":%.2f},"
    "\"ina\":{\"ok\":%s,\"v\":%.3f,\"ma\":%.2f},"
    "\"mpu\":{\"ok\":%s,\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"pitch\":%.2f,\"roll\":%.2f},"
    "\"touch\":%s,\"motion\":%s,"
    "\"mic\":{\"level\":%d,\"peak\":%d}}",
    data.i2cList.c_str(),
    data.hasAHT20 ? "true" : "false", data.ahtTemp, data.ahtHum,
    data.hasBMP280 ? "true" : "false", data.bmpTemp, data.bmpPress,
    data.hasBH1750 ? "true" : "false", data.lux,
    data.hasINA219 ? "true" : "false", data.busV, data.currentMa,
    data.hasMPU6050 ? "true" : "false", data.ax, data.ay, data.az, data.pitch, data.roll,
    data.touch ? "true" : "false",
    data.motion ? "true" : "false",
    data.micLevel, data.micPeak
  );
  server.send(200, "application/json", buf);
}

void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== LYLY SENSOR TEST BOOTING ===");

  // I2C
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(100000);

  // Digital (PULLDOWN để không báo giả khi chưa nối dây)
  pinMode(TTP223_PIN, INPUT_PULLDOWN);
  pinMode(PIR_PIN, INPUT_PULLDOWN);

  // I2S Mic INMP441
  i2sMic.setPins(MIC_SCK_PIN, MIC_WS_PIN, -1, MIC_SD_PIN);
  micReady = i2sMic.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  Serial.printf("INMP441 I2S init: %s\n", micReady ? "OK" : "FAILED");

  // WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting WiFi '%s'", WIFI_SSID);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("DASHBOARD_URL: http://");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi failed - still printing sensor logs on Serial.");
  }

  server.on("/", []() { server.send_P(200, "text/html", HTML_PAGE); });
  server.on("/api/sensors", handleApi);
  server.begin();
}

unsigned long lastPrint = 0;
unsigned long lastRead = 0;

void loop() {
  server.handleClient();

  if (millis() - lastRead >= 300) {
    lastRead = millis();
    scanAndReadAll();
  }

  if (millis() - lastPrint >= 2000) {
    lastPrint = millis();
    Serial.printf("[I2C] %s | Touch=%d PIR=%d Mic=%d%%(pk=%d)\n",
      data.i2cList.c_str(), data.touch, data.motion, data.micLevel, data.micPeak);
    if (data.hasAHT20)   Serial.printf("  AHT20  : %.1f C, %.1f %%\n", data.ahtTemp, data.ahtHum);
    if (data.hasBMP280)  Serial.printf("  BMP280 : %.1f hPa, %.1f C\n", data.bmpPress, data.bmpTemp);
    if (data.hasBH1750)  Serial.printf("  BH1750 : %.1f lux\n", data.lux);
    if (data.hasINA219)  Serial.printf("  INA219 : %.2f V, %.1f mA\n", data.busV, data.currentMa);
    if (data.hasMPU6050) Serial.printf("  MPU6050: pitch=%.1f roll=%.1f (%.2f, %.2f, %.2f g)\n",
      data.pitch, data.roll, data.ax, data.ay, data.az);
  }
}
