#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <ESP_I2S.h>
#include <math.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "secrets.h"

// ==========================================================
// LYLY ESP32-S3 UNIFIED FIRMWARE v1
// Chạy đồng thời: Camera OV5640 + Cảm biến I2C/Digital + Mic INMP441
// ==========================================================

// Camera OV5640 (ESP32-S3 N16R8 CAM)
#define PWDN_GPIO_NUM  -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  15
#define SIOD_GPIO_NUM  4
#define SIOC_GPIO_NUM  5
#define Y9_GPIO_NUM    16
#define Y8_GPIO_NUM    17
#define Y7_GPIO_NUM    18
#define Y6_GPIO_NUM    12
#define Y5_GPIO_NUM    10
#define Y4_GPIO_NUM    8
#define Y3_GPIO_NUM    9
#define Y2_GPIO_NUM    11
#define VSYNC_GPIO_NUM 6
#define HREF_GPIO_NUM  7
#define PCLK_GPIO_NUM  13

// Bus I2C (AHT20+BMP280, INA219, MPU-6050, + OLED & VL53L0X sau này)
#define I2C_SDA_PIN    1
#define I2C_SCL_PIN    2

// Mic I2S INMP441 (L/R -> GND)
#define MIC_SCK_PIN    42
#define MIC_WS_PIN     41
#define MIC_SD_PIN     21

// Digital sensors
#define TTP223_PIN     47
#define PIR_PIN        14

static const char* STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=frame";
static const char* STREAM_BOUNDARY = "\r\n--frame\r\n";
static const char* STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

httpd_handle_t api_httpd = NULL;
httpd_handle_t stream_httpd = NULL;
I2SClass i2sMic;
SemaphoreHandle_t sensorMutex = NULL;
SemaphoreHandle_t micMutex = NULL;

bool camReady = false;
bool micReady = false;
String camSensorName = "None";

// Cờ init tự phục hồi khi cắm/rút nóng
bool ahtInited = false;
bool inaInited = false;
bool mpuInited = false;
int emptyI2cScans = 0;

struct {
  uint16_t T1; int16_t T2, T3;
  uint16_t P1; int16_t P2, P3, P4, P5, P6, P7, P8, P9;
  bool calLoaded = false;
} bmpCal;

struct SensorSnapshot {
  bool hasAHT20 = false;
  float ahtTemp = 0, ahtHum = 0;

  bool hasBMP280 = false;
  uint8_t bmpAddr = 0;
  float bmpTemp = 0, bmpPress = 0;

  bool hasINA219 = false;
  float busV = 0, shuntMv = 0, currentMa = 0;

  bool hasMPU6050 = false;
  float ax = 0, ay = 0, az = 0, pitch = 0, roll = 0, mpuTemp = 0;

  bool touch = false;
  bool motion = false;

  int micLevel = 0;
  int micPeak = 0;
  String i2cList = "";
} snap;

// ==========================================================
// I2C helpers
// ==========================================================
bool i2cPing(uint8_t addr) {
  Wire1.beginTransmission(addr);
  return Wire1.endTransmission() == 0;
}

bool i2cReadRegs(uint8_t addr, uint8_t reg, uint8_t* buf, size_t len) {
  Wire1.beginTransmission(addr);
  Wire1.write(reg);
  if (Wire1.endTransmission(false) != 0) return false;
  if (Wire1.requestFrom(addr, (uint8_t)len) != len) return false;
  for (size_t i = 0; i < len; i++) buf[i] = Wire1.read();
  return true;
}

void recoverI2C() {
  Wire1.end();
  delay(20);
  Wire1.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire1.setClock(100000);
  ahtInited = false;
  bmpCal.calLoaded = false;
  inaInited = false;
  mpuInited = false;
}

