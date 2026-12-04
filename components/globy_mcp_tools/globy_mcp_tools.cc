#include "globy_mcp_tools.h"
#include "globy_host_if.h"
#include "globy_bridge.h"
#include "esp32_music.h"
#include "esp32_radio.h"
#include "esp32_sd_music.h"
#include "general_timer.h"
#include "qrcode_display.h"
#include "globy_focus.h"
#include "globy_learn.h"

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
        "play me a song", "play some music", "play music",
        "phat nhac", "phát nhạc", "phat bai", "phát bài",
        "mo nhac", "mở nhạc", "bat nhac", "bật nhạc",
        "nghe nhac", "nghe nhạc", "choi nhac", "chơi nhạc",
        "hat mot bai", "hát một bài", "bai hat", "bài hát",
        "bat ky", "bất kỳ", "ngau nhien", "ngẫu nhiên"
    }) || s == "nhac" || s == "nhạc";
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
        "nghe dai", "nghe đài", "mo radio", "mở radio",
        "bat radio", "bật radio", "nghe radio",
        "dai phat thanh", "đài phát thanh"
    });
}

bool IsMusicMisroutedToRadio(const std::string& station_name) {
    auto s = ToLowerAscii(station_name);
    const bool has_music = ContainsAny(s, {"nhạc", "nhac", "music", "song", "bài hát", "bai hat", "ca khúc", "ca khuc"});
    const bool has_radio = ContainsAny(s, {"radio", "vov", "voh", "fm", "am", "đài", "dai", "bbc", "npr", "nhk", "abc", "soma"});
    return has_music && !has_radio;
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
    RegisterFocusTools(host);
    RegisterLearnTools(host);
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
        "self.alarm.manage",
        "Manage daily alarms and reminders (Wake Up, Go to School, Dinner, Homework, Bedtime). action: list, set, delete, or open.",
        {
            {"action", GlobyMcpParam::Type::String, true, 0, 0, false, "list", 0, false},
            {"hour", GlobyMcpParam::Type::Integer, false, 0, 23, true, "", 7, false},
            {"minute", GlobyMcpParam::Type::Integer, false, 0, 59, true, "", 0, false},
            {"label", GlobyMcpParam::Type::String, false, 0, 0, false, "Alarm", 0, false},
            {"daily", GlobyMcpParam::Type::Boolean, false, 0, 0, false, "", 0, true},
            {"index", GlobyMcpParam::Type::Integer, false, -1, 999, true, "", -1, false},
        },
        [host](const GlobyMcpArgs& args) -> std::string {
            std::string act = ToLowerAscii(args.GetString("action", "list"));
            if (act == "list") {
                return GlobyFocus::GetInstance().GetAlarmsJson();
            }
            if (act == "open") {
                host->Schedule([]() { GlobyFocus::GetInstance().OpenAlarmOverlay(); });
                return "{\"success\":true}";
            }
            if (act == "delete") {
                bool ok = GlobyFocus::GetInstance().DeleteAlarm(
                    args.GetString("label", ""), args.GetInt("index", -1));
                return ok ? "{\"success\":true}" : "{\"success\":false}";
            }
            if (act == "set") {
                bool ok = GlobyFocus::GetInstance().SetAlarm(
                    args.GetInt("hour", 7),
                    args.GetInt("minute", 0),
                    args.GetString("label", "Alarm"),
                    args.GetBool("daily", true));
                return ok ? "{\"success\":true}" : "{\"success\":false}";
            }
            return "{\"success\":false,\"error\":\"unknown_action\"}";
        });
#endif
}

