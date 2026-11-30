// cardboard-bot 六步教学固件 · ESP32-S3-DevKitC-1 (N16R8)
//
// 一份源码编出六个固件，用 CB_STEP 选择：
//   1 display  2 infrared  3 servo_pan  4 servo_tilt  5 touch  6 robot（完整系统）
// 编译与打包见 ../../tools/build-firmware.sh。
//
// 串口协议与网页 test-connection.js 对应（115200，原生 USB CDC，按行收发）：
//   教学固件：收到 "?" 或 "PING" → CB_TEST id=<id> version=<v> oled=<0|1> running=<0|1> result=<r>
//             舵机步骤另有 START <id> / STOP，心跳（任意一行）超过 1.5 s 未收到即停止 PWM。
//   完整系统：收到 "?" → CB_ROBOT ... 与 mode=... 状态行；单字符命令见 handleRobotCommand()。

#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "pins.h"
#include "servo_out.h"

#ifndef CB_STEP
#define CB_STEP 6
#endif
#ifndef CB_VERSION
#define CB_VERSION "0.4"
#endif

#define STEP_DISPLAY 1
#define STEP_INFRARED 2
#define STEP_SERVO_PAN 3
#define STEP_SERVO_TILT 4
#define STEP_TOUCH 5
#define STEP_ROBOT 6

#if CB_STEP == STEP_DISPLAY
static const char *STEP_ID = "display";
#elif CB_STEP == STEP_INFRARED
static const char *STEP_ID = "infrared";
#elif CB_STEP == STEP_SERVO_PAN
static const char *STEP_ID = "servo_pan";
#elif CB_STEP == STEP_SERVO_TILT
static const char *STEP_ID = "servo_tilt";
#elif CB_STEP == STEP_TOUCH
static const char *STEP_ID = "touch";
#elif CB_STEP == STEP_ROBOT
static const char *STEP_ID = "robot";
#else
#error "CB_STEP must be 1..6"
#endif

// ───────────────────────── OLED ─────────────────────────
// 同时支持 0.96" SSD1306 和 1.3" SH1106（SH1106 显存 132 列，可见区从第 2 列开始，且不支持水平寻址）。
// 两种芯片都用页寻址方式刷新：每页先设页号和起始列，再写 128 字节。
class CbOled : public Adafruit_SSD1306 {
public:
  CbOled() : Adafruit_SSD1306(128, 64, &Wire, -1) {}
  uint8_t addr = 0x3C;
  bool sh1106 = false;
  uint8_t status = 0;
  void cmd(uint8_t c) {
    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00);
    Wire.write(c);
    Wire.endTransmission();
  }
  void display() {
    const uint8_t *buf = getBuffer();
    const uint8_t col = sh1106 ? 2 : 0;
    for (uint8_t page = 0; page < 8; page++) {
      cmd(0xB0 | page);
      cmd(0x00 | (col & 0x0F));
      cmd(0x10 | (col >> 4));
      for (uint8_t x = 0; x < 128; x += 32) {
        Wire.beginTransmission(addr);
        Wire.write((uint8_t)0x40);
        Wire.write(buf + page * 128 + x, 32);
        Wire.endTransmission();
      }
    }
  }
};
CbOled oled;
static uint8_t oledAddr = 0;
static bool oledOk = false;
static uint32_t oledCheckAt = 0;

static bool oledProbe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool oledInit() {
  for (uint8_t addr : {(uint8_t)0x3C, (uint8_t)0x3D}) {
    if (!oledProbe(addr)) continue;
    // 读状态字节：SSD1306 / SSD1309 最低两位是非零的芯片 ID（常见 0x03、0x06、0x07）；
    // SH1106 最低两位为 0（实测 1.3" 屏读到 0x00、0x04，第 2 位会变）
    oled.status = 0xFF;
    if (Wire.requestFrom(addr, (uint8_t)1) == 1) oled.status = Wire.read();
    oled.sh1106 = (oled.status & 0x03) == 0;
    oled.addr = addr;
    if (oled.begin(SSD1306_SWITCHCAPVCC, addr, true, false)) {
      if (oled.sh1106) { oled.cmd(0xAD); oled.cmd(0x8B); }  // SH1106 内部 DC-DC 打开
      else { oled.cmd(0x20); oled.cmd(0x02); }              // SSD1306 改为页寻址
      oledAddr = addr;
      oled.clearDisplay();
      oled.setTextColor(SSD1306_WHITE);
      oled.display();
      return true;
    }
  }
  return false;
}

