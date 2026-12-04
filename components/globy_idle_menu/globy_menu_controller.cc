#include "globy_menu_controller.h"
#include "globy_host_if.h"
#include "globy_bridge.h"
#include "esp32_radio.h"
#include "esp32_sd_music.h"
#include "general_timer.h"
#include "qrcode_display.h"
#include "globy_focus.h"
#include "globy_learn.h"

#include <material_symbols.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <unordered_set>

static const char* TAG = "GlobyMenu";

namespace globy {

GlobyMenuController::GlobyMenuController(IGlobyHost* host) : host_(host) {}

void GlobyMenuController::Initialize() {
    if (host_) {
        globy::SetVietnamese(host_->GetSettingsInt("idle_screen", "lang", 0) == 1);
    }
    if (!idle_screen_) {
        idle_screen_ = std::make_unique<IdleScreen>(host_);
        idle_screen_->SetMainMenuSelectCallback([this](IdleScreen::MainMenuItem /*item*/) {
            // Selection actions are driven directly by ActivateMainMenuSelection()
        });
        idle_screen_->Start();
        ESP_LOGI(TAG, "GlobyMenuController initialized");
    }
}

void GlobyMenuController::ResetIdleTimer() {
    if (idle_screen_) idle_screen_->ResetTimer();
}

void GlobyMenuController::StopIdleScreen() {
    if (idle_screen_) idle_screen_->Stop();
}

void GlobyMenuController::HideIdleScreen() {
    if (picker_ctx_ != MenuPickerContext::None) {
        CloseMenuPicker();
    }
    if (idle_screen_) idle_screen_->HideIdleScreen();
}

void GlobyMenuController::OnDeviceStateChanged(int /*old_state*/, int /*new_state*/) {
    if (host_ && host_->IsDeviceIdle()) {
        ResetIdleTimer();
    } else {
        HideIdleScreen();
    }
}

bool GlobyMenuController::ToggleMainMenu() {
    if (!idle_screen_) return false;
    if (picker_ctx_ != MenuPickerContext::None) {
        CloseMenuPicker();
    }
    return idle_screen_->ToggleMainMenu();
}

bool GlobyMenuController::IsMainMenuVisible() const {
    return idle_screen_ && idle_screen_->IsMainMenuVisible();
}

bool GlobyMenuController::MoveMainMenu(int delta) {
    if (picker_ctx_ != MenuPickerContext::None) {
        return MoveMenuPicker(delta);
    }
    if (idle_screen_ && idle_screen_->IsMainMenuVisible()) {
        return idle_screen_->MoveMainMenu(delta);
    }
    return false;
}

void GlobyMenuController::CloseMenuPicker() {
    if (picker_ctx_ == MenuPickerContext::ThemeSettingAction && idle_screen_) {
        idle_screen_->RestoreSavedTheme();
    }
    picker_ctx_ = MenuPickerContext::None;
    picker_title_.clear();
    picker_items_.clear();
    picker_map_.clear();
    picker_index_ = 0;
    if (idle_screen_) {
        idle_screen_->ClearMainMenuPicker();
    }
}

bool GlobyMenuController::OpenMenuPicker(MenuPickerContext ctx, const std::string& title,
                                         const std::vector<std::string>& items, int initial_index,
                                         const std::vector<int>& item_map) {
    if (!idle_screen_ || items.empty()) return false;
    picker_ctx_ = ctx;
    picker_title_ = title;
    picker_items_ = items;
    picker_map_ = item_map;
    picker_index_ = std::clamp(initial_index, 0, static_cast<int>(items.size()) - 1);
    return RefreshMenuPickerDisplay();
}

bool GlobyMenuController::RefreshMenuPickerDisplay() {
    if (!idle_screen_ || picker_items_.empty()) return false;
    const int total = static_cast<int>(picker_items_.size());
    std::string lines;

    if (picker_ctx_ == MenuPickerContext::VolumeAdjust && host_) {
        int vol_pct = std::clamp(host_->GetVolume(), 0, 100);
        return idle_screen_->SetLevelAdjustPicker(globy::Tr("Volume", "Âm lượng"), MATERIAL_SYMBOLS_VOLUME_UP, vol_pct);
    }
    if (picker_ctx_ == MenuPickerContext::BrightnessAdjust && host_) {
        int bri_pct = std::clamp(host_->GetBrightness(), 0, 100);
        return idle_screen_->SetLevelAdjustPicker(globy::Tr("Brightness", "Độ sáng"), MATERIAL_SYMBOLS_BRIGHTNESS_6, bri_pct);
    }

    constexpr int kPageSize = 5;
    const bool use_paging = (total > kPageSize);
    const int page_start = use_paging ? (picker_index_ / kPageSize) * kPageSize : 0;
    const int page_end = use_paging ? std::min(page_start + kPageSize, total) : total;

    const bool is_dir = (picker_ctx_ == MenuPickerContext::SdDirectory);
    const bool is_online = (picker_ctx_ == MenuPickerContext::OnlinePlaylist);
    const bool is_alarm = (picker_ctx_ == MenuPickerContext::AlarmList);

    for (int i = page_start; i < page_end; ++i) {
        const bool selected = (i == picker_index_);
        const int mapped = (i < static_cast<int>(picker_map_.size())) ? picker_map_[i] : i;

        if (picker_ctx_ == MenuPickerContext::ThemeSettingAction) {
            if (mapped == 0) {         // Pink / Bunny Nose
                lines += selected ? "#F06292 > " : "#FF9AB7   ";
            } else if (mapped == 1) {  // Orange / Tiger Cub
                lines += selected ? "#D66A2A > " : "#F08B3A   ";
            } else if (mapped == 2) {  // Blue Pastel / Dino Blue
                lines += selected ? "#1E7BFF > " : "#4EA9DA   ";
            } else if (mapped == 3) {  // Yellow / Honey Bee
                lines += selected ? "#D4AC0D > " : "#F4D03F   ";
            } else {                   // Back
                lines += selected ? "#1E7BFF > " : "#5E7E9E   ";
            }
        } else if (is_dir || is_online) {
            const bool is_web = (is_dir && mapped == -4) || (is_online && mapped >= 0);
            if (is_web) {
                lines += selected ? "#1ED760 > " : "#4EA98A   ";
            } else {
                lines += selected ? "#1E7BFF > " : "#4F6B88   ";
            }
        } else if (is_alarm) {
            lines += selected ? "#FF7A59 > " : "#5E7E9E   ";
        } else {
            lines += selected ? "#1E7BFF > " : "#5E7E9E   ";
        }
        lines += picker_items_[i];
        lines += " #\n";
    }

    if (use_paging) {
        lines += "#8AA8C6 Page ";
        lines += std::to_string((picker_index_ / kPageSize) + 1);
        lines += "/";
        lines += std::to_string((total + kPageSize - 1) / kPageSize);
        lines += " #";
    }

    if (picker_ctx_ == MenuPickerContext::ThemeSettingAction &&
        picker_index_ >= 0 && picker_index_ < static_cast<int>(picker_map_.size())) {
        int val = picker_map_[picker_index_];
        if (val >= 0) {
            idle_screen_->PreviewTheme(static_cast<IdleScreen::Theme>(val));
        } else {
            idle_screen_->RestoreSavedTheme();
        }
    }

    // Use unified 3-card sliding picker for all menu lists (O(1) RAM)
    if (picker_ctx_ != MenuPickerContext::VolumeAdjust &&
        picker_ctx_ != MenuPickerContext::BrightnessAdjust) {
        IdleScreen::CardMenuTheme theme;
        const char* default_icon = MATERIAL_SYMBOLS_STAR;
        switch (picker_ctx_) {
            case MenuPickerContext::AiTalkAction:
                theme = {0x1E1B3A, 0x2B2654, 0x3D3575, 0x453E7E, 0xA78BFA, 0xC4B5FD};
                default_icon = MATERIAL_SYMBOLS_ROBOT_2;
                break;
            case MenuPickerContext::LearnPlayAction:
                theme = {0x101D32, 0x1A2D4D, 0x234B82, 0x2E4A75, 0x60A5FA, 0x93C5FD};
                default_icon = MATERIAL_SYMBOLS_LANGUAGE;
                break;
            case MenuPickerContext::MusicRoot:
            case MenuPickerContext::SdDirectory:
            case MenuPickerContext::SdTrack:
            case MenuPickerContext::OnlinePlaylist:
                theme = {0x0F292E, 0x163B42, 0x1E525C, 0x255C66, 0x34D399, 0x6EE7B7};
                default_icon = MATERIAL_SYMBOLS_MUSIC_NOTE;
                break;
            case MenuPickerContext::RadioStation:
                theme = {0x2B1829, 0x3D223B, 0x542F51, 0x5C3559, 0xF472B6, 0xF9A8D4};
                default_icon = MATERIAL_SYMBOLS_HEADPHONES;
                break;
            default:
                theme = {0x16202E, 0x1E2C3F, 0x2B3F59, 0x314560, 0x60A5FA, 0x93C5FD};
                default_icon = MATERIAL_SYMBOLS_SETTINGS;
                break;
        }

        struct CardPalette { uint32_t bg, sel_bg, bd, sel_bd, accent; };
        static constexpr CardPalette kPalette[] = {
            {0x182F49, 0x244460, 0x2A465F, 0x53C9FF, 0x53C9FF}, // Sky Blue
            {0x382950, 0x4B3565, 0x523E6D, 0xC5A1FF, 0xC5A1FF}, // Pastel Purple
            {0x1C4238, 0x285548, 0x315C50, 0x8BE4B3, 0x8BE4B3}, // Mint Green
            {0x3A2D1C, 0x4A3A24, 0x524028, 0xFFD36C, 0xFFD36C}, // Warm Gold
            {0x3D223B, 0x542F51, 0x5C3559, 0xF472B6, 0xF472B6}, // Coral Pink
            {0x163B42, 0x1E525C, 0x255C66, 0x34D399, 0x6EE7B7}, // Cyan Teal
        };
        static constexpr const char* kAiIcons[] = {
            MATERIAL_SYMBOLS_CHAT_BUBBLE, MATERIAL_SYMBOLS_SEARCH, MATERIAL_SYMBOLS_LINK,
            MATERIAL_SYMBOLS_CALCULATE, MATERIAL_SYMBOLS_HELP, MATERIAL_SYMBOLS_ROBOT_2,
            MATERIAL_SYMBOLS_STAR, MATERIAL_SYMBOLS_CHECK_CIRCLE, MATERIAL_SYMBOLS_SPORTS_ESPORTS,
        };
        static constexpr const char* kLearnIcons[] = {
            MATERIAL_SYMBOLS_EDIT_SQUARE, MATERIAL_SYMBOLS_MIC,
            MATERIAL_SYMBOLS_STAR, MATERIAL_SYMBOLS_PERSON,
        };
        static constexpr const char* kAudioIcons[] = {
            MATERIAL_SYMBOLS_MUSIC_NOTE, MATERIAL_SYMBOLS_HEADPHONES,
            MATERIAL_SYMBOLS_PLAY_ARROW, MATERIAL_SYMBOLS_STAR,
            MATERIAL_SYMBOLS_FAVORITE, MATERIAL_SYMBOLS_VOLUME_UP,
        };
        static constexpr const char* kSettingIcons[] = {
            MATERIAL_SYMBOLS_ROBOT_2, MATERIAL_SYMBOLS_WIFI,
            MATERIAL_SYMBOLS_BRIGHTNESS_6, MATERIAL_SYMBOLS_SETTINGS,
            MATERIAL_SYMBOLS_INFO, MATERIAL_SYMBOLS_POWER_SETTINGS_NEW,
        };

        std::vector<IdleScreen::CardMenuItem> card_items;
        card_items.reserve(total);
        for (int i = 0; i < total; ++i) {
            std::string lbl = picker_items_[i];
            if (lbl.size() >= 4 && lbl[0] == '[' && lbl[2] == ']' && lbl[3] == ' ') {
                lbl = lbl.substr(4);
            }
            const int mapped = (i < static_cast<int>(picker_map_.size())) ? picker_map_[i] : i;
            const bool is_back = (mapped == -1) || (lbl == "Back") || (lbl == "Exit");
            if (is_back) lbl = "Back";
            const char* ic = default_icon;
            if (!is_back) {
                if (picker_ctx_ == MenuPickerContext::AiTalkAction) {
                    ic = kAiIcons[i % 9];
                } else if (picker_ctx_ == MenuPickerContext::LearnPlayAction) {
                    ic = kLearnIcons[i % 4];
                } else if (picker_ctx_ == MenuPickerContext::MusicRoot) {
                    ic = (mapped == 1) ? MATERIAL_SYMBOLS_SD_CARD : MATERIAL_SYMBOLS_MUSIC_NOTE;
                } else if (picker_ctx_ == MenuPickerContext::SdDirectory ||
                           picker_ctx_ == MenuPickerContext::SdTrack ||
                           picker_ctx_ == MenuPickerContext::OnlinePlaylist ||
                           picker_ctx_ == MenuPickerContext::RadioStation) {
                    ic = kAudioIcons[i % 6];
                } else if (picker_ctx_ == MenuPickerContext::SettingAction) {
                    if (lbl == "AI Agent") ic = MATERIAL_SYMBOLS_ROBOT_2;
                    else if (lbl == "Wi-Fi") ic = MATERIAL_SYMBOLS_WIFI;
                    else if (lbl == "Appearance") ic = MATERIAL_SYMBOLS_BRIGHTNESS_6;
                    else if (lbl == "Language") ic = MATERIAL_SYMBOLS_LANGUAGE;
                    else if (lbl == "System") ic = MATERIAL_SYMBOLS_SETTINGS;
                    else ic = kSettingIcons[i % 6];
                } else if (picker_ctx_ == MenuPickerContext::SoundScreenAction) {
                    if (lbl.rfind("Volume", 0) == 0) ic = MATERIAL_SYMBOLS_VOLUME_UP;
                    else if (lbl.rfind("Brightness", 0) == 0) ic = MATERIAL_SYMBOLS_BRIGHTNESS_6;
                    else if (lbl == "Theme") ic = MATERIAL_SYMBOLS_IMAGE;
                    else if (lbl == "LCD Setting") ic = MATERIAL_SYMBOLS_SETTINGS;
                    else ic = MATERIAL_SYMBOLS_BRIGHTNESS_6;
                } else if (picker_ctx_ == MenuPickerContext::ThemeSettingAction) {
                    ic = MATERIAL_SYMBOLS_IMAGE;
                } else if (picker_ctx_ == MenuPickerContext::LanguageSettingAction) {
                    ic = (lbl.rfind("* ", 0) == 0) ? MATERIAL_SYMBOLS_CHECK_CIRCLE : MATERIAL_SYMBOLS_LANGUAGE;
                } else if (picker_ctx_ == MenuPickerContext::LcdSettingAction) {
                    ic = MATERIAL_SYMBOLS_IMAGE;
                } else if (picker_ctx_ == MenuPickerContext::SystemAction) {
                    if (lbl == "Auto Update") ic = MATERIAL_SYMBOLS_CLOUD_DOWNLOAD;
                    else if (lbl == "Power") ic = MATERIAL_SYMBOLS_POWER_SETTINGS_NEW;
                    else if (lbl == "About speaker") ic = MATERIAL_SYMBOLS_INFO;
                    else ic = MATERIAL_SYMBOLS_SD_CARD;
                } else if (picker_ctx_ == MenuPickerContext::OtaSettingAction) {
                    if (lbl.rfind("* ", 0) == 0) ic = MATERIAL_SYMBOLS_CHECK_CIRCLE;
                    else if (lbl.find("Yes") != std::string::npos) ic = MATERIAL_SYMBOLS_CLOUD_DOWNLOAD;
                    else ic = MATERIAL_SYMBOLS_CLOUD_OFF;
                } else if (picker_ctx_ == MenuPickerContext::PowerAction) {
                    if (lbl == "Restart") ic = MATERIAL_SYMBOLS_REFRESH;
                    else if (lbl == "Shut Down") ic = MATERIAL_SYMBOLS_POWER_SETTINGS_NEW;
                    else if (lbl.rfind("Save Power", 0) == 0) ic = MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_BOLT;
                    else if (lbl.rfind("Power Off", 0) == 0) ic = MATERIAL_SYMBOLS_SCHEDULE;
                    else ic = MATERIAL_SYMBOLS_POWER_SETTINGS_NEW;
                } else if (picker_ctx_ == MenuPickerContext::PowerTimeoutAction) {
                    ic = (lbl.rfind("* ", 0) == 0) ? MATERIAL_SYMBOLS_CHECK_CIRCLE : MATERIAL_SYMBOLS_SCHEDULE;
                } else if (picker_ctx_ == MenuPickerContext::DeviceInfo) {
                    if (lbl.rfind("Mac:", 0) == 0) ic = MATERIAL_SYMBOLS_MEMORY;
                    else if (lbl.rfind("Firmware:", 0) == 0) ic = MATERIAL_SYMBOLS_CLOUD_DOWNLOAD;
                    else ic = MATERIAL_SYMBOLS_INFO;
                } else if (picker_ctx_ == MenuPickerContext::WifiAction) {
                    if (mapped == -10) {
                        ic = MATERIAL_SYMBOLS_LINK;
                    } else if (mapped >= 0) {
                        ic = (lbl.find(" - connected") != std::string::npos)
                            ? MATERIAL_SYMBOLS_CHECK_CIRCLE
                            : MATERIAL_SYMBOLS_WIFI;
                    } else if (mapped == -2) {
                        ic = MATERIAL_SYMBOLS_DELETE;
                    }
                } else if (picker_ctx_ == MenuPickerContext::RestartConfirm ||
                           picker_ctx_ == MenuPickerContext::ShutdownConfirm ||
                           picker_ctx_ == MenuPickerContext::WifiAddConfirm ||
                           picker_ctx_ == MenuPickerContext::WifiResetConfirm) {
                    ic = (lbl == "Yes") ? MATERIAL_SYMBOLS_CHECK_CIRCLE : MATERIAL_SYMBOLS_CANCEL;
                } else {
                    ic = kSettingIcons[i % 6];
                }
            }
            const auto& ui_pal = globy::GetGlobyUiPalette(idle_screen_ ? static_cast<int>(idle_screen_->GetTheme()) : 4);
            const auto& pal = kPalette[i % 6];
            IdleScreen::CardMenuItem item;
            if (globy::IsVietnamese()) {
                static const std::pair<const char*, const char*> kMap[] = {
                    {"Back", "Quay lại"},
                    {"Done", "Xong"},
                    {"Settings", "Cài đặt"},
                    {"AI Agent", "Trợ lý AI"},
                    {"Appearance", "Giao diện"},
                    {"Language", "Ngôn ngữ"},
                    {"System", "Hệ thống"},
                    {"Theme", "Chủ đề"},
                    {"LCD Setting", "Cài đặt LCD"},
                    {"Auto Update", "Tự cập nhật"},
                    {"Power", "Nguồn"},
                    {"About speaker", "Thông tin loa"},
                    {"Online Music", "Nhạc Online"},
                    {"SD Card Music", "Nhạc thẻ nhớ"},
                    {"Loading playlists...", "Đang tải..."},
                    {"No folders", "Không có thư mục"},
                    {"No SD card", "Chưa gắn thẻ nhớ"},
                    {"Empty folder", "Thư mục trống"},
                    {"SD: Read Err", "Thẻ: Lỗi đọc"},
                    {"Alarm", "Báo thức"},
                    {"No alarms", "Chưa có báo thức"},
                    {"Delete Alarm", "Xóa báo thức"},
                    {"Focus Time", "Tập trung"},
                    {"Focus Timer", "Tập trung"},
                    {"Vocabulary", "Từ vựng"},
                    {"Speaking", "Luyện nói"},
                    {"Presentation", "Thuyết trình"},
                    {"My Profile", "Hồ sơ"},
                    {"Free Talk", "Trò chuyện"},
                    {"Guess Word", "Đoán từ"},
                    {"Word Chain", "Nối từ"},
                    {"Fun Math", "Toán vui"},
                    {"Quiz Time", "Đố vui"},
                    {"AI Tutor", "Gia sư AI"},
                    {"Story Time", "Kể chuyện"},
                    {"True or False", "Đúng hay Sai"},
                    {"Roleplay Game", "Đóng vai"},
                    {"Restart", "Khởi động lại"},
                    {"Shut Down", "Tắt nguồn"},
                    {"Yes", "Đồng ý"},
                    {"No", "Không"},
                    {"* Yes", "* Có"},
                    {"  Yes", "  Có"},
                    {"* No", "* Không"},
                    {"  No", "  Không"},
                    {"New Wifi", "Thêm Wi-Fi mới"},
                    {"Reset Wi-Fi", "Đặt lại Wi-Fi"},
                    {"Enable", "Bật"},
                    {"Disable", "Tắt"},
                    {"No SDCard", "Chưa gắn thẻ nhớ"},
                    {"Candy Pink", "Hồng ngọt"},
                    {"Sunny Orange", "Cam nắng"},
                    {"Pastel Blue", "Xanh dịu"},
                    {"Butter Yellow", "Vàng bơ"},
                    {"Dark Premium", "Tối sang trọng"},
                };
                for (const auto& kv : kMap) {
                    if (lbl == kv.first) { lbl = kv.second; break; }
                }
                if (lbl.rfind("Volume: ", 0) == 0) lbl = "Âm lượng: " + lbl.substr(8);
                else if (lbl.rfind("Brightness: ", 0) == 0) lbl = "Độ sáng: " + lbl.substr(12);
                else if (lbl == "Save Power: Yes") lbl = "Tiết kiệm pin: Bật";
                else if (lbl == "Save Power: No") lbl = "Tiết kiệm pin: Tắt";
                else if (lbl == "Power Off: Off") lbl = "Tự tắt: Tắt";
                else if (lbl.rfind("Power Off: ", 0) == 0) lbl = "Tự tắt: " + lbl.substr(11);
                else if (lbl.rfind("SD: Free ", 0) == 0) lbl = "Thẻ: Trống " + lbl.substr(9);
                else if (lbl.rfind("Firmware: ", 0) == 0) lbl = "Phiên bản: " + lbl.substr(10);
                else if (lbl.rfind("Model: ", 0) == 0) lbl = "Mẫu máy: " + lbl.substr(7);
                const size_t conn_pos = lbl.find(" - connected");
                if (conn_pos != std::string::npos) {
                    lbl.replace(conn_pos, 12, " - đã kết nối");
                }
            }
            item.label = std::move(lbl);
            item.icon = ic;
            item.is_back = is_back;
            if (!is_back) {
                if (picker_ctx_ == MenuPickerContext::ThemeSettingAction && mapped >= 0 && mapped <= 4) {
                    static constexpr CardPalette kThemeCards[5] = {
                        {0x4A1D32, 0x7A284E, 0x9E476E, 0xFF9AB7, 0xFF9AB7}, // Candy Pink
                        {0x4D2A12, 0x7D451B, 0xA85F28, 0xFFB067, 0xFFB067}, // Sunny Orange
                        {0x1A3654, 0x295480, 0x4A78A8, 0x9EC5E6, 0x9EC5E6}, // Pastel Blue
                        {0x473812, 0x755D1C, 0xA6862B, 0xFCE89B, 0xFCE89B}, // Butter Yellow
                        {0x11243B, 0x1D344D, 0x294E6B, 0x79D2FF, 0x79D2FF}, // Dark Premium
                    };
                    const auto& tp = kThemeCards[mapped];
                    item.has_custom_colors = true;
                    item.bg = tp.bg;
                    item.sel_bg = tp.sel_bg;
                    item.border = tp.bd;
                    item.sel_border = tp.sel_bd;
                    item.accent = tp.accent;
                } else if (!ui_pal.is_dark) {
                    item.has_custom_colors = true;
                    item.bg = ui_pal.card_bg;
                    item.sel_bg = ui_pal.card_sel_bg;
                    item.border = ui_pal.card_border;
                    item.sel_border = ui_pal.card_sel_border;
                    item.accent = ui_pal.accent;
                } else {
                    item.has_custom_colors = true;
                    item.bg = pal.bg;
                    item.sel_bg = pal.sel_bg;
                    item.border = pal.bd;
                    item.sel_border = pal.sel_bd;
                    item.accent = pal.accent;
                }
            }
            card_items.push_back(std::move(item));
        }
        if (picker_index_ >= 0 && picker_index_ < total && !card_items[picker_index_].is_back) {
            theme.accent = card_items[picker_index_].accent;
        }
        std::string disp_title = picker_title_;
        if (globy::IsVietnamese()) {
            static const std::pair<const char*, const char*> kTitleMap[] = {
                {"Settings", "Cài đặt"},
                {"Appearance", "Giao diện"},
                {"Language", "Ngôn ngữ"},
                {"System", "Hệ thống"},
                {"Theme", "Chủ đề"},
                {"LCD Setting", "Cài đặt LCD"},
                {"Auto Update", "Tự cập nhật"},
                {"Power", "Nguồn"},
                {"Power Timer", "Hẹn giờ tắt"},
                {"About speaker", "Thông tin loa"},
                {"Music", "Âm nhạc"},
                {"Online Music", "Nhạc Online"},
                {"SD Card Music", "Nhạc thẻ nhớ"},
                {"AI Talk", "Chat AI"},
                {"Learn", "Học tập"},
                {"Clock", "Đồng hồ"},
                {"Alarm", "Báo thức"},
                {"Alarms", "Báo thức"},
                {"Restart?", "Khởi động lại?"},
                {"Shut Down?", "Tắt nguồn?"},
                {"Add New WiFi?", "Thêm Wi-Fi?"},
                {"Clear Saved WiFi?", "Xóa Wi-Fi?"},
                {"Reset WiFi?", "Đặt lại Wi-Fi?"},
            };
            for (const auto& kv : kTitleMap) {
                if (disp_title == kv.first) { disp_title = kv.second; break; }
            }
        }
        return idle_screen_->SetCardMenuPicker(disp_title, card_items, picker_index_, theme);
    }

    return idle_screen_->SetMainMenuPicker(picker_title_, lines);
}

bool GlobyMenuController::MoveMenuPicker(int delta) {
    if (picker_ctx_ == MenuPickerContext::None || picker_items_.empty()) return false;

    if (picker_ctx_ == MenuPickerContext::VolumeAdjust && host_) {
        int vol = std::clamp(host_->GetVolume() + (delta < 0 ? 5 : -5), 0, 100);
        host_->SetVolume(vol);
        picker_items_[0] = "Volume: " + std::to_string(vol) + "%";
        return RefreshMenuPickerDisplay();
    }
    if (picker_ctx_ == MenuPickerContext::BrightnessAdjust && host_) {
        int br = std::clamp(host_->GetBrightness() + (delta < 0 ? 5 : -5), 5, 100);
        host_->SetBrightness(br);
        picker_items_[0] = "Brightness: " + std::to_string(br) + "%";
        return RefreshMenuPickerDisplay();
    }

    const int n = static_cast<int>(picker_items_.size());
    picker_index_ = (picker_index_ + (delta >= 0 ? 1 : -1) + n) % n;
    return RefreshMenuPickerDisplay();
}

bool GlobyMenuController::OpenMusicRootPicker() {
    if (host_ && host_->IsOfflineMode()) {
        return OpenSdDirectoryPicker();
    }
    std::vector<std::string> items = {
        "Online Music",
        "SD Card Music",
        "Back",
    };
    std::vector<int> map = {0, 1, -1};
    return OpenMenuPicker(MenuPickerContext::MusicRoot, "Music", items, 0, map);
}

bool GlobyMenuController::OpenSdDirectoryPicker() {
    auto* sd = GlobyBridge::GetInstance().GetSdMusic();
    std::vector<std::string> items;
    std::vector<int> map;
    sd_picker_dirs_.clear();

    if (sd) {
        auto dirs = sd->GetDirectories();
        for (size_t i = 0; i < dirs.size(); ++i) {
            if (dirs[i].empty() || dirs[i][0] == '.') {
                continue;
            }
            int dir_idx = static_cast<int>(sd_picker_dirs_.size());
            sd_picker_dirs_.push_back(dirs[i]);
            items.push_back(dirs[i]);
            map.push_back(dir_idx);
        }
        if (sd_picker_dirs_.empty()) {
            items.push_back("No folders");
            map.push_back(-5);
        }
    } else {
        items.push_back("No SD card");
        map.push_back(-5);
    }
    items.push_back("Back");
    map.push_back(-1);
    return OpenMenuPicker(MenuPickerContext::SdDirectory, "SD Card Music", items, 0, map);
}

bool GlobyMenuController::OpenSdTrackPicker(const std::string& dir_name) {
    auto* sd = GlobyBridge::GetInstance().GetSdMusic();
    if (!sd) return false;
    current_sd_dir_ = dir_name;
    sd->SetDirectory(dir_name);
    auto tracks = sd->GetPlaylist();
    std::vector<std::string> items;
    std::vector<int> map;
    if (tracks.empty()) {
        items.push_back("Empty folder");
        map.push_back(-2);
    } else {
        for (size_t i = 0; i < tracks.size(); ++i) {
            items.push_back(tracks[i].name);
            map.push_back(static_cast<int>(i));
        }
    }
    items.push_back("Back");
    map.push_back(-1);
    return OpenMenuPicker(MenuPickerContext::SdTrack, dir_name, items, 0, map);
}

bool GlobyMenuController::OpenOnlinePlaylistPicker() {
    auto* music = GlobyBridge::GetInstance().GetMusic();
    if (!music) return false;
    if (!online_playlists_.empty()) {
        std::vector<std::string> items;
        std::vector<int> map;
        for (size_t i = 0; i < online_playlists_.size(); ++i) {
            items.push_back(online_playlists_[i].name);
            map.push_back(static_cast<int>(i));
        }
        items.push_back("Back");
        map.push_back(-1);
        return OpenMenuPicker(MenuPickerContext::OnlinePlaylist, "Online Music", items, 0, map);
    }

    // Open immediately with loading state and fetch playlists asynchronously
    std::vector<std::string> loading_items = {"Loading playlists...", "Back"};
    std::vector<int> loading_map = {-2, -1};
    if (!OpenMenuPicker(MenuPickerContext::OnlinePlaylist, "Online Music", loading_items, 0, loading_map)) {
        return false;
    }

    struct FetchCtx {
        GlobyMenuController* ctrl;
        Esp32Music* music;
        IGlobyHost* host;
    };
    auto* ctx = new FetchCtx{this, music, host_};
    if (xTaskCreate([](void* arg) {
            auto* c = static_cast<FetchCtx*>(arg);
            auto fetched = c->music ? c->music->FetchWebPlaylists() : decltype(c->music->FetchWebPlaylists()){};
            if (c->host) {
                c->host->Schedule([ctrl = c->ctrl, host = c->host, fetched = std::move(fetched)]() mutable {
                    if (ctrl->picker_ctx_ != MenuPickerContext::OnlinePlaylist) {
                        return;
                    }
                    ctrl->online_playlists_ = std::move(fetched);
                    if (ctrl->online_playlists_.empty()) {
                        ctrl->CloseMenuPicker();
                        if (host) host->Alert(globy::Tr("Music", "Âm nhạc"), globy::Tr("Online music unavailable.", "Nhạc Online không khả dụng."), "sad");
                        return;
                    }
                    std::vector<std::string> items;
                    std::vector<int> map;
                    for (size_t i = 0; i < ctrl->online_playlists_.size(); ++i) {
                        items.push_back(ctrl->online_playlists_[i].name);
                        map.push_back(static_cast<int>(i));
                    }
                    items.push_back("Back");
                    map.push_back(-1);
                    ctrl->OpenMenuPicker(MenuPickerContext::OnlinePlaylist, "Online Music", items, 0, map);
                });
            }
            delete c;
            vTaskDelete(nullptr);
        }, "fetch_pl", 8192, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
    }
    return true;
}

bool GlobyMenuController::OpenRadioStationPicker() {
    auto* radio = GlobyBridge::GetInstance().GetRadio();
    if (!radio) return false;
    auto stations = radio->GetStationList();
    if (stations.empty()) return false;
    std::vector<std::string> items;
    std::vector<int> map;
    for (size_t i = 0; i < stations.size(); ++i) {
        items.push_back(stations[i]);
        map.push_back(static_cast<int>(i));
    }
    items.push_back("Back");
    map.push_back(-1);
    return OpenMenuPicker(MenuPickerContext::RadioStation, "Radio", items, 0, map);
}

bool GlobyMenuController::OpenAiTalkPicker() {
    std::vector<std::string> items = {
        "Free Talk",
        "Guess Word",
        "Word Chain",
        "Fun Math",
        "Quiz Time",
        "AI Tutor",
        "Story Time",
        "True or False",
        "Roleplay Game",
        "Back",
    };
    return OpenMenuPicker(MenuPickerContext::AiTalkAction, "AI Talk", items, 0);
}

bool GlobyMenuController::OpenLearnPlayPicker() {
    std::vector<std::string> items = {
        "Vocabulary",
        "Speaking",
        "Presentation",
        "My Profile",
        "Back",
    };
    return OpenMenuPicker(MenuPickerContext::LearnPlayAction, "Learn", items, 0);
}

bool GlobyMenuController::OpenClockPicker() {
    std::vector<std::string> items = {
        "[A] Alarm",
        "[F] Focus Timer",
        "[<] Back",
    };
    return OpenMenuPicker(MenuPickerContext::ClockAction, "Clock", items, 0);
}

bool GlobyMenuController::OpenAlarmListPicker() {
    alarm_entries_.clear();
    std::vector<std::string> items;
    std::vector<int> map;
    auto* timer = GlobyBridge::GetInstance().GetGeneralTimer();
    if (timer) {
        std::vector<alarm_snapshot_t> snapshots;
        timer->ListUpcomingAlarms(snapshots, 64, false);
        std::unordered_set<std::string> seen;
        for (const auto& s : snapshots) {
            struct tm tm_info{};
            localtime_r(&s.trigger_time, &tm_info);
            char buf[8] = {0};
            strftime(buf, sizeof(buf), "%H:%M", &tm_info);
            std::string msg = s.message.empty() ? "Alarm" : s.message;
            std::string key = std::string(buf) + "|" + msg;
            if (!seen.insert(key).second) continue;
            AlarmMenuEntry e;
            e.active = true;
            e.timer_index = s.index;
            e.repeat_seconds = s.repeat_seconds;
            e.trigger_time = s.trigger_time;
            e.message = msg;
            map.push_back(static_cast<int>(alarm_entries_.size()));
            alarm_entries_.push_back(e);
            items.push_back(std::string(buf) + " " + msg);
        }
    }
    if (items.empty()) {
        items.push_back("No alarms");
        map.push_back(-2);
    }
    items.push_back("Back");
    map.push_back(-1);
    return OpenMenuPicker(MenuPickerContext::AlarmList, "Alarms", items, 0, map);
}

bool GlobyMenuController::OpenAlarmDetailPicker(int entry_index) {
    if (entry_index < 0 || entry_index >= static_cast<int>(alarm_entries_.size())) return false;
    selected_alarm_idx_ = entry_index;
    std::vector<std::string> items = {"Delete Alarm", "Back"};
    std::vector<int> map = {1, -1};
    return OpenMenuPicker(MenuPickerContext::AlarmAction, alarm_entries_[entry_index].message, items, 1, map);
}

bool GlobyMenuController::OpenSettingActionPicker() {
    std::vector<std::string> items = {"AI Agent", "Wi-Fi", "Appearance", "Language", "System", "Back"};
    return OpenMenuPicker(MenuPickerContext::SettingAction, "Settings", items, 0);
}

bool GlobyMenuController::OpenSoundScreenPicker() {
    int vol = host_ ? host_->GetVolume() : 70;
    int br = host_ ? host_->GetBrightness() : 80;
    std::vector<std::string> items = {
        "Volume: " + std::to_string(vol) + "%",
        "Brightness: " + std::to_string(br) + "%",
        "Theme",
        "LCD Setting",
        "Back",
    };
    return OpenMenuPicker(MenuPickerContext::SoundScreenAction, "Appearance", items, 0);
}

namespace {

std::string FormatPowerOffTimeoutLabel(int seconds) {
    if (seconds < 3600) {
        return std::to_string(seconds / 60) + globy::Tr("m", " phút");
    }
    int hours = seconds / 3600;
    int minutes = (seconds % 3600) / 60;
    if (minutes == 0) {
        return std::to_string(hours) + globy::Tr("h", " giờ");
    }
    return std::to_string(hours) + globy::Tr("h ", "g ") + std::to_string(minutes) + globy::Tr("m", "p");
}

std::vector<int> GetPowerTimeoutOptions() {
    return {5 * 60, 15 * 60, 30 * 60, 45 * 60, 60 * 60, 90 * 60, 120 * 60, 180 * 60};
}

} // namespace

bool GlobyMenuController::OpenSystemPicker() {
    std::string sd_info = host_ ? host_->GetSdCardStorageString() : "No SDCard";
    std::vector<std::string> items = {"Auto Update", "Power", "About speaker", sd_info, "Back"};
    return OpenMenuPicker(MenuPickerContext::SystemAction, "System", items, 0);
}

bool GlobyMenuController::OpenVolumeAdjustPicker() {
    int vol = host_ ? host_->GetVolume() : 70;
    std::vector<std::string> items = {"Volume: " + std::to_string(vol) + "%", "Done"};
    return OpenMenuPicker(MenuPickerContext::VolumeAdjust, "Volume", items, 0);
}

bool GlobyMenuController::OpenBrightnessAdjustPicker() {
    int br = host_ ? host_->GetBrightness() : 80;
    std::vector<std::string> items = {"Brightness: " + std::to_string(br) + "%", "Done"};
    return OpenMenuPicker(MenuPickerContext::BrightnessAdjust, "Brightness", items, 0);
}

bool GlobyMenuController::OpenOtaSettingPicker() {
    std::string url = host_ ? host_->GetSettingsString("wifi", "ota_url_custom", "http://ota.globy.tech/") : "";
    bool is_yes = (url != "disabled");
    std::vector<std::string> items = {
        std::string(is_yes ? "* " : "  ") + "Yes",
        std::string(!is_yes ? "* " : "  ") + "No",
        "Back",
    };
    return OpenMenuPicker(MenuPickerContext::OtaSettingAction, "Auto Update", items, is_yes ? 0 : 1);
}

bool GlobyMenuController::OpenPowerPicker() {
    bool save_en = host_ ? (host_->GetSettingsInt("power", "save_en",
                               host_->GetSettingsInt("wifi", "sleep_mode", 1)) != 0)
                         : true;
    int off_sec = host_ ? host_->GetSettingsInt("power", "off_sec", 30 * 60) : (30 * 60);
    if (off_sec < 60) off_sec = 30 * 60;

    std::vector<std::string> items = {
        "Restart",
        "Shut Down",
        std::string("Save Power: ") + (save_en ? "Yes" : "No"),
        std::string("Power Off: ") + (save_en ? FormatPowerOffTimeoutLabel(off_sec) : "Off"),
        "Back",
    };
    return OpenMenuPicker(MenuPickerContext::PowerAction, "Power", items, 0);
}

bool GlobyMenuController::OpenPowerTimeoutPicker() {
    int cur_sec = host_ ? host_->GetSettingsInt("power", "off_sec", 30 * 60) : (30 * 60);
    if (cur_sec < 60) cur_sec = 30 * 60;
    auto options = GetPowerTimeoutOptions();
    std::vector<std::string> items;
    int initial_index = 0;
    for (size_t i = 0; i < options.size(); ++i) {
        bool selected = (options[i] == cur_sec);
        if (selected) initial_index = static_cast<int>(i);
        items.push_back((selected ? "* " : "  ") + FormatPowerOffTimeoutLabel(options[i]));
    }
    items.push_back("Back");
    return OpenMenuPicker(MenuPickerContext::PowerTimeoutAction, "Power Timer", items, initial_index);
}

bool GlobyMenuController::OpenRestartConfirmPicker() {
    std::vector<std::string> items = {"Yes", "No"};
    return OpenMenuPicker(MenuPickerContext::RestartConfirm, "Restart?", items, 1);
}

bool GlobyMenuController::OpenShutdownConfirmPicker() {
    std::vector<std::string> items = {"Yes", "No"};
    return OpenMenuPicker(MenuPickerContext::ShutdownConfirm, "Shut Down?", items, 1);
}

bool GlobyMenuController::OpenDeviceInfoPicker() {
    std::string mac = host_ ? host_->GetDeviceMac() : "";
    std::string fw = host_ ? host_->GetFirmwareVersion() : "2.6.0";
    std::string model = host_ ? host_->GetBoardModelName() : "Globy Pro";
    std::vector<std::string> items = {
        "Mac: " + mac,
        "Firmware: " + fw,
        "Model: " + model,
        "Back",
    };
    std::vector<int> map = {0, 1, 2, -1};
    return OpenMenuPicker(MenuPickerContext::DeviceInfo, "About speaker", items, 3, map);
}

bool GlobyMenuController::OpenLcdSettingPicker() {
    std::vector<std::string> items = {"Back", "GC9301/GC9309NA", "JD9853"};
    std::vector<int> map = {-1, 1, 2};
    return OpenMenuPicker(MenuPickerContext::LcdSettingAction, "LCD Setting", items, 0, map);
}

bool GlobyMenuController::OpenThemeSettingPicker() {
    int cur = 0;
    if (idle_screen_) {
        cur = static_cast<int>(idle_screen_->GetTheme());
        original_theme_ = cur;
    }
    std::vector<std::string> items = {
        "Back", "Candy Pink", "Sunny Orange", "Pastel Blue", "Butter Yellow", "Dark Premium"
    };
    std::vector<int> map = {-1, 0, 1, 2, 3, 4};
    int initial_idx = (cur >= 0 && cur <= 4) ? (cur + 1) : 1;
    return OpenMenuPicker(MenuPickerContext::ThemeSettingAction, "Theme", items, initial_idx, map);
}

bool GlobyMenuController::OpenLanguageSettingPicker() {
    const int cur = globy::IsVietnamese() ? 1 : 0;
    std::vector<std::string> items = {
        std::string(cur == 0 ? "* " : "  ") + "English",
        std::string(cur == 1 ? "* " : "  ") + "Tiếng Việt",
        "Back",
    };
    std::vector<int> map = {0, 1, -1};
    return OpenMenuPicker(MenuPickerContext::LanguageSettingAction, "Language", items, cur, map);
}

bool GlobyMenuController::OpenWifiPicker() {
    std::vector<std::string> items;
    std::vector<int> map;
    int initial_index = 0;

    items.push_back("New Wifi");
    map.push_back(-10);

    if (host_) {
        auto saved = host_->GetSavedWifiList();
        for (size_t i = 0; i < saved.size(); ++i) {
            std::string row = saved[i].ssid;
            if (saved[i].rssi > -120) {
                row += " (" + std::to_string(saved[i].rssi) + "dBm)";
            }
            if (saved[i].is_current) {
                row += " - connected";
            }
            items.push_back(std::move(row));
            map.push_back(saved[i].index);
        }
    }

    items.push_back("Reset Wi-Fi");
    map.push_back(-2);
    items.push_back("Back");
    map.push_back(-3);
    return OpenMenuPicker(MenuPickerContext::WifiAction, "Wi-Fi", items, initial_index, map);
}

bool GlobyMenuController::OpenWifiAddConfirmPicker() {
    std::vector<std::string> items = {"Yes", "No"};
    return OpenMenuPicker(MenuPickerContext::WifiAddConfirm, "Add New WiFi?", items, 0);
}

bool GlobyMenuController::OpenWifiResetConfirmPicker() {
    std::vector<std::string> items = {"Yes", "No"};
    return OpenMenuPicker(MenuPickerContext::WifiResetConfirm, "Clear Saved WiFi?", items, 1);
}

bool GlobyMenuController::StartAiTalkFromMenu() {
    GlobyBridge::GetInstance().StopAllMedia();
    if (host_) {
        host_->EnsureIdleForMedia();
        std::string child_name = host_->GetSettingsString("wifi", "child_name", "Buddy");
        if (child_name.empty()) child_name = "Buddy";
        if (child_name.size() > 20) child_name = child_name.substr(0, 20);
        std::string prompt = "Kids companion roleplay. Greet the child exactly like this: Welcome back " +
                             child_name + ", what would you like to talk today?";
        host_->SendPromptToAi(prompt);
    }
    return true;
}

bool GlobyMenuController::StartLearnPlayPrompt(const char* prompt, const char* alert_title) {
    GlobyBridge::GetInstance().StopAllMedia();
    if (host_) {
        host_->EnsureIdleForMedia();
        host_->SendPromptToAi(prompt);
        host_->Alert(globy::Tr("Learn", "Học tập"), alert_title, "quiz");
    }
    return true;
}

bool GlobyMenuController::ConfirmMenuPickerSelection() {
    if (picker_ctx_ == MenuPickerContext::None) return false;
    const int item = (picker_index_ >= 0 && picker_index_ < static_cast<int>(picker_map_.size()))
                         ? picker_map_[picker_index_] : picker_index_;
    bool ok = false;
    bool keep_open = false;

    switch (picker_ctx_) {
        case MenuPickerContext::MusicRoot:
            if (item == 0) {
                ok = OpenOnlinePlaylistPicker();
                keep_open = ok;
            } else if (item == 1) {
                ok = OpenSdDirectoryPicker();
                keep_open = ok;
            } else {
                keep_main_menu_open_ = true;
                ok = true;
            }
            break;

        case MenuPickerContext::SdDirectory:
            if (item == -1) {
                if (host_ && host_->IsOfflineMode()) {
                    keep_main_menu_open_ = true;
                    ok = true;
                } else {
                    ok = OpenMusicRootPicker();
                    keep_open = ok;
                }
            } else if (item >= 0 && item < static_cast<int>(sd_picker_dirs_.size())) {
                ok = OpenSdTrackPicker(sd_picker_dirs_[item]);
                keep_open = ok;
            } else {
                ok = true;
                keep_open = true;
            }
            break;

        case MenuPickerContext::SdTrack:
            if (item == -1) {
                ok = OpenSdDirectoryPicker();
                keep_open = ok;
            } else if (item == -2) {
                ok = true;
                keep_open = true;
            } else if (auto* sd = GlobyBridge::GetInstance().GetSdMusic()) {
                std::string track_name = (picker_index_ >= 0 && picker_index_ < static_cast<int>(picker_items_.size()))
                                             ? picker_items_[picker_index_] : current_sd_dir_;
                GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::SdMusic);
                if (host_) host_->EnsureIdleForMedia();
                CloseMenuPicker();
                if (idle_screen_) {
                    idle_screen_->SelectMainMenuItem();
                    idle_screen_->HideIdleScreen();
                }
                GlobyBridge::GetInstance().StartMediaLoadingVisualizer(
                    GlobyBridge::MediaType::SdMusic, track_name);
                if (host_) {
                    host_->ShowNotification(globy::Tr("Loading...", "Đang tải..."));
                    host_->Schedule([sd, item]() {
                        sd->SetShuffleMode(false);
                        sd->SetRepeatMode(Esp32SdMusic::RepeatMode::RepeatAll);
                        if (!sd->SetTrack(item)) {
                            GlobyBridge::GetInstance().EndMediaLoading(true);
                        }
                    });
                }
                keep_open = true;
                ok = true;
            }
            break;

        case MenuPickerContext::OnlinePlaylist:
            if (item == -1) {
                ok = OpenMusicRootPicker();
                keep_open = ok;
            } else if (item == -2) {
                ok = true;
                keep_open = true;
            } else if (auto* music = GlobyBridge::GetInstance().GetMusic();
                       music && item >= 0 && item < static_cast<int>(online_playlists_.size())) {
                std::string cat_id = online_playlists_[item].id;
                std::string cat_name = online_playlists_[item].name;
                GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::OnlineMusic);
                if (host_) host_->EnsureIdleForMedia();
                CloseMenuPicker();
                if (idle_screen_) {
                    idle_screen_->SelectMainMenuItem();
                    idle_screen_->HideIdleScreen();
                }
                if (host_) {
                    GlobyBridge::GetInstance().StartMediaLoadingVisualizer(
                        GlobyBridge::MediaType::OnlineMusic, cat_name);
                    host_->ShowNotification(globy::Tr("Loading...", "Đang tải..."));
                    host_->Schedule([music, cat_id, this]() {
                        if (!music->PlayWebCategory(cat_id) && host_) {
                            GlobyBridge::GetInstance().EndMediaLoading(true);
                            host_->Alert("Globy Music", globy::Tr("Failed to load playlist.", "Không tải được danh sách."), "sad");
                        }
                    });
                }
                keep_open = true;
                ok = true;
            }
            break;

        case MenuPickerContext::RadioStation:
            if (item < 0) {
                keep_main_menu_open_ = true;
                ok = true;
            } else if (auto* radio = GlobyBridge::GetInstance().GetRadio()) {
                auto stations = radio->GetStationList();
                if (item >= 0 && item < static_cast<int>(stations.size())) {
                    std::string station = stations[item];
                    GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::Radio);
                    if (host_) host_->EnsureIdleForMedia();
                    CloseMenuPicker();
                    if (idle_screen_) {
                        idle_screen_->SelectMainMenuItem();
                        idle_screen_->HideIdleScreen();
                    }
                    if (host_) {
                        GlobyBridge::GetInstance().StartMediaLoadingVisualizer(
                            GlobyBridge::MediaType::Radio, station);
                        host_->ShowNotification(globy::Tr("Loading...", "Đang tải..."));
                        struct RadioTaskCtx {
                            Esp32Radio* radio;
                            IGlobyHost* host;
                            std::string station;
                        };
                        auto* ctx = new RadioTaskCtx{radio, host_, station};
                        if (xTaskCreate([](void* arg) {
                                auto* c = static_cast<RadioTaskCtx*>(arg);
                                bool play_ok = c->radio && c->radio->PlayStation(c->station);
                                if (!play_ok && c->host) {
                                    c->host->Schedule([h = c->host]() {
                                        GlobyBridge::GetInstance().EndMediaLoading(true);
                                        h->Alert("Radio", globy::Tr("Failed to play station.", "Không phát được kênh."), "sad");
                                    });
                                }
                                delete c;
                                vTaskDelete(nullptr);
                            }, "radio_tune", 10240, ctx, 4, nullptr) != pdPASS) {
                            delete ctx;
                            GlobyBridge::GetInstance().EndMediaLoading(true);
                            host_->Alert("Radio", globy::Tr("Out of memory.", "Hết bộ nhớ."), "sad");
                        }
                    }
                    keep_open = true;
                    ok = true;
                }
            }
            break;

