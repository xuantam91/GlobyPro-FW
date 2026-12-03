/**
 * @file esp32_music.cc
 * @brief Online music player implementation.
 *
 * Inherits AudioStreamPlayer for HTTP streaming / decoding / FFT.
 * Adds: song search API, ESP32 authentication, lyrics via LyricManager.
 */

#include "esp32_music.h"
#include "globy_host_if.h"
#include "globy_net_adapter.h"
#include "http.h"
#include "globy_host_if.h"

#include <esp_log.h>
#include <esp_mac.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_timer.h>
#include <psa/crypto.h>
#include <cJSON.h>
#include <cstring>
#include <algorithm>
#include <sstream>
#include <cctype>

static const char* TAG = "Esp32Music";

/* ================================================================== */
/*  URL encoding                                                      */
/* ================================================================== */

std::string Esp32Music::UrlEncode(const std::string& str)
{
    std::string encoded;
    char hex[4];

    for (size_t i = 0; i < str.length(); ++i) {
        unsigned char c = str[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded += c;
        } else if (c == ' ') {
            encoded += '+';
        } else {
            snprintf(hex, sizeof(hex), "%%%02X", c);
            encoded += hex;
        }
    }
    return encoded;
}

std::string Esp32Music::BuildUrlWithParams(const std::string& base,
                                           const std::string& path,
                                           const std::string& query)
{
    std::string result = base + path + "?";
    size_t pos = 0;
    size_t amp = 0;

    while ((amp = query.find("&", pos)) != std::string::npos) {
        std::string param = query.substr(pos, amp - pos);
        size_t eq = param.find("=");
        if (eq != std::string::npos) {
            result += param.substr(0, eq) + "=" + UrlEncode(param.substr(eq + 1)) + "&";
        } else {
            result += param + "&";
        }
        pos = amp + 1;
    }

    std::string last = query.substr(pos);
    size_t eq = last.find("=");
    if (eq != std::string::npos) {
        result += last.substr(0, eq) + "=" + UrlEncode(last.substr(eq + 1));
    } else {
        result += last;
    }
    return result;
}

/* ================================================================== */
/*  ESP32 Authentication helpers                                      */
/* ================================================================== */

std::string Esp32Music::GetDeviceMac()
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char buf[18];
    snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(buf);
}

std::string Esp32Music::GetDeviceChipId()
{
    std::string mac = GetDeviceMac();
    mac.erase(std::remove(mac.begin(), mac.end(), ':'), mac.end());
    return mac;
}

std::string Esp32Music::GenerateDynamicKey(int64_t timestamp)
{
    const std::string secret_key = "your-esp32-secret-key-2024";
    std::string mac     = GetDeviceMac();
    std::string chip_id = GetDeviceChipId();

    std::string data = mac + ":" + chip_id + ":" + std::to_string(timestamp) + ":" + secret_key;

    unsigned char hash[32];
    size_t hash_len = 0;
    psa_hash_compute(PSA_ALG_SHA_256, reinterpret_cast<const uint8_t*>(data.data()), data.size(), hash, sizeof(hash), &hash_len);

    std::string key;
    for (int i = 0; i < 16; ++i) {
        char hex[3];
        snprintf(hex, sizeof(hex), "%02X", hash[i]);
        key += hex;
    }
    return key;
}

void Esp32Music::AddAuthHeaders(void* http_ptr)
{
    auto* http = static_cast<Http*>(http_ptr);
    if (!http) return;

    int64_t timestamp   = esp_timer_get_time() / 1000000;
    std::string key     = GenerateDynamicKey(timestamp);
    std::string mac     = GetDeviceMac();
    std::string chip_id = GetDeviceChipId();

    http->SetHeader("X-MAC-Address", mac);
    http->SetHeader("X-Chip-ID", chip_id);
    http->SetHeader("X-Timestamp", std::to_string(timestamp));
    http->SetHeader("X-Dynamic-Key", key);

    ESP_LOGI(TAG, "Auth headers: MAC=%s ChipID=%s", mac.c_str(), chip_id.c_str());
}

/* ================================================================== */
/*  Constructor / Destructor                                          */
/* ================================================================== */

Esp32Music::Esp32Music()
    : AudioStreamPlayer(),
      song_name_displayed_(false),
      full_info_displayed_(false)
{
}

Esp32Music::~Esp32Music()
{
    ESP_LOGI(TAG, "Destroying Esp32Music");
    StopCastPoller();
    lyric_mgr_.Stop();
    StopStreaming();
    ESP_LOGI(TAG, "Esp32Music destroyed");
}

