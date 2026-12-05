#include "wifi_board.h"
#include "codecs/es8311_audio_codec.h"
#include "display/lcd_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "i2c_device.h"
#include "settings.h"
#include "globy_bridge.h"
#include "globy_host_if.h"
#include <esp_timer.h>
#ifdef CONFIG_SD_CARD_MMC_INTERFACE
#include "sdmmc.h"
#elif defined(CONFIG_SD_CARD_SPI_INTERFACE)
#include "sdspi.h"
#endif

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include "led/single_led.h"
#include "assets/lang_config.h"
#include "esp_lcd_panel_gc9301.h"
#include "esp_lcd_panel_jd9853.h"

#include "power_save_timer.h"
#include "power_manager.h"
#include "power_controller.h"
#include "gpio_manager.h"
#include <driver/rtc_io.h>
#include <esp_sleep.h>

#define BOARD_TAG "JiuchuanDevBoard"
#define __USER_GPIO_PWRDOWN__

namespace {
constexpr int kLcdDriverGc9301 = 1;
constexpr int kLcdDriverJd9853 = 2;
constexpr int kDefaultLcdDriver = LCD_DRIVER_TYPE;

int ResolveJiuchuanLcdDriverType() {
    Settings settings("display", false);
    int driver = settings.GetInt("lcd_driver", kDefaultLcdDriver);
    if (driver != kLcdDriverGc9301 && driver != kLcdDriverJd9853) {
        driver = kDefaultLcdDriver;
    }
    return driver;
}
}  // namespace

#ifdef CONFIG_JIUCHUAN_S3_V2
#include "codecs/box_audio_codec.h"

class JiuchuanAudioCodec : public BoxAudioCodec {
private:
    gpio_num_t pa_pin_;
    bool pa_initialized_;

public:
    JiuchuanAudioCodec(i2c_master_bus_handle_t i2c_bus,
                       int input_sample_rate, int output_sample_rate,
                       gpio_num_t mclk, gpio_num_t bclk, gpio_num_t ws,
                       gpio_num_t dout, gpio_num_t din,
                       gpio_num_t pa_pin,
                       uint8_t es8311_addr, uint8_t es7210_addr,
                       bool input_reference)
        : BoxAudioCodec(i2c_bus, input_sample_rate, output_sample_rate,
                        mclk, bclk, ws, dout, din,
                        GPIO_NUM_NC,
                        es8311_addr, es7210_addr, input_reference),
          pa_pin_(pa_pin),
          pa_initialized_(false) {
        ESP_LOGI(BOARD_TAG, "JiuchuanAudioCodec initialized (ES8311+ES7210)");
    }

    virtual void EnableOutput(bool enable) override {
        if (!pa_initialized_ && pa_pin_ != GPIO_NUM_NC) {
            gpio_reset_pin(pa_pin_);
            gpio_config_t io_conf = {};
            io_conf.intr_type = GPIO_INTR_DISABLE;
            io_conf.mode = GPIO_MODE_OUTPUT;
            io_conf.pin_bit_mask = (1ULL << pa_pin_);
            io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
            io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
            gpio_config(&io_conf);
            pa_initialized_ = true;
            ESP_LOGI(BOARD_TAG, "PA pin GPIO%d initialized (lazy init)", pa_pin_);
        }
        BoxAudioCodec::EnableOutput(enable);
        if (pa_pin_ != GPIO_NUM_NC) {
            gpio_set_level(pa_pin_, enable ? 1 : 0);
        }
    }
};
#endif

// 自定义LCD显示器类，用于圆形屏幕适配
class CustomLcdDisplay : public SpiLcdDisplay
{
public:
    CustomLcdDisplay(esp_lcd_panel_io_handle_t io_handle,
                     esp_lcd_panel_handle_t panel_handle,
                     int width,
                     int height,
                     int offset_x,
                     int offset_y,
                     bool mirror_x,
                     bool mirror_y,
                     bool swap_xy)
        : SpiLcdDisplay(io_handle, panel_handle, width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy)
    {
        // Note: UI customization should be done in SetupUI(), not in constructor
        // to ensure lvgl objects are created before accessing them
    }

