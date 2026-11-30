#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

// 小纸壳机器人：ESP32-S3-DevKitC-1 N16R8。引脚照它的源码 S3源码/firmware/cardboard_bot_s3/pins.h（V0.4），
// 网页接线图和教学说明用的也是这一套，改这里之前先对照那边。

#include <driver/gpio.h>

#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// I2S 麦克风 INMP441 / ZTS6672（L/R 接地 = 左声道），I2S 功放 MAX98357A / HT517（只放左声道）
#define AUDIO_I2S_MIC_GPIO_WS   GPIO_NUM_1   // J3-4
#define AUDIO_I2S_MIC_GPIO_SCK  GPIO_NUM_2   // J3-5
#define AUDIO_I2S_MIC_GPIO_DIN  GPIO_NUM_42  // J3-6
#define AUDIO_I2S_SPK_GPIO_DOUT GPIO_NUM_39  // J3-9 DIN
#define AUDIO_I2S_SPK_GPIO_BCLK GPIO_NUM_40  // J3-8
#define AUDIO_I2S_SPK_GPIO_LRCK GPIO_NUM_41  // J3-7

#define BOOT_BUTTON_GPIO        GPIO_NUM_0

// 1.3" SH1106 128x64，I2C
#define DISPLAY_SDA_PIN GPIO_NUM_8   // J1-12
#define DISPLAY_SCL_PIN GPIO_NUM_9   // J1-15
#define DISPLAY_WIDTH   128
#define DISPLAY_HEIGHT  64
#define DISPLAY_MIRROR_X false  // 屏装在外壳里是倒着的（2026-11-28），整体转 180°
#define DISPLAY_MIRROR_Y false

// 机器人部件（动作见 cardboard_robot.h）
#define IR_LEFT_GPIO     GPIO_NUM_4   // J1-4 左红外 OUT，遮挡时低电平
#define IR_RIGHT_GPIO    GPIO_NUM_5   // J1-5 右红外 OUT
#define SERVO_PAN_GPIO   GPIO_NUM_6   // J1-6 水平舵机
#define SERVO_TILT_GPIO  GPIO_NUM_7   // J1-7 俯仰舵机
#define TOUCH_GPIO       GPIO_NUM_15  // J1-8 TTP223 OUT，触摸时高电平

#endif // _BOARD_CONFIG_H_
