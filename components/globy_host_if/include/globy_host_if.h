#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

class Display;
class NetworkInterface;
class SdCard;

namespace globy {

struct GlobyMcpParam {
    enum class Type { Boolean, Integer, String };
    std::string name;
    Type type;
    bool required = true;
    int min_val = 0;
    int max_val = 0;
    bool has_range = false;
    std::string default_str;
    int default_int = 0;
    bool default_bool = false;
};

struct GlobyMcpArgs {
    std::map<std::string, std::string> strings;
    std::map<std::string, int> ints;
    std::map<std::string, bool> bools;

    bool Has(const std::string& k) const {
        return strings.count(k) || ints.count(k) || bools.count(k);
    }
    std::string GetString(const std::string& k, const std::string& def = "") const {
        auto it = strings.find(k);
        return it != strings.end() ? it->second : def;
    }
    int GetInt(const std::string& k, int def = 0) const {
        auto it = ints.find(k);
        return it != ints.end() ? it->second : def;
    }
    bool GetBool(const std::string& k, bool def = false) const {
        auto it = bools.find(k);
        return it != bools.end() ? it->second : def;
    }
};

using GlobyMcpHandler = std::function<std::string(const GlobyMcpArgs& args)>;

/**
 * @brief Host interface decoupling all GLOBY components from Application / Board / AudioCodec.
 *
 * When upgrading upstream xiaozhi-esp32 (v2.7, v2.8, ...), only the bridge
 * implementation in main/ needs to adapt if core Application/Board APIs change.
 */
struct IGlobyHost {
    virtual ~IGlobyHost() = default;

    // Task scheduling on main Application event loop
    virtual void Schedule(std::function<void()> task) = 0;

    // Hardware, network & storage access
    virtual Display* GetDisplay() = 0;
    virtual NetworkInterface* GetNetwork() = 0;
    virtual SdCard* GetSdCard() = 0;
    virtual std::string GetDeviceMac() const = 0;
    virtual std::string GetBoardType() const = 0;
    virtual std::string GetBoardModelName() const = 0;
    virtual std::string GetFirmwareVersion() const = 0;
    virtual std::string GetWifiIp() const = 0;
    virtual std::string GetWifiSsid() const = 0;

    // Display locking, dimensions & fonts (avoids depending on main/display/)
    virtual bool LockDisplay(int timeout_ms = 0) = 0;
    virtual void UnlockDisplay() = 0;
    virtual int GetDisplayWidth() const = 0;
    virtual int GetDisplayHeight() const = 0;
    virtual void GetFonts(const void** text_font, const void** icon_font,
                          const void** large_icon_font) const = 0;
    virtual const char* GetNetworkStateIcon() const = 0;
    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) const = 0;

    // Audio codec & system controls
    virtual bool IsAudioOutputEnabled() const = 0;
    virtual void EnableAudioOutput(bool enable) = 0;
    virtual int GetCodecOutputSampleRate() const = 0;
    virtual int GetCodecOriginalOutputSampleRate() const = 0;
    virtual int GetCodecOutputChannels() const = 0;
    virtual bool SetCodecOutputSampleRate(int sample_rate) = 0;
    virtual void OutputAudioData(std::vector<int16_t>& pcm) = 0;
    virtual int GetVolume() const = 0;
    virtual void SetVolume(int volume) = 0;
    virtual int GetBrightness() const = 0;
    virtual void SetBrightness(int brightness) = 0;

    // Settings (NVS)
    virtual std::string GetSettingsString(const std::string& ns, const std::string& key,
                                          const std::string& default_val = "") = 0;
    virtual void SetSettingsString(const std::string& ns, const std::string& key,
                                   const std::string& value) = 0;
    virtual int GetSettingsInt(const std::string& ns, const std::string& key,
                               int default_val = 0) = 0;
    virtual void SetSettingsInt(const std::string& ns, const std::string& key,
                                int value) = 0;

    // Media & device state coordination
    virtual void EnsureIdleForMedia() = 0;
    virtual void SetMediaOverlayActive(bool active) = 0;
    virtual void SetWifiPerformance(bool enable) = 0;
    virtual void StopAllExternalMedia() = 0;
    virtual bool CastOnlineMusic(const std::string& title, const std::string& artist,
                                 const std::string& audio_url, int duration_sec,
                                 const std::string& thumbnail) = 0;
    virtual bool OnlineMusicNextTrack() = 0;

    // UI & AI interaction helpers
    virtual bool SendPromptToAi(const std::string& prompt) = 0;
    virtual void StartAiListening() = 0;
    virtual void StopAiSession() = 0;
    virtual void PlayBuiltinSound(const std::string& ogg_name) = 0;
    virtual void ShowNotification(const std::string& message) = 0;
    virtual void Alert(const std::string& status, const std::string& message,
                       const std::string& emotion) = 0;
    virtual void DismissAlert() = 0;
    virtual void SetSystemChatMessage(const std::string& message) = 0;
    virtual void SetLyricMessage(const std::string& message) = 0;
    virtual void SetLcdDriverType(int type) = 0;
    virtual void Reboot() = 0;
    virtual bool RequestShutdown() = 0;
    virtual void ApplyPowerSaveSettings() = 0;
    virtual std::string GetSdCardStorageString() const = 0;
    virtual void ResetWifiConfiguration() = 0;

    struct SavedWifiInfo {
        std::string ssid;
        int rssi = -127;
        bool is_current = false;
        int index = -1;
    };
    virtual std::vector<SavedWifiInfo> GetSavedWifiList() const = 0;
    virtual void SelectSavedWifi(int index) = 0;
    virtual void ClearSavedWifi() = 0;

