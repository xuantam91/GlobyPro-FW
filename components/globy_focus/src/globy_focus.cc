#include "globy_focus.h"
#include "focus_time_assets.h"
#include "globy_host_if.h"
#include "general_timer.h"

#include <material_symbols.h>
#include <cJSON.h>
#include <esp_log.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

LV_FONT_DECLARE(font_material_symbols_14_1);
LV_FONT_DECLARE(font_material_symbols_20_4);

extern "C" {
extern const lv_font_t globy_font_vi_14;
extern const lv_font_t globy_font_vi_20;
}

static const char* TAG = "GlobyFocus";

namespace globy {

namespace {
constexpr int kDailyStudyGoal = 3;

const lv_image_dsc_t* MascotFor(GlobyFocus::State /*st*/, FocusMode /*mode*/) {
    return &kFocusCompanionMascot;
}

const char* ModeIcon(FocusMode mode) {
    switch (mode) {
        case FocusMode::Study: return MATERIAL_SYMBOLS_EDIT_SQUARE;
        case FocusMode::Play: return MATERIAL_SYMBOLS_SPORTS_ESPORTS;
        case FocusMode::Break: return MATERIAL_SYMBOLS_FAVORITE;
    }
    return MATERIAL_SYMBOLS_STAR;
}

int CurrentYmd() {
    time_t now = time(nullptr);
    struct tm t = {};
    localtime_r(&now, &t);
    int year = t.tm_year + 1900;
    if (year < 2025) return 0; // System clock not synced yet
    return year * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
}
} // namespace

GlobyFocus& GlobyFocus::GetInstance() {
    static GlobyFocus instance;
    return instance;
}

GlobyFocus::~GlobyFocus() {
    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
        esp_timer_delete(tick_timer_);
        tick_timer_ = nullptr;
    }
    DestroyUi();
}

void GlobyFocus::Initialize(IGlobyHost* host, GeneralTimer* alarm_timer) {
    host_ = host;
    alarm_timer_ = alarm_timer;
    LoadStats();
    CheckDailyReset();
    if (!tick_timer_) {
        esp_timer_create_args_t args = {};
        args.callback = &GlobyFocus::TimerCallback;
        args.arg = this;
        args.name = "globy_focus";
        esp_timer_create(&args, &tick_timer_);
    }
    menu_cursor_ = static_cast<int>(mode_);
    ESP_LOGI(TAG, "Focus Time 2.0 initialized (sessions_today=%d, min_today=%d, stars=%d)",
             sessions_today_, minutes_today_, stars_today_);
}

void GlobyFocus::SetCompletionCallback(std::function<void(int minutes)> cb) {
    completion_cb_ = std::move(cb);
}

void GlobyFocus::LoadStats() {
    if (!host_) return;
    sessions_today_ = host_->GetSettingsInt("focus", "sessions", 0);
    minutes_today_ = host_->GetSettingsInt("focus", "minutes", 0);
    stars_today_ = host_->GetSettingsInt("focus", "stars", 0);
    stats_day_ = host_->GetSettingsInt("focus", "day", 0);
    int last_mode = host_->GetSettingsInt("focus", "last_mode", 0);
    if (last_mode >= 0 && last_mode <= 2) {
        mode_ = static_cast<FocusMode>(last_mode);
    }
    const auto& theme = GetFocusTheme(mode_);
    int last_idx = host_->GetSettingsInt("focus", "last_didx", theme.default_duration_idx);
    duration_idx_ = std::clamp(last_idx, 0, theme.duration_count - 1);
    mode_dur_idx_[static_cast<int>(mode_)] = duration_idx_;
    total_sec_ = theme.durations[duration_idx_] * 60;
    remaining_sec_ = total_sec_;
}

void GlobyFocus::SaveStats() {
    if (!host_) return;
    host_->SetSettingsInt("focus", "sessions", sessions_today_);
    host_->SetSettingsInt("focus", "minutes", minutes_today_);
    host_->SetSettingsInt("focus", "stars", stars_today_);
    if (stats_day_ > 0) {
        host_->SetSettingsInt("focus", "day", stats_day_);
    }
    host_->SetSettingsInt("focus", "last_mode", static_cast<int>(mode_));
    host_->SetSettingsInt("focus", "last_didx", duration_idx_);
}

void GlobyFocus::CheckDailyReset() {
    int ymd = CurrentYmd();
    if (ymd <= 0) return; // Clock not synced; keep existing stats
    if (stats_day_ != ymd) {
        if (stats_day_ > 0) {
            sessions_today_ = 0;
            minutes_today_ = 0;
            stars_today_ = 0;
        }
        stats_day_ = ymd;
        SaveStats();
    }
}

void GlobyFocus::SelectMode(FocusMode mode) {
    mode_ = mode;
    const auto& theme = GetFocusTheme(mode_);
    duration_idx_ = std::clamp(mode_dur_idx_[static_cast<int>(mode_)], 0, theme.duration_count - 1);
    is_custom_duration_ = false;
    total_sec_ = theme.durations[duration_idx_] * 60;
    remaining_sec_ = total_sec_;
    session_label_ = theme.name;
}

void GlobyFocus::TimerCallback(void* arg) {
    auto* self = static_cast<GlobyFocus*>(arg);
    if (!self || !self->host_) return;
    self->host_->Schedule([self]() {
        self->OnTick();
    });
}

void GlobyFocus::OnTick() {
    if (state_ == State::Completed) {
        if (completed_deadline_us_ > 0 && esp_timer_get_time() >= completed_deadline_us_) {
            completed_deadline_us_ = 0;
            if (tick_timer_) esp_timer_stop(tick_timer_);
            state_ = State::ModeSelect;
            CloseOverlay();
        }
        return;
    }
    if (state_ != State::Running) return;
    int64_t now_us = esp_timer_get_time();
    int64_t diff_us = end_time_us_ - now_us;
    int new_rem = (diff_us > 0) ? static_cast<int>((diff_us + 999999LL) / 1000000LL) : 0;
    if (new_rem != remaining_sec_) {
        remaining_sec_ = std::max(0, new_rem);
        if (remaining_sec_ > 0 && host_) {
            if (!halfway_alert_fired_ && total_sec_ >= 120 && remaining_sec_ <= total_sec_ / 2) {
                halfway_alert_fired_ = true;
                host_->PlayBuiltinSound("popup");
                host_->ShowNotification(globy::Tr("Halfway there!", "Đã qua nửa giờ!"));
            }
            if (!five_min_alert_fired_ && total_sec_ > 5 * 60 && remaining_sec_ <= 5 * 60) {
                five_min_alert_fired_ = true;
                host_->PlayBuiltinSound("popup");
                host_->ShowNotification(globy::Tr("5 minutes left!", "Còn 5 phút!"));
            }
            if (!one_min_alert_fired_ && total_sec_ > 60 && remaining_sec_ <= 60) {
                one_min_alert_fired_ = true;
                host_->PlayBuiltinSound("alarm");
                host_->ShowNotification(globy::Tr("1 minute left!", "Còn 1 phút!"));
            }
        }
        if (overlay_visible_) {
            UpdateUi();
        }
    }
    if (remaining_sec_ <= 0 && !completion_fired_) {
        HandleCompleted();
    }
}