void readAHT20(SensorSnapshot& s) {
  if (!ahtInited) {
    Wire1.beginTransmission(0x38);
    Wire1.write(0xBE); Wire1.write(0x08); Wire1.write(0x00);
    Wire1.endTransmission();
    delay(15);
    ahtInited = true;
  }
  Wire1.beginTransmission(0x38);
  Wire1.write(0xAC); Wire1.write(0x33); Wire1.write(0x00);
  if (Wire1.endTransmission() != 0) { ahtInited = false; return; }
  delay(80);
  if (Wire1.requestFrom((uint8_t)0x38, (uint8_t)6) == 6) {
    uint8_t b[6];
    for (int i = 0; i < 6; i++) b[i] = Wire1.read();
    uint32_t rawH = ((uint32_t)b[1] << 12) | ((uint32_t)b[2] << 4) | (b[3] >> 4);
    uint32_t rawT = (((uint32_t)b[3] & 0x0F) << 16) | ((uint32_t)b[4] << 8) | b[5];
    s.ahtHum = rawH * 100.0f / 1048576.0f;
    s.ahtTemp = (rawT * 200.0f / 1048576.0f) - 50.0f;
  } else {
    ahtInited = false;
  }
}

void readBMP280(uint8_t addr, SensorSnapshot& s) {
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

    Wire1.beginTransmission(addr); Wire1.write(0xF4); Wire1.write(0x27); Wire1.endTransmission();
    Wire1.beginTransmission(addr); Wire1.write(0xF5); Wire1.write(0xA0); Wire1.endTransmission();
    bmpCal.calLoaded = true;
    delay(20);
  }
  uint8_t d[6];
  if (!i2cReadRegs(addr, 0xF7, d, 6)) { bmpCal.calLoaded = false; return; }
  int32_t adc_P = ((int32_t)d[0] << 12) | ((int32_t)d[1] << 4) | (d[2] >> 4);
  int32_t adc_T = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);

  int32_t var1 = ((((adc_T >> 3) - ((int32_t)bmpCal.T1 << 1))) * ((int32_t)bmpCal.T2)) >> 11;
  int32_t var2 = (((((adc_T >> 4) - ((int32_t)bmpCal.T1)) * ((adc_T >> 4) - ((int32_t)bmpCal.T1))) >> 12) * ((int32_t)bmpCal.T3)) >> 14;
  int32_t t_fine = var1 + var2;
  s.bmpTemp = ((t_fine * 5 + 128) >> 8) / 100.0f;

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
    s.bmpPress = (p / 256.0f) / 100.0f;
  }
}

void readINA219(SensorSnapshot& s) {
  if (!inaInited) {
    Wire1.beginTransmission(0x40);
    Wire1.write(0x00); Wire1.write(0x39); Wire1.write(0x9F);
    Wire1.endTransmission();
    inaInited = true;
  }
  uint8_t b[2];
  if (i2cReadRegs(0x40, 0x02, b, 2)) {
    uint16_t rawBus = ((uint16_t)b[0] << 8) | b[1];
    s.busV = ((rawBus >> 3) * 4) / 1000.0f;
  } else {
    inaInited = false;
  }
  if (i2cReadRegs(0x40, 0x01, b, 2)) {
    int16_t rawShunt = (int16_t)(((uint16_t)b[0] << 8) | b[1]);
    s.shuntMv = rawShunt * 0.01f;
    s.currentMa = s.shuntMv / 0.1f;
  }
}

void readMPU6050(SensorSnapshot& s) {
  if (!mpuInited) {
    Wire1.beginTransmission(0x68);
    Wire1.write(0x6B); Wire1.write(0x00);
    Wire1.endTransmission();
    mpuInited = true;
    delay(20);
  }
  uint8_t d[14];
  if (!i2cReadRegs(0x68, 0x3B, d, 14)) { mpuInited = false; return; }
  int16_t rawAx = (d[0] << 8) | d[1];
  int16_t rawAy = (d[2] << 8) | d[3];
  int16_t rawAz = (d[4] << 8) | d[5];
  int16_t rawT  = (d[6] << 8) | d[7];

  s.ax = rawAx / 16384.0f;
  s.ay = rawAy / 16384.0f;
  s.az = rawAz / 16384.0f;
  s.mpuTemp = rawT / 340.0f + 36.53f;
  s.roll  = atan2(s.ay, s.az) * 180.0f / PI;
  s.pitch = atan2(-s.ax, sqrt(s.ay * s.ay + s.az * s.az)) * 180.0f / PI;
}

