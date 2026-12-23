#include "boo_remote.h"

#include "application.h"
#include "audio_codec.h"
#include "boo_alarm.h"
#include "boo_pet_items.h"
#include "boo_remarks.h"
#include "boo_finger.h"
#include "boo_wake_mode.h"
#include "backlight.h"
#include "assets.h"
#include "board.h"
#include "display/lvgl_display/lvgl_display.h"
#include "mcp_server.h"
#include "settings.h"
#include "system_info.h"

#include <cJSON.h>
#include <esp_app_desc.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_timer.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#include <memory>

#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>

#define TAG "BooRemote"

namespace {
#if CONFIG_BOO_PET_ONLY
constexpr bool kHasAssistant = false;
#else
constexpr bool kHasAssistant = true;
#endif
constexpr int kPort = 8090;
constexpr int kMaxBody = 4096;

std::function<void()> wake_up_;
std::function<std::string()> extra_status_;
std::function<void(int, int, bool)> orientation_;
std::function<void(int, bool)> shake_;
std::function<void(int)> boot_mode_;
std::function<void(int)> use_mode_;
std::function<void(const BooRemote::PetCommand&)> pet_;
std::function<void(int)> wake_mode_;

std::atomic<int64_t> last_request_us_{0};

bool IsAuthorized(httpd_req_t* req) {
    char sent[80] = {};
    if (httpd_req_get_hdr_value_str(req, "X-Boo-Key", sent, sizeof(sent)) != ESP_OK) {
        return false;
    }
    Settings settings("websocket", false);
    const std::string key = settings.GetString("remote_key");
    if (key.size() < 16 || key.size() != strlen(sent)) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < key.size(); i++) {
        diff |= key[i] ^ sent[i];
    }
    const bool ok = diff == 0;
    if (ok) {
        last_request_us_ = esp_timer_get_time();
    }
    return ok;
}

esp_err_t Reject(httpd_req_t* req, const char* status) {
    httpd_resp_set_status(req, status);
    return httpd_resp_send(req, "", 0);
}

std::string GetStatus() {
    std::string json = Board::GetInstance().GetDeviceStatusJson();
    const std::string version = esp_app_get_description()->version;
    if (!json.empty() && json.back() == '}') {
        json.pop_back();
        Settings settings("wifi", false);
        // The display reports the dimmed value while it rests, the app needs the chosen one
        Settings display("display", false);
        json += ",\"brightness_set\":" + std::to_string(display.GetInt("brightness", 75));
        json += ",\"uptime_s\":" + std::to_string(esp_timer_get_time() / 1000000) +
                (extra_status_ ? "," + extra_status_() : std::string());
        std::string wake;
        auto& audio = Application::GetInstance().GetAudioService();
        const auto words = audio.GetWakeWords();
        if (!words.empty()) {
            wake = words.front();
        }
        cJSON* text = cJSON_CreateString(wake.c_str());
        char* quoted = cJSON_PrintUnformatted(text);
        const int mode = BooWakeMode::Clamp(Settings("wake", false).GetInt("mode", BooWakeMode::kAlways));
        json += std::string(",\"nur_tama\":") + (kHasAssistant ? "false" : "true");
        json += ",\"wake\":{\"text\":" + std::string(quoted != nullptr ? quoted : "\"\"") +
                ",\"on\":" + (audio.IsWakeWordRunning() ? "true" : "false") +
                ",\"mode\":" + std::to_string(mode) + "}";
        cJSON_free(quoted);
        cJSON_Delete(text);
        json += ",\"heap\":{\"internal\":" +
                std::to_string(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) + ",\"internal_min\":" +
                std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)) + ",\"psram\":" +
                std::to_string(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)) + "}";
        json += ",\"dim_min\":" + std::to_string(settings.GetInt("sleep_dim_min", -1)) +
                ",\"off_min\":" + std::to_string(settings.GetInt("sleep_off_min", -1)) +
                ",\"picture_ok\":" + (Assets::GetInstance().partition_valid() ? "true" : "false") +
                ",\"version\":\"" + version + "\"}";
    }
    return json;
}