// 每 500 ms 检查一次 OLED 是否还在总线上；掉线后恢复会重新初始化
static bool oledHealth() {
  if (millis() - oledCheckAt < 500) return oledOk;
  oledCheckAt = millis();
  if (oledOk) {
    oledOk = oledProbe(oledAddr);
  } else if (oledInit()) {
    oledOk = true;
  }
  return oledOk;
}

static void oledHeader(const char *title) {
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(title);
  oled.drawFastHLine(0, 10, 128, SSD1306_WHITE);
}

static void oledBig(int x, int y, const char *text) {
  oled.setTextSize(2);
  oled.setCursor(x, y);
  oled.print(text);
  oled.setTextSize(1);
}

static void oledSmall(int x, int y, const char *text) {
  oled.setTextSize(1);
  oled.setCursor(x, y);
  oled.print(text);
}

// ───────────────────────── 串口 ─────────────────────────
static String rxLine;
static uint32_t lastRx = 0;

static void handleLine(const String &line);

static void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      String line = rxLine;
      rxLine = "";
      line.trim();
      lastRx = millis();
      if (line.length()) handleLine(line);
    } else if (rxLine.length() < 64) {
      rxLine += c;
    }
  }
}

// ───────────────────────── 舵机（LEDC 50 Hz）─────────────────────────
static uint32_t angleToDuty(int angle) {
  angle = constrain(angle, 0, 180);
  const uint32_t us = map(angle, 0, 180, 500, 2400);  // SG90
  return us * ((1UL << 14) - 1) / 20000UL;
}

static void servoWrite(ServoOut &s, int angle) {
  if (!s.attached) {
    s.attached = ledcAttach(s.pin, 50, 14);
  }
  if (s.attached) ledcWrite(s.pin, angleToDuty(angle));
}

static void servoRelease(ServoOut &s) {
  if (s.attached) {
    ledcDetach(s.pin);
    s.attached = false;
  }
  pinMode(s.pin, OUTPUT);
  digitalWrite(s.pin, LOW);
}

// ════════════════════════ 教学固件（01–05）════════════════════════
#if CB_STEP != STEP_ROBOT

static const char *result = "ready";
static bool running = false;

static void reportTest() {
  Serial.printf("CB_TEST id=%s version=%s oled=%d running=%d result=%s oled_chip=%s oled_status=0x%02X\n",
                STEP_ID, CB_VERSION, oledOk ? 1 : 0, running ? 1 : 0, result,
                oled.sh1106 ? "sh1106" : "ssd1306", oled.status);
}

#if CB_STEP == STEP_SERVO_PAN || CB_STEP == STEP_SERVO_TILT
#if CB_STEP == STEP_SERVO_PAN
static ServoOut servo = {PIN_SERVO_PAN, false};
#else
static ServoOut servo = {PIN_SERVO_TILT, false};
#endif
static const int SEQ_ANGLE[] = {90, 85, 95, 90};
static const uint16_t SEQ_HOLD[] = {800, 700, 700, 800};
static int seqIndex = 0;
static uint32_t seqAt = 0;
static int shownAngle = 90;

static void servoStop(const char *reason) {
  const bool wasRunning = running;
  servoRelease(servo);
  running = false;
  result = reason;
  if (wasRunning || strcmp(reason, "manual") == 0) Serial.printf("SERVO_STOP reason=%s\n", reason);
}

static void servoStart() {
  if (!oledOk) {
    Serial.println("SERVO_ERROR reason=not_ready");
    return;
  }
  if (running) {
    Serial.println("SERVO_STARTED already=1");
    return;
  }
  running = true;
  result = "running";
  seqIndex = 0;
  seqAt = millis();
  shownAngle = SEQ_ANGLE[0];
  servoWrite(servo, shownAngle);
  Serial.printf("SERVO_STARTED id=%s\n", STEP_ID);
}