void GlobyFocus::HandleCompleted() {
    if (completion_fired_) return;
    completion_fired_ = true;
    state_ = State::Completed;
    completed_deadline_us_ = esp_timer_get_time() + 30LL * 1000000LL;
    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
        esp_timer_start_periodic(tick_timer_, 500000ULL);
    }
    CheckDailyReset();
    const int mins = std::max(1, total_sec_ / 60);
    if (mode_ == FocusMode::Study) {
        sessions_today_++;
        minutes_today_ += mins;
        stars_today_++;
        SaveStats();
    }
    if (host_) {
        host_->StopAllExternalMedia();
        host_->PlayBuiltinSound("success");
        const char* notif = (mode_ == FocusMode::Study)
            ? globy::Tr("Great job! Study complete!", "Giỏi quá! Đã học xong!")
            : (mode_ == FocusMode::Play ? globy::Tr("Play time done!", "Hết giờ chơi rồi!")
                                        : globy::Tr("Break complete!", "Hết giờ nghỉ rồi!"));
        host_->ShowNotification(notif);
    }
    if (overlay_visible_) {
        UpdateUi();
    } else {
        OpenOverlay();
    }
    if (mode_ == FocusMode::Study && completion_cb_) {
        completion_cb_(mins);
    }
}

bool GlobyFocus::OpenOverlay() {
    if (!host_) return false;
    CheckDailyReset();
    if (state_ != State::Running && state_ != State::Paused && state_ != State::Completed) {
        state_ = State::ModeSelect;
        menu_cursor_ = static_cast<int>(mode_);
    }
    last_arc_val_ = -1;
    last_mascot_ = nullptr;
    CreateUi();
    overlay_visible_ = (overlay_ != nullptr);
    UpdateUi();
    return overlay_visible_;
}

bool GlobyFocus::OpenAlarmOverlay() {
    if (!host_) return false;
    CheckDailyReset();
    if (state_ != State::Running && state_ != State::Paused) {
        state_ = State::AlarmList;
        menu_cursor_ = 3;
    }
    last_arc_val_ = -1;
    last_mascot_ = nullptr;
    CreateUi();
    overlay_visible_ = (overlay_ != nullptr);
    UpdateUi();
    return overlay_visible_;
}

int GlobyFocus::FindActiveAlarmForLabel(const char* label, int* out_hour, int* out_min) const {
    if (!alarm_timer_ || !label) return -1;
    std::vector<alarm_snapshot_t> list;
    alarm_timer_->ListUpcomingAlarms(list, 64, false);
    for (const auto& a : list) {
        if (a.message == label) {
            if (out_hour || out_min) {
                struct tm tm_info{};
                localtime_r(&a.trigger_time, &tm_info);
                if (out_hour) *out_hour = tm_info.tm_hour;
                if (out_min) *out_min = tm_info.tm_min;
            }
            return a.index;
        }
    }
    return -1;
}

void GlobyFocus::LoadAlarmEditorForPreset(int preset_idx) {
    preset_idx = std::clamp(preset_idx, 0, kDailyAlarmPresetCount - 1);
    const auto& p = kDailyAlarmPresets[preset_idx];
    int h = p.default_hour;
    int m = p.default_min;
    alarm_editing_timer_idx_ = FindActiveAlarmForLabel(p.label, &h, &m);
    alarm_edit_hour_ = std::clamp(h, 0, 23);
    alarm_edit_min_ = std::clamp((m / 5) * 5, 0, 55);
}

bool GlobyFocus::SetAlarm(int hour, int minute, const std::string& label, bool daily) {
    if (!alarm_timer_) return false;
    const std::string msg = label.empty() ? "Alarm" : label;
    int existing = FindActiveAlarmForLabel(msg.c_str());
    if (existing >= 0) {
        alarm_timer_->DeleteAlarmByIndex(existing);
    }
    time_t now = time(nullptr);
    struct tm tm_info{};
    localtime_r(&now, &tm_info);
    tm_info.tm_hour = std::clamp(hour, 0, 23);
    tm_info.tm_min = std::clamp(minute, 0, 59);
    tm_info.tm_sec = 0;
    time_t trigger = mktime(&tm_info);
    if (trigger <= now) {
        trigger += SECOND_ONE_DAY;
    }
    char* msg_buf = static_cast<char*>(std::malloc(msg.size() + 1));
    if (!msg_buf) return false;
    std::memcpy(msg_buf, msg.c_str(), msg.size() + 1);
    if (daily) {
        alarm_timer_->TimerAddTimerEventRepeat(trigger, E_PET_TIMER_FUNCTION, 1, msg_buf, SECOND_ONE_DAY, 0, 0);
    } else {
        alarm_timer_->TimerAddTimerEventAbsolute(trigger, E_PET_TIMER_FUNCTION, 1, msg_buf, false);
    }
    if (overlay_visible_) UpdateUi();
    return true;
}

bool GlobyFocus::DeleteAlarm(const std::string& label, int index) {
    if (!alarm_timer_) return false;
    int target = index;
    if (target < 0 && !label.empty()) {
        target = FindActiveAlarmForLabel(label.c_str());
    }
    if (target < 0) return false;
    bool ok = alarm_timer_->DeleteAlarmByIndex(target);
    if (ok && overlay_visible_) UpdateUi();
    return ok;
}

std::string GlobyFocus::GetAlarmsJson() const {
    if (!alarm_timer_) return "{\"success\":false,\"alarms\":[]}";
    std::vector<alarm_snapshot_t> list;
    alarm_timer_->ListUpcomingAlarms(list, 64, false);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", true);
    cJSON* arr = cJSON_AddArrayToObject(root, "alarms");
    for (size_t i = 0; i < list.size(); ++i) {
        struct tm tm_info{};
        localtime_r(&list[i].trigger_time, &tm_info);
        char buf[24] = {0};
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm_info);
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "index", list[i].index);
        cJSON_AddStringToObject(item, "time", buf);
        cJSON_AddStringToObject(item, "label", list[i].message.c_str());
        cJSON_AddBoolToObject(item, "daily", list[i].repeat_seconds > 0);
        cJSON_AddItemToArray(arr, item);
    }
    char* printed = cJSON_PrintUnformatted(root);
    std::string out = printed ? printed : "{\"success\":false}";
    if (printed) cJSON_free(printed);
    cJSON_Delete(root);
    return out;
}

bool GlobyFocus::SaveCurrentAlarm() {
    const auto& p = kDailyAlarmPresets[std::clamp(alarm_cursor_, 0, kDailyAlarmPresetCount - 1)];
    if (!SetAlarm(alarm_edit_hour_, alarm_edit_min_, p.label, true)) return false;
    if (host_) {
        host_->PlayBuiltinSound("success");
        char nbuf[36];
        snprintf(nbuf, sizeof(nbuf), globy::Tr("Alarm %02d:%02d", "Báo thức %02d:%02d"), alarm_edit_hour_, alarm_edit_min_);
        host_->ShowNotification(nbuf);
    }
    return true;
}

bool GlobyFocus::DeleteCurrentAlarm() {
    if (!alarm_timer_) return false;
    const auto& p = kDailyAlarmPresets[std::clamp(alarm_cursor_, 0, kDailyAlarmPresetCount - 1)];
    int existing = FindActiveAlarmForLabel(p.label);
    if (existing < 0) return false;
    bool ok = alarm_timer_->DeleteAlarmByIndex(existing);
    if (ok && host_) {
        host_->PlayBuiltinSound("popup");
        host_->ShowNotification(globy::Tr("Alarm Deleted", "Đã xóa báo thức"));
    }
    return ok;
}