void Esp32Music::Initialize(AudioCodec* codec)
{
    if (codec) {
        SetAudioCodec(codec);
    }
    ESP_LOGI(TAG, "Music player initialised (codec=%s)", codec ? "direct" : "app-pipeline");
}

/* ================================================================== */
/*  Music interface: Download (search API)                            */
/* ================================================================== */

bool Esp32Music::Download(const std::string& song_name, const std::string& artist_name)
{
    ESP_LOGI(TAG, "Searching for: %s (artist: %s)", song_name.c_str(), artist_name.c_str());

    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        last_downloaded_data_.clear();
        title_name_.clear();
        artist_name_.clear();
        current_song_name_ = song_name;
    }

    std::string base_url = GetCheckMusicServerUrl();
    std::string full_url = base_url + "/stream_pcm?song=" +
                           UrlEncode(song_name) + "&artist=" + UrlEncode(artist_name);

    ESP_LOGI(TAG, "API URL: %s", full_url.c_str());

    auto network = host_ ? host_->GetNetwork() : nullptr;
    auto http = globy::NetAdapter::CreateHttp(network, 0);
    if (!http) {
        ESP_LOGE(TAG, "Failed to create HTTP client");
        return false;
    }

    http->SetHeader("User-Agent", "ESP32-Music-Player/1.0");
    http->SetHeader("Accept", "application/json");
    AddAuthHeaders(http.get());

    if (!http->Open("GET", full_url)) {
        ESP_LOGE(TAG, "Failed to connect to music API");
        return false;
    }

    int status = http->GetStatusCode().value_or(-1);
    if (status != 200) {
        ESP_LOGE(TAG, "API returned HTTP %d", status);
        http->Close();
        return false;
    }

    last_downloaded_data_ = http->ReadAll();
    http->Close();

    ESP_LOGI(TAG, "API response: %zu bytes", last_downloaded_data_.size());

    if (last_downloaded_data_.empty()) {
        ESP_LOGE(TAG, "Empty API response");
        return false;
    }

    /* Parse JSON */
    cJSON* root = cJSON_Parse(last_downloaded_data_.c_str());
    if (!root) {
        ESP_LOGE(TAG, "JSON parse failed");
        return false;
    }

    cJSON* j_artist   = cJSON_GetObjectItem(root, "artist");
    cJSON* j_title    = cJSON_GetObjectItem(root, "title");
    cJSON* j_audio    = cJSON_GetObjectItem(root, "audio_url");
    cJSON* j_duration = cJSON_GetObjectItem(root, "duration");
    cJSON* j_thumb    = cJSON_GetObjectItem(root, "thumbnail");

    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        if (cJSON_IsString(j_artist)) artist_name_ = j_artist->valuestring;
        if (cJSON_IsString(j_title))  title_name_  = j_title->valuestring;
        thumbnail_url_ = (cJSON_IsString(j_thumb) && j_thumb->valuestring) ? j_thumb->valuestring : "";
        ++track_revision_;
    }
    if (cJSON_IsNumber(j_duration)) {
        duration_ms_ = static_cast<int64_t>(j_duration->valuedouble * 1000);
        ESP_LOGI(TAG, "Duration from API: %lld ms", duration_ms_);
    } else {
        duration_ms_ = 0;
    }
    bitrate_kbps_ = 0;  // reset — will be set by OnStreamInfoReady

    ESP_LOGI(TAG, "Song: %s | Artist: %s", title_name_.c_str(), artist_name_.c_str());
    ESP_LOGI(TAG, "Audio URL: %s", cJSON_IsString(j_audio) ? j_audio->valuestring : "N/A");

    /* Validate audio URL */
    if (!cJSON_IsString(j_audio) || !j_audio->valuestring || strlen(j_audio->valuestring) == 0) {
        ESP_LOGE(TAG, "No audio URL in API response for '%s'", song_name.c_str());
        cJSON_Delete(root);
        return false;
    }

    /* Build audio URL */
    std::string audio_path = j_audio->valuestring;
    if (audio_path.find("http://") == 0 || audio_path.find("https://") == 0) {
        current_music_url_ = audio_path;
    } else if (audio_path.find("?") != std::string::npos && audio_path.find("/mp3/") == std::string::npos) {
        size_t qpos = audio_path.find("?");
        current_music_url_ = BuildUrlWithParams(base_url,
                                                audio_path.substr(0, qpos),
                                                audio_path.substr(qpos + 1));
    } else {
        // audio_path": "/mp3/proxy/stream?url=https%3A%2F%2Fa128
        // fallback: strip /mp3/ prefix if present to support older API versions
        // ESP_LOGI(TAG, "Audio path before processing: '%s'", audio_path.c_str());
        if (audio_path.find("/mp3/") != std::string::npos) {
            ESP_LOGI(TAG, "Stripping '/mp3/' prefix from audio path for compatibility");
            audio_path = audio_path.substr(audio_path.find("/mp3/") + 4);
        }
        // ESP_LOGI(TAG, "Final audio path: '%s'", audio_path.c_str());
        current_music_url_ = base_url + audio_path;
    }

    song_name_displayed_ = false;
    full_info_displayed_ = false;
    current_lyric_url_.clear();

    /* Start streaming (lyrics disabled for online music to save sockets/memory) */
    bool stream_ok = StartStreaming(current_music_url_);

    cJSON_Delete(root);
    return stream_ok;
}