static void servoLoop() {
  if (!running) return;
  if (millis() - lastRx > 1500) {
    servoStop("heartbeat");
    return;
  }
  if (!oledOk) {
    servoStop("oled");
    return;
  }
  if (millis() - seqAt >= SEQ_HOLD[seqIndex]) {
    seqIndex++;
    seqAt = millis();
    if (seqIndex >= 4) {
      servoStop("complete");
      return;
    }
    shownAngle = SEQ_ANGLE[seqIndex];
    servoWrite(servo, shownAngle);
  }
}
#endif

static void handleLine(const String &line) {
  if (line == "?" || line == "PING") {
    reportTest();
    return;
  }
#if CB_STEP == STEP_SERVO_PAN || CB_STEP == STEP_SERVO_TILT
  if (line.startsWith("START ")) {
    if (line.substring(6) == STEP_ID) servoStart();
    else Serial.println("SERVO_ERROR reason=wrong_step");
    reportTest();
    return;
  }
  if (line == "STOP") {
    servoStop("manual");
    reportTest();
    return;
  }
#else
  if (line == "STOP") {
    reportTest();
    return;
  }
#endif
}

#if CB_STEP == STEP_TOUCH
static bool touchState = false;
static bool touchRaw = false;
static uint32_t touchChangedAt = 0;
static uint32_t touchCount = 0;
#endif

static void drawTestScreen() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
#if CB_STEP == STEP_DISPLAY
  const uint8_t frame = (millis() / 1500) % 4;
  char title[20];
  snprintf(title, sizeof title, "OLED TEST %u/4", frame + 1);
  oledHeader(title);
  if (frame == 0) {
    oledBig(12, 24, "HELLO");
    oledSmall(12, 50, "screen is alive");
  } else if (frame == 1) {
    oled.drawRect(8, 18, 112, 38, SSD1306_WHITE);
    oled.drawRect(16, 26, 96, 22, SSD1306_WHITE);
    oledSmall(46, 33, "BORDER");
  } else if (frame == 2) {
    for (int y = 18; y < 58; y += 10)
      for (int x = 8; x < 120; x += 10)
        if (((x / 10) + (y / 10)) % 2 == 0) oled.fillRect(x, y, 8, 8, SSD1306_WHITE);
  } else {
    oledBig(28, 28, "INVERT");
  }
  oled.invertDisplay(frame == 3);
#elif CB_STEP == STEP_INFRARED
  const bool left = digitalRead(PIN_IR_LEFT) == LOW;
  const bool right = digitalRead(PIN_IR_RIGHT) == LOW;
  oledHeader("IR TEST");
  oledSmall(0, 14, "cover L / R / both");
  oledSmall(0, 32, "LEFT");
  oledBig(48, 28, left ? "ON" : "OFF");
  oledSmall(0, 52, "RIGHT");
  oledBig(48, 48, right ? "ON" : "OFF");
#elif CB_STEP == STEP_SERVO_PAN || CB_STEP == STEP_SERVO_TILT
  oledHeader(CB_STEP == STEP_SERVO_PAN ? "SERVO PAN" : "SERVO TILT");
  if (running) {
    oledBig(0, 16, "RUNNING");
    char buf[20];
    snprintf(buf, sizeof buf, "ANGLE: %d", shownAngle);
    oledSmall(0, 40, buf);
    oledSmall(0, 54, "keep clear / STOP");
  } else if (strcmp(result, "complete") == 0) {
    oledBig(0, 18, "DONE");
    oledSmall(0, 44, "PWM off");
  } else {
    oledBig(0, 16, "READY");
    oledSmall(0, 40, "no horn / no load");
    oledSmall(0, 54, "send START from page");
  }
