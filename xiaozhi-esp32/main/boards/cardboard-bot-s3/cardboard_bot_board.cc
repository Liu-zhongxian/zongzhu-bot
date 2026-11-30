// 小纸壳机器人（ESP32-S3-DevKitC-1 N16R8）跑宗主：I2S 麦克风 + I2S 功放 + 1.3" SH1106 OLED，
// 照 bread-compact-wifi 的做法；舵机、红外、触摸的动作在 cardboard_robot.h。
#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/oled_display.h"
#include "mcp_server.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "zongzhu/ota_default.h"
#include "cardboard_robot.h"

#include <esp_log.h>
#include <string>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_sh1106.h>

#define TAG "CardboardBotBoard"

class CardboardBotBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t display_i2c_bus_;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    Display* display_ = nullptr;
    Button boot_button_;
    CardboardRobot* robot_ = nullptr;

    // 开机扫一遍 I2C（正着接、SDA/SCL 接反各一次），屏不亮时看日志分清是没接上还是接反、地址不对（2026-11-29）
    static void ScanI2c(gpio_num_t sda, gpio_num_t scl, const char* label) {
        i2c_master_bus_config_t config = {};
        config.i2c_port = (i2c_port_t)0;
        config.sda_io_num = sda;
        config.scl_io_num = scl;
        config.clk_source = I2C_CLK_SRC_DEFAULT;
        config.glitch_ignore_cnt = 7;
        config.flags.enable_internal_pullup = 1;
        i2c_master_bus_handle_t bus;
        if (i2c_new_master_bus(&config, &bus) != ESP_OK) return;
        std::string found;
        for (uint16_t addr = 0x08; addr < 0x78; addr++) {
            if (i2c_master_probe(bus, addr, 20) == ESP_OK) {
                char hex[8];
                snprintf(hex, sizeof(hex), " 0x%02X", addr);
                found += hex;
            }
        }
        i2c_del_master_bus(bus);
        ESP_LOGI(TAG, "I2C 扫描（%s，SDA=%d SCL=%d）：%s", label, sda, scl, found.empty() ? "没有设备回应" : found.c_str());
    }

    void InitializeDisplayI2c() {
        ScanI2c(DISPLAY_SDA_PIN, DISPLAY_SCL_PIN, "照接线");
        ScanI2c(DISPLAY_SCL_PIN, DISPLAY_SDA_PIN, "SDA/SCL 对调");
        i2c_master_bus_config_t bus_config = {
            .i2c_port = (i2c_port_t)0,
            .sda_io_num = DISPLAY_SDA_PIN,
            .scl_io_num = DISPLAY_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &display_i2c_bus_));
    }

    void InitializeSh1106Display() {
        esp_lcd_panel_io_i2c_config_t io_config = {
            .dev_addr = 0x3C,
            .scl_speed_hz = 400 * 1000,
            .control_phase_bytes = 1,
            .dc_bit_offset = 6,
            .lcd_cmd_bits = 8,
            .lcd_param_bits = 8,
            .on_color_trans_done = nullptr,
            .user_ctx = nullptr,
            .flags = {
                .dc_low_on_data = 0,
                .disable_control_phase = 0,
            },
        };
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(display_i2c_bus_, &io_config, &panel_io_));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.bits_per_pixel = 1;
        esp_lcd_panel_ssd1306_config_t ssd1306_config = {
            .height = static_cast<uint8_t>(DISPLAY_HEIGHT),
        };
        panel_config.vendor_config = &ssd1306_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_sh1106(panel_io_, &panel_config, &panel_));

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        if (esp_lcd_panel_init(panel_) != ESP_OK) {
            ESP_LOGE(TAG, "OLED 初始化失败，没屏也照常对话");
            display_ = new NoDisplay();
            return;
        }
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, false));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));
        display_ = new OledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
    }

    // 网关页面的舵机校准用（[user] 工具，AI 看不到），见 cardboard_robot.h 开头
    void InitializeTools() {
        McpServer::GetInstance().AddUserOnlyTool(
            "self.robot.calibrate",
            "Servo calibration for the gateway page. action: status, enter, default, custom, nudge, save, exit, "
            "stop, resume; pan/tilt: degrees for nudge.",
            PropertyList({Property("action", kPropertyTypeString),
                          Property("pan", kPropertyTypeInteger, 0, -10, 10),
                          Property("tilt", kPropertyTypeInteger, 0, -10, 10)}),
            [this](const PropertyList& properties) -> ReturnValue {
                return robot_->Calibrate(properties["action"].value<std::string>(),
                                         properties["pan"].value<int>(), properties["tilt"].value<int>());
            });
    }

public:
    CardboardBotBoard() : boot_button_(BOOT_BUTTON_GPIO) {
        SeedDefaultOtaUrl();
        robot_ = new CardboardRobot();  // 先把舵机信号拉低，上电不乱转
        InitializeDisplayI2c();
        InitializeSh1106Display();
        InitializeButtons();
        robot_->Start();
        InitializeTools();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
            AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
};

DECLARE_BOARD(CardboardBotBoard);
