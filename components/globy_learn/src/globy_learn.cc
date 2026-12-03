#include "globy_learn.h"
#include "globy_host_if.h"
#include "qrcode_display.h"

#include <cJSON.h>
#include <material_symbols.h>
#include <qrcode.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>

static const char* TAG = "GlobyLearn";

namespace globy {

namespace {
constexpr const char* kDefaultApiBase = "https://learn.globy.tech";
} // namespace

GlobyLearn& GlobyLearn::GetInstance() {
    static GlobyLearn instance;
    return instance;
}

GlobyLearn::~GlobyLearn() {
    if (pair_poll_timer_) {
        esp_timer_stop(pair_poll_timer_);
        esp_timer_delete(pair_poll_timer_);
        pair_poll_timer_ = nullptr;
    }
    DestroyUi();
}

void GlobyLearn::Initialize(IGlobyHost* host) {
    host_ = host;
    SeedOfflineDefaults();
    LoadFromNvs();
    if (!pair_poll_timer_) {
        esp_timer_create_args_t args = {};
        args.callback = &GlobyLearn::PairPollTimerCb;
        args.arg = this;
        args.name = "globy_pair";
        esp_timer_create(&args, &pair_poll_timer_);
    }
    ESP_LOGI(TAG, "GlobyLearn initialized (linked=%d)", IsLinked() ? 1 : 0);
}

void GlobyLearn::SeedOfflineDefaults() {
    struct RawVocab {
        const char* word;
        const char* ipa;
        const char* pos;
        const char* meaning_vi;
        const char* example;
        const char* example_vi;
    };
    struct RawTopic {
        const char* id;
        const char* title;
        const char* level;
        const char* opening;
        const char* p1;
        const char* p2;
        const char* p3;
        const char* closing;
        const char* prompt;
        const char* q1;
        const char* q2;
        const char* q3;
    };

    static constexpr std::array<RawVocab, 30> kVocabPool = {{
        {"apple", "/ˈæp.əl/", "noun", "Quả táo", "I eat a red apple every morning.", "Tôi ăn một quả táo đỏ mỗi sáng."},
        {"friend", "/frend/", "noun", "Bạn bè", "Globy is my best learning friend.", "Globy là người bạn học tập tốt nhất của tôi."},
        {"smile", "/smaɪl/", "verb", "Cười tươi", "Smile and say hello to everyone!", "Hãy mỉm cười và chào mọi người!"},
        {"learn", "/lɜːrn/", "verb", "Học tập", "Little learners have big futures!", "Những bạn nhỏ ham học có tương lai lớn!"},
        {"star", "/stɑːr/", "noun", "Ngôi sao", "You earned a gold star today!", "Hôm nay bạn đã đạt được một ngôi sao vàng!"},
        {"adventure", "/ədˈven.tʃər/", "noun", "Cuộc phiêu lưu", "Reading a book is a fun adventure.", "Đọc sách là một cuộc phiêu lưu thú vị."},
        {"brave", "/breɪv/", "adj", "Dũng cảm", "Be brave when you speak English!", "Hãy dũng cảm khi nói tiếng Anh nhé!"},
        {"cloud", "/klaʊd/", "noun", "Đám mây", "Look at the white clouds in the sky.", "Hãy nhìn những đám mây trắng trên bầu trời."},
        {"curious", "/ˈkjʊə.ri.əs/", "adj", "Tò mò, ham hiểu biết", "Curious kids ask great questions.", "Trẻ em ham hiểu biết luôn đặt câu hỏi hay."},
        {"dolphin", "/ˈdɒl.fɪn/", "noun", "Cá heo", "A dolphin can jump high above the waves.", "Cá heo có thể nhảy cao trên mặt sóng."},
        {"energy", "/ˈen.ə.dʒi/", "noun", "Năng lượng", "Fruit gives us energy to play and study.", "Trái cây cho chúng ta năng lượng để vui chơi và học."},
        {"forest", "/ˈfɒr.ɪst/", "noun", "Khu rừng", "Many birds sing in the green forest.", "Nhiều loài chim hót trong khu rừng xanh."},
        {"gentle", "/ˈdʒen.təl/", "adj", "Dịu dàng, nhẹ nhàng", "Be gentle with little animals.", "Hãy nhẹ nhàng với các loài vật nhỏ."},
        {"habitat", "/ˈhæb.ɪ.tæt/", "noun", "Môi trường sống", "The ocean is a habitat for sea turtles.", "Đại dương là môi trường sống của rùa biển."},
        {"imagine", "/ɪˈmædʒ.ɪn/", "verb", "Tưởng tượng", "Imagine flying to the moon in a rocket!", "Hãy tưởng tượng bay lên mặt trăng bằng tên lửa!"},
        {"journey", "/ˈdʒɜː.ni/", "noun", "Hành trình", "Every day is a new learning journey.", "Mỗi ngày là một hành trình học tập mới."},
        {"kindness", "/ˈkaɪnd.nəs/", "noun", "Lòng tốt", "Sharing toys shows kindness to friends.", "Chia sẻ đồ chơi thể hiện lòng tốt với bạn bè."},
        {"library", "/ˈlaɪ.brər.i/", "noun", "Thư viện", "We read picture books in the library.", "Chúng tôi đọc sách tranh ở thư viện."},
        {"morning", "/ˈmɔː.nɪŋ/", "noun", "Buổi sáng", "I brush my teeth every morning.", "Tôi đánh răng mỗi buổi sáng."},
        {"nature", "/ˈneɪ.tʃər/", "noun", "Thiên nhiên", "Trees and flowers make nature beautiful.", "Cây cối và hoa làm thiên nhiên thêm đẹp."},
        {"ocean", "/ˈəʊ.ʃən/", "noun", "Đại dương", "The blue ocean is very deep and wide.", "Đại dương xanh rất sâu và rộng lớn."},
        {"planet", "/ˈplæn.ɪt/", "noun", "Hành tinh", "Earth is our wonderful green planet.", "Trái Đất là hành tinh xanh tuyệt vời của chúng ta."},
        {"question", "/ˈkwes.tʃən/", "noun", "Câu hỏi", "Raise your hand if you have a question.", "Hãy giơ tay nếu bạn có câu hỏi."},
        {"rainbow", "/ˈreɪn.bəʊ/", "noun", "Cầu vồng", "A colorful rainbow appears after the rain.", "Cầu vồng rực rỡ xuất hiện sau cơn mưa."},
        {"science", "/ˈsaɪ.əns/", "noun", "Khoa học", "Science helps us understand how things work.", "Khoa học giúp ta hiểu mọi vật hoạt động thế nào."},
        {"treasure", "/ˈtreʒ.ər/", "noun", "Kho báu", "Good books are a real treasure.", "Sách hay là một kho báu thực sự."},
        {"umbrella", "/ʌmˈbrel.ə/", "noun", "Cái ô, dù", "Take an umbrella when it rains.", "Hãy mang theo ô khi trời mưa."},
        {"village", "/ˈvɪl.ɪdʒ/", "noun", "Ngôi làng", "My grandparents live in a quiet village.", "Ông bà tôi sống ở một ngôi làng yên bình."},
        {"wonder", "/ˈwʌn.dər/", "noun", "Điều kỳ diệu", "The night sky is full of wonder.", "Bầu trời đêm chứa đầy điều kỳ diệu."},
        {"harmony", "/ˈhɑː.mə.ni/", "noun", "Sự hòa hợp", "People and nature can live in harmony.", "Con người và thiên nhiên có thể sống hòa hợp."},
    }};

    static constexpr std::array<RawTopic, 24> kTopicsPool = {{
        {"off_1", "Introduce Yourself", "A1", "Hello everyone! Today I want to tell you about myself.",
         "My name is ... and I live in Vietnam.", "My favorite hobby is reading and listening to music.",
         "I practice English with Globy every day!", "Thank you for listening to me!",
         "Introduce yourself in 3-4 simple sentences.", "What is your name?", "How old are you?", "What hobby do you like?"},
        {"off_2", "My Favorite Animal", "A1", "Hi friends! Let's talk about my favorite animal.",
         "I really love cute dogs and playful cats.", "They have soft fur and bright eyes.",
         "I like feeding them and playing together.", "Animals make our world so happy!",
         "Describe your favorite animal and why you like it.", "What animal do you love most?", "What color is it?", "What does it like to eat?"},
        {"off_3", "My Best Friend", "A1", "Hello! Today I am talking about my best friend.",
         "We go to the same school and sit near each other.", "We love playing games and drawing pictures.",
         "My friend is very kind and always helps me.", "I am lucky to have such a great friend!",
         "Talk about your best friend at school.", "Who is your best friend?", "What do you do together?", "Why is your friend special?"},
        {"off_4", "My Happy Family", "A1", "Good day everyone! I love my family very much.",
         "There are four people in my family.", "On weekends, we cook and watch movies together.",
         "My parents always encourage me to learn.", "Family is the warmest place in the world!",
         "Share about your family members.", "How many people are in your family?", "What do you do together?", "Who cooks the best food?"},
        {"off_5", "My School Day", "A1", "Hello! Let me share about my day at school.",
         "In the morning, I pack my bag and walk to class.", "My favorite subject is English because it is fun.",
         "At break time, I play with my classmates.", "I always learn something new at school!",
         "Describe what you do on a normal school day.", "What time do you go to school?", "What is your favorite subject?", "What do you do at break time?"},
        {"off_6", "My Favorite Food", "A1", "Hi everyone! Today's topic is yummy food!",
         "My favorite dish is warm noodle soup.", "I also love sweet fruits like mango and banana.",
         "Healthy food helps me grow strong and tall.", "What delicious food do you like today?",
         "Talk about your favorite meal or fruit.", "What food do you like best?", "Who makes it for you?", "What fruit do you eat every day?"},
        {"off_7", "A Rainy Day", "A1", "Hello friends! Listen to the rain outside.",
         "When it rains, the trees look fresh and green.", "I stay inside, drink warm milk, and read books.",
         "Sometimes a bright rainbow appears afterwards.", "Rainy days can be cozy and peaceful!",
         "Tell us what you like doing on a rainy day.", "Do you like rainy days?", "What do you wear in the rain?", "What do you do indoors?"},
        {"off_8", "My Dream Job", "A2", "Hi everyone! When I grow up, I have a big dream.",
         "I want to be an astronaut or a scientist.", "I want to explore space and help people on Earth.",
         "Studying English and science will help me reach my goal.", "Dream big and work hard every day!",
         "Share what job you want in the future.", "What do you want to be?", "Why do you like that job?", "How can you prepare for it?"},
        {"off_9", "Morning Routine", "A1", "Good morning! Here is how I start my day.",
         "I wake up early, brush my teeth, and wash my face.", "Then I eat a healthy breakfast with my family.",
         "After that, I feel ready and full of energy.", "A good morning makes a wonderful day!",
         "Describe your morning routine before school.", "What time do you wake up?", "What do you eat for breakfast?", "How do you feel in the morning?"},
        {"off_10", "My Favorite Season", "A1", "Hello! My favorite season of the year is spring.",
         "The weather is cool, sunny, and full of flowers.", "Birds sing happily in the green parks.",
         "I love riding my bicycle outside in spring.", "Every season brings its own special joy!",
         "Talk about your favorite season and weather.", "Which season do you like best?", "What is the weather like?", "What outdoor activity do you do?"},
        {"off_11", "Space Adventure", "A2", "Hi explorers! Let's imagine a trip to space.",
         "Our planet Earth looks like a blue marble from above.", "We can visit the Moon and count shining stars.",
         "Astronauts float gently inside their spaceship.", "Space is full of amazing mysteries!",
         "Imagine you are an astronaut visiting space.", "Would you like to visit the Moon?", "What would you see in space?", "What color is Earth from space?"},
        {"off_12", "Ocean Animals", "A2", "Hello everyone! Welcome under the deep blue sea.",
         "Friendly dolphins, colorful fish, and sea turtles live there.", "Coral reefs look like underwater gardens.",
         "We must keep the ocean clean so animals stay safe.", "Let's protect our oceans together!",
         "Talk about sea creatures living in the ocean.", "Name two ocean animals.", "What do coral reefs look like?", "How can we keep the ocean clean?"},
        {"off_13", "My Favorite Toy", "A1", "Hi friends! Let me show you my favorite toy.",
         "It is a cool robot that can light up and talk.", "I play with it after I finish my homework.",
         "I always put my toys away neatly before bed.", "Taking care of toys keeps them like new!",
         "Describe a toy you love playing with.", "What is your favorite toy?", "When do you play with it?", "Where do you keep your toys?"},
        {"off_14", "Healthy Habits", "A2", "Hello! Staying healthy makes us feel great.",
         "I drink plenty of water and eat green vegetables.", "I also exercise and sleep early every night.",
         "Healthy habits help our body and brain stay sharp.", "Let's build good habits every single day!",
         "Share 3 healthy habits you practice.", "How much water do you drink?", "What sport or exercise do you do?", "What time do you go to sleep?"},
        {"off_15", "Weekend Fun", "A1", "Hi everyone! I always look forward to the weekend.",
         "On Saturday, I visit my grandparents in the countryside.",
         "On Sunday, I play soccer in the park with friends.",
         "I also help my family clean up and read a story.",
         "Weekends give me time to rest and have fun!",
         "Tell us what you usually do on weekends.", "Where do you go on Saturday?", "Who do you play with?", "Do you enjoy your weekends?"},
        {"off_16", "A Trip to the Zoo", "A1", "Hello! Last month I visited a big zoo.",
         "I saw tall giraffes, funny monkeys, and big elephants.",
         "The monkeys were swinging quickly from tree to tree.",
         "We took lots of photos and learned about wild animals.",
         "It was an unforgettable day with my family!",
         "Describe a fun visit to the zoo.", "Which zoo animal did you like best?", "What were the monkeys doing?", "Who went to the zoo with you?"},
        {"off_17", "Helping at Home", "A1", "Hi friends! I like helping my parents at home.",
         "I water the plants and tidy up my desk.", "Sometimes I help set the table before dinner.",
         "I also fold my clothes neatly every afternoon.",
         "Helping others makes everyone in the house smile!",
         "Talk about how you help your family at home.", "What chore do you do at home?", "How do your parents feel?", "Do you tidy your own room?"},
        {"off_18", "Sports I Love", "A1", "Hello everyone! Playing sports is super fun.",
         "My favorite sport is swimming because it keeps me cool.",
         "I also enjoy riding my bike and playing badminton.",
         "Playing outside every day keeps my body healthy.",
         "Sports teach us teamwork and make us stronger!",
         "Talk about a sport you enjoy playing.", "What sport do you like?", "Who do you play with?", "Why is sport good for you?"},
        {"off_19", "My Favorite Book", "A2", "Hi! Reading books is one of my favorite things.",
         "I love adventure stories with brave young heroes.",
         "Books teach me new English words and cool ideas.",
         "I like sharing my favorite stories with my friends.",
         "Reading before bedtime helps me dream peacefully!",
         "Share about a book or story you like.", "What kind of stories do you like?", "What did you learn from the book?", "When do you usually read?"},
        {"off_20", "Protecting Nature", "A2", "Hello everyone! Our Earth needs our care.",
         "We can plant more trees and save electricity at home.",
         "Always put trash in the bin and recycle plastic.",
         "Turning off unused lights helps protect our planet.",
         "Small actions every day make a huge difference!",
         "Explain how kids can protect nature.", "Why should we plant trees?", "Where should we put trash?", "How can you save water at home?"},
        {"off_21", "My Birthday Party", "A1", "Hi friends! My birthday is my favorite day!",
         "My family bakes a sweet cake with bright candles.",
         "My friends come over to sing, laugh, and play games.",
         "We open gifts and take happy photos together.",
         "I feel so thankful for all the love and wishes!",
         "Describe a happy birthday celebration.", "When is your birthday?", "What kind of cake do you like?", "Who celebrates with you?"},
        {"off_22", "Colors Around Us", "A1", "Hello! Look around at all the bright colors.",
         "The sky is blue, the grass is green, and the sun is gold.",
         "My favorite color is sky blue because it feels calm.",
         "Flowers bloom in red, pink, and purple everywhere.",
         "Colors make our paintings and clothes look cheerful!",
         "Talk about your favorite colors in nature.", "What is your favorite color?", "What things have that color?", "What color is the sky today?"},
        {"off_23", "Robots and Future", "A2", "Hi everyone! Today let's talk about smart robots.",
         "Robots can help us clean rooms and practice English.",
         "In the future, robots might even help explore Mars!",
         "Students can learn coding to build helpful machines.",
         "Using technology wisely makes life easier and more fun.",
         "Share what you think about smart robots.", "How can a robot help you?", "Would you like a robot friend?", "What can you teach a robot?"},
        {"off_24", "Music and Joy", "A1", "Hello! Music makes every day brighter.",
         "I love singing cheerful English songs in the afternoon.",
         "Listening to soft music helps me relax and focus.",
         "Sometimes I clap along to the happy rhythm.",
         "Music brings people together all around the world!",
         "Tell us about your favorite music or song.", "Do you like singing songs?", "When do you listen to music?", "How does music make you feel?"},
    }};

    std::lock_guard<std::mutex> lock(data_mutex_);
    if (vocab_list_.empty()) {
        std::array<int, 30> idx{};
        for (int i = 0; i < 30; ++i) idx[i] = i;
        for (int i = 29; i > 0; --i) {
            int j = static_cast<int>(esp_random() % static_cast<uint32_t>(i + 1));
            std::swap(idx[i], idx[j]);
        }
        vocab_list_.reserve(20);
        for (int i = 0; i < 20; ++i) {
            const auto& v = kVocabPool[idx[i]];
            vocab_list_.push_back({v.word, v.ipa, v.pos, v.meaning_vi, v.example, v.example_vi, false});
        }
        vocab_index_ = 0;
    }

    if (speaking_.key_points.empty()) {
        const int p_idx = static_cast<int>(esp_random() % kTopicsPool.size());
        int s_idx = static_cast<int>(esp_random() % kTopicsPool.size());
        if (s_idx == p_idx) {
            s_idx = (p_idx + 1) % static_cast<int>(kTopicsPool.size());
        }

        const auto& pt = kTopicsPool[p_idx];
        speaking_.lesson_id = pt.id;
        speaking_.title = pt.title;
        speaking_.level = pt.level;
        speaking_.opening = pt.opening;
        speaking_.key_points = {pt.p1, pt.p2, pt.p3};
        speaking_.closing = pt.closing;
        speaking_.loaded = true;
        speaking_slide_ = 0;

        const auto& st = kTopicsPool[s_idx];
        lesson_speaking_.lesson_id = st.id;
        lesson_speaking_.title = st.title;
        lesson_speaking_.prompt = st.prompt;
        lesson_speaking_.questions = {st.q1, st.q2, st.q3};
        lesson_speaking_.loaded = true;
    }
}

void GlobyLearn::LoadFromNvs() {
    if (!host_) return;
    std::lock_guard<std::mutex> lock(data_mutex_);
    std::string sname = host_->GetSettingsString("learn", "student_name", "");
    if (!sname.empty()) today_.student_name = sname;
    std::string lvl = host_->GetSettingsString("learn", "student_level", "");
    if (!lvl.empty()) today_.level = lvl;
    today_.stars = host_->GetSettingsInt("learn", "stars", 0);
}

std::string GlobyLearn::GetApiBaseUrl() const {
    if (!host_) return kDefaultApiBase;
    std::string url = host_->GetSettingsString("learn", "api_base", kDefaultApiBase);
    if (url.empty()) url = kDefaultApiBase;
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

std::string GlobyLearn::GetDeviceToken() const {
    if (!host_) return "";
    return host_->GetSettingsString("learn", "device_token", "");
}

bool GlobyLearn::IsLinked() const {
    return !GetDeviceToken().empty();
}

std::string GlobyLearn::HttpRequest(const std::string& method, const std::string& path,
                                    const std::string& body, bool use_auth, int* out_status) {
    if (out_status) *out_status = 0;
    if (host_ && !host_->IsDeviceIdle() && path.find("/result") == std::string::npos &&
        path.find("/focus") == std::string::npos) {
        return "";
    }
    if (host_) host_->SetWifiPerformance(true);

    std::string url = GetApiBaseUrl() + path;
    std::string resp;

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = 4000;
    cfg.user_agent = "Globy-Speaker/2.6";
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 1024;
    if (url.rfind("https://", 0) == 0) {
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
    }

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        if (host_ && host_->IsDeviceIdle()) {
            host_->SetWifiPerformance(false);
        }
        return resp;
    }

    if (method == "POST") {
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_header(client, "Content-Type", "application/json");
    } else {
        esp_http_client_set_method(client, HTTP_METHOD_GET);
    }

    if (use_auth) {
        std::string tok = GetDeviceToken();
        if (!tok.empty()) {
            std::string auth = "Bearer " + tok;
            esp_http_client_set_header(client, "Authorization", auth.c_str());
        }
    }

    const int write_len = (method == "POST") ? static_cast<int>(body.size()) : 0;
    esp_err_t err = esp_http_client_open(client, write_len);
    if (err == ESP_OK) {
        if (write_len > 0) {
            esp_http_client_write(client, body.c_str(), write_len);
        }
        esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (out_status) *out_status = status;

        char buf[1024];
        int rlen = 0;
        while ((rlen = esp_http_client_read(client, buf, sizeof(buf))) > 0) {
            if (resp.size() + rlen > 32768) break;
            resp.append(buf, rlen);
        }
        ESP_LOGI(TAG, "%s %s -> status=%d len=%zu", method.c_str(), path.c_str(), status, resp.size());
    } else {
        ESP_LOGW(TAG, "%s %s open failed: %s", method.c_str(), path.c_str(), esp_err_to_name(err));
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (host_ && host_->IsDeviceIdle()) {
        host_->SetWifiPerformance(false);
    }
    return resp;
}

void GlobyLearn::FetchTodaySync() {
    if (!IsLinked()) return;
    const uint32_t gen = link_generation_.load();
    int status = 0;
    std::string raw = HttpRequest("GET", "/api/device/today", "", true, &status);
    if (status != 200 || raw.empty() || gen != link_generation_.load()) return;

    cJSON* root = cJSON_Parse(raw.c_str());
    if (!root) return;

    std::lock_guard<std::mutex> lock(data_mutex_);
    if (gen != link_generation_.load()) { cJSON_Delete(root); return; }
    if (cJSON* st = cJSON_GetObjectItem(root, "student")) {
        if (cJSON* n = cJSON_GetObjectItem(st, "nickname"); cJSON_IsString(n)) {
            today_.student_name = n->valuestring;
            if (host_) host_->SetSettingsString("learn", "student_name", today_.student_name);
        }
        if (cJSON* l = cJSON_GetObjectItem(st, "level"); cJSON_IsString(l)) {
            today_.level = l->valuestring;
            if (host_) host_->SetSettingsString("learn", "student_level", today_.level);
        }
        if (cJSON* s = cJSON_GetObjectItem(st, "stars"); cJSON_IsNumber(s)) {
            today_.stars = s->valueint;
            if (host_) host_->SetSettingsInt("learn", "stars", today_.stars);
        }
        if (cJSON* c = cJSON_GetObjectItem(st, "completedLessons"); cJSON_IsNumber(c)) {
            today_.completed_lessons = c->valueint;
        }
    }
    if (cJSON* nl = cJSON_GetObjectItem(root, "nextLesson")) {
        if (cJSON* id = cJSON_GetObjectItem(nl, "id"); cJSON_IsString(id)) today_.lesson_id = id->valuestring;
        if (cJSON* t = cJSON_GetObjectItem(nl, "title"); cJSON_IsString(t)) today_.lesson_title = t->valuestring;
        if (cJSON* w = cJSON_GetObjectItem(nl, "week"); cJSON_IsNumber(w)) today_.week = w->valueint;
        if (cJSON* ss = cJSON_GetObjectItem(nl, "session"); cJSON_IsNumber(ss)) today_.session = ss->valueint;
    }
    if (cJSON* sum = cJSON_GetObjectItem(root, "summary"); cJSON_IsString(sum)) {
        today_.summary = sum->valuestring;
    }
    today_.loaded = true;
    cJSON_Delete(root);
}

void GlobyLearn::FetchVocabularySync() {
    if (!IsLinked()) return;
    const uint32_t gen = link_generation_.load();
    int status = 0;
    std::string path = "/api/device/vocabulary";
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        if (!today_.lesson_id.empty()) {
            path += "?lessonId=" + today_.lesson_id;
        }
    }
    std::string raw = HttpRequest("GET", path, "", true, &status);
    if (status != 200 || raw.empty() || gen != link_generation_.load()) return;

    cJSON* root = cJSON_Parse(raw.c_str());
    if (!root) return;

    std::string fetched_lesson_id;
    if (cJSON* lid = cJSON_GetObjectItem(root, "lessonId"); cJSON_IsString(lid)) {
        fetched_lesson_id = lid->valuestring;
    }

    cJSON* items = cJSON_GetObjectItem(root, "items");
    if (cJSON_IsArray(items) && cJSON_GetArraySize(items) > 0) {
        std::vector<VocabItem> parsed;
        cJSON* el = nullptr;
        cJSON_ArrayForEach(el, items) {
            VocabItem v;
            if (cJSON* f = cJSON_GetObjectItem(el, "word"); cJSON_IsString(f)) v.word = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "ipa"); cJSON_IsString(f)) v.ipa = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "partOfSpeech"); cJSON_IsString(f)) v.part_of_speech = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "meaning"); cJSON_IsString(f)) v.meaning = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "example"); cJSON_IsString(f)) v.example = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "exampleTranslation"); cJSON_IsString(f)) v.example_translation = f->valuestring;
            if (cJSON* f = cJSON_GetObjectItem(el, "needsReview"); cJSON_IsBool(f)) v.needs_review = cJSON_IsTrue(f);
            if (!v.word.empty()) parsed.push_back(std::move(v));
        }
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            if (gen != link_generation_.load()) { cJSON_Delete(root); return; }
            if (!fetched_lesson_id.empty()) vocab_lesson_id_ = fetched_lesson_id;
            vocab_list_ = std::move(parsed);
            vocab_loaded_ = true;
            vocab_index_ = 0;
            vocab_show_sentence_ = false;
            last_user_speech_.clear();
        }
    }
    cJSON_Delete(root);
}

