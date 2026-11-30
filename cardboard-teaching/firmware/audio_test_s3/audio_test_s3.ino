// 小纸壳机器人 · 音频测试固件（ESP32-S3-DevKitC-1 N16R8）
// 测试 ZTS6672 / INMP441 I2S 麦克风 + HT517 / MAX98357A I2S 功放 + 8Ω 喇叭。
//
// 上电：喇叭播放 do-mi-sol 三声提示音 → OLED 实时显示麦克风音量条。
// 摸一下 TTP223（GPIO15，没接也不影响）或串口发 R：录音 3 秒，然后自动放出来。
//
// 串口命令（115200，一行一个）：
//   ?  / PING   状态：CB_TEST id=audio ... mic=<ok|no_data|silent> mic_ch=<L|R> mic_db=<dBFS>
//   T           1 kHz 测试音 1 秒
//   C           do-mi-sol 提示音
//   S           200 Hz → 4 kHz 扫频 2 秒（听喇叭有没有破音）
//   R           录音 3 秒并回放
//   P           再放一遍上次的录音
//   V<0-100>    音量（默认 40）
//   M           开/关每 200 ms 的电平输出：AUDIO mic_db=... peak_db=... ch=L
//
// 数据手册要点（S3源码/tools/datasheets/）：
//   ZTS6672：VDD 1.6–3.6V（只能接 3.3V）；SELECT(L/R) 接地 = 左声道，不能悬空；24 bit 数据放在 32 bit 槽里；
//            BCLK 0.768–4.8 MHz（这里 16 kHz × 64 = 1.024 MHz）；上电后 13–50 ms 才有有效数据。
//   HT517：BCLK→DI0、LRCK→DI1、DATA→DI2 为模式 A，只播放左声道；EN 接低 = 关断；无需 MCLK。
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>

#ifndef CB_VERSION
#define CB_VERSION "0.4"
#endif

// 引脚（与 cardboard_bot_s3/pins.h 一致）
constexpr int PIN_AMP_DIN  = 39;  // HT517 DI2 / MAX98357A DIN
constexpr int PIN_AMP_BCLK = 40;  // HT517 DI0 / MAX98357A BCLK
constexpr int PIN_AMP_LRC  = 41;  // HT517 DI1 / MAX98357A LRC
constexpr int PIN_MIC_WS   = 1;
constexpr int PIN_MIC_SCK  = 2;
constexpr int PIN_MIC_SD   = 42;
constexpr int PIN_TOUCH    = 15;
constexpr int PIN_OLED_SDA = 8;
constexpr int PIN_OLED_SCL = 9;

constexpr uint32_t RATE = 16000;            // 采样率（麦克风与喇叭相同）
constexpr uint32_t REC_SECONDS = 3;
constexpr size_t REC_SAMPLES = RATE * REC_SECONDS;

I2SClass mic(I2S_NUM_0);
I2SClass spk(I2S_NUM_1);
static bool micOk = false, spkOk = false;

static int volume = 40;                     // 0–100
static int16_t *recBuf = nullptr;           // PSRAM，3 秒 16 bit 单声道
static size_t recLen = 0;

// ───────────── OLED（SSD1306 / SH1106 自动识别，同主固件）─────────────
class CbOled : public Adafruit_SSD1306 {
public:
  CbOled() : Adafruit_SSD1306(128, 64, &Wire, -1) {}
  uint8_t addr = 0x3C;
  bool sh1106 = false;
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
static bool oledOk = false;

static bool oledInit() {
  for (uint8_t addr : {(uint8_t)0x3C, (uint8_t)0x3D}) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() != 0) continue;
    uint8_t status = 0xFF;
    if (Wire.requestFrom(addr, (uint8_t)1) == 1) status = Wire.read();
    oled.sh1106 = (status & 0x03) == 0;
    oled.addr = addr;
    if (oled.begin(SSD1306_SWITCHCAPVCC, addr, true, false)) {
      if (oled.sh1106) { oled.cmd(0xAD); oled.cmd(0x8B); }
      else { oled.cmd(0x20); oled.cmd(0x02); }
      oled.clearDisplay();
      oled.setTextColor(SSD1306_WHITE);
      oled.display();
      return true;
    }
  }
  return false;
}

