#include "system_info.h"

#include <freertos/task.h>
#include <esp_log.h>
#include <esp_flash.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_partition.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <esp_pm.h>
#include <nvs.h>
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_XIAOZHI_NETWORK_ETHERNET
#include "esp_wifi_remote.h"
#endif

#define TAG "SystemInfo"

size_t SystemInfo::GetFlashSize() {
    uint32_t flash_size;
    if (esp_flash_get_size(NULL, &flash_size) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get flash size");
        return 0;
    }
    return (size_t)flash_size;
}

size_t SystemInfo::GetMinimumFreeHeapSize() {
    return esp_get_minimum_free_heap_size();
}

size_t SystemInfo::GetFreeHeapSize() {
    return esp_get_free_heap_size();
}

namespace {
#if CONFIG_CHANGED_MAC_ADDRESS && !CONFIG_XIAOZHI_NETWORK_ETHERNET && !CONFIG_IDF_TARGET_ESP32P4
std::string g_cached_mac;
bool g_needs_mac_probe = false;
uint8_t g_base_sta_mac[6] = {0};

void FormatMacStr(const uint8_t mac[6], char out[18]) {
    snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}
#endif
}  // namespace

std::string SystemInfo::GetMacAddress() {
    uint8_t mac[6];
#if CONFIG_XIAOZHI_NETWORK_ETHERNET
    esp_read_mac(mac, ESP_MAC_ETH);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(mac_str);
#elif CONFIG_IDF_TARGET_ESP32P4
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(mac_str);
#elif CONFIG_CHANGED_MAC_ADDRESS
    // Cache MAC in RAM after first read so tasks with PSRAM stacks never trigger NVS/SPI Flash reads
    if (!g_cached_mac.empty()) {
        return g_cached_mac;
    }

    // 1. Check if active_mac is already persisted in NVS
    nvs_handle_t nvs_h;
    bool nvs_opened = (nvs_open("sys_info", NVS_READWRITE, &nvs_h) == ESP_OK);
    if (nvs_opened) {
        char saved_mac[18] = {0};
        size_t len = sizeof(saved_mac);
        if (nvs_get_str(nvs_h, "active_mac", saved_mac, &len) == ESP_OK && len > 0) {
            nvs_close(nvs_h);
            g_needs_mac_probe = false;
            g_cached_mac = std::string(saved_mac);
            return g_cached_mac;
        }
    }

    // 2. active_mac not persisted yet -> Check if this device upgraded via OTA from old firmware
    bool is_ota_from_old_fw = false;
#if defined(CONFIG_DEFAULT_OTA_YES)
    // Shared OTA builds check for existing NVS so we can probe Original MAC vs MAC+1 on server
    nvs_handle_t check_h;
    if (nvs_open("system", NVS_READONLY, &check_h) == ESP_OK) {
        is_ota_from_old_fw = true;
        nvs_close(check_h);
    } else if (nvs_open("wifi", NVS_READONLY, &check_h) == ESP_OK) {
        is_ota_from_old_fw = true;
        nvs_close(check_h);
    }
#endif

    esp_read_mac(g_base_sta_mac, ESP_MAC_WIFI_STA);
    memcpy(mac, g_base_sta_mac, sizeof(mac));
    char mac_str[18];

    if (is_ota_from_old_fw) {
        // Defer NVS commit until OTA activation check confirms Original MAC vs MAC+1
        if (nvs_opened) {
            nvs_close(nvs_h);
        }
        g_needs_mac_probe = true;
        FormatMacStr(mac, mac_str);
        g_cached_mac = std::string(mac_str);
        return g_cached_mac;
    }

    // Clean flash / New production device / explicit MAC+1 build -> MAC + 1
    mac[5] = static_cast<uint8_t>((mac[5] + 1) & 0xFF);
    FormatMacStr(mac, mac_str);

    // 3. Immediately persist active_mac to NVS so it never changes again on future boots
    if (nvs_opened) {
        nvs_set_str(nvs_h, "active_mac", mac_str);
        nvs_commit(nvs_h);
        nvs_close(nvs_h);
    }

    g_needs_mac_probe = false;
    g_cached_mac = std::string(mac_str);
    return g_cached_mac;
#else
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(mac_str);
#endif
}

bool SystemInfo::NeedsMacProbe() {
#if CONFIG_CHANGED_MAC_ADDRESS && !CONFIG_XIAOZHI_NETWORK_ETHERNET && !CONFIG_IDF_TARGET_ESP32P4
    if (g_cached_mac.empty()) {
        GetMacAddress();
    }
    return g_needs_mac_probe;
#else
    return false;
#endif
}

bool SystemInfo::SwitchProbeMacToPlusOne() {
#if CONFIG_CHANGED_MAC_ADDRESS && !CONFIG_XIAOZHI_NETWORK_ETHERNET && !CONFIG_IDF_TARGET_ESP32P4
    if (!g_needs_mac_probe) {
        return false;
    }
    uint8_t mac[6];
    memcpy(mac, g_base_sta_mac, sizeof(mac));
    mac[5] = static_cast<uint8_t>((mac[5] + 1) & 0xFF);
    char mac_str[18];
    FormatMacStr(mac, mac_str);
    g_cached_mac = std::string(mac_str);
    return true;
#else
    return false;
#endif
}

