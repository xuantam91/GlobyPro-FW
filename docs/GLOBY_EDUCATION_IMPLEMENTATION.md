# GLOBY AI Education — Implementation & Architecture Plan

**Project:** GLOBY AI — *Little Learners, Big Futures*  
**Baseline Release:** `v2.6.0` (`v2.6.0-base`, commit `1c4bebb`)  
**Firmware Workspace:** `/Users/tamtran/Documents/WorkSpace/Globy/FW/Globy-Pro/xiaozhi-esp32-2.6.0-Globy`  
**Web/Backend Workspace (`learn.globy.tech`):** `/Users/tamtran/Documents/WorkSpace/Globy/Cambrige Webapp`

---

## 1. Phase 0 Audit Summary

### 1.1 Firmware (`xiaozhi-esp32-2.6.0-Globy`)
- **Board & Chip:** `CONFIG_BOARD_TYPE_JIUCHUAN_GLOBY=y` (`main/boards/jiuchuan-s3-globy/`), ESP32-S3 with Octal PSRAM (`CONFIG_SPIRAM_MODE_OCT=y`, `80 MHz`, auto-sized >= 8 MB), 16 MB QIO Flash (`partitions/v2/16m.csv`).
- **Display & LVGL:**
  - `240 × 320` IPS LCD (runtime-selectable JD9853 / GC9301 over `SPI3_HOST` @ 80 MHz, DMA auto).
  - LVGL `9.5.0` via `esp_lvgl_port` v`2.9.2`, `task_priority = 4`, `task_affinity = 1`, `double_buffer = true` (`240 × 30` internal DMA bounce strips), `1024 KB + 2560 KB` PSRAM TLSF pools, `2 MB` image cache.
  - Fonts: `font_noto_sans_basic_20_4`, `font_material_symbols_20_4`, `font_material_symbols_30_4`, `font_noto_emoji_30_4`, `lv_font_montserrat_{14,20,28,48}`.
- **Buttons (`main/boards/jiuchuan-s3-globy/jiuchuan_dev_board.cc`):**
  - `POWER` (`GPIO_NUM_3`, active high): short click (Play/Pause/Select/AI Talk), double click (`ToggleMainMenu()`), long press (Shutdown), triple click (Wi-Fi config).
  - `VOL+` (`GPIO_NUM_6`, active low): short click (Menu Up/Prev or Vol+8), long press (continuous Vol+ or Back/Exit in menus).
  - `VOL-` (`GPIO_NUM_7`, active low): short click (Menu Down/Next or Vol-8), long press (continuous Vol-).
- **Audio & AI:**
  - `AudioService` (`24 kHz`, 60 ms Opus frames, `AfeAudioEngine` wake word + AEC).
  - `AudioStreamPlayer` (`components/globy_media_player`) with `esp_audio_simple_dec` (MP3/AAC/FLAC/WAV) using `512 KB` PSRAM stream buffer.
  - Built-in OGG chimes (`OGG_SUCCESS`, `OGG_POPUP`, `OGG_BELL`/notifications) via `Application::PlaySound`.
  - `McpServer::GetInstance()` (`main/mcp_server.cc`) + `GlobyMcpTools::RegisterAll()` (`components/globy_mcp_tools`).
- **Existing Menu (`components/globy_idle_menu`):**
  - Main Menu 3×2 grid: `AI Talk`, `Music`, `Learn`, `Radio`, `Alarm`, `Setting`.
  - Currently `AI Talk` immediately starts Free Talk, while `Learn` holds 9 prompt-based AI games (`Fun Math`, `Quiz Time`, `Guess Word`, `ABC Spelling`, `Word Chain`, `Simon Says`, `Story Time`, `True or False`, `Roleplay Game`).

### 1.2 GLOBY Learn (`Cambrige Webapp` / `learn.globy.tech`)
- **Stack:** Next.js `16.4.5` (App Router), React `19.3.1`, TypeScript `6.0.3`, Supabase Postgres + Auth + RLS + Storage, EdgeTTS (`/api/tts` returning `audio/mpeg`), multi-provider AI (`gemini`, `groq`, `openrouter`, etc.).
- **Reusable Tables:** `students`, `lesson_catalog`, `lesson_contents`, `study_schedules`, `vocabulary_reviews`, `lesson_progress`, `speaking_progress`, `star_transactions`, `subscriptions`, `user_profiles`.
- **Gap Identified:** No IoT device-linking table or Bearer-token device API routes exist yet; existing APIs use cookie-based Supabase Auth (`@supabase/ssr`).

---

## 2. Target Architecture & Feature Design

### 2.1 Menu Structure (Preserving 3×2 Main Grid)
- **Main Menu:** `AI Talk`, `Music`, `Learn`, `Radio`, `Alarm`, `Setting` (unchanged 3×2 layout).
- **`AI Talk` Submenu (2 pages × 5 items):**
  - **Page 1:** `Free Talk`, `Guess Word`, `Word Chain`, `Fun Math`, `Quiz Time`
  - **Page 2:** `AI Tutor`, `Story Time`, `True or False`, `Roleplay Game`, `Back`
  - *(Removed `ABC Spelling` and `Simon Says`.)*