    virtual void SetupUI() override {
        // Call parent SetupUI() first to create all lvgl objects
        SpiLcdDisplay::SetupUI();

        DisplayLockGuard lock(this);

        // 状态栏容器适配
        lv_obj_set_style_pad_left(top_bar_, LV_HOR_RES * 0.12, 0);  // 左侧填充12%
        lv_obj_set_style_pad_right(top_bar_, LV_HOR_RES * 0.12, 0); // 右侧填充12%
        if (status_label_) {
            lv_obj_set_width(status_label_, LV_HOR_RES * 0.50);
            lv_label_set_long_mode(status_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
            lv_obj_align(status_label_, LV_ALIGN_CENTER, 0, 0);
        }
        if (notification_label_) {
            lv_obj_set_width(notification_label_, LV_HOR_RES * 0.50);
            lv_label_set_long_mode(notification_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
            lv_obj_align(notification_label_, LV_ALIGN_CENTER, 0, 0);
        }
        // 表情容器上移适配
        lv_obj_align(emoji_box_, LV_ALIGN_CENTER, 0, -34);          // 向上偏移34
        // 消息栏适配：抬高避开底部圆角
        if (bottom_bar_) {
            lv_obj_set_style_pad_left(bottom_bar_, 18, 0);
            lv_obj_set_style_pad_right(bottom_bar_, 18, 0);
            lv_obj_align(bottom_bar_, LV_ALIGN_BOTTOM_MID, 0, -36);
        }
        if (chat_message_label_) {
            lv_obj_set_width(chat_message_label_, LV_HOR_RES - 36);
        }
    }
};

class JiuchuanDevBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t codec_i2c_bus_;
    Button boot_button_;
    Button pwr_button_;
    Button wifi_button;
    Button cmd_button;
    LcdDisplay* display_;
    PowerSaveTimer* power_save_timer_;
    PowerManager* power_manager_;
    esp_lcd_panel_io_handle_t panel_io = NULL;
    esp_lcd_panel_handle_t panel = NULL;
    std::atomic<int> volume_hold_direction_{0};
    std::atomic<bool> volume_hold_task_running_{false};
    std::atomic<bool> wifi_long_pressed_{false};
    std::atomic<bool> cmd_long_pressed_{false};
    std::atomic<int64_t> wifi_press_down_us_{0};
    std::atomic<int64_t> cmd_press_down_us_{0};
    std::atomic<bool> wifi_is_down_{false};
    std::atomic<bool> startup_prompt_active_{true};
    std::atomic<bool> cmd_is_down_{false};

    // 音量映射函数：将内部音量(0-80)映射为显示音量(0-100%)
    int MapVolumeForDisplay(int internal_volume) {
        // 确保输入在有效范围内
        if (internal_volume < 0) internal_volume = 0;
        if (internal_volume > 80) internal_volume = 80;
        
        // 将0-80映射到0-100
        // 公式: 显示音量 = (内部音量 / 80) * 100
        return (internal_volume * 100) / 80;
    }

    void ShowVolumeNotification(int previous_volume, int current_volume) {
        const int display_volume = MapVolumeForDisplay(current_volume);
        char notification[24];
        if (current_volume <= 0) {
            std::snprintf(notification, sizeof(notification), "%s", globy::Tr("Vol 0%", "Âm lượng 0%"));
        } else if (current_volume > previous_volume) {
            std::snprintf(notification, sizeof(notification), globy::Tr("Vol +%d%%", "Âm lượng +%d%%"), display_volume);
        } else if (current_volume < previous_volume) {
            std::snprintf(notification, sizeof(notification), globy::Tr("Vol -%d%%", "Âm lượng -%d%%"), display_volume);
        } else {
            std::snprintf(notification, sizeof(notification), globy::Tr("Vol %d%%", "Âm lượng %d%%"), display_volume);
        }
        GetDisplay()->ShowNotification(notification);
    }

    void StartContinuousVolumeAdjust(int direction) {
        if (direction == 0) return;
        volume_hold_direction_.store(direction);
        if (volume_hold_task_running_.exchange(true)) return;
        xTaskCreatePinnedToCore(
            [](void* arg) {
                auto* board = static_cast<JiuchuanDevBoard*>(arg);
                while (true) {
                    int dir = board->volume_hold_direction_.load();
                    if (dir == 0) break;
                    if (!globy::GlobyBridge::GetInstance().IsMediaActive()) {
                        break;
                    }
                    auto codec = board->GetAudioCodec();
                    int previous_vol = codec->output_volume();
                    int current_vol = previous_vol + (dir > 0 ? 4 : -4);
                    if (current_vol < 0) current_vol = 0;
                    if (current_vol > 80) current_vol = 80;
                    if (current_vol != previous_vol) {
                        codec->SetOutputVolume(current_vol);
                        board->ShowVolumeNotification(previous_vol, current_vol);
                    }
                    vTaskDelay(pdMS_TO_TICKS(180));
                }
                board->volume_hold_direction_.store(0);
                board->volume_hold_task_running_.store(false);
                vTaskDelete(nullptr);
            },
            "vol_hold_task", 3072, this, 3, nullptr, tskNO_AFFINITY);
    }

    void StopContinuousVolumeAdjust() {
        volume_hold_direction_.store(0);
    }
    
    void InitializePowerManager() {
#ifdef CONFIG_JIUCHUAN_S3_V2
        power_manager_ = new PowerManager(VBUS_ADC_GPIO);
#else
        power_manager_ = new PowerManager(PWR_ADC_GPIO);
#endif
        power_manager_->OnChargingStatusChanged([this](bool is_charging) {
            Application::GetInstance().Schedule([this, is_charging]() {
                if (power_save_timer_) {
                    Settings pwr_s("power", false);
                    Settings wifi_s("wifi", false);
                    bool save_en = pwr_s.GetBool("save_en", wifi_s.GetBool("sleep_mode", true));
                    power_save_timer_->SetEnabled(!is_charging && save_en);
                }
                if (auto* disp = GetDisplay()) {
                    disp->UpdateStatusBar(true);
                }
            });
        });
    }

    void InitializePowerSaveTimer() {
        #ifndef __USER_GPIO_PWRDOWN__
        RTC_DATA_ATTR static bool long_press_occurred = false;
        esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
        if (cause == ESP_SLEEP_WAKEUP_EXT0) {
            ESP_LOGI(TAG, "Wake up by EXT0");
            const int64_t start = esp_timer_get_time();
            ESP_LOGI(TAG, "esp_sleep_get_wakeup_cause");
            while (gpio_get_level(PWR_BUTTON_GPIO) == 0) {
                if (esp_timer_get_time() - start > 3000000) {
                    long_press_occurred = true;
                    break;
                }
                vTaskDelay(100 / portTICK_PERIOD_MS);
            }
            
            if (long_press_occurred) {
                ESP_LOGI(TAG, "Long press wakeup");
                long_press_occurred = false;
            } else {
                ESP_LOGI(TAG, "Short press, return to sleep");
                ESP_ERROR_CHECK(esp_sleep_enable_ext0_wakeup(PWR_BUTTON_GPIO, 0));
                ESP_ERROR_CHECK(rtc_gpio_pullup_en(PWR_BUTTON_GPIO));  // 内部上拉
                ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(PWR_BUTTON_GPIO));
                esp_deep_sleep_start();
            }
        }
        #endif
        //一分钟进入浅睡眠，5分钟进入深睡眠关机
        Settings pwr_s("power", false);
        Settings wifi_s("wifi", false);
        bool save_en = pwr_s.GetBool("save_en", wifi_s.GetBool("sleep_mode", true));
        int off_sec = pwr_s.GetInt("off_sec", 30 * 60);
        if (off_sec < 60) off_sec = 30 * 60;
        power_save_timer_ = new PowerSaveTimer(-1, (60 * 5), save_en ? off_sec : -1);
        // power_save_timer_ = new PowerSaveTimer(-1, 6, 10);//test
        power_save_timer_->OnEnterSleepMode([this]() {
            GetBacklight()->SetBrightness(0);
            GetDisplay()->SetPowerSaveMode(true);
            if (panel) {
                esp_lcd_panel_disp_on_off(panel, false);
                esp_lcd_panel_disp_sleep(panel, true);
            }
        });
        power_save_timer_->OnExitSleepMode([this]() {
            if (panel) {
                esp_lcd_panel_disp_sleep(panel, false);
                esp_lcd_panel_disp_on_off(panel, true);
            }
            GetDisplay()->SetPowerSaveMode(false);
            GetBacklight()->RestoreBrightness();
#if defined(CONFIG_SD_CARD_MMC_INTERFACE) || defined(CONFIG_SD_CARD_SPI_INTERFACE)
        globy::GlobyBridge::GetInstance().SetSdCard(GetSdCard());
#endif
        });
        power_save_timer_->OnShutdownRequest([this]() {
            ESP_LOGI(TAG, "Shutting down");
#ifdef CONFIG_JIUCHUAN_S3_V2
            power_manager_->Shutdown();
#else
            #ifndef __USER_GPIO_PWRDOWN__
            ESP_ERROR_CHECK(esp_sleep_enable_ext0_wakeup(PWR_BUTTON_GPIO, 0));
            ESP_ERROR_CHECK(rtc_gpio_pullup_en(PWR_BUTTON_GPIO));  // 内部上拉
            ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(PWR_BUTTON_GPIO));

            esp_lcd_panel_disp_on_off(panel, false); //关闭显示
            esp_deep_sleep_start();
            #else
            rtc_gpio_set_level(PWR_EN_GPIO, 0);
            rtc_gpio_hold_dis(PWR_EN_GPIO);
            #endif
#endif
        });
        power_save_timer_->SetEnabled(save_en);
    }

    void InitializeI2c() {
        // Initialize I2C peripheral
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = (i2c_port_t)1,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &codec_i2c_bus_));

    }

    void InitializeButtons() {
        static bool pwrbutton_unreleased = false;

        // 配置GPIO
        ESP_LOGI(TAG, "Configuring power button GPIO");
#ifdef CONFIG_JIUCHUAN_S3_V2
        gpio_config_t io_conf = {
            .pin_bit_mask = (1ULL << GPIO_NUM_3),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&io_conf));
