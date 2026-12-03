#pragma once

#include "focus_time_theme.h"

#include <esp_timer.h>
#include <lvgl.h>
#include <atomic>
#include <functional>
#include <string>

class GeneralTimer;

namespace globy {

struct IGlobyHost;

class GlobyFocus {
public:
    enum class State {
        ModeSelect,
        DurationSelect,
        Ready,
        Running,
        Paused,
        CancelConfirm,
        Completed,
        AlarmList,
        AlarmEditHour,
        AlarmEditMin,
    };

    static GlobyFocus& GetInstance();

    void Initialize(IGlobyHost* host, GeneralTimer* alarm_timer = nullptr);
    void SetCompletionCallback(std::function<void(int minutes)> cb);

    // Overlay UI control
    bool OpenOverlay();
    bool OpenAlarmOverlay();
    void CloseOverlay();
    bool IsOverlayVisible() const { return overlay_visible_; }

    // Timer actions (compatible with MCP tool & external callers)
    void SelectMode(FocusMode mode);
    bool Start(int minutes = 0, const std::string& label = "");
    bool Pause();
    bool Resume();
    bool Stop(bool close_ui = false);
    bool CyclePreset(int delta);

    // Unified Alarm helpers (used by UI & MCP tool)
    bool SetAlarm(int hour, int minute, const std::string& label, bool daily = true);
    bool DeleteAlarm(const std::string& label, int index = -1);
    std::string GetAlarmsJson() const;

    // Button handlers when overlay is visible
    bool OnPowerClick();
    bool OnPowerDoubleClick();
    bool OnVolumeClick(int direction);
    bool OnVolumeLongPress(int direction);

    // Status & stats
    State GetState() const { return state_; }
    FocusMode GetMode() const { return mode_; }
    int GetRemainingSeconds() const { return remaining_sec_; }
    int GetTotalSeconds() const { return total_sec_; }
    int GetCompletedSessions() const { return sessions_today_; }
    int GetTotalFocusMinutes() const { return minutes_today_; }
    std::string GetStatusJson() const;

private:
    GlobyFocus() = default;
    ~GlobyFocus();

    void CreateUi();
    void DestroyUi();
    void UpdateUi();
    void OnTick();
    void HandleCompleted();
    void LoadStats();
    void SaveStats();
    void CheckDailyReset();
    void ConfirmExitOrCancel();
    void LoadAlarmEditorForPreset(int preset_idx);
    bool SaveCurrentAlarm();
    bool DeleteCurrentAlarm();
    int FindActiveAlarmForLabel(const char* label, int* out_hour = nullptr, int* out_min = nullptr) const;

    static void TimerCallback(void* arg);

    IGlobyHost* host_ = nullptr;
    GeneralTimer* alarm_timer_ = nullptr;
    std::function<void(int)> completion_cb_;
    esp_timer_handle_t tick_timer_ = nullptr;

    State state_ = State::ModeSelect;
    State pre_cancel_state_ = State::Running;
    FocusMode mode_ = FocusMode::Study;
    int menu_cursor_ = 0; // 0:Study, 1:Play, 2:Break, 3:Daily Alarm
    int alarm_cursor_ = 0;
    int alarm_edit_hour_ = 6;
    int alarm_edit_min_ = 30;
    int alarm_editing_timer_idx_ = -1;
    int duration_idx_ = 4; // Default 25 min Study
    int mode_dur_idx_[3] = {4, 3, 1}; // Study 25m, Play 20m, Break 5m
    bool is_custom_duration_ = false;
    int custom_minutes_ = 0;
    int total_sec_ = 25 * 60;
    int remaining_sec_ = 25 * 60;
    int64_t end_time_us_ = 0;
    int64_t completed_deadline_us_ = 0;
    bool completion_fired_ = false;
    bool halfway_alert_fired_ = false;
    bool five_min_alert_fired_ = false;
    bool one_min_alert_fired_ = false;
    std::string session_label_ = "Study Time";

    // Daily stats (persisted in NVS only on completion / reset)
    int sessions_today_ = 0;
    int minutes_today_ = 0;
    int stars_today_ = 0;
    int stats_day_ = 0;

    // Render diff cache to avoid redundant LVGL invalidations
    int last_arc_val_ = -1;
    const lv_image_dsc_t* last_mascot_ = nullptr;

    std::atomic<bool> overlay_visible_{false};
    lv_obj_t* overlay_ = nullptr;

    // Mode Select screen widgets (3 visible sliding cards over 4 items)
    lv_obj_t* mode_box_ = nullptr;
    lv_obj_t* mode_title_ = nullptr;
    lv_obj_t* mode_dots_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* mode_cards_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* mode_card_icons_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* mode_card_labels_[3] = {nullptr, nullptr, nullptr};

    // Alarm List screen widgets (3 visible sliding rows over 6 daily presets)
    lv_obj_t* alarm_box_ = nullptr;
    lv_obj_t* alarm_rows_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* alarm_row_names_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* alarm_row_times_[3] = {nullptr, nullptr, nullptr};

    // Duration Select screen widgets
    lv_obj_t* dur_box_ = nullptr;
    lv_obj_t* dur_num_label_ = nullptr;
    lv_obj_t* dur_unit_label_ = nullptr;
    lv_obj_t* dur_hint_label_ = nullptr;

    // Shared Header Pill (used in DurationSelect, Timer, Completed)
    lv_obj_t* header_pill_ = nullptr;
    lv_obj_t* header_label_ = nullptr;

    // Main Timer Ring widgets
    lv_obj_t* arc_ = nullptr;
    lv_obj_t* mascot_img_ = nullptr;
    lv_obj_t* time_label_ = nullptr;
    lv_obj_t* status_label_ = nullptr;

    // Footer widgets (Stars + session count / Play or Break label)
    lv_obj_t* footer_box_ = nullptr;
    lv_obj_t* footer_stars_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* footer_stars_row_ = nullptr;
    lv_obj_t* footer_label_ = nullptr;

    // Cancel Confirm widgets
    lv_obj_t* cancel_box_ = nullptr;
    lv_obj_t* cancel_title_ = nullptr;
    lv_obj_t* cancel_sub_ = nullptr;

    // Completed celebration widgets
    lv_obj_t* complete_box_ = nullptr;
    lv_obj_t* complete_star_img_ = nullptr;
    lv_obj_t* done_title_label_ = nullptr;
    lv_obj_t* done_sub_label_ = nullptr;
    lv_obj_t* done_pill_ = nullptr;
    lv_obj_t* done_pill_label_ = nullptr;
};

} // namespace globy
