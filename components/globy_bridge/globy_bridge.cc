#include "globy_bridge.h"
#include "globy_menu_controller.h"
#include "globy_mcp_tools.h"
#include "general_timer.h"
#include "esp32_music.h"
#include "esp32_radio.h"
#include "esp32_sd_music.h"
#include "music_visualizer.h"
#include "qrcode_display.h"
#include "globy_focus.h"
#include "globy_learn.h"

#include <algorithm>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char* TAG = "GlobyBridge";

namespace globy {

GlobyBridge& GlobyBridge::GetInstance() {
    static GlobyBridge instance;
    return instance;
}

void GlobyBridge::Initialize(IGlobyHost* host) {
    host_ = host;
    if (!host_) return;

    // 1. Alarm clock
#if CONFIG_USE_ALARM
    general_timer_ = std::make_unique<GeneralTimer>();
    general_timer_->SetHost(host_);
#endif

    // 2. MusicVisualizer
    music_visualizer_ = std::make_unique<music::MusicVisualizer>();
    music_visualizer_->SetFontProvider([this](const lv_font_t** text_font, const lv_font_t** icon_font) {
        const void* tf = nullptr;
        const void* inf = nullptr;
        const void* linf = nullptr;
        if (host_) host_->GetFonts(&tf, &inf, &linf);
        if (tf && text_font) *text_font = static_cast<const lv_font_t*>(tf);
        if (inf && icon_font) *icon_font = static_cast<const lv_font_t*>(inf);
    });
    music_visualizer_->SetOverlayCallback([this](bool active) {
        if (host_) host_->SetMediaOverlayActive(active);
    });
    music_visualizer_->SetInfoProvider([this]() -> music::MusicInfo {
        music::MusicInfo info;
        if (music_ && (music_->IsPlaying() || music_->IsDownloading() ||
                       (switching_media_.load() && pending_media_type_ == MediaType::OnlineMusic))) {
            info.source = music::SourceType::ONLINE;
            info.is_playing = true;
            info.is_paused = music_->IsPaused();
            info.is_buffering = switching_media_.load() ||
                                music_->GetPlayerState() == AudioPlayerState::Loading ||
                                (music_->IsDownloading() && music_->GetPositionMs() == 0);
            info.title = music_->GetTitle();
            if (info.title.empty()) info.title = pending_media_title_;
            info.sub_info = info.is_buffering ? globy::Tr("Loading...", "Đang tải...") : music_->GetArtist();
            info.thumbnail_url = music_->GetThumbnailUrl();
            info.duration_ms = music_->GetDurationMs();
            info.position_ms = music_->GetPositionMs();
        } else if (radio_ && (radio_->IsPlaying() || radio_->IsDownloading() ||
                              (switching_media_.load() && pending_media_type_ == MediaType::Radio))) {
            info.source = music::SourceType::RADIO;
            info.is_playing = true;
            info.is_buffering = switching_media_.load() ||
                                radio_->GetPlayerState() == AudioPlayerState::Loading ||
                                radio_->GetPlayerState() == AudioPlayerState::Stopping ||
                                !radio_->IsPlaying();
            info.title = radio_->GetCurrentStation();
            if (info.title.empty()) info.title = pending_media_title_;
            info.sub_info = info.is_buffering ? globy::Tr("Loading...", "Đang tải...") : globy::Tr("LIVE", "TRỰC TIẾP");
        } else if (sd_music_ && (sd_music_->IsPlaying() ||
                   sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused ||
                   sd_music_->GetState() == Esp32SdMusic::PlayerState::Preparing ||
                   (switching_media_.load() && pending_media_type_ == MediaType::SdMusic))) {
            info.source = music::SourceType::SD_CARD;
            info.is_playing = true;
            info.is_paused = (sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused);
            info.is_buffering = switching_media_.load() ||
                                (sd_music_->GetState() == Esp32SdMusic::PlayerState::Preparing);
            int idx = sd_music_->GetCurrentIndex();
            auto track = idx >= 0 ? sd_music_->GetTrackInfo(idx) : Esp32SdMusic::TrackInfo{};
            info.title = track.title.empty() ? track.name : track.title;
            if (info.title.empty()) info.title = pending_media_title_;
            info.sub_info = info.is_buffering ? globy::Tr("Loading...", "Đang tải...") : track.artist;
            auto prog = sd_music_->GetProgress();
            info.position_ms = prog.position_ms;
            info.duration_ms = prog.duration_ms;
        }
        return info;
    });

    auto start_viz = [this]() {
        if (!music_visualizer_ || music_visualizer_->IsRunning() || !host_) return;
        music::VisualizerConfig cfg;
        cfg.lcd_width = host_->GetDisplayWidth();
        cfg.lcd_height = host_->GetDisplayHeight();
        cfg.canvas_width = cfg.lcd_width;
        cfg.canvas_height = cfg.lcd_height;
        music_visualizer_->Start(cfg);
    };
    auto stop_viz_if_idle = [this]() {
        if (switching_media_.load()) return;
        bool player_busy = (music_ && (music_->IsPlaying() || music_->IsDownloading())) ||
                           (radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) ||
                           (sd_music_ && (sd_music_->IsPlaying() ||
                                          sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused ||
                                          sd_music_->GetState() == Esp32SdMusic::PlayerState::Preparing));
        if (!player_busy && music_visualizer_ && music_visualizer_->IsRunning()) {
            music_visualizer_->Stop();
        }
    };
    auto pcm_cb = [this](int16_t* pcm, int samples, int /*ch*/, int /*sr*/) {
        if (music_visualizer_ && music_visualizer_->IsRunning() && pcm && samples > 0) {
            music_visualizer_->FeedAudioData(pcm, static_cast<size_t>(samples) * sizeof(int16_t));
        }
    };
    auto state_cb = [this, start_viz, stop_viz_if_idle](AudioPlayerState /*old_st*/, AudioPlayerState new_st) {
        if (host_) {
            host_->Schedule([this, new_st, start_viz, stop_viz_if_idle]() {
                if (new_st == AudioPlayerState::Playing) {
                    switching_media_ = false;
                    start_viz();
                } else if (new_st == AudioPlayerState::Loading) {
                    start_viz();
                } else if (new_st == AudioPlayerState::Idle || new_st == AudioPlayerState::Error) {
                    stop_viz_if_idle();
                }
            });
        }
    };

    // 3. Media Players (Online Music, Radio, SD Music)
    music_ = std::make_unique<Esp32Music>();
    music_->SetHost(host_);
    music_->Initialize(nullptr);
    music_->SetPcmCallback(pcm_cb);
    music_->SetStateCallback(state_cb);
    music_->StartCastPoller();

    radio_ = std::make_unique<Esp32Radio>();
    radio_->SetHost(host_);
    radio_->Initialize(nullptr);
    radio_->SetPcmCallback(pcm_cb);
    radio_->SetStateCallback(state_cb);

#ifdef CONFIG_SD_CARD_ENABLE
    sd_music_ = std::make_unique<Esp32SdMusic>();
    sd_music_->SetHost(host_);
    sd_music_->Initialize(sdcard_, nullptr);
    sd_music_->SetPcmCallback(pcm_cb);
    sd_music_->SetStateCallback(state_cb);
#endif

    // 4. Idle Screen & Main Menu Controller
    menu_controller_ = std::make_unique<GlobyMenuController>(host_);
    menu_controller_->Initialize();

    // 5. Focus Timer & GLOBY Learn Education
    GlobyFocus::GetInstance().Initialize(host_, GetGeneralTimer());
    GlobyLearn::GetInstance().Initialize(host_);
    GlobyFocus::GetInstance().SetCompletionCallback([](int minutes) {
        GlobyLearn::GetInstance().ReportFocusCompletedAsync(minutes);
    });

    ESP_LOGI(TAG, "GlobyBridge initialized (host=%p, sdcard=%p)", host_, sdcard_);
}

void GlobyBridge::OnDeviceStateChanged(int old_state, int new_state) {
    if (host_ && !host_->IsDeviceIdle() && IsMediaActive()) {
        StopAllMedia();
    }
    if (menu_controller_) {
        menu_controller_->OnDeviceStateChanged(old_state, new_state);
    }
    GlobyLearn::GetInstance().OnDeviceStateChanged(new_state);
}

void GlobyBridge::OnAiSpeechText(const std::string& text) {
    GlobyLearn::GetInstance().OnAiSpeechText(text);
}

void GlobyBridge::OnUserSpeechText(const std::string& text) {
    GlobyLearn::GetInstance().OnUserSpeechText(text);
}

bool GlobyBridge::IsLearnOverlayVisible() const {
    return GlobyLearn::GetInstance().IsOverlayVisible();
}

bool GlobyBridge::IsFocusRunning() const {
    auto& focus = GlobyFocus::GetInstance();
    return focus.IsOverlayVisible() || focus.GetState() == GlobyFocus::State::Running;
}

void GlobyBridge::OnRegisterMcpTools() {
    GlobyMcpTools::RegisterAll(host_);
}

void GlobyBridge::StartMediaLoadingVisualizer(MediaType type, const std::string& title) {
    switching_media_ = true;
    pending_media_type_ = type;
    pending_media_title_ = title;
    if (!music_visualizer_ || !host_) return;
    if (music_visualizer_->IsRunning()) return;

    music::VisualizerConfig cfg;
    cfg.lcd_width = host_->GetDisplayWidth();
    cfg.lcd_height = host_->GetDisplayHeight();
    cfg.canvas_width = cfg.lcd_width;
    cfg.canvas_height = cfg.lcd_height;

    music::MusicInfo init_info;
    init_info.is_playing = true;
    init_info.is_buffering = true;
    init_info.title = title;
    init_info.sub_info = globy::Tr("Loading...", "Đang tải...");
    switch (type) {
        case MediaType::Radio:
            init_info.source = music::SourceType::RADIO;
            break;
        case MediaType::SdMusic:
            init_info.source = music::SourceType::SD_CARD;
            break;
        case MediaType::OnlineMusic:
        default:
            init_info.source = music::SourceType::ONLINE;
            break;
    }
    music_visualizer_->Start(cfg, init_info);
}

void GlobyBridge::EndMediaLoading(bool stop_if_idle) {
    switching_media_ = false;
    pending_media_title_.clear();
    if (!stop_if_idle) return;
    bool player_busy = (music_ && (music_->IsPlaying() || music_->IsDownloading())) ||
                       (radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) ||
                       (sd_music_ && (sd_music_->IsPlaying() ||
                                      sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused ||
                                      sd_music_->GetState() == Esp32SdMusic::PlayerState::Preparing));
    if (!player_busy && music_visualizer_ && music_visualizer_->IsRunning()) {
        music_visualizer_->Stop();
    }
}

void GlobyBridge::StopAllMedia() {
    switching_media_ = false;
    pending_media_type_ = MediaType::None;
    pending_media_title_.clear();
    if (music_ && (music_->IsPlaying() || music_->IsDownloading())) {
        music_->StopStreaming();
    }
    if (radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) {
        radio_->Stop();
    }
    if (sd_music_ && (sd_music_->IsPlaying() ||
        sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused)) {
        sd_music_->Stop();
    }
    if (music_visualizer_) {
        music_visualizer_->Stop();
    }
}

void GlobyBridge::StopOtherMedia(MediaType keep) {
    if (keep != MediaType::OnlineMusic && music_ && (music_->IsPlaying() || music_->IsDownloading())) {
        music_->StopStreaming();
    }
    if (keep != MediaType::Radio && radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) {
        radio_->Stop();
    }
    if (keep != MediaType::SdMusic && sd_music_ && (sd_music_->IsPlaying() ||
        sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused)) {
        sd_music_->Stop();
    }
}

bool GlobyBridge::IsMediaActive() const {
    if (switching_media_.load()) return true;
    if (music_visualizer_ && music_visualizer_->IsRunning()) return true;
    if (music_ && (music_->IsPlaying() || music_->IsDownloading())) return true;
    if (radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) return true;
    if (sd_music_ && (sd_music_->IsPlaying() ||
        sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused)) return true;
    return false;
}

bool GlobyBridge::OnPowerClick() {
    auto& qr = qrcode::QRCodeDisplay::GetInstance();
    if (qr.IsDisplayed()) {
        qr.Clear();
        if (GlobyLearn::GetInstance().IsOverlayVisible()) {
            return true;
        }
        if (menu_controller_ && !menu_controller_->IsMainMenuVisible()) {
            menu_controller_->ToggleMainMenu();
        }
        return true;
    }
    if (GlobyFocus::GetInstance().IsOverlayVisible()) {
        return GlobyFocus::GetInstance().OnPowerClick();
    }
    if (GlobyLearn::GetInstance().IsOverlayVisible()) {
        return GlobyLearn::GetInstance().OnPowerClick();
    }
    if (general_timer_ && general_timer_->isRinging()) {
        general_timer_->ClearRinging();
        return true;
    }
    if (menu_controller_ && menu_controller_->IsMainMenuVisible()) {
        return menu_controller_->ActivateMainMenuSelection();
    }
    if (IsMediaActive()) {
        StopAllMedia();
        if (menu_controller_ && !menu_controller_->IsMainMenuVisible()) {
            menu_controller_->ToggleMainMenu();
        }
        if (host_) host_->ShowNotification(globy::Tr("Menu", "Trình đơn"));
        return true;
    }
    if (host_ && host_->IsDeviceIdle() && menu_controller_) {
        bool opened = menu_controller_->ToggleMainMenu();
        host_->ShowNotification(globy::Tr("Menu", "Trình đơn"));
        return opened || true;
    }
    if (menu_controller_) {
        menu_controller_->ResetIdleTimer();
    }
    return false;
}

bool GlobyBridge::OnPowerDoubleClick() {
    if (GlobyFocus::GetInstance().IsOverlayVisible()) {
        return GlobyFocus::GetInstance().OnPowerDoubleClick();
    }
    if (GlobyLearn::GetInstance().IsOverlayVisible()) {
        return GlobyLearn::GetInstance().OnPowerDoubleClick();
    }
    if (menu_controller_) {
        return menu_controller_->ToggleMainMenu();
    }
    return false;
}

bool GlobyBridge::OnVolumeClick(int direction) {
    if (GlobyFocus::GetInstance().IsOverlayVisible()) {
        return GlobyFocus::GetInstance().OnVolumeClick(direction);
    }
    if (GlobyLearn::GetInstance().IsOverlayVisible()) {
        return GlobyLearn::GetInstance().OnVolumeClick(direction);
    }
    if (menu_controller_ && menu_controller_->IsMainMenuVisible()) {
        return menu_controller_->MoveMainMenu(direction > 0 ? -1 : 1);
    }
    if (menu_controller_) {
        menu_controller_->ResetIdleTimer();
    }
    if (sd_music_ && (sd_music_->IsPlaying() ||
        sd_music_->GetState() == Esp32SdMusic::PlayerState::Paused)) {
        StartMediaLoadingVisualizer(MediaType::SdMusic, "");
        if (host_) host_->ShowNotification(direction > 0 ? globy::Tr("Prev", "Bài trước") : globy::Tr("Next", "Bài tiếp"));
        bool ok = (direction > 0) ? sd_music_->Prev() : sd_music_->Next();
        if (!ok) {
            EndMediaLoading(true);
        }
        return true;
    }
    if (music_ && (music_->IsPlaying() || music_->IsDownloading())) {
        StartMediaLoadingVisualizer(MediaType::OnlineMusic, music_->GetTitle());
        if (host_) {
            host_->ShowNotification(direction > 0 ? globy::Tr("Prev", "Bài trước") : globy::Tr("Next", "Bài tiếp"));
            host_->Schedule([this, direction]() {
                bool ok = (direction > 0) ? music_->PrevTrack() : music_->NextTrack();
                if (!ok) {
                    EndMediaLoading(true);
                }
            });
        }
        return true;
    }
    if (radio_ && (radio_->IsPlaying() || radio_->IsDownloading())) {
        StartMediaLoadingVisualizer(MediaType::Radio, radio_->GetCurrentStation());
        if (host_) {
            host_->ShowNotification(direction > 0 ? globy::Tr("Prev", "Bài trước") : globy::Tr("Next", "Bài tiếp"));
            struct RadioSwitchCtx {
                GlobyBridge* bridge;
                Esp32Radio* radio;
                IGlobyHost* host;
                bool prev;
            };
            auto* ctx = new RadioSwitchCtx{this, radio_.get(), host_, direction > 0};
            if (xTaskCreate([](void* arg) {
                    auto* c = static_cast<RadioSwitchCtx*>(arg);
                    bool ok = c->radio && (c->prev ? c->radio->PrevStation() : c->radio->NextStation());
                    if (!ok && c->host) {
                        c->host->Schedule([b = c->bridge]() {
                            b->EndMediaLoading(true);
                        });
                    }
                    delete c;
                    vTaskDelete(nullptr);
                }, "radio_switch", 10240, ctx, 4, nullptr) != pdPASS) {
                delete ctx;
                EndMediaLoading(false);
            }
        }
        return true;
    }
    return false;
}

bool GlobyBridge::OnVolumeLongPress(int direction) {
    if (GlobyFocus::GetInstance().IsOverlayVisible()) {
        return GlobyFocus::GetInstance().OnVolumeLongPress(direction);
    }
    if (GlobyLearn::GetInstance().IsOverlayVisible()) {
        return GlobyLearn::GetInstance().OnVolumeLongPress(direction);
    }
    if (menu_controller_ && menu_controller_->IsMainMenuVisible()) {
        if (direction > 0 && menu_controller_->IsMenuPickerVisible()) {
            menu_controller_->CloseMenuPicker();
            return true;
        }
        return menu_controller_->MoveMainMenu(direction > 0 ? -1 : 1);
    }
    if (menu_controller_) {
        menu_controller_->ResetIdleTimer();
    }
    if (!host_) return false;
    int vol = std::clamp(host_->GetVolume() + (direction > 0 ? 10 : -10), 0, 100);
    host_->SetVolume(vol);
    host_->ShowNotification(std::string(globy::Tr("Volume: ", "Âm lượng: ")) + std::to_string(vol) + "%");
    return true;
}

void GlobyBridge::HandleHilCommand(const std::string& cmd) {
    if (cmd == "HIL:FOCUS") {
        GlobyFocus::GetInstance().OpenOverlay();
        bool started = GlobyFocus::GetInstance().Start(1, "HIL Test");
        ESP_LOGI(TAG, "HIL_ACK FOCUS_STARTED ok=%d", started ? 1 : 0);
    } else if (cmd == "HIL:FOCUS_PAUSE") {
        bool ok = GlobyFocus::GetInstance().Pause();
        ESP_LOGI(TAG, "HIL_ACK FOCUS_PAUSED ok=%d", ok ? 1 : 0);
    } else if (cmd == "HIL:FOCUS_RESUME") {
        bool ok = GlobyFocus::GetInstance().Resume();
        ESP_LOGI(TAG, "HIL_ACK FOCUS_RESUMED ok=%d", ok ? 1 : 0);
    } else if (cmd == "HIL:FOCUS_STOP") {
        GlobyFocus::GetInstance().Stop(true);
        GlobyFocus::GetInstance().CloseOverlay();
        ESP_LOGI(TAG, "HIL_ACK FOCUS_STOPPED");
    } else if (cmd == "HIL:LEARN_VOCAB") {
        GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Vocabulary);
        GlobyLearn::GetInstance().StepVocabulary(1);
        ESP_LOGI(TAG, "HIL_ACK LEARN_VOCAB");
    } else if (cmd == "HIL:LEARN_PRES") {
        GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Presentation);
        ESP_LOGI(TAG, "HIL_ACK LEARN_PRES");
    } else if (cmd == "HIL:LEARN_SPEAK") {
        GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Speaking);
        ESP_LOGI(TAG, "HIL_ACK LEARN_SPEAK");
    } else if (cmd == "HIL:LEARN_LINK") {
        GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Pairing);
        ESP_LOGI(TAG, "HIL_ACK LEARN_LINK");
    } else if (cmd == "HIL:LEARN_CLOSE") {
        GlobyLearn::GetInstance().CloseOverlay();
        ESP_LOGI(TAG, "HIL_ACK LEARN_CLOSED");
    } else if (cmd == "HIL:MUSIC") {
        StopOtherMedia(MediaType::OnlineMusic);
        if (host_) host_->EnsureIdleForMedia();
        bool ok = music_ ? music_->Download("Baby Shark") : false;
        ESP_LOGI(TAG, "HIL_ACK MUSIC_STARTED ok=%d", ok ? 1 : 0);
    } else if (cmd == "HIL:RADIO") {
        StopOtherMedia(MediaType::Radio);
        if (host_) host_->EnsureIdleForMedia();
        bool ok = false;
        if (radio_) {
            ok = radio_->PlayStation("VOV HN");
            if (!ok) ok = radio_->NextStation();
        }
        ESP_LOGI(TAG, "HIL_ACK RADIO_STARTED ok=%d", ok ? 1 : 0);
    } else if (cmd == "HIL:STOP_MEDIA") {
        StopAllMedia();
        ESP_LOGI(TAG, "HIL_ACK MEDIA_STOPPED");
    }
}

} // namespace globy