static void oledScreen(const char *line1, const char *line2, float db, bool bar) {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print("AUDIO TEST");
  oled.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  oled.setTextSize(2);
  oled.setCursor(0, 16);
  oled.print(line1);
  oled.setTextSize(1);
  oled.setCursor(0, 36);
  oled.print(line2);
  if (bar) {
    // -70 dBFS → 0 格，-10 dBFS → 满格
    int w = constrain((int)((db + 70.0f) * 124.0f / 60.0f), 0, 124);
    oled.drawRect(0, 50, 128, 12, SSD1306_WHITE);
    oled.fillRect(2, 52, w, 8, SSD1306_WHITE);
  }
  oled.display();
}

// ───────────── 喇叭输出 ─────────────
// HT517 模式 A 只播左声道；左右写同一个值，换成 MAX98357A 也能响
static void playMono(const int16_t *s, size_t n, float gain) {
  if (!spkOk) return;
  static int16_t frame[256 * 2];
  size_t i = 0;
  while (i < n) {
    size_t k = min((size_t)256, n - i);
    for (size_t j = 0; j < k; j++) {
      int32_t v = (int32_t)(s[i + j] * gain);
      v = constrain(v, -32767, 32767);
      frame[2 * j] = frame[2 * j + 1] = (int16_t)v;
    }
    spk.write((uint8_t *)frame, k * 4);
    i += k;
  }
}

static float volGain() { return volume / 100.0f; }

static void playTone(float freq, uint32_t ms, float freqEnd = -1) {
  if (freqEnd < 0) freqEnd = freq;
  static int16_t buf[256];
  size_t total = RATE * ms / 1000, done = 0;
  float phase = 0;
  const float fade = RATE * 0.01f;  // 10 ms 淡入淡出，避免“啪”声
  while (done < total) {
    size_t k = min((size_t)256, total - done);
    for (size_t j = 0; j < k; j++) {
      size_t t = done + j;
      float f = freq + (freqEnd - freq) * t / total;
      phase += 2.0f * PI * f / RATE;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
      float env = min(1.0f, min(t / fade, (total - t) / fade));
      buf[j] = (int16_t)(sinf(phase) * 20000.0f * env);
    }
    playMono(buf, k, volGain());
    done += k;
  }
}

static void playSilence(uint32_t ms) {
  static const int16_t zero[256] = {0};
  size_t total = RATE * ms / 1000;
  for (size_t done = 0; done < total; done += 256) playMono(zero, min((size_t)256, total - done), 1.0f);
}

static void chime() {
  playTone(523.25f, 160); playTone(659.25f, 160); playTone(783.99f, 260);
  playSilence(60);
}

// ───────────── 麦克风 ─────────────
// 读 32 bit 立体声帧；ZTS6672 L/R 接地时数据在左槽，自动挑 AC 能量大的那个槽（L/R 接反也能用）
static int32_t raw[256 * 2];
static int micCh = 0;                       // 0 = L，1 = R
static float dcL = 0, dcR = 0;
static float lastDb = -120, lastPeakDb = -120;
static const char *micState = "init";
static uint32_t stuckSince = 0;

