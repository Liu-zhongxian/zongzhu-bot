#pragma once
// 小纸壳机器人的动作，照它的完整系统固件（S3源码/firmware/cardboard_bot_s3/cardboard_bot_s3.ino 第 06 步）：
// - 红外跟随：只遮一边就转过去（水平偏 35°）并抬头 8°；两边都遮就正对着抬头
// - 跟丢 1.2 s 后往最后看见的那边来回扫 ±25°（每 0.9 s 换向），5.4 s 还没有就回中
//   （宗主 2026-11-29 去掉了来回扫：实物上每次跟丢都要左右晃三下，看着像乱扭头；改成在原处多看 1.5 s 再慢慢回中）
// - 宗主加的红外防抖（2026-11-29）：读数稳定 100 ms 才算数，一个毛刺不会让它转头
// - 摸头（TTP223）点两下头：俯仰在中位和 +6° 之间每 0.3 s 换一次，2 s（宗主改成 +15°，6° 实物上看不出来，2026-11-28）
// - 舵机每 15 ms 向目标走 1°；水平 30–150°，俯仰 60–130°；SG90 脉宽 500–2400 us、50 Hz
// - 中位读原固件存在 NVS 的校准（命名空间 cbot：magic=0xCB0D、pan_c、tilt_c），没有就 90°
// 宗主加的（2026-11-12 你定）：只在空闲时动；一开始听或说就停在原地并断开舵机信号（不嗡嗡响、不被麦克风收进去），
// 回到空闲后从原地慢慢回中再接着跟随。
// 校准（2026-11-28，照原工具的"舵机校准"面板，网关页面上点）：进入校准后不管在不在对话都通电，
// 回到 90°、每次微调 1°、保存（写回原固件同一个 NVS cbot）、返回正常运行；急停断开两路舵机信号，恢复后才动。
// 网关调 [user] 工具 self.robot.calibrate（AI 看不到），返回当前状态和摸头次数（后端看得到触摸有没有收到）。

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>