#elif CB_STEP == STEP_TOUCH
  oledHeader("TOUCH TEST");
  oledSmall(0, 14, "touch and release");
  oledBig(0, 28, touchState ? "TOUCHED" : "OPEN");
  char buf[20];
  snprintf(buf, sizeof buf, "COUNT: %lu", (unsigned long)touchCount);
  oledSmall(0, 52, buf);
#endif
  oled.display();
}

void setup() {
  Serial.setTxTimeoutMs(20);
  Serial.begin(115200);
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL, 400000);
#if CB_STEP == STEP_INFRARED
  pinMode(PIN_IR_LEFT, INPUT_PULLUP);
  pinMode(PIN_IR_RIGHT, INPUT_PULLUP);
#elif CB_STEP == STEP_TOUCH
  pinMode(PIN_TOUCH, INPUT_PULLDOWN);
#elif CB_STEP == STEP_SERVO_PAN || CB_STEP == STEP_SERVO_TILT
  servoRelease(servo);
#endif
  oledOk = oledInit();
  oledCheckAt = millis();
  Serial.printf("cardboard-bot %s V%s\n", STEP_ID, CB_VERSION);
  if (!oledOk) Serial.println("CB_TEST OLED_FAIL address=0x3C,0x3D");
}

void loop() {
  pollSerial();
  oledHealth();
#if CB_STEP == STEP_TOUCH
  const bool raw = digitalRead(PIN_TOUCH) == HIGH;
  if (raw != touchRaw) {
    touchRaw = raw;
    touchChangedAt = millis();
  }
  if (touchRaw != touchState && millis() - touchChangedAt > 30) {
    touchState = touchRaw;
    if (touchState) touchCount++;
  }
#endif
#if CB_STEP == STEP_SERVO_PAN || CB_STEP == STEP_SERVO_TILT
  servoLoop();
#endif
  static uint32_t drawAt = 0;
  if (oledOk && millis() - drawAt >= 50) {
    drawAt = millis();
    drawTestScreen();
  }
  delay(2);
}

// ════════════════════════ 完整系统（06）════════════════════════
#else

static const char *MODE_NAME[] = {"NORMAL", "CALIBRATION", "SELF_TEST"};
static const char *STATE_NAME[] = {"BOOT", "IDLE", "TRACK", "SEARCH", "PET", "ERROR"};

static const int DEFAULT_CENTER = 90;
static const int PAN_MIN = 30, PAN_MAX = 150;
static const int TILT_MIN = 60, TILT_MAX = 130;
static const int TRACK_SWING = 35;  // 跟随时水平偏转
static const int TRACK_LIFT = 8;    // 跟随时抬头

static Preferences prefs;
static ServoOut panServo = {PIN_SERVO_PAN, false};
static ServoOut tiltServo = {PIN_SERVO_TILT, false};

static Mode mode = NORMAL;
static State state = ST_BOOT;
static bool emergencyStop = false;
static bool servosEnabled = false;
static bool telemetry = false;
static const char *configSource = "DEFAULT";

static int panCenter = DEFAULT_CENTER, tiltCenter = DEFAULT_CENTER;
static int panCur = DEFAULT_CENTER, panTgt = DEFAULT_CENTER;
static int tiltCur = DEFAULT_CENTER, tiltTgt = DEFAULT_CENTER;

static bool irL = false, irR = false, touch = false;
static bool touchRaw = false;
static uint32_t touchChangedAt = 0;
static uint32_t stateAt = 0, lastSeenAt = 0, stepAt = 0;
static int lastSide = 0;  // -1 左，1 右

static void loadCalibration() {
  prefs.begin("cbot", true);
  if (prefs.getUInt("magic", 0) == 0xCB0DUL) {
    panCenter = constrain(prefs.getInt("pan_c", DEFAULT_CENTER), PAN_MIN, PAN_MAX);
    tiltCenter = constrain(prefs.getInt("tilt_c", DEFAULT_CENTER), TILT_MIN, TILT_MAX);
    configSource = "NVS";
  } else {
    panCenter = tiltCenter = DEFAULT_CENTER;
    configSource = "DEFAULT";
  }
  prefs.end();
}