void GlobyFocus::CloseOverlay() {
    if (state_ == State::Completed) {
        completed_deadline_us_ = 0;
        if (tick_timer_) esp_timer_stop(tick_timer_);
        state_ = State::ModeSelect;
    }
    overlay_visible_ = false;
    DestroyUi();
}

bool GlobyFocus::Start(int minutes, const std::string& label) {
    if (minutes > 0) {
        int clamped = std::clamp(minutes, 1, 90);
        total_sec_ = clamped * 60;
        remaining_sec_ = total_sec_;
        is_custom_duration_ = true;
        custom_minutes_ = clamped;
        const auto& theme = GetFocusTheme(mode_);
        for (int i = 0; i < theme.duration_count; ++i) {
            if (theme.durations[i] == clamped) {
                duration_idx_ = i;
                mode_dur_idx_[static_cast<int>(mode_)] = i;
                is_custom_duration_ = false;
                break;
            }
        }
    } else if (state_ != State::Paused) {
        is_custom_duration_ = false;
        const auto& theme = GetFocusTheme(mode_);
        duration_idx_ = std::clamp(duration_idx_, 0, theme.duration_count - 1);
        total_sec_ = theme.durations[duration_idx_] * 60;
        remaining_sec_ = total_sec_;
    }

    if (!label.empty()) {
        session_label_ = label;
    } else {
        session_label_ = GetFocusTheme(mode_).name;
    }

    completion_fired_ = false;
    completed_deadline_us_ = 0;
    if (remaining_sec_ >= total_sec_) {
        halfway_alert_fired_ = false;
        five_min_alert_fired_ = false;
        one_min_alert_fired_ = false;
    }
    end_time_us_ = esp_timer_get_time() + static_cast<int64_t>(remaining_sec_) * 1000000LL;
    state_ = State::Running;

    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
        esp_timer_start_periodic(tick_timer_, 250000ULL);
    }
    if (host_) {
        host_->StopAllExternalMedia();
        host_->PlayBuiltinSound("popup");
    }
    SaveStats();
    if (overlay_visible_) {
        UpdateUi();
    }
    return true;
}

bool GlobyFocus::Pause() {
    if (state_ != State::Running) return false;
    int64_t diff_us = end_time_us_ - esp_timer_get_time();
    remaining_sec_ = (diff_us > 0) ? static_cast<int>((diff_us + 999999LL) / 1000000LL) : 0;
    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
    }
    state_ = State::Paused;
    if (overlay_visible_) UpdateUi();
    return true;
}

bool GlobyFocus::Resume() {
    if (state_ != State::Paused) return false;
    completion_fired_ = false;
    completed_deadline_us_ = 0;
    if (remaining_sec_ >= total_sec_) {
        halfway_alert_fired_ = false;
        five_min_alert_fired_ = false;
        one_min_alert_fired_ = false;
    }
    end_time_us_ = esp_timer_get_time() + static_cast<int64_t>(remaining_sec_) * 1000000LL;
    state_ = State::Running;
    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
        esp_timer_start_periodic(tick_timer_, 250000ULL);
    }
    if (overlay_visible_) UpdateUi();
    return true;
}

bool GlobyFocus::Stop(bool close_ui) {
    if (tick_timer_) {
        esp_timer_stop(tick_timer_);
    }
    is_custom_duration_ = false;
    completion_fired_ = false;
    completed_deadline_us_ = 0;
    const auto& theme = GetFocusTheme(mode_);
    duration_idx_ = std::clamp(duration_idx_, 0, theme.duration_count - 1);
    total_sec_ = theme.durations[duration_idx_] * 60;
    remaining_sec_ = total_sec_;
    state_ = State::ModeSelect;
    if (close_ui) {
        CloseOverlay();
    } else if (overlay_visible_) {
        UpdateUi();
    }
    return true;
}

bool GlobyFocus::CyclePreset(int delta) {
    if (state_ == State::ModeSelect) {
        menu_cursor_ = (menu_cursor_ + delta + 5) % 5;
        if (menu_cursor_ < 3) {
            SelectMode(static_cast<FocusMode>(menu_cursor_));
        }
        if (overlay_visible_) UpdateUi();
        return true;
    }
    if (state_ == State::AlarmList) {
        alarm_cursor_ = (alarm_cursor_ + delta + (kDailyAlarmPresetCount + 1)) % (kDailyAlarmPresetCount + 1);
        if (overlay_visible_) UpdateUi();
        return true;
    }
    if (state_ == State::AlarmEditHour) {
        alarm_edit_hour_ = (alarm_edit_hour_ + delta + 24) % 24;
        if (overlay_visible_) UpdateUi();
        return true;
    }
    if (state_ == State::AlarmEditMin) {
        alarm_edit_min_ = (alarm_edit_min_ + delta * 5 + 60) % 60;
        if (overlay_visible_) UpdateUi();
        return true;
    }
    if (state_ == State::DurationSelect || state_ == State::Ready) {
        const auto& theme = GetFocusTheme(mode_);
        duration_idx_ = (duration_idx_ + delta + theme.duration_count) % theme.duration_count;
        mode_dur_idx_[static_cast<int>(mode_)] = duration_idx_;
        is_custom_duration_ = false;
        total_sec_ = theme.durations[duration_idx_] * 60;
        remaining_sec_ = total_sec_;
        if (overlay_visible_) UpdateUi();
        return true;
    }
    if (state_ == State::Running || state_ == State::Paused) {
        if (host_) {
            int vol = std::clamp(host_->GetVolume() + (delta > 0 ? 8 : -8), 0, 100);
            host_->SetVolume(vol);
            host_->ShowNotification(std::string(globy::Tr("Vol: ", "Âm lượng: ")) + std::to_string(vol) + "%");
        }
        return true;
    }
    if (state_ == State::Completed) {
        completed_deadline_us_ = 0;
        if (tick_timer_) esp_timer_stop(tick_timer_);
        state_ = State::ModeSelect;
        if (overlay_visible_) UpdateUi();
        return true;
    }
    return false;
}

void GlobyFocus::ConfirmExitOrCancel() {
    if (state_ == State::Running || state_ == State::Paused) {
        pre_cancel_state_ = state_;
        if (state_ == State::Running) {
            int64_t diff_us = end_time_us_ - esp_timer_get_time();
            remaining_sec_ = (diff_us > 0) ? static_cast<int>((diff_us + 999999LL) / 1000000LL) : 0;
            if (tick_timer_) esp_timer_stop(tick_timer_);
        }
        state_ = State::CancelConfirm;
        UpdateUi();
        return;
    }
    if (state_ == State::CancelConfirm) {
        Stop(true);
        return;
    }
    CloseOverlay();
}

