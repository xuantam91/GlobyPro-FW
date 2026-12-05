#pragma once

#include <lvgl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(lv_font_globy_battery_20);

#ifdef __cplusplus
}
#endif

#define GLOBY_BATT_FULL   "\xef\x89\x80"  // U+F240
#define GLOBY_BATT_3Q     "\xef\x89\x81"  // U+F241
#define GLOBY_BATT_HALF   "\xef\x89\x82"  // U+F242
#define GLOBY_BATT_1Q     "\xef\x89\x83"  // U+F243
#define GLOBY_BATT_EMPTY  "\xef\x89\x84"  // U+F244
#define GLOBY_BATT_BOLT   "\xef\x8d\xb6"  // U+F376

namespace globy {

inline const char* GetGlobyBatteryIcon(int level, bool charging) {
    if (charging) {
        return GLOBY_BATT_BOLT;
    }
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    static const char* const kLevels[] = {
        GLOBY_BATT_EMPTY,  // 0-19%
        GLOBY_BATT_1Q,     // 20-39%
        GLOBY_BATT_HALF,   // 40-59%
        GLOBY_BATT_3Q,     // 60-79%
        GLOBY_BATT_FULL,   // 80-99%
        GLOBY_BATT_FULL,   // 100%
    };
    return kLevels[level / 20];
}

inline uint32_t GetGlobyBatteryColorHex(int level, bool charging, bool dark_bg) {
    if (charging) {
        return dark_bg ? 0x4ADE80 : 0x16A34A;
    }
    if (level >= 50) {
        return dark_bg ? 0x4ADE80 : 0x16A34A;  // Green
    }
    if (level >= 20) {
        return dark_bg ? 0xFACC15 : 0xD97706;  // Yellow / Amber
    }
    return dark_bg ? 0xF87171 : 0xDC2626;      // Red
}

}  // namespace globy