    // Alarm / device state helpers
    virtual bool IsBootingOrConnecting() const = 0;
    virtual bool IsDeviceIdle() const = 0;
    virtual bool IsOfflineMode() const = 0;
    virtual void OnAlarmTriggered() = 0;
    virtual void OnAlarmCleared() = 0;

    // MCP registration hook
    virtual void RegisterMcpTool(const std::string& name, const std::string& description,
                                 const std::vector<GlobyMcpParam>& params,
                                 GlobyMcpHandler handler) = 0;
};

struct GlobyUiPalette {
    bool is_dark;
    uint32_t bg_top;
    uint32_t bg_bottom;
    uint32_t card_bg;
    uint32_t card_border;
    uint32_t card_sel_bg;
    uint32_t card_sel_border;
    uint32_t back_bg;
    uint32_t back_sel_bg;
    uint32_t back_border;
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t accent;
};

inline const GlobyUiPalette& GetGlobyUiPalette(int theme_id) {
    static constexpr GlobyUiPalette kPalettes[5] = {
        // 0: Candy Pink
        {false, 0xFFB5C8, 0xFF9AB7, 0xFFF5F8, 0xF3C1D3, 0xFFE2EC, 0xBE3468, 0xF7EDF1, 0xEAD4DE, 0xD9B6C5, 0x4A2538, 0x7D4F66, 0xBE3468},
        // 1: Sunny Orange
        {false, 0xFFD39F, 0xFFB067, 0xFFF8F0, 0xF0C69B, 0xFFEAD2, 0xC2590A, 0xF7EFE6, 0xEBDACA, 0xD9BEAA, 0x432818, 0x7F5539, 0xC2590A},
        // 2: Pastel Blue
        {false, 0x9EC5E6, 0x7CA6C9, 0xF4FAFF, 0xB4D3EE, 0xDCEEFF, 0x1D5FA7, 0xEBF2F7, 0xD5E3EF, 0xB8CCDE, 0x1A324D, 0x486581, 0x1D5FA7},
        // 3: Butter Yellow
        {false, 0xFCE89B, 0xE6C35C, 0xFFFDF5, 0xEBD382, 0xFFF2BE, 0x9A6700, 0xF7F3E3, 0xEBE1C3, 0xD6C8A0, 0x3E2F1B, 0x756043, 0x9A6700},
        // 4: Dark Premium
        {true,  0x11243B, 0x11243B, 0x1D344D, 0x294E6B, 0x294E6B, 0x79D2FF, 0x1E293B, 0x334155, 0x334155, 0xF1F5F9, 0x94A3B8, 0x79D2FF},
    };
    if (theme_id < 0 || theme_id > 4) return kPalettes[1];
    return kPalettes[theme_id];
}

inline std::atomic<int>& GlobalLangRef() {
    static std::atomic<int> g_lang{0};  // 0 = English, 1 = Vietnamese
    return g_lang;
}

inline bool IsVietnamese() {
    return GlobalLangRef().load() == 1;
}

inline void SetVietnamese(bool vi) {
    GlobalLangRef().store(vi ? 1 : 0);
}

inline const char* Tr(const char* en, const char* vi) {
    return IsVietnamese() ? vi : en;
}

inline size_t Utf8CharLen(const std::string& s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

inline const char* TrSys(const char* en) {
    if (!en || !IsVietnamese()) return en;
    static const std::pair<const char*, const char*> kSysMap[] = {
        {"Initializing...", "Đang khởi tạo..."},
        {"Listening...", "Đang nghe..."},
        {"Speaking...", "Đang nói..."},
        {"Connecting...", "Đang kết nối..."},
        {"Scanning Wi-Fi...", "Đang quét Wi-Fi..."},
        {"Waiting for network...", "Đang chờ mạng..."},
        {"Detecting module...", "Đang kiểm tra mô-đun..."},
        {"Checking for new version...", "Đang kiểm tra cập nhật..."},
        {"Logging in...", "Đang đăng nhập..."},
        {"Loading assets...", "Đang tải tài nguyên..."},
        {"Please wait...", "Vui lòng đợi..."},
        {"Activation", "Kích hoạt"},
        {"Error", "Lỗi"},
        {"Low battery, please charge", "Pin yếu, vui lòng sạc"},
        {"AEC Off", "Tắt AEC"},
        {"AEC On", "Bật AEC"},
        {"Failed to download assets", "Tải tài nguyên thất bại"},
        {"Please insert SIM card", "Vui lòng lắp thẻ SIM"},
        {"Unable to access network, please check SIM card status", "Lỗi mạng, kiểm tra thẻ SIM"},
        {"Modem initialization failed", "Khởi tạo modem thất bại"},
        {"Entering Wi-Fi configuration mode...", "Đang vào chế độ cài Wi-Fi..."},
        {"Wi-Fi Configuration Mode", "Cài đặt Wi-Fi"},
        {"Sending failed, please check the network", "Gửi thất bại, kiểm tra mạng"},
        {"Unable to connect to service, please try again later", "Không kết nối được máy chủ"},
        {"Looking for available service", "Đang tìm máy chủ..."},
        {"Waiting for response timeout", "Hết thời gian chờ phản hồi"},
    };
    for (const auto& kv : kSysMap) {
        if (std::strcmp(en, kv.first) == 0) return kv.second;
    }
    return en;
}

} // namespace globy
