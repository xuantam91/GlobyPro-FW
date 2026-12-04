/**
 * @file music_visualizer.cc
 * @brief Globy Music Full-Bleed Blurred Art UI + minimal Globy Green visualizer + async PSRAM background loader.
 */

#include "music_visualizer.h"
#include "default_album_cover.h"
#include "globy_host_if.h"

extern "C" {
extern const lv_font_t globy_font_vi_14;
extern const lv_font_t globy_font_vi_20;
}

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_jpeg_dec.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

static const char* TAG = "MusicVisualizer";

static constexpr uint32_t kTitleScrollMs        = 22000;
static constexpr int      kVisualizerStripH     = 86;
static constexpr size_t   kMaxThumbJpegBytes    = 256 * 1024;
static constexpr const char* kThumbProxyBase    = "http://globy-music-api.xuantam91.workers.dev/proxy_thumb?url=";

// Theme palette
static constexpr uint32_t kColBg         = 0x0F1312;
static constexpr uint32_t kColAccent     = 0x1ED760;
static constexpr uint32_t kColPlayFill   = 0x163322;
static constexpr uint32_t kColWhite      = 0xFFFFFF;
static constexpr uint32_t kColSub        = 0xB8C0BC;
static constexpr uint32_t kColTrackBg    = 0x404743;
static constexpr uint32_t kColLiveRed    = 0xFF3B30;

namespace music {

// ===================================================================
// Lifecycle
// ===================================================================

MusicVisualizer::~MusicVisualizer() {
    Stop();
}

bool MusicVisualizer::Start(const VisualizerConfig& cfg, const MusicInfo& initial_info) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    if (spectrum_mgr_ && spectrum_mgr_->IsRunning()) {
        ESP_LOGW(TAG, "Already running");
        return true;
    }

    config_ = cfg;
    const int viz_h = std::min(kVisualizerStripH, cfg.canvas_height / 3);
    bg_w_ = cfg.canvas_width;
    bg_h_ = std::max(140, cfg.canvas_height - viz_h);

    // Reset cached state
    last_rev_       = 0xFFFFFFFF;
    last_title_.clear();
    last_artist_.clear();
    last_thumb_url_.clear();
    last_paused_    = false;
    last_buffering_ = false;
    last_pos_sec_   = -1;
    last_dur_ms_    = -1;
    active_rev_     = 0;

    // Allocate reusable PSRAM RGB565 buffer for full-bleed blurred album background
    if (!thumb_buf_) {
        size_t bytes = static_cast<size_t>(bg_w_) * bg_h_ * 2;
        thumb_buf_ = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (thumb_buf_) {
            memset(thumb_buf_, 0, bytes);
            memset(&thumb_dsc_, 0, sizeof(thumb_dsc_));
            thumb_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
            thumb_dsc_.header.cf    = LV_COLOR_FORMAT_RGB565;
            thumb_dsc_.header.w     = bg_w_;
            thumb_dsc_.header.h     = bg_h_;
            thumb_dsc_.data_size    = bytes;
            thumb_dsc_.data         = thumb_buf_;
        }
    }

    // Configure minimal 19-bar Globy Green visualizer at 15 FPS
    spectrum::SpectrumConfig scfg;
    scfg.monochrome                = false;
    scfg.canvas_x                  = cfg.canvas_x;
    scfg.canvas_y                  = cfg.canvas_y;
    scfg.canvas_width              = cfg.canvas_width;
    scfg.canvas_height             = cfg.canvas_height;
    scfg.lcd_width                 = cfg.lcd_width;
    scfg.lcd_height                = cfg.lcd_height;
    scfg.status_bar_h              = cfg.status_bar_h;
    scfg.bar_max_height            = viz_h;
    scfg.fft_size                  = std::min(cfg.fft_size, 256);
    scfg.bar_count                 = (cfg.canvas_width >= 200) ? 19 : 13;
    scfg.accumulate_frames         = 4;
    scfg.refresh_rate_hz           = 15;
    scfg.audio_process_interval_ms = 20;
    scfg.task_priority             = 1;
    scfg.task_core                 = 1;

    spectrum_mgr_ = std::make_unique<spectrum::SpectrumManager>(scfg);

    if (!spectrum_mgr_->AllocateAudioBuffer(cfg.audio_buf_size)) {
        ESP_LOGE(TAG, "Failed to allocate audio buffer (%u bytes)",
                 static_cast<unsigned>(cfg.audio_buf_size));
        spectrum_mgr_.reset();
        return false;
    }

    spectrum_mgr_->SetPeriodicCallback([this]() {
        UpdateMusicUI();
    }, 500);

    if (!spectrum_mgr_->Start()) {
        ESP_LOGE(TAG, "Failed to start spectrum manager");
        spectrum_mgr_.reset();
        return false;
    }

