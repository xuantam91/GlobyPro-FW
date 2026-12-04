#pragma once

#include "idle_screen.h"
#include "esp32_music.h"

#include <memory>
#include <string>
#include <vector>

namespace globy {

struct IGlobyHost;

class GlobyMenuController {
public:
    explicit GlobyMenuController(IGlobyHost* host);
    ~GlobyMenuController() = default;

    void Initialize();
    void ResetIdleTimer();
    void StopIdleScreen();
    void HideIdleScreen();
    void OnDeviceStateChanged(int old_state, int new_state);

    bool ToggleMainMenu();
    bool IsMainMenuVisible() const;
    bool IsMenuPickerVisible() const { return picker_ctx_ != MenuPickerContext::None; }
    bool MoveMainMenu(int delta);
    bool ActivateMainMenuSelection();
    void CloseMenuPicker();

    IdleScreen* idle_screen() { return idle_screen_.get(); }

private:
    enum class MenuPickerContext {
        None,
        MusicRoot,
        SdDirectory,
        SdTrack,
        OnlinePlaylist,
        RadioStation,
        ClockAction,
        AlarmList,
        AlarmAction,
        AiTalkAction,
        LearnPlayAction,
        SettingAction,
        SoundScreenAction,
        SystemAction,
        VolumeAdjust,
        BrightnessAdjust,
        OtaSettingAction,
        PowerAction,
        PowerTimeoutAction,
        RestartConfirm,
        ShutdownConfirm,
        DeviceInfo,
        LcdSettingAction,
        ThemeSettingAction,
        LanguageSettingAction,
        WifiAction,
        WifiAddConfirm,
        WifiResetConfirm,
    };

    struct AlarmMenuEntry {
        bool active = true;
        int timer_index = -1;
        int repeat_seconds = 0;
        time_t trigger_time = 0;
        std::string message;
    };

    bool OpenMenuPicker(MenuPickerContext ctx, const std::string& title,
                        const std::vector<std::string>& items, int initial_index = 0,
                        const std::vector<int>& item_map = {});
    bool RefreshMenuPickerDisplay();
    bool MoveMenuPicker(int delta);
    bool ConfirmMenuPickerSelection();

    bool OpenMusicRootPicker();
    bool OpenSdDirectoryPicker();
    bool OpenSdTrackPicker(const std::string& dir_name);
    bool OpenOnlinePlaylistPicker();
    bool OpenRadioStationPicker();
    bool OpenAiTalkPicker();
    bool OpenLearnPlayPicker();
    bool OpenClockPicker();
    bool OpenAlarmListPicker();
    bool OpenAlarmDetailPicker(int entry_index);
    bool OpenSettingActionPicker();
    bool OpenSoundScreenPicker();
    bool OpenSystemPicker();
    bool OpenVolumeAdjustPicker();
    bool OpenBrightnessAdjustPicker();
    bool OpenOtaSettingPicker();
    bool OpenPowerPicker();
    bool OpenPowerTimeoutPicker();
    bool OpenRestartConfirmPicker();
    bool OpenShutdownConfirmPicker();
    bool OpenDeviceInfoPicker();
    bool OpenLcdSettingPicker();
    bool OpenThemeSettingPicker();
    bool OpenLanguageSettingPicker();
    bool OpenWifiPicker();
    bool OpenWifiAddConfirmPicker();
    bool OpenWifiResetConfirmPicker();

    bool StartAiTalkFromMenu();
    bool StartLearnPlayPrompt(const char* prompt, const char* alert_title);

    IGlobyHost* host_ = nullptr;
    std::unique_ptr<IdleScreen> idle_screen_;

    MenuPickerContext picker_ctx_ = MenuPickerContext::None;
    std::string picker_title_;
    std::vector<std::string> picker_items_;
    std::vector<int> picker_map_;
    int picker_index_ = 0;
    bool keep_main_menu_open_ = false;
    int original_theme_ = 1;

    std::vector<std::string> sd_picker_dirs_;
    std::string current_sd_dir_;
    std::vector<Esp32Music::WebPlaylist> online_playlists_;
    std::vector<AlarmMenuEntry> alarm_entries_;
    int selected_alarm_idx_ = -1;
};

} // namespace globy