        case MenuPickerContext::AlarmList:
            if (item == -1) {
                keep_main_menu_open_ = true;
                ok = true;
            } else if (item >= 0) {
                ok = OpenAlarmDetailPicker(item);
                keep_open = ok;
            }
            break;

        case MenuPickerContext::AlarmAction:
            if (item == 1 && selected_alarm_idx_ >= 0 &&
                selected_alarm_idx_ < static_cast<int>(alarm_entries_.size())) {
                if (auto* timer = GlobyBridge::GetInstance().GetGeneralTimer()) {
                    timer->DeleteAlarmByIndex(alarm_entries_[selected_alarm_idx_].timer_index);
                }
            }
            ok = OpenAlarmListPicker();
            keep_open = ok;
            break;

        case MenuPickerContext::AiTalkAction:
            switch (picker_index_) {
                case 0: ok = StartAiTalkFromMenu(); break;
                case 1: ok = StartLearnPlayPrompt("English word guess game. Greet briefly and describe a simple English word.", globy::Tr("Guess Word!", "Đoán từ!")); break;
                case 2: ok = StartLearnPlayPrompt("2-player English Word Chain game (AI and Kid). AI starts with a word!", globy::Tr("Word Chain!", "Nối từ!")); break;
                case 3: ok = StartLearnPlayPrompt("Kids math teacher roleplay. Greet briefly and immediately ask a simple math question.", globy::Tr("Fun Math!", "Toán vui!")); break;
                case 4: ok = StartLearnPlayPrompt("Kids trivia host roleplay. Greet briefly and ask a simple trivia question.", globy::Tr("Quiz Time!", "Đố vui!")); break;
                case 5: ok = StartLearnPlayPrompt("You are GLOBY AI Tutor for kids. Greet warmly, ask what school topic or English question they want help with today, and explain step by step.", globy::Tr("AI Tutor!", "Gia sư AI!")); break;
                case 6: ok = StartLearnPlayPrompt("Interactive storytelling with kids in simple English. Start a mini-story!", globy::Tr("Story Time!", "Kể chuyện!")); break;
                case 7: ok = StartLearnPlayPrompt("English True or False game for kids. State a fun statement!", globy::Tr("True or False!", "Đúng hay Sai!")); break;
                case 8: ok = StartLearnPlayPrompt("Kids English roleplay game! Suggest 3 fun scenarios to pick!", globy::Tr("Roleplay Game!", "Đóng vai!")); break;
                case 9:
                    keep_main_menu_open_ = true;
                    ok = true;
                    break;
                default: break;
            }
            break;