bool GlobyFocus::OnPowerClick() {
    if (!overlay_visible_) return false;
    switch (state_) {
        case State::ModeSelect:
            if (menu_cursor_ == 4) {
                CloseOverlay();
                return true;
            }
            if (menu_cursor_ == 3) {
                state_ = State::AlarmList;
            } else {
                SelectMode(static_cast<FocusMode>(menu_cursor_));
                state_ = State::DurationSelect;
            }
            UpdateUi();
            return true;
        case State::AlarmList:
            if (alarm_cursor_ >= kDailyAlarmPresetCount) {
                state_ = State::ModeSelect;
                UpdateUi();
                return true;
            }
            LoadAlarmEditorForPreset(alarm_cursor_);
            state_ = State::AlarmEditHour;
            UpdateUi();
            return true;
        case State::AlarmEditHour:
            state_ = State::AlarmEditMin;
            UpdateUi();
            return true;
        case State::AlarmEditMin:
            SaveCurrentAlarm();
            state_ = State::AlarmList;
            UpdateUi();
            return true;
        case State::DurationSelect:
        case State::Ready:
            return Start(0, session_label_);
        case State::Running:
            return Pause();
        case State::Paused:
            return Resume();
        case State::CancelConfirm:
            if (pre_cancel_state_ == State::Running) {
                state_ = State::Paused;
                return Resume();
            }
            state_ = State::Paused;
            UpdateUi();
            return true;
        case State::Completed:
            completed_deadline_us_ = 0;
            if (tick_timer_) esp_timer_stop(tick_timer_);
            if (mode_ == FocusMode::Study) {
                SelectMode(FocusMode::Break);
                state_ = State::DurationSelect;
            } else {
                state_ = State::ModeSelect;
            }
            UpdateUi();
            return true;
    }
    return false;
}

bool GlobyFocus::OnPowerDoubleClick() {
    if (!overlay_visible_) return false;
    ConfirmExitOrCancel();
    return true;
}

bool GlobyFocus::OnVolumeClick(int direction) {
    if (!overlay_visible_) return false;
    if (state_ == State::CancelConfirm) {
        if (direction < 0) {
            Stop(true);
        } else {
            // Vol+: Exit overlay while keeping timer running in background
            if (pre_cancel_state_ == State::Running) {
                state_ = State::Paused;
                Resume();
            } else {
                state_ = State::Paused;
            }
            CloseOverlay();
        }
        return true;
    }
    const bool is_value_adjust = (state_ == State::DurationSelect ||
                                  state_ == State::Ready ||
                                  state_ == State::AlarmEditHour ||
                                  state_ == State::AlarmEditMin);
    const int delta = is_value_adjust ? (direction > 0 ? 1 : -1)
                                      : (direction > 0 ? -1 : 1);
    return CyclePreset(delta);
}

bool GlobyFocus::OnVolumeLongPress(int direction) {
    if (!overlay_visible_) return false;
    if (state_ == State::CancelConfirm) {
        if (direction < 0) {
            Stop(true);
        } else {
            if (pre_cancel_state_ == State::Running) {
                state_ = State::Paused;
                Resume();
            } else {
                state_ = State::Paused;
            }
            CloseOverlay();
        }
        return true;
    }
    if ((state_ == State::AlarmEditHour || state_ == State::AlarmEditMin) && direction > 0) {
        if (DeleteCurrentAlarm()) {
            state_ = State::AlarmList;
            UpdateUi();
            return true;
        }
    }
    if ((state_ == State::ModeSelect || state_ == State::AlarmList || state_ == State::DurationSelect) && direction > 0) {
        CloseOverlay();
        return true;
    }
    if (direction < 0) {
        if (state_ == State::DurationSelect || state_ == State::AlarmList) {
            state_ = State::ModeSelect;
            UpdateUi();
            return true;
        }
        if (state_ == State::AlarmEditHour) {
            state_ = State::AlarmList;
            UpdateUi();
            return true;
        }
        if (state_ == State::AlarmEditMin) {
            state_ = State::AlarmEditHour;
            UpdateUi();
            return true;
        }
    }
    ConfirmExitOrCancel();
    return true;
}

std::string GlobyFocus::GetStatusJson() const {
    const char* state_str = "idle";
    switch (state_) {
        case State::ModeSelect: state_str = "mode_select"; break;
        case State::DurationSelect: state_str = "duration_select"; break;
        case State::Ready: state_str = "ready"; break;
        case State::Running: state_str = "running"; break;
        case State::Paused: state_str = "paused"; break;
        case State::CancelConfirm: state_str = "cancel_confirm"; break;
        case State::Completed: state_str = "completed"; break;
        case State::AlarmList: state_str = "alarm_list"; break;
        case State::AlarmEditHour: state_str = "alarm_edit_hour"; break;
        case State::AlarmEditMin: state_str = "alarm_edit_min"; break;
    }
    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"state\":\"%s\",\"mode\":\"%s\",\"remaining_seconds\":%d,\"total_seconds\":%d,"
             "\"completed_sessions\":%d,\"total_minutes\":%d,\"stars_today\":%d}",
             state_str, GetFocusTheme(mode_).name, remaining_sec_, total_sec_,
             sessions_today_, minutes_today_, stars_today_);
    return std::string(buf);
}

