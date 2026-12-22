#include "boo_alarm.h"

#include "application.h"
#include "assets/lang_config.h"
#include "boo_alarm_list.h"
#include "local_server.h"
#include "settings.h"

#include <wifi_manager.h>
#include <esp_log.h>
#include <esp_timer.h>

#include <ctime>
#include <limits>
#include <mutex>
#include <utility>

#define TAG "BooAlarm"

namespace {
constexpr int64_t kClockValid = 1700000000;  // The clock starts in 1970 until the server answers

std::mutex mutex_;
BooAlarmList list_;
std::function<void()> wake_up_;
esp_timer_handle_t timer_ = nullptr;
bool server_list_checked_ = false;

int64_t Now() { return static_cast<int64_t>(time(nullptr)); }

BooAlarmList::Repeat ParseRepeat(const cJSON* item) {
    const std::string value = cJSON_IsString(item) ? item->valuestring : "";
    return value == "d"   ? BooAlarmList::Repeat::kDaily
           : value == "w" ? BooAlarmList::Repeat::kWeekdays
           : value == "7" ? BooAlarmList::Repeat::kWeekly
                          : BooAlarmList::Repeat::kNone;
}

const char* RepeatName(BooAlarmList::Repeat repeat) {
    switch (repeat) {
        case BooAlarmList::Repeat::kDaily:
            return "d";
        case BooAlarmList::Repeat::kWeekdays:
            return "w";
        case BooAlarmList::Repeat::kWeekly:
            return "7";
        default:
            return "";
    }
}

// Reads "at" (stored list) or "in" (server list)
std::vector<BooAlarmList::Alarm> Parse(const cJSON* array, int64_t now) {
    std::vector<BooAlarmList::Alarm> result;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, array) {
        const cJSON* id = cJSON_GetObjectItem(item, "id");
        const cJSON* at = cJSON_GetObjectItem(item, "at");
        const cJSON* in = cJSON_GetObjectItem(item, "in");
        const cJSON* text = cJSON_GetObjectItem(item, "text");
        if (!cJSON_IsNumber(id) || !cJSON_IsString(text) ||
            (!cJSON_IsNumber(at) && !cJSON_IsNumber(in))) {
            continue;
        }
        BooAlarmList::Alarm alarm;
        alarm.id = id->valueint;
        alarm.at = cJSON_IsNumber(at) ? static_cast<int64_t>(at->valuedouble)
                                      : now + static_cast<int64_t>(in->valuedouble);
        alarm.text = std::string(text->valuestring).substr(0, 400);
        alarm.repeat = ParseRepeat(cJSON_GetObjectItem(item, "rep"));
        result.push_back(std::move(alarm));
        if (result.size() >= BooAlarmList::kMaxAlarms) {
            break;
        }
    }
    return result;
}

// Main task, mutex held
void Save() {
    cJSON* array = cJSON_CreateArray();
    for (const auto& alarm : list_.alarms()) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "id", alarm.id);
        cJSON_AddNumberToObject(item, "at", static_cast<double>(alarm.at));
        cJSON_AddStringToObject(item, "text", alarm.text.c_str());
        cJSON_AddStringToObject(item, "rep", RepeatName(alarm.repeat));
        cJSON_AddItemToArray(array, item);
    }
    cJSON* fired = cJSON_CreateArray();
    for (const auto& entry : list_.fired()) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "id", entry.id);
        cJSON_AddNumberToObject(item, "when", static_cast<double>(entry.when));
        cJSON_AddItemToArray(fired, item);
    }
    char* list_text = cJSON_PrintUnformatted(array);
    char* fired_text = cJSON_PrintUnformatted(fired);
    if (list_text != nullptr && fired_text != nullptr) {
        Settings settings("boo_alarm", true);
        if (settings.GetString("list") != list_text) {
            settings.SetString("list", list_text);
        }
        if (settings.GetString("fired") != fired_text) {
            settings.SetString("fired", fired_text);
        }
    }
    cJSON_free(list_text);
    cJSON_free(fired_text);
    cJSON_Delete(array);
    cJSON_Delete(fired);
}

void Load() {
    Settings settings("boo_alarm", false);
    cJSON* array = cJSON_Parse(settings.GetString("list").c_str());
    cJSON* fired = cJSON_Parse(settings.GetString("fired").c_str());
    std::lock_guard<std::mutex> lock(mutex_);
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, fired) {
        const cJSON* id = cJSON_GetObjectItem(item, "id");
        const cJSON* when = cJSON_GetObjectItem(item, "when");
        if (cJSON_IsNumber(id) && cJSON_IsNumber(when)) {
            list_.fired().push_back({id->valueint, static_cast<int64_t>(when->valuedouble)});
        }
    }
    list_.alarms() = Parse(array, 0);
    cJSON_Delete(array);
    cJSON_Delete(fired);
}

