# GLOBY Firmware v2.6.2 — Tổng hợp Kiến trúc, UI, Cài đặt Cố định & Hướng dẫn Debug

> Tài liệu tổng hợp toàn bộ tính năng, giao diện UI, thông số cài đặt cố định, quy trình build/release và lịch sử tối ưu của firmware **Globy Pro (V1)** & **Globy Duo (V2)** phiên bản **v2.6.2** (nền tảng Xiaozhi ESP32 v2.6.0, ESP-IDF v6.0.1).

---

## 1. Phần cứng & Biến thể hỗ trợ

| Dòng sản phẩm | Board / SDKConfig | Audio Codec | Nguồn & Sạc | Nút nguồn `GPIO3` | Ghi chú OTA |
|---|---|---|---|---|---|
| **Globy Pro (V1)** | `jiuchuan-s3-globy` (`sdkconfig.jiuchuan_v1`) | `Es8311AudioCodec` (1-Mic) | `PWR_EN=GPIO5`, `ADC=GPIO4` | Kéo xuống nội (`INPUT_PULLDOWN`) | `PROJECT_VER=2.6.2`, OTA `Globy_Pro_v2.6.2_V1_OTA_MAC_and_MAC+1.bin` |
| **Globy Duo (V2)** | `jiuchuan-s3-globy` (`sdkconfig.jiuchuan_v2`) | `JiuchuanAudioCodec` (`ES8311 + ES7210`) | `PWR_EN=GPIO15`, `VBAT=GPIO4`, `VBUS=GPIO5`, `DONE=GPIO16` | Không kéo nội (`GPIO_PULLDOWN_DISABLE`, dùng mạch kéo ngoài) | `PROJECT_VER=2.6.2-R2`, OTA `Globy_Duo_v2.6.2-R2_OTA.bin` |

> **Cảnh báo OTA:** Tuyệt đối **không nạp nhầm file OTA V1 cho máy Duo V2** (và ngược lại). Trên V2, `GPIO5` là chân đo áp sạc `VBUS` chứ không phải `PWR_EN`, và `GPIO3` dùng mạch phân áp ngoài — nạp nhầm V1 lên V2 sẽ làm mất báo sạc và liệt nút nguồn.

- **Màn hình:** LCD `240 × 284` (driver `JD9853`, bo góc), LVGL pool `2560KB` + image cache `2MB` trong PSRAM (`8MB` Octal PSRAM).
- **Lưu trữ:** Flash `16MB` (`app0` tại `0x20000`, `ota_1` tại `0x510000`, `assets` tại `0x800000`), hỗ trợ thẻ nhớ microSD `/sdcard`.

---

## 2. Kiến trúc Module (`components/globy_*`)

Core upstream trong `main/` được giữ tối giản, giao tiếp với các tính năng Globy thông qua interface `globy_host_if` và `globy_bridge`:

| Component | Chức năng chính |
|---|---|
| `globy_host_if` | Interface `IGlobyHost`, bảng màu chuẩn `GlobyUiPalette` (`0..4`) |
| `globy_bridge` | Cầu nối sự kiện giữa `Application` / `JiuchuanDevBoard` và các module UI/Media |
| `globy_idle_menu` | Màn hình chờ (`IdleScreen`), Menu chính 6 mục, Submenu thẻ bo góc, `Appearance` (Volume/Brightness/Theme) |
| `globy_media_player` | Nhạc Online, Nhạc thẻ SD (`/sdcard`), Radio (5–9 kênh) |
| `globy_visualizer` / `globy_spectrum` | Giao diện phát nhạc, sóng phổ, trạng thái `LIVE` |
| `globy_focus` | Focus Time 2.0 (Study / Break / Play, âm báo tích hợp) |
| `globy_learn` | Học từ vựng & luyện tập (liên kết `learn.globy.tech`) |
| `globy_alarm` | Hẹn giờ & báo thức |
| `globy_qrcode` | Hiển thị QR toàn màn hình Dark Premium (Wi-Fi Setup, Activation `app.globy.tech`, AI Agent, Learn) |
| `globy_mcp_tools` | Đăng ký 30 MCP tools (AI & user-only) |
| `globy_net_adapter` | Adapter mạng cho media/web cast |