        case MenuPickerContext::ClockAction:
            switch (picker_index_) {
                case 0:
                    ok = GlobyFocus::GetInstance().OpenAlarmOverlay();
                    keep_main_menu_open_ = ok;
                    break;
                case 1:
                    ok = GlobyFocus::GetInstance().OpenOverlay();
                    keep_main_menu_open_ = ok;
                    break;
                case 2:
                    keep_main_menu_open_ = true;
                    ok = true;
                    break;
                default: break;
            }
            break;

        case MenuPickerContext::LearnPlayAction:
            switch (picker_index_) {
                case 0:
                    ok = GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Vocabulary);
                    keep_main_menu_open_ = ok;
                    break;
                case 1:
                    ok = GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Speaking);
                    keep_main_menu_open_ = ok;
                    break;
                case 2:
                    ok = GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Presentation);
                    keep_main_menu_open_ = ok;
                    break;
                case 3:
                    ok = GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Rewards);
                    keep_main_menu_open_ = ok;
                    break;
                case 4:
                    keep_main_menu_open_ = true;
                    ok = true;
                    break;
                default: break;
            }
            break;

        case MenuPickerContext::SettingAction: {
            if (picker_index_ < 0 || picker_index_ >= static_cast<int>(picker_items_.size())) break;
            const std::string sel = picker_items_[picker_index_];
            if (sel == "AI Agent") {
                if (host_ && host_->IsOfflineMode()) {
                    host_->ShowNotification(globy::Tr("Requires Wi-Fi", "Cần kết nối Wi-Fi"));
                    keep_open = true;
                    ok = true;
                    break;
                }
                auto& qr = qrcode::QRCodeDisplay::GetInstance();
                if (qr.IsDisplayed()) {
                    qr.Clear();
                    ok = true;
                } else if (host_) {
                    std::string mac = host_->GetDeviceMac();
                    std::string mac_compact;
                    for (unsigned char ch : mac) {
                        if (std::isalnum(ch)) mac_compact.push_back(static_cast<char>(std::tolower(ch)));
                    }
                    std::string url = "https://app.globy.tech/role?mac=" + mac_compact;
                    ok = qr.Show(url, globy::Tr("AI Agent Setup\nReboot speaker to apply.", "Cài đặt Trợ lý AI\nKhởi động lại để áp dụng."));
                }
            } else if (sel == "Wi-Fi") {
                ok = OpenWifiPicker();
                keep_open = ok;
            } else if (sel == "Appearance") {
                ok = OpenSoundScreenPicker();
                keep_open = ok;
            } else if (sel == "Language") {
                ok = OpenLanguageSettingPicker();
                keep_open = ok;
            } else if (sel == "System") {
                ok = OpenSystemPicker();
                keep_open = ok;
            } else {
                keep_main_menu_open_ = true;
                ok = true;
            }
            break;
        }

        case MenuPickerContext::SoundScreenAction: {
            const std::string sel = picker_items_[picker_index_];
            if (sel.rfind("Volume", 0) == 0) { ok = OpenVolumeAdjustPicker(); keep_open = ok; }
            else if (sel.rfind("Brightness", 0) == 0) { ok = OpenBrightnessAdjustPicker(); keep_open = ok; }
            else if (sel == "Theme") { ok = OpenThemeSettingPicker(); keep_open = ok; }
            else if (sel == "LCD Setting") { ok = OpenLcdSettingPicker(); keep_open = ok; }
            else { ok = OpenSettingActionPicker(); keep_open = ok; }
            break;
        }

        case MenuPickerContext::SystemAction: {
            const std::string sel = picker_items_[picker_index_];
            if (sel == "Auto Update") { ok = OpenOtaSettingPicker(); keep_open = ok; }
            else if (sel == "Power") { ok = OpenPowerPicker(); keep_open = ok; }
            else if (sel == "About speaker") { ok = OpenDeviceInfoPicker(); keep_open = ok; }
            else if (sel.rfind("SD:", 0) == 0 || sel == "No SDCard") { ok = true; keep_open = true; }
            else { ok = OpenSettingActionPicker(); keep_open = ok; }
            break;
        }

        case MenuPickerContext::VolumeAdjust:
        case MenuPickerContext::BrightnessAdjust:
            ok = OpenSoundScreenPicker();
            keep_open = ok;
            break;

        case MenuPickerContext::OtaSettingAction:
            if (picker_index_ == 0 && host_) {
                host_->SetSettingsString("wifi", "ota_url_custom", "http://ota.globy.tech/");
            } else if (picker_index_ == 1 && host_) {
                host_->SetSettingsString("wifi", "ota_url_custom", "disabled");
            }
            ok = OpenSystemPicker();
            keep_open = ok;
            break;

        case MenuPickerContext::PowerAction:
            if (picker_index_ == 0) {
                ok = OpenRestartConfirmPicker();
                keep_open = ok;
            } else if (picker_index_ == 1) {
                ok = OpenShutdownConfirmPicker();
                keep_open = ok;
            } else if (picker_index_ == 2 && host_) {
                bool cur = (host_->GetSettingsInt("power", "save_en",
                                host_->GetSettingsInt("wifi", "sleep_mode", 1)) != 0);
                bool next = !cur;
                host_->SetSettingsInt("power", "save_en", next ? 1 : 0);
                host_->SetSettingsInt("wifi", "sleep_mode", next ? 1 : 0);
                host_->ApplyPowerSaveSettings();
                host_->ShowNotification(globy::Tr(next ? "Save Power: Yes" : "Save Power: No",
                                                 next ? "Tiết kiệm pin: Bật" : "Tiết kiệm pin: Tắt"));
                ok = OpenPowerPicker();
                keep_open = ok;
            } else if (picker_index_ == 3 && host_) {
                bool save_en = (host_->GetSettingsInt("power", "save_en",
                                    host_->GetSettingsInt("wifi", "sleep_mode", 1)) != 0);
                if (!save_en) {
                    host_->ShowNotification(globy::Tr("Save Power is OFF", "Tiết kiệm pin đang Tắt"));
                    ok = OpenPowerPicker();
                } else {
                    ok = OpenPowerTimeoutPicker();
                }
                keep_open = ok;
            } else {
                ok = OpenSystemPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::PowerTimeoutAction: {
            auto options = GetPowerTimeoutOptions();
            if (host_ && picker_index_ >= 0 && picker_index_ < static_cast<int>(options.size())) {
                int sec = options[picker_index_];
                host_->SetSettingsInt("power", "off_sec", sec);
                host_->ApplyPowerSaveSettings();
                host_->ShowNotification(std::string(globy::Tr("Power Off: ", "Tự tắt: ")) + FormatPowerOffTimeoutLabel(sec));
            }
            ok = OpenPowerPicker();
            keep_open = ok;
            break;
        }

        case MenuPickerContext::RestartConfirm:
            if (picker_index_ == 0 && host_) {
                host_->ShowNotification(globy::Tr("Restarting...", "Đang khởi động lại..."));
                host_->Reboot();
                ok = true;
            } else {
                ok = OpenPowerPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::ShutdownConfirm:
            if (picker_index_ == 0 && host_) {
                host_->ShowNotification(globy::Tr("Shutting down...", "Đang tắt nguồn..."));
                ok = host_->RequestShutdown();
                if (!ok) {
                    host_->ShowNotification(globy::Tr("Shutdown N/A", "Không hỗ trợ tắt"));
                    ok = OpenPowerPicker();
                    keep_open = ok;
                }
            } else {
                ok = OpenPowerPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::DeviceInfo:
            if (item == -1) {
                ok = OpenSystemPicker();
                keep_open = ok;
            } else {
                ok = true;
                keep_open = true;
            }
            break;

        case MenuPickerContext::LcdSettingAction:
            if (item == -1) {
                ok = OpenSoundScreenPicker();
                keep_open = ok;
            } else if (host_) {
                host_->SetLcdDriverType(item);
                ok = true;
            }
            break;

        case MenuPickerContext::ThemeSettingAction:
            if (item == -1) {
                if (idle_screen_) idle_screen_->RestoreSavedTheme();
                ok = OpenSoundScreenPicker();
                keep_open = ok;
            } else if (idle_screen_) {
                idle_screen_->SetTheme(static_cast<IdleScreen::Theme>(item));
                idle_screen_->ClearMainMenuPicker();
                ok = true;
                keep_open = false;
            }
            break;

        case MenuPickerContext::LanguageSettingAction:
            if (item == 0 || item == 1) {
                globy::SetVietnamese(item == 1);
                if (host_) {
                    host_->SetSettingsInt("idle_screen", "lang", item);
                    host_->ShowNotification(item == 1 ? "Ngôn ngữ: Tiếng Việt" : "Language: English");
                }
                if (idle_screen_) {
                    idle_screen_->RestoreSavedTheme();
                    idle_screen_->RefreshLocalization();
                }
                ok = OpenSettingActionPicker();
                keep_open = ok;
            } else {
                ok = OpenSettingActionPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::WifiAction:
            if (item == -10) {
                ok = OpenWifiAddConfirmPicker();
                keep_open = ok;
            } else if (item == -2) {
                ok = OpenWifiResetConfirmPicker();
                keep_open = ok;
            } else if (item == -3) {
                ok = OpenSettingActionPicker();
                keep_open = ok;
            } else if (item >= 0 && host_) {
                host_->ShowNotification(globy::Tr("Switching Wi-Fi...", "Đang đổi Wi-Fi..."));
                host_->SelectSavedWifi(item);
                ok = true;
            } else {
                ok = OpenSettingActionPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::WifiAddConfirm:
            if (picker_index_ == 0 && host_) {
                if (idle_screen_) {
                    idle_screen_->HideIdleScreen();
                }
                host_->ShowNotification(globy::Tr("Wi-Fi Setup...", "Cài đặt Wi-Fi..."));
                host_->ResetWifiConfiguration();
                ok = true;
            } else {
                ok = OpenWifiPicker();
                keep_open = ok;
            }
            break;

        case MenuPickerContext::WifiResetConfirm:
            if (picker_index_ == 0 && host_) {
                host_->ClearSavedWifi();
                host_->ShowNotification(globy::Tr("Wi-Fi Cleared", "Đã xóa Wi-Fi"));
            }
            ok = OpenWifiPicker();
            keep_open = ok;
            break;

        default:
            break;
    }

    if (!keep_open) {
        CloseMenuPicker();
    }
    return ok;
}

bool GlobyMenuController::ActivateMainMenuSelection() {
    if (!idle_screen_ || !idle_screen_->IsMainMenuVisible()) return false;

    if (picker_ctx_ != MenuPickerContext::None) {
        bool picker_ok = ConfirmMenuPickerSelection();
        if (picker_ctx_ == MenuPickerContext::None) {
            if (keep_main_menu_open_) {
                keep_main_menu_open_ = false;
            } else {
                idle_screen_->SelectMainMenuItem();
            }
        }
        return picker_ok;
    }

    auto item = idle_screen_->GetMainMenuItem();
    if (host_ && host_->IsOfflineMode() &&
        (item == IdleScreen::MainMenuItem::AiTalk || item == IdleScreen::MainMenuItem::Radio)) {
        host_->ShowNotification(globy::Tr("Requires Wi-Fi", "Cần kết nối Wi-Fi"));
        return false;
    }
    switch (item) {
        case IdleScreen::MainMenuItem::AiTalk:
            return OpenAiTalkPicker();
        case IdleScreen::MainMenuItem::SdMusic:
            return OpenMusicRootPicker();
        case IdleScreen::MainMenuItem::LearnPlay:
            return OpenLearnPlayPicker();
        case IdleScreen::MainMenuItem::Radio:
            return OpenRadioStationPicker();
        case IdleScreen::MainMenuItem::AlarmClock:
            return GlobyFocus::GetInstance().OpenOverlay();
        case IdleScreen::MainMenuItem::Setting:
            return OpenSettingActionPicker();
        default:
            idle_screen_->SelectMainMenuItem();
            return true;
    }
}

} // namespace globy