void SystemInfo::CommitActiveMacToNvs() {
#if CONFIG_CHANGED_MAC_ADDRESS && !CONFIG_XIAOZHI_NETWORK_ETHERNET && !CONFIG_IDF_TARGET_ESP32P4
    if (g_cached_mac.empty()) {
        return;
    }
    nvs_handle_t nvs_h;
    if (nvs_open("sys_info", NVS_READWRITE, &nvs_h) == ESP_OK) {
        nvs_set_str(nvs_h, "active_mac", g_cached_mac.c_str());
        nvs_commit(nvs_h);
        nvs_close(nvs_h);
    }
    g_needs_mac_probe = false;
#endif
}

std::string SystemInfo::GetChipModelName() {
    return std::string(CONFIG_IDF_TARGET);
}

std::string SystemInfo::GetUserAgent() {
    auto app_desc = esp_app_get_description();
    auto user_agent = std::string(BOARD_NAME "/") + app_desc->version;
    return user_agent;
}

esp_err_t SystemInfo::PrintTaskCpuUsage(TickType_t xTicksToWait) {
    #define ARRAY_SIZE_OFFSET 5
    TaskStatus_t *start_array = NULL, *end_array = NULL;
    UBaseType_t start_array_size, end_array_size;
    configRUN_TIME_COUNTER_TYPE start_run_time, end_run_time;
    esp_err_t ret;
    uint32_t total_elapsed_time;

    //Allocate array to store current task states
    start_array_size = uxTaskGetNumberOfTasks() + ARRAY_SIZE_OFFSET;
    start_array = (TaskStatus_t*)malloc(sizeof(TaskStatus_t) * start_array_size);
    if (start_array == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto exit;
    }
    //Get current task states
    start_array_size = uxTaskGetSystemState(start_array, start_array_size, &start_run_time);
    if (start_array_size == 0) {
        ret = ESP_ERR_INVALID_SIZE;
        goto exit;
    }

    vTaskDelay(xTicksToWait);

    //Allocate array to store tasks states post delay
    end_array_size = uxTaskGetNumberOfTasks() + ARRAY_SIZE_OFFSET;
    end_array = (TaskStatus_t*)malloc(sizeof(TaskStatus_t) * end_array_size);
    if (end_array == NULL) {
        ret = ESP_ERR_NO_MEM;
        goto exit;
    }
    //Get post delay task states
    end_array_size = uxTaskGetSystemState(end_array, end_array_size, &end_run_time);
    if (end_array_size == 0) {
        ret = ESP_ERR_INVALID_SIZE;
        goto exit;
    }

    //Calculate total_elapsed_time in units of run time stats clock period.
    total_elapsed_time = (end_run_time - start_run_time);
    if (total_elapsed_time == 0) {
        ret = ESP_ERR_INVALID_STATE;
        goto exit;
    }

    printf("| Task | Run Time | Percentage\n");
    //Match each task in start_array to those in the end_array
    for (int i = 0; i < start_array_size; i++) {
        int k = -1;
        for (int j = 0; j < end_array_size; j++) {
            if (start_array[i].xHandle == end_array[j].xHandle) {
                k = j;
                //Mark that task have been matched by overwriting their handles
                start_array[i].xHandle = NULL;
                end_array[j].xHandle = NULL;
                break;
            }
        }
        //Check if matching task found
        if (k >= 0) {
            uint32_t task_elapsed_time = end_array[k].ulRunTimeCounter - start_array[i].ulRunTimeCounter;
            uint32_t percentage_time = (task_elapsed_time * 100UL) / (total_elapsed_time * CONFIG_FREERTOS_NUMBER_OF_CORES);
            printf("| %-16s | %8lu | %4lu%%\n", start_array[i].pcTaskName, task_elapsed_time, percentage_time);
        }
    }

    //Print unmatched tasks
    for (int i = 0; i < start_array_size; i++) {
        if (start_array[i].xHandle != NULL) {
            printf("| %s | Deleted\n", start_array[i].pcTaskName);
        }
    }
    for (int i = 0; i < end_array_size; i++) {
        if (end_array[i].xHandle != NULL) {
            printf("| %s | Created\n", end_array[i].pcTaskName);
        }
    }
    ret = ESP_OK;

exit:    //Common return path
    free(start_array);
    free(end_array);
    return ret;
}

void SystemInfo::PrintTaskList() {
    char buffer[1000];
    vTaskList(buffer);
    ESP_LOGI(TAG, "Task list: \n%s", buffer);
}

void SystemInfo::PrintHeapStats() {
    int free_sram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    int min_free_sram = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "free sram: %u minimal sram: %u", free_sram, min_free_sram);
}

void SystemInfo::PrintPmLocks() {
    esp_pm_dump_locks(stdout);
}