    // Start async thumbnail loader task in PSRAM (0 bytes Internal SRAM used; never touches NVS/flash)
    if (!thumb_task_handle_) {
        thumb_running_ = true;
        BaseType_t ret = xTaskCreatePinnedToCoreWithCaps(
            ThumbTaskEntry, "thumb_dl", 8192, this, 1, &thumb_task_handle_, 0,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (ret != pdPASS) {
            ESP_LOGW(TAG, "Failed to start thumbnail worker");
            thumb_running_ = false;
            thumb_task_handle_ = nullptr;
        }
    }

    MusicInfo info = initial_info;
    if (info.source == SourceType::NONE && info_provider_) {
        info = info_provider_();
    }

    if (lvgl_port_lock(3000)) {
        if (overlay_cb_) overlay_cb_(true);
        BuildMusicUI(info);
        lvgl_port_unlock();
    }

    if (!info.thumbnail_url.empty()) {
        last_thumb_url_ = info.thumbnail_url;
        RequestThumbnail(info.thumbnail_url, info.track_revision);
    }

    ESP_LOGI(TAG, "Started (%dx%d at %d,%d, bg=%dx%d)",
             cfg.canvas_width, cfg.canvas_height, cfg.canvas_x, cfg.canvas_y, bg_w_, bg_h_);
    return true;
}

void MusicVisualizer::Stop() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    thumb_running_ = false;
    if (thumb_task_handle_) {
        xTaskNotifyGive(thumb_task_handle_);
        for (int i = 0; i < 30 && thumb_task_handle_ != nullptr; ++i) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    if (lvgl_port_lock(3000)) {
        DestroyMusicUI();
        if (overlay_cb_) overlay_cb_(false);
        lvgl_port_unlock();
    } else {
        if (overlay_cb_) overlay_cb_(false);
    }

    {
        std::lock_guard<std::mutex> audio_lock(audio_mutex_);
        if (spectrum_mgr_) {
            spectrum_mgr_->Stop();
        }
        spectrum_mgr_.reset();
    }

    if (thumb_buf_) {
        heap_caps_free(thumb_buf_);
        thumb_buf_ = nullptr;
    }
    if (default_thumb_cache_) {
        heap_caps_free(default_thumb_cache_);
        default_thumb_cache_ = nullptr;
        default_thumb_size_ = 0;
    }
    ESP_LOGI(TAG, "Stopped");
}

bool MusicVisualizer::IsRunning() const {
    std::lock_guard<std::mutex> audio_lock(audio_mutex_);
    return spectrum_mgr_ && spectrum_mgr_->IsRunning();
}

// ===================================================================
// Audio feed (thread-safe)
// ===================================================================

int16_t* MusicVisualizer::AllocateAudioBuffer(size_t sample_count) {
    std::lock_guard<std::mutex> audio_lock(audio_mutex_);
    if (!spectrum_mgr_) return nullptr;
    return spectrum_mgr_->AllocateAudioBuffer(sample_count);
}

void MusicVisualizer::FeedAudioData(const int16_t* data, size_t sample_count) {
    std::lock_guard<std::mutex> audio_lock(audio_mutex_);
    if (spectrum_mgr_) {
        spectrum_mgr_->FeedAudioData(data, sample_count);
    }
}

void MusicVisualizer::ReleaseAudioBuffer() {
    std::lock_guard<std::mutex> audio_lock(audio_mutex_);
    if (spectrum_mgr_) {
        spectrum_mgr_->ReleaseAudioBuffer();
    }
}

// ===================================================================
// Music UI — Build (Full-Bleed Blurred Art + Centered Metadata + Large Controls)
// ===================================================================

void MusicVisualizer::BuildMusicUI(const MusicInfo& info) {
    if (!spectrum_mgr_ || !spectrum_mgr_->GetRenderer()) return;
    lv_obj_t* canvas = spectrum_mgr_->GetRenderer()->GetCanvas();
    if (!canvas) return;

    const int w = spectrum_mgr_->GetConfig().canvas_width;
    const int ui_h = bg_h_;
    const int sb_h = std::max(28, config_.status_bar_h);

    if (info.source == SourceType::NONE && !info.is_playing) return;

    // Put canvas behind container_ so transparent status_bar_ floats cleanly over the artwork
    lv_obj_move_background(canvas);

    const lv_font_t* text_font = &lv_font_montserrat_14;
    const lv_font_t* icon_font = &lv_font_montserrat_14;
    if (font_provider_) font_provider_(&text_font, &icon_font);

    const int pad_x = std::max(14, w / 15);  // ~16px on 240px

    // Top UI container (leaves bottom visualizer strip uncovered)
    music_root_ = lv_obj_create(canvas);
    lv_obj_remove_style_all(music_root_);
    lv_obj_set_pos(music_root_, 0, 0);
    lv_obj_set_size(music_root_, w, ui_h);
    lv_obj_set_style_bg_color(music_root_, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(music_root_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(music_root_, LV_OBJ_FLAG_SCROLLABLE);

    // ── Khu vực B: Full-screen crisp album background ─────────────
    bg_img_ = lv_image_create(music_root_);
    lv_obj_set_pos(bg_img_, 0, 0);
    lv_obj_set_size(bg_img_, w, ui_h);
    lv_obj_add_flag(bg_img_, LV_OBJ_FLAG_HIDDEN);

    // ── Khu vực C: Centered Title & Artist + Green Verified Badge ─
    std::string title_str = info.title;
    if (title_str.empty()) {
        switch (info.source) {
            case SourceType::SD_CARD: title_str = globy::Tr("SD Card Music", "Nhạc thẻ nhớ"); break;
            case SourceType::RADIO:   title_str = "Globy Radio";   break;
            default:                  title_str = "Globy Music";   break;
        }
    }

    std::string artist_str = !info.artist.empty() ? info.artist : info.sub_info;
    if (artist_str.empty() && info.bitrate_kbps > 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d kbps", info.bitrate_kbps);
        artist_str = buf;
    }
    if (artist_str.empty()) artist_str = globy::Tr("Globy Streaming", "Đang phát trực tuyến");

    const int title_y = sb_h + std::max(54, (ui_h - sb_h) * 28 / 100);  // ~92-104px on 320px screen
    const int label_w = w - pad_x * 2;

    music_title_label_ = lv_label_create(music_root_);
    lv_obj_set_pos(music_title_label_, pad_x, title_y);
    lv_obj_set_width(music_title_label_, label_w);
    lv_obj_set_style_text_font(music_title_label_, &globy_font_vi_20, 0);
    lv_obj_set_style_text_color(music_title_label_, lv_color_hex(kColWhite), 0);
    lv_obj_set_style_text_align(music_title_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(music_title_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(music_title_label_, kTitleScrollMs, 0);
    lv_label_set_text(music_title_label_, title_str.c_str());

    music_subinfo_label_ = lv_label_create(music_root_);
    lv_obj_set_pos(music_subinfo_label_, pad_x, title_y + 28);
    lv_obj_set_width(music_subinfo_label_, label_w);
    lv_obj_set_style_text_font(music_subinfo_label_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(music_subinfo_label_, lv_color_hex(kColSub), 0);
    lv_obj_set_style_text_align(music_subinfo_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(music_subinfo_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(music_subinfo_label_, kTitleScrollMs, 0);
    lv_label_set_text(music_subinfo_label_, artist_str.c_str());

    // ── Khu vực D: Progress Bar + White Knob + Elapsed / Remaining ─
    const int bar_y = title_y + 62;
    const int bar_w = w - pad_x * 2;
    show_progress_ = (info.duration_ms > 0);

    music_bar_ = lv_bar_create(music_root_);
    lv_obj_set_pos(music_bar_, pad_x, bar_y);
    lv_obj_set_size(music_bar_, bar_w, 4);
    lv_obj_set_style_bg_color(music_bar_, lv_color_hex(kColTrackBg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(music_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(music_bar_, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(music_bar_, lv_color_hex(kColAccent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(music_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(music_bar_, 2, LV_PART_INDICATOR);

    int32_t dur_val = (info.duration_ms > 0) ? static_cast<int32_t>(info.duration_ms) : 100;
    int32_t pos_val = (info.duration_ms > 0) ? static_cast<int32_t>(std::min(info.position_ms, info.duration_ms)) : 0;
    lv_bar_set_range(music_bar_, 0, dur_val);
    lv_bar_set_value(music_bar_, pos_val, LV_ANIM_OFF);

    music_knob_ = lv_obj_create(music_root_);
    lv_obj_remove_style_all(music_knob_);
    lv_obj_set_size(music_knob_, 8, 8);
    lv_obj_set_style_bg_color(music_knob_, lv_color_hex(kColWhite), 0);
    lv_obj_set_style_bg_opa(music_knob_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(music_knob_, 4, 0);
    int knob_x = pad_x + (dur_val > 0 ? (pos_val * (bar_w - 8)) / dur_val : 0);
    lv_obj_set_pos(music_knob_, knob_x, bar_y - 2);
    if (!show_progress_) lv_obj_add_flag(music_knob_, LV_OBJ_FLAG_HIDDEN);

    const int time_y = bar_y + 10;
    music_time_left_ = lv_label_create(music_root_);
    lv_obj_set_style_text_font(music_time_left_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(music_time_left_, lv_color_hex(kColSub), 0);
    lv_obj_set_pos(music_time_left_, pad_x, time_y);

    music_time_remain_ = lv_label_create(music_root_);
    lv_obj_set_style_text_font(music_time_remain_, &globy_font_vi_14, 0);
    lv_obj_set_style_text_color(music_time_remain_, lv_color_hex(kColSub), 0);
    lv_obj_set_width(music_time_remain_, 76);
    lv_obj_set_style_text_align(music_time_remain_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(music_time_remain_, w - pad_x - 76, time_y);

    if (info.is_buffering) {
        lv_label_set_text(music_time_left_, globy::Tr("Buffering...", "Đang tải..."));
        lv_label_set_text(music_time_remain_, "");
    } else if (show_progress_) {
        int64_t rem = std::max<int64_t>(0, info.duration_ms - info.position_ms);
        lv_label_set_text(music_time_left_, MsToTimeString(info.position_ms).c_str());
        lv_label_set_text(music_time_remain_, ("-" + MsToTimeString(rem)).c_str());
    } else {
        lv_label_set_text(music_time_left_, MsToTimeString(info.position_ms).c_str());
        lv_label_set_text(music_time_remain_, info.source == SourceType::RADIO ? globy::Tr("LIVE", "TRỰC TIẾP") : "--:--");
        if (info.source == SourceType::RADIO) {
            lv_obj_set_style_text_color(music_time_remain_, lv_color_hex(kColLiveRed), 0);
        }
    }

    // ── Khu vực E: 5-Icon Symmetrical Playback Controls ────────────
    const int btn_size = 46;
    const int ctrl_y = time_y + 22;

    if (ctrl_y + btn_size <= ui_h) {
        auto make_sym = [&](const char* sym, const lv_font_t* fnt, int x_off, uint32_t col, int y_off) {
            lv_obj_t* l = lv_label_create(music_root_);
            lv_obj_set_style_text_font(l, fnt, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
            lv_label_set_text(l, sym);
            lv_obj_align(l, LV_ALIGN_TOP_MID, x_off, ctrl_y + y_off);
        };

#if LV_FONT_MONTSERRAT_20
        const lv_font_t* transport_font = &lv_font_montserrat_20;
#else
        const lv_font_t* transport_font = &lv_font_montserrat_14;
#endif
        make_sym(LV_SYMBOL_SHUFFLE, &lv_font_montserrat_14, -88, kColSub,   16);
        make_sym(LV_SYMBOL_PREV,    transport_font, -50, kColWhite, 13);
        make_sym(LV_SYMBOL_NEXT,    transport_font,  50, kColWhite, 13);
        make_sym(LV_SYMBOL_LOOP,    &lv_font_montserrat_14,  88, kColSub,   16);

        lv_obj_t* play_btn = lv_obj_create(music_root_);
        lv_obj_remove_style_all(play_btn);
        lv_obj_set_size(play_btn, btn_size, btn_size);
        lv_obj_align(play_btn, LV_ALIGN_TOP_MID, 0, ctrl_y);
        lv_obj_set_style_radius(play_btn, btn_size / 2, 0);
        lv_obj_set_style_bg_color(play_btn, lv_color_hex(kColPlayFill), 0);
        lv_obj_set_style_bg_opa(play_btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(play_btn, lv_color_hex(kColAccent), 0);
        lv_obj_set_style_border_width(play_btn, 2, 0);

        music_play_icon_ = lv_label_create(play_btn);
        lv_obj_set_style_text_font(music_play_icon_, transport_font, 0);
        lv_obj_set_style_text_color(music_play_icon_, lv_color_hex(kColWhite), 0);
        lv_label_set_text(music_play_icon_, info.is_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
        lv_obj_center(music_play_icon_);
    }

    last_rev_       = info.track_revision;
    last_title_     = title_str;
    last_artist_    = artist_str;
    last_paused_    = info.is_paused;
    last_buffering_ = info.is_buffering;
    last_dur_ms_    = info.duration_ms;
    last_pos_sec_   = info.position_ms / 1000;
    active_rev_     = info.track_revision;

    // Show sleek default aurora wave artwork immediately when no thumbnail is present
    // (or as an instant placeholder while an online thumbnail downloads)
    ApplyDefaultArtwork();

    ESP_LOGI(TAG, "Spotify blurred-bg UI built (title='%s', artist='%s')", title_str.c_str(), artist_str.c_str());
}

// ===================================================================
// Music UI — Destroy
// ===================================================================

void MusicVisualizer::DestroyMusicUI() {
    if (music_root_ && lv_obj_is_valid(music_root_) &&
        spectrum_mgr_ && spectrum_mgr_->GetRenderer() &&
        spectrum_mgr_->GetRenderer()->IsCreated()) {
        lv_obj_del(music_root_);
    }
    music_root_          = nullptr;
    bg_img_              = nullptr;
    music_title_label_   = nullptr;
    music_subinfo_label_ = nullptr;
    music_bar_           = nullptr;
    music_knob_          = nullptr;
    music_time_left_     = nullptr;
    music_time_remain_   = nullptr;
    music_play_icon_     = nullptr;
}

// ===================================================================
// Music UI — Periodic Differential Update (LVGL lock held)
// ===================================================================

void MusicVisualizer::UpdateMusicUI() {
    if (!music_root_ || !lv_obj_is_valid(music_root_)) return;
    if (!info_provider_) return;

    MusicInfo info = info_provider_();

    // Sync visualizer pause & buffering/loading wave state
    if (spectrum_mgr_) {
        spectrum_mgr_->SetBuffering(info.is_buffering);
        spectrum_mgr_->SetPaused(info.is_paused || !info.is_playing);
    }

    if (info.track_revision != last_rev_ || info.thumbnail_url != last_thumb_url_) {
        last_rev_ = info.track_revision;
        active_rev_ = info.track_revision;
        if (info.thumbnail_url != last_thumb_url_) {
            last_thumb_url_ = info.thumbnail_url;
            if (!info.thumbnail_url.empty()) {
                ApplyDefaultArtwork();
                RequestThumbnail(info.thumbnail_url, info.track_revision);
            } else {
                ApplyDefaultArtwork();
            }
        }
    }

    if (music_title_label_ && lv_obj_is_valid(music_title_label_) && !info.title.empty() && info.title != last_title_) {
        last_title_ = info.title;
        lv_label_set_text(music_title_label_, info.title.c_str());
    }

    std::string artist_str = !info.artist.empty() ? info.artist : info.sub_info;
    if (artist_str.empty() && info.bitrate_kbps > 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d kbps", info.bitrate_kbps);
        artist_str = buf;
    }
    if (!artist_str.empty() && artist_str != last_artist_ && music_subinfo_label_ && lv_obj_is_valid(music_subinfo_label_)) {
        last_artist_ = artist_str;
        lv_label_set_text(music_subinfo_label_, artist_str.c_str());
    }

    if (info.is_paused != last_paused_ && music_play_icon_ && lv_obj_is_valid(music_play_icon_)) {
        last_paused_ = info.is_paused;
        lv_label_set_text(music_play_icon_, info.is_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
    }

    int64_t pos_sec = info.position_ms / 1000;
    if (pos_sec != last_pos_sec_ || info.duration_ms != last_dur_ms_ || info.is_buffering != last_buffering_) {
        last_pos_sec_   = pos_sec;
        last_dur_ms_    = info.duration_ms;
        last_buffering_ = info.is_buffering;
        show_progress_  = (info.duration_ms > 0);

        if (music_bar_ && lv_obj_is_valid(music_bar_)) {
            int32_t dur_val = (info.duration_ms > 0) ? static_cast<int32_t>(info.duration_ms) : 100;
            int32_t pos_val = (info.duration_ms > 0) ? static_cast<int32_t>(std::min(info.position_ms, info.duration_ms)) : 0;
            lv_bar_set_range(music_bar_, 0, dur_val);
            lv_bar_set_value(music_bar_, pos_val, LV_ANIM_OFF);

            if (music_knob_ && lv_obj_is_valid(music_knob_)) {
                if (show_progress_) {
                    const int w = spectrum_mgr_ ? spectrum_mgr_->GetConfig().canvas_width : config_.canvas_width;
                    const int pad_x = std::max(14, w / 15);
                    const int bar_w = w - pad_x * 2;
                    int knob_x = pad_x + (dur_val > 0 ? (pos_val * (bar_w - 8)) / dur_val : 0);
                    lv_obj_set_x(music_knob_, knob_x);
                    lv_obj_remove_flag(music_knob_, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(music_knob_, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }

        if (music_time_left_ && lv_obj_is_valid(music_time_left_) && music_time_remain_ && lv_obj_is_valid(music_time_remain_)) {
            if (info.is_buffering) {
                lv_label_set_text(music_time_left_, globy::Tr("Buffering...", "Đang tải..."));
                lv_label_set_text(music_time_remain_, "");
            } else if (show_progress_) {
                int64_t rem = std::max<int64_t>(0, info.duration_ms - info.position_ms);
                lv_label_set_text(music_time_left_, MsToTimeString(info.position_ms).c_str());
                lv_label_set_text(music_time_remain_, ("-" + MsToTimeString(rem)).c_str());
            } else {
                lv_label_set_text(music_time_left_, MsToTimeString(info.position_ms).c_str());
                lv_label_set_text(music_time_remain_, info.source == SourceType::RADIO ? globy::Tr("LIVE", "TRỰC TIẾP") : "--:--");
            }
        }
    }

    // Blink red "LIVE" indicator while Radio is actively playing
    if (music_time_remain_ && lv_obj_is_valid(music_time_remain_)) {
        if (info.source == SourceType::RADIO && !info.is_buffering && !info.is_paused) {
            live_blink_on_ = !live_blink_on_;
            lv_obj_set_style_text_color(music_time_remain_, lv_color_hex(kColLiveRed), 0);
            lv_obj_set_style_text_opa(music_time_remain_, live_blink_on_ ? LV_OPA_COVER : LV_OPA_20, 0);
        } else {
            live_blink_on_ = true;
            lv_obj_set_style_text_color(music_time_remain_, lv_color_hex(kColSub), 0);
            lv_obj_set_style_text_opa(music_time_remain_, LV_OPA_COVER, 0);
        }
    }
}

// ===================================================================
// Default Apple Music / Spotify Style Album Cover (embedded 4KB JPEG)
// ===================================================================

void MusicVisualizer::ApplyDefaultArtwork() {
    if (!thumb_buf_ || !bg_img_ || !lv_obj_is_valid(bg_img_) || bg_w_ <= 0 || bg_h_ <= 0) {
        return;
    }

    const int full_h = std::max(bg_h_, config_.canvas_height);
    const size_t top_sz = static_cast<size_t>(bg_w_) * bg_h_ * 2;
    const size_t full_sz = static_cast<size_t>(bg_w_) * full_h * 2;
    auto apply_strip = [&](const uint16_t* full_buf) {
        if (spectrum_mgr_ && spectrum_mgr_->GetRenderer()) {
            const int bar_max_h = spectrum_mgr_->GetConfig().GetBarMaxHeight();
            const int strip_y0 = std::max(0, full_h - bar_max_h - 4);
            const int strip_h = full_h - strip_y0;
            if (strip_h > 0) {
                spectrum_mgr_->GetRenderer()->SetStripBackground(
                    full_buf + strip_y0 * bg_w_, bg_w_, strip_h);
            }
        }
    };

    if (default_thumb_cache_ && default_thumb_size_ == full_sz) {
        memcpy(thumb_buf_, default_thumb_cache_, top_sz);
        apply_strip(reinterpret_cast<const uint16_t*>(default_thumb_cache_));
        lv_image_set_src(bg_img_, &thumb_dsc_);
        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(bg_img_);
        return;
    }

    jpeg_dec_config_t dec_cfg = DEFAULT_JPEG_DEC_CONFIG();
    dec_cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;

    jpeg_dec_handle_t dec = nullptr;
    bool decoded = false;
    if (jpeg_dec_open(&dec_cfg, &dec) == JPEG_ERR_OK && dec) {
        jpeg_dec_io_t io = {};
        io.inbuf = const_cast<uint8_t*>(kDefaultAlbumCoverJpg);
        io.inbuf_len = static_cast<int>(kDefaultAlbumCoverJpgLen);

        jpeg_dec_header_info_t hdr = {};
        if (jpeg_dec_parse_header(dec, &io, &hdr) == JPEG_ERR_OK && hdr.width > 0 && hdr.height > 0) {
            int out_sz = 0;
            if (jpeg_dec_get_outbuf_len(dec, &out_sz) == JPEG_ERR_OK && out_sz > 0) {
                uint8_t* raw_rgb = static_cast<uint8_t*>(
                    heap_caps_aligned_alloc(16, out_sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                if (raw_rgb) {
                    io.outbuf = raw_rgb;
                    if (jpeg_dec_process(dec, &io) == JPEG_ERR_OK) {
                        uint16_t* full_buf = static_cast<uint16_t*>(
                            heap_caps_malloc(full_sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                        if (full_buf) {
                            const uint16_t* src16 = reinterpret_cast<const uint16_t*>(raw_rgb);
                            const int sw = hdr.width;
                            const int sh = hdr.height;
                            if (sw == bg_w_ && sh == full_h) {
                                memcpy(full_buf, src16, full_sz);
                            } else {
                                int crop_w = sw, crop_h = sh;
                                if (sw * full_h > sh * bg_w_) {
                                    crop_h = sh;
                                    crop_w = std::max(1, (sh * bg_w_) / full_h);
                                } else {
                                    crop_w = sw;
                                    crop_h = std::max(1, (sw * full_h) / bg_w_);
                                }
                                const int ox = std::max(0, (sw - crop_w) / 2);
                                const int oy = std::max(0, (sh - crop_h) / 2);
                                for (int y = 0; y < full_h; ++y) {
                                    int sy = oy + (y * crop_h) / full_h;
                                    const uint16_t* srow = src16 + sy * sw;
                                    uint16_t* drow = full_buf + y * bg_w_;
                                    for (int x = 0; x < bg_w_; ++x) {
                                        drow[x] = srow[ox + (x * crop_w) / bg_w_];
                                    }
                                }
                            }
                            memcpy(thumb_buf_, full_buf, top_sz);
                            apply_strip(full_buf);
                            if (default_thumb_cache_) {
                                heap_caps_free(default_thumb_cache_);
                            }
                            default_thumb_cache_ = reinterpret_cast<uint8_t*>(full_buf);
                            default_thumb_size_ = full_sz;
                            decoded = true;
                        }
                    }
                    heap_caps_free(raw_rgb);
                }
            }
        }
        jpeg_dec_close(dec);
    }

    if (decoded) {
        lv_image_set_src(bg_img_, &thumb_dsc_);
        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(bg_img_);
    } else {
        lv_obj_add_flag(bg_img_, LV_OBJ_FLAG_HIDDEN);
    }
}

// ===================================================================
// Async PSRAM Blurred Background Worker
// ===================================================================

void MusicVisualizer::RequestThumbnail(const std::string& url, uint32_t rev) {
    if (!thumb_task_handle_ || url.empty()) return;
    {
        std::lock_guard<std::mutex> lock(thumb_mutex_);
        pending_thumb_url_ = url;
        pending_thumb_rev_ = rev;
    }
    xTaskNotifyGive(thumb_task_handle_);
}

void MusicVisualizer::ThumbTaskEntry(void* param) {
    auto* self = static_cast<MusicVisualizer*>(param);
    self->ThumbTaskLoop();
    self->thumb_task_handle_ = nullptr;
    vTaskDelete(nullptr);
}

void MusicVisualizer::ThumbTaskLoop() {
    while (thumb_running_.load()) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (!thumb_running_.load()) break;

        std::string url;
        uint32_t rev = 0;
        {
            std::lock_guard<std::mutex> lock(thumb_mutex_);
            if (pending_thumb_url_.empty()) continue;
            url = pending_thumb_url_;
            rev = pending_thumb_rev_;
            pending_thumb_url_.clear();
        }

        if (!thumb_buf_ || rev != active_rev_.load()) continue;

        std::string fetch_url = (url.find("http://") == 0)
            ? url
            : (std::string(kThumbProxyBase) + UrlEncode(url));

        uint8_t* jpg_buf = static_cast<uint8_t*>(heap_caps_malloc(kMaxThumbJpegBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!jpg_buf) continue;

        size_t jpg_len = 0;
        int64_t content_len = -1;
        esp_http_client_config_t cfg = {};
        cfg.url = fetch_url.c_str();
        cfg.method = HTTP_METHOD_GET;
        cfg.timeout_ms = 10000;
        cfg.buffer_size = 4096;
        cfg.buffer_size_tx = 512;
        cfg.max_redirection_count = 3;

        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        int http_status = 0;
        if (client) {
            if (esp_http_client_open(client, 0) == ESP_OK) {
                content_len = esp_http_client_fetch_headers(client);
                http_status = esp_http_client_get_status_code(client);
                if (http_status == 200) {
                    int eagain_retries = 0;
                    while (jpg_len < kMaxThumbJpegBytes) {
                        int rlen = esp_http_client_read(
                            client,
                            reinterpret_cast<char*>(jpg_buf) + jpg_len,
                            kMaxThumbJpegBytes - jpg_len);
                        if (rlen > 0) {
                            jpg_len += rlen;
                            eagain_retries = 0;
                            if (rev != active_rev_.load()) break;
                        } else if (rlen == -ESP_ERR_HTTP_EAGAIN && eagain_retries < 5) {
                            ++eagain_retries;
                            vTaskDelay(pdMS_TO_TICKS(50));
                        } else {
                            break;
                        }
                    }
                }
            }
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
        }

        if (content_len > 0 && static_cast<int64_t>(jpg_len) < content_len) {
            ESP_LOGW(TAG, "Thumb truncated: got %zu / %lld bytes (rev=%lu)",
                     jpg_len, (long long)content_len, (unsigned long)rev);
            heap_caps_free(jpg_buf);
            continue;
        }

        if (jpg_len < 16 || jpg_buf[0] != 0xFF || jpg_buf[1] != 0xD8 || rev != active_rev_.load()) {
            ESP_LOGW(TAG, "Thumb fetch/magic skip: status=%d len=%zu rev=%lu/%lu",
                     http_status, jpg_len, (unsigned long)rev, (unsigned long)active_rev_.load());
            heap_caps_free(jpg_buf);
            continue;
        }
        ESP_LOGI(TAG, "Thumb fetched: %zu bytes (rev=%lu)", jpg_len, (unsigned long)rev);

        jpeg_dec_config_t dec_cfg = DEFAULT_JPEG_DEC_CONFIG();
        dec_cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;

        jpeg_dec_handle_t dec = nullptr;
        if (jpeg_dec_open(&dec_cfg, &dec) == JPEG_ERR_OK && dec) {
            jpeg_dec_io_t io = {};
            io.inbuf = jpg_buf;
            io.inbuf_len = static_cast<int>(jpg_len);

            jpeg_dec_header_info_t hdr = {};
            if (jpeg_dec_parse_header(dec, &io, &hdr) == JPEG_ERR_OK && hdr.width > 0 && hdr.height > 0) {
                int out_sz = 0;
                if (jpeg_dec_get_outbuf_len(dec, &out_sz) == JPEG_ERR_OK && out_sz > 0) {
                    uint8_t* raw_rgb = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, out_sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                    if (raw_rgb) {
                        io.outbuf = raw_rgb;
                        if (jpeg_dec_process(dec, &io) == JPEG_ERR_OK && rev == active_rev_.load()) {
                            // Direct 1:1 / bilinear sampling from decoded raw_rgb (no 96x96 downscale -> razor sharp!)
                            const int full_h = std::max(bg_h_, config_.canvas_height);
                            uint16_t* dst16 = static_cast<uint16_t*>(heap_caps_malloc(bg_w_ * full_h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));

                            if (dst16) {
                                const uint16_t* src16 = reinterpret_cast<const uint16_t*>(raw_rgb);
                                const int sw = hdr.width;
                                const int sh = hdr.height;
                                // Aspect-preserving cover crop matching bg_w_ : full_h (no stretching)
                                int crop_w = sw;
                                int crop_h = sh;
                                if (sw * full_h > sh * bg_w_) {
                                    crop_h = sh;
                                    crop_w = std::max(1, (sh * bg_w_) / full_h);
                                } else {
                                    crop_w = sw;
                                    crop_h = std::max(1, (sw * full_h) / bg_w_);
                                }
                                const int ox = std::max(0, (sw - crop_w) / 2);
                                const int oy = std::max(0, (sh - crop_h) / 2);

                                // Sample average luma of upper half to adaptively tame very bright covers
                                uint32_t luma_sum = 0;
                                uint32_t luma_cnt = 0;
                                for (int sy = oy; sy < oy + crop_h / 2; sy += 8) {
                                    for (int sx = ox; sx < ox + crop_w; sx += 8) {
                                        uint16_t p = src16[sy * sw + sx];
                                        int r8 = ((p >> 11) & 0x1F) << 3;
                                        int g8 = ((p >> 5)  & 0x3F) << 2;
                                        int b8 = (p & 0x1F) << 3;
                                        luma_sum += (r8 * 77 + g8 * 150 + b8 * 29) >> 8;
                                        ++luma_cnt;
                                    }
                                }
                                float avg_luma = luma_cnt ? (static_cast<float>(luma_sum) / (luma_cnt * 255.0f)) : 0.4f;
                                // Bright covers (>0.50 luma) get extra dimming so white text/status bar stay crisp
                                float bright_scale = (avg_luma > 0.45f) ? std::max(0.52f, 1.0f - (avg_luma - 0.45f) * 1.15f) : 1.0f;

                                constexpr int kBaseR = 0x10 >> 3;
                                constexpr int kBaseG = 0x14 >> 2;
                                constexpr int kBaseB = 0x13 >> 3;
                                const int sb_h = std::max(28, config_.status_bar_h);

                                for (int y = 0; y < full_h; ++y) {
                                    float fy = static_cast<float>(y) / static_cast<float>(std::max(1, full_h - 1));
                                    float alpha;
                                    if (y < sb_h) {
                                        // Top status bar scrim: subtle dark gradient (0.38 -> 0.62) for readable Wi-Fi/clock/battery
                                        float t = static_cast<float>(y) / static_cast<float>(sb_h);
                                        alpha = 0.38f + 0.24f * t;
                                    } else if (fy < 0.38f) {
                                        // Clear artwork showcase window between status bar and title
                                        alpha = 0.72f;
                                    } else {
                                        // Smoothly darken behind controls & spectrum while keeping artwork visible to bottom
                                        float t = (fy - 0.38f) / 0.62f;
                                        alpha = std::max(0.28f, 0.72f * (1.0f - t * 0.65f));
                                    }
                                    alpha *= bright_scale;

                                    int sy_fp = oy * 256 + (y * (crop_h - 1) * 256) / std::max(1, full_h - 1);
                                    int y0 = std::min(sh - 1, sy_fp >> 8);
                                    int y1 = std::min(sh - 1, y0 + 1);
                                    int wy = sy_fp & 0xFF;

                                    for (int x = 0; x < bg_w_; ++x) {
                                        int sx_fp = ox * 256 + (x * (crop_w - 1) * 256) / std::max(1, bg_w_ - 1);
                                        int x0 = std::min(sw - 1, sx_fp >> 8);
                                        int x1 = std::min(sw - 1, x0 + 1);
                                        int wx = sx_fp & 0xFF;

                                        uint16_t p00 = src16[y0 * sw + x0];
                                        uint16_t p10 = src16[y0 * sw + x1];
                                        uint16_t p01 = src16[y1 * sw + x0];
                                        uint16_t p11 = src16[y1 * sw + x1];

                                        auto bilerp = [&](int shift, int mask) -> int {
                                            int c00 = (p00 >> shift) & mask;
                                            int c10 = (p10 >> shift) & mask;
                                            int c01 = (p01 >> shift) & mask;
                                            int c11 = (p11 >> shift) & mask;
                                            int top = c00 * (256 - wx) + c10 * wx;
                                            int bot = c01 * (256 - wx) + c11 * wx;
                                            return (top * (256 - wy) + bot * wy) >> 16;
                                        };

                                        int r = static_cast<int>(bilerp(11, 0x1F) * alpha + kBaseR * (1.0f - alpha));
                                        int g = static_cast<int>(bilerp(5,  0x3F) * alpha + kBaseG * (1.0f - alpha));
                                        int b = static_cast<int>(bilerp(0,  0x1F) * alpha + kBaseB * (1.0f - alpha));
                                        dst16[y * bg_w_ + x] = static_cast<uint16_t>((r << 11) | (g << 5) | b);
                                    }
                                }

                                if (rev == active_rev_.load() && thumb_running_.load() && lvgl_port_lock(1000)) {
                                    if (thumb_buf_ && bg_img_ && lv_obj_is_valid(bg_img_)) {
                                        memcpy(thumb_buf_, dst16, bg_w_ * bg_h_ * 2);
                                        if (spectrum_mgr_ && spectrum_mgr_->GetRenderer()) {
                                            const int bar_max_h = spectrum_mgr_->GetConfig().GetBarMaxHeight();
                                            const int strip_y0 = std::max(0, full_h - bar_max_h - 4);
                                            const int strip_h = full_h - strip_y0;
                                            if (strip_h > 0) {
                                                spectrum_mgr_->GetRenderer()->SetStripBackground(
                                                    dst16 + strip_y0 * bg_w_, bg_w_, strip_h);
                                            }
                                        }
                                        lv_image_set_src(bg_img_, &thumb_dsc_);
                                        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_HIDDEN);
                                        lv_obj_invalidate(bg_img_);
                                    }
                                    lvgl_port_unlock();
                                }
                                heap_caps_free(dst16);
                            }
                        }
                        heap_caps_free(raw_rgb);
                    }
                }
            }
            jpeg_dec_close(dec);
        }
        heap_caps_free(jpg_buf);
    }
}

// ===================================================================
// Utility
// ===================================================================

std::string MusicVisualizer::MsToTimeString(int64_t ms) {
    if (ms < 0) ms = 0;
    int ts = static_cast<int>(ms / 1000);
    int s  = ts % 60;
    int m  = (ts / 60) % 60;
    int h  = ts / 3600;
    char buf[32];
    if (h > 0) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    else       snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    return buf;
}

std::string MusicVisualizer::UrlEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 3);
    const char hex[] = "0123456789ABCDEF";
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

}  // namespace music
