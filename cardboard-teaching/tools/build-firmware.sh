#!/bin/zsh
# 编译小纸壳机器人的模块测试固件（01–05 测试、06 音频、07 舵机校准程序），
# 写到仓库 firmware/cardboard-teaching-<版本>/<步骤>/：四段镜像 + flash_args + SHA256SUMS（tools/build_web.py 照这个复制进站点）。
# 宗主固件不在这里编：tools/build_firmware.py cardboard。
# 需要：arduino-cli + esp32:esp32 (3.3.x) + Adafruit SSD1306 / GFX / BusIO。
set -euo pipefail
HERE=${0:A:h:h}
REPO=${HERE:h}
VERSION=${CB_VERSION:-0.4}
OUT="$REPO/firmware/cardboard-teaching-$VERSION"
BUILD=${CB_BUILD:-$REPO/build-output/cardboard-teaching}
# ESP32-S3-DevKitC-1 N16R8：16MB QIO Flash、8MB Octal PSRAM、原生 USB CDC
FQBN="esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240"
# 编进固件的源码路径去掉本机用户目录（断言里会带文件路径）
MAP="-ffile-prefix-map=$HOME=~"
CORE=$(ls -d ~/Library/Arduino15/packages/esp32/hardware/esp32/* | tail -1)

package() {  # $1 编译目录 $2 草图名 $3 输出步骤目录
  local dir=$OUT/$3
  mkdir -p "$dir"
  cp "$1/$2.ino.bootloader.bin" "$dir/bootloader.bin"
  cp "$1/$2.ino.partitions.bin" "$dir/partitions.bin"
  cp "$CORE/tools/partitions/boot_app0.bin" "$dir/boot_app0.bin"
  cp "$1/$2.ino.bin" "$dir/firmware.bin"
  # 只写这四段，不碰 NVS（0x9000，舵机校准存在这里）
  printf -- '--flash-mode dio --flash-freq 80m --flash-size 16MB\n0x0 bootloader.bin\n0x8000 partitions.bin\n0xe000 boot_app0.bin\n0x10000 firmware.bin\n' > "$dir/flash_args"
  (cd "$dir" && shasum -a 256 bootloader.bin partitions.bin boot_app0.bin firmware.bin > SHA256SUMS)
}

steps=(1:01-display 2:02-infrared 3:03-servo-pan 4:04-servo-tilt 5:05-touch 6:07-calibrate)
for item in $steps; do
  n=${item%%:*}; dir=${item#*:}
  echo "== CB_STEP=$n ($dir)"
  arduino-cli compile --fqbn "$FQBN" \
    --build-property "compiler.cpp.extra_flags=-DCB_STEP=$n -DCB_VERSION=\"$VERSION\" $MAP" \
    --build-property "compiler.c.extra_flags=$MAP" \
    --build-path "$BUILD/$dir" --quiet "$HERE/firmware/cardboard_bot_s3"
  package "$BUILD/$dir" cardboard_bot_s3 "$dir"
done
# 第 06 步音频测试固件（独立草图）
echo "== audio_test_s3 (06-audio)"
arduino-cli compile --fqbn "$FQBN" --build-property "compiler.cpp.extra_flags=-DCB_VERSION=\"$VERSION\" $MAP" \
  --build-property "compiler.c.extra_flags=$MAP" \
  --build-path "$BUILD/06-audio" --quiet "$HERE/firmware/audio_test_s3"
package "$BUILD/06-audio" audio_test_s3 06-audio
echo "写到 $OUT"