static bool saveCalibration() {
  prefs.begin("cbot", false);
  bool ok = prefs.putUInt("magic", 0xCB0DUL) && prefs.putInt("pan_c", panCenter) && prefs.putInt("tilt_c", tiltCenter);
  prefs.end();
  if (ok) configSource = "NVS";
  return ok;
}

static void clearCalibration() {
  prefs.begin("cbot", false);
  const bool ok = prefs.clear();
  prefs.end();
  panCenter = tiltCenter = DEFAULT_CENTER;
  configSource = "DEFAULT";
  Serial.println(ok ? "NVS cleared; defaults restored" : "NVS clear failed; defaults restored in RAM");
}

static void setTargets(int pan, int tilt) {
  panTgt = constrain(pan, PAN_MIN, PAN_MAX);
  tiltTgt = constrain(tilt, TILT_MIN, TILT_MAX);
}

static void disableServos() {
  servoRelease(panServo);
  servoRelease(tiltServo);
  servosEnabled = false;
}

static void enableServos() {
  if (emergencyStop || mode == SELF_TEST) return;
  servosEnabled = true;
  servoWrite(panServo, panCur);
  servoWrite(tiltServo, tiltCur);
}

static void printStatus() {
  Serial.printf("mode=%s config=%s state=%s stop=%s servos=%s pan=%d/%d tilt=%d/%d irL=%d irR=%d touch=%d\n",
                MODE_NAME[mode], configSource, STATE_NAME[state], emergencyStop ? "active" : "clear",
                servosEnabled ? "enabled" : "disabled", panCur, panTgt, tiltCur, tiltTgt, irL, irR, touch);
}

static void printIdentity() {
  Serial.printf("CB_ROBOT version=%s oled=%d mode=%s caps=default_center oled_chip=%s oled_status=0x%02X\n", CB_VERSION, oledOk ? 1 : 0, MODE_NAME[mode],
                oled.sh1106 ? "sh1106" : "ssd1306", oled.status);
}

static void setState(State s) {
  if (state != s) {
    state = s;
    stateAt = millis();
  }
}

static void setMode(Mode m) {
  mode = m;
  if (m == SELF_TEST) {
    disableServos();
  } else {
    if (m == CALIBRATION) setTargets(panCur, tiltCur);  // 进入校准原地保持
    else setTargets(panCenter, tiltCenter);
    setState(ST_IDLE);
    enableServos();
  }
  Serial.printf("run_mode=%s\n", MODE_NAME[mode]);
}

static bool motionAllowed() {
  if (emergencyStop) {
    Serial.println("motion locked by EMERGENCY_STOP; send R before servo commands");
    return false;
  }
  return mode == CALIBRATION;
}

static void handleRobotCommand(char c) {
  switch (c) {
    case '?': printIdentity(); printStatus(); return;
    case '1': if (!emergencyStop) setMode(NORMAL); break;
    case '2': setMode(CALIBRATION); break;
    case '3': setMode(SELF_TEST); break;
    case 'X': case 'x':
      emergencyStop = true;
      disableServos();
      setTargets(panCur, tiltCur);
      Serial.println("EMERGENCY_STOP active; PWM detached; send R to resume");
      break;
    case 'R': case 'r':
      if (!emergencyStop) { Serial.println("RESUME ignored; emergency stop inactive"); break; }
      emergencyStop = false;
      setTargets(panCur, tiltCur);  // 不自动回中
      if (mode == SELF_TEST) Serial.println("RESUME unlocked; SELF_TEST keeps servo outputs disabled");
      else { enableServos(); Serial.println("RESUME enabled; no auto-center; send C to center"); }
      break;
    case 'B': case 'b': if (motionAllowed()) setTargets(DEFAULT_CENTER, DEFAULT_CENTER); break;
    case 'C': case 'c': if (motionAllowed()) setTargets(panCenter, tiltCenter); break;
    case 'A': case 'a': if (motionAllowed()) setTargets(panTgt - 1, tiltTgt); break;
    case 'D': case 'd': if (motionAllowed()) setTargets(panTgt + 1, tiltTgt); break;
    case 'W': case 'w': if (motionAllowed()) setTargets(panTgt, tiltTgt + 1); break;
    case 'S': case 's': if (motionAllowed()) setTargets(panTgt, tiltTgt - 1); break;
    case 'V': case 'v':
      if (mode != CALIBRATION || emergencyStop) break;
      panCenter = panTgt;
      tiltCenter = tiltTgt;
      Serial.println(saveCalibration() ? "calibration saved to NVS" : "calibration save failed");
      break;
    case 'L': case 'l': loadCalibration(); Serial.printf("calibration loaded from %s\n", configSource); break;
    case 'Z': case 'z': if (mode == CALIBRATION) clearCalibration(); break;
    case 'P': case 'p': printStatus(); return;
    case 'T': case 't': telemetry = !telemetry; Serial.printf("telemetry=%s\n", telemetry ? "on" : "off"); return;
    default: return;
  }
  printStatus();
}

