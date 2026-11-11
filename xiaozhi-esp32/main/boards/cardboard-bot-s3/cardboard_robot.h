#pragma once
// 小纸壳机器人的动作，照它的完整系统固件（S3源码/firmware/cardboard_bot_s3/cardboard_bot_s3.ino 第 06 步）：
// - 红外跟随：只遮一边就转过去（水平偏 35°）并抬头 8°；两边都遮就正对着抬头
// - 跟丢 1.2 s 后往最后看见的那边来回扫 ±25°（每 0.9 s 换向），5.4 s 还没有就回中
// - 摸头（TTP223）点两下头：俯仰在中位和 +6° 之间每 0.3 s 换一次，2 s
// - 舵机每 15 ms 向目标走 1°；水平 30–150°，俯仰 60–130°；SG90 脉宽 500–2400 us、50 Hz
// - 中位读原固件存在 NVS 的校准（命名空间 cbot：magic=0xCB0D、pan_c、tilt_c），没有就 90°
// 宗主加的（2026-11-12 你定）：只在空闲时动；一开始听或说就停在原地并断开舵机信号（不嗡嗡响、不被麦克风收进去），
// 回到空闲后从原地慢慢回中再接着跟随。

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>

#include <algorithm>

#include "application.h"
#include "config.h"

class CardboardRobot {
public:
    CardboardRobot() {
        ledc_timer_config_t timer = {};
        timer.speed_mode = LEDC_LOW_SPEED_MODE;
        timer.duty_resolution = LEDC_TIMER_14_BIT;
        timer.timer_num = kTimer;
        timer.freq_hz = 50;
        timer.clk_cfg = LEDC_AUTO_CLK;
        ESP_ERROR_CHECK(ledc_timer_config(&timer));
        // duty 0 = 信号一直低，舵机不出力（原固件 servoRelease）
        for (auto [gpio, channel] : {std::pair{SERVO_PAN_GPIO, kPanChannel}, std::pair{SERVO_TILT_GPIO, kTiltChannel}}) {
            ledc_channel_config_t ch = {};
            ch.gpio_num = gpio;
            ch.speed_mode = LEDC_LOW_SPEED_MODE;
            ch.channel = channel;
            ch.timer_sel = kTimer;
            ch.duty = 0;
            ESP_ERROR_CHECK(ledc_channel_config(&ch));
        }

        gpio_config_t ir = {};
        ir.pin_bit_mask = (1ULL << IR_LEFT_GPIO) | (1ULL << IR_RIGHT_GPIO);
        ir.mode = GPIO_MODE_INPUT;
        ir.pull_up_en = GPIO_PULLUP_ENABLE;
        ESP_ERROR_CHECK(gpio_config(&ir));
        gpio_config_t touch = {};
        touch.pin_bit_mask = 1ULL << TOUCH_GPIO;
        touch.mode = GPIO_MODE_INPUT;
        touch.pull_down_en = GPIO_PULLDOWN_ENABLE;
        ESP_ERROR_CHECK(gpio_config(&touch));

        LoadCalibration();
        pan_cur_ = pan_tgt_ = pan_center_;
        tilt_cur_ = tilt_tgt_ = tilt_center_;
    }

    void Start() {
        xTaskCreate([](void* arg) { static_cast<CardboardRobot*>(arg)->Loop(); }, "robot", 3072, this, 2, nullptr);
    }

private:
    static constexpr const char* TAG = "CardboardRobot";
    static constexpr ledc_timer_t kTimer = LEDC_TIMER_1;
    static constexpr ledc_channel_t kPanChannel = LEDC_CHANNEL_2;
    static constexpr ledc_channel_t kTiltChannel = LEDC_CHANNEL_3;
    static constexpr int kDefaultCenter = 90;
    static constexpr int kPanMin = 30, kPanMax = 150, kTiltMin = 60, kTiltMax = 130;
    static constexpr int kTrackSwing = 35, kTrackLift = 8;

    enum State { kIdle, kTrack, kSearch, kPet };
    static constexpr const char* kStateName[] = {"IDLE", "TRACK", "SEARCH", "PET"};

    int pan_center_ = kDefaultCenter, tilt_center_ = kDefaultCenter;
    int pan_cur_, pan_tgt_, tilt_cur_, tilt_tgt_;
    bool enabled_ = false;
    bool ir_left_ = false, ir_right_ = false, touch_ = false, touch_raw_ = false;
    uint32_t touch_changed_at_ = 0, state_at_ = 0, last_seen_at_ = 0, step_at_ = 0;
    int last_side_ = 0;  // -1 左，1 右
    State state_ = kIdle;

    static uint32_t Now() { return esp_timer_get_time() / 1000; }