---

## 3. Các Cài đặt Cố định & Cơ chế Quan trọng (Phục vụ Debug)

### 3.1. Âm lượng mặc định 70% UI (Online & Offline)
- **File:** [main/audio/audio_codec.h](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/audio/audio_codec.h), [main/audio/audio_codec.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/audio/audio_codec.cc), [main/globy_host_impl.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/globy_host_impl.cc)
- **Quy đổi:** UI hiển thị `0..100%` ánh xạ sang giá trị codec `0..80` theo công thức `(pct * 80 + 50) / 100`.
- **Giá trị cố định:** `output_volume_ = 56` (và fallback khi `<= 0` cũng là `56`), tương ứng **70% UI** khi flash máy mới hoặc NVS `audio/output_volume` chưa được lưu.

### 3.2. Khóa nút âm lượng khi chọn chế độ lúc khởi động
- **File:** [main/boards/jiuchuan-s3-globy/jiuchuan_dev_board.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/boards/jiuchuan-s3-globy/jiuchuan_dev_board.cc)
- **Cơ chế:** Biến `startup_prompt_active_` mặc định `true` từ lúc khởi động cho đến khi `PromptStartupAction()` kết thúc. Mọi thao tác nhấn `Vol-` (vào Wi-Fi Setup) hoặc `Vol+` (vào Offline Mode) trong lúc boot đều không kích hoạt tăng/giảm âm lượng, tránh bị đẩy volume lên 90–100% khi vào Offline Mode.

### 3.3. Quản lý chân PA loa & Chống tiếng "bụp" khi Reboot
- **File:** [main/audio/codecs/es8311_audio_codec.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/audio/codecs/es8311_audio_codec.cc), [main/application.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/application.cc)
- Chân PA (`GPIO_NUM_42`) được cấu hình 1 lần trong constructor `Es8311AudioCodec` và quản lý duy nhất qua `SetPaEnabled()`.
- `EnableInput()` không được phép tác động lên chân PA; `EnableOutput()` đồng bộ lại `SetPaEnabled(enable)` nếu trạng thái output giữ nguyên.
- Trong `Application::Reboot()` và ngay sau `audio_service_.Stop()` của `Application::UpgradeFirmware()`, hệ thống chủ động gọi `codec->SetPaEnabled(false)`, `codec->EnableOutput(false)` (và `EnableInput(false)` khi reboot) trước khi `esp_restart()` để triệt tiêu tiếng "bụp" loa.

### 3.4. Tự động dò MAC & MAC+1 (`CONFIG_CHANGED_MAC_ADDRESS`)
- **File:** [main/system_info.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/system_info.cc)
- Khi bật `CONFIG_CHANGED_MAC_ADDRESS=y` (`build_v1_mac1`), firmware đọc `sys_info/active_mac` trong NVS; nếu chưa có sẽ tự probe MAC gốc rồi `SwitchProbeMacToPlusOne()` và lưu lại qua `CommitActiveMacToNvs()`.
- **Quy tắc bắt buộc:** File OTA V1 dùng chung (`Globy_Pro_v2.6.2_V1_OTA_MAC_and_MAC+1.bin`) **bắt buộc phải lấy từ `build_v1_mac1/xiaozhi.bin`**. Nếu lấy nhầm từ `build_v1`, loa MAC+1 sau OTA sẽ gửi sai MAC dẫn tới lỗi kích hoạt `400` (`该序列号已被其他设备使用`).

