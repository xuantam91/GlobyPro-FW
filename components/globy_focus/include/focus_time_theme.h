#pragma once

#include <cstdint>

namespace globy {

enum class FocusMode : uint8_t {
    Study = 0,
    Play = 1,
    Break = 2,
};

struct FocusModeTheme {
    const char* name;
    const char* name_vi;
    const char* running_text;
    const char* running_text_vi;
    uint32_t bg;
    uint32_t secondary_bg;
    uint32_t ring_progress;
    uint32_t ring_track;
    uint32_t header_pill;
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t star_color;
    const int* durations;
    int duration_count;
    int default_duration_idx;
};

inline constexpr int kStudyDurations[] = {5, 10, 15, 20, 25, 30, 45, 60};
inline constexpr int kPlayDurations[] = {5, 10, 15, 20, 30, 45, 60};
inline constexpr int kBreakDurations[] = {3, 5, 10, 15};

inline constexpr FocusModeTheme kFocusThemes[] = {
    // Study Time (default 25 min -> index 4)
    {
        "Study Time",
        "Giờ học",
        "Keep going!",
        "Cố lên nào!",
        0x12263E,
        0x182F49,
        0x53C9FF,
        0x2A465F,
        0x244460,
        0xFFFFFF,
        0x9BD9F8,
        0xFFD36C,
        kStudyDurations,
        8,
        4,
    },
    // Play Time (default 20 min -> index 3)
    {
        "Play Time",
        "Giờ chơi",
        "Have fun!",
        "Chơi vui nhé!",
        0x302344,
        0x382950,
        0xC5A1FF,
        0x523E6D,
        0x4B3565,
        0xFFFFFF,
        0xDECAFF,
        0xC5A1FF,
        kPlayDurations,
        7,
        3,
    },
    // Break Time (default 5 min -> index 1)
    {
        "Break Time",
        "Nghỉ ngơi",
        "Take a rest",
        "Thư giãn chút nhé",
        0x173B32,
        0x1C4238,
        0x8BE4B3,
        0x315C50,
        0x285548,
        0xFFFFFF,
        0xB2E8CC,
        0x8BE4B3,
        kBreakDurations,
        4,
        1,
    },
};

struct FocusCompletedTheme {
    uint32_t bg = 0x30291E;
    uint32_t secondary_bg = 0x413523;
    uint32_t accent = 0xFFDA7A;
    uint32_t text_primary = 0xFFF2D0;
    uint32_t text_secondary = 0xD6BD91;
};

inline constexpr FocusCompletedTheme kCompletedTheme{};

struct FocusAlarmTheme {
    uint32_t bg = 0x2A2115;
    uint32_t secondary_bg = 0x3A2D1C;
    uint32_t accent = 0xFFD36C;
    uint32_t track = 0x524028;
    uint32_t header_pill = 0x4A3A24;
    uint32_t text_primary = 0xFFFFFF;
    uint32_t text_secondary = 0xE8D2A6;
};

inline constexpr FocusAlarmTheme kAlarmTheme{};

struct DailyAlarmPreset {
    const char* label;
    const char* label_vi;
    int default_hour;
    int default_min;
};

inline constexpr DailyAlarmPreset kDailyAlarmPresets[] = {
    {"Wake Up",      "Thức dậy",    6, 30},
    {"Go to School", "Đi học",      7, 15},
    {"Dinner",       "Ăn tối",     18, 30},
    {"Homework",     "Làm bài tập",19, 30},
    {"Bedtime",      "Đi ngủ",     21, 30},
    {"Custom Alarm", "Tùy chỉnh",   8,  0},
};
inline constexpr int kDailyAlarmPresetCount = 6;

inline const FocusModeTheme& GetFocusTheme(FocusMode mode) {
    return kFocusThemes[static_cast<int>(mode)];
}

} // namespace globy
