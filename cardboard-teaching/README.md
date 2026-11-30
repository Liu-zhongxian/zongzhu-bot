# 小纸壳机器人模块测试固件

装宗主固件之前，逐个确认屏幕、红外、舵机、触摸、音频接对了；还有一个舵机校准程序，用来把两个舵机的中位存进板子。
来自"小纸壳机器人模块测试工具"V0.4（ESP32-S3-DevKitC-1 N16R8）。
草图、固件、接线图和纸板裁切模板都是 @Drunk 做的。宗主网页刷机的"小纸壳机器人"一页用它们。

| 步骤 | 固件 | 做什么 |
| --- | --- | --- |
| 01 屏幕 | `01-display` | 循环显示 HELLO、边框、棋盘格、反色；SSD1306 和 SH1106 开机自动认 |
| 02 红外 | `02-infrared` | 分别遮左、右、两边，屏上和串口报 LEFT / RIGHT |
| 03 水平舵机 | `03-servo-pan` | 只接 GPIO6 的舵机，空载走 90° → 85° → 95° → 90° |
| 04 俯仰舵机 | `04-servo-tilt` | 只接 GPIO7 的舵机，同样一轮 |
| 05 触摸 | `05-touch` | TTP223 按下、松开，计数到 5 次 |
| 06 音频 | `06-audio` | 开机 do-mi-sol，屏上麦克风音量条；串口命令放 1 kHz、扫频、录 3 秒回放、调音量 |
| 07 校准 | `07-calibrate` | 舵机校准：回默认中位 90°、微调、保存到 NVS `cbot`（`magic`=0xCB0D、`pan_c`、`tilt_c`），宗主固件开机读它 |

引脚（全在 J1）：红外 GPIO4 / 5（遮挡低电平），舵机 GPIO6（水平）/ 7（俯仰），TTP223 GPIO15（触摸高电平），OLED SDA GPIO8 / SCL GPIO9；
音频（ZTS6672 麦克风 + HT517 功放）：功放 DIN 39 / BCLK 40 / LRC 41，麦克风 WS 1 / SCK 2 / SD 42。和宗主固件 `xiaozhi-esp32/main/boards/cardboard-bot-s3/config.h` 一致。

## 文件

- `firmware/cardboard_bot_s3/`：一份 Arduino 草图编出 01–05 和 07（`CB_STEP=1..6`），`pins.h` 是引脚。
- `firmware/audio_test_s3/`：06 音频。
- 编好的固件在仓库 `firmware/cardboard-teaching-0.4/<步骤>/`：四段镜像（0x0 bootloader、0x8000 分区表、0xe000 boot_app0、0x10000 程序），
  `flash_args` 和 `SHA256SUMS`。只写这四段，不碰 NVS（0x9000），舵机校准不会丢。`tools/build_web.py` 按 `web/cardboard.json` 复制进站点。
- `tools/build-firmware.sh`：重新编译（要 arduino-cli、esp32:esp32 3.3.x、Adafruit SSD1306 / GFX / BusIO）。
- `tools/make-wiring-images.py`：生成 `web/assets/cardboard/wiring/` 的接线图（站点音频只用 ZTS6672 + HT517 那张，INMP441 + MAX98357A 的 `audio.jpg` 不放）。素材里有模块的商品照片，不进仓库；放到 `tools/source-images/` 再运行。
- `tools/make-cardboard-template.py`：生成 `web/assets/cardboard/template-s3.pdf / .png`（A4 1:1 纸板裁切模板）。

## 串口协议（115200，原生 USB）

网页的"连接测试"用：测试固件收到 `?` 或 `PING` 回 `CB_TEST id=<步骤> version=<版本> oled=<0|1> running=<0|1> result=<结果>`；
校准程序收到 `?` 回 `CB_ROBOT …` 和 `mode=…` 状态行，单字符命令见 `handleRobotCommand()`；音频固件的命令见 `audio_test_s3.ino` 开头。
网页每 0.5 s 发一次当心跳，舵机固件心跳超时就停。