esp_err_t HandleStatus(httpd_req_t* req) {
    if (!IsAuthorized(req)) {
        return Reject(req, "403 Forbidden");
    }
    const std::string json = GetStatus();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json.data(), json.size());
}

// Tests the wake word with recorded speech: 16 kHz, 16 bit, mono, at most 6 seconds.
// X-Boo-Ph can name other sounds to try, separated by '|'.
esp_err_t HandleWakeProbe(httpd_req_t* req) {
    if (!IsAuthorized(req)) {
        return Reject(req, "403 Forbidden");
    }
    if (req->content_len < 3200 || req->content_len > 192000) {
        return Reject(req, "400 Bad Request");
    }
    struct Job {
        int16_t* data = nullptr;
        size_t bytes = 0;
        float result = -1;
        std::string candidates;
        std::string heard;
        SemaphoreHandle_t done = xSemaphoreCreateBinary();
        ~Job() {
            heap_caps_free(data);
            vSemaphoreDelete(done);
        }
    };
    Job job;
    job.bytes = req->content_len;
    char candidates[400] = {};
    if (httpd_req_get_hdr_value_str(req, "X-Boo-Ph", candidates, sizeof(candidates)) == ESP_OK) {
        job.candidates = candidates;
    }
    job.data = static_cast<int16_t*>(heap_caps_malloc(job.bytes, MALLOC_CAP_SPIRAM));
    if (job.data == nullptr) {
        return Reject(req, "503 Service Unavailable");
    }
    size_t received = 0;
    while (received < job.bytes) {
        int ret = httpd_req_recv(req, reinterpret_cast<char*>(job.data) + received,
                                 job.bytes - received);
        if (ret <= 0) {
            return ESP_FAIL;
        }
        received += ret;
    }
    auto run = [](void* arg) {
        auto* job = static_cast<Job*>(arg);
        job->result = Application::GetInstance().GetAudioService().ProbeWakeWord(
            job->data, job->bytes / sizeof(int16_t), job->candidates, &job->heard);
        xSemaphoreGive(job->done);
        vTaskSuspend(nullptr);  // Deleted by the creator, which owns the stack
    };
    TaskHandle_t task = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(run, "wake_probe", 16384, &job, 2, &task, 1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        return Reject(req, "503 Service Unavailable");
    }
    xSemaphoreTake(job.done, portMAX_DELAY);
    vTaskDelay(pdMS_TO_TICKS(10));
    vTaskDeleteWithCaps(task);
    httpd_resp_set_type(req, "application/json");
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "prob", job.result);
    cJSON_AddStringToObject(root, "heard", job.heard.c_str());
    char* text = cJSON_PrintUnformatted(root);
    const std::string json = text != nullptr ? text : "{}";
    cJSON_free(text);
    cJSON_Delete(root);
    return httpd_resp_send(req, json.data(), json.size());
}

// What the screen shows right now, as JPEG. Drawn on the main task, which has the stack for it.
esp_err_t HandlePicture(httpd_req_t* req) {
    if (!IsAuthorized(req)) {
        return Reject(req, "403 Forbidden");
    }
    struct Job {
        std::string jpeg;
        bool ok = false;
        SemaphoreHandle_t done = xSemaphoreCreateBinary();
        ~Job() { vSemaphoreDelete(done); }
    };
    auto job = std::make_shared<Job>();
    Application::GetInstance().Schedule([job]() {
        auto display = static_cast<LvglDisplay*>(Board::GetInstance().GetDisplay());
        job->ok = display != nullptr && display->SnapshotToJpeg(job->jpeg, 85);
        xSemaphoreGive(job->done);
    });
    if (xSemaphoreTake(job->done, pdMS_TO_TICKS(3000)) != pdTRUE || !job->ok) {
        return Reject(req, "503 Service Unavailable");
    }
    httpd_resp_set_type(req, "image/jpeg");
    return httpd_resp_send(req, job->jpeg.data(), job->jpeg.size());
}

