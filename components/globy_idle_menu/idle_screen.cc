#include "idle_screen.h"
#include "idle_ui_assets.h"
#include "globy_host_if.h"
#include "globy_battery_icon.h"
#include "globy_vi_fonts.h"
#include "globy_bridge.h"
#include "globy_focus.h"
#include "globy_learn.h"
#include "general_timer.h"
#include <material_symbols.h>

LV_FONT_DECLARE(font_material_symbols_20_4);
LV_FONT_DECLARE(lv_font_clock_68);

#include <esp_log.h>
#include <esp_random.h>
#include <cstring>
#include <cctype>
#include <array>
#include <vector>
#include <sstream>
#include <string_view>

#ifdef CONFIG_ENABLE_IDLE_SCREEN
#ifndef DEFAULT_THEME_VAL
#ifdef CONFIG_DEFAULT_THEME_VAL
#define DEFAULT_THEME_VAL CONFIG_DEFAULT_THEME_VAL
#else
#define DEFAULT_THEME_VAL 1
#endif
#endif
#include <time.h>
#include <sys/time.h>

namespace {
class GlobyDisplayLock {
public:
    explicit GlobyDisplayLock(globy::IGlobyHost* host) : host_(host) {
        if (host_) locked_ = host_->LockDisplay(0);
    }
    ~GlobyDisplayLock() {
        if (host_ && locked_) host_->UnlockDisplay();
    }
private:
    globy::IGlobyHost* host_ = nullptr;
    bool locked_ = false;
};
} // namespace
#endif

#define TAG "IdleScreen"

#ifdef CONFIG_ENABLE_IDLE_SCREEN

namespace {
struct ThemePalette {
    uint32_t bg_top;
    uint32_t bg_bottom;
    uint32_t logo;
    uint32_t slogan;
    uint32_t card_bg;
    uint32_t card_border;
    uint32_t time_text;
    uint32_t weekday_chip_bg;
    uint32_t date_chip_bg;
    uint32_t greeting_text;
    uint32_t greeting_name;
};

ThemePalette GetThemePalette(IdleScreen::Theme theme) {
    if (theme == IdleScreen::Theme::Orange) {
        return {
            .bg_top = 0xFFD39F,
            .bg_bottom = 0xFFB067,
            .logo = 0xFFFFFF,
            .slogan = 0xFFF8EC,
            .card_bg = 0xFFF7EE,
            .card_border = 0xF6CFA8,
            .time_text = 0xD66A2A,
            .weekday_chip_bg = 0xF08B3A,
            .date_chip_bg = 0x4EA9DA,
            .greeting_text = 0xFFF8EC,
            .greeting_name = 0xFFFFFF,
        };
    }
    if (theme == IdleScreen::Theme::BluePastel) {
        return {
            .bg_top = 0x9EC5E6,
            .bg_bottom = 0x7CA6C9,
            .logo = 0xFFFFFF,
            .slogan = 0xEEF7FF,
            .card_bg = 0xF7FCFF,
            .card_border = 0xB8D8F8,
            .time_text = 0x4A90C2,
            .weekday_chip_bg = 0x3A6A8F,
            .date_chip_bg = 0xEA9CA3,
            .greeting_text = 0xEEF7FF,
            .greeting_name = 0xFFFFFF,
        };
    }
    if (theme == IdleScreen::Theme::Yellow) {
        return {
            .bg_top = 0xFCE89B,
            .bg_bottom = 0xE6C35C,
            .logo = 0xFFFFFF,
            .slogan = 0xFFFFF0,
            .card_bg = 0xFFFFF5,
            .card_border = 0xFFEB99,
            .time_text = 0xB38600,
            .weekday_chip_bg = 0xA6833D,
            .date_chip_bg = 0x71C5A1,
            .greeting_text = 0xFFFFF0,
            .greeting_name = 0xFFFFFF,
        };
    }
    if (theme == IdleScreen::Theme::Dark) {
        return {
            .bg_top = 0x11243B,
            .bg_bottom = 0x11243B,
            .logo = 0xF2F7FF,
            .slogan = 0xA4BFD8,
            .card_bg = 0x1D344D,
            .card_border = 0x294E6B,
            .time_text = 0xF2F7FF,
            .weekday_chip_bg = 0x294E6B,
            .date_chip_bg = 0x79D2FF,
            .greeting_text = 0xA4BFD8,
            .greeting_name = 0xF2F7FF,
        };
    }

    return {
        .bg_top = 0xF4B8BA,
        .bg_bottom = 0xF4B8BA,
        .logo = 0xFFFFFF,
        .slogan = 0xFFF6F6,
        .card_bg = 0xFFF8F8,
        .card_border = 0xEEA8AE,
        .time_text = 0xC44560,
        .weekday_chip_bg = 0xD25570,
        .date_chip_bg = 0x4FC3F7,
        .greeting_text = 0xFFF6F6,
        .greeting_name = 0xFFFFFF,
    };
}

IdleScreen::Theme NextTheme(IdleScreen::Theme theme) {
    switch (theme) {
        case IdleScreen::Theme::Pink:
            return IdleScreen::Theme::Orange;
        case IdleScreen::Theme::Orange:
            return IdleScreen::Theme::BluePastel;
        case IdleScreen::Theme::BluePastel:
            return IdleScreen::Theme::Yellow;
        case IdleScreen::Theme::Yellow:
            return IdleScreen::Theme::Dark;
        case IdleScreen::Theme::Dark:
        default:
            return IdleScreen::Theme::Pink;
    }
}

const char* ThemeName(IdleScreen::Theme theme) {
    switch (theme) {
        case IdleScreen::Theme::Pink:
            return "pink";
        case IdleScreen::Theme::Orange:
            return "orange";
        case IdleScreen::Theme::BluePastel:
            return "blue";
        case IdleScreen::Theme::Yellow:
            return "yellow";
        case IdleScreen::Theme::Dark:
            return "dark";
        default:
            return "unknown";
    }
}

std::string Utf8Truncate(const std::string& s, size_t max_chars) {
    std::string out;
    size_t count = 0;
    for (size_t i = 0; i < s.size() && count < max_chars;) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t char_len = 1;
        if ((c & 0xE0) == 0xC0) char_len = 2;
        else if ((c & 0xF0) == 0xE0) char_len = 3;
        else if ((c & 0xF8) == 0xF0) char_len = 4;
        if (i + char_len > s.size()) break;
        out.append(s, i, char_len);
        i += char_len;
        ++count;
    }
    return out;
}

void StopDayNightIconAnim(lv_obj_t* obj) {
    if (!obj) return;
    lv_anim_delete(obj, nullptr);
    lv_obj_set_y(obj, 44);
    lv_obj_set_style_image_opa(obj, LV_OPA_COVER, 0);
}

void StartDayNightIconAnim(lv_obj_t* obj, int32_t base_y = 44) {
    if (!obj) return;
    StopDayNightIconAnim(obj);

    lv_anim_t a_y;
    lv_anim_init(&a_y);
    lv_anim_set_var(&a_y, obj);
    lv_anim_set_values(&a_y, base_y, base_y - 4);
    lv_anim_set_duration(&a_y, 900);
    lv_anim_set_playback_duration(&a_y, 900);
    lv_anim_set_repeat_count(&a_y, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_repeat_delay(&a_y, 6500);
    lv_anim_set_path_cb(&a_y, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&a_y, [](void* target, int32_t v) {
        lv_obj_set_y(static_cast<lv_obj_t*>(target), v);
    });
    lv_anim_start(&a_y);

    lv_anim_t a_opa;
    lv_anim_init(&a_opa);
    lv_anim_set_var(&a_opa, obj);
    lv_anim_set_values(&a_opa, LV_OPA_COVER, LV_OPA_80);
    lv_anim_set_duration(&a_opa, 900);
    lv_anim_set_playback_duration(&a_opa, 900);
    lv_anim_set_repeat_count(&a_opa, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_repeat_delay(&a_opa, 6500);
    lv_anim_set_path_cb(&a_opa, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&a_opa, [](void* target, int32_t v) {
        lv_obj_set_style_image_opa(static_cast<lv_obj_t*>(target), static_cast<lv_opa_t>(v), 0);
    });
    lv_anim_start(&a_opa);
}

void StartSunSpinAnim(lv_obj_t* obj) {
    if (!obj) return;
    lv_image_set_pivot(obj, 16, 16);
    lv_image_set_scale(obj, 352);
    lv_image_set_rotation(obj, 0);
    StartDayNightIconAnim(obj, 71);
}

void StopMascotAnim(lv_obj_t* obj) {
    if (!obj) return;
    lv_anim_delete(obj, nullptr);
    lv_obj_set_y(obj, 0);
}

void StartMascotAnim(lv_obj_t* obj) {
    if (!obj) return;
    StopMascotAnim(obj);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_values(&a, 0, -2);
    lv_anim_set_duration(&a, 700);
    lv_anim_set_playback_duration(&a, 700);
    lv_anim_set_delay(&a, 3500);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_repeat_delay(&a, 8500);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&a, [](void* target, int32_t v) {
        lv_obj_set_y(static_cast<lv_obj_t*>(target), v);
    });
    lv_anim_start(&a);
}

const std::array<const char*, 4> kGreetingTemplates = {
    "Hi, {name}! Let's Chat",
    "Welcome back, {name}!",
    "Hi, {name}! Ready for fun?",
    "Hi, {name}! Ready for learn?",
};

bool IsLuxiaoban154Board() {
    return false;
}
}  // namespace

// ============= 启用待机界面功能时的完整实现 =============

IdleScreen::IdleScreen(globy::IGlobyHost* host)
    : host_(host),
      is_active_(false),
      is_enabled_(false),
      current_theme_(static_cast<Theme>(DEFAULT_THEME_VAL)),
      last_activity_time_(std::chrono::system_clock::now()),
      idle_container_(nullptr),
      background_img_(nullptr),
      logo_img_(nullptr),
      slogan_label_(nullptr),
      time_label_(nullptr),
      weekday_label_(nullptr),
      date_label_(nullptr),
      greeting_label_(nullptr),
      wifi_icon_label_(nullptr),
      battery_icon_label_(nullptr),
      hour_label_(nullptr),
      minute_label_(nullptr),
      second_label_(nullptr),
      clock_row_(nullptr),
      info_row_(nullptr),
      weekday_chip_(nullptr),
      date_chip_(nullptr),
      day_night_icon_img_(nullptr),
      companion_card_(nullptr),
      companion_mascot_img_(nullptr),
      companion_icon_lbl_(nullptr),
      companion_title_lbl_(nullptr),
      companion_sub_lbl_(nullptr),
      menu_panel_(nullptr),
      menu_stage_(nullptr),
      menu_title_(nullptr),
      menu_hint_label_(nullptr),
      menu_wifi_guide_label_(nullptr),
      picker_row_labels_{},
      menu_rows_{},
      menu_icon_labels_{},
      menu_text_labels_{},
      last_hms_{-1, -1, -1},
      greeting_name_(),
      greeting_template_("Hi, {name}! Let's Chat"),
      greeting_template_index_(-1),
      greeting_mode_cache_(true),
      bottom_line_phase_cache_(-1),
      bottom_line_text_cache_() {
    if (host_) {
        int saved_theme = host_->GetSettingsInt("idle_screen", "theme", -1);
        if (saved_theme < static_cast<int>(Theme::Pink) || saved_theme > static_cast<int>(Theme::Dark)) {
            saved_theme = DEFAULT_THEME_VAL;
            host_->SetSettingsInt("idle_screen", "theme", saved_theme);
        }
        current_theme_ = static_cast<Theme>(saved_theme);
    }
    
    // 创建待机检测定时器（每秒检查一次）
    esp_timer_create_args_t idle_timer_args = {
        .callback = [](void* arg) {
            auto self = static_cast<IdleScreen*>(arg);
            if (self->host_) {
                self->host_->Schedule([self]() {
                    self->CheckIdleTimeout();
                });
            }
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "idle_screen_timer",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&idle_timer_args, &idle_timer_));
    
    // 创建界面更新定时器（每秒更新一次）
    esp_timer_create_args_t update_timer_args = {
        .callback = [](void* arg) {
            auto self = static_cast<IdleScreen*>(arg);
            if (self->host_) {
                self->host_->Schedule([self]() {
                    if (self->is_active_) {
                        self->UpdateDisplay();
                    }
                });
            }
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "idle_screen_update",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&update_timer_args, &update_timer_));
    
    ESP_LOGI(TAG, "IdleScreen initialized, timeout: %d seconds (auto-tracked)", kIdleTimeoutSeconds);
}