// The answer to the start request carries the list too. Main task, once per start.
void TakeListFromStartRequest() {
    Settings settings("websocket", true);
    const std::string text = settings.GetString("alarms");
    if (text.empty()) {
        return;
    }
    settings.EraseKey("alarms");
    cJSON* array = cJSON_Parse(text.c_str());
    if (cJSON_IsArray(array)) {
        std::lock_guard<std::mutex> lock(mutex_);
        list_.Replace(Parse(array, Now()), Now());
        Save();
    }
    cJSON_Delete(array);
}

}  // namespace

std::string BooAlarm::GetServerUrl(const std::string& path) {
    std::string url = LocalServer::GetReachableUrl("local_ota");
    if (url.empty()) {
        url = CONFIG_OTA_URL;
    }
    const auto pos = url.rfind("ota/");
    if (pos == std::string::npos) {
        return "";
    }
    return url.substr(0, pos) + path;
}

namespace {

// Main task
void Check() {
    auto& app = Application::GetInstance();
    const auto state = app.GetDeviceState();
    const bool offline = state == kDeviceStateWifiConfiguring || app.IsOffline() ||
                         !WifiManager::GetInstance().IsConnected();
    if (state != kDeviceStateIdle && !offline) {
        return;  // Busy, for example in a conversation: ring afterwards
    }
    if (!offline && !server_list_checked_) {
        server_list_checked_ = true;
        TakeListFromStartRequest();
    }
    BooAlarmList::Alarm alarm;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto* due = list_.Due(Now());
        if (due == nullptr) {
            return;
        }
        alarm = *due;
    }
    if (wake_up_) {
        wake_up_();
    }
    ESP_LOGI(TAG, "Reminder %d is due", alarm.id);
    if (offline) {
        app.Alert("Erinnerung", alarm.text.c_str(), "bell", Lang::Sounds::OGG_EXCLAMATION);
    } else if (!app.PlayNotification(BooAlarm::GetServerUrl("boo/ansage?id=" + std::to_string(alarm.id)), "Erinnerung", alarm.text)) {
        return;  // The previous one is still being cleaned up, try again in a second
    }
    std::lock_guard<std::mutex> lock(mutex_);
    list_.MarkFired(alarm.id, Now());
    Save();
}

void Tick() {
    if (Now() < kClockValid) {
        return;
    }
    if (server_list_checked_) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (list_.Due(Now()) == nullptr) {
            return;
        }
    }
    Application::GetInstance().Schedule([]() { Check(); });
}
}  // namespace

void BooAlarm::Start(std::function<void()> wake_up) {
    if (timer_ != nullptr) {
        return;
    }
    wake_up_ = std::move(wake_up);
    Load();
    esp_timer_create_args_t args = {};
    args.callback = [](void*) { Tick(); };
    args.name = "boo_alarm";
    args.skip_unhandled_events = true;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer_));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer_, 1000000));
}

void BooAlarm::SetFromJson(const cJSON* list) {
    if (!cJSON_IsArray(list) || Now() < kClockValid) {
        return;
    }
    // Settings are written on the main task like all other changes
    Application::GetInstance().Schedule([incoming = Parse(list, Now())]() {
        std::lock_guard<std::mutex> lock(mutex_);
        list_.Replace(incoming, Now());
        Save();
        ESP_LOGI(TAG, "%u reminders", static_cast<unsigned>(list_.alarms().size()));
    });
}

int64_t BooAlarm::SecondsToNext() {
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t at = list_.NextAt();
    return at == 0 || Now() < kClockValid ? std::numeric_limits<int64_t>::max() : at - Now();
}

void BooAlarm::SaveSleepStage(int stage) {
    Settings settings("boo_alarm", true);
    settings.SetInt("stage", stage);
}

std::string BooAlarm::GetStatusJson() {
    const int stage = Settings("boo_alarm", false).GetInt("stage", 0);
    const int64_t next = SecondsToNext();
    std::lock_guard<std::mutex> lock(mutex_);
    return "{\"count\":" + std::to_string(list_.alarms().size()) + ",\"next\":" +
           (next == std::numeric_limits<int64_t>::max() ? "null" : std::to_string(next)) +
           ",\"stage\":" + std::to_string(stage) + ",\"clock\":" + std::to_string(Now()) + "}";
}
