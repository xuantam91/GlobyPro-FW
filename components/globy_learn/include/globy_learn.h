#pragma once

#include <esp_timer.h>
#include <lvgl.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace globy {

struct IGlobyHost;

class GlobyLearn {
public:
    enum class Section {
        None,
        Today,
        Vocabulary,
        Speaking,
        Presentation,
        Listening,
        Rewards,
        Pairing,
    };

    struct VocabItem {
        std::string word;
        std::string ipa;
        std::string part_of_speech;
        std::string meaning;
        std::string example;
        std::string example_translation;
        bool needs_review = false;
    };

    struct TodayData {
        bool loaded = false;
        std::string student_name = "Learner";
        std::string level = "A1";
        int stars = 0;
        int completed_lessons = 0;
        std::string lesson_id;
        std::string lesson_title = "Unit 1: Greetings";
        int week = 1;
        int session = 1;
        bool scheduled_today = true;
        std::string summary = "Ready to learn English with GLOBY!";
    };

    struct SpeakingData {
        bool loaded = false;
        std::string lesson_id;
        std::string title = "Introduce Yourself";
        std::string level = "A1";
        std::string opening;
        std::vector<std::string> key_points;
        std::string closing;
        int steps_done = 0;
    };

    struct LessonSpeakingData {
        bool loaded = false;
        std::string lesson_id = "a1-w01-s1";
        std::string title = "Meeting New Friends";
        std::string prompt = "Talk about yourself and greet a new friend.";
        std::vector<std::string> questions = {
            "What is your name and how old are you?",
            "What do you like doing after school?",
        };
    };

    struct ListeningData {
        bool loaded = false;
        std::string lesson_id;
        std::string title = "Daily Listening";
        std::string transcript = "Hello! My name is Globy. I love learning English every day.";
        std::string question = "What does Globy love doing every day?";
    };

    static GlobyLearn& GetInstance();

    void Initialize(IGlobyHost* host);

    // UI Overlay & Guided Practice
    bool OpenSection(Section section);
    std::string StepVocabulary(int delta);
    bool StartGuidedPractice(Section mode);
    void OnDeviceStateChanged(int new_state);
    void OnAiSpeechText(const std::string& text);
    void OnUserSpeechText(const std::string& text);
    void CloseOverlay();
    bool IsOverlayVisible() const { return overlay_visible_; }
    Section GetActiveSection() const { return active_section_; }

    // Button handlers when overlay is visible
    bool OnPowerClick();
    bool OnPowerDoubleClick();
    bool OnVolumeClick(int direction);
    bool OnVolumeLongPress(int direction);

    // Sync & Device Pairing
    bool IsLinked() const;
    void SyncAllAsync();
    void ReportFocusCompletedAsync(int minutes);
    bool MarkVocabularyReview(const std::string& word, bool needs_review);
    bool SubmitVocabResult(const std::string& word, int score,
                           const std::string& comment, bool needs_review);
    bool SubmitSpeakingResult(const std::string& lesson_id, int score,
                              const std::string& comment, bool completed);
    bool SubmitPresentationResult(const std::string& lesson_id, int score,
                                  const std::string& comment, bool completed);
    bool StartPairingAsync();
    void UnlinkDevice();
    void DisconnectRemoteAndUnlinkAsync();

    // JSON accessors for MCP tools
    std::string GetTodayJson();
    std::string GetVocabularyJson();
    std::string GetSpeakingJson();
    std::string GetPresentationJson();
    std::string GetRewardsJson();

private:
    GlobyLearn() = default;
    ~GlobyLearn();

    void CreateUi();
    void DestroyUi();
    void RenderUi();
    void RenderEmbeddedQrLocked(const std::string& url);
    std::string ComputeFixedPairCode(std::string* out_qr_url = nullptr) const;
    void LoadFromNvs();
    void SeedOfflineDefaults();

    std::string GetApiBaseUrl() const;
    std::string GetDeviceToken() const;
    std::string HttpRequest(const std::string& method, const std::string& path,
                            const std::string& body = "", bool use_auth = true,
                            int* out_status = nullptr);

    void FetchTodaySync();
    void FetchVocabularySync();
    void FetchSpeakingSync();
    void FetchListeningSync();
    void FetchRewardsSync();
    void PollPairingTick();
    bool LaunchGuidedPracticePrompt(Section mode);

    static void PairPollTimerCb(void* arg);
    static void PulseTimerCb(lv_timer_t* timer);

    IGlobyHost* host_ = nullptr;
    mutable std::mutex data_mutex_;

    std::atomic<Section> active_section_{Section::None};
    std::atomic<bool> overlay_visible_{false};
    std::atomic<bool> is_syncing_{false};
    std::atomic<int> device_state_{3};
    std::atomic<uint32_t> link_generation_{0};
    std::string last_error_;

    TodayData today_;
    std::string vocab_lesson_id_;
    std::vector<VocabItem> vocab_list_;
    bool vocab_loaded_ = false;
    int vocab_index_ = 0;
    bool vocab_show_sentence_ = false;
    std::string last_user_speech_;
    bool has_last_score_ = false;
    int last_score_ = 0;
    bool pulse_on_ = false;
    SpeakingData speaking_;
    LessonSpeakingData lesson_speaking_;
    int speaking_slide_ = 0;
    int profile_action_index_ = 0; // 0: Stars/Name, 1: Link (QR+Code), 2: Disconnect
    bool disconnect_confirm_ = false;
    ListeningData listening_;
    std::string rewards_summary_ = "Keep learning to earn stars!";

    // Pairing state
    std::string pair_code_;
    std::string pair_qr_url_;
    esp_timer_handle_t pair_poll_timer_ = nullptr;
    std::atomic<bool> pair_polling_{false};

    // LVGL widgets
    lv_obj_t* overlay_ = nullptr;
    lv_obj_t* header_label_ = nullptr;
    lv_obj_t* badge_label_ = nullptr;
    lv_obj_t* card_ = nullptr;
    lv_obj_t* icon_circle_ = nullptr;
    lv_obj_t* hero_icon_label_ = nullptr;
    lv_obj_t* scroll_box_ = nullptr;
    lv_obj_t* main_title_label_ = nullptr;
    lv_obj_t* ipa_label_ = nullptr;
    lv_obj_t* sub_label_ = nullptr;
    lv_obj_t* body_label_ = nullptr;
    lv_obj_t* stt_label_ = nullptr;
    lv_obj_t* status_pill_ = nullptr;
    lv_obj_t* status_pill_label_ = nullptr;
    lv_obj_t* hint_label_ = nullptr;
    lv_obj_t* link_qr_canvas_ = nullptr;
    void* link_qr_buf_ = nullptr;
    std::string link_qr_rendered_url_;
    lv_timer_t* pulse_timer_ = nullptr;
};

} // namespace globy