void GlobyLearn::FetchSpeakingSync() {
    if (!IsLinked()) return;
    const uint32_t gen = link_generation_.load();
    int status = 0;
    std::string raw = HttpRequest("GET", "/api/device/speaking", "", true, &status);
    if (status != 200 || raw.empty() || gen != link_generation_.load()) return;

    cJSON* root = cJSON_Parse(raw.c_str());
    if (!root) return;

    std::lock_guard<std::mutex> lock(data_mutex_);
    if (gen != link_generation_.load()) { cJSON_Delete(root); return; }
    if (cJSON* f = cJSON_GetObjectItem(root, "lessonId"); cJSON_IsString(f)) speaking_.lesson_id = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "title"); cJSON_IsString(f)) speaking_.title = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "level"); cJSON_IsString(f)) speaking_.level = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "stepsDone"); cJSON_IsNumber(f)) speaking_.steps_done = f->valueint;
    if (cJSON* ol = cJSON_GetObjectItem(root, "outline")) {
        if (cJSON* f = cJSON_GetObjectItem(ol, "opening"); cJSON_IsString(f)) speaking_.opening = f->valuestring;
        if (cJSON* f = cJSON_GetObjectItem(ol, "closing"); cJSON_IsString(f)) speaking_.closing = f->valuestring;
        if (cJSON* kp = cJSON_GetObjectItem(ol, "keyPoints"); cJSON_IsArray(kp)) {
            speaking_.key_points.clear();
            cJSON* pt = nullptr;
            cJSON_ArrayForEach(pt, kp) {
                if (cJSON_IsString(pt)) speaking_.key_points.emplace_back(pt->valuestring);
            }
        }
    }
    speaking_.loaded = true;
    speaking_slide_ = 0;

    if (cJSON* ls = cJSON_GetObjectItem(root, "lessonSpeaking")) {
        if (cJSON* f = cJSON_GetObjectItem(ls, "lessonId"); cJSON_IsString(f)) lesson_speaking_.lesson_id = f->valuestring;
        if (cJSON* f = cJSON_GetObjectItem(ls, "title"); cJSON_IsString(f)) lesson_speaking_.title = f->valuestring;
        if (cJSON* f = cJSON_GetObjectItem(ls, "prompt"); cJSON_IsString(f)) lesson_speaking_.prompt = f->valuestring;
        if (cJSON* qs = cJSON_GetObjectItem(ls, "questions"); cJSON_IsArray(qs)) {
            lesson_speaking_.questions.clear();
            cJSON* q = nullptr;
            cJSON_ArrayForEach(q, qs) {
                if (cJSON_IsString(q)) lesson_speaking_.questions.emplace_back(q->valuestring);
            }
        }
        lesson_speaking_.loaded = true;
    }
    cJSON_Delete(root);
}