void GlobyFocus::CreateUi() {
    if (!host_ || overlay_) return;
    if (!host_->LockDisplay(2000)) return;

    const int w = host_->GetDisplayWidth();
    const int h = host_->GetDisplayHeight();
    const int ring_sz = (h <= 300) ? 166 : 180;

    overlay_ = lv_obj_create(lv_screen_active());
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(overlay_, w, h);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(kFocusThemes[0].bg), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(overlay_, 0, 0);
    lv_obj_set_style_radius(overlay_, 0, 0);
    lv_obj_set_style_pad_all(overlay_, 0, 0);
    lv_obj_clear_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);

    // 1. Mode Select View (Title high + 3 big sliding cards over 4 items)
    mode_title_ = lv_label_create(overlay_);
    lv_obj_set_width(mode_title_, w - 32);
    lv_obj_set_style_text_align(mode_title_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(mode_title_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(mode_title_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(mode_title_, LV_ALIGN_TOP_MID, 0, 20);
    lv_label_set_text(mode_title_, globy::Tr("Clock & Focus", "Đồng hồ & Tập trung"));

    for (int i = 0; i < 3; ++i) {
        mode_dots_[i] = lv_obj_create(overlay_);
        lv_obj_set_size(mode_dots_[i], 4, 4);
        lv_obj_set_style_radius(mode_dots_[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(mode_dots_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mode_dots_[i], 0, 0);
        lv_obj_set_style_pad_all(mode_dots_[i], 0, 0);
        lv_obj_clear_flag(mode_dots_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(mode_dots_[i], LV_ALIGN_RIGHT_MID, -8, (i - 1) * 12 + 6);
        lv_obj_add_flag(mode_dots_[i], LV_OBJ_FLAG_HIDDEN);
    }

    mode_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(mode_box_, w - 32, 196);
    lv_obj_align(mode_box_, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_bg_opa(mode_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(mode_box_, 0, 0);
    lv_obj_set_style_pad_all(mode_box_, 0, 0);
    lv_obj_set_style_pad_row(mode_box_, 10, 0);
    lv_obj_set_flex_flow(mode_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(mode_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(mode_box_, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; ++i) {
        mode_cards_[i] = lv_obj_create(mode_box_);
        lv_obj_set_size(mode_cards_[i], w - 44, 56);
        lv_obj_set_style_bg_opa(mode_cards_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mode_cards_[i], 2, 0);
        lv_obj_set_style_radius(mode_cards_[i], 18, 0);
        lv_obj_set_style_pad_ver(mode_cards_[i], 0, 0);
        lv_obj_set_style_pad_hor(mode_cards_[i], 16, 0);
        lv_obj_clear_flag(mode_cards_[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* row = lv_obj_create(mode_cards_[i]);
        lv_obj_set_size(row, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_pad_column(row, 12, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        mode_card_icons_[i] = lv_label_create(row);
        lv_obj_set_style_text_font(mode_card_icons_[i], &font_material_symbols_20_4, 0);

        mode_card_labels_[i] = lv_label_create(row);
        lv_obj_set_style_text_font(mode_card_labels_[i], &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(mode_card_labels_[i], lv_color_hex(0xFFFFFF), 0);
    }

    // 1b. Alarm List View (3 big visible sliding rows over 6 daily presets)
    alarm_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(alarm_box_, w - 32, 196);
    lv_obj_align(alarm_box_, LV_ALIGN_TOP_MID, 0, 58);
    lv_obj_set_style_bg_opa(alarm_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(alarm_box_, 0, 0);
    lv_obj_set_style_pad_all(alarm_box_, 0, 0);
    lv_obj_set_style_pad_row(alarm_box_, 10, 0);
    lv_obj_set_flex_flow(alarm_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(alarm_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(alarm_box_, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; ++i) {
        alarm_rows_[i] = lv_obj_create(alarm_box_);
        lv_obj_set_size(alarm_rows_[i], w - 44, 54);
        lv_obj_set_style_bg_color(alarm_rows_[i], lv_color_hex(kAlarmTheme.secondary_bg), 0);
        lv_obj_set_style_bg_opa(alarm_rows_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(alarm_rows_[i], 2, 0);
        lv_obj_set_style_border_color(alarm_rows_[i], lv_color_hex(kAlarmTheme.track), 0);
        lv_obj_set_style_radius(alarm_rows_[i], 16, 0);
        lv_obj_set_style_pad_ver(alarm_rows_[i], 0, 0);
        lv_obj_set_style_pad_hor(alarm_rows_[i], 14, 0);
        lv_obj_clear_flag(alarm_rows_[i], LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* row = lv_obj_create(alarm_rows_[i]);
        lv_obj_set_size(row, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        alarm_row_names_[i] = lv_label_create(row);
        lv_obj_set_style_text_font(alarm_row_names_[i], &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(alarm_row_names_[i], lv_color_hex(0xFFFFFF), 0);

        alarm_row_times_[i] = lv_label_create(row);
        lv_obj_set_style_text_font(alarm_row_times_[i], &globy_font_vi_14, 0);
        lv_obj_set_style_text_color(alarm_row_times_[i], lv_color_hex(kAlarmTheme.accent), 0);
    }

    // 2. Shared Header Pill (Duration, Timer, Completed)
    header_pill_ = lv_obj_create(overlay_);
    lv_obj_set_size(header_pill_, 152, 30);
    lv_obj_align(header_pill_, LV_ALIGN_TOP_MID, 0, 18);
    lv_obj_set_style_bg_color(header_pill_, lv_color_hex(0x244460), 0);
    lv_obj_set_style_border_width(header_pill_, 0, 0);
    lv_obj_set_style_radius(header_pill_, 15, 0);
    lv_obj_set_style_pad_all(header_pill_, 0, 0);
    lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_SCROLLABLE);

    header_label_ = lv_label_create(header_pill_);
    lv_obj_set_style_text_font(header_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(header_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(header_label_);

    // 3. Duration Select View
    dur_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(dur_box_, w - 32, 170);
    lv_obj_align(dur_box_, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_opa(dur_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dur_box_, 0, 0);
    lv_obj_set_style_pad_all(dur_box_, 0, 0);
    lv_obj_set_style_pad_row(dur_box_, 6, 0);
    lv_obj_set_flex_flow(dur_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(dur_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(dur_box_, LV_OBJ_FLAG_SCROLLABLE);

    dur_num_label_ = lv_label_create(dur_box_);
    lv_obj_set_style_text_font(dur_num_label_, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(dur_num_label_, lv_color_hex(0xFFFFFF), 0);

    dur_unit_label_ = lv_label_create(dur_box_);
    lv_obj_set_style_text_font(dur_unit_label_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(dur_unit_label_, lv_color_hex(0x9BD9F8), 0);
    lv_label_set_text(dur_unit_label_, "<   min   >");

    dur_hint_label_ = lv_label_create(dur_box_);
    lv_obj_set_style_text_font(dur_hint_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(dur_hint_label_, lv_color_hex(0x9BD9F8), 0);
    lv_label_set_text(dur_hint_label_, "Press PWR to start");

    // 4. Main Visual Timer Ring View
    arc_ = lv_arc_create(overlay_);
    lv_obj_set_size(arc_, ring_sz, ring_sz);
    lv_obj_align(arc_, LV_ALIGN_CENTER, 0, -10);
    lv_arc_set_rotation(arc_, 270);
    lv_arc_set_bg_angles(arc_, 0, 360);
    lv_arc_set_range(arc_, 0, 1000);
    lv_arc_set_mode(arc_, LV_ARC_MODE_REVERSE);
    lv_obj_remove_style(arc_, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(arc_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc_, 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc_, 14, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc_, true, LV_PART_INDICATOR);

    mascot_img_ = lv_image_create(overlay_);
    lv_image_set_src(mascot_img_, &kFocusCompanionMascot);
    lv_obj_align_to(mascot_img_, arc_, LV_ALIGN_CENTER, 0, -40);

    time_label_ = lv_label_create(overlay_);
    lv_obj_set_width(time_label_, ring_sz - 30);
    lv_obj_set_style_text_align(time_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(time_label_, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(time_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align_to(time_label_, arc_, LV_ALIGN_CENTER, 0, 6);

    status_label_ = lv_label_create(overlay_);
    lv_obj_set_width(status_label_, ring_sz - 34);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(status_label_, &globy_font_vi_14, 0);
    lv_obj_align_to(status_label_, arc_, LV_ALIGN_CENTER, 0, 42);

    // 5. Footer (Stars + sessions today / Play or Break duration)
    footer_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(footer_box_, w - 32, 46);
    lv_obj_align(footer_box_, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_style_bg_opa(footer_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(footer_box_, 0, 0);
    lv_obj_set_style_pad_all(footer_box_, 0, 0);
    lv_obj_set_style_pad_row(footer_box_, 2, 0);
    lv_obj_set_flex_flow(footer_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(footer_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(footer_box_, LV_OBJ_FLAG_SCROLLABLE);

    footer_stars_row_ = lv_obj_create(footer_box_);
    lv_obj_set_size(footer_stars_row_, 96, 22);
    lv_obj_set_style_bg_opa(footer_stars_row_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(footer_stars_row_, 0, 0);
    lv_obj_set_style_pad_all(footer_stars_row_, 0, 0);
    lv_obj_set_style_pad_column(footer_stars_row_, 8, 0);
    lv_obj_set_flex_flow(footer_stars_row_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(footer_stars_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(footer_stars_row_, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; ++i) {
        footer_stars_[i] = lv_label_create(footer_stars_row_);
        lv_obj_set_style_text_font(footer_stars_[i], &font_material_symbols_20_4, 0);
        lv_label_set_text(footer_stars_[i], MATERIAL_SYMBOLS_STAR);
    }

    footer_label_ = lv_label_create(footer_box_);
    lv_obj_set_style_text_font(footer_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(footer_label_, lv_color_hex(0xFFFFFF), 0);

    // 6. Cancel Confirm View
    cancel_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(cancel_box_, w - 36, 152);
    lv_obj_align(cancel_box_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(cancel_box_, lv_color_hex(0x182F49), 0);
    lv_obj_set_style_border_width(cancel_box_, 2, 0);
    lv_obj_set_style_border_color(cancel_box_, lv_color_hex(0x53C9FF), 0);
    lv_obj_set_style_radius(cancel_box_, 20, 0);
    lv_obj_set_style_pad_all(cancel_box_, 12, 0);
    lv_obj_set_style_pad_row(cancel_box_, 8, 0);
    lv_obj_set_flex_flow(cancel_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cancel_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(cancel_box_, LV_OBJ_FLAG_SCROLLABLE);

    cancel_title_ = lv_label_create(cancel_box_);
    lv_obj_set_style_text_font(cancel_title_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(cancel_title_, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(cancel_title_, globy::Tr("Exit Timer?", "Thoát hẹn giờ?"));

    cancel_sub_ = lv_label_create(cancel_box_);
    lv_obj_set_width(cancel_sub_, w - 56);
    lv_obj_set_style_text_align(cancel_sub_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(cancel_sub_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(cancel_sub_, lv_color_hex(0x9BD9F8), 0);
    lv_label_set_text(cancel_sub_,
                      globy::Tr("Vol+: Run in background\nVol-: Reset & Exit\nPWR: Resume",
                                "Vol+: Chạy nền\nVol-: Đặt lại & Thoát\nPWR: Tiếp tục"));

    // 7. Completed Celebration View
    complete_box_ = lv_obj_create(overlay_);
    lv_obj_set_size(complete_box_, w - 32, 196);
    lv_obj_align(complete_box_, LV_ALIGN_CENTER, 0, 14);
    lv_obj_set_style_bg_opa(complete_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(complete_box_, 0, 0);
    lv_obj_set_style_pad_all(complete_box_, 0, 0);
    lv_obj_set_style_pad_row(complete_box_, 8, 0);
    lv_obj_set_flex_flow(complete_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(complete_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(complete_box_, LV_OBJ_FLAG_SCROLLABLE);

    complete_star_img_ = lv_image_create(complete_box_);
    lv_image_set_src(complete_star_img_, &kSmilingStar);

    done_title_label_ = lv_label_create(complete_box_);
    lv_obj_set_style_text_font(done_title_label_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(done_title_label_, lv_color_hex(kCompletedTheme.text_primary), 0);
    lv_label_set_text(done_title_label_, globy::Tr("Great job!", "Tuyệt vời!"));

    done_sub_label_ = lv_label_create(complete_box_);
    lv_obj_set_style_text_font(done_sub_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(done_sub_label_, lv_color_hex(kCompletedTheme.text_secondary), 0);

    done_pill_ = lv_obj_create(complete_box_);
    lv_obj_set_size(done_pill_, 160, 32);
    lv_obj_set_style_bg_color(done_pill_, lv_color_hex(kCompletedTheme.accent), 0);
    lv_obj_set_style_border_width(done_pill_, 0, 0);
    lv_obj_set_style_radius(done_pill_, 16, 0);
    lv_obj_set_style_pad_all(done_pill_, 0, 0);
    lv_obj_clear_flag(done_pill_, LV_OBJ_FLAG_SCROLLABLE);

    done_pill_label_ = lv_label_create(done_pill_);
    lv_obj_set_style_text_font(done_pill_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(done_pill_label_, lv_color_hex(0x30291E), 0);
    lv_obj_center(done_pill_label_);

    lv_obj_move_foreground(overlay_);
    host_->UnlockDisplay();
}

void GlobyFocus::DestroyUi() {
    if (!overlay_ || !host_) return;
    if (host_->LockDisplay(2000)) {
        lv_obj_delete(overlay_);
        overlay_ = nullptr;
        mode_box_ = nullptr;
        mode_title_ = nullptr;
        for (int i = 0; i < 3; ++i) {
            mode_dots_[i] = nullptr;
            mode_cards_[i] = nullptr;
            mode_card_icons_[i] = nullptr;
            mode_card_labels_[i] = nullptr;
            alarm_rows_[i] = nullptr;
            alarm_row_names_[i] = nullptr;
            alarm_row_times_[i] = nullptr;
            footer_stars_[i] = nullptr;
        }
        alarm_box_ = nullptr;
        dur_box_ = nullptr;
        dur_num_label_ = nullptr;
        dur_unit_label_ = nullptr;
        dur_hint_label_ = nullptr;
        header_pill_ = nullptr;
        header_label_ = nullptr;
        arc_ = nullptr;
        mascot_img_ = nullptr;
        time_label_ = nullptr;
        status_label_ = nullptr;
        footer_box_ = nullptr;
        footer_stars_row_ = nullptr;
        footer_label_ = nullptr;
        cancel_box_ = nullptr;
        cancel_title_ = nullptr;
        cancel_sub_ = nullptr;
        complete_box_ = nullptr;
        complete_star_img_ = nullptr;
        done_title_label_ = nullptr;
        done_sub_label_ = nullptr;
        done_pill_ = nullptr;
        done_pill_label_ = nullptr;
        last_arc_val_ = -1;
        last_mascot_ = nullptr;
        host_->UnlockDisplay();
    }
}

void GlobyFocus::UpdateUi() {
    if (!overlay_ || !host_) return;
    if (!host_->LockDisplay(200)) return;

    const FocusModeTheme& theme = GetFocusTheme(mode_);
    const int theme_id = host_->GetSettingsInt("idle_screen", "theme", 1);
    const auto& ui_pal = globy::GetGlobyUiPalette(theme_id);

    // Hide all view groups first, then reveal active group
    lv_obj_add_flag(mode_title_, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; ++i) {
        if (mode_dots_[i]) lv_obj_add_flag(mode_dots_[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(mode_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(alarm_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(dur_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(arc_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(mascot_img_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(footer_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cancel_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(complete_box_, LV_OBJ_FLAG_HIDDEN);

    if (state_ == State::ModeSelect) {
        uint32_t bg_col = ui_pal.is_dark
            ? ((menu_cursor_ == 3) ? kAlarmTheme.bg : (menu_cursor_ == 4 ? 0x182232 : theme.bg))
            : ui_pal.bg_top;
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(bg_col), 0);
        lv_obj_set_style_text_color(mode_title_, lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
        lv_obj_clear_flag(mode_title_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(mode_box_, LV_OBJ_FLAG_HIDDEN);
        const int active_dot = (menu_cursor_ == 0) ? 0 : ((menu_cursor_ == 4) ? 2 : 1);
        const uint32_t dot_accent = ui_pal.is_dark
            ? ((menu_cursor_ == 3) ? kAlarmTheme.accent : (menu_cursor_ == 4 ? 0x94A3B8 : theme.ring_progress))
            : ui_pal.accent;
        for (int i = 0; i < 3; ++i) {
            if (!mode_dots_[i]) continue;
            const bool is_act = (i == active_dot);
            lv_obj_set_size(mode_dots_[i], is_act ? 6 : 4, is_act ? 6 : 4);
            lv_obj_set_style_bg_color(mode_dots_[i], lv_color_hex(is_act ? dot_accent : (ui_pal.is_dark ? 0x475569 : ui_pal.back_border)), 0);
            lv_obj_clear_flag(mode_dots_[i], LV_OBJ_FLAG_HIDDEN);
        }
        int start = std::clamp(menu_cursor_ - 1, 0, 2); // 5 items, 3 visible
        for (int i = 0; i < 3; ++i) {
            int idx = start + i;
            const bool is_alarm = (idx == 3);
            const bool is_back = (idx == 4);
            uint32_t c_sel_bg = ui_pal.is_dark
                ? (is_back ? 0x334155 : (is_alarm ? kAlarmTheme.header_pill : GetFocusTheme(static_cast<FocusMode>(idx)).header_pill))
                : (is_back ? ui_pal.back_sel_bg : ui_pal.card_sel_bg);
            uint32_t c_idle_bg = ui_pal.is_dark
                ? (is_back ? 0x1E293B : (is_alarm ? kAlarmTheme.secondary_bg : GetFocusTheme(static_cast<FocusMode>(idx)).secondary_bg))
                : (is_back ? ui_pal.back_bg : ui_pal.card_bg);
            uint32_t c_sel_bd = ui_pal.is_dark
                ? (is_back ? 0x94A3B8 : (is_alarm ? kAlarmTheme.accent : GetFocusTheme(static_cast<FocusMode>(idx)).ring_progress))
                : ui_pal.card_sel_border;
            uint32_t c_idle_bd = ui_pal.is_dark
                ? (is_back ? 0x334155 : (is_alarm ? kAlarmTheme.track : GetFocusTheme(static_cast<FocusMode>(idx)).ring_track))
                : (is_back ? ui_pal.back_border : ui_pal.card_border);
            uint32_t ic_col = ui_pal.is_dark
                ? (is_back ? 0xCBD5E1 : (is_alarm ? kAlarmTheme.accent : GetFocusTheme(static_cast<FocusMode>(idx)).ring_progress))
                : (is_back ? ui_pal.text_secondary : ui_pal.accent);
            const char* ic_txt = is_back ? MATERIAL_SYMBOLS_ARROW_BACK : (is_alarm ? MATERIAL_SYMBOLS_ALARM : ModeIcon(static_cast<FocusMode>(idx)));
            const char* lbl_txt = is_back ? globy::Tr("Back", "Quay lại")
                : (is_alarm ? globy::Tr("Daily Alarm", "Báo thức ngày")
                            : globy::Tr(GetFocusTheme(static_cast<FocusMode>(idx)).name,
                                        GetFocusTheme(static_cast<FocusMode>(idx)).name_vi));
            const bool sel = (idx == menu_cursor_);
            lv_obj_set_style_border_color(mode_cards_[i], lv_color_hex(sel ? c_sel_bd : c_idle_bd), 0);
            lv_obj_set_style_bg_color(mode_cards_[i], lv_color_hex(sel ? c_sel_bg : c_idle_bg), 0);
            lv_obj_set_style_text_color(mode_card_icons_[i], lv_color_hex(ic_col), 0);
            lv_obj_set_style_text_color(mode_card_labels_[i], lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
            lv_label_set_text(mode_card_icons_[i], ic_txt);
            lv_obj_set_width(mode_card_labels_[i], 132);
            lv_label_set_long_mode(mode_card_labels_[i], sel ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
            lv_obj_set_style_anim_duration(mode_card_labels_[i], sel ? 5000 : 0, 0);
            if (sel && globy::Utf8CharLen(lbl_txt) < 24) {
                std::string padded = std::string(lbl_txt) + "                    ";
                lv_label_set_text(mode_card_labels_[i], padded.c_str());
            } else {
                lv_label_set_text(mode_card_labels_[i], lbl_txt);
            }
        }
    } else if (state_ == State::AlarmList) {
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(ui_pal.is_dark ? kAlarmTheme.bg : ui_pal.bg_top), 0);
        lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(header_pill_, lv_color_hex(ui_pal.is_dark ? kAlarmTheme.header_pill : ui_pal.card_sel_bg), 0);
        lv_obj_set_style_text_color(header_label_, lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
        lv_label_set_text(header_label_, globy::Tr("Daily Alarm", "Báo thức ngày"));
        lv_obj_clear_flag(alarm_box_, LV_OBJ_FLAG_HIDDEN);
        const int total_alarm = kDailyAlarmPresetCount + 1;
        const int active_dot = (alarm_cursor_ == 0) ? 0 : ((alarm_cursor_ == total_alarm - 1) ? 2 : 1);
        for (int i = 0; i < 3; ++i) {
            if (!mode_dots_[i]) continue;
            const bool is_act = (i == active_dot);
            lv_obj_set_size(mode_dots_[i], is_act ? 6 : 4, is_act ? 6 : 4);
            lv_obj_set_style_bg_color(mode_dots_[i], lv_color_hex(is_act ? (ui_pal.is_dark ? kAlarmTheme.accent : ui_pal.accent) : (ui_pal.is_dark ? 0x475569 : ui_pal.back_border)), 0);
            lv_obj_clear_flag(mode_dots_[i], LV_OBJ_FLAG_HIDDEN);
        }

        int start = std::clamp(alarm_cursor_ - 1, 0, kDailyAlarmPresetCount + 1 - 3); // 7 items, 3 visible
        for (int i = 0; i < 3; ++i) {
            int idx = start + i;
            const bool sel = (idx == alarm_cursor_);
            if (idx >= kDailyAlarmPresetCount) {
                lv_obj_set_style_border_color(alarm_rows_[i],
                    lv_color_hex(ui_pal.is_dark ? (sel ? 0x94A3B8 : 0x334155) : (sel ? ui_pal.card_sel_border : ui_pal.back_border)), 0);
                lv_obj_set_style_bg_color(alarm_rows_[i],
                    lv_color_hex(ui_pal.is_dark ? (sel ? 0x334155 : 0x1E293B) : (sel ? ui_pal.back_sel_bg : ui_pal.back_bg)), 0);
                lv_obj_set_style_text_color(alarm_row_names_[i], lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
                lv_label_set_text(alarm_row_names_[i], globy::Tr("Back", "Quay lại"));
                lv_label_set_text(alarm_row_times_[i], "<");
                lv_obj_set_style_text_color(alarm_row_times_[i], lv_color_hex(ui_pal.is_dark ? 0xCBD5E1 : ui_pal.text_secondary), 0);
            } else {
                const auto& p = kDailyAlarmPresets[idx];
                lv_obj_set_style_border_color(alarm_rows_[i],
                    lv_color_hex(ui_pal.is_dark ? (sel ? kAlarmTheme.accent : kAlarmTheme.track) : (sel ? ui_pal.card_sel_border : ui_pal.card_border)), 0);
                lv_obj_set_style_bg_color(alarm_rows_[i],
                    lv_color_hex(ui_pal.is_dark ? (sel ? kAlarmTheme.header_pill : kAlarmTheme.secondary_bg) : (sel ? ui_pal.card_sel_bg : ui_pal.card_bg)), 0);
                lv_obj_set_style_text_color(alarm_row_names_[i], lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
                lv_label_set_text(alarm_row_names_[i], globy::Tr(p.label, p.label_vi));

                int h = 0, m = 0;
                bool active = (FindActiveAlarmForLabel(p.label, &h, &m) >= 0);
                if (active) {
                    char tbuf[12];
                    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", h, m);
                    lv_label_set_text(alarm_row_times_[i], tbuf);
                    lv_obj_set_style_text_color(alarm_row_times_[i], lv_color_hex(ui_pal.is_dark ? kAlarmTheme.accent : ui_pal.accent), 0);
                } else {
                    lv_label_set_text(alarm_row_times_[i], globy::Tr("Off", "Tắt"));
                    lv_obj_set_style_text_color(alarm_row_times_[i], lv_color_hex(ui_pal.is_dark ? kAlarmTheme.text_secondary : ui_pal.text_secondary), 0);
                }
            }
        }
    } else if (state_ == State::AlarmEditHour || state_ == State::AlarmEditMin) {
        const auto& p = kDailyAlarmPresets[std::clamp(alarm_cursor_, 0, kDailyAlarmPresetCount - 1)];
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(kAlarmTheme.bg), 0);
        lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(header_pill_, lv_color_hex(kAlarmTheme.header_pill), 0);
        lv_label_set_text(header_label_, globy::Tr(p.label, p.label_vi));

        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", alarm_edit_hour_, alarm_edit_min_);
        lv_label_set_text(dur_num_label_, tbuf);
        lv_obj_set_style_text_color(dur_unit_label_, lv_color_hex(kAlarmTheme.accent), 0);
        lv_label_set_text(dur_unit_label_,
            state_ == State::AlarmEditHour ? globy::Tr("<  Hour  >", "<  Giờ  >") : globy::Tr("<  Min  >", "<  Phút  >"));
        lv_obj_set_style_text_color(dur_hint_label_, lv_color_hex(kAlarmTheme.text_secondary), 0);
        if (alarm_editing_timer_idx_ >= 0) {
            lv_label_set_text(dur_hint_label_,
                state_ == State::AlarmEditHour ? globy::Tr("PWR:Next  Hold+:Del", "PWR:Tiếp  Giữ+:Xóa") : globy::Tr("PWR:Save  Hold+:Del", "PWR:Lưu  Giữ+:Xóa"));
        } else {
            lv_label_set_text(dur_hint_label_,
                state_ == State::AlarmEditHour ? globy::Tr("PWR: Next", "PWR: Tiếp") : globy::Tr("PWR: Save", "PWR: Lưu"));
        }
        lv_obj_clear_flag(dur_box_, LV_OBJ_FLAG_HIDDEN);
    } else if (state_ == State::DurationSelect) {
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(theme.bg), 0);
        lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(header_pill_, lv_color_hex(theme.header_pill), 0);
        lv_label_set_text(header_label_, globy::Tr(theme.name, theme.name_vi));

        char num_buf[8];
        snprintf(num_buf, sizeof(num_buf), "%d", theme.durations[duration_idx_]);
        lv_label_set_text(dur_num_label_, num_buf);
        lv_label_set_text(dur_unit_label_, globy::Tr("<   min   >", "<  phút  >"));
        lv_label_set_text(dur_hint_label_, globy::Tr("Press PWR to start", "Nhấn PWR để bắt đầu"));
        lv_obj_set_style_text_color(dur_unit_label_, lv_color_hex(theme.text_secondary), 0);
        lv_obj_set_style_text_color(dur_hint_label_, lv_color_hex(theme.text_secondary), 0);
        lv_obj_clear_flag(dur_box_, LV_OBJ_FLAG_HIDDEN);
    } else if (state_ == State::Completed) {
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(kCompletedTheme.bg), 0);
        lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(header_pill_, lv_color_hex(kCompletedTheme.secondary_bg), 0);
        lv_label_set_text(header_label_, globy::Tr("Well Done!", "Hoàn thành!"));

        const int mins = std::max(1, total_sec_ / 60);
        char sub_buf[32];
        snprintf(sub_buf, sizeof(sub_buf), globy::Tr("%d min completed", "Đã xong %d phút"), mins);
        lv_label_set_text(done_sub_label_, sub_buf);

        const char* pill_txt = (mode_ == FocusMode::Study)
            ? globy::Tr("+1 Gold Star", "+1 Sao vàng")
            : (mode_ == FocusMode::Play ? globy::Tr("Ready to study!", "Sẵn sàng học!") : globy::Tr("Back to study!", "Quay lại học!"));
        lv_label_set_text(done_pill_label_, pill_txt);
        lv_obj_clear_flag(complete_box_, LV_OBJ_FLAG_HIDDEN);
    } else {
        // Ready, Running, Paused, CancelConfirm
        lv_obj_set_style_bg_color(overlay_, lv_color_hex(theme.bg), 0);
        lv_obj_clear_flag(header_pill_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(header_pill_, lv_color_hex(theme.header_pill), 0);
        lv_label_set_text(header_label_, globy::Tr(theme.name, theme.name_vi));

        lv_obj_clear_flag(arc_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(mascot_img_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(time_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(footer_box_, LV_OBJ_FLAG_HIDDEN);

        const lv_image_dsc_t* mascot = MascotFor(state_, mode_);
        if (mascot != last_mascot_) {
            lv_image_set_src(mascot_img_, mascot);
            last_mascot_ = mascot;
        }

        int mins = remaining_sec_ / 60;
        int secs = remaining_sec_ % 60;
        char time_buf[16];
        snprintf(time_buf, sizeof(time_buf), "%02d:%02d", mins, secs);
        lv_label_set_text(time_label_, time_buf);

        int progress = (total_sec_ > 0)
            ? static_cast<int>((static_cast<int64_t>(remaining_sec_) * 1000) / total_sec_)
            : 0;
        progress = std::clamp(progress, 0, 1000);
        if (progress != last_arc_val_) {
            lv_arc_set_value(arc_, progress);
            last_arc_val_ = progress;
        }
        lv_obj_set_style_arc_color(arc_, lv_color_hex(theme.ring_track), LV_PART_MAIN);
        lv_obj_set_style_arc_color(arc_,
            lv_color_hex(state_ == State::Paused ? 0xFFD36C : theme.ring_progress),
            LV_PART_INDICATOR);

        const char* status_txt = globy::Tr("Ready?", "Sẵn sàng?");
        if (state_ == State::Running) status_txt = globy::Tr(theme.running_text, theme.running_text_vi);
        else if (state_ == State::Paused) status_txt = globy::Tr("Paused", "Tạm dừng");
        lv_label_set_text(status_label_, status_txt);
        lv_obj_set_style_text_color(status_label_,
            lv_color_hex(state_ == State::Paused ? 0xFFD36C : theme.text_secondary), 0);

        if (mode_ == FocusMode::Study) {
            lv_obj_clear_flag(footer_stars_row_, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 3; ++i) {
                bool earned = (i < sessions_today_);
                lv_obj_set_style_text_color(footer_stars_[i],
                    lv_color_hex(earned ? theme.star_color : theme.ring_track), 0);
            }
            char fbuf[32];
            snprintf(fbuf, sizeof(fbuf), globy::Tr("%d/%d sessions today", "Hôm nay: %d/%d phiên"), sessions_today_, kDailyStudyGoal);
            lv_label_set_text(footer_label_, fbuf);
        } else {
            lv_obj_add_flag(footer_stars_row_, LV_OBJ_FLAG_HIDDEN);
            int sel_min = std::max(1, total_sec_ / 60);
            char fbuf[32];
            snprintf(fbuf, sizeof(fbuf),
                     mode_ == FocusMode::Play ? globy::Tr("%d min session", "%d phút chơi") : globy::Tr("%d min break", "%d phút nghỉ"),
                     sel_min);
            lv_label_set_text(footer_label_, fbuf);
        }

        if (state_ == State::CancelConfirm) {
            lv_obj_clear_flag(cancel_box_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_clear_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    host_->UnlockDisplay();
}

} // namespace globy
