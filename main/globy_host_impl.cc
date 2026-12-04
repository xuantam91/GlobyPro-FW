#include "globy_host_impl.h"
#include "globy_host_if.h"
#include "globy_bridge.h"
#include "esp32_music.h"

#include "application.h"
#include "board.h"
#include "audio_codec.h"
#include "display.h"
#include "lvgl_theme.h"
#include "mcp_server.h"
#include "settings.h"
#include "system_info.h"
#include "wifi_board.h"
#include "wifi_manager.h"
#include "ssid_manager.h"
#include "sd_card.h"
#include "assets/lang_config.h"

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_system.h>
#include <esp_vfs_fat.h>
#include <driver/usb_serial_jtag.h>
#include <lvgl.h>

extern "C" {
    extern const lv_font_t BUILTIN_TEXT_FONT;
    extern const lv_font_t BUILTIN_ICON_FONT;
}

namespace globy {

class GlobyHostImpl final : public IGlobyHost {
public:
    void Schedule(std::function<void()> task) override {
        Application::GetInstance().Schedule(std::move(task));
    }

    Display* GetDisplay() override {
        return Board::GetInstance().GetDisplay();
    }

    NetworkInterface* GetNetwork() override {
        return Board::GetInstance().GetNetwork();
    }

    SdCard* GetSdCard() override {
        return GlobyBridge::GetInstance().GetSdCard();
    }

    std::string GetDeviceMac() const override {
        return SystemInfo::GetMacAddress();
    }

    std::string GetBoardType() const override {
        return BOARD_TYPE;
    }

    std::string GetBoardModelName() const override {
#if defined(CONFIG_JIUCHUAN_S3_V2)
        return "Globy Duo";
#else
        return "Globy Pro";
#endif
    }

    std::string GetFirmwareVersion() const override {
        auto* desc = esp_app_get_description();
        return desc ? std::string(desc->version) : "2.6.0";
    }

    std::string GetWifiIp() const override {
        auto& wm = WifiManager::GetInstance();
        return wm.IsConnected() ? wm.GetIpAddress() : "";
    }

    std::string GetWifiSsid() const override {
        auto& wm = WifiManager::GetInstance();
        return wm.IsConnected() ? wm.GetSsid() : "";
    }

    bool LockDisplay(int timeout_ms) override {
        return lvgl_port_lock(timeout_ms > 0 ? timeout_ms : 30000);
    }

    void UnlockDisplay() override {
        lvgl_port_unlock();
    }

    int GetDisplayWidth() const override {
        auto* d = Board::GetInstance().GetDisplay();
        return d ? d->width() : 240;
    }

    int GetDisplayHeight() const override {
        auto* d = Board::GetInstance().GetDisplay();
        return d ? d->height() : 240;
    }

    void GetFonts(const void** text_font, const void** icon_font,
                  const void** large_icon_font) const override {
        const lv_font_t* tf = &BUILTIN_TEXT_FONT;
        const lv_font_t* inf = &BUILTIN_ICON_FONT;
        const lv_font_t* linf = &BUILTIN_ICON_FONT;
        auto* d = Board::GetInstance().GetDisplay();
        if (d) {
            auto* lv_theme = static_cast<LvglTheme*>(d->GetTheme());
            if (lv_theme) {
                if (lv_theme->text_font()) tf = lv_theme->text_font()->font();
                if (lv_theme->icon_font()) inf = lv_theme->icon_font()->font();
                if (lv_theme->large_icon_font()) linf = lv_theme->large_icon_font()->font();
            }
        }
        if (text_font) *text_font = tf;
        if (icon_font) *icon_font = inf;
        if (large_icon_font) *large_icon_font = linf;
    }

    const char* GetNetworkStateIcon() const override {
        return Board::GetInstance().GetNetworkStateIcon();
    }

    bool GetBatteryLevel(int& level, bool& charging, bool& discharging) const override {
        return Board::GetInstance().GetBatteryLevel(level, charging, discharging);
    }

    bool IsAudioOutputEnabled() const override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        return codec ? codec->output_enabled() : false;
    }