static void handleLine(const String &line) {
  if (line == "PING") { printIdentity(); return; }
  if (line.length() == 1) handleRobotCommand(line[0]);
}

// 舵机平滑：每 15 ms 向目标移动 1°
static void servoLoop() {
  if (millis() - stepAt < 15) return;
  stepAt = millis();
  bool moved = false;
  if (panCur != panTgt) { panCur += panCur < panTgt ? 1 : -1; moved = true; }
  if (tiltCur != tiltTgt) { tiltCur += tiltCur < tiltTgt ? 1 : -1; moved = true; }
  if (servosEnabled && moved) {
    servoWrite(panServo, panCur);
    servoWrite(tiltServo, tiltCur);
  }
}

static void readSensors() {
  irL = digitalRead(PIN_IR_LEFT) == LOW;
  irR = digitalRead(PIN_IR_RIGHT) == LOW;
  const bool raw = digitalRead(PIN_TOUCH) == HIGH;
  if (raw != touchRaw) { touchRaw = raw; touchChangedAt = millis(); }
  if (touchRaw != touch && millis() - touchChangedAt > 30) {
    touch = touchRaw;
    if (touch && mode == NORMAL && !emergencyStop) setState(ST_PET);
  }
}

// 正常模式行为：红外跟随、丢失后搜索、摸头开心
static void behaviorLoop() {
  if (mode != NORMAL || emergencyStop) return;
  const uint32_t now = millis();
  if (state == ST_PET) {
    // 点两下头
    const uint32_t t = now - stateAt;
    const int nod = (t / 300) % 2 ? 6 : 0;
    setTargets(panCenter, tiltCenter + nod);
    if (t > 2000) setState(ST_IDLE);
    return;
  }
  if (irL != irR) {
    lastSide = irL ? -1 : 1;
    lastSeenAt = now;
    setState(ST_TRACK);
    setTargets(panCenter + lastSide * TRACK_SWING, tiltCenter + TRACK_LIFT);
    return;
  }
  if (irL && irR) {
    lastSeenAt = now;
    setState(ST_TRACK);
    setTargets(panCenter, tiltCenter + TRACK_LIFT);
    return;
  }
  if (state == ST_TRACK && now - lastSeenAt > 1200) setState(ST_SEARCH);
  if (state == ST_SEARCH) {
    const uint32_t t = now - stateAt;
    const int sweep = (t / 900) % 2 ? 25 : -25;
    setTargets(panCenter + (lastSide ? lastSide : 1) * sweep, tiltCenter);
    if (t > 5400) setState(ST_IDLE);
    return;
  }
  if (state != ST_TRACK) {
    setState(ST_IDLE);
    setTargets(panCenter, tiltCenter);
  }
}

static void drawEyes(int dx, int dy, int h, bool happy) {
  const int cx[2] = {40, 88};
  for (int i = 0; i < 2; i++) {
    const int x = cx[i] + dx, y = 32 + dy;
    if (happy) {
      for (int t = 0; t < 3; t++) oled.drawCircleHelper(x, y + 6 + t, 12, 0x1 | 0x2, SSD1306_WHITE);
    } else {
      oled.fillRoundRect(x - 11, y - h / 2, 22, h, 6, SSD1306_WHITE);
    }
  }
}