#include <algorithm>
#include <mutex>
#include <string>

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

    // action: status | enter | default | custom | nudge | save | exit | stop | resume
    std::string Calibrate(const std::string& action, int dpan, int dtilt) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string error;
        if (action == "enter") {
            calibrating_ = true;
            SetTargets(kDefaultCenter, kDefaultCenter);  // 先复位到 90°
        } else if (action == "default" || action == "custom" || action == "nudge" || action == "save") {
            if (!calibrating_) {
                error = "先点进入校准";
            } else if (action == "default") {
                SetTargets(kDefaultCenter, kDefaultCenter);
            } else if (action == "custom") {
                SetTargets(pan_center_, tilt_center_);
            } else if (action == "nudge") {
                SetTargets(pan_tgt_ + dpan, tilt_tgt_ + dtilt);
            } else if (!SaveCalibration(pan_tgt_, tilt_tgt_)) {
                error = "写入 NVS 失败";
            }
        } else if (action == "exit") {
            calibrating_ = false;
            SetState(kIdle);
            SetTargets(pan_center_, tilt_center_);
        } else if (action == "stop") {
            stopped_ = true;
            Release();
            SetTargets(pan_cur_, tilt_cur_);
        } else if (action == "resume") {
            stopped_ = false;
        } else if (action != "status") {
            error = "不认识的操作 " + action;
        }
        ESP_LOGI(TAG, "校准 %s：目标 %d/%d，中位 %d/%d%s", action.c_str(), pan_tgt_, tilt_tgt_, pan_center_,
                 tilt_center_, stopped_ ? "，急停中" : "");
        char json[256];
        snprintf(json, sizeof(json),
                 "{\"mode\":\"%s\",\"stopped\":%s,\"pan\":%d,\"tilt\":%d,\"pan_center\":%d,\"tilt_center\":%d,"
                 "\"calibrated\":%s,\"touches\":%d,\"touch\":%s,\"ir_left\":%s,\"ir_right\":%s,\"error\":\"%s\"}",
                 calibrating_ ? "calibrate" : "normal", stopped_ ? "true" : "false", pan_tgt_, tilt_tgt_,
                 pan_center_, tilt_center_, calibrated_ ? "true" : "false", touches_, touch_ ? "true" : "false",
                 ir_left_ ? "true" : "false", ir_right_ ? "true" : "false", error.c_str());
        return json;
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
    static constexpr int kTrackSwing = 35, kTrackLift = 8, kPetNod = 15;
    static constexpr uint32_t kIrSettle = 100, kLostHold = 2700;  // 跟丢 1.2 s 进 SEARCH，再停 1.5 s

    enum State { kIdle, kTrack, kSearch, kPet };
    static constexpr const char* kStateName[] = {"IDLE", "TRACK", "SEARCH", "PET"};

    int pan_center_ = kDefaultCenter, tilt_center_ = kDefaultCenter;
    int pan_cur_, pan_tgt_, tilt_cur_, tilt_tgt_;
    bool enabled_ = false;
    bool ir_left_ = false, ir_right_ = false, touch_ = false, touch_raw_ = false;
    bool ir_left_raw_ = false, ir_right_raw_ = false;
    uint32_t ir_left_changed_at_ = 0, ir_right_changed_at_ = 0;
    uint32_t touch_changed_at_ = 0, state_at_ = 0, last_seen_at_ = 0, step_at_ = 0;
    int last_side_ = 0;  // -1 左，1 右
    State state_ = kIdle;
    bool calibrating_ = false, stopped_ = false, calibrated_ = false;
    int touches_ = 0;  // 开机以来摸到几次，给网关看
    std::mutex mutex_;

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
            calibrated_ = true;
        }
        nvs_close(nvs);
        ESP_LOGI(TAG, "中位：%d/%d（%s）", pan_center_, tilt_center_, magic == 0xCB0D ? "原固件的校准" : "默认");
    }

    bool SaveCalibration(int pan, int tilt) {
        nvs_handle_t nvs;
        if (nvs_open("cbot", NVS_READWRITE, &nvs) != ESP_OK) return false;
        bool ok = nvs_set_u32(nvs, "magic", 0xCB0D) == ESP_OK && nvs_set_i32(nvs, "pan_c", pan) == ESP_OK &&
                  nvs_set_i32(nvs, "tilt_c", tilt) == ESP_OK && nvs_commit(nvs) == ESP_OK;
        nvs_close(nvs);
        if (ok) {
            pan_center_ = pan;
            tilt_center_ = tilt;
            calibrated_ = true;
        }
        return ok;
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

    static void Debounce(bool raw, uint32_t now, bool& last_raw, uint32_t& changed_at, bool& value) {
        if (raw != last_raw) {
            last_raw = raw;
            changed_at = now;
        }
        if (value != last_raw && now - changed_at >= kIrSettle) value = last_raw;
    }

    void ReadSensors(uint32_t now, bool active) {
        Debounce(gpio_get_level(IR_LEFT_GPIO) == 0, now, ir_left_raw_, ir_left_changed_at_, ir_left_);
        Debounce(gpio_get_level(IR_RIGHT_GPIO) == 0, now, ir_right_raw_, ir_right_changed_at_, ir_right_);
        const bool raw = gpio_get_level(TOUCH_GPIO) == 1;
        if (raw != touch_raw_) {
            touch_raw_ = raw;
            touch_changed_at_ = now;
        }
        if (touch_raw_ != touch_ && now - touch_changed_at_ > 30) {
            touch_ = touch_raw_;
            if (touch_) {
                touches_++;
                ESP_LOGI(TAG, "摸到了（第 %d 次）", touches_);
            }
            if (touch_ && active) SetState(kPet);
        }
    }

    void Behave(uint32_t now) {
        if (state_ == kPet) {
            const uint32_t t = now - state_at_;
            SetTargets(pan_center_, tilt_center_ + ((t / 300) % 2 ? kPetNod : 0));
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
        if (state_ == kSearch) {  // 停在最后看见的方向，不来回扫
            if (now - last_seen_at_ <= kLostHold) return;
            SetState(kIdle);
        }
        if (state_ != kTrack) {
            SetState(kIdle);
            SetTargets(pan_center_, tilt_center_);
        }
    }

    void Step(uint32_t now) {
        if (!enabled_ || now - step_at_ < 15) return;  // 断电时不走，免得恢复时一下跳过去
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
            const bool idle = Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
            std::unique_lock<std::mutex> lock(mutex_);
            const bool active = idle && !calibrating_ && !stopped_;
            ReadSensors(now, active);
            if (stopped_) {
                // 急停：信号已断，什么都不做
            } else if (calibrating_) {
                if (!enabled_) Enable();  // 校准时对话中也通电
            } else if (active) {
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
            lock.unlock();
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
};
