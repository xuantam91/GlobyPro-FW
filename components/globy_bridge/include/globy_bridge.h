#pragma once

#include "globy_host_if.h"
#include <atomic>
#include <memory>
#include <string>

class SdCard;
class GeneralTimer;
class Esp32Music;
class Esp32Radio;
class Esp32SdMusic;
namespace music { class MusicVisualizer; }

namespace globy {

class GlobyMenuController;

/**
 * @brief Single integration shim between upstream main/ and GLOBY components.
 */
class GlobyBridge {
public:
    enum class MediaType {
        None,
        OnlineMusic,
        Radio,
        SdMusic,
    };

    static GlobyBridge& GetInstance();

    void Initialize(IGlobyHost* host);
    void OnDeviceStateChanged(int old_state, int new_state);
    void OnAiSpeechText(const std::string& text);
    void OnUserSpeechText(const std::string& text);
    bool IsLearnOverlayVisible() const;
    void OnRegisterMcpTools();
    void StopAllMedia();
    void StopOtherMedia(MediaType keep);
    bool IsMediaActive() const;
    bool IsFocusRunning() const;
    void StartMediaLoadingVisualizer(MediaType type, const std::string& title);
    void EndMediaLoading(bool stop_if_idle);

    // Board button hooks (returns true if GLOBY UI/Media handled the event)
    bool OnPowerClick();
    bool OnPowerDoubleClick();
    bool OnVolumeClick(int direction);      // +1 = Vol+/Prev, -1 = Vol-/Next
    bool OnVolumeLongPress(int direction);  // +1 = Vol+, -1 = Vol-
    void HandleHilCommand(const std::string& cmd);

    // SD Card registration from board
    void SetSdCard(SdCard* sdcard) { sdcard_ = sdcard; }
    SdCard* GetSdCard() const { return sdcard_; }

    IGlobyHost* host() const { return host_; }
    GeneralTimer* GetGeneralTimer() const { return general_timer_.get(); }
    Esp32Music* GetMusic() const { return music_.get(); }
    Esp32Radio* GetRadio() const { return radio_.get(); }
    Esp32SdMusic* GetSdMusic() const { return sd_music_.get(); }
    music::MusicVisualizer* GetMusicVisualizer() const { return music_visualizer_.get(); }
    GlobyMenuController* GetMenuController() const { return menu_controller_.get(); }

private:
    GlobyBridge() = default;
    ~GlobyBridge() = default;

    IGlobyHost* host_ = nullptr;
    SdCard* sdcard_ = nullptr;

    std::unique_ptr<GeneralTimer> general_timer_;
    std::unique_ptr<Esp32Music> music_;
    std::unique_ptr<Esp32Radio> radio_;
    std::unique_ptr<Esp32SdMusic> sd_music_;
    std::unique_ptr<music::MusicVisualizer> music_visualizer_;
    std::unique_ptr<GlobyMenuController> menu_controller_;

    std::atomic<bool> switching_media_{false};
    MediaType pending_media_type_ = MediaType::None;
    std::string pending_media_title_;
};

} // namespace globy