### 3.5. Bảng màu Theme (`idle_screen/theme`)
- Lưu tại NVS namespace `"idle_screen"`, key `"theme"` (mặc định `CONFIG_DEFAULT_THEME_VAL = 1`):
  - `0`: Candy Pink (`0xF4B8BA` trên IdleScreen)
  - `1`: Sunny Orange / Beige (`0xFFD39F`)
  - `2`: Pastel Blue (`0x9EC5E6`)
  - `3`: Butter Yellow (`0xFCE89B`)
  - `4`: Dark Premium (`0x11243B`)

### 3.6. Cấu hình Audio & Microphone trên Globy Duo (V2)
- **File:** [main/audio/codecs/box_audio_codec.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/audio/codecs/box_audio_codec.cc), [main/audio/engines/afe_audio_engine.cc](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/main/audio/engines/afe_audio_engine.cc)
- Phần cứng V2 dùng `ES7210` (I2S TDM 4 slot) + `ES8311` (DAC phát).
- Hiện tại cả `2.0.3-V2`, `2.5.2` và `2.6.2-R2` đều chạy layout **`MR` (`1 microphone + 1 playback reference`)** với pipeline AFE: `AEC (FD_LOW_COST, NLP_VERY_AGGRESSIVE)` → `VAD (WebRTC)` → `WakeNet (wn9_hitelly_tts)`.
- Để nâng cấp lên **`MMR` (2 mic beamforming + 1 reference)** trong tương lai, cần đo kiểm tra chính xác slot TDM vật lý của mic 2 trên PCB V2 (`MIC2` vs `MIC4` trong thứ tự TDM `MIC1, MIC3, MIC2, MIC4`) trước khi mở thêm mask ở `BoxAudioCodec::EnableInput()`.