// Body, all optional: {"volume":0-100,"brightness":5-100,"dim_min":0-1440,"off_min":0-1440,
// "orient_mode":0-2,"orient_dir":-1|1,"orient_calibrate":true,"assets_url":"http://...",
// "pet":{"do":"apfel","show":0|1,"szene":0-4,"ton":0|1,"erinnern":0|1,"leiste":0|1,"himmel":0|1,"figur":"kind","neu":true},
// "say":"up to 200 bytes, spoken by the server's voice","boot_mode":0-2,"wake":{"text":"...","ph":["..."],"thr":0.2},"wake_mode":0-2 (0 off, 1 always,
// 2 only on USB power),"shake":0|1,"shake_test":true,"offline_test":1 (once, at the next start),
// "use_mode":0 both|1 assistant only|2 pet only,
//"alarms":[...],"finger":{"enroll":3}|{"cancel":true}|{"delete":3}|{"clear":true},"reboot":true}.
// 0 minutes switches the step off. A finger command that cannot be done (no sensor, enrollment
// running, invalid slot) is answered with 409 and nothing else is changed.
enum class Applied { kInvalid, kBusy, kOk, kOkReboot };
// What the phone app wants to hear. During a conversation it waits, away from home there always
// is one, because the wish comes through it. Main task only.
std::string pending_say;
int say_tries = 0;

void TrySay() {
    if (pending_say.empty()) {
        return;
    }
    const std::string url = BooAlarm::GetServerUrl("boo/spruch?text=" + BooRemarks::UrlEncode(pending_say));
    if (Application::GetInstance().PlayNotification(url, "Boo", pending_say, "happy") || ++say_tries > 180) {
        pending_say.clear();
        return;
    }
    static esp_timer_handle_t timer = nullptr;
    if (timer == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = [](void*) { Application::GetInstance().Schedule([]() { TrySay(); }); };
        args.name = "boo_say";
        esp_timer_create(&args, &timer);
    }
    esp_timer_stop(timer);
    esp_timer_start_once(timer, 1000000);
}

Applied Apply(const std::string& body);

void RebootSoon() {
    ESP_LOGW(TAG, "Restart requested by the app");
    vTaskDelay(pdMS_TO_TICKS(500));
    auto& app = Application::GetInstance();
    app.Schedule([&app]() { app.Reboot(); });
}

esp_err_t HandleSet(httpd_req_t* req) {
    if (!IsAuthorized(req)) {
        return Reject(req, "403 Forbidden");
    }
    if (req->content_len == 0 || req->content_len > kMaxBody) {
        return Reject(req, "400 Bad Request");
    }
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        int ret = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (ret <= 0) {
            return ESP_FAIL;
        }
        received += ret;
    }
    const Applied applied = Apply(body);
    if (applied == Applied::kInvalid) {
        return Reject(req, "400 Bad Request");
    }
    if (applied == Applied::kBusy) {
        return Reject(req, "409 Conflict");
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, "{\"ok\":true}");
    if (applied == Applied::kOkReboot) {
        RebootSoon();
    }
    return err;
}

