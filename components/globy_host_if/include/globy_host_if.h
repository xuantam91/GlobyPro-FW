#pragma once

#include <cstdint>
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

} // namespace globy