void pollSensorsOnce() {
  SensorSnapshot next;
  static const uint8_t knownAddrs[] = { 0x23, 0x29, 0x38, 0x3C, 0x40, 0x68, 0x76, 0x77 };
  String found = "";
  for (uint8_t addr : knownAddrs) {
    if (i2cPing(addr)) {
      if (found.length()) found += ", ";
      char hex[8];
      snprintf(hex, sizeof(hex), "0x%02X", addr);
      found += hex;
    }
  }
  next.i2cList = found;

  if (found.length() == 0) {
    emptyI2cScans++;
    if (emptyI2cScans >= 20) {
      emptyI2cScans = 0;
      recoverI2C();
    }
  } else {
    emptyI2cScans = 0;
  }

  next.hasAHT20 = i2cPing(0x38);
  if (next.hasAHT20) readAHT20(next); else ahtInited = false;

  if (i2cPing(0x77)) { next.hasBMP280 = true; next.bmpAddr = 0x77; }
  else if (i2cPing(0x76)) { next.hasBMP280 = true; next.bmpAddr = 0x76; }
  else { next.hasBMP280 = false; bmpCal.calLoaded = false; }
  if (next.hasBMP280) readBMP280(next.bmpAddr, next);

  next.hasINA219 = i2cPing(0x40);
  if (next.hasINA219) readINA219(next); else inaInited = false;

  next.hasMPU6050 = i2cPing(0x68);
  if (next.hasMPU6050) readMPU6050(next); else mpuInited = false;

  next.touch  = digitalRead(TTP223_PIN) == HIGH;
  next.motion = digitalRead(PIR_PIN) == HIGH;

  // Đọc mức âm thanh Mic INMP441 thời gian thực (nếu không bận thu WAV /api/record)
  if (micReady && xSemaphoreTake(micMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    static int32_t samples[128];
    size_t n = i2sMic.readBytes((char*)samples, sizeof(samples));
    xSemaphoreGive(micMutex);
    int cnt = n / sizeof(int32_t);
    if (cnt > 0) {
      int64_t sum = 0;
      for (int i = 0; i < cnt; i++) sum += (samples[i] >> 14);
      int32_t mean = sum / cnt;
      int32_t peak = 0;
      for (int i = 0; i < cnt; i++) {
        int32_t v = abs((samples[i] >> 14) - mean);
        if (v > peak) peak = v;
      }
      next.micPeak = peak;
      next.micLevel = constrain(map(peak, 0, 3500, 0, 100), 0, 100);
    }
  }

  if (xSemaphoreTake(sensorMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    snap = next;
    xSemaphoreGive(sensorMutex);
  }
}

// ==========================================================
// HTTP Handlers (Port 80: API + Capture + Record | Port 81: Stream)
// ==========================================================
static void addCors(httpd_req_t* req) {
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
}

static esp_err_t root_handler(httpd_req_t* req) {
  addCors(req);
  const char* msg = "{\"name\":\"Lyly ESP32-S3\",\"endpoints\":[\"/api/sensors\",\"/capture\",\"/control\",\"/api/record?sec=4\",\":81/stream\"]}";
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, msg, strlen(msg));
}

static esp_err_t sensors_handler(httpd_req_t* req) {
  addCors(req);
  SensorSnapshot s;
  if (xSemaphoreTake(sensorMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    s = snap;
    xSemaphoreGive(sensorMutex);
  }
  char buf[960];
  snprintf(buf, sizeof(buf),
    "{\"camera\":{\"ok\":%s,\"sensor\":\"%s\"},"
    "\"mic_ready\":%s,\"mic_level\":%d,\"mic_peak\":%d,"
    "\"wifi_rssi\":%d,\"ip\":\"%s\",\"psram_free_kb\":%u,"
    "\"i2c\":\"%s\","
    "\"aht\":{\"ok\":%s,\"t\":%.2f,\"h\":%.2f},"
    "\"bmp\":{\"ok\":%s,\"t\":%.2f,\"p\":%.2f},"
    "\"ina\":{\"ok\":%s,\"v\":%.3f,\"ma\":%.2f},"
    "\"mpu\":{\"ok\":%s,\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"pitch\":%.2f,\"roll\":%.2f},"
    "\"touch\":%s,\"motion\":%s}",
    camReady ? "true" : "false", camSensorName.c_str(),
    micReady ? "true" : "false", s.micLevel, s.micPeak,
    WiFi.RSSI(), WiFi.localIP().toString().c_str(), (unsigned)(ESP.getFreePsram() / 1024),
    s.i2cList.c_str(),
    s.hasAHT20 ? "true" : "false", s.ahtTemp, s.ahtHum,
    s.hasBMP280 ? "true" : "false", s.bmpTemp, s.bmpPress,
    s.hasINA219 ? "true" : "false", s.busV, s.currentMa,
    s.hasMPU6050 ? "true" : "false", s.ax, s.ay, s.az, s.pitch, s.roll,
    s.touch ? "true" : "false",
    s.motion ? "true" : "false"
  );
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, buf, strlen(buf));
}

static esp_err_t capture_handler(httpd_req_t* req) {
  addCors(req);
  if (!camReady) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=lyly.jpg");
  esp_err_t res = httpd_resp_send(req, (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  return res;
}

static esp_err_t control_handler(httpd_req_t* req) {
  addCors(req);
  char query[128], varName[32] = {0}, valStr[16] = {0};
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    httpd_query_key_value(query, "var", varName, sizeof(varName));
    httpd_query_key_value(query, "val", valStr, sizeof(valStr));
  }
  int val = atoi(valStr);
  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    if (strcmp(varName, "framesize") == 0) s->set_framesize(s, (framesize_t)val);
    else if (strcmp(varName, "vflip") == 0) s->set_vflip(s, val);
    else if (strcmp(varName, "hmirror") == 0) s->set_hmirror(s, val);
    else if (strcmp(varName, "quality") == 0) s->set_quality(s, val);
  }
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_send(req, "OK", 2);
}

// Thu âm on-demand từ Mic INMP441 vào PSRAM và trả về WAV 16kHz 16-bit mono
// (Chỉ bật I2S DMA đúng lúc thu âm rồi tắt ngay để không tranh chấp DMA với Camera OV5640)
static esp_err_t record_handler(httpd_req_t* req) {
  addCors(req);
  int sec = 4;
  char query[64], secStr[8] = {0};
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
    if (httpd_query_key_value(query, "sec", secStr, sizeof(secStr)) == ESP_OK) {
      sec = constrain(atoi(secStr), 1, 8);
    }
  }

  const uint32_t sampleRate = 16000;
  const uint32_t totalSamples = sampleRate * sec;
  const uint32_t dataBytes = totalSamples * sizeof(int16_t);
  const uint32_t wavSize = 44 + dataBytes;

  uint8_t* wavBuf = (uint8_t*)ps_malloc(wavSize);
  if (!wavBuf) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  // Ghi WAV header 44 bytes (PCM 16kHz, 16-bit, Mono)
  uint32_t chunkSize = 36 + dataBytes;
  uint32_t byteRate = sampleRate * 2;
  uint16_t blockAlign = 2;
  uint16_t bitsPerSample = 16;
  uint16_t audioFormat = 1;
  uint16_t numChannels = 1;
  uint32_t subchunk1Size = 16;

  memcpy(wavBuf + 0, "RIFF", 4);
  memcpy(wavBuf + 4, &chunkSize, 4);
  memcpy(wavBuf + 8, "WAVE", 4);
  memcpy(wavBuf + 12, "fmt ", 4);
  memcpy(wavBuf + 16, &subchunk1Size, 4);
  memcpy(wavBuf + 20, &audioFormat, 2);
  memcpy(wavBuf + 22, &numChannels, 2);
  memcpy(wavBuf + 24, &sampleRate, 4);
  memcpy(wavBuf + 28, &byteRate, 4);
  memcpy(wavBuf + 32, &blockAlign, 2);
  memcpy(wavBuf + 34, &bitsPerSample, 2);
  memcpy(wavBuf + 36, "data", 4);
  memcpy(wavBuf + 40, &dataBytes, 4);

  int16_t* pcmOut = (int16_t*)(wavBuf + 44);
  int32_t rawBlock[256];
  uint32_t written = 0;

  if (micReady && xSemaphoreTake(micMutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
    while (written < totalSamples) {
      uint32_t need = min((uint32_t)256, totalSamples - written);
      size_t n = i2sMic.readBytes((char*)rawBlock, need * sizeof(int32_t));
      uint32_t got = n / sizeof(int32_t);
      if (got == 0) break;
      for (uint32_t i = 0; i < got; i++) {
        int32_t s16 = (rawBlock[i] >> 14) * 4;
        if (s16 > 32767) s16 = 32767;
        if (s16 < -32768) s16 = -32768;
        pcmOut[written++] = (int16_t)s16;
      }
    }
    xSemaphoreGive(micMutex);
  }

  httpd_resp_set_type(req, "audio/wav");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=lyly_mic.wav");
  esp_err_t res = httpd_resp_send(req, (const char*)wavBuf, 44 + written * sizeof(int16_t));
  free(wavBuf);
  return res;
}

static esp_err_t stream_handler(httpd_req_t* req) {
  addCors(req);
  if (!camReady) return ESP_FAIL;
  char part_buf[64];
  esp_err_t res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
  if (res != ESP_OK) return res;

  while (true) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) { res = ESP_FAIL; break; }
    size_t hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART, fb->len);
    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, part_buf, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    if (res != ESP_OK) break;
  }
  return res;
}

