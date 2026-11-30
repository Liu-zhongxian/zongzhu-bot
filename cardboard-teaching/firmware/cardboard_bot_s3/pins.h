#pragma once
// cardboard-bot · ESP32-S3-DevKitC-1 (N16R8) 引脚分配
// 网页接线图、教学说明与本文件保持一致；改引脚时三处一起改。
//
// 避开的引脚：
//   GPIO0 / 3 / 45 / 46   启动绑定脚（Strapping），外接模块可能导致无法启动或无法下载
//   GPIO19 / 20           原生 USB D- / D+（网页刷机和串口测试都走它）
//   GPIO26–32             内部 SPI Flash
//   GPIO33–37             N16R8 的 Octal PSRAM 占用
//   GPIO38 / 48           板载 RGB LED（v1.1 为 38，v1.0 为 48）
//   GPIO43 / 44           UART0（板上 "UART" 口的 CP2102N）
//
// 所有已分配引脚都在 J1（左排）上，从上往下依次排列，方便杜邦线成束走线。

// ── 已使用（V0.4 六步测试）──
constexpr int PIN_IR_LEFT    = 4;   // J1-4  左红外 OUT（遮挡时低电平）
constexpr int PIN_IR_RIGHT   = 5;   // J1-5  右红外 OUT
constexpr int PIN_SERVO_PAN  = 6;   // J1-6  水平舵机信号
constexpr int PIN_SERVO_TILT = 7;   // J1-7  俯仰舵机信号
constexpr int PIN_TOUCH      = 15;  // J1-8  TTP223 OUT（触摸时高电平）
constexpr int PIN_OLED_SDA   = 8;   // J1-12 OLED SDA（S3 Arduino 默认 I2C SDA）
constexpr int PIN_OLED_SCL   = 9;   // J1-15 OLED SCL（S3 Arduino 默认 I2C SCL）

// ── 预留（后续音频，暂未在固件中使用）──
// I2S 功放 MAX98357A / HT517 → 8Ω 2~3W 腔体喇叭（VIN 接 3.3V 并短接 SD/EN 常开，GAIN 短接 GND）
constexpr int PIN_AMP_DIN    = 39;  // J3-9  DIN
constexpr int PIN_AMP_BCLK   = 40;  // J3-8  BCLK
constexpr int PIN_AMP_LRC    = 41;  // J3-7  LRC (WS)
// I2S 麦克风 INMP441 / ZTS6672（L/R 短接 GND = 左声道，VDD 接 3.3V）
constexpr int PIN_MIC_WS     = 1;   // J3-4  WS
constexpr int PIN_MIC_SCK    = 2;   // J3-5  SCK
constexpr int PIN_MIC_SD     = 42;  // J3-6  SD
// 仍空闲可用：GPIO10 11 12 13 14 16 17 18 21 47
