#include <WiFi.h>
#include <WebServer.h>

// ==========================================
// Cấu hình WiFi Access Point (xe tự phát)
// ==========================================
const char* AP_SSID = "Xe-Robot";
const char* AP_PASS = "12345678";

// ==========================================
// Sơ đồ chân ESP32-C3 Super Mini <-> L298N
// (Tháo 2 jumper ENA và ENB trên L298N)
// ==========================================
const int ENA = 5;  // PWM tốc độ động cơ trái
const int IN1 = 0;  // Chiều động cơ trái
const int IN2 = 1;  // Chiều động cơ trái
const int IN3 = 3;  // Chiều động cơ phải
const int IN4 = 4;  // Chiều động cơ phải
const int ENB = 6;  // PWM tốc độ động cơ phải

const int LED_PIN = 8; // LED onboard ESP32-C3 Super Mini (active-low)

// Tự dừng sau 1 giây nếu mất kết nối / không nhận heartbeat khi đang chạy
const unsigned long SAFETY_TIMEOUT_MS = 1000;

int motorSpeed = 180; // 0 - 255
char currentDir = 'S';
unsigned long lastCmdTime = 0;

WebServer server(80);

// ==========================================
// Điều khiển động cơ
// ==========================================
void applyMotors(char dir) {
  currentDir = dir;
  switch (dir) {
    case 'F': // Tiến
      digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
      digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
      analogWrite(ENA, motorSpeed);
      analogWrite(ENB, motorSpeed);
      digitalWrite(LED_PIN, LOW); // Bật LED báo đang chạy
      break;
    case 'B': // Lùi
      digitalWrite(IN1, LOW);  digitalWrite(IN2, HIGH);
      digitalWrite(IN3, LOW);  digitalWrite(IN4, HIGH);
      analogWrite(ENA, motorSpeed);
      analogWrite(ENB, motorSpeed);
      digitalWrite(LED_PIN, LOW);
      break;
    case 'L': // Quay trái tại chỗ
      digitalWrite(IN1, LOW);  digitalWrite(IN2, HIGH);
      digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
      analogWrite(ENA, motorSpeed);
      analogWrite(ENB, motorSpeed);
      digitalWrite(LED_PIN, LOW);
      break;
    case 'R': // Quay phải tại chỗ
      digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
      digitalWrite(IN3, LOW);  digitalWrite(IN4, HIGH);
      analogWrite(ENA, motorSpeed);
      analogWrite(ENB, motorSpeed);
      digitalWrite(LED_PIN, LOW);
      break;
    default:  // Dừng ('S')
      currentDir = 'S';
      digitalWrite(IN1, LOW); digitalWrite(IN2, LOW);
      digitalWrite(IN3, LOW); digitalWrite(IN4, LOW);
      analogWrite(ENA, 0);
      analogWrite(ENB, 0);
      digitalWrite(LED_PIN, HIGH); // Tắt LED
      break;
  }
}