Applied Apply(const std::string& body) {
    cJSON* root = cJSON_Parse(body.c_str());
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return Applied::kInvalid;
    }
    const cJSON* item = cJSON_GetObjectItem(root, "volume");
    const int volume = cJSON_IsNumber(item) ? std::clamp(item->valueint, 0, 100) : -1;
    item = cJSON_GetObjectItem(root, "brightness");
    const int brightness = cJSON_IsNumber(item) ? std::clamp(item->valueint, 5, 100) : -1;
    item = cJSON_GetObjectItem(root, "dim_min");
    const int dim_min = cJSON_IsNumber(item) ? std::clamp(item->valueint, 0, 1440) : -1;
    item = cJSON_GetObjectItem(root, "off_min");
    const int off_min = cJSON_IsNumber(item) ? std::clamp(item->valueint, 0, 1440) : -1;
    item = cJSON_GetObjectItem(root, "orient_mode");
    const int orient_mode = cJSON_IsNumber(item) ? std::clamp(item->valueint, 0, 2) : -1;
    item = cJSON_GetObjectItem(root, "orient_dir");
    const int orient_dir = cJSON_IsNumber(item) ? (item->valueint < 0 ? -1 : 1) : 0;
    const bool orient_calibrate = cJSON_IsTrue(cJSON_GetObjectItem(root, "orient_calibrate"));
    item = cJSON_GetObjectItem(root, "shake");
    const int shake = cJSON_IsNumber(item) ? (item->valueint != 0 ? 1 : 0) : -1;
    const bool shake_test = cJSON_IsTrue(cJSON_GetObjectItem(root, "shake_test"));
    item = cJSON_GetObjectItem(root, "offline_test");
    const bool offline_test = cJSON_IsNumber(item) && item->valueint == 1;
    item = cJSON_GetObjectItem(root, "boot_mode");
    const int boot_mode = cJSON_IsNumber(item) ? std::clamp(item->valueint, 0, 2) : -1;
    item = cJSON_GetObjectItem(root, "wake_mode");
    // Out of range is ignored, never taken as "off"
    const int wake_mode = cJSON_IsNumber(item) && item->valueint >= BooWakeMode::kOff &&
                                  item->valueint <= BooWakeMode::kUsbOnly
                              ? item->valueint
                              : -1;
    BooRemote::PetCommand pet;
    item = cJSON_GetObjectItem(root, "pet");
    const bool has_pet = cJSON_IsObject(item);
    if (has_pet) {
        const auto number = [item](const char* name, int max) {
            const cJSON* v = cJSON_GetObjectItem(item, name);
            return cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= max ? v->valueint : -1;
        };
        const cJSON* action = cJSON_GetObjectItem(item, "do");
        pet.action = cJSON_IsString(action) ? action->valuestring : "";
        pet.show = number("show", 1);
        pet.scene = number("szene", 4);
        pet.sound = number("ton", 1);
        pet.remind = number("erinnern", 1);
        pet.wear = number("ziehe", BooPetItems::kCount - 1);
        pet.bars = number("leiste", 1);
        pet.sky = number("himmel", 1);
        const cJSON* figure = cJSON_GetObjectItem(item, "figur");
        pet.figure = cJSON_IsString(figure) ? figure->valuestring : "";
        pet.restart = cJSON_IsTrue(cJSON_GetObjectItem(item, "neu"));
    }
    item = cJSON_GetObjectItem(root, "use_mode");
    const int use_mode = kHasAssistant && cJSON_IsNumber(item) && item->valueint >= 0 && item->valueint <= BooRemote::kPetOnly ? item->valueint : -1;
    item = cJSON_GetObjectItem(root, "say");
    const std::string say = cJSON_IsString(item) && strlen(item->valuestring) <= 200 ? item->valuestring : "";
    std::string wake;
    item = cJSON_GetObjectItem(root, "wake");
    if (cJSON_IsObject(item) && cJSON_IsString(cJSON_GetObjectItem(item, "text")) &&
        cJSON_GetArraySize(cJSON_GetObjectItem(item, "ph")) > 0) {
        char* text = cJSON_PrintUnformatted(item);
        wake = text != nullptr ? text : "";
        cJSON_free(text);
        if (wake == Settings("wake", false).GetString("config")) {
            wake.clear();  // Unchanged, no restart needed
        }
    }
    item = cJSON_GetObjectItem(root, "assets_url");
    const std::string assets_url = cJSON_IsString(item) ? item->valuestring : "";
    const bool reboot = cJSON_IsTrue(cJSON_GetObjectItem(root, "reboot")) || !assets_url.empty() || !wake.empty();
    // Kept beyond root, handled after the state check
    cJSON* finger = cJSON_DetachItemFromObject(root, "finger");
    cJSON* alarms = cJSON_DetachItemFromObject(root, "alarms");
    cJSON_Delete(root);

    auto& app = Application::GetInstance();
    if (app.GetDeviceState() == kDeviceStateUpgrading || app.GetDeviceState() == kDeviceStateStarting) {
        // As before 2.15: the reminders are taken over even while busy
        BooAlarm::SetFromJson(alarms);
        cJSON_Delete(alarms);
        cJSON_Delete(finger);
        return Applied::kBusy;
    }
    // Runs in the task of the sensor, the answer comes at once. If it is refused, nothing of
    // this request is changed.
    const bool finger_ok = finger == nullptr || BooFinger::HandleCommand(finger);
    cJSON_Delete(finger);
    if (!finger_ok) {
        cJSON_Delete(alarms);
        return Applied::kBusy;
    }
    BooAlarm::SetFromJson(alarms);
    cJSON_Delete(alarms);
    // Settings are written on the main task like all other changes
    app.Schedule([volume, brightness, dim_min, off_min, orient_mode, orient_dir, orient_calibrate,
                  shake, shake_test, offline_test, boot_mode, wake_mode, wake, assets_url, has_pet, pet, use_mode, say]() {
        auto& board = Board::GetInstance();
        if (wake_up_) {
            wake_up_();
        }
        if (volume >= 0) {
            board.GetAudioCodec()->SetOutputVolume(volume);
        }
        if (brightness >= 0 && board.GetBacklight() != nullptr) {
            {
                Settings settings("display", true);
                settings.SetInt("brightness", brightness);
            }
            board.GetBacklight()->SetBrightness(brightness);
        }
        if (dim_min >= 0 || off_min >= 0) {
            // PowerSaveTimer picks these up by itself
            Settings settings("wifi", true);
            if (dim_min >= 0) {
                settings.SetInt("sleep_dim_min", dim_min);
            }
            if (off_min >= 0) {
                settings.SetInt("sleep_off_min", off_min);
            }
        }
        if ((orient_mode >= 0 || orient_dir != 0 || orient_calibrate) && orientation_) {
            orientation_(orient_mode, orient_dir, orient_calibrate);
        }
        if ((shake >= 0 || shake_test) && shake_) {
            shake_(shake, shake_test);
        }
        if (offline_test) {
            Settings settings("display", true);  // The next start acts as if there were no network
            settings.SetInt("offline_test", 1);
        }
        if (boot_mode >= 0 && boot_mode_) {
            boot_mode_(boot_mode);
        }
        if (wake_mode >= 0 && wake_mode_) {
            wake_mode_(wake_mode);
        }
        if (use_mode >= 0 && use_mode_) {
            use_mode_(use_mode);
        }
        if (has_pet && pet_) {
            pet_(pet);
        }
        if (!say.empty()) {
            pending_say = say;
            say_tries = 0;
            TrySay();
        }
        if (!wake.empty()) {
            Settings settings("wake", true);
            settings.SetString("config", wake);
        }
        if (!assets_url.empty()) {
            Settings settings("assets", true);
            settings.SetString("download_url", assets_url);
            settings.SetString("next_name", pet.figure);
        }
    });
    return reboot ? Applied::kOkReboot : Applied::kOk;
}