void GlobyLearn::FetchListeningSync() {
    if (!IsLinked()) return;
    int status = 0;
    std::string raw = HttpRequest("GET", "/api/device/listening", "", true, &status);
    if (status != 200 || raw.empty()) return;

    cJSON* root = cJSON_Parse(raw.c_str());
    if (!root) return;

    std::lock_guard<std::mutex> lock(data_mutex_);
    if (cJSON* f = cJSON_GetObjectItem(root, "lessonId"); cJSON_IsString(f)) listening_.lesson_id = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "title"); cJSON_IsString(f)) listening_.title = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "transcript"); cJSON_IsString(f)) listening_.transcript = f->valuestring;
    if (cJSON* f = cJSON_GetObjectItem(root, "question"); cJSON_IsString(f)) listening_.question = f->valuestring;
    listening_.loaded = true;
    cJSON_Delete(root);
}

void GlobyLearn::FetchRewardsSync() {
    if (!IsLinked()) return;
    int status = 0;
    std::string raw = HttpRequest("GET", "/api/device/rewards", "", true, &status);
    if (status != 200 || raw.empty()) return;

    cJSON* root = cJSON_Parse(raw.c_str());
    if (!root) return;

    std::lock_guard<std::mutex> lock(data_mutex_);
    if (cJSON* f = cJSON_GetObjectItem(root, "stars"); cJSON_IsNumber(f)) {
        today_.stars = f->valueint;
        if (host_) host_->SetSettingsInt("learn", "stars", today_.stars);
    }
    if (cJSON* f = cJSON_GetObjectItem(root, "completedLessons"); cJSON_IsNumber(f)) {
        today_.completed_lessons = f->valueint;
    }
    if (cJSON* f = cJSON_GetObjectItem(root, "summary"); cJSON_IsString(f)) {
        rewards_summary_ = f->valuestring;
    }
    cJSON_Delete(root);
}

void GlobyLearn::SyncAllAsync() {
    if (is_syncing_.exchange(true)) return;
    if (!host_ || host_->IsOfflineMode() || !IsLinked()) {
        is_syncing_ = false;
        return;
    }
    if (xTaskCreate([](void* arg) {
        auto* self = static_cast<GlobyLearn*>(arg);
        self->FetchTodaySync();
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(self->data_mutex_);
            ok = self->today_.loaded;
        }
        if (ok) {
            self->FetchVocabularySync();
            self->FetchSpeakingSync();
        }
        self->is_syncing_ = false;
        if (self->host_) {
            self->host_->Schedule([self]() {
                if (self->overlay_visible_) self->RenderUi();
            });
        }
        vTaskDelete(nullptr);
    }, "learn_sync", 8192, this, 3, nullptr) != pdPASS) {
        is_syncing_ = false;
    }
}