// 读一块并返回 16 bit 单声道样本数；out 可为 nullptr（只测电平）
static size_t readMic(int16_t *out, size_t maxFrames) {
  if (!micOk) return 0;
  size_t want = min((size_t)256, maxFrames);
  size_t got = mic.readBytes((char *)raw, want * 8) / 8;
  if (!got) return 0;
  double eL = 0, eR = 0, peak = 0;
  int32_t first = raw[2 * micCh];
  bool allSame = true;
  for (size_t i = 0; i < got; i++) {
    float l = (float)(raw[2 * i] >> 8), r = (float)(raw[2 * i + 1] >> 8);   // 24 bit
    dcL += (l - dcL) * 0.001f; dcR += (r - dcR) * 0.001f;
    float al = l - dcL, ar = r - dcR;
    eL += al * al; eR += ar * ar;
    float v = micCh ? ar : al;
    peak = max(peak, (double)fabsf(v));
    if (raw[2 * i + micCh] != first) allSame = false;
    if (out) out[i] = (int16_t)constrain((int32_t)(v / 256.0f), -32767, 32767);
  }
  // 另一槽能量明显更大（>10 倍）就换过去
  if (micCh == 0 && eR > eL * 10 && eR > 1e6) micCh = 1;
  else if (micCh == 1 && eL > eR * 10 && eL > 1e6) micCh = 0;
  double e = micCh ? eR : eL;
  float rms = sqrt(e / got) / 8388608.0f;
  lastDb = rms > 0 ? 20.0f * log10f(rms) : -120.0f;
  lastPeakDb = peak > 0 ? 20.0f * log10f(peak / 8388608.0f) : -120.0f;
  // 数据一直是同一个数（0 或 -1）= 没有数据：SD/SCK/WS 没接好或没供电
  if (allSame) {
    if (!stuckSince) stuckSince = millis();
    if (millis() - stuckSince > 500) micState = "no_data";
  } else {
    stuckSince = 0;
    micState = lastDb < -95 ? "silent" : "ok";
  }
  return got;
}

static void recordAndPlay() {
  if (!recBuf) { Serial.println("AUDIO_ERROR reason=no_psram"); return; }
  Serial.println("AUDIO_REC start seconds=3");
  // 先丢掉缓冲里的旧数据
  for (int i = 0; i < 8; i++) readMic(nullptr, 256);
  size_t n = 0;
  uint32_t lastDraw = 0;
  while (n < REC_SAMPLES) {
    size_t got = readMic(recBuf + n, REC_SAMPLES - n);
    if (!got) break;
    n += got;
    if (millis() - lastDraw > 150) {
      lastDraw = millis();
      char l2[24];
      snprintf(l2, sizeof l2, "%.1f s  %d dB", n / (float)RATE, (int)lastDb);
      oledScreen("REC...", l2, lastDb, true);
    }
  }
  recLen = n;
  // 自动增益：把峰值拉到约 -3 dBFS（最多放大 32 倍）
  int32_t peak = 1;
  for (size_t i = 0; i < recLen; i++) peak = max(peak, (int32_t)abs(recBuf[i]));
  float gain = constrain(23000.0f / peak, 1.0f, 32.0f);
  Serial.printf("AUDIO_REC done samples=%u peak=%ld gain=%.1f\n", (unsigned)recLen, (long)peak, gain);
  for (size_t i = 0; i < recLen; i++) recBuf[i] = (int16_t)constrain((int32_t)(recBuf[i] * gain), -32767, 32767);
  delay(200);
  Serial.println("AUDIO_PLAY start");
  oledScreen("PLAY", "playing back...", 0, false);
  playMono(recBuf, recLen, volGain() * 2.0f);
  playSilence(60);
  Serial.println("AUDIO_PLAY done");
}

// ───────────── 串口 ─────────────
static bool stream = false;
static String rxLine;

static void status() {
  Serial.printf("CB_TEST id=audio version=%s oled=%d running=0 result=%s mic=%s mic_ch=%s mic_db=%.1f spk=%d volume=%d psram=%u\n",
                CB_VERSION, oledOk ? 1 : 0, strcmp(micState, "ok") == 0 && spkOk ? "pass" : "pending",
                micState, micCh ? "R" : "L", lastDb, spkOk ? 1 : 0, volume, (unsigned)ESP.getPsramSize());
}