static void drawRobotScreen() {
  oled.clearDisplay();
  oled.invertDisplay(false);
  oled.setTextColor(SSD1306_WHITE);
  char buf[32];
  if (mode == CALIBRATION) {
    oledHeader("CALIBRATION");
    snprintf(buf, sizeof buf, "PAN  %3d -> %3d", panCur, panTgt); oledSmall(0, 14, buf);
    snprintf(buf, sizeof buf, "TILT %3d -> %3d", tiltCur, tiltTgt); oledSmall(0, 24, buf);
    snprintf(buf, sizeof buf, "CFG: %s %d/%d", configSource, panCenter, tiltCenter); oledSmall(0, 34, buf);
    oledSmall(0, 44, emergencyStop ? "STOP: active" : (servosEnabled ? "PWM: on" : "PWM: OFF"));
    oledSmall(0, 55, "B C A/D W/S V Z");
  } else if (mode == SELF_TEST) {
    oledHeader("SELF TEST");
    snprintf(buf, sizeof buf, "OLED: 0x%02X", oledAddr); oledSmall(0, 14, buf);
    snprintf(buf, sizeof buf, "IRL:  %s", irL ? "ON" : "OFF"); oledSmall(0, 25, buf);
    snprintf(buf, sizeof buf, "IRR:  %s", irR ? "ON" : "OFF"); oledSmall(0, 36, buf);
    snprintf(buf, sizeof buf, "TOUCH: %s", touch ? "ON" : "OFF"); oledSmall(0, 47, buf);
    oledSmall(0, 56, "1 NORMAL 2 CAL");
  } else if (emergencyStop) {
    oledBig(16, 12, "STOPPED");
    oledSmall(10, 40, "PWM off, send R");
  } else {
    const uint32_t t = millis();
    const bool blink = (t % 3200) < 120;
    if (state == ST_PET) drawEyes(0, 0, 0, true);
    else if (state == ST_TRACK) drawEyes(lastSide * 10, -4, blink ? 3 : 24, false);
    else if (state == ST_SEARCH) drawEyes(((t / 450) % 2 ? 1 : -1) * 12, 0, blink ? 3 : 18, false);
    else drawEyes(0, 0, blink ? 3 : 24, false);
  }
  oled.display();
}

void setup() {
  Serial.setTxTimeoutMs(20);
  Serial.begin(115200);
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL, 400000);
  pinMode(PIN_IR_LEFT, INPUT_PULLUP);
  pinMode(PIN_IR_RIGHT, INPUT_PULLUP);
  pinMode(PIN_TOUCH, INPUT_PULLDOWN);
  servoRelease(panServo);
  servoRelease(tiltServo);
  oledOk = oledInit();
  oledCheckAt = millis();
  Serial.printf("cardboard-bot V%s\n", CB_VERSION);
  Serial.println(oledOk ? "OLED ready" : "OLED init failed at 0x3C and 0x3D");
  if (oledOk) {
    oled.clearDisplay();
    oledBig(28, 14, "HELLO");
    oledSmall(26, 42, "cardboard-bot");
    oled.display();
  }
  loadCalibration();
  Serial.printf("run_mode=%s calibration_source=%s\n", MODE_NAME[mode], configSource);
  panCur = panTgt = panCenter;
  tiltCur = tiltTgt = tiltCenter;
  delay(800);
  enableServos();  // 完整固件上电即启用动作（先回到自定义中位）
  setState(ST_IDLE);
}

void loop() {
  pollSerial();
  const bool hadOled = oledOk;
  oledHealth();
  if (hadOled != oledOk && oledOk) Serial.printf("OLED ready at 0x%02X\n", oledAddr);
  readSensors();
  behaviorLoop();
  servoLoop();
  static uint32_t drawAt = 0, telAt = 0;
  if (oledOk && millis() - drawAt >= 50) {
    drawAt = millis();
    drawRobotScreen();
  }
  if (telemetry && millis() - telAt >= 500) {
    telAt = millis();
    printStatus();
  }
  delay(2);
}

#endif