std::string Esp32Music::GetDownloadResult()
{
    return last_downloaded_data_;
}

/* ================================================================== */
/*  Music interface: Streaming                                        */
/* ================================================================== */

bool Esp32Music::StartStreaming(const std::string& music_url)
{
    ESP_LOGI(TAG, "StartStreaming: %s", music_url.c_str());
    return StartStream(music_url, AudioDecoderType::MP3);
}

bool Esp32Music::PlayDirectUrl(const std::string& audio_url, const std::string& title, const std::string& artist,
                               int duration_sec, const std::string& thumbnail)
{
    if (audio_url.empty()) return false;

    if (IsPlaying() || IsDownloading()) {
        StopStreaming();
        for (int i = 0; i < 40 && (IsPlaying() || IsDownloading()); ++i) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    std::string base_url = GetCheckMusicServerUrl();
    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        if (audio_url.find("http://") == 0 || audio_url.find("https://") == 0) {
            current_music_url_ = audio_url;
        } else {
            current_music_url_ = base_url + (audio_url[0] == '/' ? "" : "/") + audio_url;
        }

        title_name_ = title;
        artist_name_ = artist;
        current_song_name_ = title;
        thumbnail_url_ = thumbnail;
        ++track_revision_;
    }
    duration_ms_ = duration_sec > 0 ? static_cast<int64_t>(duration_sec) * 1000 : 0;
    bitrate_kbps_ = 0;
    song_name_displayed_ = false;
    full_info_displayed_ = false;
    current_lyric_url_.clear();

    ESP_LOGI(TAG, "PlayDirectUrl: %s - %s -> %s", title_name_.c_str(), artist_name_.c_str(), current_music_url_.c_str());
    explicit_stop_ = false;
    return StartStreaming(current_music_url_);
}

static std::string HttpGetShortJson(const std::string& url, int timeout_ms = 6000)
{
    std::string resp;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = timeout_ms;
    cfg.user_agent = "ESP32-Music-Player/1.0";
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 512;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return resp;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err == ESP_OK) {
        int hdr_len = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            char buf[1024];
            int rlen = 0;
            while ((rlen = esp_http_client_read(client, buf, sizeof(buf))) > 0) {
                if (resp.size() + rlen > 32768) break;
                resp.append(buf, rlen);
            }
        }
        ESP_LOGI(TAG, "HttpGetShortJson(%s): status=%d hdr=%d len=%zu",
                 url.c_str(), status, hdr_len, resp.size());
    } else {
        ESP_LOGW(TAG, "HttpGetShortJson(%s) open failed: %s",
                 url.c_str(), esp_err_to_name(err));
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return resp;
}