void GlobyLearn::ReportFocusCompletedAsync(int minutes) {
    if (!host_ || host_->IsOfflineMode() || !IsLinked()) return;
    struct FocusCtx { GlobyLearn* self; int mins; };
    auto* ctx = new FocusCtx{this, minutes};
    if (xTaskCreate([](void* arg) {
        auto* c = static_cast<FocusCtx*>(arg);
        cJSON* req = cJSON_CreateObject();
        cJSON_AddNumberToObject(req, "durationMinutes", c->mins);
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        if (json) {
            int status = 0;
            std::string resp = c->self->HttpRequest("POST", "/api/device/focus", json, true, &status);
            cJSON_free(json);
            if (status == 200 && !resp.empty()) {
                if (cJSON* r = cJSON_Parse(resp.c_str())) {
                    if (cJSON* st = cJSON_GetObjectItem(r, "stars"); cJSON_IsNumber(st)) {
                        std::lock_guard<std::mutex> lock(c->self->data_mutex_);
                        c->self->today_.stars = st->valueint;
                        if (c->self->host_) c->self->host_->SetSettingsInt("learn", "stars", st->valueint);
                    }
                    cJSON_Delete(r);
                }
            }
        }
        delete c;
        vTaskDelete(nullptr);
    }, "learn_focus", 6144, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
    }
}

bool GlobyLearn::MarkVocabularyReview(const std::string& word, bool needs_review) {
    std::string lesson_id;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        for (auto& v : vocab_list_) {
            if (v.word == word) {
                v.needs_review = needs_review;
                found = true;
            }
        }
        lesson_id = !vocab_lesson_id_.empty() ? vocab_lesson_id_ : today_.lesson_id;
    }
    if (!found) return false;
    if (overlay_visible_ && active_section_ == Section::Vocabulary && host_) {
        host_->Schedule([this]() { RenderUi(); });
    }
    if (!IsLinked() || !host_ || host_->IsOfflineMode() || lesson_id.empty()) {
        return false;
    }
    struct ReviewCtx { GlobyLearn* self; std::string lesson_id; std::string word; bool needs; };
    auto* ctx = new ReviewCtx{this, lesson_id, word, needs_review};
    if (xTaskCreate([](void* arg) {
        auto* c = static_cast<ReviewCtx*>(arg);
        cJSON* req = cJSON_CreateObject();
        cJSON_AddStringToObject(req, "lessonId", c->lesson_id.c_str());
        cJSON_AddStringToObject(req, "word", c->word.c_str());
        cJSON_AddBoolToObject(req, "needsReview", c->needs);
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        if (json) {
            c->self->HttpRequest("POST", "/api/device/vocabulary/review", json, true, nullptr);
            cJSON_free(json);
        }
        delete c;
        vTaskDelete(nullptr);
    }, "learn_vocab_rev", 6144, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
    }
    return true;
}

std::string GlobyLearn::ComputeFixedPairCode(std::string* out_qr_url) const {
    static constexpr char kAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"; // 32 unambiguous chars
    std::string mac = host_ ? host_->GetDeviceMac() : "00:00:00:00:00:00";
    std::string mac_compact;
    for (unsigned char ch : mac) {
        if (std::isalnum(ch)) {
            mac_compact.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    uint32_t h = 2166136261u;
    for (unsigned char ch : mac_compact) {
        h ^= ch;
        h *= 16777619u;
    }
    std::string code(6, '2');
    uint32_t v = h;
    for (int i = 0; i < 6; ++i) {
        code[i] = kAlphabet[v & 31u];
        v = (v >> 5) ^ (h * (i + 3u));
    }
    if (out_qr_url) {
        *out_qr_url = std::string(kDefaultApiBase) + "/link?code=" + code + "&mac=" + mac_compact;
    }
    return code;
}

bool GlobyLearn::StartPairingAsync() {
    std::string fixed_qr;
    std::string fixed_code = ComputeFixedPairCode(&fixed_qr);
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        pair_code_ = fixed_code;
        pair_qr_url_ = fixed_qr;
        last_error_.clear();
    }
    RenderUi();

    if (!host_ || host_->IsOfflineMode()) {
        return false;
    }

    if (xTaskCreate([](void* arg) {
        auto* self = static_cast<GlobyLearn*>(arg);
        std::string mac = self->host_ ? self->host_->GetDeviceMac() : "";
        std::string code;
        {
            std::lock_guard<std::mutex> lock(self->data_mutex_);
            code = self->pair_code_;
        }
        cJSON* req = cJSON_CreateObject();
        cJSON_AddStringToObject(req, "mac", mac.c_str());
        cJSON_AddStringToObject(req, "code", code.c_str());
        cJSON_AddStringToObject(req, "deviceName", "GLOBY Speaker");
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        int status = 0;
        std::string resp;
        if (json) {
            resp = self->HttpRequest("POST", "/api/device/pair/init", json, false, &status);
            cJSON_free(json);
        }
        if (self->host_) {
            self->host_->Schedule([self, status, resp]() {
                if (status == 200 && !resp.empty()) {
                    if (self->pair_poll_timer_) {
                        esp_timer_stop(self->pair_poll_timer_);
                        esp_timer_start_periodic(self->pair_poll_timer_, 4000000ULL);
                    }
                } else if (self->active_section_ == Section::Rewards ||
                           self->active_section_ == Section::Pairing) {
                    if (self->pair_poll_timer_) {
                        esp_timer_stop(self->pair_poll_timer_);
                        esp_timer_start_periodic(self->pair_poll_timer_, 4000000ULL);
                    }
                }
                self->RenderUi();
            });
        }
        vTaskDelete(nullptr);
    }, "learn_pair_init", 6144, this, 3, nullptr) != pdPASS) {
        return false;
    }
    return true;
}

void GlobyLearn::PairPollTimerCb(void* arg) {
    auto* self = static_cast<GlobyLearn*>(arg);
    if (!self || self->pair_polling_.load()) return;
    std::string code;
    {
        std::lock_guard<std::mutex> lock(self->data_mutex_);
        code = self->pair_code_;
    }
    if (code.empty() || code == "..." || code == "ERR") return;
    if (self->active_section_ != Section::Pairing && self->active_section_ != Section::Rewards) {
        esp_timer_stop(self->pair_poll_timer_);
        return;
    }
    if (self->pair_polling_.exchange(true)) return;
    if (xTaskCreate([](void* a) {
        auto* s = static_cast<GlobyLearn*>(a);
        s->PollPairingTick();
        s->pair_polling_ = false;
        vTaskDelete(nullptr);
    }, "learn_pair_poll", 6144, self, 3, nullptr) != pdPASS) {
        self->pair_polling_ = false;
    }
}

void GlobyLearn::PollPairingTick() {
    if (!host_) return;
    std::string code;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        code = pair_code_;
    }
    if (code.empty() || code == "..." || code == "ERR") return;

    cJSON* req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "mac", host_->GetDeviceMac().c_str());
    cJSON_AddStringToObject(req, "code", code.c_str());
    char* json = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    if (!json) return;

    int status = 0;
    std::string resp = HttpRequest("POST", "/api/device/pair/poll", json, false, &status);
    cJSON_free(json);
    if (status == 404 || status == 410) {
        // Keep the speaker's single fixed code; re-register with backend if session is missing/expired.
        std::string mac = host_->GetDeviceMac();
        cJSON* init_req = cJSON_CreateObject();
        cJSON_AddStringToObject(init_req, "mac", mac.c_str());
        cJSON_AddStringToObject(init_req, "code", code.c_str());
        cJSON_AddStringToObject(init_req, "deviceName", "GLOBY Speaker");
        char* init_json = cJSON_PrintUnformatted(init_req);
        cJSON_Delete(init_req);
        if (init_json) {
            int init_status = 0;
            HttpRequest("POST", "/api/device/pair/init", init_json, false, &init_status);
            cJSON_free(init_json);
        }
        return;
    }
    if (status != 200 || resp.empty()) return;

    cJSON* r = cJSON_Parse(resp.c_str());
    if (!r) return;
    cJSON* st = cJSON_GetObjectItem(r, "status");
    if (cJSON_IsString(st) && std::string(st->valuestring) == "linked") {
        cJSON* tok = cJSON_GetObjectItem(r, "token");
        if (cJSON_IsString(tok)) {
            host_->SetSettingsString("learn", "device_token", tok->valuestring);
        }
        if (cJSON* stu = cJSON_GetObjectItem(r, "student")) {
            std::lock_guard<std::mutex> lock(data_mutex_);
            if (cJSON* n = cJSON_GetObjectItem(stu, "nickname"); cJSON_IsString(n)) {
                today_.student_name = n->valuestring;
                host_->SetSettingsString("learn", "student_name", today_.student_name);
            }
            if (cJSON* l = cJSON_GetObjectItem(stu, "level"); cJSON_IsString(l)) {
                today_.level = l->valuestring;
                host_->SetSettingsString("learn", "student_level", today_.level);
            }
            if (cJSON* s = cJSON_GetObjectItem(stu, "stars"); cJSON_IsNumber(s)) {
                today_.stars = s->valueint;
                host_->SetSettingsInt("learn", "stars", today_.stars);
            }
        }
        host_->Schedule([this]() {
            if (pair_poll_timer_) esp_timer_stop(pair_poll_timer_);
            qrcode::QRCodeDisplay::GetInstance().Clear();
            host_->PlayBuiltinSound("success");
            host_->ShowNotification("Linked!");
            active_section_ = Section::Rewards;
            SyncAllAsync();
            RenderUi();
        });
    }
    cJSON_Delete(r);
}

void GlobyLearn::UnlinkDevice() {
    link_generation_++;
    if (host_) {
        host_->SetSettingsString("learn", "device_token", "");
        host_->SetSettingsString("learn", "student_name", "");
        host_->SetSettingsString("learn", "student_level", "");
        host_->SetSettingsInt("learn", "stars", 0);
    }
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        today_ = TodayData{};
        vocab_lesson_id_.clear();
        vocab_list_.clear();
        vocab_loaded_ = false;
        vocab_index_ = 0;
        speaking_ = SpeakingData{};
        lesson_speaking_ = LessonSpeakingData{};
        listening_ = ListeningData{};
        profile_action_index_ = 0;
        pair_code_.clear();
        pair_qr_url_.clear();
    }
    SeedOfflineDefaults();
}

void GlobyLearn::DisconnectRemoteAndUnlinkAsync() {
    if (host_ && !host_->IsOfflineMode() && IsLinked()) {
        std::string tok = GetDeviceToken();
        auto* tok_ptr = new std::string(std::move(tok));
        if (xTaskCreate([](void* arg) {
            auto* t = static_cast<std::string*>(arg);
            auto& self = GlobyLearn::GetInstance();
            std::string url = self.GetApiBaseUrl() + "/api/device/unlink";
            esp_http_client_config_t cfg = {};
            cfg.url = url.c_str();
            cfg.method = HTTP_METHOD_POST;
            cfg.timeout_ms = 5000;
            if (url.rfind("https://", 0) == 0) cfg.crt_bundle_attach = esp_crt_bundle_attach;
            if (esp_http_client_handle_t c = esp_http_client_init(&cfg)) {
                std::string auth = "Bearer " + *t;
                esp_http_client_set_header(c, "Authorization", auth.c_str());
                esp_http_client_set_header(c, "Content-Type", "application/json");
                if (esp_http_client_open(c, 2) == ESP_OK) {
                    esp_http_client_write(c, "{}", 2);
                    esp_http_client_fetch_headers(c);
                }
                esp_http_client_close(c);
                esp_http_client_cleanup(c);
            }
            delete t;
            vTaskDelete(nullptr);
        }, "learn_unlink", 6144, tok_ptr, 3, nullptr) != pdPASS) {
            delete tok_ptr;
        }
    }
    UnlinkDevice();
}

bool GlobyLearn::SubmitVocabResult(const std::string& word, int score,
                                   const std::string& comment, bool needs_review) {
    std::string lesson_id;
    const int clamped_score = std::clamp(score, 0, 100);
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        for (size_t i = 0; i < vocab_list_.size(); ++i) {
            if (vocab_list_[i].word == word) {
                vocab_list_[i].needs_review = needs_review;
                break;
            }
        }
        last_score_ = clamped_score;
        has_last_score_ = true;
        lesson_id = !vocab_lesson_id_.empty() ? vocab_lesson_id_ : today_.lesson_id;
        if (lesson_id.empty()) lesson_id = "a1-w01-s1";
    }
    if (overlay_visible_ && active_section_.load() == Section::Vocabulary && host_) {
        host_->Schedule([this]() { RenderUi(); });
    }
    if (!IsLinked() || !host_ || host_->IsOfflineMode()) return false;

    struct Ctx { GlobyLearn* self; std::string lid; std::string w; int sc; std::string cm; bool nr; };
    auto* ctx = new Ctx{this, lesson_id, word, std::clamp(score, 0, 100), comment, needs_review};
    if (xTaskCreate([](void* arg) {
        auto* c = static_cast<Ctx*>(arg);
        cJSON* req = cJSON_CreateObject();
        cJSON_AddStringToObject(req, "lessonId", c->lid.c_str());
        cJSON_AddStringToObject(req, "word", c->w.c_str());
        cJSON_AddNumberToObject(req, "score", c->sc);
        cJSON_AddStringToObject(req, "comment", c->cm.c_str());
        cJSON_AddBoolToObject(req, "needsReview", c->nr);
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        if (json) {
            c->self->HttpRequest("POST", "/api/device/vocabulary/result", json, true, nullptr);
            cJSON_free(json);
        }
        delete c;
        vTaskDelete(nullptr);
    }, "learn_v_res", 6144, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
        return false;
    }
    return true;
}