IdleScreen::~IdleScreen() {
    Stop();
    
    if (idle_timer_ != nullptr) {
        esp_timer_stop(idle_timer_);
        esp_timer_delete(idle_timer_);
    }
    
    if (update_timer_ != nullptr) {
        esp_timer_stop(update_timer_);
        esp_timer_delete(update_timer_);
    }
    
    DestroyIdleScreenUI();
}

void IdleScreen::Start() {
    if (!is_enabled_) {
        is_enabled_ = true;
        last_activity_time_ = std::chrono::system_clock::now();  // 初始化活动时间
        ESP_ERROR_CHECK(esp_timer_start_periodic(idle_timer_, 1000000));  // 每秒
        ESP_LOGI(TAG, "IdleScreen started");
    }
}

void IdleScreen::Stop() {
    if (is_enabled_) {
        is_enabled_ = false;
        esp_timer_stop(idle_timer_);
        esp_timer_stop(update_timer_);
        HideIdleScreen();
        ESP_LOGI(TAG, "IdleScreen stopped");
    }
}

void IdleScreen::ResetTimer() {
    last_activity_time_ = std::chrono::system_clock::now();
    
    if (is_active_) {
        HideIdleScreen();
    }
}

void IdleScreen::ToggleTheme() {
    current_theme_ = NextTheme(current_theme_);
    if (host_) {
        host_->SetSettingsInt("idle_screen", "theme", static_cast<int>(current_theme_));
    }
    ESP_LOGI(TAG, "Idle theme switched to %s", ThemeName(current_theme_));
    if (!is_active_ || idle_container_ == nullptr) {
        return;
    }
    GlobyDisplayLock lock(host_);
    ApplyThemeStyles();
}

void IdleScreen::SetTheme(Theme theme) {
    current_theme_ = theme;
    if (host_) {
        host_->SetSettingsInt("idle_screen", "theme", static_cast<int>(current_theme_));
    }
    ESP_LOGI(TAG, "Idle theme set to %s", ThemeName(current_theme_));
    if (!is_active_ || idle_container_ == nullptr) {
        return;
    }
    GlobyDisplayLock lock(host_);
    ApplyThemeStyles();
}

void IdleScreen::PreviewTheme(Theme theme) {
    current_theme_ = theme;
    ESP_LOGI(TAG, "Idle theme preview set to %s", ThemeName(current_theme_));
    if (!is_active_ || idle_container_ == nullptr) {
        return;
    }
    GlobyDisplayLock lock(host_);
    ApplyThemeStyles();
}

void IdleScreen::RestoreSavedTheme() {
    if (host_) {
        int saved_theme = host_->GetSettingsInt("idle_screen", "theme", DEFAULT_THEME_VAL);
        current_theme_ = static_cast<Theme>(saved_theme);
    }
    ESP_LOGI(TAG, "Idle theme restored to saved: %s", ThemeName(current_theme_));
    if (!is_active_ || idle_container_ == nullptr) {
        return;
    }
    GlobyDisplayLock lock(host_);
    ApplyThemeStyles();
}

