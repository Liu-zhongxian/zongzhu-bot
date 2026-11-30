#pragma once
// 舵机输出（LEDC 50 Hz）；放在头文件里，避免 Arduino 自动生成函数原型时找不到类型
struct ServoOut {
  int pin;
  bool attached;
};

// 完整系统的运行模式与行为状态（同理放在头文件）
enum Mode { NORMAL, CALIBRATION, SELF_TEST };
enum State { ST_BOOT, ST_IDLE, ST_TRACK, ST_SEARCH, ST_PET, ST_ERROR };