bool GlobyLearn::SubmitSpeakingResult(const std::string& lesson_id, int score,
                                      const std::string& comment, bool completed) {
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        last_score_ = std::clamp(score, 0, 100);
        has_last_score_ = true;
    }
    if (overlay_visible_ && host_) {
        host_->Schedule([this]() { RenderUi(); });
    }
    if (!IsLinked() || !host_ || host_->IsOfflineMode()) return false;
    std::string lid = lesson_id;
    if (lid.empty()) {
        std::lock_guard<std::mutex> lock(data_mutex_);
        lid = !lesson_speaking_.lesson_id.empty() ? lesson_speaking_.lesson_id : today_.lesson_id;
        if (lid.empty()) lid = "a1-w01-s1";
    }
    struct Ctx { GlobyLearn* self; std::string lid; int sc; std::string cm; bool comp; };
    auto* ctx = new Ctx{this, lid, std::clamp(score, 0, 100), comment, completed};
    if (xTaskCreate([](void* arg) {
        auto* c = static_cast<Ctx*>(arg);
        cJSON* req = cJSON_CreateObject();
        cJSON_AddStringToObject(req, "lessonId", c->lid.c_str());
        cJSON_AddNumberToObject(req, "score", c->sc);
        cJSON_AddStringToObject(req, "comment", c->cm.c_str());
        cJSON_AddBoolToObject(req, "completed", c->comp);
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        if (json) {
            c->self->HttpRequest("POST", "/api/device/speaking/result", json, true, nullptr);
            cJSON_free(json);
        }
        delete c;
        vTaskDelete(nullptr);
    }, "learn_s_res", 6144, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
        return false;
    }
    return true;
}

bool GlobyLearn::SubmitPresentationResult(const std::string& lesson_id, int score,
                                          const std::string& comment, bool completed) {
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        last_score_ = std::clamp(score, 0, 100);
        has_last_score_ = true;
    }
    if (overlay_visible_ && host_) {
        host_->Schedule([this]() { RenderUi(); });
    }
    if (!IsLinked() || !host_ || host_->IsOfflineMode()) return false;
    std::string lid = lesson_id;
    if (lid.empty()) {
        std::lock_guard<std::mutex> lock(data_mutex_);
        lid = speaking_.lesson_id;
    }
    if (lid.empty()) return false;
    struct Ctx { GlobyLearn* self; std::string lid; int sc; std::string cm; bool comp; };
    auto* ctx = new Ctx{this, lid, std::clamp(score, 0, 100), comment, completed};
    if (xTaskCreate([](void* arg) {
        auto* c = static_cast<Ctx*>(arg);
        cJSON* req = cJSON_CreateObject();
        cJSON_AddStringToObject(req, "lessonId", c->lid.c_str());
        cJSON_AddNumberToObject(req, "score", c->sc);
        cJSON_AddStringToObject(req, "comment", c->cm.c_str());
        cJSON_AddBoolToObject(req, "completed", c->comp);
        char* json = cJSON_PrintUnformatted(req);
        cJSON_Delete(req);
        if (json) {
            int st = 0;
            std::string resp = c->self->HttpRequest("POST", "/api/device/presentation/result", json, true, &st);
            cJSON_free(json);
            if (st == 200 && !resp.empty()) {
                if (cJSON* r = cJSON_Parse(resp.c_str())) {
                    if (cJSON* s = cJSON_GetObjectItem(r, "stars"); cJSON_IsNumber(s)) {
                        std::lock_guard<std::mutex> lock(c->self->data_mutex_);
                        c->self->today_.stars = s->valueint;
                        if (c->self->host_) c->self->host_->SetSettingsInt("learn", "stars", s->valueint);
                    }
                    cJSON_Delete(r);
                }
            }
        }
        delete c;
        vTaskDelete(nullptr);
    }, "learn_p_res", 6144, ctx, 3, nullptr) != pdPASS) {
        delete ctx;
        return false;
    }
    return true;
}

bool GlobyLearn::StartGuidedPractice(Section mode) {
    if (!host_) return false;
    if (host_->IsOfflineMode()) {
        host_->ShowNotification("Connect Wi-Fi for AI");
        return false;
    }
    if (mode == Section::Vocabulary && IsLinked()) {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            ready = vocab_loaded_;
        }
        if (!ready) {
            host_->ShowNotification("Syncing vocab...");
            SyncAllAsync();
            return false;
        }
    }
    return LaunchGuidedPracticePrompt(mode);
}

bool GlobyLearn::LaunchGuidedPracticePrompt(Section mode) {
    if (!host_) return false;

    std::string prompt;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        if (mode == Section::Vocabulary) {
            std::string cur_word = "apple";
            std::string cur_example = "I eat a red apple every morning.";
            if (!vocab_list_.empty()) {
                const auto& cur = vocab_list_[vocab_index_ % vocab_list_.size()];
                cur_word = cur.word;
                cur_example = cur.example;
            }
            if (cur_example.size() > 90) {
                cur_example = cur_example.substr(0, 87) + "...";
            }
            prompt = "Teach vocab '" + cur_word + "' slowly in English only. "
                     "Say word 2x, explain meaning, read '" + cur_example + "'. "
                     "Ask " + today_.student_name + " to repeat word and make own sentence. "
                     "Grade 0-100 via submit_vocab_result, then ask 'Repeat or next word?'. "
                     "If user says next, new word, continue, yes, or tiep theo, call open_section(section=\"next_vocab\") and teach the returned word.";
        } else if (mode == Section::Speaking) {
            prompt = "Speaking coach for " + today_.student_name + " on '" + lesson_speaking_.title + "' in slow English only. "
                     "Call self.learn.get_info(topic=\"speaking\") for questions. "
                     "Introduce topic, ask ONE question at a time and WAIT for student reply. "
                     "Do NOT grade until student answers, then call submit_practice_result(mode=\"speaking\").";
        } else if (mode == Section::Presentation) {
            prompt = "Presentation coach for " + today_.student_name + " on '" + speaking_.title + "' in slow English only. "
                     "Call self.learn.get_info(topic=\"presentation\") for outline. "
                     "Introduce outline, ask 1 quick question & WAIT for reply, then let student present & WAIT before grading via submit_practice_result(mode=\"presentation\").";
        } else {
            return false;
        }
    }

    // Keep the visual Vocabulary / Speaking / Presentation card on screen for simultaneous Hear + See + Read!
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        has_last_score_ = false;
    }
    if (!overlay_visible_ || active_section_.load() != mode) {
        OpenSection(mode);
    }
    if (status_pill_label_ && host_->LockDisplay(200)) {
        lv_label_set_text(status_pill_label_, "AI Practicing...");
        host_->UnlockDisplay();
    }
    host_->StopAllExternalMedia();
    host_->EnsureIdleForMedia();
    host_->SendPromptToAi(prompt);
    return true;
}

std::string GlobyLearn::StepVocabulary(int delta) {
    cJSON* root = cJSON_CreateObject();
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        if (vocab_list_.empty()) {
            cJSON_AddBoolToObject(root, "success", false);
            cJSON_AddStringToObject(root, "error", "no_vocabulary");
        } else {
            const int n = static_cast<int>(vocab_list_.size());
            vocab_index_ = (vocab_index_ + delta + n) % n;
            vocab_show_sentence_ = false;
            has_last_score_ = false;
            last_user_speech_.clear();
            const auto& v = vocab_list_[vocab_index_];
            cJSON_AddBoolToObject(root, "success", true);
            cJSON_AddNumberToObject(root, "index", vocab_index_ + 1);
            cJSON_AddNumberToObject(root, "total", n);
            cJSON_AddStringToObject(root, "word", v.word.c_str());
            cJSON_AddStringToObject(root, "ipa", v.ipa.c_str());
            cJSON_AddStringToObject(root, "meaning", v.meaning.c_str());
            cJSON_AddStringToObject(root, "example", v.example.c_str());
        }
    }
    if (host_ && overlay_visible_ && active_section_.load() == Section::Vocabulary) {
        host_->Schedule([this]() { RenderUi(); });
    }
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{\"success\":false}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

bool GlobyLearn::OpenSection(Section section) {
    if (!host_ || section == Section::None) return false;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        has_last_score_ = false;
        last_user_speech_.clear();
        vocab_show_sentence_ = false;
        disconnect_confirm_ = false;
        if (section == Section::Pairing) {
            profile_action_index_ = 1;
        } else if (section == Section::Rewards) {
            profile_action_index_ = 0;
        }
        if (pair_code_.empty() || pair_qr_url_.empty()) {
            pair_code_ = ComputeFixedPairCode(&pair_qr_url_);
        }
    }
    active_section_ = (section == Section::Pairing) ? Section::Rewards : section;
    CreateUi();
    overlay_visible_ = (overlay_ != nullptr);
    RenderUi();

    bool need_sync = false;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        need_sync = !today_.loaded || !vocab_loaded_;
    }
    if ((section == Section::Rewards || section == Section::Pairing) && !IsLinked()) {
        StartPairingAsync();
    } else if (IsLinked() && need_sync && host_->IsDeviceIdle()) {
        SyncAllAsync();
    }
    return overlay_visible_;
}

void GlobyLearn::OnDeviceStateChanged(int new_state) {
    device_state_ = new_state;
    if (overlay_visible_ && host_) {
        host_->Schedule([this]() {
            if (overlay_visible_) RenderUi();
        });
    }
}

void GlobyLearn::OnAiSpeechText(const std::string& text) {
    if (!overlay_visible_ || active_section_.load() != Section::Vocabulary || text.empty()) {
        return;
    }
    std::string lower = text;
    for (auto& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        bool is_sentence_cue = (lower.find("sentence") != std::string::npos) ||
                               (lower.find("example") != std::string::npos);
        if (!is_sentence_cue && !vocab_list_.empty()) {
            const auto& v = vocab_list_[vocab_index_ % vocab_list_.size()];
            if (!v.example.empty()) {
                std::string ex_lower;
                const size_t limit = std::min<size_t>(v.example.size(), 18);
                ex_lower.reserve(limit);
                for (size_t i = 0; i < limit; ++i) {
                    char c = v.example[i];
                    if (c == '.' || c == ',' || c == '!' || c == '?') break;
                    ex_lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                }
                if (ex_lower.size() >= 6 && lower.find(ex_lower) != std::string::npos) {
                    is_sentence_cue = true;
                }
            }
        }
        if (is_sentence_cue && !vocab_show_sentence_) {
            vocab_show_sentence_ = true;
            changed = true;
        }
    }
    if (changed) {
        RenderUi();
    }
}

void GlobyLearn::OnUserSpeechText(const std::string& /*text*/) {
    // Transcripts are intentionally hidden on Learn screens to keep UI clean.
}

void GlobyLearn::PulseTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<GlobyLearn*>(lv_timer_get_user_data(timer));
    if (!self || !self->overlay_visible_ || self->device_state_.load() != 5) return;
    self->pulse_on_ = !self->pulse_on_;
    if (self->card_) {
        lv_obj_set_style_border_width(self->card_, self->pulse_on_ ? 2 : 1, 0);
        lv_obj_set_style_border_color(self->card_,
            lv_color_hex(self->pulse_on_ ? 0x10B981 : 0x34D399), 0);
    }
    if (self->status_pill_label_) {
        lv_label_set_text(self->status_pill_label_,
            self->pulse_on_ ? "o Your Turn! Speak" : "* Your Turn! Speak");
    }
}