bool IdleScreen::ToggleMainMenu() {
    if (!is_active_) {
        ShowIdleScreen();
    }
    if (idle_container_ == nullptr || menu_panel_ == nullptr) {
        return false;
    }

    GlobyDisplayLock lock(host_);
    menu_visible_ = !menu_visible_;
    if (menu_visible_) {
        if (IsMainMenuItemDisabled(menu_index_)) {
            for (int i = 0; i < 6; ++i) {
                if (!IsMainMenuItemDisabled(i)) {
                    menu_index_ = i;
                    break;
                }
            }
        }
        picker_visible_ = false;
        picker_title_.clear();
        picker_value_.clear();
        lv_obj_clear_flag(menu_panel_, LV_OBJ_FLAG_HIDDEN);
        if (menu_stage_ != nullptr) {
            lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
        }
        for (auto* row : menu_rows_) {
            if (row != nullptr) {
                lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (day_night_icon_img_) {
            StopDayNightIconAnim(day_night_icon_img_);
            lv_obj_add_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
        }
        if (offline_hero_icon_lbl_) {
            StopDayNightIconAnim(offline_hero_icon_lbl_);
            lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
        }
        if (time_label_) lv_obj_add_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
        if (date_label_) lv_obj_add_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
        if (companion_card_) {
            StopMascotAnim(companion_mascot_img_);
            lv_obj_add_flag(companion_card_, LV_OBJ_FLAG_HIDDEN);
        }
        if (greeting_label_ != nullptr) {
            lv_obj_add_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (slogan_label_ != nullptr) {
            lv_obj_clear_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (menu_hint_label_ != nullptr) {
            lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
        }
        UpdateMainMenuStyles();
        last_activity_time_ = std::chrono::system_clock::now();
    } else {
        lv_obj_add_flag(menu_panel_, LV_OBJ_FLAG_HIDDEN);
        if (menu_stage_ != nullptr) {
            lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
        }
        if (slogan_label_ != nullptr) {
            lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (offline_hero_icon_lbl_) {
            StopDayNightIconAnim(offline_hero_icon_lbl_);
            lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
        }
        if (day_night_icon_img_) {
            lv_obj_clear_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
            if (host_ && host_->IsOfflineMode()) {
                lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 71);
                StartSunSpinAnim(day_night_icon_img_);
            } else {
                lv_image_set_scale(day_night_icon_img_, 256);
                lv_image_set_rotation(day_night_icon_img_, 0);
                lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 44);
                StartDayNightIconAnim(day_night_icon_img_);
            }
        }
        if (greeting_label_ != nullptr) {
            if (host_ && host_->IsOfflineMode()) {
                lv_obj_add_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (time_label_) lv_obj_clear_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
        if (date_label_) lv_obj_clear_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
        if (companion_card_) {
            lv_obj_clear_flag(companion_card_, LV_OBJ_FLAG_HIDDEN);
            if (last_companion_state_ <= 0) StartMascotAnim(companion_mascot_img_);
        }
        if (menu_hint_label_ != nullptr) {
            lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    return true;
}

bool IdleScreen::IsMainMenuItemDisabled(int index) const {
    if (host_ && host_->IsOfflineMode()) {
        return index == static_cast<int>(MainMenuItem::AiTalk) ||
               index == static_cast<int>(MainMenuItem::Radio);
    }
    return false;
}

bool IdleScreen::MoveMainMenu(int delta) {
    if (!menu_visible_ || menu_panel_ == nullptr) {
        return false;
    }
    constexpr int kMenuCount = 6;
    const int step = (delta >= 0) ? 1 : -1;
    int next = menu_index_;
    for (int attempt = 0; attempt < kMenuCount; ++attempt) {
        next = (next + step + kMenuCount) % kMenuCount;
        if (!IsMainMenuItemDisabled(next)) {
            menu_index_ = next;
            break;
        }
    }
    last_activity_time_ = std::chrono::system_clock::now();
    GlobyDisplayLock lock(host_);
    UpdateMainMenuStyles();
    return true;
}

IdleScreen::MainMenuItem IdleScreen::GetMainMenuItem() const {
    return static_cast<MainMenuItem>(menu_index_);
}

bool IdleScreen::SelectMainMenuItem() {
    if (!menu_visible_) {
        return false;
    }
    if (IsMainMenuItemDisabled(menu_index_)) {
        if (host_) {
            host_->ShowNotification(globy::Tr("Requires Wi-Fi", "Cần kết nối Wi-Fi"));
        }
        return false;
    }
    if (main_menu_select_cb_) {
        main_menu_select_cb_(GetMainMenuItem());
    }
    last_activity_time_ = std::chrono::system_clock::now();
    menu_visible_ = false;
    if (menu_panel_ != nullptr) {
        GlobyDisplayLock lock(host_);
        lv_obj_add_flag(menu_panel_, LV_OBJ_FLAG_HIDDEN);
        if (slogan_label_ != nullptr) lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
        if (offline_hero_icon_lbl_) {
            StopDayNightIconAnim(offline_hero_icon_lbl_);
            lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
        }
        if (day_night_icon_img_) {
            lv_obj_clear_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
            if (host_ && host_->IsOfflineMode()) {
                lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 71);
                StartSunSpinAnim(day_night_icon_img_);
            } else {
                lv_image_set_scale(day_night_icon_img_, 256);
                lv_image_set_rotation(day_night_icon_img_, 0);
                lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 44);
                StartDayNightIconAnim(day_night_icon_img_);
            }
        }
        if (greeting_label_ != nullptr) {
            if (host_ && host_->IsOfflineMode()) {
                lv_obj_add_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (time_label_) lv_obj_clear_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
        if (date_label_) lv_obj_clear_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
        if (companion_card_) {
            lv_obj_clear_flag(companion_card_, LV_OBJ_FLAG_HIDDEN);
            if (last_companion_state_ <= 0) StartMascotAnim(companion_mascot_img_);
        }
    }
    return true;
}

void IdleScreen::SetMainMenuSelectCallback(std::function<void(MainMenuItem)> cb) {
    main_menu_select_cb_ = std::move(cb);
}

bool IdleScreen::SetMainMenuPicker(const std::string& title, const std::string& value) {
    if (!menu_visible_ || menu_panel_ == nullptr || menu_hint_label_ == nullptr || menu_stage_ == nullptr || menu_title_ == nullptr) {
        return false;
    }
    last_activity_time_ = std::chrono::system_clock::now();
    picker_visible_ = true;
    picker_title_ = title;
    picker_value_ = value;
    const bool is_setting_picker = (picker_title_ == "Setting") ||
                                   (picker_title_ == "Appearance") ||
                                   (picker_title_ == "System") ||
                                   (picker_title_ == "Power") ||
                                   (picker_title_ == "Power Timer") ||
                                   (picker_title_ == "About speaker") ||
                                   (picker_title_ == "Device Info") ||
                                   (picker_title_ == "Device Information") ||
                                   (picker_title_ == "Restart?") ||
                                   (picker_title_ == "Shut Down?") ||
                                   (picker_title_ == "Alarm Edit") ||
                                   (picker_title_ == "Custom OTA") ||
                                   (picker_title_ == "Reset WiFi?") ||
                                   (picker_title_ == "Theme") ||
                                   (picker_title_ == "Clock") ||
                                   (picker_title_ == "Learn");
    const bool is_wifi_picker = (picker_title_ == "Wi-Fi");
    const bool is_list_picker = (value.find('\n') != std::string::npos) ||
                                (value.rfind("> ", 0) == 0) ||
                                (value.rfind("  ", 0) == 0) ||
                                (value.find("[DIR]") != std::string::npos) ||
                                (value.find("[WEB]") != std::string::npos) ||
                                (value.find(".mp3") != std::string::npos) ||
                                (picker_title_ == "Globy Music") ||
                                (picker_title_ == "Music") ||
                                (picker_title_ == "Radio") ||
                                (picker_title_ == "Alarm") ||
                                (picker_title_ == "Alarms") ||
                                (picker_title_ == "Settings") ||
                                (picker_title_ == "LCD Setting") ||
                                is_wifi_picker ||
                                is_setting_picker;
    GlobyDisplayLock lock(host_);
    DestroyLevelAdjustCard();
    lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_TRANSP, 0);
    if (card_picker_title_) lv_obj_add_flag(card_picker_title_, LV_OBJ_FLAG_HIDDEN);
    for (auto* dot : card_picker_dots_) {
        if (dot) lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
    }
    if (card_picker_box_) lv_obj_add_flag(card_picker_box_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(menu_title_, picker_title_.c_str());
    for (auto* row : menu_rows_) {
        if (row != nullptr) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_clear_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
    if (!is_list_picker) {
        for (auto* row_label : picker_row_labels_) {
            if (row_label != nullptr) {
                lv_obj_add_flag(row_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
        lv_obj_set_width(menu_hint_label_, 188);
        lv_obj_align(menu_hint_label_, LV_ALIGN_BOTTOM_MID, 0, -8);
        lv_obj_set_style_text_align(menu_hint_label_, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(menu_hint_label_, LV_LABEL_LONG_WRAP);
        lv_label_set_text(menu_hint_label_, picker_value_.c_str());
        lv_obj_clear_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
        if (menu_wifi_guide_label_ != nullptr) {
            lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);
        }
        return true;
    }

    std::vector<std::string> lines;
    {
        std::stringstream ss(picker_value_);
        std::string line;
        while (std::getline(ss, line, '\n')) {
            if (!line.empty()) {
                lines.push_back(line);
            }
        }
    }

    std::string footer;
    if (!lines.empty() && lines.back().find("Page ") != std::string::npos) {
        footer = lines.back();
        lines.pop_back();
    }

    int row_start_y = 42;
    int row_step_y = 20;
    if (is_setting_picker) {
        const size_t visible = lines.size();
        if (visible <= 2) {
            row_start_y = 62;
            row_step_y = 30;
        } else if (visible == 3) {
            row_start_y = 50;
            row_step_y = 26;
        } else if (visible == 4) {
            row_start_y = 44;
            row_step_y = 22;
        } else {
            row_start_y = 36;
            row_step_y = 22;
        }
    } else if (is_wifi_picker) {
        row_start_y = 36;
        row_step_y = 22;
    }

    for (size_t i = 0; i < picker_row_labels_.size(); ++i) {
        if (picker_row_labels_[i] == nullptr) {
            continue;
        }
        lv_obj_align(picker_row_labels_[i], LV_ALIGN_TOP_LEFT, 0, row_start_y + static_cast<int>(i) * row_step_y);
        if (i < lines.size()) {
            lv_label_set_text(picker_row_labels_[i], lines[i].c_str());
            const bool is_selected_line = (lines[i].find("> ") != std::string::npos);
            lv_label_set_long_mode(
                picker_row_labels_[i],
                is_selected_line ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_CLIP);
            lv_obj_set_style_anim_duration(
                picker_row_labels_[i],
                is_selected_line ? 12000 : 0, 0);
            lv_obj_clear_flag(picker_row_labels_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text(picker_row_labels_[i], "");
            lv_label_set_long_mode(picker_row_labels_[i], LV_LABEL_LONG_CLIP);
            lv_obj_add_flag(picker_row_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (!footer.empty()) {
        if (globy::IsVietnamese()) {
            const size_t pos = footer.find("Page ");
            if (pos != std::string::npos) {
                footer.replace(pos, 5, "Trang ");
            }
        }
        lv_obj_set_width(menu_hint_label_, 86);
        lv_obj_align(menu_hint_label_, LV_ALIGN_TOP_RIGHT, -2, 28);
        lv_obj_set_style_text_align(menu_hint_label_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(menu_hint_label_, LV_LABEL_LONG_CLIP);
        lv_label_set_text(menu_hint_label_, footer.c_str());
        lv_obj_clear_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
    }

    if (menu_wifi_guide_label_ != nullptr) {
        if (is_wifi_picker) {
            lv_label_set_text(menu_wifi_guide_label_,
                              globy::Tr("Select strongest Wi-Fi (closer to 0 dBm)",
                                        "Chọn Wi-Fi mạnh nhất (gần 0 dBm)"));
            lv_obj_clear_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(menu_wifi_guide_label_);
        } else {
            lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    return true;
}

bool IdleScreen::SetCardMenuPicker(const std::string& title,
                                   const std::vector<CardMenuItem>& items,
                                   int selected_index,
                                   const CardMenuTheme& theme) {
    if (!menu_visible_ || menu_panel_ == nullptr || card_picker_box_ == nullptr || items.empty()) {
        return false;
    }
    last_activity_time_ = std::chrono::system_clock::now();
    picker_visible_ = true;
    picker_title_ = title;
    picker_value_.clear();

    const int total = static_cast<int>(items.size());
    const int sel_idx = std::clamp(selected_index, 0, total - 1);
    const int visible_count = std::min(total, 3);
    const int start = (total > 3) ? std::clamp(sel_idx - 1, 0, total - 3) : 0;

    GlobyDisplayLock lock(host_);
    DestroyLevelAdjustCard();
    const bool is_theme_picker = (title == "Theme" || title == "Chủ đề");
    const auto& ui_pal = globy::GetGlobyUiPalette(static_cast<int>(current_theme_));
    if (is_theme_picker || !ui_pal.is_dark) {
        // Transparent overlay so active theme background shows behind submenu cards
        lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_TRANSP, 0);
    } else {
        lv_obj_set_style_bg_color(menu_panel_, lv_color_hex(theme.bg), 0);
        lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_COVER, 0);
    }

    for (auto* row : menu_rows_) {
        if (row != nullptr) lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    if (menu_stage_) lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
    if (menu_hint_label_) lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
    if (menu_wifi_guide_label_) lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);

    if (logo_img_) lv_obj_add_flag(logo_img_, LV_OBJ_FLAG_HIDDEN);
    if (slogan_label_) lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(card_picker_title_,
        lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
    lv_label_set_text(card_picker_title_, title.c_str());
    lv_obj_clear_flag(card_picker_title_, LV_OBJ_FLAG_HIDDEN);

    const int active_dot = (total > 1) ? ((sel_idx == 0) ? 0 : ((sel_idx == total - 1) ? 2 : 1)) : 0;
    for (int i = 0; i < 3; ++i) {
        if (!card_picker_dots_[i]) continue;
        if (total >= 3) {
            const bool is_act = (i == active_dot);
            lv_obj_set_size(card_picker_dots_[i], is_act ? 6 : 4, is_act ? 6 : 4);
            lv_obj_set_style_bg_color(card_picker_dots_[i],
                lv_color_hex(is_act ? (ui_pal.is_dark ? theme.accent : ui_pal.accent)
                                    : (ui_pal.is_dark ? 0x475569 : ui_pal.back_border)), 0);
            lv_obj_clear_flag(card_picker_dots_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(card_picker_dots_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_clear_flag(card_picker_box_, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; ++i) {
        if (i >= visible_count) {
            lv_obj_add_flag(card_picker_cards_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const int idx = start + i;
        const auto& item = items[idx];
        const bool selected = (idx == sel_idx);

        const uint32_t bg = item.is_back
            ? (ui_pal.is_dark ? (selected ? 0x334155 : 0x1E293B) : (selected ? ui_pal.back_sel_bg : ui_pal.back_bg))
            : (item.has_custom_colors
                ? (selected ? item.sel_bg : item.bg)
                : (selected ? theme.card_sel_bg : theme.card_bg));
        const uint32_t bd = item.is_back
            ? (ui_pal.is_dark ? (selected ? 0x94A3B8 : 0x334155) : (selected ? ui_pal.card_sel_border : ui_pal.back_border))
            : (item.has_custom_colors
                ? (selected ? item.sel_border : item.border)
                : (selected ? theme.card_sel_border : theme.card_border));
        const uint32_t ic_col = item.is_back
            ? (ui_pal.is_dark ? 0xCBD5E1 : ui_pal.text_secondary)
            : (item.has_custom_colors ? item.accent : theme.accent);
        const char* ic_txt = item.is_back
            ? MATERIAL_SYMBOLS_ARROW_BACK
            : (item.icon ? item.icon : MATERIAL_SYMBOLS_STAR);
        const uint32_t txt_col = (ui_pal.is_dark || (is_theme_picker && !item.is_back))
            ? 0xFFFFFF
            : ui_pal.text_primary;

        lv_obj_set_style_bg_color(card_picker_cards_[i], lv_color_hex(bg), 0);
        lv_obj_set_style_border_color(card_picker_cards_[i], lv_color_hex(bd), 0);
        lv_obj_set_style_text_color(card_picker_icons_[i], lv_color_hex(ic_col), 0);
        lv_obj_set_style_text_color(card_picker_labels_[i], lv_color_hex(txt_col), 0);
        lv_label_set_text(card_picker_icons_[i], ic_txt);

        lv_label_set_long_mode(
            card_picker_labels_[i],
            selected ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
        lv_obj_set_style_anim_duration(card_picker_labels_[i], selected ? 5000 : 0, 0);
        if (selected && globy::Utf8CharLen(item.label) < 24) {
            std::string padded = item.label + "                    ";
            lv_label_set_text(card_picker_labels_[i], padded.c_str());
        } else {
            lv_label_set_text(card_picker_labels_[i], item.label.c_str());
        }
        lv_obj_clear_flag(card_picker_cards_[i], LV_OBJ_FLAG_HIDDEN);
    }
    return true;
}

void IdleScreen::DestroyLevelAdjustCard() {
    if (level_card_ != nullptr) {
        lv_obj_del(level_card_);
        level_card_ = nullptr;
        level_title_lbl_ = nullptr;
        level_icon_lbl_ = nullptr;
        level_pct_lbl_ = nullptr;
        level_pills_.fill(nullptr);
    }
}

bool IdleScreen::SetLevelAdjustPicker(const std::string& title, const char* icon, int percent) {
    if (!menu_visible_ || menu_panel_ == nullptr) {
        return false;
    }
    last_activity_time_ = std::chrono::system_clock::now();
    picker_visible_ = true;
    picker_title_ = title;
    picker_value_.clear();

    const int pct = std::clamp(percent, 0, 100);
    const auto& ui_pal = globy::GetGlobyUiPalette(static_cast<int>(current_theme_));

    GlobyDisplayLock lock(host_);
    lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_TRANSP, 0);
    for (auto* row : menu_rows_) {
        if (row != nullptr) lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    if (menu_stage_) lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
    if (menu_hint_label_) lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
    if (menu_wifi_guide_label_) lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);
    if (logo_img_) lv_obj_add_flag(logo_img_, LV_OBJ_FLAG_HIDDEN);
    if (slogan_label_) lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
    if (card_picker_title_) {
        lv_obj_set_style_text_color(card_picker_title_,
            lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
        lv_label_set_text(card_picker_title_, title.c_str());
        lv_obj_align(card_picker_title_, LV_ALIGN_TOP_MID, 0, 14);
        lv_obj_clear_flag(card_picker_title_, LV_OBJ_FLAG_HIDDEN);
    }
    for (auto* dot : card_picker_dots_) {
        if (dot) lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
    }
    if (card_picker_box_) lv_obj_add_flag(card_picker_box_, LV_OBJ_FLAG_HIDDEN);

    if (level_card_ == nullptr) {
        level_card_ = lv_obj_create(menu_panel_);
        lv_obj_set_size(level_card_, LV_HOR_RES, LV_VER_RES);
        lv_obj_align(level_card_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_opa(level_card_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(level_card_, 0, 0);
        lv_obj_set_style_pad_all(level_card_, 0, 0);
        lv_obj_clear_flag(level_card_, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* badge = lv_obj_create(level_card_);
        lv_obj_set_size(badge, 56, 56);
        lv_obj_align(badge, LV_ALIGN_CENTER, 0, -61);
        lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(badge, lv_color_hex(ui_pal.card_bg), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_70, 0);
        lv_obj_set_style_border_width(badge, 0, 0);
        lv_obj_set_style_pad_all(badge, 0, 0);
        lv_obj_clear_flag(badge, LV_OBJ_FLAG_SCROLLABLE);

        level_icon_lbl_ = lv_label_create(badge);
        const void* text_font_ptr = nullptr;
        const void* icon_font_ptr = nullptr;
        const void* large_icon_font_ptr = nullptr;
        if (host_) {
            host_->GetFonts(&text_font_ptr, &icon_font_ptr, &large_icon_font_ptr);
        }
        const void* chosen_icon_ptr = large_icon_font_ptr ? large_icon_font_ptr : icon_font_ptr;
        const lv_font_t* icon_font = chosen_icon_ptr ? static_cast<const lv_font_t*>(chosen_icon_ptr) : &lv_font_montserrat_20;
        lv_obj_set_style_text_font(level_icon_lbl_, icon_font, 0);
        lv_obj_set_style_transform_pivot_x(level_icon_lbl_, LV_PCT(50), 0);
        lv_obj_set_style_transform_pivot_y(level_icon_lbl_, LV_PCT(50), 0);
        lv_obj_set_style_transform_scale(level_icon_lbl_, 340, 0);
        lv_obj_center(level_icon_lbl_);

        lv_obj_t* bar_row = lv_obj_create(level_card_);
        lv_obj_set_size(bar_row, LV_SIZE_CONTENT, 32);
        lv_obj_align(bar_row, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_opa(bar_row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(bar_row, 0, 0);
        lv_obj_set_style_pad_all(bar_row, 0, 0);
        lv_obj_set_style_pad_column(bar_row, 5, 0);
        lv_obj_set_flex_flow(bar_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(bar_row, LV_OBJ_FLAG_SCROLLABLE);

        for (size_t i = 0; i < level_pills_.size(); ++i) {
            level_pills_[i] = lv_obj_create(bar_row);
            lv_obj_set_size(level_pills_[i], 14, 28);
            lv_obj_set_style_radius(level_pills_[i], 5, 0);
            lv_obj_set_style_border_width(level_pills_[i], 0, 0);
            lv_obj_set_style_pad_all(level_pills_[i], 0, 0);
            lv_obj_clear_flag(level_pills_[i], LV_OBJ_FLAG_SCROLLABLE);
        }

        level_pct_lbl_ = lv_label_create(level_card_);
        lv_obj_set_width(level_pct_lbl_, LV_HOR_RES);
        lv_obj_set_style_text_align(level_pct_lbl_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(level_pct_lbl_, &lv_font_montserrat_28, 0);
        lv_obj_align(level_pct_lbl_, LV_ALIGN_CENTER, 0, 44);

        lv_obj_t* hint_lbl = lv_label_create(level_card_);
        lv_obj_set_width(hint_lbl, LV_HOR_RES);
        lv_obj_set_style_text_font(hint_lbl, &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(hint_lbl, lv_color_hex(ui_pal.text_secondary), 0);
        lv_obj_set_style_text_align(hint_lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(hint_lbl, globy::Tr("-/+ Adjust  |  Power OK", "-/+ Điều chỉnh | OK: Xong"));
        lv_obj_align(hint_lbl, LV_ALIGN_CENTER, 0, 82);
    }

    lv_obj_set_style_text_color(level_icon_lbl_, lv_color_hex(ui_pal.accent), 0);
    lv_label_set_text(level_icon_lbl_, icon ? icon : MATERIAL_SYMBOLS_VOLUME_UP);

    char pct_buf[12];
    snprintf(pct_buf, sizeof(pct_buf), "%d%%", pct);
    lv_obj_set_style_text_color(level_pct_lbl_, lv_color_hex(ui_pal.text_primary), 0);
    lv_label_set_text(level_pct_lbl_, pct_buf);

    const int full_pills = pct / 10;
    const bool half_pill = ((pct % 10) >= 5);
    for (int i = 0; i < 10; ++i) {
        if (!level_pills_[i]) continue;
        if (i < full_pills) {
            lv_obj_set_style_bg_color(level_pills_[i], lv_color_hex(ui_pal.accent), 0);
            lv_obj_set_style_bg_opa(level_pills_[i], LV_OPA_COVER, 0);
        } else if (i == full_pills && half_pill) {
            lv_obj_set_style_bg_color(level_pills_[i], lv_color_hex(ui_pal.accent), 0);
            lv_obj_set_style_bg_opa(level_pills_[i], LV_OPA_50, 0);
        } else {
            lv_obj_set_style_bg_color(level_pills_[i], lv_color_hex(ui_pal.back_sel_bg), 0);
            lv_obj_set_style_bg_opa(level_pills_[i], LV_OPA_COVER, 0);
        }
    }
    return true;
}

void IdleScreen::ClearMainMenuPicker() {
    picker_visible_ = false;
    picker_title_.clear();
    picker_value_.clear();
    if (menu_hint_label_ != nullptr) {
        GlobyDisplayLock lock(host_);
        DestroyLevelAdjustCard();
        if (menu_panel_ != nullptr) {
            lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_TRANSP, 0);
        }
        if (logo_img_ != nullptr) {
            lv_obj_clear_flag(logo_img_, LV_OBJ_FLAG_HIDDEN);
        }
        if (slogan_label_ != nullptr && menu_visible_) {
            lv_obj_clear_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (card_picker_title_) lv_obj_add_flag(card_picker_title_, LV_OBJ_FLAG_HIDDEN);
        for (auto* dot : card_picker_dots_) {
            if (dot) lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        }
        if (card_picker_box_) lv_obj_add_flag(card_picker_box_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
        for (auto* row_label : picker_row_labels_) {
            if (row_label != nullptr) {
                lv_obj_add_flag(row_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (menu_stage_ != nullptr) {
            lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
        }
        if (menu_wifi_guide_label_ != nullptr) {
            lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);
        }
        for (auto* row : menu_rows_) {
            if (row != nullptr) {
                lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

void IdleScreen::RefreshLocalization() {
    last_day_night_slot_ = -1;
    last_hms_[0] = -99;
    last_hms_[1] = -99;
    last_date_cache_[0] = '\0';
    last_companion_state_ = -1;
    last_companion_title_.clear();
    last_companion_sub_.clear();
    if (idle_container_ != nullptr) {
        GlobyDisplayLock lock(host_);
        if (slogan_label_ != nullptr) {
            lv_label_set_text(slogan_label_,
                              globy::Tr("Little Learners, Big Futures", "Bé học vui, tương lai lớn"));
        }
        UpdateMainMenuStyles();
        UpdateDisplay();
    }
}

void IdleScreen::CheckIdleTimeout() {
    // Pause idle timeout without destroying menu while Focus/Learn overlay is active.
    if (globy::GlobyFocus::GetInstance().IsOverlayVisible() ||
        globy::GlobyLearn::GetInstance().IsOverlayVisible()) {
        last_activity_time_ = std::chrono::system_clock::now();
        return;
    }
    // Never show idle UI while any media is active.
    if (globy::GlobyBridge::GetInstance().IsMediaActive()) {
        last_activity_time_ = std::chrono::system_clock::now();
        if (is_active_) {
            HideIdleScreen();
        }
        return;
    }

    // 检查设备是否处于空闲状态
    if (!host_ || !host_->IsDeviceIdle()) {
        last_activity_time_ = std::chrono::system_clock::now();
        if (is_active_) {
            HideIdleScreen();
        }
        return;
    }
    
    // 计算距离上次活动的时间（参考状态栏时间显示的实现）
    auto now = std::chrono::system_clock::now();
    auto idle_duration = std::chrono::duration_cast<std::chrono::seconds>(now - last_activity_time_).count();
    
    // 达到超时时间（10秒），显示待机界面
    // 与状态栏时间显示条件保持一致
    const int idle_timeout = (host_ && host_->IsOfflineMode()) ? 1 : kIdleTimeoutSeconds;
    if (!is_active_ && idle_duration >= idle_timeout) {
        // 检查系统时间是否已同步（年份 >= 2025）
        time_t now_time;
        struct tm timeinfo;
        time(&now_time);
        localtime_r(&now_time, &timeinfo);
        
        const bool time_synced = (timeinfo.tm_year >= 2025 - 1900);
        if (time_synced || (host_ && host_->IsOfflineMode()) || IsLuxiaoban154Board()) {
            ShowIdleScreen();
        } else {
            ESP_LOGD(TAG, "System time not synced yet, skip showing idle screen (idle: %lld seconds)", idle_duration);
        }
    }
}

void IdleScreen::ShowIdleScreen() {
    if (is_active_) {
        return;
    }
    
    ESP_LOGI(TAG, "Showing idle screen");
    is_active_ = true;
    
    CreateIdleScreenUI();
    UpdateDisplay();
    
    // 启动界面更新定时器
    ESP_ERROR_CHECK(esp_timer_start_periodic(update_timer_, 1000000));  // 每秒更新
}

void IdleScreen::HideIdleScreen() {
    if (!is_active_) {
        return;
    }
    
    ESP_LOGI(TAG, "Hiding idle screen");
    is_active_ = false;
    last_activity_time_ = std::chrono::system_clock::now();
    
    // 停止更新定时器
    esp_timer_stop(update_timer_);
    
    DestroyIdleScreenUI();
}

void IdleScreen::CreateIdleScreenUI() {
    if (idle_container_ != nullptr) {
        return;  // 已经创建
    }

    GlobyDisplayLock lock(host_);

    auto screen = lv_screen_active();
    const bool is_luxiaoban_154 = IsLuxiaoban154Board();

    // Board-specific spacing for Luxiaoban 1.54 so the clock does not overlap slogan.
    const int slogan_top_y = is_luxiaoban_154 ? 56 : 58;
    const int clock_center_y = is_luxiaoban_154 ? 6 : -8;
    const int info_row_center_y = is_luxiaoban_154 ? 74 : 74;
    const int greeting_bottom_y = is_luxiaoban_154 ? -12 : -40;

    // Create full-screen container with a soft vertical gradient.
    idle_container_ = lv_obj_create(screen);
    lv_obj_set_size(idle_container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_align(idle_container_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(idle_container_, lv_color_hex(0xFFB5C8), 0);
    lv_obj_set_style_bg_grad_color(idle_container_, lv_color_hex(0xFF9AB7), 0);
    lv_obj_set_style_bg_grad_dir(idle_container_, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(idle_container_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(idle_container_, 0, 0);
    lv_obj_set_style_pad_all(idle_container_, 0, 0);
    lv_obj_set_style_radius(idle_container_, 0, 0);
    lv_obj_clear_flag(idle_container_, LV_OBJ_FLAG_SCROLLABLE);

    const void* text_font_ptr = nullptr;
    const void* icon_font_ptr = nullptr;
    const void* large_icon_font_ptr = nullptr;
    if (host_) {
        host_->GetFonts(&text_font_ptr, &icon_font_ptr, &large_icon_font_ptr);
        globy::SetVietnamese(host_->GetSettingsInt("idle_screen", "lang", 0) == 1);
    }
    const lv_font_t* text_font = text_font_ptr ? static_cast<const lv_font_t*>(text_font_ptr) : &lv_font_montserrat_14;
    const lv_font_t* icon_font = icon_font_ptr ? static_cast<const lv_font_t*>(icon_font_ptr) : &lv_font_montserrat_14;

    // 1) Top status icons (22px safe inset for 240x296 rounded LCD corners)
    wifi_icon_label_ = lv_label_create(idle_container_);
    lv_obj_set_style_text_font(wifi_icon_label_, icon_font, 0);
    lv_obj_set_style_text_color(wifi_icon_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(wifi_icon_label_, LV_ALIGN_TOP_LEFT, 22, 16);
    lv_label_set_text(wifi_icon_label_, MATERIAL_SYMBOLS_WIFI);

    battery_icon_label_ = lv_label_create(idle_container_);
    lv_obj_set_style_text_font(battery_icon_label_, &lv_font_globy_battery_20, 0);
    lv_obj_set_style_text_color(battery_icon_label_, lv_color_hex(0x16A34A), 0);
    lv_obj_align(battery_icon_label_, LV_ALIGN_TOP_RIGHT, -22, 16);
    lv_label_set_text(battery_icon_label_, GLOBY_BATT_FULL);

    // 2) Brand logo
    logo_img_ = lv_label_create(idle_container_);
    lv_obj_set_size(logo_img_, 160, LV_SIZE_CONTENT);
    lv_obj_align(logo_img_, LV_ALIGN_TOP_MID, 0, 15);
    lv_label_set_text(logo_img_, "GLOBY");
    lv_obj_set_style_text_font(logo_img_, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_letter_space(logo_img_, 3, 0);
    lv_obj_set_style_text_color(logo_img_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(logo_img_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_opa(logo_img_, LV_OPA_COVER, 0);

    // 2.1) Slogan under logo (hidden on Standby, shown on Main Menu)
    slogan_label_ = lv_label_create(idle_container_);
    lv_obj_set_size(slogan_label_, 220, LV_SIZE_CONTENT);
    lv_obj_align(slogan_label_, LV_ALIGN_TOP_MID, 0, slogan_top_y);
    lv_label_set_text(slogan_label_, "Little Learners, Big Futures");
    lv_obj_set_style_text_font(slogan_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(slogan_label_, lv_color_hex(0xFFF4FA), 0);
    lv_obj_set_style_text_opa(slogan_label_, LV_OPA_COVER, 0);
    lv_obj_set_style_text_align(slogan_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
    (void)clock_center_y;
    (void)info_row_center_y;
    (void)greeting_bottom_y;

    // 3) Day/Night Icon (32x32 centered) + Offline Learning Hero Icon + Greeting
    day_night_icon_img_ = lv_image_create(idle_container_);
    lv_image_set_src(day_night_icon_img_, &globy::kSunIcon);
    lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 44);
    StartDayNightIconAnim(day_night_icon_img_);

    offline_hero_icon_lbl_ = lv_label_create(idle_container_);
    const lv_font_t* hero_icon_font = large_icon_font_ptr ? static_cast<const lv_font_t*>(large_icon_font_ptr) : icon_font;
    lv_obj_set_style_text_font(offline_hero_icon_lbl_, hero_icon_font, 0);
    lv_obj_set_style_text_color(offline_hero_icon_lbl_, lv_color_hex(0xD97706), 0);
    lv_obj_set_style_transform_scale(offline_hero_icon_lbl_, 384, 0);
    lv_obj_set_style_transform_pivot_x(offline_hero_icon_lbl_, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(offline_hero_icon_lbl_, LV_PCT(50), 0);
    lv_obj_align(offline_hero_icon_lbl_, LV_ALIGN_TOP_MID, 0, 58);
    lv_label_set_text(offline_hero_icon_lbl_, MATERIAL_SYMBOLS_SPORTS_ESPORTS);
    lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);

    greeting_label_ = lv_label_create(idle_container_);
    lv_obj_set_width(greeting_label_, 200);
    lv_obj_align(greeting_label_, LV_ALIGN_TOP_MID, 0, 82);
    lv_obj_set_style_text_font(greeting_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(greeting_label_, lv_color_hex(0xFFF4FA), 0);
    lv_obj_set_style_text_align(greeting_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(greeting_label_, "Good morning!");

    // 4) Digital Clock (HH:MM, 68px tabular digits, no seconds, no flip cards)
    time_label_ = lv_label_create(idle_container_);
    lv_obj_set_width(time_label_, 210);
    lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, 108);
    lv_obj_set_style_text_font(time_label_, &lv_font_clock_68, 0);
    lv_obj_set_style_text_color(time_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(time_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(time_label_, "--:--");

    // 5) Date below clock ("Tuesday, 1 Dec")
    date_label_ = lv_label_create(idle_container_);
    lv_obj_set_width(date_label_, 220);
    lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 170);
    lv_obj_set_style_text_font(date_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(date_label_, lv_color_hex(0xFFF4FA), 0);
    lv_obj_set_style_text_align(date_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(date_label_, "Syncing time...");

    // 6) Smart Companion Card (196 x 64 px, X=22, Y=206, r=18 — safe for 240x296 rounded LCD)
    std::string raw_name = host_ ? host_->GetSettingsString("wifi", "child_name", "Friend") : "Friend";
    greeting_name_ = Utf8Truncate(raw_name, 14);
    if (greeting_name_.empty()) {
        greeting_name_ = "Friend";
    }

    companion_card_ = lv_obj_create(idle_container_);
    lv_obj_set_size(companion_card_, 196, 64);
    lv_obj_set_pos(companion_card_, 22, 206);
    lv_obj_set_style_bg_color(companion_card_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(companion_card_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(companion_card_, 18, 0);
    lv_obj_set_style_border_width(companion_card_, 0, 0);
    lv_obj_set_style_shadow_width(companion_card_, 0, 0);
    lv_obj_set_style_pad_all(companion_card_, 0, 0);
    lv_obj_clear_flag(companion_card_, LV_OBJ_FLAG_SCROLLABLE);

    companion_mascot_img_ = lv_image_create(companion_card_);
    lv_image_set_src(companion_mascot_img_, &globy::kCompanionMascot);
    lv_obj_align(companion_mascot_img_, LV_ALIGN_LEFT_MID, 10, 0);
    StartMascotAnim(companion_mascot_img_);

    companion_icon_lbl_ = lv_label_create(companion_card_);
    lv_obj_set_style_text_font(companion_icon_lbl_, &font_material_symbols_20_4, 0);
    lv_obj_set_style_text_color(companion_icon_lbl_, lv_color_hex(0xF06292), 0);
    lv_obj_align(companion_icon_lbl_, LV_ALIGN_LEFT_MID, 22, 0);
    lv_obj_add_flag(companion_icon_lbl_, LV_OBJ_FLAG_HIDDEN);

    companion_title_lbl_ = lv_label_create(companion_card_);
    lv_obj_set_size(companion_title_lbl_, 126, 20);
    lv_obj_set_pos(companion_title_lbl_, 60, 12);
    lv_obj_set_style_text_font(companion_title_lbl_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(companion_title_lbl_, lv_color_hex(0x2C3E50), 0);
    lv_label_set_long_mode(companion_title_lbl_, LV_LABEL_LONG_DOT);
    lv_label_set_text(companion_title_lbl_, ("Hello, " + greeting_name_ + "!").c_str());

    companion_sub_lbl_ = lv_label_create(companion_card_);
    lv_obj_set_size(companion_sub_lbl_, 126, 18);
    lv_obj_set_pos(companion_sub_lbl_, 60, 35);
    lv_obj_set_style_text_font(companion_sub_lbl_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(companion_sub_lbl_, lv_color_hex(0x5A6B7C), 0);
    lv_label_set_long_mode(companion_sub_lbl_, LV_LABEL_LONG_DOT);
    lv_label_set_text(companion_sub_lbl_, "Ready to chat");

    clock_row_ = nullptr;
    hour_label_ = nullptr;
    minute_label_ = nullptr;
    second_label_ = nullptr;
    info_row_ = nullptr;
    weekday_chip_ = nullptr;
    weekday_label_ = nullptr;
    date_chip_ = nullptr;

    // 6) Main menu controls directly on idle background (no extra white frame/title).
    menu_panel_ = lv_obj_create(idle_container_);
    lv_obj_set_size(menu_panel_, LV_HOR_RES, LV_VER_RES);
    lv_obj_align(menu_panel_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_opa(menu_panel_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(menu_panel_, 0, 0);
    lv_obj_set_style_pad_all(menu_panel_, 0, 0);
    lv_obj_set_style_radius(menu_panel_, 0, 0);
    lv_obj_clear_flag(menu_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(menu_panel_, LV_OBJ_FLAG_HIDDEN);

    menu_stage_ = lv_obj_create(menu_panel_);
    lv_obj_set_size(menu_stage_, 206, 162);
    lv_obj_align(menu_stage_, LV_ALIGN_TOP_MID, 0, 86);
    lv_obj_set_style_bg_color(menu_stage_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(menu_stage_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(menu_stage_, 2, 0);
    lv_obj_set_style_border_color(menu_stage_, lv_color_hex(0xC8DFF5), 0);
    lv_obj_set_style_radius(menu_stage_, 14, 0);
    lv_obj_set_style_shadow_color(menu_stage_, lv_color_hex(0xA8C8E6), 0);
    lv_obj_set_style_shadow_width(menu_stage_, 10, 0);
    lv_obj_set_style_shadow_opa(menu_stage_, LV_OPA_30, 0);
    lv_obj_set_style_pad_hor(menu_stage_, 10, 0);
    lv_obj_set_style_pad_ver(menu_stage_, 7, 0);
    lv_obj_clear_flag(menu_stage_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);

    menu_title_ = lv_label_create(menu_stage_);
    lv_obj_set_width(menu_title_, 188);
    lv_obj_align(menu_title_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_text_font(menu_title_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(menu_title_, lv_color_hex(0x2E6FB0), 0);
    lv_obj_set_style_text_align(menu_title_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(menu_title_, "Setting");

    for (size_t i = 0; i < picker_row_labels_.size(); ++i) {
        picker_row_labels_[i] = lv_label_create(menu_stage_);
        lv_obj_set_width(picker_row_labels_[i], 188);
        lv_obj_align(picker_row_labels_[i], LV_ALIGN_TOP_LEFT, 0, 42 + static_cast<int>(i) * 20);
        lv_obj_set_style_text_font(picker_row_labels_[i], &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(picker_row_labels_[i], lv_color_hex(0x3A6289), 0);
        lv_obj_set_style_text_align(picker_row_labels_[i], LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(picker_row_labels_[i], LV_LABEL_LONG_CLIP);
        lv_label_set_recolor(picker_row_labels_[i], true);
        lv_obj_set_style_anim_duration(picker_row_labels_[i], 12000, 0);
        lv_obj_add_flag(picker_row_labels_[i], LV_OBJ_FLAG_HIDDEN);
    }

    // 6b) Unified 3-card sliding picker widgets (O(1) RAM, reused across all submenus)
    card_picker_title_ = lv_label_create(menu_panel_);
    lv_obj_set_width(card_picker_title_, LV_HOR_RES - 48);
    lv_obj_set_style_text_align(card_picker_title_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(card_picker_title_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(card_picker_title_, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_long_mode(card_picker_title_, LV_LABEL_LONG_CLIP);
    lv_obj_align(card_picker_title_, LV_ALIGN_TOP_MID, 0, 20);
    lv_obj_add_flag(card_picker_title_, LV_OBJ_FLAG_HIDDEN);

    for (size_t i = 0; i < 3; ++i) {
        card_picker_dots_[i] = lv_obj_create(menu_panel_);
        lv_obj_set_size(card_picker_dots_[i], 4, 4);
        lv_obj_set_style_radius(card_picker_dots_[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(card_picker_dots_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card_picker_dots_[i], 0, 0);
        lv_obj_set_style_pad_all(card_picker_dots_[i], 0, 0);
        lv_obj_clear_flag(card_picker_dots_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(card_picker_dots_[i], LV_ALIGN_RIGHT_MID, -8, (static_cast<int>(i) - 1) * 12 + 6);
        lv_obj_add_flag(card_picker_dots_[i], LV_OBJ_FLAG_HIDDEN);
    }

    card_picker_box_ = lv_obj_create(menu_panel_);
    lv_obj_set_size(card_picker_box_, LV_HOR_RES - 32, 196);
    lv_obj_align(card_picker_box_, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_bg_opa(card_picker_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(card_picker_box_, 0, 0);
    lv_obj_set_style_pad_all(card_picker_box_, 0, 0);
    lv_obj_set_style_pad_row(card_picker_box_, 10, 0);
    lv_obj_set_flex_flow(card_picker_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card_picker_box_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(card_picker_box_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card_picker_box_, LV_OBJ_FLAG_HIDDEN);

    for (size_t i = 0; i < 3; ++i) {
        card_picker_cards_[i] = lv_obj_create(card_picker_box_);
        lv_obj_set_size(card_picker_cards_[i], LV_HOR_RES - 44, 56);
        lv_obj_set_style_bg_opa(card_picker_cards_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card_picker_cards_[i], 2, 0);
        lv_obj_set_style_radius(card_picker_cards_[i], 18, 0);
        lv_obj_set_style_pad_ver(card_picker_cards_[i], 0, 0);
        lv_obj_set_style_pad_hor(card_picker_cards_[i], 14, 0);
        lv_obj_clear_flag(card_picker_cards_[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* row = lv_obj_create(card_picker_cards_[i]);
        lv_obj_set_size(row, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_pad_column(row, 12, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        card_picker_icons_[i] = lv_label_create(row);
        lv_obj_set_style_text_font(card_picker_icons_[i], &font_material_symbols_20_4, 0);

        card_picker_labels_[i] = lv_label_create(row);
        lv_obj_set_flex_grow(card_picker_labels_[i], 1);
        lv_obj_set_style_text_font(card_picker_labels_[i], &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(card_picker_labels_[i], lv_color_hex(0xFFFFFF), 0);
        lv_label_set_long_mode(card_picker_labels_[i], LV_LABEL_LONG_DOT);
    }

#if defined(CONFIG_SD_CARD_ENABLE) && CONFIG_SD_CARD_ENABLE
    constexpr bool kSdEnabled = true;
#else
    constexpr bool kSdEnabled = false;
#endif
#if defined(CONFIG_USE_ALARM) && CONFIG_USE_ALARM
    constexpr bool kAlarmEnabled = true;
#else
    constexpr bool kAlarmEnabled = false;
#endif
    const bool disable_sd_menu = is_luxiaoban_154 || !kSdEnabled;
    const bool disable_alarm_menu = is_luxiaoban_154 || !kAlarmEnabled;
    static const char* kMenuLabels[6] = {
        "AI Talk", "Music", "Learn",
        "Radio", "Clock", "Setting"
    };
    static const char* kMenuIcons[6] = {
        MATERIAL_SYMBOLS_ROBOT_2,
        MATERIAL_SYMBOLS_MUSIC_NOTE,
        MATERIAL_SYMBOLS_LANGUAGE,
        MATERIAL_SYMBOLS_VOLUME_UP,
        MATERIAL_SYMBOLS_ALARM,
        MATERIAL_SYMBOLS_SETTINGS
    };

    for (int i = 0; i < 6; ++i) {
        lv_obj_t* row = lv_obj_create(menu_panel_);
        menu_rows_[i] = row;
        lv_obj_set_size(row, 66, 70);
        int col = i % 3;
        int grid_row = i / 3;
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, 13 + col * 74, 106 + grid_row * 78);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0xC2CEDB), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0xE6ECF2), 0);
        lv_obj_set_style_bg_grad_color(row, lv_color_hex(0xDAE2EA), 0);
        lv_obj_set_style_bg_grad_dir(row, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        static const lv_style_prop_t kAnimProps[] = {
            LV_STYLE_BG_COLOR,
            LV_STYLE_BG_GRAD_COLOR,
            LV_STYLE_BORDER_COLOR,
            0
        };
        static lv_style_transition_dsc_t kTransition;
        static bool transition_inited = false;
        if (!transition_inited) {
            lv_style_transition_dsc_init(&kTransition, kAnimProps, lv_anim_path_ease_out, 90, 0, nullptr);
            transition_inited = true;
        }
        lv_obj_set_style_transition(row, &kTransition, 0);

        lv_obj_t* icon = lv_label_create(row);
        menu_icon_labels_[i] = icon;
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 6);
        const lv_font_t* large_icon_font = large_icon_font_ptr ? static_cast<const lv_font_t*>(large_icon_font_ptr) : icon_font;
        lv_obj_set_style_text_font(icon, large_icon_font, 0);
        lv_obj_set_style_text_opa(icon, LV_OPA_COVER, 0);
        const char* menu_icon = kMenuIcons[i];
        const char* menu_label = kMenuLabels[i];
        if (disable_sd_menu && i == static_cast<int>(MainMenuItem::SdMusic)) {
            menu_icon = MATERIAL_SYMBOLS_MUSIC_NOTE;
            menu_label = globy::Tr("Online", "Nhạc Web");
        }
        if (disable_alarm_menu && i == static_cast<int>(MainMenuItem::AlarmClock)) {
            menu_icon = MATERIAL_SYMBOLS_ROBOT_2;
            menu_label = globy::Tr("Info", "Ghi chú");
        }
        lv_label_set_text(icon, menu_icon);

        lv_obj_t* text = lv_label_create(row);
        menu_text_labels_[i] = text;
        lv_obj_set_width(text, 62);
        lv_obj_align(text, LV_ALIGN_BOTTOM_MID, 0, -4);
        lv_obj_set_style_text_font(text, &globy_font_vi_14, 0);
        lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(text, menu_label);
    }

    menu_hint_label_ = lv_label_create(menu_stage_);
    lv_obj_set_width(menu_hint_label_, 188);
    lv_obj_align(menu_hint_label_, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_text_font(menu_hint_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(menu_hint_label_, lv_color_hex(0x3A6289), 0);
    lv_obj_set_style_text_align(menu_hint_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(menu_hint_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_recolor(menu_hint_label_, true);
    lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);

    menu_wifi_guide_label_ = lv_label_create(menu_panel_);
    lv_obj_set_width(menu_wifi_guide_label_, 228);
    lv_obj_align(menu_wifi_guide_label_, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_text_font(menu_wifi_guide_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(menu_wifi_guide_label_, lv_color_hex(0x2E6FB0), 0);
    lv_obj_set_style_text_align(menu_wifi_guide_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(menu_wifi_guide_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(menu_wifi_guide_label_, 15000, 0);
    lv_obj_add_flag(menu_wifi_guide_label_, LV_OBJ_FLAG_HIDDEN);

    menu_visible_ = false;
    menu_index_ = 0;
    picker_visible_ = false;
    UpdateMainMenuStyles();

    ApplyThemeStyles();

    ESP_LOGI(TAG, "Idle screen UI created (static flip-look balanced style)");
}

void IdleScreen::UpdateMainMenuStyles() {
    static const uint32_t kIconColors[6] = {
        0xF59E0B, // AI Talk (orange)
        0x22A447, // Music (green)
        0x1E7BFF, // Online (blue)
        0x8A46E8, // Radio (purple)
        0xE53935, // Alarm (red)
        0xDB2777  // Setting (magenta rose)
    };
    static const uint32_t kSelectedBg[6] = {
        0xFFE8C2, // AI highlight
        0xDDF6E6, // Music highlight
        0xDFEDFF, // Online highlight
        0xEADFFF, // Radio highlight
        0xFFE1E1, // Alarm highlight
        0xFCE7F3  // Setting highlight (soft rose)
    };
    static const uint32_t kSelectedBorder[6] = {
        0xF59E0B, // AI
        0x22A447, // Music
        0x1E7BFF, // Online
        0x8A46E8, // Radio
        0xE53935, // Alarm
        0xDB2777  // Setting
    };
    static const uint32_t kSelectedShadow[6] = {
        0xF9CB7A, // AI
        0xA9E0B9, // Music
        0xAFCFFF, // Learn
        0xD4BEFF, // Radio
        0xFFC0C0, // Alarm
        0xF9A8D4  // Setting
    };
    static const uint32_t kSelectedTextColors[6] = {
        0x9A5800, // AI
        0x1A7A35, // Music
        0x165DBF, // Online
        0x6532B3, // Radio
        0xB02D2A, // Alarm
        0x9D174D  // Setting
    };
    static const char* kBaseLabelsEn[6] = {
        "AI Talk", "Music", "Learn", "Radio", "Clock", "Setting"
    };
    static const char* kBaseLabelsVi[6] = {
        "Chat AI", "Nhạc", "Học tập", "Radio", "Đồng hồ", "Cài đặt"
    };
    const char* const* kBaseLabels = globy::IsVietnamese() ? kBaseLabelsVi : kBaseLabelsEn;
    for (int i = 0; i < 6; ++i) {
        if (menu_rows_[i] == nullptr) {
            continue;
        }
        const bool selected = (i == menu_index_);
        lv_obj_set_style_bg_color(menu_rows_[i], selected ? lv_color_hex(kSelectedBg[i]) : lv_color_hex(0xE6ECF2), 0);
        lv_obj_set_style_bg_grad_color(menu_rows_[i], selected ? lv_color_hex(kSelectedBg[i]) : lv_color_hex(0xDAE2EA), 0);
        lv_obj_set_style_bg_opa(menu_rows_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(menu_rows_[i], selected ? 2 : 1, 0);
        lv_obj_set_style_border_color(menu_rows_[i], selected ? lv_color_hex(kSelectedBorder[i]) : lv_color_hex(0xC2CEDB), 0);
        lv_obj_set_style_outline_width(menu_rows_[i], 0, 0);
        lv_obj_set_style_outline_opa(menu_rows_[i], LV_OPA_TRANSP, 0);

        const bool disabled = IsMainMenuItemDisabled(i);

        lv_obj_set_style_text_color(menu_icon_labels_[i], disabled ? lv_color_hex(0xA0A0A0) : lv_color_hex(kIconColors[i]), 0);
        lv_obj_set_style_text_color(menu_text_labels_[i], lv_color_hex(selected ? (disabled ? 0xA0A0A0 : kSelectedTextColors[i]) : (disabled ? 0xA0A0A0 : 0x2C5377)), 0);
        if (menu_text_labels_[i] != nullptr) {
            std::string lbl = kBaseLabels[i];
            if (i == static_cast<int>(MainMenuItem::SdMusic) && IsLuxiaoban154Board()) {
                lbl = globy::Tr("Online", "Nhạc Web");
            }
            lv_label_set_long_mode(menu_text_labels_[i], LV_LABEL_LONG_CLIP);
            lv_obj_set_style_anim_duration(menu_text_labels_[i], 0, 0);
            lv_label_set_text(menu_text_labels_[i], lbl.c_str());
        }
    }
}

void IdleScreen::ApplyThemeStyles() {
    auto palette = GetThemePalette(current_theme_);
    const bool is_dark = (current_theme_ == Theme::Dark);

    // Refined Scandinavian luxury ink & translucent card colors
    uint32_t standby_primary = 0x4E262B;
    uint32_t standby_secondary = 0x7D4A52;
    uint32_t sun_color = 0xD97706;
    uint32_t moon_color = 0x8F3D4E;
    uint32_t card_tint = 0xFFFFFF;
    lv_opa_t card_opa = LV_OPA_30;

    if (current_theme_ == Theme::Orange) {
        standby_primary = 0x432818;
        standby_secondary = 0x7F5539;
        sun_color = 0xC2590A;
        moon_color = 0x6F4228;
        card_tint = 0xFFF8F0;
    } else if (current_theme_ == Theme::BluePastel) {
        standby_primary = 0x1A324D;
        standby_secondary = 0x486581;
        sun_color = 0xD97706;
        moon_color = 0x2B4C7E;
        card_tint = 0xFFFFFF;
    } else if (current_theme_ == Theme::Yellow) {
        standby_primary = 0x3E2F1B;
        standby_secondary = 0x756043;
        sun_color = 0xB45309;
        moon_color = 0x6B4F2B;
        card_tint = 0xFFFDF5;
    } else if (is_dark) {
        standby_primary = 0xF1F5F9;
        standby_secondary = 0x94A3B8;
        sun_color = 0xFBBF24;
        moon_color = 0xFDE68A;
        card_tint = 0x1E3A5F;
        card_opa = LV_OPA_60;
    }

    if (idle_container_ != nullptr) {
        lv_obj_set_style_bg_color(idle_container_, lv_color_hex(palette.bg_top), 0);
        lv_obj_set_style_bg_grad_color(idle_container_, lv_color_hex(palette.bg_top), 0);
        lv_obj_set_style_bg_grad_dir(idle_container_, LV_GRAD_DIR_NONE, 0);
    }
    if (wifi_icon_label_ != nullptr) {
        lv_obj_set_style_text_color(wifi_icon_label_, lv_color_hex(standby_secondary), 0);
    }
    if (battery_icon_label_ != nullptr && host_) {
        int bl = 0; bool chg = false; bool dis = false;
        if (host_->GetBatteryLevel(bl, chg, dis)) {
            const uint32_t col = globy::GetGlobyBatteryColorHex(bl, chg, current_theme_ == Theme::Dark);
            lv_obj_set_style_text_color(battery_icon_label_, lv_color_hex(col), 0);
        }
    }
    if (logo_img_ != nullptr) {
        lv_obj_set_style_text_color(logo_img_, lv_color_hex(standby_primary), 0);
    }
    if (slogan_label_ != nullptr) {
        lv_label_set_text(slogan_label_, globy::Tr("Little Learners, Big Futures", "Bé học vui, tương lai lớn"));
        lv_obj_set_style_text_color(slogan_label_, lv_color_hex(standby_secondary), 0);
    }
    if (day_night_icon_img_ != nullptr) {
        const bool is_offline = (host_ && host_->IsOfflineMode());
        const bool is_sun = (last_day_night_slot_ <= 1);
        const uint32_t icon_color = (is_offline || is_sun) ? sun_color : moon_color;
        lv_obj_set_style_image_recolor(day_night_icon_img_, lv_color_hex(icon_color), 0);
        lv_obj_set_style_image_recolor_opa(day_night_icon_img_, LV_OPA_COVER, 0);
    }
    if (offline_hero_icon_lbl_ != nullptr) {
        lv_obj_set_style_text_color(offline_hero_icon_lbl_, lv_color_hex(sun_color), 0);
    }
    if (greeting_label_ != nullptr) {
        lv_obj_set_style_text_color(greeting_label_, lv_color_hex(standby_secondary), 0);
    }
    if (time_label_ != nullptr) {
        lv_obj_set_style_text_color(time_label_, lv_color_hex(standby_primary), 0);
    }
    if (date_label_ != nullptr) {
        lv_obj_set_style_text_color(date_label_, lv_color_hex(standby_secondary), 0);
    }
    if (companion_card_ != nullptr) {
        lv_obj_set_style_bg_color(companion_card_, lv_color_hex(card_tint), 0);
        lv_obj_set_style_bg_opa(companion_card_, card_opa, 0);
        lv_obj_set_style_border_width(companion_card_, 1, 0);
        lv_obj_set_style_border_color(companion_card_, lv_color_hex(is_dark ? 0x3B5B84 : 0xFFFFFF), 0);
        lv_obj_set_style_border_opa(companion_card_, is_dark ? LV_OPA_30 : LV_OPA_40, 0);
    }
    if (companion_icon_lbl_ != nullptr) {
        lv_obj_set_style_text_color(companion_icon_lbl_, lv_color_hex(is_dark ? 0x79D2FF : standby_primary), 0);
    }
    if (companion_title_lbl_ != nullptr) {
        lv_obj_set_style_text_color(companion_title_lbl_, lv_color_hex(standby_primary), 0);
    }
    if (companion_sub_lbl_ != nullptr) {
        lv_obj_set_style_text_color(companion_sub_lbl_, lv_color_hex(standby_secondary), 0);
    }
}

void IdleScreen::DestroyIdleScreenUI() {
    if (idle_container_ != nullptr) {
        GlobyDisplayLock lock(host_);
        if (day_night_icon_img_) StopDayNightIconAnim(day_night_icon_img_);
        if (offline_hero_icon_lbl_) StopDayNightIconAnim(offline_hero_icon_lbl_);
        if (companion_mascot_img_) StopMascotAnim(companion_mascot_img_);
        // 删除容器会自动删除所有子对象
        lv_obj_del(idle_container_);
        idle_container_ = nullptr;
        background_img_ = nullptr;
        logo_img_ = nullptr;
        slogan_label_ = nullptr;
        time_label_ = nullptr;
        weekday_label_ = nullptr;
        date_label_ = nullptr;
        greeting_label_ = nullptr;
        wifi_icon_label_ = nullptr;
        battery_icon_label_ = nullptr;
        hour_label_ = nullptr;
        minute_label_ = nullptr;
        second_label_ = nullptr;
        clock_row_ = nullptr;
        info_row_ = nullptr;
        weekday_chip_ = nullptr;
        date_chip_ = nullptr;
        day_night_icon_img_ = nullptr;
        offline_hero_icon_lbl_ = nullptr;
        companion_card_ = nullptr;
        companion_mascot_img_ = nullptr;
        companion_icon_lbl_ = nullptr;
        level_card_ = nullptr;
        level_title_lbl_ = nullptr;
        level_icon_lbl_ = nullptr;
        level_pct_lbl_ = nullptr;
        level_pills_.fill(nullptr);
        companion_title_lbl_ = nullptr;
        companion_sub_lbl_ = nullptr;
        menu_panel_ = nullptr;
        menu_stage_ = nullptr;
        menu_title_ = nullptr;
        menu_hint_label_ = nullptr;
        menu_wifi_guide_label_ = nullptr;
        picker_row_labels_ = {};
        menu_rows_ = {};
        menu_icon_labels_ = {};
        menu_text_labels_ = {};
        card_picker_title_ = nullptr;
        card_picker_dots_ = {};
        card_picker_box_ = nullptr;
        card_picker_cards_ = {};
        card_picker_icons_ = {};
        card_picker_labels_ = {};
        last_hms_ = {-1, -1, -1};
        last_date_cache_[0] = '\0';
        last_weekday_cache_.clear();
        last_wifi_icon_cache_ = nullptr;
        last_bat_icon_cache_ = nullptr;
        last_day_night_slot_ = -1;
        last_companion_state_ = -1;
        last_companion_title_.clear();
        last_companion_sub_.clear();
        greeting_name_.clear();
        greeting_mode_cache_ = true;
        bottom_line_phase_cache_ = -1;
        bottom_line_text_cache_.clear();
        menu_visible_ = false;
        menu_index_ = 0;
        picker_visible_ = false;
        picker_title_.clear();
        picker_value_.clear();
        ESP_LOGI(TAG, "Idle screen UI destroyed");
    }
}

void IdleScreen::UpdateDisplay() {
    if (!is_active_ || idle_container_ == nullptr) {
        return;
    }
    if (globy::GlobyFocus::GetInstance().IsOverlayVisible() ||
        globy::GlobyLearn::GetInstance().IsOverlayVisible()) {
        last_activity_time_ = std::chrono::system_clock::now();
        return;
    }

    if (menu_visible_ && !picker_visible_) {
        auto now_tp = std::chrono::system_clock::now();
        auto menu_idle_secs = std::chrono::duration_cast<std::chrono::seconds>(now_tp - last_activity_time_).count();
        if (menu_idle_secs >= kMainMenuTimeoutSeconds) {
            menu_visible_ = false;
            GlobyDisplayLock lock(host_);
            if (menu_panel_ != nullptr) lv_obj_add_flag(menu_panel_, LV_OBJ_FLAG_HIDDEN);
            if (menu_stage_ != nullptr) lv_obj_add_flag(menu_stage_, LV_OBJ_FLAG_HIDDEN);
            if (menu_hint_label_ != nullptr) lv_obj_add_flag(menu_hint_label_, LV_OBJ_FLAG_HIDDEN);
            if (slogan_label_ != nullptr) lv_obj_add_flag(slogan_label_, LV_OBJ_FLAG_HIDDEN);
            if (day_night_icon_img_) {
            lv_obj_clear_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
            StartDayNightIconAnim(day_night_icon_img_);
        }
        if (offline_hero_icon_lbl_) {
            StopDayNightIconAnim(offline_hero_icon_lbl_);
            lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
        }
            if (time_label_) lv_obj_clear_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
            if (date_label_) lv_obj_clear_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
            if (companion_card_) {
            lv_obj_clear_flag(companion_card_, LV_OBJ_FLAG_HIDDEN);
            if (last_companion_state_ <= 0) StartMascotAnim(companion_mascot_img_);
        }
            if (greeting_label_ != nullptr) lv_obj_clear_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    GlobyDisplayLock lock(host_);

    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    const bool time_synced = (timeinfo.tm_year >= 2025 - 1900);
    const bool is_offline = (host_ && host_->IsOfflineMode());
    auto& focus = globy::GlobyFocus::GetInstance();
    const auto focus_st = focus.GetState();
    const bool focus_active = (focus_st == globy::GlobyFocus::State::Running ||
                               focus_st == globy::GlobyFocus::State::Paused);

    // 1) Digital Clock HH:MM (or Offline / Focus hero)
    if (time_label_ != nullptr) {
        if (is_offline && focus_active) {
            const int rem = std::max(0, focus.GetRemainingSeconds());
            const int cur_m = rem / 60;
            const int cur_s = rem % 60;
            if (last_hms_[0] != cur_m || last_hms_[1] != cur_s) {
                last_hms_[0] = cur_m;
                last_hms_[1] = cur_s;
                char hm_buf[16];
                lv_obj_set_style_text_font(time_label_, &lv_font_clock_68, 0);
                lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, 108);
                snprintf(hm_buf, sizeof(hm_buf), "%02d:%02d", cur_m, cur_s);
                lv_label_set_text(time_label_, hm_buf);
            }
        } else if (is_offline) {
            if (last_hms_[0] != -3 || last_hms_[1] != -3) {
                last_hms_[0] = -3;
                last_hms_[1] = -3;
                lv_obj_set_style_text_font(time_label_, globy::IsVietnamese() ? &globy_font_vi_20 : &lv_font_montserrat_28, 0);
                lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, globy::IsVietnamese() ? 128 : 124);
                lv_label_set_text(time_label_, globy::Tr("Let's learn!", "Cùng học nào!"));
            }
        } else if (time_synced) {
            int cur_h = timeinfo.tm_hour;
            int cur_m = timeinfo.tm_min;
            if (last_hms_[0] != cur_h || last_hms_[1] != cur_m) {
                last_hms_[0] = cur_h;
                last_hms_[1] = cur_m;
                char hm_buf[16];
                lv_obj_set_style_text_font(time_label_, &lv_font_clock_68, 0);
                lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, 108);
                snprintf(hm_buf, sizeof(hm_buf), "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
                lv_label_set_text(time_label_, hm_buf);
            }
        } else {
            if (last_hms_[0] != -2 || last_hms_[1] != -2) {
                last_hms_[0] = -2;
                last_hms_[1] = -2;
                lv_obj_set_style_text_font(time_label_, &lv_font_montserrat_48, 0);
                lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, 108);
                lv_label_set_text(time_label_, "--:--");
            }
        }
    }

    // 2) Day/Night Icon & Greeting
    if (greeting_label_ != nullptr && day_night_icon_img_ != nullptr) {
        if (is_offline) {
            const int offline_slot = focus_active ? 5 : 4;
            if (offline_hero_icon_lbl_ != nullptr) {
                StopDayNightIconAnim(offline_hero_icon_lbl_);
                lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
            }
            if (!menu_visible_) {
                if (lv_obj_has_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_clear_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 71);
                    StartSunSpinAnim(day_night_icon_img_);
                }
                lv_obj_add_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            }
            if (last_day_night_slot_ != offline_slot) {
                last_day_night_slot_ = offline_slot;
                lv_image_set_src(day_night_icon_img_, &globy::kSunIcon);
                lv_obj_align(day_night_icon_img_, LV_ALIGN_TOP_MID, 0, 71);
                StartSunSpinAnim(day_night_icon_img_);
                ApplyThemeStyles();
            }
        } else {
            if (offline_hero_icon_lbl_ != nullptr) {
                lv_obj_add_flag(offline_hero_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
            }
            if (!menu_visible_) {
                if (lv_obj_has_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_clear_flag(day_night_icon_img_, LV_OBJ_FLAG_HIDDEN);
                    StartDayNightIconAnim(day_night_icon_img_);
                }
                lv_obj_clear_flag(greeting_label_, LV_OBJ_FLAG_HIDDEN);
            }
            int slot = 0;
            const int h = time_synced ? timeinfo.tm_hour : 8;
            if (h >= 5 && h <= 11) slot = 0;
            else if (h >= 12 && h <= 17) slot = 1;
            else if (h >= 18 && h <= 21) slot = 2;
            else slot = 3;

            if (slot != last_day_night_slot_) {
                last_day_night_slot_ = slot;
                static constexpr const char* kGreetingsEn[4] = {
                    "Good morning!", "Good afternoon!", "Good evening!", "Good night!"
                };
                static constexpr const char* kGreetingsVi[4] = {
                    "Chào buổi sáng!", "Chào buổi chiều!", "Chào buổi tối!", "Chúc ngủ ngon!"
                };
                lv_label_set_text(greeting_label_, globy::IsVietnamese() ? kGreetingsVi[slot] : kGreetingsEn[slot]);
                lv_image_set_src(day_night_icon_img_,
                    (slot <= 1) ? &globy::kSunIcon : &globy::kMoonIcon);
                ApplyThemeStyles();
            }
        }
    }

    // 3) Date below clock ("Tuesday, 1 Dec" or Offline Slogan)
    if (date_label_ != nullptr) {
        char date_buf[40];
        if (is_offline && focus_active) {
            lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 170);
            const auto& ftheme = globy::GetFocusTheme(focus.GetMode());
            snprintf(date_buf, sizeof(date_buf), "%s%s",
                     globy::Tr(ftheme.name, ftheme.name_vi),
                     (focus_st == globy::GlobyFocus::State::Paused) ? globy::Tr(" (Paused)", " (Tạm dừng)") : "");
        } else if (is_offline) {
            lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 164);
            snprintf(date_buf, sizeof(date_buf), "%s",
                     globy::Tr("Little Learners, Big Futures", "Bé học vui, tương lai lớn"));
        } else if (time_synced) {
            lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 170);
            if (globy::IsVietnamese()) {
                static constexpr const char* kViDays[7] = {
                    "Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy"
                };
                int wd = (timeinfo.tm_wday >= 0 && timeinfo.tm_wday <= 6) ? timeinfo.tm_wday : 0;
                snprintf(date_buf, sizeof(date_buf), "%s, %02d/%02d",
                         kViDays[wd], timeinfo.tm_mday, timeinfo.tm_mon + 1);
            } else {
                strftime(date_buf, sizeof(date_buf), "%A, %e %b", &timeinfo);
            }
        } else {
            lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 170);
            snprintf(date_buf, sizeof(date_buf), "%s",
                     globy::Tr("Syncing time...", "Đang đồng bộ giờ..."));
        }
        if (strcmp(date_buf, last_date_cache_) != 0) {
            strncpy(last_date_cache_, date_buf, sizeof(last_date_cache_) - 1);
            last_date_cache_[sizeof(last_date_cache_) - 1] = '\0';
            lv_label_set_text(date_label_, date_buf);
        }
    }

    // 4) Smart Companion Card
    if (companion_title_lbl_ != nullptr && companion_sub_lbl_ != nullptr) {
        int comp_state = 0;
        std::string comp_title = std::string(globy::Tr("Hello, ", "Xin chào, ")) + greeting_name_ + "!";
        const int wake_cycle = static_cast<int>(now % 60);
        const bool show_wake_hint = (wake_cycle >= 45);
        std::string comp_sub = show_wake_hint
            ? globy::Tr("Say \"Hi Telly\" to wake me          ", "Gọi \"Hi Telly\" để đánh thức          ")
            : globy::Tr("Ready to chat", "Sẵn sàng trò chuyện");

        if (focus_active) {
            comp_state = 3;
            const auto& ftheme = globy::GetFocusTheme(focus.GetMode());
            comp_title = globy::Tr(ftheme.name, ftheme.name_vi);
            const int rem = std::max(0, focus.GetRemainingSeconds());
            char f_buf[32];
            snprintf(f_buf, sizeof(f_buf), "%02d:%02d %s",
                     rem / 60, rem % 60,
                     (focus_st == globy::GlobyFocus::State::Paused)
                         ? globy::Tr("paused", "tạm dừng")
                         : globy::Tr("left", "còn lại"));
            comp_sub = f_buf;
        } else if (is_offline) {
            comp_state = 0;
            comp_title = std::string(globy::Tr("Hello, ", "Xin chào, ")) + greeting_name_ + "!";
            comp_sub = show_wake_hint
                ? globy::Tr("Offline mode - Connect Wi-Fi for AI          ", "Chế độ Offline - Kết nối Wi-Fi để dùng AI    ")
                : globy::Tr("Offline mode", "Chế độ Offline");
        }
#if CONFIG_USE_ALARM
        else if (time_synced && !IsLuxiaoban154Board()) {
            auto* timer = globy::GlobyBridge::GetInstance().GetGeneralTimer();
            std::vector<std::pair<time_t, std::string>> upcoming_alarms;
            if (timer != nullptr && timer->GetUpcomingAlarmsToday(upcoming_alarms, 1) && !upcoming_alarms.empty()) {
                comp_state = 2;
                struct tm alarm_tm;
                localtime_r(&upcoming_alarms[0].first, &alarm_tm);
                char alarm_buf[32];
                snprintf(alarm_buf, sizeof(alarm_buf), globy::Tr("Next alarm %02d:%02d", "Báo thức %02d:%02d"), alarm_tm.tm_hour, alarm_tm.tm_min);
                comp_title = alarm_buf;
                comp_sub = upcoming_alarms[0].second.empty() ? globy::Tr("Alarm scheduled", "Đã hẹn báo thức") : upcoming_alarms[0].second;
            }
        }
#endif

        if (comp_state != last_companion_state_ || comp_title != last_companion_title_ || comp_sub != last_companion_sub_) {
            last_companion_state_ = comp_state;
            last_companion_title_ = comp_title;
            last_companion_sub_ = comp_sub;
            lv_label_set_text(companion_title_lbl_, comp_title.c_str());
            const bool scroll_sub = (globy::Utf8CharLen(comp_sub) > 18);
            lv_label_set_long_mode(companion_sub_lbl_, scroll_sub ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
            lv_obj_set_style_anim_duration(companion_sub_lbl_, scroll_sub ? 7000 : 0, 0);
            lv_label_set_text(companion_sub_lbl_, comp_sub.c_str());
            if (comp_state == 0 || comp_state == 3) {
                if (companion_icon_lbl_) lv_obj_add_flag(companion_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
                if (companion_mascot_img_) lv_obj_clear_flag(companion_mascot_img_, LV_OBJ_FLAG_HIDDEN);
            } else {
                if (companion_mascot_img_) lv_obj_add_flag(companion_mascot_img_, LV_OBJ_FLAG_HIDDEN);
                if (companion_icon_lbl_) {
                    lv_label_set_text(companion_icon_lbl_,
                        comp_state == 1 ? MATERIAL_SYMBOLS_WIFI_OFF : MATERIAL_SYMBOLS_ALARM);
                    lv_obj_clear_flag(companion_icon_lbl_, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    }

    if (host_ && wifi_icon_label_ != nullptr) {
        const char* icon = host_->GetNetworkStateIcon();
        if (icon != last_wifi_icon_cache_) {
            last_wifi_icon_cache_ = icon;
            lv_label_set_text(wifi_icon_label_, icon);
        }
    }
    if (host_ && battery_icon_label_ != nullptr) {
        int battery_level = 0;
        bool charging = false;
        bool discharging = false;
        if (host_->GetBatteryLevel(battery_level, charging, discharging)) {
            const char* icon = globy::GetGlobyBatteryIcon(battery_level, charging);
            const uint32_t col = globy::GetGlobyBatteryColorHex(battery_level, charging, current_theme_ == Theme::Dark);
            if (icon != last_bat_icon_cache_) {
                last_bat_icon_cache_ = icon;
                lv_label_set_text(battery_icon_label_, icon);
            }
            lv_obj_set_style_text_color(battery_icon_label_, lv_color_hex(col), 0);
        }
    }

}


void IdleScreen::SelectRandomGreetingTemplate() {
    if (kGreetingTemplates.empty()) {
        greeting_template_ = "Hi, {name}! Let's Chat";
        return;
    }

    int next_index = static_cast<int>(esp_random() % kGreetingTemplates.size());
    if (kGreetingTemplates.size() > 1 &&
        greeting_template_index_ >= 0 &&
        next_index == greeting_template_index_) {
        next_index = (next_index + 1) % kGreetingTemplates.size();
    }
    greeting_template_index_ = next_index;
    greeting_template_ = kGreetingTemplates[greeting_template_index_];
}

std::string IdleScreen::BuildGreetingText(int second) const {
    (void)second;
    std::string line = greeting_template_;
    const std::string placeholder = "{name}";
    size_t pos = line.find(placeholder);
    if (pos != std::string::npos) {
        line.replace(pos, placeholder.size(), "#" + std::string("FFF176 ") + greeting_name_ + "#");
    }
    return line;
}

std::string IdleScreen::BuildAlarmText(time_t trigger_time, const std::string& message) const {
    struct tm tm_buf;
    localtime_r(&trigger_time, &tm_buf);
    char time_buf[16];
    strftime(time_buf, sizeof(time_buf), "%H:%M", &tm_buf);

    std::string alarm_text = MATERIAL_SYMBOLS_SCHEDULE;
    alarm_text += " ";
    alarm_text += message.empty() ? "Alarm" : message;
    alarm_text += " @ ";
    alarm_text += time_buf;
    return alarm_text;
}

void IdleScreen::AnimateFlip(lv_obj_t* label, const char* new_text) {
    if (label == nullptr || new_text == nullptr) {
        return;
    }

    lv_coord_t base_y = lv_obj_get_y(label);
    lv_label_set_text(label, new_text);
    lv_obj_set_y(label, base_y - 10);
    lv_obj_set_style_text_opa(label, LV_OPA_0, 0);

    lv_anim_t anim_y;
    lv_anim_init(&anim_y);
    lv_anim_set_var(&anim_y, label);
    lv_anim_set_values(&anim_y, base_y - 10, base_y);
    lv_anim_set_time(&anim_y, 160);
    lv_anim_set_exec_cb(&anim_y, [](void* obj, int32_t v) {
        lv_obj_set_y(static_cast<lv_obj_t*>(obj), v);
    });
    lv_anim_start(&anim_y);

    lv_anim_t anim_opa;
    lv_anim_init(&anim_opa);
    lv_anim_set_var(&anim_opa, label);
    lv_anim_set_values(&anim_opa, LV_OPA_0, LV_OPA_COVER);
    lv_anim_set_time(&anim_opa, 160);
    lv_anim_set_exec_cb(&anim_opa, [](void* obj, int32_t v) {
        lv_obj_set_style_text_opa(static_cast<lv_obj_t*>(obj), v, 0);
    });
    lv_anim_start(&anim_opa);
}

const char* IdleScreen::GetBatteryIconByLevel(int level, bool charging) const {
    if (charging) {
        return MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_BOLT;
    }
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    static const char* levels[] = {
        MATERIAL_SYMBOLS_BATTERY_ANDROID_0,
        MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_2,
        MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_3,
        MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_5,
        MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_FULL,
        MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_FULL,
    };
    return levels[level / 20];
}

std::string IdleScreen::GetCurrentTime() {
    time_t now;
    struct tm timeinfo;
    char strftime_buf[64];
    
    time(&now);
    localtime_r(&now, &timeinfo);
    
    // 格式化时间：13:45
    strftime(strftime_buf, sizeof(strftime_buf), "%H:%M", &timeinfo);
    
    return std::string(strftime_buf);
}

std::string IdleScreen::GetCurrentDate() {
    time_t now;
    struct tm timeinfo;
    char strftime_buf[64];
    
    time(&now);
    localtime_r(&now, &timeinfo);
    
    // 格式化日期：2025-01-14
    strftime(strftime_buf, sizeof(strftime_buf), "%Y-%m-%d", &timeinfo);
    
    return std::string(strftime_buf);
}

std::string IdleScreen::GetWeekDay() {
    time_t now;
    struct tm timeinfo;
    
    time(&now);
    localtime_r(&now, &timeinfo);
    
    const char* weekdays_en[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    const char* weekdays_vi[] = {"Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy"};
    
    std::string weekday = globy::IsVietnamese() ? weekdays_vi[timeinfo.tm_wday] : weekdays_en[timeinfo.tm_wday];
    // ESP_LOGI(TAG, "Current weekday: %s (wday=%d)", weekday.c_str(), timeinfo.tm_wday);
    
    return weekday;
}

#else // CONFIG_ENABLE_IDLE_SCREEN 未定义 - 提供空实现

// ============= 禁用待机界面功能时的空实现 =============

IdleScreen::IdleScreen(globy::IGlobyHost* host)
    : host_(host),
      is_active_(false),
      is_enabled_(false),
      current_theme_(Theme::Pink),
      last_activity_time_(std::chrono::system_clock::now()),
      idle_container_(nullptr),
      background_img_(nullptr),
      logo_img_(nullptr),
      slogan_label_(nullptr),
      time_label_(nullptr),
      weekday_label_(nullptr),
      date_label_(nullptr),
      greeting_label_(nullptr),
      wifi_icon_label_(nullptr),
      battery_icon_label_(nullptr),
      hour_label_(nullptr),
      minute_label_(nullptr),
      second_label_(nullptr),
      clock_row_(nullptr),
      info_row_(nullptr),
      weekday_chip_(nullptr),
      date_chip_(nullptr),
      day_night_icon_img_(nullptr),
      companion_card_(nullptr),
      companion_mascot_img_(nullptr),
      companion_icon_lbl_(nullptr),
      companion_title_lbl_(nullptr),
      companion_sub_lbl_(nullptr),
      menu_panel_(nullptr),
      menu_stage_(nullptr),
      menu_title_(nullptr),
      menu_hint_label_(nullptr),
      picker_row_labels_{},
      menu_rows_{},
      menu_icon_labels_{},
      menu_text_labels_{},
      last_hms_{-1, -1, -1},
      greeting_name_(),
      greeting_template_("Hi, {name}! Let's Chat"),
      greeting_template_index_(-1),
      greeting_mode_cache_(true),
      bottom_line_phase_cache_(-1),
      bottom_line_text_cache_() {
    ESP_LOGI(TAG, "IdleScreen feature is disabled (CONFIG_ENABLE_IDLE_SCREEN not set)");
}

IdleScreen::~IdleScreen() {}

void IdleScreen::Start() {}

void IdleScreen::Stop() {}

void IdleScreen::ResetTimer() {}

void IdleScreen::ToggleTheme() {}

void IdleScreen::SetTheme(Theme) {}

void IdleScreen::PreviewTheme(Theme) {}

void IdleScreen::RestoreSavedTheme() {}

bool IdleScreen::ToggleMainMenu() { return false; }

bool IdleScreen::MoveMainMenu(int) { return false; }

IdleScreen::MainMenuItem IdleScreen::GetMainMenuItem() const { return MainMenuItem::AiTalk; }

bool IdleScreen::SelectMainMenuItem() { return false; }

void IdleScreen::SetMainMenuSelectCallback(std::function<void(MainMenuItem)>) {}

bool IdleScreen::SetMainMenuPicker(const std::string&, const std::string&) { return false; }

bool IdleScreen::SetLevelAdjustPicker(const std::string&, const char*, int) { return false; }

bool IdleScreen::SetCardMenuPicker(const std::string&, const std::vector<CardMenuItem>&, int, const CardMenuTheme&) { return false; }

void IdleScreen::ClearMainMenuPicker() {}

void IdleScreen::RefreshLocalization() {
    last_day_night_slot_ = -1;
    last_hms_[0] = -99;
    last_hms_[1] = -99;
    last_date_cache_[0] = '\0';
    last_companion_state_ = -1;
    last_companion_title_.clear();
    last_companion_sub_.clear();
    if (idle_container_ != nullptr) {
        GlobyDisplayLock lock(host_);
        if (slogan_label_ != nullptr) {
            lv_label_set_text(slogan_label_,
                              globy::Tr("Little Learners, Big Futures", "Bé học vui, tương lai lớn"));
        }
        UpdateMainMenuStyles();
        UpdateDisplay();
    }
}

void IdleScreen::CheckIdleTimeout() {}

void IdleScreen::ShowIdleScreen() {}

void IdleScreen::HideIdleScreen() {}

void IdleScreen::UpdateDisplay() {}

void IdleScreen::CreateIdleScreenUI() {}

void IdleScreen::DestroyIdleScreenUI() {}

std::string IdleScreen::GetCurrentTime() { return "00:00"; }

std::string IdleScreen::GetCurrentDate() { return "2025-01-01"; }

std::string IdleScreen::GetWeekDay() { return ""; }

void IdleScreen::ApplyThemeStyles() {}

void IdleScreen::UpdateMainMenuStyles() {}

std::string IdleScreen::BuildGreetingText(int) const { return ""; }

std::string IdleScreen::BuildAlarmText(time_t, const std::string&) const { return ""; }

void IdleScreen::SelectRandomGreetingTemplate() {}

#endif // CONFIG_ENABLE_IDLE_SCREEN