void startServers() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.stack_size = 8192;

  httpd_uri_t root_uri    = { .uri = "/",            .method = HTTP_GET, .handler = root_handler,    .user_ctx = NULL };
  httpd_uri_t sensors_uri = { .uri = "/api/sensors", .method = HTTP_GET, .handler = sensors_handler, .user_ctx = NULL };
  httpd_uri_t capture_uri = { .uri = "/capture",     .method = HTTP_GET, .handler = capture_handler, .user_ctx = NULL };
  httpd_uri_t control_uri = { .uri = "/control",     .method = HTTP_GET, .handler = control_handler, .user_ctx = NULL };
  httpd_uri_t record_uri  = { .uri = "/api/record",  .method = HTTP_GET, .handler = record_handler,  .user_ctx = NULL };

  if (httpd_start(&api_httpd, &config) == ESP_OK) {
    httpd_register_uri_handler(api_httpd, &root_uri);
    httpd_register_uri_handler(api_httpd, &sensors_uri);
    httpd_register_uri_handler(api_httpd, &capture_uri);
    httpd_register_uri_handler(api_httpd, &control_uri);
    httpd_register_uri_handler(api_httpd, &record_uri);
  }

  config.server_port = 81;
  config.ctrl_port += 1;
  httpd_uri_t stream_uri = { .uri = "/stream", .method = HTTP_GET, .handler = stream_handler, .user_ctx = NULL };
  if (httpd_start(&stream_httpd, &config) == ESP_OK) {
    httpd_register_uri_handler(stream_httpd, &stream_uri);
  }
}