std::vector<Esp32Music::WebPlaylist> Esp32Music::FetchWebPlaylists()
{
    std::vector<WebPlaylist> out;
    std::string url = GetCheckMusicServerUrl() + "/api/playlists";
    std::string body = HttpGetShortJson(url, 8000);
    if (!body.empty()) {
        cJSON* root = cJSON_Parse(body.c_str());
        if (root) {
            cJSON* arr = cJSON_GetObjectItem(root, "playlists");
            if (cJSON_IsArray(arr)) {
                cJSON* item = nullptr;
                cJSON_ArrayForEach(item, arr) {
                    cJSON* j_id = cJSON_GetObjectItem(item, "id");
                    cJSON* j_ascii = cJSON_GetObjectItem(item, "ascii_name");
                    cJSON* j_name = cJSON_GetObjectItem(item, "name");
                    const char* disp = cJSON_IsString(j_ascii) ? j_ascii->valuestring
                                     : (cJSON_IsString(j_name) ? j_name->valuestring : nullptr);
                    if (cJSON_IsString(j_id) && disp) {
                        out.push_back({ j_id->valuestring, disp });
                    }
                }
            }
            cJSON_Delete(root);
        }
    }
    if (out.empty()) {
        out = {
            {"kids_en", "English Kids"},
            {"kids_vi", "Thieu Nhi Viet"},
            {"story", "Co Tich Be"},
            {"whitenoise", "White Noise"},
            {"audiobook", "Sach Noi"},
            {"hot", "Nhac Tre Hot"},
            {"classic9x", "Bat Hu 9x - 10x"},
            {"cpop", "Nhac Hoa"},
            {"intl", "Quoc Te Bat Hu"},
        };
    }
    return out;
}

bool Esp32Music::PlayWebCategory(const std::string& cat_id)
{
    if (cat_id.empty()) return false;
    std::string url = GetCheckMusicServerUrl() + "/api/discover?cat=" + UrlEncode(cat_id);
    std::string body = HttpGetShortJson(url, 15000);
    if (body.empty()) {
        ESP_LOGW(TAG, "PlayWebCategory('%s'): empty response", cat_id.c_str());
        return false;
    }

    std::vector<WebTrack> list;
    cJSON* root = cJSON_Parse(body.c_str());
    if (root) {
        cJSON* arr = cJSON_GetObjectItem(root, "tracks");
        if (cJSON_IsArray(arr)) {
            cJSON* item = nullptr;
            cJSON_ArrayForEach(item, arr) {
                cJSON* j_audio = cJSON_GetObjectItem(item, "audio_url");
                if (!cJSON_IsString(j_audio) || !j_audio->valuestring[0]) continue;
                WebTrack t;
                t.audio_url = j_audio->valuestring;
                cJSON* j_title = cJSON_GetObjectItem(item, "title");
                cJSON* j_artist = cJSON_GetObjectItem(item, "artist");
                cJSON* j_thumb = cJSON_GetObjectItem(item, "thumbnail");
                cJSON* j_dur = cJSON_GetObjectItem(item, "duration");
                t.title = cJSON_IsString(j_title) ? j_title->valuestring : cat_id;
                t.artist = cJSON_IsString(j_artist) ? j_artist->valuestring : "Globy Music";
                t.thumbnail = cJSON_IsString(j_thumb) ? j_thumb->valuestring : "";
                t.duration_sec = cJSON_IsNumber(j_dur) ? j_dur->valueint : 0;
                list.push_back(std::move(t));
            }
        }
        cJSON_Delete(root);
    }

    if (list.empty()) {
        ESP_LOGW(TAG, "PlayWebCategory('%s'): no tracks parsed", cat_id.c_str());
        return false;
    }

    playlist_tracks_ = std::move(list);
    playlist_index_ = 0;
    const auto& first = playlist_tracks_[0];
    ESP_LOGI(TAG, "PlayWebCategory('%s'): loaded %zu tracks, playing #0 '%s'",
             cat_id.c_str(), playlist_tracks_.size(), first.title.c_str());
    return PlayDirectUrl(first.audio_url, first.title, first.artist, first.duration_sec, first.thumbnail);
}

bool Esp32Music::NextTrack()
{
    if (playlist_tracks_.empty()) return false;
    playlist_index_ = (playlist_index_ + 1) % static_cast<int>(playlist_tracks_.size());
    const auto& t = playlist_tracks_[playlist_index_];
    ESP_LOGI(TAG, "Online NextTrack -> #%d/%zu: %s",
             playlist_index_ + 1, playlist_tracks_.size(), t.title.c_str());
    return PlayDirectUrl(t.audio_url, t.title, t.artist, t.duration_sec, t.thumbnail);
}

bool Esp32Music::PrevTrack()
{
    if (playlist_tracks_.empty()) return false;
    const int n = static_cast<int>(playlist_tracks_.size());
    playlist_index_ = (playlist_index_ - 1 + n) % n;
    const auto& t = playlist_tracks_[playlist_index_];
    ESP_LOGI(TAG, "Online PrevTrack -> #%d/%zu: %s",
             playlist_index_ + 1, playlist_tracks_.size(), t.title.c_str());
    return PlayDirectUrl(t.audio_url, t.title, t.artist, t.duration_sec, t.thumbnail);
}