- **`Learn` Submenu (6 items — GLOBY Education Hub):**
  1. `Today` — Daily lesson & schedule summary from `learn.globy.tech`, with Voice AI launch.
  2. `Vocabulary` — Interactive flashcard viewer (Word, IPA, Meaning, Example, EdgeTTS playback, Needs Review toggle).
  3. `Speaking` — Speak & Shine guided outline & AI speaking practice.
  4. `Listening` — Lesson listening audio playback & AI comprehension check.
  5. `Focus` — Visual Focus Timer / Kids Pomodoro (`globy_focus`) with circular arc, presets (`15m`, `25m`, `45m`, `5m Break`), chime, and star reward sync.
  6. `Rewards` — Student level, star balance, completed lessons, and QR/PIN device linking when unpaired.

### 2.2 Components & Files to Add / Modify

#### Firmware (`xiaozhi-esp32-2.6.0-Globy`)
- **New Component `components/globy_focus/`:**
  - `CMakeLists.txt`, `include/globy_focus.h`, `src/globy_focus.cc`
  - Circular LVGL arc timer (`lv_arc`), presets (`15m`, `25m`, `45m`, `5m Break`), pause/resume/reset, NVS persistence (`focus:sessions`, `focus:minutes`), completion chime + star sync hook, MCP tools `self.focus.*`.
- **New Component `components/globy_learn/`:**
  - `CMakeLists.txt`, `include/globy_learn.h`, `src/globy_learn.cc`
  - HTTPS client (`esp_http_client` / `HttpClient`) to `https://learn.globy.tech/api/device/*` with NVS credentials (`learn:token`, `learn:student`, `learn:api_base`).
  - Cached PSRAM/NVS models for Today, Vocabulary, Speaking, Listening, Rewards, and Device Pairing (6-char code + QR URL).
  - LVGL views for each Learn section inside `idle_screen` / overlay container.
  - MCP tools `self.learn.*` (`get_today`, `get_vocabulary`, `mark_vocabulary`, `get_speaking`, `get_rewards`, `open_section`).
- **Modified Firmware Files:**
  - `components/globy_idle_menu/include/globy_menu_controller.h` & `src/globy_menu_controller.cc`: `AI Talk` 2-page picker, `Learn` 6-item hub routing to `globy_learn` and `globy_focus`.
  - `components/globy_idle_menu/include/idle_screen.h` & `src/idle_screen.cc`: Learn/Focus UI containers & button dispatch hooks.
  - `components/globy_mcp_tools/globy_mcp_tools.cc`: Register `self.focus.*` and `self.learn.*` MCP tools.
  - `main/CMakeLists.txt` / `components/globy_bridge/`: Wire `globy_focus` and `globy_learn` lifecycle, audio chime, TTS URL playback, and AI prompt launch.

#### GLOBY Learn Web/Backend (`Cambrige Webapp`)
- **New Migration:** `supabase/migrations/202612010001_iot_device_links.sql` (`device_links`, `device_pairing_codes`, `focus_sessions`, `star_transactions` `'focus_session'` source type).
- **New Helper:** `src/lib/device-auth.ts` (SHA-256 token hashing, Bearer token verification via `createSupabaseAdmin()`).
- **New API Routes:**
  - `src/app/api/device/pair/init/route.ts`
  - `src/app/api/device/pair/poll/route.ts`
  - `src/app/api/device/pair/claim/route.ts`
  - `src/app/api/device/today/route.ts`
  - `src/app/api/device/vocabulary/route.ts`
  - `src/app/api/device/vocabulary/review/route.ts`
  - `src/app/api/device/speaking/route.ts`
  - `src/app/api/device/listening/route.ts`
  - `src/app/api/device/rewards/route.ts`
  - `src/app/api/device/focus/route.ts`
- **New Web UI Page:** `src/app/link/page.tsx` (Parent pairing confirmation page for QR code / 6-char PIN).

---

## 3. Risks & Mitigations
1. **Internal SRAM Pressure / Task WDT:** HTTP sync requests to `learn.globy.tech` must run on a transient background task with PSRAM-allocated JSON buffers and never block LVGL (`lvgl_port`) or `Application::Run`.
2. **Audio Stream Conflict:** Before playing TTS audio (`Vocabulary` / `Listening`) or Focus chimes, `GlobyLearn` / `GlobyFocus` must stop active `AudioStreamPlayer` streams and ensure `DeviceState::kDeviceStateIdle`.
3. **Offline / Unpaired Graceful Degradation:** If Wi-Fi is offline or the speaker is not yet linked to a `learn.globy.tech` account, `Learn` must still work gracefully (offline cached data, Focus Timer works 100% offline, and Rewards/Today show a clear "Link Device" QR/PIN option).
4. **Regressions to Music / Radio / Settings:** Music, Radio, Alarm, and Settings menus remain untouched.

---

## 4. Rollback Plan
- Stable `v2.6.0` baseline is tagged and released on GitHub (`https://github.com/xuantam91/GlobyPro-FW/releases/tag/v2.6.0`, branch `v2.6.0-base`, commit `1c4bebb`).
- Any regression can be rolled back immediately via `git checkout v2.6.0` or flashing `Globy_Pro_v2.6.0_mac-plus-1_Full_0x0.bin`.