    void LoadCalibration() {
        nvs_handle_t nvs;
        if (nvs_open("cbot", NVS_READONLY, &nvs) != ESP_OK) {
            ESP_LOGI(TAG, "中位：默认 %d/%d（没有原固件的校准）", pan_center_, tilt_center_);
            return;
        }
        uint32_t magic = 0;
        int32_t pan = kDefaultCenter, tilt = kDefaultCenter;
        if (nvs_get_u32(nvs, "magic", &magic) == ESP_OK && magic == 0xCB0D) {
            nvs_get_i32(nvs, "pan_c", &pan);
            nvs_get_i32(nvs, "tilt_c", &tilt);
            pan_center_ = std::clamp<int>(pan, kPanMin, kPanMax);
            tilt_center_ = std::clamp<int>(tilt, kTiltMin, kTiltMax);
        }
        nvs_close(nvs);
        ESP_LOGI(TAG, "中位：%d/%d（%s）", pan_center_, tilt_center_, magic == 0xCB0D ? "原固件的校准" : "默认");
    }

    static uint32_t AngleToDuty(int angle) {
        const uint32_t us = 500 + std::clamp(angle, 0, 180) * (2400 - 500) / 180;
        return us * ((1UL << 14) - 1) / 20000UL;
    }

    void Write(ledc_channel_t channel, uint32_t duty) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
    }

    void Enable() {
        enabled_ = true;
        Write(kPanChannel, AngleToDuty(pan_cur_));
        Write(kTiltChannel, AngleToDuty(tilt_cur_));
    }

    void Release() {
        enabled_ = false;
        Write(kPanChannel, 0);
        Write(kTiltChannel, 0);
    }

    void SetTargets(int pan, int tilt) {
        pan_tgt_ = std::clamp(pan, kPanMin, kPanMax);
        tilt_tgt_ = std::clamp(tilt, kTiltMin, kTiltMax);
    }

    void SetState(State state) {
        if (state_ != state) {
            state_ = state;
            state_at_ = Now();
            ESP_LOGI(TAG, "%s（左红外 %d，右红外 %d，触摸 %d）", kStateName[state], ir_left_, ir_right_, touch_);
        }
    }

    void ReadSensors(uint32_t now, bool active) {
        ir_left_ = gpio_get_level(IR_LEFT_GPIO) == 0;
        ir_right_ = gpio_get_level(IR_RIGHT_GPIO) == 0;
        const bool raw = gpio_get_level(TOUCH_GPIO) == 1;
        if (raw != touch_raw_) {
            touch_raw_ = raw;
            touch_changed_at_ = now;
        }
        if (touch_raw_ != touch_ && now - touch_changed_at_ > 30) {
            touch_ = touch_raw_;
            if (touch_ && active) SetState(kPet);
        }
    }

    void Behave(uint32_t now) {
        if (state_ == kPet) {
            const uint32_t t = now - state_at_;
            SetTargets(pan_center_, tilt_center_ + ((t / 300) % 2 ? 6 : 0));
            if (t > 2000) SetState(kIdle);
            return;
        }
        if (ir_left_ != ir_right_) {
            last_side_ = ir_left_ ? -1 : 1;
            last_seen_at_ = now;
            SetState(kTrack);
            SetTargets(pan_center_ + last_side_ * kTrackSwing, tilt_center_ + kTrackLift);
            return;
        }
        if (ir_left_ && ir_right_) {
            last_seen_at_ = now;
            SetState(kTrack);
            SetTargets(pan_center_, tilt_center_ + kTrackLift);
            return;
        }
        if (state_ == kTrack && now - last_seen_at_ > 1200) SetState(kSearch);
        if (state_ == kSearch) {
            const uint32_t t = now - state_at_;
            const int sweep = (t / 900) % 2 ? 25 : -25;
            SetTargets(pan_center_ + (last_side_ ? last_side_ : 1) * sweep, tilt_center_);
            if (t > 5400) SetState(kIdle);
            return;
        }
        if (state_ != kTrack) {
            SetState(kIdle);
            SetTargets(pan_center_, tilt_center_);
        }
    }

    void Step(uint32_t now) {
        if (now - step_at_ < 15) return;
        step_at_ = now;
        bool moved = false;
        if (pan_cur_ != pan_tgt_) { pan_cur_ += pan_cur_ < pan_tgt_ ? 1 : -1; moved = true; }
        if (tilt_cur_ != tilt_tgt_) { tilt_cur_ += tilt_cur_ < tilt_tgt_ ? 1 : -1; moved = true; }
        if (enabled_ && moved) {
            Write(kPanChannel, AngleToDuty(pan_cur_));
            Write(kTiltChannel, AngleToDuty(tilt_cur_));
        }
    }

    void Loop() {
        while (true) {
            const uint32_t now = Now();
            const bool active = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
            ReadSensors(now, active);
            if (active) {
                if (!enabled_) {
                    Enable();
                    ESP_LOGI(TAG, "空闲，舵机开始动");
                }
                Behave(now);
            } else if (enabled_) {
                SetTargets(pan_cur_, tilt_cur_);  // 停在原地
                SetState(kIdle);
                Release();
                ESP_LOGI(TAG, "在听或在说，舵机停住、断开信号");
            }
            Step(now);
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
};