void Esp32Music::StartCastPoller()
{
    if (cast_poller_running_.load() || cast_task_handle_ != nullptr) return;
    cast_poller_running_ = true;
    BaseType_t ret = xTaskCreatePinnedToCore(
        CastPollTaskEntry, "cast_poll",
        4096, this, 2, &cast_task_handle_, 0);
    if (ret != pdPASS) {
        ESP_LOGW(TAG, "Failed to start cast poller task");
        cast_poller_running_ = false;
        cast_task_handle_ = nullptr;
    } else {
        ESP_LOGI(TAG, "Web Cast poller started");
    }
}

void Esp32Music::StopCastPoller()
{
    cast_poller_running_ = false;
    if (cast_task_handle_) {
        xTaskNotifyGive(cast_task_handle_);
    }
    for (int i = 0; i < 40 && cast_task_handle_ != nullptr; ++i) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void Esp32Music::CastPollTaskEntry(void* param)
{
    auto* self = static_cast<Esp32Music*>(param);
    self->CastPollLoop();
    self->cast_task_handle_ = nullptr;
    vTaskDelete(nullptr);
}

void Esp32Music::CastPollLoop()
{
    std::string base_url = GetCheckMusicServerUrl();
    std::string mac = GetDeviceMac();
    std::string board_name = host_ ? host_->GetBoardType() : "";
    if (board_name.empty()) board_name = "Globy-ESP32";

    while (cast_poller_running_.load()) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(4000));
        if (!cast_poller_running_.load()) break;

        if (!host_ || !host_->IsDeviceIdle()) continue;

        std::string ip = host_->GetWifiIp();
        if (ip.empty()) continue;
        std::string ssid = host_->GetWifiSsid();

        bool busy_playing = IsPlaying() || IsDownloading();
        std::string url = base_url + "/api/device/poll?mac=" + UrlEncode(mac) +
                          "&name=" + UrlEncode(board_name) +
                          "&ip=" + UrlEncode(ip) +
                          "&ssid=" + UrlEncode(ssid) +
                          "&playing=" + (busy_playing ? "1" : "0") +
                          "&paused=" + (IsPaused() ? "1" : "0") +
                          "&song=" + UrlEncode(busy_playing ? GetTitle() : "");

        std::string resp;
        esp_http_client_config_t cfg = {};
        cfg.url = url.c_str();
        cfg.method = HTTP_METHOD_GET;
        cfg.timeout_ms = 3000;
        cfg.user_agent = "ESP32-Music-Player/1.0";
        cfg.buffer_size = 1024;
        cfg.buffer_size_tx = 512;

        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        if (!client) continue;

        esp_err_t err = esp_http_client_open(client, 0);
        if (err == ESP_OK) {
            esp_http_client_fetch_headers(client);
            int status = esp_http_client_get_status_code(client);
            if (status == 200) {
                char buf[512];
                int rlen = 0;
                while ((rlen = esp_http_client_read(client, buf, sizeof(buf))) > 0) {
                    if (resp.size() + rlen > 4096) break;
                    resp.append(buf, rlen);
                }
            }
        }
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        if (resp.empty()) continue;

        cJSON* root = cJSON_Parse(resp.c_str());
        if (!root) continue;

        cJSON* cmd = cJSON_GetObjectItem(root, "command");
        if (cJSON_IsObject(cmd)) {
            cJSON* j_act = cJSON_GetObjectItem(cmd, "action");
            std::string action = cJSON_IsString(j_act) ? j_act->valuestring : "";

            if (action == "play") {
                cJSON* j_url = cJSON_GetObjectItem(cmd, "audio_url");
                cJSON* j_title = cJSON_GetObjectItem(cmd, "title");
                cJSON* j_artist = cJSON_GetObjectItem(cmd, "artist");
                cJSON* j_dur = cJSON_GetObjectItem(cmd, "duration");
                cJSON* j_thumb = cJSON_GetObjectItem(cmd, "thumbnail");
                std::string audio_url = cJSON_IsString(j_url) ? j_url->valuestring : "";
                std::string title = cJSON_IsString(j_title) ? j_title->valuestring : "";
                std::string artist = cJSON_IsString(j_artist) ? j_artist->valuestring : "";
                std::string thumb = cJSON_IsString(j_thumb) ? j_thumb->valuestring : "";
                int dur = cJSON_IsNumber(j_dur) ? j_dur->valueint : 0;

                if (!audio_url.empty()) {
                    ESP_LOGI(TAG, "Cast received: play '%s' (%s)", title.c_str(), audio_url.c_str());
                    if (host_) {
                        host_->Schedule([this, title, artist, audio_url, dur, thumb]() {
                            if (host_) {
                                host_->CastOnlineMusic(title, artist, audio_url, dur, thumb);
                            }
                        });
                    }
                }
            } else if (action == "stop") {
                ESP_LOGI(TAG, "Cast received: stop");
                if (host_) {
                    host_->Schedule([this]() {
                        if (host_) {
                            host_->StopAllExternalMedia();
                        }
                    });
                }
            } else if (action == "pause") {
                if (host_) {
                    host_->Schedule([this]() { PauseStream(); });
                }
            } else if (action == "resume") {
                if (host_) {
                    host_->Schedule([this]() { ResumeStream(); });
                }
            }
        }
        cJSON_Delete(root);
    }
}