    void EnableAudioOutput(bool enable) override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        if (codec) codec->EnableOutput(enable);
    }

    int GetCodecOutputSampleRate() const override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        return codec ? codec->output_sample_rate() : 16000;
    }

    int GetCodecOriginalOutputSampleRate() const override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        return codec ? codec->original_output_sample_rate() : 16000;
    }

    int GetCodecOutputChannels() const override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        return codec ? codec->output_channels() : 1;
    }

    bool SetCodecOutputSampleRate(int sample_rate) override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        return codec ? codec->SetOutputSampleRate(sample_rate) : false;
    }

    void OutputAudioData(std::vector<int16_t>& pcm) override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        if (codec) codec->OutputData(pcm);
    }

    int GetVolume() const override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        int raw = codec ? codec->output_volume() : 56;
        return std::clamp((raw * 100 + 40) / 80, 0, 100);
    }

    void SetVolume(int volume) override {
        auto* codec = Board::GetInstance().GetAudioCodec();
        int clamped = std::clamp(volume, 0, 100);
        int internal = (clamped * 80 + 50) / 100;
        if (codec) codec->SetOutputVolume(internal);
    }

    int GetBrightness() const override {
        auto* bl = Board::GetInstance().GetBacklight();
        return bl ? bl->brightness() : 80;
    }

    void SetBrightness(int brightness) override {
        auto* bl = Board::GetInstance().GetBacklight();
        if (bl) bl->SetBrightness(brightness, true);
    }

    std::string GetSettingsString(const std::string& ns, const std::string& key,
                                  const std::string& default_val) override {
        Settings s(ns, false);
        return s.GetString(key, default_val);
    }

    void SetSettingsString(const std::string& ns, const std::string& key,
                           const std::string& value) override {
        Settings s(ns, true);
        s.SetString(key, value);
    }

    int GetSettingsInt(const std::string& ns, const std::string& key,
                       int default_val) override {
        Settings s(ns, false);
        return s.GetInt(key, default_val);
    }

    void SetSettingsInt(const std::string& ns, const std::string& key,
                        int value) override {
        Settings s(ns, true);
        s.SetInt(key, value);
    }

    void EnsureIdleForMedia() override {
        Application::GetInstance().StopAiForMedia();
    }

    void SetMediaOverlayActive(bool active) override {
        auto* d = Board::GetInstance().GetDisplay();
        if (d) d->SetMediaOverlayActive(active);
    }

    void SetWifiPerformance(bool enable) override {
        auto& board = Board::GetInstance();
        if (enable) {
            board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
        } else if (IsDeviceIdle()) {
            board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        }
    }

    void StopAllExternalMedia() override {
        GlobyBridge::GetInstance().StopAllMedia();
    }

    bool CastOnlineMusic(const std::string& title, const std::string& artist,
                         const std::string& audio_url, int duration_sec,
                         const std::string& thumbnail) override {
        auto* m = GlobyBridge::GetInstance().GetMusic();
        if (!m) return false;
        GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::OnlineMusic);
        EnsureIdleForMedia();
        return m->PlayDirectUrl(audio_url, title, artist, duration_sec, thumbnail);
    }

    bool OnlineMusicNextTrack() override {
        auto* m = GlobyBridge::GetInstance().GetMusic();
        return m ? m->NextTrack() : false;
    }

    bool SendPromptToAi(const std::string& prompt) override {
        Application::GetInstance().WakeWordInvoke(prompt);
        return true;
    }

    void StartAiListening() override {
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateIdle) {
            app.ToggleChatState();
        } else {
            app.StartListening();
        }
    }

    void StopAiSession() override {
        Application::GetInstance().StopAiSession();
    }

    void PlayBuiltinSound(const std::string& ogg_name) override {
        if (ogg_name == "alarm") {
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_EXCLAMATION);
        } else if (ogg_name == "success") {
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_SUCCESS);
        } else if (ogg_name == "welcome") {
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_WELCOME);
        } else {
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_POPUP);
        }
    }

    void ShowNotification(const std::string& message) override {
        auto* d = Board::GetInstance().GetDisplay();
        if (d) d->ShowNotification(message);
    }

    void Alert(const std::string& status, const std::string& message,
               const std::string& emotion) override {
        Application::GetInstance().Alert(status.c_str(), message.c_str(), emotion.c_str());
    }

    void DismissAlert() override {
        Application::GetInstance().DismissAlert();
    }

    void SetSystemChatMessage(const std::string& message) override {
        auto* d = Board::GetInstance().GetDisplay();
        if (d) d->SetChatMessage("system", message.c_str());
    }

    void SetLyricMessage(const std::string& message) override {
        auto* d = Board::GetInstance().GetDisplay();
        if (d) d->SetChatMessage("assistant", message.c_str());
    }

    void SetLcdDriverType(int type) override {
        Settings s("display", true);
        s.SetInt("lcd_driver", type);
        Application::GetInstance().Reboot();
    }

    void Reboot() override {
        Application::GetInstance().Reboot();
    }

    bool RequestShutdown() override {
        return Board::GetInstance().RequestShutdown();
    }

    void ApplyPowerSaveSettings() override {
        Board::GetInstance().ApplyPowerSaveSettings();
    }

    std::string GetSdCardStorageString() const override {
        auto* sd_card = GlobyBridge::GetInstance().GetSdCard();
        if (sd_card && sd_card->IsMounted()) {
            const char* mount_point = sd_card->GetMountPoint();
            uint64_t total_bytes = 0;
            uint64_t free_bytes = 0;
            if (esp_vfs_fat_info(mount_point, &total_bytes, &free_bytes) == ESP_OK) {
                double total_gb = static_cast<double>(total_bytes) / (1024.0 * 1024.0 * 1024.0);
                double free_gb = static_cast<double>(free_bytes) / (1024.0 * 1024.0 * 1024.0);
                char buf[48];
                if (total_gb >= 1.0) {
                    snprintf(buf, sizeof(buf), "SD: Free %.1fG/%.1fG", free_gb, total_gb);
                } else {
                    double total_mb = static_cast<double>(total_bytes) / (1024.0 * 1024.0);
                    double free_mb = static_cast<double>(free_bytes) / (1024.0 * 1024.0);
                    snprintf(buf, sizeof(buf), "SD: Free %.0fM/%.0fM", free_mb, total_mb);
                }
                return buf;
            }
            return "SD: Read Err";
        }
        return "No SDCard";
    }

    void ResetWifiConfiguration() override {
        auto& board = Board::GetInstance();
        static_cast<WifiBoard*>(&board)->EnterWifiConfigMode();
    }

    std::vector<SavedWifiInfo> GetSavedWifiList() const override {
        std::vector<SavedWifiInfo> out;
        auto& ssid_mgr = SsidManager::GetInstance();
        const auto& saved = ssid_mgr.GetSsidList();
        auto& wm = WifiManager::GetInstance();
        bool connected = wm.IsConnected();
        std::string cur_ssid = connected ? wm.GetSsid() : "";
        int cur_rssi = connected ? wm.GetRssi() : -127;

        out.reserve(saved.size());
        for (size_t i = 0; i < saved.size(); ++i) {
            SavedWifiInfo info;
            info.ssid = saved[i].ssid;
            info.index = static_cast<int>(i);
            info.is_current = (connected && saved[i].ssid == cur_ssid);
            info.rssi = info.is_current ? cur_rssi : -127;
            out.push_back(std::move(info));
        }
        return out;
    }

    void SelectSavedWifi(int index) override {
        SsidManager::GetInstance().SetDefaultSsid(index);
        auto& wm = WifiManager::GetInstance();
        wm.StopStation();
        wm.StartStation();
    }

    void ClearSavedWifi() override {
        SsidManager::GetInstance().Clear();
    }

    bool IsBootingOrConnecting() const override {
        auto st = Application::GetInstance().GetDeviceState();
        return st == kDeviceStateStarting || st == kDeviceStateWifiConfiguring ||
               st == kDeviceStateConnecting || st == kDeviceStateActivating;
    }

    bool IsDeviceIdle() const override {
        return Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
    }

    bool IsOfflineMode() const override {
        return !WifiManager::GetInstance().IsConnected();
    }

    void OnAlarmTriggered() override {
        Schedule([this]() {
            StopAllExternalMedia();
            PlayBuiltinSound("alarm");
            Alert(globy::Tr("Alarm", "Báo thức"), globy::Tr("Time's up!", "Hết giờ rồi!"), "alarm");
        });
    }

    void OnAlarmCleared() override {
        // Optional hook
    }

    void RegisterMcpTool(const std::string& name, const std::string& description,
                         const std::vector<GlobyMcpParam>& params,
                         GlobyMcpHandler handler) override {
        PropertyList plist;
        for (const auto& p : params) {
            if (p.type == GlobyMcpParam::Type::Boolean) {
                if (p.required) plist.AddProperty(Property(p.name, kPropertyTypeBoolean));
                else plist.AddProperty(Property(p.name, kPropertyTypeBoolean, p.default_bool));
            } else if (p.type == GlobyMcpParam::Type::Integer) {
                if (p.has_range) {
                    plist.AddProperty(Property(p.name, kPropertyTypeInteger, p.default_int, p.min_val, p.max_val));
                } else if (p.required) {
                    plist.AddProperty(Property(p.name, kPropertyTypeInteger));
                } else {
                    plist.AddProperty(Property(p.name, kPropertyTypeInteger, p.default_int));
                }
            } else {
                if (p.required) plist.AddProperty(Property(p.name, kPropertyTypeString));
                else plist.AddProperty(Property(p.name, kPropertyTypeString, p.default_str));
            }
        }
        McpServer::GetInstance().AddTool(
            name, description, plist,
            [params, handler](const PropertyList& props) -> ReturnValue {
                GlobyMcpArgs args;
                for (const auto& p : params) {
                    if (p.type == GlobyMcpParam::Type::Boolean) {
                        args.bools[p.name] = props[p.name].value<bool>();
                    } else if (p.type == GlobyMcpParam::Type::Integer) {
                        args.ints[p.name] = props[p.name].value<int>();
                    } else {
                        args.strings[p.name] = props[p.name].value<std::string>();
                    }
                }
                return handler(args);
            });
    }
};