struct FigureJob {
    std::string figure;
    std::function<void(bool)> done;
};

void FigureTask(void* arg) {
    std::unique_ptr<FigureJob> job(static_cast<FigureJob*>(arg));
    std::string body;
    {
        auto http = Board::GetInstance().GetNetwork()->CreateHttp(0);
        if (http) {
            http->SetTimeout(10000);
            http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
            http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
            http->SetHeader("Accept-Encoding", "identity");
            if (http->Open("GET", BooAlarm::GetServerUrl("boo/figur?name=" + job->figure))) {
                auto status = http->GetStatusCode();
                char buffer[256];
                while (status && *status == 200 && body.size() < 1024) {
                    auto size = http->Read(buffer, sizeof(buffer));
                    if (!size || *size == 0) {
                        break;
                    }
                    body.append(buffer, *size);
                }
            }
            http->Close();
        }
    }
    cJSON* root = cJSON_Parse(body.c_str());
    const cJSON* item = cJSON_GetObjectItem(root, "url");
    const std::string url = cJSON_IsString(item) ? item->valuestring : "";
    cJSON_Delete(root);
    ESP_LOGI(TAG, "Figure %s: %s", job->figure.c_str(), url.empty() ? "no answer" : "ready to load");
    Application::GetInstance().Schedule([url, figure = job->figure, done = job->done]() {
        if (!url.empty()) {
            Settings settings("assets", true);
            settings.SetString("download_url", url);
            settings.SetString("next_name", figure);
        }
        done(!url.empty());
    });
    job.reset();
    vTaskDelete(nullptr);
}