bool Esp32Music::StopStreaming()
{
    explicit_stop_ = true;
    if (!IsPlaying() && !IsDownloading()) {
        return true;
    }
    
    ESP_LOGI(TAG, "StopStreaming");
    lyric_mgr_.Stop();
    bool ok = StopStream();

    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        title_name_.clear();
        artist_name_.clear();
        current_song_name_.clear();
        std::string().swap(last_downloaded_data_);
        std::string().swap(thumbnail_url_);
        std::string().swap(current_music_url_);
    }
    return ok;
}

/* ================================================================== */
/*  AudioStreamPlayer hooks                                           */
/* ================================================================== */

void Esp32Music::OnPrepareHttp(void* http_ptr)
{
    AddAuthHeaders(http_ptr);

    auto* http = static_cast<Http*>(http_ptr);
    if (http) {
        http->SetHeader("Connection", "keep-alive");
        http->SetHeader("Cache-Control", "no-cache");
    }
}

void Esp32Music::OnStreamInfoReady(int sample_rate, int bits_per_sample, int channels,
                                  int bitrate, int frame_size)
{
    if (full_info_displayed_) return;

    bitrate_kbps_ = bitrate;

    /* Estimate duration from Content-Length + bitrate if not set by API */
    if (duration_ms_ <= 0 && bitrate_kbps_ > 0) {
        size_t content_len = GetContentLength();
        if (content_len > 0) {
            duration_ms_ = static_cast<int64_t>(content_len) * 8 / bitrate_kbps_;
            ESP_LOGI(TAG, "Estimated duration from Content-Length: %lld ms "
                     "(content=%zu bytes, bitrate=%d kbps)",
                     duration_ms_, content_len, bitrate_kbps_);
        }
    }

    ESP_LOGI(TAG, "Stream info: %d Hz, %d bit, %d ch, %d kbps, %d frame size", sample_rate, bits_per_sample, channels, bitrate, frame_size);
    full_info_displayed_ = true;
}

void Esp32Music::OnPcmFrame(int64_t play_time_ms, int sample_rate, int channels)
{
    (void)play_time_ms;
    (void)sample_rate;
    (void)channels;
    /* Lyrics disabled for online music */
}

bool Esp32Music::OnPlaybackFinishedAndContinue()
{
    ESP_LOGI(TAG, "Playback finished callback");
    if (!explicit_stop_.load() && playlist_tracks_.size() > 1 && host_) {
        host_->Schedule([this]() {
            if (host_) {
                host_->OnlineMusicNextTrack();
            }
        });
    }
    return false;
}

void Esp32Music::OnDisplayReady()
{
    /* Display is now handled externally via Application callbacks */
    ESP_LOGD(TAG, "Display ready callback");
}

/* ================================================================== */
/*  Settings                                                          */
/* ================================================================== */

std::string Esp32Music::GetCheckMusicServerUrl()
{
    std::string url = host_ ? host_->GetSettingsString("wifi", "music_url", "") : "";
    if (url.empty()) {
        url = DEFAULT_MUSIC_URL;
    }
    return url;
}

/* ================================================================== */
/*  Metadata getters                                                  */
/* ================================================================== */

std::string Esp32Music::GetTitle() const
{
    std::lock_guard<std::mutex> lock(meta_mutex_);
    if (!title_name_.empty()) return title_name_;
    return current_song_name_;
}

std::string Esp32Music::GetArtist() const
{
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return artist_name_;
}