static void StartHilSerialListener() {
    xTaskCreate([](void*) {
        if (!usb_serial_jtag_is_driver_installed()) {
            usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
            if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
                vTaskDelete(nullptr);
                return;
            }
        }
        std::string line;
        uint8_t ch = 0;
        while (true) {
            int n = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
            if (n < 0) {
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            if (n == 0) continue;
            if (ch == '\r' || ch == '\n') {
                if (line.rfind("HIL:", 0) == 0) {
                    std::string cmd = line;
                    Application::GetInstance().Schedule([cmd]() {
                        auto& app = Application::GetInstance();
                        auto& board = Board::GetInstance();
                        if (cmd == "HIL:STATUS") {
                            auto* codec = board.GetAudioCodec();
                            int batt = 0;
                            bool chg = false, dis = false;
                            board.GetBatteryLevel(batt, chg, dis);
                            ESP_LOGI("HIL", "HIL_ACK STATUS state=%d free_sram=%u min_sram=%u psram_free=%u batt=%d pa=%d out=%d",
                                     static_cast<int>(app.GetDeviceState()),
                                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                                     static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                                     batt,
                                     codec ? (codec->IsPaEnabled() ? 1 : 0) : -1,
                                     codec ? (codec->output_enabled() ? 1 : 0) : -1);
                        } else if (cmd == "HIL:AI") {
                            app.WakeWordInvoke("Hello Globy, say hi in 3 words.");
                            ESP_LOGI("HIL", "HIL_ACK AI_STARTED");
                        } else if (cmd == "HIL:AI_STOP") {
                            app.StopAiSession();
                            ESP_LOGI("HIL", "HIL_ACK AI_STOPPED");
                        } else if (cmd == "HIL:SLEEP") {
                            if (auto* d = board.GetDisplay()) d->SetPowerSaveMode(true);
                            if (auto* bl = board.GetBacklight()) bl->SetBrightness(0);
                            ESP_LOGI("HIL", "HIL_ACK SLEEP_ON");
                        } else if (cmd == "HIL:WAKE") {
                            if (auto* d = board.GetDisplay()) d->SetPowerSaveMode(false);
                            if (auto* bl = board.GetBacklight()) bl->RestoreBrightness();
                            ESP_LOGI("HIL", "HIL_ACK SLEEP_OFF");
                        } else {
                            GlobyBridge::GetInstance().HandleHilCommand(cmd);
                        }
                    });
                }
                line.clear();
            } else if (line.size() < 96) {
                line.push_back(static_cast<char>(ch));
            }
        }
    }, "hil_serial", 4096, nullptr, 2, nullptr);
}

void InitGlobyHost() {
    static GlobyHostImpl s_host;
    GlobyBridge::GetInstance().Initialize(&s_host);
    GlobyBridge::GetInstance().OnRegisterMcpTools();
    StartHilSerialListener();
}

} // namespace globy
