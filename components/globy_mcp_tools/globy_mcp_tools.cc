#include "globy_mcp_tools.h"
#include "globy_host_if.h"
#include "globy_bridge.h"
#include "esp32_music.h"
#include "esp32_radio.h"
#include "esp32_sd_music.h"
#include "general_timer.h"
#include "qrcode_display.h"

#include <cJSON.h>
#include <esp_log.h>
#include <esp_random.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>

static const char* TAG = "GlobyMcpTools";

namespace globy {
namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool ContainsAny(const std::string& haystack, const std::initializer_list<const char*>& needles) {
    for (const auto* n : needles) {
        if (haystack.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsGenericSongRequest(const std::string& song_name) {
    auto s = ToLowerAscii(song_name);
    if (s.empty()) return true;
    return ContainsAny(s, {
        "a song", "song", "music", "something",
        "can you play a song", "can you sing a song",
        "play me a song", "play some music",
        "phat nhac", "phat bai", "mo nhac", "hat mot bai"
    });
}

std::string PickOnlineMusicSeed() {
    static constexpr std::array<const char*, 8> kSeeds = {
        "top hits", "viral vietnam songs", "nhac tre", "acoustic chill",
        "pop ballad", "kids songs", "lofi chill", "us uk chart"
    };
    return kSeeds[esp_random() % kSeeds.size()];
}

bool IsGenericRadioRequest(const std::string& station_name) {
    auto s = ToLowerAscii(station_name);
    if (s.empty()) return true;
    return ContainsAny(s, {
        "radio", "station", "fm", "am",
        "play radio", "open radio", "listen radio",
        "nghe dai", "mo radio", "bat radio"
    });
}

std::string JsonToString(cJSON* root) {
    char* s = cJSON_PrintUnformatted(root);
    std::string out = s ? s : "{}";
    if (s) cJSON_free(s);
    cJSON_Delete(root);
    return out;
}

bool TryPlayOfflineFromSd(Esp32SdMusic* sd_music, const std::string& query, std::string& out_msg) {
    if (!sd_music) {
        out_msg = "SD card music player is unavailable";
        return false;
    }
    if (sd_music->GetTotalTracks() == 0) {
        sd_music->LoadPlaylist();
    }
    int total = sd_music->GetTotalTracks();
    if (total <= 0) {
        out_msg = "No MP3 files found on SD card";
        return false;
    }
    if (!query.empty()) {
        auto matches = sd_music->SearchTracks(query);
        if (!matches.empty()) {
            if (sd_music->Play(matches[0].path)) {
                out_msg = "Playing from SD card: " + matches[0].name;
                return true;
            }
        }
    }
    int idx = static_cast<int>(esp_random() % total);
    auto info = sd_music->GetTrackInfo(idx);
    if (sd_music->SetTrack(idx)) {
        out_msg = "Playing from SD card: " + info.name;
        return true;
    }
    out_msg = "Failed to start SD card playback";
    return false;
}

bool TryFindAndPlayFromSd(Esp32SdMusic* sd_music, const std::string& song,
                          const std::string& artist, std::string& out_track) {
    if (!sd_music) return false;
    if (sd_music->GetTotalTracks() == 0) {
        sd_music->LoadPlaylist();
    }
    if (sd_music->GetTotalTracks() <= 0) return false;
    std::string q = artist.empty() ? song : (song + " " + artist);
    auto matches = sd_music->SearchTracks(q);
    if (matches.empty() && !artist.empty()) {
        matches = sd_music->SearchTracks(song);
    }
    if (matches.empty()) return false;
    out_track = matches[0].name;
    return sd_music->Play(matches[0].path);
}

} // namespace

void GlobyMcpTools::RegisterAll(IGlobyHost* host) {
    if (!host) return;
    RegisterIp2QrCodeTool(host);
    RegisterAlarmTools(host);
    RegisterMusicTools(host);
    RegisterRadioTools(host);
    RegisterSdMusicTools(host);
    ESP_LOGI(TAG, "Registered all GLOBY MCP tools");
}

void GlobyMcpTools::RegisterIp2QrCodeTool(IGlobyHost* host) {
    host->RegisterMcpTool(
        "self.network.ip2qrcode",
        "Print the QR code of the IP address connected to WiFi network. Returns IP, SSID, and displays QR code.",
        {},
        [host](const GlobyMcpArgs&) -> std::string {
            cJSON* json = cJSON_CreateObject();
            std::string ip = host->GetWifiIp();
            bool connected = !ip.empty();
            cJSON_AddBoolToObject(json, "connected", connected);
            if (connected) {
                cJSON_AddStringToObject(json, "ip_address", ip.c_str());
                cJSON_AddStringToObject(json, "ssid", host->GetWifiSsid().c_str());
                cJSON_AddStringToObject(json, "mac_address", host->GetDeviceMac().c_str());
                cJSON_AddStringToObject(json, "status", "connected");
                std::string qr_url = "http://" + ip;
                bool ok = qrcode::QRCodeDisplay::GetInstance().Show(qr_url, ip);
                cJSON_AddBoolToObject(json, "qrcode_displayed", ok);
            } else {
                cJSON_AddStringToObject(json, "status", "disconnected");
                cJSON_AddStringToObject(json, "message", "Device is not connected to WiFi");
            }
            return JsonToString(json);
        });
}

void GlobyMcpTools::RegisterAlarmTools(IGlobyHost* host) {
#if CONFIG_USE_ALARM
    host->RegisterMcpTool(
        "self.get_device_time",
        "Get current device local time for alarm scheduling.",
        {},
        [](const GlobyMcpArgs&) -> std::string {
            time_t now = time(nullptr);
            struct tm tm_buf{};
            localtime_r(&now, &tm_buf);
            cJSON* root = cJSON_CreateObject();
            cJSON_AddNumberToObject(root, "year", tm_buf.tm_year + 1900);
            cJSON_AddNumberToObject(root, "month", tm_buf.tm_mon + 1);
            cJSON_AddNumberToObject(root, "day", tm_buf.tm_mday);
            cJSON_AddNumberToObject(root, "hour", tm_buf.tm_hour);
            cJSON_AddNumberToObject(root, "minute", tm_buf.tm_min);
            cJSON_AddNumberToObject(root, "second", tm_buf.tm_sec);
            cJSON_AddNumberToObject(root, "weekday", tm_buf.tm_wday);
            cJSON_AddNumberToObject(root, "timestamp", static_cast<double>(now));
            return JsonToString(root);
        });

    host->RegisterMcpTool(
        "self.alarm_clock",
        "Create a new alarm at absolute local datetime. Use when user asks to set/add/create an alarm.",
        {
            {"year", GlobyMcpParam::Type::Integer, true, 1700, 2050, true, "", 2026, false},
            {"month", GlobyMcpParam::Type::Integer, true, 1, 12, true, "", 1, false},
            {"day", GlobyMcpParam::Type::Integer, true, 1, 31, true, "", 1, false},
            {"hour", GlobyMcpParam::Type::Integer, true, 0, 23, true, "", 0, false},
            {"minute", GlobyMcpParam::Type::Integer, true, 0, 59, true, "", 0, false},
            {"second", GlobyMcpParam::Type::Integer, true, 0, 59, true, "", 0, false},
            {"message", GlobyMcpParam::Type::String, false, 0, 0, false, "Alarm", 0, false},
        },
        [](const GlobyMcpArgs& args) -> std::string {
            auto* timer = GlobyBridge::GetInstance().GetGeneralTimer();
            if (!timer) return "{\"success\": false, \"message\": \"alarm clock is not available\"}";
            struct tm tm_time{};
            tm_time.tm_year = args.GetInt("year", 2026) - 1900;
            tm_time.tm_mon = args.GetInt("month", 1) - 1;
            tm_time.tm_mday = args.GetInt("day", 1);
            tm_time.tm_hour = args.GetInt("hour", 0);
            tm_time.tm_min = args.GetInt("minute", 0);
            tm_time.tm_sec = args.GetInt("second", 0);
            tm_time.tm_isdst = -1;
            time_t trigger_time = mktime(&tm_time);
            if (trigger_time == static_cast<time_t>(-1)) {
                return "{\"success\": false, \"message\": \"invalid alarm time\"}";
            }
            std::string msg = args.GetString("message", "Alarm");
            if (msg.empty()) msg = "Alarm";
            char* msg_buf = static_cast<char*>(std::malloc(msg.size() + 1));
            if (!msg_buf) return "{\"success\": false, \"message\": \"out of memory\"}";
            std::memcpy(msg_buf, msg.c_str(), msg.size() + 1);
            timer->TimerAddTimerEventAbsolute(trigger_time, E_PET_TIMER_FUNCTION, 1, msg_buf, false);
            return "{\"success\": true, \"message\": \"Alarm set\"}";
        });

    host->RegisterMcpTool(
        "self.alarm_clock.list",
        "List upcoming scheduled alarms.",
        {},
        [](const GlobyMcpArgs&) -> std::string {
            auto* timer = GlobyBridge::GetInstance().GetGeneralTimer();
            if (!timer) return "{\"success\": false, \"alarms\": []}";
            std::vector<alarm_snapshot_t> list;
            timer->ListUpcomingAlarms(list, 64, false);
            cJSON* root = cJSON_CreateObject();
            cJSON_AddBoolToObject(root, "success", true);
            cJSON* arr = cJSON_AddArrayToObject(root, "alarms");
            for (const auto& a : list) {
                struct tm tm_info{};
                localtime_r(&a.trigger_time, &tm_info);
                char buf[32] = {0};
                strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_info);
                cJSON* obj = cJSON_CreateObject();
                cJSON_AddNumberToObject(obj, "index", a.index);
                cJSON_AddStringToObject(obj, "time", buf);
                cJSON_AddStringToObject(obj, "message", a.message.c_str());
                cJSON_AddItemToArray(arr, obj);
            }
            return JsonToString(root);
        });

    host->RegisterMcpTool(
        "self.alarm_clock.delete",
        "Delete an alarm by its index from self.alarm_clock.list.",
        {{"index", GlobyMcpParam::Type::Integer, true, 0, 999, true, "", 0, false}},
        [](const GlobyMcpArgs& args) -> std::string {
            auto* timer = GlobyBridge::GetInstance().GetGeneralTimer();
            if (!timer) return "{\"success\": false}";
            bool ok = timer->DeleteAlarmByIndex(args.GetInt("index", 0));
            return ok ? "{\"success\": true}" : "{\"success\": false}";
        });
#endif
}

void GlobyMcpTools::RegisterMusicTools(IGlobyHost* host) {
    auto* music = GlobyBridge::GetInstance().GetMusic();
    if (!music) return;

    host->RegisterMcpTool(
        "self.music.play_song",
        "Play a specified song (SD Card FIRST -> Online Music Fallback). Default music playback tool.",
        {
            {"song_name", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false},
            {"artist_name", GlobyMcpParam::Type::String, false, 0, 0, false, "", 0, false},
        },
        [host, music](const GlobyMcpArgs& args) -> std::string {
            std::string song = args.GetString("song_name");
            std::string artist = args.GetString("artist_name");
            auto* sd = GlobyBridge::GetInstance().GetSdMusic();
            bool wifi_ok = !host->GetWifiIp().empty();
            const bool generic = IsGenericSongRequest(song) && artist.empty();

            if (generic) {
                std::string sd_msg;
                if (TryPlayOfflineFromSd(sd, "", sd_msg)) {
                    return "{\"success\": true, \"source\": \"sd_card\", \"message\": \"" + sd_msg + "\"}";
                }
            } else {
                std::string matched;
                if (TryFindAndPlayFromSd(sd, song, artist, matched)) {
                    return "{\"success\": true, \"source\": \"sd_card\", \"track\": \"" + matched + "\"}";
                }
            }

            if (!wifi_ok) {
                std::string offline_msg;
                bool ok = TryPlayOfflineFromSd(sd, song, offline_msg);
                return std::string("{\"success\": ") + (ok ? "true" : "false") + ", \"offline\": true, \"message\": \"" + offline_msg + "\"}";
            }

            std::string q_song = generic ? PickOnlineMusicSeed() : song;
            std::string q_artist = generic ? "" : artist;
            GlobyBridge::GetInstance().StopAllMedia();
            host->EnsureIdleForMedia();
            if (!music->Download(q_song, q_artist)) {
                std::string offline_msg;
                if (TryPlayOfflineFromSd(sd, q_song, offline_msg)) {
                    return "{\"success\": true, \"source\": \"sd_card\", \"message\": \"" + offline_msg + "\"}";
                }
                return "{\"success\": false, \"message\": \"Failed to get music resource\"}";
            }
            return "{\"success\": true, \"source\": \"online\", \"message\": \"Music started playing\"}";
        });

    host->RegisterMcpTool(
        "self.music.set_display_mode",
        "Set music playback display mode ('spectrum' or 'lyrics').",
        {{"mode", GlobyMcpParam::Type::String, true, 0, 0, false, "spectrum", 0, false}},
        [music](const GlobyMcpArgs& args) -> std::string {
            std::string mode = ToLowerAscii(args.GetString("mode"));
            if (mode == "spectrum") {
                music->SetDisplayMode(Esp32Music::DISPLAY_MODE_SPECTRUM);
                return "{\"success\": true, \"message\": \"Switched to spectrum\"}";
            } else if (mode == "lyrics") {
                music->SetDisplayMode(Esp32Music::DISPLAY_MODE_LYRICS);
                return "{\"success\": true, \"message\": \"Switched to lyrics\"}";
            }
            return "{\"success\": false, \"message\": \"Invalid mode\"}";
        });
}

void GlobyMcpTools::RegisterRadioTools(IGlobyHost* host) {
    auto* radio = GlobyBridge::GetInstance().GetRadio();
    if (!radio) return;

    host->RegisterMcpTool(
        "self.radio.play_station",
        "Play a radio station by name (e.g. VOV1, VOV2, VOV3, VOV5, VOH FM, VOH AM, BBC, NPR, NHK).",
        {{"station_name", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false}},
        [host, radio](const GlobyMcpArgs& args) -> std::string {
            std::string name = args.GetString("station_name");
            if (IsGenericRadioRequest(name)) {
                auto list = radio->GetStationList();
                cJSON* root = cJSON_CreateObject();
                cJSON_AddBoolToObject(root, "success", true);
                cJSON* arr = cJSON_AddArrayToObject(root, "suggested_stations");
                for (size_t i = 0; i < std::min<size_t>(5, list.size()); ++i) {
                    cJSON_AddItemToArray(arr, cJSON_CreateString(list[i].c_str()));
                }
                return JsonToString(root);
            }
            if (host->GetWifiIp().empty()) {
                std::string offline_msg;
                bool ok = TryPlayOfflineFromSd(GlobyBridge::GetInstance().GetSdMusic(), "", offline_msg);
                return std::string("{\"success\": ") + (ok ? "true" : "false") + ", \"offline\": true, \"message\": \"" + offline_msg + "\"}";
            }
            GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::Radio);
            host->EnsureIdleForMedia();
            bool ok = radio->PlayStation(name);
            return ok ? ("{\"success\": true, \"message\": \"Playing " + name + "\"}")
                      : ("{\"success\": false, \"message\": \"Station not found: " + name + "\"}");
        });

    host->RegisterMcpTool(
        "self.radio.get_stations",
        "Get the list of available radio stations.",
        {},
        [radio](const GlobyMcpArgs&) -> std::string {
            auto stations = radio->GetStationList();
            cJSON* root = cJSON_CreateObject();
            cJSON_AddBoolToObject(root, "success", true);
            cJSON* arr = cJSON_AddArrayToObject(root, "stations");
            for (const auto& s : stations) {
                cJSON_AddItemToArray(arr, cJSON_CreateString(s.c_str()));
            }
            return JsonToString(root);
        });
}

void GlobyMcpTools::RegisterSdMusicTools(IGlobyHost* host) {
#ifdef CONFIG_SD_CARD_ENABLE
    auto* sd = GlobyBridge::GetInstance().GetSdMusic();
    if (!sd) return;

    host->RegisterMcpTool(
        "self.sdmusic.playback",
        "Control SD card music playback (action = play | pause | stop | next | prev).",
        {{"action", GlobyMcpParam::Type::String, true, 0, 0, false, "play", 0, false}},
        [sd](const GlobyMcpArgs& args) -> std::string {
            std::string act = args.GetString("action");
            if (act == "play") {
                if (sd->GetTotalTracks() == 0 && !sd->LoadPlaylist()) {
                    return "{\"success\": false, \"message\": \"No MP3 files found on SD card\"}";
                }
                return sd->Play() ? "{\"success\": true}" : "{\"success\": false}";
            }
            if (act == "pause") { sd->Pause(); return "{\"success\": true}"; }
            if (act == "stop") { sd->Stop(); return "{\"success\": true}"; }
            if (act == "next") { return sd->Next() ? "{\"success\": true}" : "{\"success\": false}"; }
            if (act == "prev") { return sd->Prev() ? "{\"success\": true}" : "{\"success\": false}"; }
            return "{\"success\": false, \"message\": \"Unknown action\"}";
        });

    host->RegisterMcpTool(
        "self.sdmusic.mode",
        "Control SD music shuffle/repeat mode (action = shuffle | repeat).",
        {
            {"action", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false},
            {"enabled", GlobyMcpParam::Type::Boolean, false, 0, 0, false, "", 0, false},
            {"mode", GlobyMcpParam::Type::String, false, 0, 0, false, "all", 0, false},
        },
        [sd](const GlobyMcpArgs& args) -> std::string {
            std::string act = args.GetString("action");
            if (act == "shuffle") {
                bool en = args.GetBool("enabled", false);
                sd->SetShuffleMode(en);
                if (en && sd->GetTotalTracks() > 0) {
                    sd->SetTrack(static_cast<int>(esp_random() % sd->GetTotalTracks()));
                }
                return "{\"success\": true}";
            }
            if (act == "repeat") {
                std::string m = args.GetString("mode");
                if (m == "none") sd->SetRepeatMode(Esp32SdMusic::RepeatMode::None);
                else if (m == "one") sd->SetRepeatMode(Esp32SdMusic::RepeatMode::RepeatOne);
                else sd->SetRepeatMode(Esp32SdMusic::RepeatMode::RepeatAll);
                return "{\"success\": true}";
            }
            return "{\"success\": false}";
        });

    host->RegisterMcpTool(
        "self.sdmusic.track",
        "SD music track operations (action = set | info | list | current).",
        {
            {"action", GlobyMcpParam::Type::String, true, 0, 0, false, "current", 0, false},
            {"index", GlobyMcpParam::Type::Integer, false, 0, 9999, true, "", 0, false},
        },
        [sd](const GlobyMcpArgs& args) -> std::string {
            std::string act = args.GetString("action");
            if (sd->GetTotalTracks() == 0) sd->LoadPlaylist();
            if (act == "set") return sd->SetTrack(args.GetInt("index", 0)) ? "{\"success\": true}" : "{\"success\": false}";
            if (act == "list") return "{\"count\": " + std::to_string(sd->GetTotalTracks()) + "}";
            if (act == "current") {
                int idx = sd->GetCurrentIndex();
                return idx >= 0 ? sd->GetTrackInfo(idx).name : "";
            }
            if (act == "info") {
                auto info = sd->GetTrackInfo(args.GetInt("index", 0));
                cJSON* root = cJSON_CreateObject();
                cJSON_AddStringToObject(root, "name", info.name.c_str());
                cJSON_AddStringToObject(root, "title", info.title.c_str());
                cJSON_AddStringToObject(root, "artist", info.artist.c_str());
                cJSON_AddNumberToObject(root, "duration_ms", info.duration_ms);
                return JsonToString(root);
            }
            return "{\"success\": false}";
        });

    host->RegisterMcpTool(
        "self.sdmusic.directory",
        "List or select SD music directory (action = list | play).",
        {
            {"action", GlobyMcpParam::Type::String, true, 0, 0, false, "list", 0, false},
            {"directory", GlobyMcpParam::Type::String, false, 0, 0, false, "", 0, false},
        },
        [sd](const GlobyMcpArgs& args) -> std::string {
            std::string act = args.GetString("action");
            if (act == "list") {
                auto dirs = sd->GetDirectories();
                cJSON* root = cJSON_CreateObject();
                cJSON* arr = cJSON_AddArrayToObject(root, "directories");
                for (const auto& d : dirs) cJSON_AddItemToArray(arr, cJSON_CreateString(d.c_str()));
                return JsonToString(root);
            }
            if (act == "play") {
                bool ok = sd->SetDirectory(args.GetString("directory")) && sd->Play();
                return ok ? "{\"success\": true}" : "{\"success\": false}";
            }
            return "{\"success\": false}";
        });

    host->RegisterMcpTool(
        "self.sdmusic.search",
        "Search and optionally play tracks on SD card.",
        {
            {"query", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false},
            {"play", GlobyMcpParam::Type::Boolean, false, 0, 0, false, "", 0, true},
        },
        [sd](const GlobyMcpArgs& args) -> std::string {
            if (sd->GetTotalTracks() == 0) sd->LoadPlaylist();
            auto matches = sd->SearchTracks(args.GetString("query"));
            if (matches.empty()) return "{\"success\": false, \"matches\": []}";
            if (args.GetBool("play", true)) {
                sd->Play(matches[0].path);
            }
            cJSON* root = cJSON_CreateObject();
            cJSON_AddBoolToObject(root, "success", true);
            cJSON_AddNumberToObject(root, "count", static_cast<double>(matches.size()));
            return JsonToString(root);
        });

    host->RegisterMcpTool(
        "self.sdmusic.reload",
        "Reload SD card music playlist.",
        {},
        [sd](const GlobyMcpArgs&) -> std::string {
            return sd->LoadPlaylist() ? "{\"success\": true}" : "{\"success\": false}";
        });

    host->RegisterMcpTool(
        "self.sdmusic.progress",
        "Get current SD music playback progress.",
        {},
        [sd](const GlobyMcpArgs&) -> std::string {
            auto p = sd->GetProgress();
            cJSON* root = cJSON_CreateObject();
            cJSON_AddNumberToObject(root, "position_ms", p.position_ms);
            cJSON_AddNumberToObject(root, "duration_ms", p.duration_ms);
            return JsonToString(root);
        });
#endif
}

} // namespace globy
