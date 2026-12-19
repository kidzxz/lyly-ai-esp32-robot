#include "esp_camera.h"
#include <WiFi.h>
#include "esp_http_server.h"
#include "secrets.h"

// Cấu hình WiFi nằm trong secrets.h (sao chép từ secrets.example.h)

// ==========================================
// Sơ đồ chân Camera chuẩn ESP32-S3 N16R8 CAM (ESP32S3_EYE / Freenove)
// ==========================================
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

static const char* STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=frame";
static const char* STREAM_BOUNDARY = "\r\n--frame\r\n";
static const char* STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

httpd_handle_t web_httpd = NULL;
httpd_handle_t stream_httpd = NULL;
String sensorName = "Unknown";

// ==========================================
// Giao diện Web xem trực tiếp & điều chỉnh Camera
// ==========================================
static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="vi">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>ESP32-S3 OV5640 Camera Test</title>
<style>
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; background: #0f172a; color: #f8fafc; margin: 0; padding: 16px; text-align: center; }
  h2 { margin: 4px 0 8px; }
  .info { color: #94a3b8; font-size: 14px; margin-bottom: 14px; }
  .video-wrap { max-width: 820px; margin: 0 auto 16px; background: #020617; border-radius: 12px; overflow: hidden; border: 1px solid #334155; }
  img { width: 100%; display: block; min-height: 240px; object-fit: contain; }
  .controls { max-width: 820px; margin: 0 auto; display: flex; flex-wrap: wrap; gap: 10px; justify-content: center; align-items: center; }
  select, button, a.btn { background: #1e293b; color: #f8fafc; border: 1px solid #475569; border-radius: 8px; padding: 9px 14px; font-size: 14px; cursor: pointer; text-decoration: none; }
  button:hover, a.btn:hover { background: #334155; }
  .primary { background: #2563eb; border-color: #3b82f6; }
  .primary:hover { background: #1d4ed8; }
</style>
</head>
<body>
  <h2>ESP32-S3 Camera Live Test</h2>
  <div id="info" class="info">Đang tải thông tin cảm biến...</div>

  <div class="video-wrap">
    <img id="stream" alt="Camera Stream">
  </div>

  <div class="controls">
    <label>Độ phân giải:
      <select id="res" onchange="setOpt('framesize', this.value)">
        <option value="5">QVGA (320x240)</option>
        <option value="8" selected>VGA (640x480)</option>
        <option value="9">SVGA (800x600)</option>
        <option value="10">XGA (1024x768)</option>
        <option value="11">HD (1280x720)</option>
        <option value="13">UXGA (1600x1200)</option>
      </select>
    </label>
    <button onclick="toggleFlip('vflip')">Lật dọc</button>
    <button onclick="toggleFlip('hmirror')">Lật ngang</button>
    <a class="btn primary" href="/capture" target="_blank">Chụp ảnh (JPEG)</a>
  </div>

<script>
  const state = { vflip: 0, hmirror: 0 };
  const streamUrl = `http://${window.location.hostname}:81/stream`;
  document.getElementById('stream').src = streamUrl;

  fetch('/status').then(r => r.json()).then(d => {
    document.getElementById('info').textContent =
      `Cảm biến: ${d.sensor} | PSRAM trống: ${d.psram_free_kb} KB | WiFi: ${d.rssi} dBm | IP: ${d.ip}`;
    state.vflip = d.vflip;
    state.hmirror = d.hmirror;
  }).catch(() => {});

  function setOpt(k, v) {
    fetch(`/control?var=${k}&val=${v}`).catch(() => {});
  }

  function toggleFlip(k) {
    state[k] = state[k] ? 0 : 1;
    setOpt(k, state[k]);
  }
</script>
</body>
</html>
)rawliteral";

static esp_err_t index_handler(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, INDEX_HTML, strlen(INDEX_HTML));
}

static esp_err_t status_handler(httpd_req_t* req) {
  sensor_t* s = esp_camera_sensor_get();
  char buf[256];
  snprintf(buf, sizeof(buf),
    "{\"sensor\":\"%s\",\"psram_total_kb\":%u,\"psram_free_kb\":%u,\"rssi\":%d,\"ip\":\"%s\",\"vflip\":%d,\"hmirror\":%d}",
    sensorName.c_str(),
    (unsigned)(ESP.getPsramSize() / 1024),
    (unsigned)(ESP.getFreePsram() / 1024),
    WiFi.RSSI(),
    WiFi.localIP().toString().c_str(),
    s ? s->status.vflip : 0,
    s ? s->status.hmirror : 0
  );
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, buf, strlen(buf));
}

static esp_err_t control_handler(httpd_req_t* req) {
  char query[128];
  char varName[32] = {0};
  char valStr[16] = {0};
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

static esp_err_t capture_handler(httpd_req_t* req) {
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
  esp_err_t res = httpd_resp_send(req, (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  return res;
}

static esp_err_t stream_handler(httpd_req_t* req) {
  camera_fb_t* fb = NULL;
  esp_err_t res = ESP_OK;
  char part_buf[64];

  res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
  if (res != ESP_OK) return res;
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

  while (true) {
    fb = esp_camera_fb_get();
    if (!fb) {
      Serial.println("Camera capture failed");
      res = ESP_FAIL;
      break;
    }

    size_t hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART, fb->len);
    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, part_buf, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    esp_camera_fb_return(fb);

    if (res != ESP_OK) break;
  }
  return res;
}

void startCameraServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;

  httpd_uri_t index_uri   = { .uri = "/",        .method = HTTP_GET, .handler = index_handler,   .user_ctx = NULL };
  httpd_uri_t status_uri  = { .uri = "/status",  .method = HTTP_GET, .handler = status_handler,  .user_ctx = NULL };
  httpd_uri_t control_uri = { .uri = "/control", .method = HTTP_GET, .handler = control_handler, .user_ctx = NULL };
  httpd_uri_t capture_uri = { .uri = "/capture", .method = HTTP_GET, .handler = capture_handler, .user_ctx = NULL };

  if (httpd_start(&web_httpd, &config) == ESP_OK) {
    httpd_register_uri_handler(web_httpd, &index_uri);
    httpd_register_uri_handler(web_httpd, &status_uri);
    httpd_register_uri_handler(web_httpd, &control_uri);
    httpd_register_uri_handler(web_httpd, &capture_uri);
  }

  config.server_port = 81;
  config.ctrl_port += 1;
  httpd_uri_t stream_uri = { .uri = "/stream", .method = HTTP_GET, .handler = stream_handler, .user_ctx = NULL };
  if (httpd_start(&stream_httpd, &config) == ESP_OK) {
    httpd_register_uri_handler(stream_httpd, &stream_uri);
  }
}

void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== ESP32-S3 N16R8 CAM OV5640 Booting ===");
  Serial.printf("Flash: %u MB | PSRAM: %u KB (free: %u KB)\n",
    ESP.getFlashChipSize() / (1024 * 1024),
    ESP.getPsramSize() / 1024,
    ESP.getFreePsram() / 1024);

  camera_config_t config;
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
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_VGA;
  config.jpeg_quality = 12;
  config.fb_count = 2;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_LATEST;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("CAMERA_INIT_FAILED: 0x%x\n", err);
  } else {
    sensor_t* s = esp_camera_sensor_get();
    if (s) {
      switch (s->id.PID) {
        case OV5640_PID: sensorName = "OV5640 (5MP)"; break;
        case OV2640_PID: sensorName = "OV2640 (2MP)"; break;
        case OV3660_PID: sensorName = "OV3660 (3MP)"; break;
        default: sensorName = "PID_0x" + String(s->id.PID, HEX); break;
      }
      if (s->id.PID == OV5640_PID || s->id.PID == OV3660_PID) {
        s->set_vflip(s, 1);
        s->set_brightness(s, 1);
      }
      Serial.printf("CAMERA_OK: %s (PID=0x%x)\n", sensorName.c_str(), s->id.PID);
    }
  }

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting to WiFi '%s'", WIFI_SSID);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WIFI_CONNECTED!");
    Serial.print("WEB_URL: http://"); Serial.println(WiFi.localIP());
    Serial.print("STREAM_URL: http://"); Serial.print(WiFi.localIP()); Serial.println(":81/stream");
    startCameraServer();
  } else {
    Serial.printf("WIFI_FAILED (status=%d)\n", WiFi.status());
  }
}

void loop() {
  delay(10000);
}