void GlobyLearn::CloseOverlay() {
    if (pair_poll_timer_) esp_timer_stop(pair_poll_timer_);
    qrcode::QRCodeDisplay::GetInstance().Clear();
    active_section_ = Section::None;
    overlay_visible_ = false;
    DestroyUi();
}

bool GlobyLearn::OnPowerClick() {
    if (!overlay_visible_) return false;
    auto& qr = qrcode::QRCodeDisplay::GetInstance();
    if (qr.IsDisplayed()) {
        qr.Clear();
        RenderUi();
        return true;
    }

    auto launch_ai = [this](const std::string& prompt) {
        if (host_->IsOfflineMode()) {
            host_->ShowNotification("Connect Wi-Fi for AI");
            return false;
        }
        CloseOverlay();
        host_->StopAllExternalMedia();
        host_->EnsureIdleForMedia();
        host_->SendPromptToAi(prompt);
        return true;
    };

    switch (active_section_) {
        case Section::Today: {
            if (!IsLinked()) {
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    profile_action_index_ = 1;
                }
                active_section_ = Section::Rewards;
                StartPairingAsync();
                return true;
            }
            std::string prompt;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                prompt = "You are GLOBY English Tutor for " + today_.student_name +
                         " (Level " + today_.level + "). Today's lesson is \"" +
                         today_.lesson_title + "\". Greet them warmly and start a short interactive practice!";
            }
            return launch_ai(prompt);
        }
        case Section::Vocabulary:
            return StartGuidedPractice(Section::Vocabulary);
        case Section::Speaking:
            return StartGuidedPractice(Section::Speaking);
        case Section::Presentation:
            return StartGuidedPractice(Section::Presentation);
        case Section::Listening: {
            std::string prompt;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                prompt = "Read this short English listening passage clearly at a kid-friendly pace: \"" +
                         listening_.transcript + "\" Then ask the child: \"" + listening_.question + "\"";
            }
            return launch_ai(prompt);
        }
        case Section::Rewards:
        case Section::Pairing: {
            int page = 0;
            bool confirm = false;
            std::string qr_url;
            std::string code;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                page = profile_action_index_;
                confirm = disconnect_confirm_;
                if (pair_code_.empty() || pair_qr_url_.empty()) {
                    pair_code_ = ComputeFixedPairCode(&pair_qr_url_);
                }
                qr_url = pair_qr_url_;
                code = pair_code_;
            }
            if (page == 0) {
                if (IsLinked()) {
                    SyncAllAsync();
                    host_->ShowNotification("Syncing...");
                } else {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        profile_action_index_ = 1;
                    }
                    RenderUi();
                }
            } else if (page == 1) {
                qr.Show(qr_url, "Code: " + code + "\nlearn.globy.tech");
            } else {
                if (!IsLinked()) {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        profile_action_index_ = 1;
                    }
                    RenderUi();
                } else if (!confirm) {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        disconnect_confirm_ = true;
                    }
                    RenderUi();
                } else {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        disconnect_confirm_ = false;
                        profile_action_index_ = 1;
                    }
                    DisconnectRemoteAndUnlinkAsync();
                    host_->ShowNotification("Disconnected");
                    StartPairingAsync();
                }
            }
            return true;
        }
        default:
            return false;
    }
}

bool GlobyLearn::OnPowerDoubleClick() {
    if (!overlay_visible_) return false;
    if (host_ && !host_->IsDeviceIdle()) {
        host_->StopAiSession();
    }
    CloseOverlay();
    return true;
}

bool GlobyLearn::OnVolumeClick(int direction) {
    if (!overlay_visible_) return false;
    if (qrcode::QRCodeDisplay::GetInstance().IsDisplayed()) {
        return true;
    }
    const int delta = (direction > 0) ? -1 : 1; // Vol+ = Prev/Up, Vol- = Next/Down
    if (active_section_ == Section::Rewards || active_section_ == Section::Pairing) {
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            if (disconnect_confirm_) {
                disconnect_confirm_ = false;
            } else {
                profile_action_index_ = (profile_action_index_ + delta + 3) % 3;
            }
        }
        RenderUi();
        return true;
    }
    if (active_section_ == Section::Vocabulary) {
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            if (!vocab_list_.empty()) {
                const int n = static_cast<int>(vocab_list_.size());
                vocab_index_ = (vocab_index_ + delta + n) % n;
                vocab_show_sentence_ = false;
                last_user_speech_.clear();
                has_last_score_ = false;
            }
        }
        RenderUi();
        return true;
    }
    if (active_section_ == Section::Speaking) {
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            const int total_slides = 2 + static_cast<int>(speaking_.key_points.size());
            speaking_slide_ = (speaking_slide_ + delta + total_slides) % total_slides;
        }
        RenderUi();
        return true;
    }
    // Cycle between Today <-> Vocabulary <-> Rewards on non-card screens
    if (active_section_ == Section::Today) {
        OpenSection(delta > 0 ? Section::Rewards : Section::Vocabulary);
    } else if (active_section_ == Section::Rewards) {
        OpenSection(delta > 0 ? Section::Today : Section::Vocabulary);
    } else {
        OpenSection(Section::Today);
    }
    return true;
}

bool GlobyLearn::OnVolumeLongPress(int direction) {
    if (!overlay_visible_) return false;
    if (active_section_ == Section::Vocabulary && direction < 0) {
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            vocab_show_sentence_ = !vocab_show_sentence_;
        }
        RenderUi();
        return true;
    }
    if (host_ && !host_->IsDeviceIdle()) {
        host_->StopAiSession();
    }
    CloseOverlay();
    return true;
}

std::string GlobyLearn::GetTodayJson() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "linked", IsLinked());
    cJSON_AddStringToObject(root, "student_name", today_.student_name.c_str());
    cJSON_AddStringToObject(root, "level", today_.level.c_str());
    cJSON_AddNumberToObject(root, "stars", today_.stars);
    cJSON_AddStringToObject(root, "lesson_title", today_.lesson_title.c_str());
    cJSON_AddNumberToObject(root, "week", today_.week);
    cJSON_AddNumberToObject(root, "session", today_.session);
    cJSON_AddStringToObject(root, "summary", today_.summary.c_str());
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

std::string GlobyLearn::GetVocabularyJson() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "words");
    for (const auto& v : vocab_list_) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "word", v.word.c_str());
        cJSON_AddStringToObject(item, "ipa", v.ipa.c_str());
        cJSON_AddStringToObject(item, "meaning", v.meaning.c_str());
        cJSON_AddStringToObject(item, "example", v.example.c_str());
        cJSON_AddBoolToObject(item, "needs_review", v.needs_review);
        cJSON_AddItemToArray(arr, item);
    }
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

std::string GlobyLearn::GetSpeakingJson() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "lesson_id", lesson_speaking_.lesson_id.c_str());
    cJSON_AddStringToObject(root, "title", lesson_speaking_.title.c_str());
    cJSON_AddStringToObject(root, "prompt", lesson_speaking_.prompt.c_str());
    cJSON* qs = cJSON_AddArrayToObject(root, "questions");
    for (const auto& q : lesson_speaking_.questions) {
        cJSON_AddItemToArray(qs, cJSON_CreateString(q.c_str()));
    }
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

std::string GlobyLearn::GetPresentationJson() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "lesson_id", speaking_.lesson_id.c_str());
    cJSON_AddStringToObject(root, "title", speaking_.title.c_str());
    cJSON_AddStringToObject(root, "level", speaking_.level.c_str());
    cJSON_AddStringToObject(root, "opening", speaking_.opening.c_str());
    cJSON_AddStringToObject(root, "closing", speaking_.closing.c_str());
    cJSON* arr = cJSON_AddArrayToObject(root, "key_points");
    for (const auto& kp : speaking_.key_points) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(kp.c_str()));
    }
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

std::string GlobyLearn::GetRewardsJson() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "linked", IsLinked());
    cJSON_AddStringToObject(root, "student_name", today_.student_name.c_str());
    cJSON_AddStringToObject(root, "level", today_.level.c_str());
    cJSON_AddNumberToObject(root, "stars", today_.stars);
    cJSON_AddNumberToObject(root, "completed_lessons", today_.completed_lessons);
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