#else
        GpioManager::Config(GPIO_NUM_3, GpioManager::GpioMode::INPUT_PULLDOWN);
#endif
        vTaskDelay(pdMS_TO_TICKS(2));
        if (gpio_get_level(GPIO_NUM_3) == 1) {
            pwrbutton_unreleased = true;
        }

        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                if (globy::GlobyBridge::GetInstance().OnPowerClick()) {
                    return;
                }
                Application::GetInstance().ToggleChatState();
            });
        });
        pwr_button_.OnDoubleClick([this]() {
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                globy::GlobyBridge::GetInstance().OnPowerDoubleClick();
            });
        });

        // 检查电源按钮初始状态
        ESP_LOGI(TAG, "Power button initial state: %d", GpioManager::GetLevel(PWR_BUTTON_GPIO));

        // 高电平有效长按关机逻辑
        pwr_button_.OnPressDown([this]() {
            pwrbutton_unreleased = false;
        });
        pwr_button_.OnLongPress([this]() {
            if (pwrbutton_unreleased) {
                ESP_LOGI(TAG, "开机后电源键未松开,取消关机");
                return;
            }
            // Run 500ms high-active debounce off the main task to avoid blocking UI/audio
            xTaskCreate([](void* arg) {
                auto* self = static_cast<JiuchuanDevBoard*>(arg);
                ESP_LOGI(TAG, "Power button long press detected (high-active)");
                for (int i = 0; i < 5; i++) {
                    if (pwrbutton_unreleased || GpioManager::GetLevel(PWR_BUTTON_GPIO) == 0) {
                        ESP_LOGW(TAG, "Power button inactive during confirmation - abort shutdown");
                        vTaskDelete(nullptr);
                        return;
                    }
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                Application::GetInstance().Schedule([self]() {
                    ESP_LOGI(TAG, "Confirmed power button pressed - initiating shutdown");
#ifdef CONFIG_JIUCHUAN_S3_V2
                    if (self->panel) {
                        esp_lcd_panel_disp_on_off(self->panel, false);
                        esp_lcd_panel_disp_sleep(self->panel, true);
                    }
                    self->power_manager_->Shutdown();
#else
                    self->power_manager_->SetPowerState(PowerState::SHUTDOWN);
#endif
                });
                vTaskDelete(nullptr);
            }, "pwr_debounce", 3072, this, 3, nullptr);
        });

        pwr_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                auto& app = Application::GetInstance();
                auto current_state = app.GetDeviceState();

                if (current_state == kDeviceStateIdle) {
                    if (globy::GlobyBridge::GetInstance().OnPowerClick()) {
                        return;
                    }
                    app.ToggleChatState();
                    return;
                }

                if (current_state == kDeviceStateListening ||
                    current_state == kDeviceStateSpeaking ||
                    current_state == kDeviceStateNotifying) {
                    app.ToggleChatState();
                }
            });
        });

        // 电源键三击：重置WiFi
        pwr_button_.OnMultipleClick([this]() {
            ESP_LOGI(TAG, "Power button triple click: 重置WiFi");
            power_save_timer_->WakeUp();
            EnterWifiConfigMode();
        }, 3);

        wifi_button.OnPressDown([this]() {
            if (startup_prompt_active_.load()) return;
            wifi_press_down_us_.store(esp_timer_get_time());
            wifi_long_pressed_.store(false);
            wifi_is_down_.store(true);
        });
        wifi_button.OnPressUp([this]() {
            StopContinuousVolumeAdjust();
            if (!wifi_is_down_.exchange(false) || startup_prompt_active_.load()) return;
            if (wifi_long_pressed_.exchange(false)) return;
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                if (globy::GlobyBridge::GetInstance().OnVolumeClick(+1)) {
                    return;
                }
                auto codec = GetAudioCodec();
                int previous_vol = codec->output_volume();
                int current_vol = (previous_vol + 8 > 80) ? 80 : previous_vol + 8;
                codec->SetOutputVolume(current_vol);
                ShowVolumeNotification(previous_vol, current_vol);
            });
        });
        wifi_button.OnLongPress([this]() {
            if (startup_prompt_active_.load() || !wifi_is_down_.load()) return;
            wifi_long_pressed_.store(true);
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                if (!wifi_is_down_.load()) return;
                if (globy::GlobyBridge::GetInstance().IsMediaActive()) {
                    StartContinuousVolumeAdjust(+1);
                } else {
                    globy::GlobyBridge::GetInstance().OnVolumeLongPress(+1);
                }
            });
        });

        cmd_button.OnPressDown([this]() {
            if (startup_prompt_active_.load()) return;
            cmd_press_down_us_.store(esp_timer_get_time());
            cmd_long_pressed_.store(false);
            cmd_is_down_.store(true);
        });
        cmd_button.OnPressUp([this]() {
            StopContinuousVolumeAdjust();
            if (!cmd_is_down_.exchange(false) || startup_prompt_active_.load()) return;
            if (cmd_long_pressed_.exchange(false)) return;
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                if (globy::GlobyBridge::GetInstance().OnVolumeClick(-1)) {
                    return;
                }
                auto codec = GetAudioCodec();
                int previous_vol = codec->output_volume();
                int current_vol = (previous_vol - 8 < 0) ? 0 : previous_vol - 8;
                codec->SetOutputVolume(current_vol);
                ShowVolumeNotification(previous_vol, current_vol);
            });
        });
        cmd_button.OnLongPress([this]() {
            if (startup_prompt_active_.load() || !cmd_is_down_.load()) return;
            cmd_long_pressed_.store(true);
            auto& app = Application::GetInstance();
            app.Schedule([this]() {
                power_save_timer_->WakeUp();
                if (!cmd_is_down_.load()) return;
                if (globy::GlobyBridge::GetInstance().IsMediaActive()) {
                    StartContinuousVolumeAdjust(-1);
                } else {
                    globy::GlobyBridge::GetInstance().OnVolumeLongPress(-1);
                }
            });
        });
    }

    void MaybeForceOldLcdDriverByBootKey() {
        gpio_config_t io_conf = {};
        io_conf.intr_type = GPIO_INTR_DISABLE;
        io_conf.mode = GPIO_MODE_INPUT;
        io_conf.pin_bit_mask = (1ULL << CMD_BUTTON_GPIO) | (1ULL << WIFI_BUTTON_GPIO);
        io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        gpio_config(&io_conf);

        const int hold_ms = 3500;
        const int step_ms = 100;
        int pressed_ms = 0;
        while (pressed_ms < hold_ms) {
            const bool cmd_pressed = (gpio_get_level(CMD_BUTTON_GPIO) == 0);
            const bool wifi_pressed = (gpio_get_level(WIFI_BUTTON_GPIO) == 0);
            if (!cmd_pressed && !wifi_pressed) {
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(step_ms));
            pressed_ms += step_ms;
        }

        Settings display_settings("display", true);
        display_settings.SetInt("lcd_driver", kLcdDriverGc9301);
        ESP_LOGW(BOARD_TAG, "Boot key rescue: force lcd_driver=%d (GC9301)", kLcdDriverGc9301);
    }

    void ResetPanelHandles() {
        if (panel != nullptr) {
            esp_lcd_panel_del(panel);
            panel = nullptr;
        }
        if (panel_io != nullptr) {
            esp_lcd_panel_io_del(panel_io);
            panel_io = nullptr;
        }
    }

    bool InitializeGC9301Display() {
        ResetPanelHandles();
        ESP_LOGI(BOARD_TAG, "Install GC9301/GC9309NA panel IO");
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.sclk_io_num = DISPLAY_SPI_SCK_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        esp_err_t err = spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(BOARD_TAG, "GC9301: spi_bus_initialize failed: %s", esp_err_to_name(err));
            return false;
        }

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = 3;
        io_config.pclk_hz = 80 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        err = esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io);
        if (err != ESP_OK) {
            ESP_LOGE(BOARD_TAG, "GC9301: new_panel_io_spi failed: %s", esp_err_to_name(err));
            return false;
        }

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
        panel_config.bits_per_pixel = 16;
        err = esp_lcd_new_panel_gc9309na(panel_io, &panel_config, &panel);
        if (err != ESP_OK) {
            ESP_LOGE(BOARD_TAG, "GC9301: new_panel_gc9309na failed: %s", esp_err_to_name(err));
            ResetPanelHandles();
            return false;
        }

        err = esp_lcd_panel_reset(panel);
        if (err != ESP_OK) {
            ResetPanelHandles();
            return false;
        }
        err = esp_lcd_panel_init(panel);
        if (err != ESP_OK) {
            ResetPanelHandles();
            return false;
        }
        esp_lcd_panel_invert_color(panel, false);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        display_ = new CustomLcdDisplay(panel_io, panel,
                                        DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
                                        DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        return true;
    }

    bool InitializeJd9853Display() {
        ResetPanelHandles();
        ESP_LOGI(BOARD_TAG, "Install JD9853 panel IO");
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.sclk_io_num = DISPLAY_SPI_SCK_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        esp_err_t err = spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(BOARD_TAG, "JD9853: spi_bus_initialize failed: %s", esp_err_to_name(err));
            return false;
        }

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 80 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        err = esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io);
        if (err != ESP_OK) {
            ESP_LOGE(BOARD_TAG, "JD9853: new_panel_io_spi failed: %s", esp_err_to_name(err));
            return false;
        }

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
        panel_config.bits_per_pixel = 16;
        err = esp_lcd_new_panel_jd9853(panel_io, &panel_config, &panel);
        if (err != ESP_OK) {
            ESP_LOGE(BOARD_TAG, "JD9853: new_panel_jd9853 failed: %s", esp_err_to_name(err));
            ResetPanelHandles();
            return false;
        }

        err = esp_lcd_panel_reset(panel);
        if (err != ESP_OK) {
            ResetPanelHandles();
            return false;
        }
        err = esp_lcd_panel_init(panel);
        if (err != ESP_OK) {
            ResetPanelHandles();
            return false;
        }
        esp_lcd_panel_invert_color(panel, false);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, false, false);
        display_ = new CustomLcdDisplay(panel_io, panel,
                                        DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
                                        false, false, DISPLAY_SWAP_XY);
        return true;
    }