// Only the server can call these, the language model does not see them
void AddTools() {
    auto& mcp = McpServer::GetInstance();
    mcp.AddUserOnlyTool("self.boo.status", "Settings and state for the phone app", PropertyList(),
                        [](const PropertyList&) -> ReturnValue { return GetStatus(); });
    mcp.AddUserOnlyTool("self.boo.set", "Change settings from the phone app",
                        PropertyList({Property("json", kPropertyTypeString)}),
                        [](const PropertyList& properties) -> ReturnValue {
                            const Applied applied = Apply(properties["json"].value<std::string>());
                            if (applied == Applied::kOkReboot) {
                                // The answer is sent by the main task, so do not block it
                                static esp_timer_handle_t timer = nullptr;
                                if (timer == nullptr) {
                                    esp_timer_create_args_t args = {};
                                    args.callback = [](void*) {
                                        Application::GetInstance().Schedule(
                                            []() { Application::GetInstance().Reboot(); });
                                    };
                                    args.name = "boo_reboot";
                                    esp_timer_create(&args, &timer);
                                }
                                esp_timer_start_once(timer, 1500000);
                            }
                            return applied == Applied::kOk || applied == Applied::kOkReboot;
                        });
}

// Changes made while the device was off or away come with the answer to the start request
void TakeFromStartRequest() {
    static esp_timer_handle_t timer = nullptr;
    esp_timer_create_args_t args = {};
    args.callback = [](void*) {
        Application::GetInstance().Schedule([]() {
            if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle ||
                Application::GetInstance().IsOffline()) {
                return;
            }
            esp_timer_stop(timer);
            std::string body;
            {
                Settings settings("websocket", true);
                body = settings.GetString("set");
                if (body.empty()) {
                    return;
                }
                settings.EraseKey("set");  // First, so that a restart does not repeat it
            }
            if (Apply(body) == Applied::kOkReboot) {
                RebootSoon();
            }
        });
    };
    args.name = "boo_set";
    args.skip_unhandled_events = true;
    if (esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 2 * 1000000ULL);
    }
}
}  // namespace

int64_t BooRemote::LastRequestUs() { return last_request_us_; }