void initCamera() {
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.sccb_i2c_port = 0;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_VGA;
  config.jpeg_quality = 12;
  config.fb_count = 2;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_LATEST;

  if (esp_camera_init(&config) == ESP_OK) {
    camReady = true;
    sensor_t* s = esp_camera_sensor_get();
    if (s) {
      switch (s->id.PID) {
        case OV5640_PID: camSensorName = "OV5640 (5MP)"; break;
        case OV2640_PID: camSensorName = "OV2640 (2MP)"; break;
        default: camSensorName = "PID_0x" + String(s->id.PID, HEX); break;
      }
      if (s->id.PID == OV5640_PID) {
        s->set_vflip(s, 1);
        s->set_brightness(s, 1);
      }
    }
    Serial.printf("CAMERA_OK: %s\n", camSensorName.c_str());
  } else {
    Serial.println("CAMERA_INIT_FAILED");
  }
}

void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== LYLY ESP32-S3 UNIFIED v1 BOOTING ===");

  sensorMutex = xSemaphoreCreateMutex();
  micMutex = xSemaphoreCreateMutex();

  initCamera();

  // Dùng Wire1 (I2C_NUM_1) riêng cho cảm biến ngoài để không xung đột với I2C_NUM_0 (SCCB) của Camera OV5640
  Wire1.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire1.setClock(100000);

  pinMode(TTP223_PIN, INPUT_PULLDOWN);
  pinMode(PIR_PIN, INPUT_PULLDOWN);

  // Mở sẵn I2S Mic INMP441 để đo thanh âm lượng thời gian thực & thu âm WAV
  i2sMic.setPins(MIC_SCK_PIN, MIC_WS_PIN, -1, MIC_SD_PIN);
  micReady = i2sMic.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  Serial.printf("MIC_INMP441: %s\n", micReady ? "OK" : "FAILED");

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting WiFi '%s'", WIFI_SSID);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("LYLY_ESP32_URL: http://");
    Serial.println(WiFi.localIP());
    startServers();
  } else {
    Serial.println("WIFI_FAILED");
  }
}

void loop() {
  pollSensorsOnce();
  delay(220);
}