public:
    JiuchuanDevBoard() :
        boot_button_(BOOT_BUTTON_GPIO),
        pwr_button_(PWR_BUTTON_GPIO, true, 1500, 180),
        wifi_button(WIFI_BUTTON_GPIO, false, 450),
        cmd_button(CMD_BUTTON_GPIO, false, 450) {

        MaybeForceOldLcdDriverByBootKey();
        InitializeI2c();
        InitializePowerManager();
        InitializePowerSaveTimer();
        InitializeButtons();
        const int lcd_driver = ResolveJiuchuanLcdDriverType();
        bool ok = false;
        if (lcd_driver == kLcdDriverJd9853) {
            ESP_LOGI(BOARD_TAG, "Using LCD driver: JD9853");
            ok = InitializeJd9853Display();
            if (!ok) {
                ok = InitializeGC9301Display();
            }
        } else {
            ESP_LOGI(BOARD_TAG, "Using LCD driver: GC9301/GC9309NA");
            ok = InitializeGC9301Display();
            if (!ok) {
                ok = InitializeJd9853Display();
            }
        }
        if (!ok) {
            ESP_LOGE(BOARD_TAG, "Both LCD drivers failed to initialize");
            abort();
        }
        GetBacklight()->RestoreBrightness();
#if defined(CONFIG_SD_CARD_MMC_INTERFACE) || defined(CONFIG_SD_CARD_SPI_INTERFACE)
        globy::GlobyBridge::GetInstance().SetSdCard(GetSdCard());
#endif

    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual AudioCodec* GetAudioCodec() override {
#ifdef CONFIG_JIUCHUAN_S3_V2
        static JiuchuanAudioCodec audio_codec(
            codec_i2c_bus_,
            AUDIO_INPUT_SAMPLE_RATE,
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK,
            AUDIO_I2S_GPIO_BCLK,
            AUDIO_I2S_GPIO_WS,
            AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN,
            AUDIO_CODEC_ES8311_ADDR,
            AUDIO_CODEC_ES7210_ADDR,
            AUDIO_INPUT_REFERENCE);
#else
        static Es8311AudioCodec audio_codec(
            codec_i2c_bus_, 
            I2C_NUM_0, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR);
#endif
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
    
    virtual Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        charging = power_manager_->IsCharging();
        discharging = power_manager_->IsDischarging();
        level = power_manager_->GetBatteryLevel();
        return true;
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }

    virtual StartupAction PromptStartupAction() override {
        startup_prompt_active_.store(true);
        struct StartupPromptGuard {
            std::atomic<bool>& flag;
            ~StartupPromptGuard() { flag.store(false); }
        } startup_guard{startup_prompt_active_};

        auto display = GetDisplay();
        if (display) {
            display->SetStatus(globy::Tr("Booting...", "Đang khởi động..."));
            display->SetChatMessage("system", globy::Tr("Vol-: Wi-Fi Setup | Vol+: Offline", "Vol-: Cài Wi-Fi | Vol+: Offline"));
        }

        // Wait up to 3.5 seconds for Vol+ (Offline) or Vol- (Wi-Fi Config)
        int triggered_mode = 0; // 0 = none, 1 = offline (Vol+), 2 = wifi config (Vol-)
        for (int i = 0; i < 35; ++i) {
            if (GpioManager::GetLevel(WIFI_BUTTON_GPIO) == 0) { // Vol+
                triggered_mode = 1;
                break;
            }
            if (GpioManager::GetLevel(CMD_BUTTON_GPIO) == 0) { // Vol-
                triggered_mode = 2;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        if (triggered_mode == 0) {
            if (display) {
                display->SetChatMessage("system", "");
            }
            return StartupAction::kNormal;
        }

        if (triggered_mode == 2) {
            while (GpioManager::GetLevel(CMD_BUTTON_GPIO) == 0) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (display) {
                display->SetChatMessage("system", "");
            }
            force_wifi_config_ = true;
            return StartupAction::kWifiConfig;
        }

        // Vol+ pressed -> confirm Offline Mode
        if (display) {
            display->SetStatus(globy::Tr("Offline?", "Chế độ Offline?"));
            display->SetChatMessage("system", globy::Tr("Offline Mode?\nVol+: Yes   Vol-: No", "Vào Offline?\nVol+: Có   Vol-: Không"));
        }
        while (GpioManager::GetLevel(WIFI_BUTTON_GPIO) == 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        while (true) {
            if (GpioManager::GetLevel(WIFI_BUTTON_GPIO) == 0) {
                while (GpioManager::GetLevel(WIFI_BUTTON_GPIO) == 0) vTaskDelay(pdMS_TO_TICKS(10));
                if (display) display->SetChatMessage("system", "");
                return StartupAction::kOffline;
            }
            if (GpioManager::GetLevel(CMD_BUTTON_GPIO) == 0) {
                while (GpioManager::GetLevel(CMD_BUTTON_GPIO) == 0) vTaskDelay(pdMS_TO_TICKS(10));
                if (display) display->SetChatMessage("system", "");
                return StartupAction::kNormal;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    virtual bool RequestShutdown() override {
        ESP_LOGI(BOARD_TAG, "RequestShutdown: powering off");
        if (panel) {
            esp_lcd_panel_disp_on_off(panel, false);
        }
#ifdef CONFIG_JIUCHUAN_S3_V2
        if (power_manager_) {
            power_manager_->Shutdown();
        }
#elif defined(__USER_GPIO_PWRDOWN__)
        rtc_gpio_set_level(PWR_EN_GPIO, 0);
        rtc_gpio_hold_dis(PWR_EN_GPIO);
        esp_deep_sleep_start();
#else
        esp_deep_sleep_start();
#endif
        return true;
    }

    virtual void ApplyPowerSaveSettings() override {
        if (!power_save_timer_) return;
        Settings pwr_s("power", false);
        Settings wifi_s("wifi", false);
        bool save_en = pwr_s.GetBool("save_en", wifi_s.GetBool("sleep_mode", true));
        int off_sec = pwr_s.GetInt("off_sec", 30 * 60);
        if (off_sec < 60) off_sec = 30 * 60;
        power_save_timer_->SetShutdownTimeout(save_en ? off_sec : -1);
        power_save_timer_->SetEnabled(save_en);
        power_save_timer_->WakeUp();
    }

#ifdef CONFIG_SD_CARD_MMC_INTERFACE
    SdCard* GetSdCard() {
#ifdef CARD_SDMMC_BUS_WIDTH_4BIT
        static SdMMC sdmmc(CARD_SDMMC_CLK_GPIO,
                           CARD_SDMMC_CMD_GPIO,
                           CARD_SDMMC_D0_GPIO,
                           CARD_SDMMC_D1_GPIO,
                           CARD_SDMMC_D2_GPIO,
                           CARD_SDMMC_D3_GPIO);
#else
        static SdMMC sdmmc(CARD_SDMMC_CLK_GPIO,
                           CARD_SDMMC_CMD_GPIO,
                           CARD_SDMMC_D0_GPIO);
#endif
        static bool s_inited = false;
        if (!s_inited) {
            s_inited = true;
            if (sdmmc.Initialize() != ESP_OK) {
                ESP_LOGW(BOARD_TAG, "SDMMC Initialize failed (no card inserted?)");
            }
        }
        return &sdmmc;
    }
#endif
#ifdef CONFIG_SD_CARD_SPI_INTERFACE
    SdCard* GetSdCard() {
        static SdSPI sdspi(CARD_SPI_MISO_GPIO,
                           CARD_SPI_MOSI_GPIO,
                           CARD_SPI_SCLK_GPIO,
                           CARD_SPI_CS_GPIO);
        static bool s_inited = false;
        if (!s_inited) {
            s_inited = true;
            if (sdspi.Initialize() != ESP_OK) {
                ESP_LOGW(BOARD_TAG, "SDSPI Initialize failed (no card inserted?)");
            }
        }
        return &sdspi;
    }
#endif
};

DECLARE_BOARD(JiuchuanDevBoard);