static void handleLine(String line) {
  line.trim();
  String up = line; up.toUpperCase();
  if (up == "?" || up == "PING") status();
  else if (up == "T") { Serial.println("AUDIO_TONE 1000Hz 1s"); oledScreen("TONE", "1 kHz", 0, false); playTone(1000, 1000); }
  else if (up == "C") { Serial.println("AUDIO_CHIME"); chime(); }
  else if (up == "S") { Serial.println("AUDIO_SWEEP 200-4000Hz 2s"); oledScreen("SWEEP", "200 Hz -> 4 kHz", 0, false); playTone(200, 2000, 4000); }
  else if (up == "R") recordAndPlay();
  else if (up == "P") {
    if (!recLen) Serial.println("AUDIO_ERROR reason=no_recording");
    else { Serial.println("AUDIO_PLAY start"); oledScreen("PLAY", "replay", 0, false); playMono(recBuf, recLen, volGain() * 2.0f); Serial.println("AUDIO_PLAY done"); }
  } else if (up.startsWith("V") && up.length() > 1) {
    volume = constrain(up.substring(1).toInt(), 0, 100);
    Serial.printf("AUDIO_VOLUME %d\n", volume);
  } else if (up == "M") { stream = !stream; Serial.printf("AUDIO_STREAM %s\n", stream ? "on" : "off"); }
  else Serial.println("commands: ? T C S R P V<0-100> M");
}

static void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { if (rxLine.length()) handleLine(rxLine); rxLine = ""; }
    else if (rxLine.length() < 32) rxLine += c;
  }
}

// ───────────── 主流程 ─────────────
void setup() {
  Serial.begin(115200);
  pinMode(PIN_TOUCH, INPUT_PULLDOWN);
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL, 400000);
  oledOk = oledInit();

  spk.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN);
  spkOk = spk.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  mic.setPins(PIN_MIC_SCK, PIN_MIC_WS, -1, PIN_MIC_SD);
  micOk = mic.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
  mic.setTimeout(100);

  recBuf = (int16_t *)ps_malloc(REC_SAMPLES * sizeof(int16_t));

  delay(300);
  Serial.printf("cardboard-bot audio-test V%s spk=%d mic=%d psram=%u\n", CB_VERSION, spkOk, micOk, (unsigned)ESP.getPsramSize());
  oledScreen("HELLO", "do - mi - sol", 0, false);
  chime();
  status();
}

void loop() {
  pollSerial();
  readMic(nullptr, 256);   // 16 ms 一块

  static uint32_t lastUi = 0, lastStream = 0;
  if (millis() - lastUi > 120) {
    lastUi = millis();
    char l1[12], l2[24];
    if (strcmp(micState, "no_data") == 0) { snprintf(l1, sizeof l1, "NO MIC"); snprintf(l2, sizeof l2, "check SD/SCK/WS/VDD"); }
    else { snprintf(l1, sizeof l1, "%d dB", (int)lastDb); snprintf(l2, sizeof l2, "mic %s  touch=REC", micCh ? "R" : "L"); }
    oledScreen(l1, l2, lastDb, true);
  }
  if (stream && millis() - lastStream > 200) {
    lastStream = millis();
    Serial.printf("AUDIO mic_db=%.1f peak_db=%.1f ch=%s mic=%s\n", lastDb, lastPeakDb, micCh ? "R" : "L", micState);
  }

  // TTP223 摸一下（高电平保持 >60 ms 防抖）→ 录音回放
  static uint32_t touchSince = 0;
  if (digitalRead(PIN_TOUCH)) {
    if (!touchSince) touchSince = millis();
    if (millis() - touchSince > 60) {
      Serial.println("TOUCH rec");
      recordAndPlay();
      while (digitalRead(PIN_TOUCH)) delay(10);
      touchSince = 0;
    }
  } else touchSince = 0;
}