void GlobyMcpTools::RegisterMusicTools(IGlobyHost* host) {
    auto* music = GlobyBridge::GetInstance().GetMusic();
    if (!music) return;

    host->RegisterMcpTool(
        "self.music.play_song",
        "Play music or a song (SD Card FIRST -> Online Music Fallback). ALWAYS use this tool for any music/song request "
        "(e.g. 'phat nhac', 'mo nhac', 'nghe nhac', 'bat nhac', 'play music', 'play a song'). Never use radio for music.",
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
                GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::SdMusic);
                if (TryPlayOfflineFromSd(sd, "", sd_msg)) {
                    host->EnsureIdleForMedia();
                    cJSON* r = cJSON_CreateObject();
                    cJSON_AddBoolToObject(r, "success", true);
                    cJSON_AddStringToObject(r, "source", "sd_card");
                    cJSON_AddStringToObject(r, "message", sd_msg.c_str());
                    return JsonToString(r);
                }
            } else {
                std::string matched;
                GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::SdMusic);
                if (TryFindAndPlayFromSd(sd, song, artist, matched)) {
                    host->EnsureIdleForMedia();
                    cJSON* r = cJSON_CreateObject();
                    cJSON_AddBoolToObject(r, "success", true);
                    cJSON_AddStringToObject(r, "source", "sd_card");
                    cJSON_AddStringToObject(r, "track", matched.c_str());
                    return JsonToString(r);
                }
            }

            if (!wifi_ok) {
                std::string offline_msg;
                bool ok = TryPlayOfflineFromSd(sd, song, offline_msg);
                if (ok) host->EnsureIdleForMedia();
                cJSON* r = cJSON_CreateObject();
                cJSON_AddBoolToObject(r, "success", ok);
                cJSON_AddBoolToObject(r, "offline", true);
                cJSON_AddStringToObject(r, "message", offline_msg.c_str());
                return JsonToString(r);
            }

            std::string q_song = generic ? PickOnlineMusicSeed() : song;
            std::string q_artist = generic ? "" : artist;
            GlobyBridge::GetInstance().StopAllMedia();
            host->EnsureIdleForMedia();
            if (!music->Download(q_song, q_artist)) {
                std::string offline_msg;
                if (TryPlayOfflineFromSd(sd, q_song, offline_msg)) {
                    host->EnsureIdleForMedia();
                    cJSON* r = cJSON_CreateObject();
                    cJSON_AddBoolToObject(r, "success", true);
                    cJSON_AddStringToObject(r, "source", "sd_card");
                    cJSON_AddStringToObject(r, "message", offline_msg.c_str());
                    return JsonToString(r);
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
        "Play a live RADIO broadcast station ONLY when the user explicitly asks for radio, FM, AM, VOV, VOH, BBC, NPR, NHK, or 'nghe dai'/'mo radio'. "
        "NEVER use this tool for music or song requests (use self.music.play_song instead).",
        {{"station_name", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false}},
        [host, radio](const GlobyMcpArgs& args) -> std::string {
            std::string name = args.GetString("station_name");
            if (IsMusicMisroutedToRadio(name)) {
                return "{\"success\": false, \"message\": \"Music requests must use self.music.play_song, not radio.\"}";
            }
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
                cJSON* r = cJSON_CreateObject();
                cJSON_AddBoolToObject(r, "success", ok);
                cJSON_AddBoolToObject(r, "offline", true);
                cJSON_AddStringToObject(r, "message", offline_msg.c_str());
                return JsonToString(r);
            }
            GlobyBridge::GetInstance().StopOtherMedia(GlobyBridge::MediaType::Radio);
            host->EnsureIdleForMedia();
            bool ok = radio->PlayStation(name);
            cJSON* r = cJSON_CreateObject();
            cJSON_AddBoolToObject(r, "success", ok);
            std::string msg = ok ? ("Playing " + name) : ("Station not found: " + name);
            cJSON_AddStringToObject(r, "message", msg.c_str());
            return JsonToString(r);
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

void GlobyMcpTools::RegisterFocusTools(IGlobyHost* host) {
    host->RegisterMcpTool(
        "self.focus.control",
        "Control the kids Focus / Pomodoro timer: action is start, open, pause, resume, stop, or status. "
        "mode is study (hoc tap / study), play (choi / play), or break (nghi ngoi / rest); defaults to study.",
        {
            {"action", GlobyMcpParam::Type::String, true, 0, 0, false, "start", 0, false},
            {"mode", GlobyMcpParam::Type::String, false, 0, 0, false, "study", 0, false},
            {"minutes", GlobyMcpParam::Type::Integer, false, 1, 90, true, "", 25, false},
            {"label", GlobyMcpParam::Type::String, false, 0, 0, false, "Focus Time", 0, false},
        },
        [host](const GlobyMcpArgs& args) -> std::string {
            std::string act = ToLowerAscii(args.GetString("action", "status"));
            if (act == "status") {
                return GlobyFocus::GetInstance().GetStatusJson();
            }
            int mins = args.GetInt("minutes", 25);
            std::string label = args.GetString("label", "Focus Time");
            std::string mode_str = ToLowerAscii(args.GetString("mode", ""));
            std::string label_low = ToLowerAscii(label);

            FocusMode resolved_mode = FocusMode::Study;
            if (!mode_str.empty()) {
                if (ContainsAny(mode_str, {"play", "choi", "chơi", "game", "fun"})) {
                    resolved_mode = FocusMode::Play;
                } else if (ContainsAny(mode_str, {"break", "nghi", "nghỉ", "rest", "relax"})) {
                    resolved_mode = FocusMode::Break;
                }
            } else {
                // Fallback: infer mode from label when LLM omits `mode`
                if (ContainsAny(label_low, {"play", "choi", "chơi", "game", "giai tri", "giải trí"})) {
                    resolved_mode = FocusMode::Play;
                } else if (ContainsAny(label_low, {"break", "nghi", "nghỉ", "rest", "thu gian", "thư giãn"})) {
                    resolved_mode = FocusMode::Break;
                }
            }

            host->Schedule([host, act, mins, label, resolved_mode]() {
                if (act == "open") {
                    host->EnsureIdleForMedia();
                    GlobyFocus::GetInstance().SelectMode(resolved_mode);
                    GlobyFocus::GetInstance().OpenOverlay();
                } else if (act == "start") {
                    host->EnsureIdleForMedia();
                    GlobyFocus::GetInstance().SelectMode(resolved_mode);
                    GlobyFocus::GetInstance().OpenOverlay();
                    GlobyFocus::GetInstance().Start(mins, label);
                } else if (act == "pause") {
                    GlobyFocus::GetInstance().Pause();
                } else if (act == "resume") {
                    GlobyFocus::GetInstance().Resume();
                } else if (act == "stop") {
                    GlobyFocus::GetInstance().Stop(true);
                }
            });
            return "{\"success\":true,\"action\":\"" + act + "\"}";
        });
}

void GlobyMcpTools::RegisterLearnTools(IGlobyHost* host) {
    host->RegisterMcpTool(
        "self.learn.get_info",
        "Get GLOBY Learn data for topic: today, vocabulary, speaking, presentation, or profile.",
        {
            {"topic", GlobyMcpParam::Type::String, true, 0, 0, false, "today", 0, false},
        },
        [](const GlobyMcpArgs& args) -> std::string {
            std::string topic = ToLowerAscii(args.GetString("topic", "today"));
            if (topic == "vocabulary" || topic == "vocab") {
                return GlobyLearn::GetInstance().GetVocabularyJson();
            }
            if (topic == "speaking") {
                return GlobyLearn::GetInstance().GetSpeakingJson();
            }
            if (topic == "presentation" || topic == "present") {
                return GlobyLearn::GetInstance().GetPresentationJson();
            }
            if (topic == "rewards" || topic == "profile" || topic == "stars") {
                return GlobyLearn::GetInstance().GetRewardsJson();
            }
            return GlobyLearn::GetInstance().GetTodayJson();
        });

    host->RegisterMcpTool(
        "self.learn.open_section",
        "Control Learn: next_vocab (when user says next/continue/ok/skip/tiep/tu moi), repeat (when user says again/repeat/retry/lai/doc lai/thu lai), prev_vocab (back/truoc), next_lesson, prev_lesson, end_session (stop/bye/exit/dung/thoat), or open vocabulary/speaking/presentation/focus/profile.",
        {
            {"section", GlobyMcpParam::Type::String, true, 0, 0, false, "profile", 0, false},
        },
        [host](const GlobyMcpArgs& args) -> std::string {
            std::string sec = ToLowerAscii(args.GetString("section", "profile"));
            if (sec == "repeat" || sec == "again" || sec == "try_again" ||
                sec == "retry" || sec == "repeat_vocab" || sec == "lai") {
                return GlobyLearn::GetInstance().RepeatCurrent();
            }
            if (sec == "next_vocab" || sec == "next_word" || sec == "next" ||
                sec == "next_one" || sec == "new_word" || sec == "continue" ||
                sec == "forward" || sec == "ok" || sec == "skip" || sec == "tiep") {
                return GlobyLearn::GetInstance().StepVocabulary(1);
            }
            if (sec == "prev_vocab" || sec == "prev_word" || sec == "prev" ||
                sec == "previous" || sec == "back_word") {
                return GlobyLearn::GetInstance().StepVocabulary(-1);
            }
            if (sec == "next_lesson") {
                return GlobyLearn::GetInstance().StepLesson(1, true);
            }
            if (sec == "prev_lesson" || sec == "previous_lesson") {
                return GlobyLearn::GetInstance().StepLesson(-1, true);
            }
            if (sec == "end_session" || sec == "exit" || sec == "stop" ||
                sec == "quit" || sec == "close" || sec == "done") {
                host->Schedule([]() {
                    GlobyLearn::GetInstance().ExitSession();
                });
                return "{\"success\":true,\"section\":\"end_session\"}";
            }
            host->Schedule([sec]() {
                if (sec == "focus") {
                    GlobyFocus::GetInstance().OpenOverlay();
                } else if (sec == "vocabulary" || sec == "vocab") {
                    GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Vocabulary);
                } else if (sec == "speaking") {
                    GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Speaking);
                } else if (sec == "presentation") {
                    GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Presentation);
                } else if (sec == "rewards" || sec == "profile" || sec == "my_profile" || sec == "stars") {
                    GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Rewards);
                } else {
                    GlobyLearn::GetInstance().OpenSection(GlobyLearn::Section::Today);
                }
            });
            return "{\"success\":true,\"section\":\"" + sec + "\"}";
        });

    host->RegisterMcpTool(
        "self.learn.submit_vocab_result",
        "MUST call immediately right after student speaks to submit score (0-100), brief comment, and show score on screen. Do NOT chat or ask follow-up questions before grading.",
        {
            {"word", GlobyMcpParam::Type::String, true, 0, 0, false, "", 0, false},
            {"score", GlobyMcpParam::Type::Integer, true, 0, 100, true, "", 85, false},
            {"comment", GlobyMcpParam::Type::String, false, 0, 0, false, "", 0, false},
            {"needs_review", GlobyMcpParam::Type::Boolean, false, 0, 0, false, "", 0, false},
        },
        [](const GlobyMcpArgs& args) -> std::string {
            bool ok = GlobyLearn::GetInstance().SubmitVocabResult(
                args.GetString("word"),
                args.GetInt("score", 85),
                args.GetString("comment"),
                args.GetBool("needs_review", false));
            return ok
                ? "{\"success\":true,\"next_step\":\"BE BRIEF (max 2 short sentences). Say score out loud + 1 short tip, then ask ONLY: 'Again or next?' (or 'Next lesson or stop?' if last word).\"}"
                : "{\"success\":false,\"error\":\"student_has_not_spoken_yet\",\"instruction\":\"Do NOT grade yet! Finish teaching, ask the student to speak, and WAIT for their reply first.\"}";
        });

    host->RegisterMcpTool(
        "self.learn.submit_practice_result",
        "Submit Speaking or Presentation practice score (0-100), comment, and mark completed on GLOBY Learn.",
        {
            {"mode", GlobyMcpParam::Type::String, true, 0, 0, false, "speaking", 0, false},
            {"lesson_id", GlobyMcpParam::Type::String, false, 0, 0, false, "", 0, false},
            {"score", GlobyMcpParam::Type::Integer, true, 0, 100, true, "", 85, false},
            {"comment", GlobyMcpParam::Type::String, false, 0, 0, false, "", 0, false},
            {"completed", GlobyMcpParam::Type::Boolean, false, 0, 0, false, "", 0, true},
        },
        [](const GlobyMcpArgs& args) -> std::string {
            std::string mode = ToLowerAscii(args.GetString("mode", "speaking"));
            std::string lid = args.GetString("lesson_id");
            int sc = args.GetInt("score", 85);
            std::string cm = args.GetString("comment");
            bool comp = args.GetBool("completed", true);
            bool ok = (mode == "presentation")
                ? GlobyLearn::GetInstance().SubmitPresentationResult(lid, sc, cm, comp)
                : GlobyLearn::GetInstance().SubmitSpeakingResult(lid, sc, cm, comp);
            return ok
                ? "{\"success\":true,\"next_step\":\"BE BRIEF (max 2 short sentences). Say score out loud + 1 short comment, then ask ONLY: 'Again, next, or stop?'\"}"
                : "{\"success\":false,\"error\":\"student_has_not_spoken_yet\",\"instruction\":\"Do NOT grade yet! Ask the student to speak and WAIT for their reply first.\"}";
        });
}

} // namespace globy