### 3.7. Icon Pin FontAwesome & Đổi màu động (`lv_font_globy_battery_20`)
- **File:** [components/globy_host_if/include/globy_battery_icon.h](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/components/globy_host_if/include/globy_battery_icon.h), [components/globy_host_if/src/lv_font_globy_battery_20.c](file:///Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy/components/globy_host_if/src/lv_font_globy_battery_20.c)
- Trích xuất 6 glyph pin `23×13px` chuẩn `font_awesome_20_4` (`EMPTY`, `1Q`, `HALF`, `3Q`, `FULL`, `BOLT`) dùng chung cho cả `IdleScreen` và `LvglDisplay`.
- Màu tự động: **Đang sạc / Pin ≥ 50%** = Xanh lá, **20–49%** = Vàng cam, **< 20%** = Đỏ. Trên V2, chân `GPIO16` (`LGS4056HEP DONE`) tự động tắt tia sét và chuyển sang pin đầy khi sạc xong.

---

## 4. Tổng hợp Giao diện UI đã tối ưu (v2.6.2)

1. **Màn hình khởi động (`LcdDisplay::SetupUI`):** Giữ nền trắng sạch mặc định ban đầu cho đến khi `IdleScreen` hoặc chế độ hoạt động tiếp quản.
2. **Màn hình chờ (`IdleScreen`):**
   - Online Mode: hiển thị đồng hồ, ngày, icon mặt trời/mặt trăng chuyển động lên xuống nhẹ nhàng, thẻ companion.
   - Offline Mode: giữ nền theo theme đã chọn, icon mặt trời chuyển động lên xuống tinh tế cân giữa khoảng trống `GLOBY` và `Let's learn!`.
3. **Menu Setting -> `Appearance`:**
   - Đổi tên từ `Sound & Screen` sang **`Appearance`** (gọn, không đè icon Wi-Fi và Pin trên thanh tiêu đề).
   - Gồm 3 mục: `Volume`, `Brightness`, `Theme`.
4. **Giao diện chỉnh `Volume` & `Brightness` (`IdleScreen::SetLevelAdjustPicker`):**
   - Không tạo khung thẻ trắng riêng, hiển thị trực tiếp lên nền màu theme.
   - Tiêu đề (`Volume` / `Brightness`) đặt trên thanh trạng thái trên cùng.
   - Vòng tròn icon phóng to (`56×56`, dùng `large_icon_font` sẵn có) nằm cân giữa khoảng trống trên; thanh **10 vạch pill** nằm chính giữa màn hình; số `%` và dòng hướng dẫn `-/+ Adjust  |  Power OK` nằm cân đối bên dưới.
   - Bước nhảy thống nhất **5%** cho cả Volume (`0–100%`) và Brightness (`5–100%`), hỗ trợ hiển thị vạch nửa (`5%`) bằng `LV_OPA_50`.
   - `level_card_` được tạo động khi mở và hủy ngay (`DestroyLevelAdjustCard()`) khi thoát → **0 byte RAM dư thừa** khi không sử dụng.
5. **Màn hình Kích hoạt thiết bị mới (`QRCodeDisplay` + `Application::ShowActivationCode`):**
   - Hiển thị toàn màn hình Dark Premium đồng bộ với **Wi-Fi Setup**: badge `Activate` (vàng `#FBBF24`), QR `https://app.globy.tech` trong khung trắng bo góc, mã kích hoạt 6 số cỡ lớn và hướng dẫn 2 bước `1. Scan QR -> app.globy.tech / 2. Enter code above`.
   - Tự động xóa overlay (`QRCodeDisplay::GetInstance().Clear()`) khi kích hoạt hoàn tất (`HandleActivationDoneEvent`).
6. **Màn hình `System Update` (OTA — `LcdDisplay::ShowSystemUpdate`):**
   - Đồng bộ màu theo theme hiện tại (`Cream/Orange`, `Pink`, `Blue`, `Yellow`, `Dark`).
   - 4 trạng thái trực quan:
     - `0` **Updating (`0..99%`):** Icon tải xuống, `%` lớn, thanh `lv_bar` bo tròn, `Current:` / `New:`, `Downloading...` / `Do not turn off`.
     - `1` **Verifying (`100%`):** Icon `check_circle`, thanh `100%`, `Verifying firmware...` / `Do not turn off`.
     - `2` **Done!:** Badge & chữ `Done!` xanh lá, `Previous:` / `Installed:`, `Update successful` / `Rebooting...`.
     - `3` **Failed:** Badge & chữ `Failed` đỏ, ẩn thanh bar, thông báo lỗi + `Restarting...`.
   - Throttle cập nhật LVGL theo `progress != last_pct` để ưu tiên tối đa tốc độ tải & ghi Flash.

---

## 5. Quy trình Build, Flash & Release chuẩn

### Build toàn bộ 8 file phát hành (`dist/`)
```bash
./scripts/build_globy_260.sh
```
Script đã được cấu hình cố định để xuất đủ 8 file `v2.6.2` vào `dist/` (trong đó `Globy_Pro_v2.6.2_V1_OTA_MAC_and_MAC+1.bin` luôn lấy từ `build_v1_mac1`):
- `Globy_Pro_v2.6.2_V1_OTA_MAC_and_MAC+1.bin`
- `Globy_Pro_v2.6.2_V1_mac-origin_Beige_Full_0x0.bin`
- `Globy_Pro_v2.6.2_V1_mac-origin_Rose_Full_0x0.bin`
- `Globy_Pro_v2.6.2_V1_mac-plus-1_Beige_Full_0x0.bin`
- `Globy_Pro_v2.6.2_V1_mac-plus-1_Rose_Full_0x0.bin`
- `Globy_Duo_v2.6.2-R2_OTA.bin`
- `Globy_Duo_v2.6.2-R2_mac-origin_Pink_Full_0x0.bin`
- `Globy_Duo_v2.6.2-R2_mac-origin_Yellow_Full_0x0.bin`

### Nạp nhanh qua USB khi debug (giữ nguyên `assets` ở `0x800000`)
```bash
source /Users/tamtran/esp-idf-6.0.1/export.sh
idf.py -B build_v1_mac1 -p /dev/cu.usbmodem101 app-flash
```
*(Luôn dùng `app-flash`, không dùng `flash` toàn phần trừ khi cần nạp lại cả `assets` / `bootloader` / `partition_table`).*