void BooRemote::Start(std::function<void()> wake_up,
                      std::function<void(int, int, bool)> orientation,
                      std::function<void(int, bool)> shake, std::function<void(int)> boot_mode,
                      std::function<void(int)> wake_mode,
                      std::function<void(const PetCommand&)> pet,
                      std::function<void(int)> use_mode,
                      std::function<std::string()> extra_status) {
    static httpd_handle_t server = nullptr;
    static bool started = false;
    wake_up_ = std::move(wake_up);
    extra_status_ = std::move(extra_status);
    orientation_ = std::move(orientation);
    shake_ = std::move(shake);
    boot_mode_ = std::move(boot_mode);
    use_mode_ = std::move(use_mode);
    wake_mode_ = std::move(wake_mode);
    pet_ = std::move(pet);
    if (!started) {
        started = true;
        AddTools();
        TakeFromStartRequest();
    }
    if (server != nullptr) {
        return;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = kPort;
    config.ctrl_port = 32790;  // The Wi-Fi setup page uses the default one
    config.stack_size = 6144;
    config.task_priority = 2;
    config.max_open_sockets = 2;
    config.lru_purge_enable = true;
    if (esp_err_t err = httpd_start(&server, &config); err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start: %s", esp_err_to_name(err));
        server = nullptr;
        return;
    }
    httpd_uri_t status = {};
    status.uri = "/boo/status";
    status.method = HTTP_GET;
    status.handler = HandleStatus;
    httpd_register_uri_handler(server, &status);
    httpd_uri_t probe = {};
    probe.uri = "/boo/weckprobe";
    probe.method = HTTP_POST;
    probe.handler = HandleWakeProbe;
    httpd_register_uri_handler(server, &probe);
    httpd_uri_t picture = {};
    picture.uri = "/boo/bild";
    picture.method = HTTP_GET;
    picture.handler = HandlePicture;
    httpd_register_uri_handler(server, &picture);
    httpd_uri_t set = {};
    set.uri = "/boo/set";
    set.method = HTTP_POST;
    set.handler = HandleSet;
    httpd_register_uri_handler(server, &set);
    ESP_LOGI(TAG, "Ready on port %d", kPort);
}

void BooRemote::RequestFigure(const std::string& figure, std::function<void(bool)> done) {
    auto job = std::make_unique<FigureJob>(FigureJob{figure, done});
    if (xTaskCreate(FigureTask, "boo_figure", 6144, job.get(), 2, nullptr) == pdPASS) {
        job.release();
    } else {
        done(false);
    }
}

int BooRemote::StoredUseMode() {
    return kHasAssistant ? std::clamp<int>(Settings("display", false).GetInt("use_mode", 0), 0, kPetOnly) : kPetOnly;
}

namespace {
std::function<bool()> may_post_;

// One question: sends the state, the server answers as soon as the app wants something, after 25 s
// at the latest. Returns the pause until the next one in seconds.
int Post() {
    std::string body;
    {
        auto http = Board::GetInstance().GetNetwork()->CreateHttp(0);
        if (!http) {
            return 30;
        }
        http->SetTimeout(35000);
        http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
        http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
        http->SetHeader("Content-Type", "application/json");
        http->SetHeader("Accept-Encoding", "identity");
        http->SetContent(GetStatus());
        if (http->Open("POST", BooAlarm::GetServerUrl("boo/post"))) {
            auto status = http->GetStatusCode();
            char buffer[512];
            while (status && *status == 200 && body.size() < kMaxBody) {
                auto size = http->Read(buffer, sizeof(buffer));
                if (!size || *size == 0) {
                    break;
                }
                body.append(buffer, *size);
            }
        }
        http->Close();
    }
    cJSON* root = cJSON_Parse(body.c_str());
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return 30;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(root, "aktiv"))) {
        last_request_us_ = esp_timer_get_time();  // Keeps the network on
    }
    const cJSON* pause = cJSON_GetObjectItem(root, "pause");
    const int seconds = cJSON_IsNumber(pause) ? std::clamp(pause->valueint, 0, 300) : 5;
    bool reboot = cJSON_IsTrue(cJSON_GetObjectItem(root, "update"));  // The next start loads it
    const cJSON* command = nullptr;
    cJSON_ArrayForEach(command, cJSON_GetObjectItem(root, "set")) {
        char* text = cJSON_PrintUnformatted(command);
        if (text != nullptr) {
            reboot = Apply(text) == Applied::kOkReboot || reboot;
            cJSON_free(text);
        }
    }
    cJSON_Delete(root);
    if (reboot) {
        RebootSoon();
        return 60;
    }
    vTaskDelay(pdMS_TO_TICKS(500));  // The changes are made on the main task
    return seconds;
}
}  // namespace

void BooRemote::StartPost(std::function<bool()> may) {
    if (may_post_) {
        return;
    }
    may_post_ = std::move(may);
    xTaskCreate(
        [](void*) {
            while (true) {
                const int seconds = may_post_() ? Post() : 3;
                vTaskDelay(pdMS_TO_TICKS(std::max(1, seconds * 1000)));
            }
        },
        "boo_post", 8192, nullptr, 2, nullptr);
}