// ==========================================
// Giao diện Web điều khiển (nhúng trực tiếp)
// ==========================================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="vi">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no">
<title>Điều khiển Xe Robot</title>
<style>
  * { box-sizing: border-box; -webkit-tap-highlight-color: transparent; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: #0f172a;
    color: #f8fafc;
    text-align: center;
    margin: 0;
    padding: 20px 16px;
    user-select: none;
    -webkit-user-select: none;
  }
  h2 { margin: 4px 0 8px; font-size: 22px; }
  .status {
    display: inline-block;
    padding: 6px 14px;
    border-radius: 999px;
    background: #1e293b;
    color: #94a3b8;
    font-size: 14px;
    margin-bottom: 18px;
  }
  .status.active { background: #14532d; color: #86efac; }
  .pad {
    display: grid;
    grid-template-columns: repeat(3, 92px);
    grid-gap: 12px;
    justify-content: center;
    margin: 12px auto 24px;
  }
  button {
    height: 92px;
    font-size: 30px;
    border: none;
    border-radius: 18px;
    background: #1e293b;
    color: #f8fafc;
    box-shadow: 0 4px 10px rgba(0,0,0,0.35);
    touch-action: manipulation;
    cursor: pointer;
    transition: transform 0.06s, background 0.08s;
  }
  button.pressed, button:active {
    background: #16a34a;
    transform: scale(0.94);
  }
  .stop {
    background: #dc2626;
    font-size: 17px;
    font-weight: 700;
  }
  .stop:active { background: #991b1b; }
  .slider-box {
    max-width: 300px;
    margin: 0 auto;
    background: #1e293b;
    padding: 14px 18px;
    border-radius: 14px;
  }
  .slider-label {
    display: flex;
    justify-content: space-between;
    margin-bottom: 10px;
    font-size: 15px;
  }
  input[type=range] { width: 100%; height: 28px; accent-color: #22c55e; }
  .hint { margin-top: 18px; font-size: 12px; color: #64748b; }
</style>
</head>
<body>
  <h2>ESP32-C3 Robot Car</h2>
  <div id="status" class="status">Trạng thái: Đang dừng</div>

  <div class="pad">
    <div></div>
    <button data-cmd="F">▲</button>
    <div></div>
    <button data-cmd="L">◀</button>
    <button class="stop" id="stopBtn">DỪNG</button>
    <button data-cmd="R">▶</button>
    <div></div>
    <button data-cmd="B">▼</button>
    <div></div>
  </div>

  <div class="slider-box">
    <div class="slider-label">
      <span>Tốc độ (PWM)</span>
      <strong id="speedVal">180</strong>
    </div>
    <input id="speedSlider" type="range" min="100" max="255" value="180">
  </div>

  <div class="hint">Giữ nút để chạy, thả ra để dừng (hỗ trợ phím W/A/S/D hoặc mũi tên)</div>

<script>
  const statusEl = document.getElementById('status');
  const speedVal = document.getElementById('speedVal');
  const speedSlider = document.getElementById('speedSlider');

  const labels = { F: 'Tiến', B: 'Lùi', L: 'Quay trái', R: 'Quay phải', S: 'Đang dừng' };
  let activeCmd = 'S';
  let heartbeat = null;

  function sendCmd(cmd) {
    fetch('/cmd?c=' + cmd, { cache: 'no-store' }).catch(() => {});
  }

  function startMove(cmd) {
    if (activeCmd === cmd) return;
    activeCmd = cmd;
    statusEl.textContent = 'Trạng thái: ' + labels[cmd];
    statusEl.classList.add('active');
    sendCmd(cmd);
    clearInterval(heartbeat);
    heartbeat = setInterval(() => {
      if (activeCmd !== 'S') sendCmd(activeCmd);
    }, 300);
  }

  function stopMove() {
    clearInterval(heartbeat);
    heartbeat = null;
    activeCmd = 'S';
    statusEl.textContent = 'Trạng thái: Đang dừng';
    statusEl.classList.remove('active');
    document.querySelectorAll('button.pressed').forEach(b => b.classList.remove('pressed'));
    sendCmd('S');
  }

  document.querySelectorAll('button[data-cmd]').forEach(btn => {
    const cmd = btn.dataset.cmd;
    const onDown = (e) => { e.preventDefault(); btn.classList.add('pressed'); startMove(cmd); };
    const onUp = (e) => { e.preventDefault(); stopMove(); };
    btn.addEventListener('pointerdown', onDown);
    btn.addEventListener('pointerup', onUp);
    btn.addEventListener('pointercancel', onUp);
    btn.addEventListener('pointerleave', () => { if (activeCmd === cmd) stopMove(); });
  });

  document.getElementById('stopBtn').addEventListener('click', stopMove);
  window.addEventListener('blur', stopMove);

  let speedTimer = null;
  speedSlider.addEventListener('input', () => {
    const v = speedSlider.value;
    speedVal.textContent = v;
    clearTimeout(speedTimer);
    speedTimer = setTimeout(() => {
      fetch('/speed?v=' + v, { cache: 'no-store' }).catch(() => {});
    }, 60);
  });

  const keyMap = { ArrowUp: 'F', w: 'F', W: 'F', ArrowDown: 'B', s: 'B', S: 'B', ArrowLeft: 'L', a: 'L', A: 'L', ArrowRight: 'R', d: 'R', D: 'R' };
  window.addEventListener('keydown', (e) => {
    if (e.repeat) return;
    if (e.key === ' ') { e.preventDefault(); stopMove(); return; }
    const cmd = keyMap[e.key];
    if (cmd) {
      e.preventDefault();
      const btn = document.querySelector(`button[data-cmd="${cmd}"]`);
      if (btn) btn.classList.add('pressed');
      startMove(cmd);
    }
  });
  window.addEventListener('keyup', (e) => {
    if (keyMap[e.key]) stopMove();
  });
</script>
</body>
</html>
)rawliteral";

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH); // Tắt LED (active-low)

  pinMode(ENA, OUTPUT); pinMode(ENB, OUTPUT);
  pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT);
  pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT);
  applyMotors('S');

  // Nháy LED 3 lần báo hiệu đã khởi động
  for (int i = 0; i < 3; i++) {
    digitalWrite(LED_PIN, LOW);  delay(100);
    digitalWrite(LED_PIN, HIGH); delay(100);
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  // Mẹo quan trọng cho ESP32-C3 Super Mini: giảm TX power giúp WiFi ổn định, không bị rớt/khó kết nối
  WiFi.setTxPower(WIFI_POWER_8_5dBm);

  Serial.println("\n=== ESP32-C3 Robot Car Ready ===");
  Serial.print("WiFi SSID: "); Serial.println(AP_SSID);
  Serial.print("WiFi PASS: "); Serial.println(AP_PASS);
  Serial.print("Control URL: http://"); Serial.println(WiFi.softAPIP());

  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html", INDEX_HTML);
  });

  server.on("/cmd", HTTP_GET, []() {
    String c = server.arg("c");
    char dir = c.length() > 0 ? c[0] : 'S';
    lastCmdTime = millis();
    applyMotors(dir);
    server.send(200, "text/plain", "OK");
  });

  server.on("/speed", HTTP_GET, []() {
    if (server.hasArg("v")) {
      motorSpeed = constrain(server.arg("v").toInt(), 0, 255);
      if (currentDir != 'S') {
        analogWrite(ENA, motorSpeed);
        analogWrite(ENB, motorSpeed);
      }
    }
    server.send(200, "text/plain", String(motorSpeed));
  });

  server.begin();
}

void loop() {
  server.handleClient();

  // Tự động dừng an toàn nếu mất tín hiệu khi xe đang chạy
  if (currentDir != 'S' && (millis() - lastCmdTime > SAFETY_TIMEOUT_MS)) {
    applyMotors('S');
  }
}