void GlobyLearn::CreateUi() {
    if (!host_ || overlay_) return;
    if (!host_->LockDisplay(500)) return;

    const int w = host_->GetDisplayWidth();
    const int h = host_->GetDisplayHeight();
    const void* text_font_ptr = nullptr;
    const void* icon_font_ptr = nullptr;
    const void* large_icon_font_ptr = nullptr;
    host_->GetFonts(&text_font_ptr, &icon_font_ptr, &large_icon_font_ptr);
    const lv_font_t* text_font = text_font_ptr
        ? static_cast<const lv_font_t*>(text_font_ptr)
        : &lv_font_montserrat_14;
    const lv_font_t* hero_icon_font = icon_font_ptr
        ? static_cast<const lv_font_t*>(icon_font_ptr)
        : (large_icon_font_ptr ? static_cast<const lv_font_t*>(large_icon_font_ptr) : &lv_font_montserrat_20);

    const int theme_id = host_->GetSettingsInt("idle_screen", "theme", 1);
    const auto& ui_pal = globy::GetGlobyUiPalette(theme_id);

    overlay_ = lv_obj_create(lv_screen_active());
    lv_obj_set_size(overlay_, w, h);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(ui_pal.is_dark ? 0x101D32 : ui_pal.bg_top), 0);
    lv_obj_set_style_bg_grad_color(overlay_, lv_color_hex(ui_pal.is_dark ? 0x182B49 : ui_pal.bg_top), 0);
    lv_obj_set_style_bg_grad_dir(overlay_, ui_pal.is_dark ? LV_GRAD_DIR_VER : LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(overlay_, 0, 0);
    lv_obj_set_style_radius(overlay_, 0, 0);
    lv_obj_set_style_pad_all(overlay_, 0, 0);
    lv_obj_clear_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);

    header_label_ = lv_label_create(overlay_);
    lv_obj_set_width(header_label_, 110);
    lv_label_set_long_mode(header_label_, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(header_label_, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(header_label_, lv_color_hex(ui_pal.is_dark ? 0xF2F5FC : ui_pal.text_primary), 0);
    lv_obj_align(header_label_, LV_ALIGN_TOP_LEFT, 22, 20);

    badge_label_ = lv_label_create(overlay_);
    lv_obj_set_width(badge_label_, 82);
    lv_label_set_long_mode(badge_label_, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(badge_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(badge_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(badge_label_, lv_color_hex(ui_pal.is_dark ? 0xFBBF24 : ui_pal.accent), 0);
    lv_obj_align(badge_label_, LV_ALIGN_TOP_RIGHT, -22, 23);

    card_ = lv_obj_create(overlay_);
    lv_obj_set_size(card_, w - 36, h - 108);
    lv_obj_align(card_, LV_ALIGN_TOP_MID, 0, 50);
    lv_obj_set_style_bg_color(card_, lv_color_hex(ui_pal.is_dark ? 0x1A2D4D : ui_pal.card_bg), 0);
    lv_obj_set_style_bg_opa(card_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card_, 1, 0);
    lv_obj_set_style_border_color(card_, lv_color_hex(ui_pal.is_dark ? 0x2E4A75 : ui_pal.card_border), 0);
    lv_obj_set_style_radius(card_, 20, 0);
    lv_obj_set_style_pad_all(card_, 10, 0);
    lv_obj_set_style_pad_row(card_, 4, 0);
    lv_obj_set_flex_flow(card_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(card_, LV_OBJ_FLAG_SCROLLABLE);

    icon_circle_ = lv_obj_create(card_);
    lv_obj_set_size(icon_circle_, 40, 40);
    lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(ui_pal.is_dark ? 0x234B82 : ui_pal.card_sel_bg), 0);
    lv_obj_set_style_border_width(icon_circle_, 0, 0);
    lv_obj_set_style_radius(icon_circle_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(icon_circle_, 0, 0);
    lv_obj_clear_flag(icon_circle_, LV_OBJ_FLAG_SCROLLABLE);

    hero_icon_label_ = lv_label_create(icon_circle_);
    lv_obj_set_style_text_font(hero_icon_label_, hero_icon_font, 0);
    lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(ui_pal.is_dark ? 0x60A5FA : ui_pal.accent), 0);
    lv_obj_center(hero_icon_label_);

    scroll_box_ = lv_obj_create(card_);
    lv_obj_set_width(scroll_box_, LV_PCT(100));
    lv_obj_set_flex_grow(scroll_box_, 1);
    lv_obj_set_style_bg_opa(scroll_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(scroll_box_, 0, 0);
    lv_obj_set_style_pad_all(scroll_box_, 0, 0);
    lv_obj_set_style_pad_row(scroll_box_, 2, 0);
    lv_obj_set_flex_flow(scroll_box_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scroll_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(scroll_box_, LV_OBJ_FLAG_SCROLLABLE);

    constexpr int kEmbQrSz = 132;
    link_qr_buf_ = heap_caps_malloc(kEmbQrSz * kEmbQrSz * sizeof(uint16_t),
                                    MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (link_qr_buf_) {
        link_qr_canvas_ = lv_canvas_create(scroll_box_);
        lv_canvas_set_buffer(link_qr_canvas_, link_qr_buf_, kEmbQrSz, kEmbQrSz, LV_COLOR_FORMAT_RGB565);
        lv_obj_set_size(link_qr_canvas_, kEmbQrSz, kEmbQrSz);
        lv_obj_set_style_radius(link_qr_canvas_, 10, 0);
        lv_obj_set_style_clip_corner(link_qr_canvas_, true, 0);
        lv_obj_add_flag(link_qr_canvas_, LV_OBJ_FLAG_HIDDEN);
    }

    main_title_label_ = lv_label_create(scroll_box_);
    lv_obj_set_width(main_title_label_, LV_PCT(100));
    lv_obj_set_style_text_align(main_title_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(main_title_label_, text_font, 0);
    lv_obj_set_style_text_color(main_title_label_, lv_color_hex(ui_pal.is_dark ? 0xFFFFFF : ui_pal.text_primary), 0);
    lv_label_set_long_mode(main_title_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_anim_duration(main_title_label_, 9000, 0);

    ipa_label_ = lv_label_create(scroll_box_);
    lv_obj_set_width(ipa_label_, LV_PCT(100));
    lv_obj_set_style_text_align(ipa_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(ipa_label_, text_font, 0);
    lv_obj_set_style_text_color(ipa_label_, lv_color_hex(ui_pal.is_dark ? 0x93C5FD : ui_pal.accent), 0);
    lv_label_set_long_mode(ipa_label_, LV_LABEL_LONG_CLIP);
    lv_obj_add_flag(ipa_label_, LV_OBJ_FLAG_HIDDEN);

    sub_label_ = lv_label_create(scroll_box_);
    lv_obj_set_width(sub_label_, LV_PCT(100));
    lv_obj_set_style_text_align(sub_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(sub_label_, text_font, 0);
    lv_obj_set_style_text_color(sub_label_, lv_color_hex(ui_pal.is_dark ? 0xCBD5E1 : ui_pal.text_secondary), 0);
    lv_label_set_long_mode(sub_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_anim_duration(sub_label_, 9000, 0);

    stt_label_ = lv_label_create(card_);
    lv_obj_set_width(stt_label_, LV_PCT(100));
    lv_obj_set_style_text_align(stt_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(stt_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(stt_label_, lv_color_hex(0x34D399), 0);
    lv_label_set_long_mode(stt_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(stt_label_, 8000, 0);
    lv_obj_add_flag(stt_label_, LV_OBJ_FLAG_HIDDEN);

    status_pill_ = lv_obj_create(card_);
    lv_obj_set_size(status_pill_, LV_PCT(100), 28);
    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(ui_pal.is_dark ? 0x397CD0 : ui_pal.accent), 0);
    lv_obj_set_style_border_width(status_pill_, 0, 0);
    lv_obj_set_style_radius(status_pill_, 15, 0);
    lv_obj_set_style_pad_all(status_pill_, 0, 0);
    lv_obj_clear_flag(status_pill_, LV_OBJ_FLAG_SCROLLABLE);

    status_pill_label_ = lv_label_create(status_pill_);
    lv_obj_set_style_text_font(status_pill_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(status_pill_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(status_pill_label_);

    hint_label_ = lv_label_create(overlay_);
    lv_obj_set_width(hint_label_, w - 48);
    lv_obj_set_style_text_font(hint_label_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(hint_label_, lv_color_hex(ui_pal.is_dark ? 0x7C97BC : ui_pal.text_secondary), 0);
    lv_obj_set_style_text_align(hint_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint_label_, LV_ALIGN_BOTTOM_MID, 0, -28);

    lv_obj_move_foreground(overlay_);
    host_->UnlockDisplay();
}

void GlobyLearn::DestroyUi() {
    if (!overlay_ || !host_) return;
    if (host_->LockDisplay(2000)) {
        if (pulse_timer_) {
            lv_timer_delete(pulse_timer_);
            pulse_timer_ = nullptr;
        }
        lv_obj_delete(overlay_);
        overlay_ = nullptr;
        header_label_ = nullptr;
        badge_label_ = nullptr;
        card_ = nullptr;
        icon_circle_ = nullptr;
        hero_icon_label_ = nullptr;
        scroll_box_ = nullptr;
        main_title_label_ = nullptr;
        ipa_label_ = nullptr;
        sub_label_ = nullptr;
        body_label_ = nullptr;
        stt_label_ = nullptr;
        status_pill_ = nullptr;
        status_pill_label_ = nullptr;
        hint_label_ = nullptr;
        link_qr_canvas_ = nullptr;
        link_qr_rendered_url_.clear();
        if (link_qr_buf_) {
            heap_caps_free(link_qr_buf_);
            link_qr_buf_ = nullptr;
        }
        host_->UnlockDisplay();
    }
}

void GlobyLearn::RenderEmbeddedQrLocked(const std::string& url) {
    if (!link_qr_canvas_ || !link_qr_buf_ || url.empty() || url == link_qr_rendered_url_) {
        return;
    }
    static GlobyLearn* s_qr_self = nullptr;
    s_qr_self = this;
    esp_qrcode_config_t cfg = {
        .max_qrcode_version = 10,
        .qrcode_ecc_level = ESP_QRCODE_ECC_LOW,
    };
    cfg.display_func = [](esp_qrcode_handle_t qrcode) {
        if (!s_qr_self || !s_qr_self->link_qr_canvas_) return;
        auto* canvas = s_qr_self->link_qr_canvas_;
        const int sz = 132;
        lv_canvas_fill_bg(canvas, lv_color_white(), LV_OPA_COVER);
        lv_layer_t layer;
        lv_canvas_init_layer(canvas, &layer);

        int qr_sz = esp_qrcode_get_size(qrcode);
        int px = (sz - 12) / qr_sz;
        if (px < 2) px = 2;
        int qr_px = qr_sz * px;
        int ox = (sz - qr_px) / 2;
        int oy = (sz - qr_px) / 2;

        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = lv_color_black();
        rd.bg_opa = LV_OPA_COVER;
        for (int y = 0; y < qr_sz; ++y) {
            for (int x = 0; x < qr_sz; ++x) {
                if (esp_qrcode_get_module(qrcode, x, y)) {
                    lv_area_t a = {
                        (int32_t)(ox + x * px), (int32_t)(oy + y * px),
                        (int32_t)(ox + (x + 1) * px - 1), (int32_t)(oy + (y + 1) * px - 1)
                    };
                    lv_draw_rect(&layer, &rd, &a);
                }
            }
        }
        lv_canvas_finish_layer(canvas, &layer);
    };
    if (esp_qrcode_generate(&cfg, url.c_str()) == ESP_OK) {
        link_qr_rendered_url_ = url;
    }
}

void GlobyLearn::RenderUi() {
    if (!overlay_ || !host_) return;
    if (!host_->LockDisplay(200)) return;

    std::lock_guard<std::mutex> lock(data_mutex_);
    lv_obj_set_style_border_width(card_, 1, 0);
    lv_obj_set_style_border_color(card_, lv_color_hex(0x2E4A75), 0);
    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0x397CD0), 0);
    lv_obj_set_style_text_color(status_pill_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_clear_flag(icon_circle_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(status_pill_, LV_OBJ_FLAG_HIDDEN);
    if (link_qr_canvas_) lv_obj_add_flag(link_qr_canvas_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_pad_top(main_title_label_, 0, 0);
    lv_obj_add_flag(ipa_label_, LV_OBJ_FLAG_HIDDEN);
    const lv_label_long_mode_t want_mode =
        (active_section_.load() == Section::Vocabulary && vocab_show_sentence_)
            ? LV_LABEL_LONG_SCROLL_CIRCULAR
            : LV_LABEL_LONG_DOT;
    if (lv_label_get_long_mode(main_title_label_) != want_mode) {
        lv_label_set_long_mode(main_title_label_, want_mode);
    }
    if (lv_label_get_long_mode(sub_label_) != want_mode) {
        lv_label_set_long_mode(sub_label_, want_mode);
    }
    const Section cur_sec = active_section_.load();
    if (has_last_score_ &&
        (cur_sec == Section::Vocabulary || cur_sec == Section::Speaking ||
         cur_sec == Section::Presentation || cur_sec == Section::Today)) {
        char score_buf[40];
        uint32_t score_col = 0xF87171;
        if (last_score_ >= 85) {
            snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Great!", last_score_);
            score_col = 0x34D399;
        } else if (last_score_ >= 60) {
            snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Good!", last_score_);
            score_col = 0xFBBF24;
        } else {
            snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Try Again", last_score_);
            score_col = 0xF87171;
        }
        lv_label_set_text(stt_label_, score_buf);
        lv_obj_set_style_text_color(stt_label_, lv_color_hex(score_col), 0);
        lv_obj_clear_flag(stt_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(stt_label_, LV_OBJ_FLAG_HIDDEN);
    }

    char badge[32];
    snprintf(badge, sizeof(badge), "%s  %d*", today_.level.c_str(), today_.stars);
    lv_label_set_text(badge_label_, badge);

    switch (active_section_) {
        case Section::Today: {
            lv_label_set_text(header_label_, "Today");
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x234B82), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x60A5FA), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_MIC);
            lv_label_set_text(main_title_label_, today_.lesson_title.c_str());
            std::string sub = today_.student_name + "  -  W" +
                              std::to_string(today_.week) + " S" + std::to_string(today_.session);
            lv_label_set_text(sub_label_, sub.c_str());
            lv_label_set_text(status_pill_label_, IsLinked() ? "PWR: Start" : "PWR: Link");
            lv_label_set_text(hint_label_, "Vol:Switch  Hold+:Exit");
            break;
        }
        case Section::Vocabulary: {
            lv_label_set_text(header_label_, vocab_show_sentence_ ? "Sentence" : "Vocab");
            if (IsLinked() && !vocab_loaded_) {
                lv_label_set_text(badge_label_, "Sync");
                lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x234B82), 0);
                lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x60A5FA), 0);
                lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_REFRESH);
                lv_label_set_text(main_title_label_, "Loading...");
                lv_label_set_text(sub_label_, "Syncing vocab...");
                lv_label_set_text(status_pill_label_, "Syncing...");
                lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xB45309), 0);
            } else if (!vocab_list_.empty()) {
                const int n = static_cast<int>(vocab_list_.size());
                const int idx = vocab_index_ % n;
                const auto& v = vocab_list_[idx];
                char hdr[24];
                snprintf(hdr, sizeof(hdr), "%d / %d", idx + 1, n);
                lv_label_set_text(badge_label_, hdr);
                lv_obj_set_style_bg_color(icon_circle_,
                    lv_color_hex(v.needs_review ? 0x4A3714 : 0x164234), 0);
                lv_obj_set_style_text_color(hero_icon_label_,
                    lv_color_hex(v.needs_review ? 0xFBBF24 : 0x34D399), 0);
                lv_label_set_text(hero_icon_label_,
                    v.needs_review ? MATERIAL_SYMBOLS_REFRESH : MATERIAL_SYMBOLS_CHECK_CIRCLE);
                if (vocab_show_sentence_) {
                    lv_label_set_text(main_title_label_, v.example.c_str());
                    lv_label_set_text(sub_label_,
                        v.example_translation.empty() ? v.meaning.c_str() : v.example_translation.c_str());
                } else {
                    lv_label_set_text(main_title_label_, v.word.c_str());
                    if (!v.ipa.empty()) {
                        lv_label_set_text(ipa_label_, v.ipa.c_str());
                        lv_obj_clear_flag(ipa_label_, LV_OBJ_FLAG_HIDDEN);
                    }
                    lv_label_set_text(sub_label_, v.meaning.c_str());
                }
                lv_label_set_text(status_pill_label_,
                    vocab_show_sentence_ ? "PWR: Practice" : (v.needs_review ? "Review • PWR" : "PWR: Practice"));
                lv_obj_set_style_bg_color(status_pill_,
                    lv_color_hex(v.needs_review ? 0xB45309 : 0x15803D), 0);
            } else {
                lv_label_set_text(badge_label_, "0 / 0");
                lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x234B82), 0);
                lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x60A5FA), 0);
                lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_REFRESH);
                lv_label_set_text(main_title_label_, "No words yet");
                lv_label_set_text(sub_label_, "Check web lesson");
                lv_label_set_text(status_pill_label_, "PWR: Sync");
                lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xB45309), 0);
            }
            lv_label_set_text(hint_label_, "Vol:Word  Hold+:Exit");
            break;
        }
        case Section::Speaking: {
            lv_label_set_text(header_label_, "Speaking");
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x234B82), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x60A5FA), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_MIC);
            lv_label_set_text(main_title_label_, lesson_speaking_.title.c_str());
            lv_label_set_text(sub_label_, "Q&A Practice");
            lv_label_set_text(status_pill_label_, "PWR: Start");
            lv_label_set_text(hint_label_, "Vol:Switch  Hold+:Exit");
            break;
        }
        case Section::Presentation: {
            lv_label_set_text(header_label_, "Present");
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x2E2459), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0xA78BFA), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_MIC);
            lv_label_set_text(main_title_label_, speaking_.title.c_str());
            lv_label_set_text(sub_label_, "Mini Speech (+20*)");
            lv_label_set_text(status_pill_label_, "PWR: Start");
            lv_label_set_text(hint_label_, "Vol:Switch  Hold+:Exit");
            break;
        }
        case Section::Listening: {
            lv_label_set_text(header_label_, "Listen");
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x1E4652), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x34D399), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_HEADPHONES);
            lv_label_set_text(main_title_label_, listening_.title.c_str());
            lv_label_set_text(sub_label_, "Listen & Answer");
            lv_label_set_text(status_pill_label_, "PWR: Listen");
            lv_label_set_text(hint_label_, "Vol:Switch  Hold+:Exit");
            break;
        }
        case Section::Rewards:
        case Section::Pairing: {
            if (pair_code_.empty() || pair_qr_url_.empty()) {
                pair_code_ = ComputeFixedPairCode(&pair_qr_url_);
            }
            const int page = std::clamp(profile_action_index_, 0, 2);
            char pbuf[12];
            snprintf(pbuf, sizeof(pbuf), "%d/3", page + 1);
            lv_label_set_text(badge_label_, pbuf);

            if (page == 0) {
                lv_label_set_text(header_label_, "Profile");
                lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x4A3714), 0);
                lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0xFBBF24), 0);
                lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_STAR);
                if (IsLinked()) {
                    std::string stars_big = std::to_string(today_.stars) + " Stars";
                    lv_label_set_text(main_title_label_, stars_big.c_str());
                    std::string sub = today_.student_name + "  (" + today_.level + ")";
                    lv_label_set_text(sub_label_, sub.c_str());
                    lv_label_set_text(status_pill_label_, "PWR: Sync");
                } else {
                    lv_label_set_text(main_title_label_, "Not Linked");
                    lv_label_set_text(sub_label_, "Swipe to Page 2 to Link");
                    lv_label_set_text(status_pill_label_, "PWR: Link Now");
                }
                lv_label_set_text(hint_label_, "Vol:Page  Hold+:Exit");
            } else if (page == 1) {
                lv_label_set_text(header_label_, "Link");
                lv_obj_add_flag(icon_circle_, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(status_pill_, LV_OBJ_FLAG_HIDDEN);
                RenderEmbeddedQrLocked(pair_qr_url_);
                if (link_qr_canvas_) lv_obj_clear_flag(link_qr_canvas_, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_pad_top(main_title_label_, 8, 0);
                std::string pin_txt = "Code: " + pair_code_;
                lv_label_set_text(main_title_label_, pin_txt.c_str());
                std::string sub_txt = IsLinked() ? ("Linked: " + today_.student_name) : "learn.globy.tech";
                lv_label_set_text(sub_label_, sub_txt.c_str());
                lv_label_set_text(hint_label_, "Vol:Page  PWR:Zoom QR");
            } else {
                lv_label_set_text(header_label_, "Disconnect");
                lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x451A1A), 0);
                lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0xF87171), 0);
                lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_CLOSE);
                if (!IsLinked()) {
                    lv_label_set_text(main_title_label_, "Not Linked");
                    lv_label_set_text(sub_label_, "No active account");
                    lv_obj_add_flag(status_pill_, LV_OBJ_FLAG_HIDDEN);
                    lv_label_set_text(hint_label_, "Vol:Page  Hold+:Exit");
                } else if (!disconnect_confirm_) {
                    lv_label_set_text(main_title_label_, today_.student_name.c_str());
                    lv_label_set_text(sub_label_, "Unlink this speaker?");
                    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xB91C1C), 0);
                    lv_label_set_text(status_pill_label_, "PWR: Disconnect");
                    lv_label_set_text(hint_label_, "Vol:Page  Hold+:Exit");
                } else {
                    lv_obj_set_style_border_width(card_, 2, 0);
                    lv_obj_set_style_border_color(card_, lv_color_hex(0xEF4444), 0);
                    lv_label_set_text(main_title_label_, "Confirm Unlink?");
                    lv_label_set_text(sub_label_, "Local data will clear");
                    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xDC2626), 0);
                    lv_label_set_text(status_pill_label_, "PWR: Yes, Unlink");
                    lv_label_set_text(hint_label_, "Vol:Cancel  PWR:Confirm");
                }
            }
            break;
        }
        default:
            break;
    }

    // Live turn indicator for Hear + See + Read practice
    const Section sec = active_section_.load();
    if (sec == Section::Vocabulary || sec == Section::Speaking ||
        sec == Section::Presentation || sec == Section::Today) {
        const int st = device_state_.load();
        if (st == 4) { // kDeviceStateConnecting
            lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xD97706), 0);
            lv_label_set_text(status_pill_label_, "Connecting AI...");
        } else if (st == 5) { // kDeviceStateListening -> Student's turn!
            lv_obj_set_style_border_width(card_, 2, 0);
            lv_obj_set_style_border_color(card_, lv_color_hex(0x10B981), 0);
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x065F46), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x34D399), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_MIC);
            lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0x059669), 0);
            lv_label_set_text(status_pill_label_, "* Your Turn! Speak");
            if (!pulse_timer_) {
                pulse_on_ = false;
                pulse_timer_ = lv_timer_create(&GlobyLearn::PulseTimerCb, 500, this);
            }
        } else if (st == 6) { // kDeviceStateSpeaking -> AI is speaking!
            if (pulse_timer_) {
                lv_timer_delete(pulse_timer_);
                pulse_timer_ = nullptr;
            }
            lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x1D4ED8), 0);
            lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x93C5FD), 0);
            lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_VOLUME_UP);
            lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0x2563EB), 0);
            lv_label_set_text(status_pill_label_, "AI Speaking...");
        } else {
            if (pulse_timer_) {
                lv_timer_delete(pulse_timer_);
                pulse_timer_ = nullptr;
            }
            if (has_last_score_) {
                char score_buf[40];
                if (last_score_ >= 85) {
                    snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Great!", last_score_);
                    lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x164234), 0);
                    lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0x34D399), 0);
                    lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_STAR);
                    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0x15803D), 0);
                    lv_obj_set_style_border_color(card_, lv_color_hex(0x34D399), 0);
                } else if (last_score_ >= 60) {
                    snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Good!", last_score_);
                    lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x4A3714), 0);
                    lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0xFBBF24), 0);
                    lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_CHECK_CIRCLE);
                    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xB45309), 0);
                    lv_obj_set_style_border_color(card_, lv_color_hex(0xFBBF24), 0);
                } else {
                    snprintf(score_buf, sizeof(score_buf), "Score: %d/100 - Try Again", last_score_);
                    lv_obj_set_style_bg_color(icon_circle_, lv_color_hex(0x4C1D24), 0);
                    lv_obj_set_style_text_color(hero_icon_label_, lv_color_hex(0xF87171), 0);
                    lv_label_set_text(hero_icon_label_, MATERIAL_SYMBOLS_REFRESH);
                    lv_obj_set_style_bg_color(status_pill_, lv_color_hex(0xB91C1C), 0);
                    lv_obj_set_style_border_color(card_, lv_color_hex(0xF87171), 0);
                }
                lv_obj_set_style_border_width(card_, 2, 0);
                lv_label_set_text(status_pill_label_, score_buf);
            }
        }
    } else if (pulse_timer_) {
        lv_timer_delete(pulse_timer_);
        pulse_timer_ = nullptr;
    }

    host_->UnlockDisplay();
}

} // namespace globy
