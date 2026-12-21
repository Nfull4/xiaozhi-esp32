#include "boo_finger.h"

#include "application.h"
#include "board.h"
#include "boo_finger_core.h"
#include "config.h"
#include "http.h"
#include "system_info.h"

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <driver/uart.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#define TAG "BooFinger"

using namespace BooFingerProto;

namespace {
#ifdef BOO_FINGER_WAKE_GPIO
constexpr bool kHasPins = true;
constexpr uart_port_t kPort = BOO_FINGER_UART;
constexpr gpio_num_t kRxPin = BOO_FINGER_RX_GPIO;
constexpr gpio_num_t kTxPin = BOO_FINGER_TX_GPIO;
constexpr gpio_num_t kWakePin = BOO_FINGER_WAKE_GPIO;
#else
constexpr bool kHasPins = false;
constexpr uart_port_t kPort = UART_NUM_1;
constexpr gpio_num_t kRxPin = GPIO_NUM_NC;
constexpr gpio_num_t kTxPin = GPIO_NUM_NC;
constexpr gpio_num_t kWakePin = GPIO_NUM_NC;
#endif
constexpr uint64_t kWakeBit = kHasPins ? 1ULL << (kHasPins ? static_cast<int>(kWakePin) : 0) : 0;
constexpr int kBaud = 57600;
constexpr int kShowResultMs = 1500;
constexpr int kTouchQuietMs = 1500;     // Touches right after an identification are ignored
constexpr size_t kMaxAudioBytes = 128 * 1024;
constexpr int kSleepRetryMs = 45000;  // After 3 failed PS_Sleep in a row
// A sensor that was there before the restart may still be asleep: look again later
constexpr int kLateProbes = 10;
constexpr int kLateProbeMs = 30000;
constexpr uint32_t kPresentMagic = 0xF1A9E201;

// Kept over restarts and deep sleep, random after power on (cleared then)
RTC_NOINIT_ATTR uint32_t rtc_present_magic_;

enum class CmdType : uint8_t { kTouch, kEnroll, kCancel, kDelete, kClear };
struct Cmd {
    CmdType type;
    int arg;
};

struct Last {
    bool valid = false;
    int id = -1;
    bool ok = false;
    int score = 0;
    int64_t uptime_s = 0;
};

std::mutex mutex_;
bool present_ = false;
int capacity_ = 0;
std::vector<int> ids_;
EnrollProgress enroll_;
Last last_;
std::atomic<bool> enrolling_ = false;
std::atomic<bool> identifying_ = false;
std::atomic<bool> asleep_ = false;
std::atomic<int> reports_running_ = 0;
QueueHandle_t queue_ = nullptr;
BooFinger::Callbacks callbacks_;

class UartLink : public Link {
public:
    void Write(const std::vector<uint8_t>& bytes) override {
        uart_write_bytes(kPort, bytes.data(), bytes.size());
    }

    // uart_read_bytes waits until all requested bytes are there, so ask for what is buffered
    int Read(uint8_t* buffer, size_t size, int timeout_ms) override {
        size_t buffered = 0;
        uart_get_buffered_data_len(kPort, &buffered);
        if (buffered == 0) {
            const int got = uart_read_bytes(kPort, buffer, 1, pdMS_TO_TICKS(timeout_ms));
            if (got <= 0) {
                return 0;
            }
            uart_get_buffered_data_len(kPort, &buffered);
            const size_t more = std::min(buffered, size - 1);
            const int rest = more > 0 ? uart_read_bytes(kPort, buffer + 1, more, 0) : 0;
            return 1 + std::max(rest, 0);
        }
        const int got = uart_read_bytes(kPort, buffer, std::min(buffered, size), 0);
        return std::max(got, 0);
    }

    void DropInput() override { uart_flush_input(kPort); }

    int64_t NowMs() override { return esp_timer_get_time() / 1000; }
};

UartLink link_;
Core core_(link_);

void Prompt(const std::string& text, int duration_ms) {
    if (callbacks_.prompt) {
        callbacks_.prompt(text, duration_ms);
    }
}

// Screen text for an enroll state, e.g. "Finger auflegen 2/4"
std::string PromptText(const EnrollProgress& p) {
    const std::string count = " " + std::to_string(p.step) + "/" + std::to_string(p.of);
    switch (p.state) {
        case EnrollState::kPlace:
            return (p.msg == "Nochmal auflegen" ? p.msg : std::string("Finger auflegen")) + count;
        case EnrollState::kLift:
            return p.msg == "Speichern" ? std::string("Speichern ...")
                                        : std::string("Finger anheben") + count;
        case EnrollState::kDone:
            return "Fertig";
        case EnrollState::kFail:
            return "Fehler: " + p.msg;
        default:
            return "";
    }
}

void WakeSensor() {
    if (asleep_.exchange(false)) {
        if (!core_.Wake()) {
            ESP_LOGW(TAG, "Sensor does not wake up");
        }
    }
}

void RefreshIds() {
    std::vector<int> ids;
    int capacity = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        capacity = capacity_;
    }
    if (core_.ReadIds(capacity, ids)) {
        std::lock_guard<std::mutex> lock(mutex_);
        ids_ = std::move(ids);
    }
}

// Waits, but stops at once when an enrollment was requested
void ShowResultDelay() {
    for (int i = 0; i < kShowResultMs / 100 && !enrolling_; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void DoIdentify() {
    identifying_ = true;
    if (enrolling_) {
        identifying_ = false;
        return;  // An enrollment is waiting in the queue, it has the sensor
    }
    WakeSensor();
    core_.Led(kLedBreathe, kBlue);
    // An enroll command cancels the identification (PS_Cancel), then the enrollment starts
    const IdentifyResult result = core_.Identify([]() { return enrolling_.load(); });
    if (result.kind == IdentifyResult::kMatch || result.kind == IdentifyResult::kUnknown) {
        const bool ok = result.kind == IdentifyResult::kMatch;
        ESP_LOGI(TAG, "Finger %d, %s, score %d", result.id, ok ? "known" : "unknown",
                 result.score);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_ = {true, ok ? result.id : -1, ok, result.score,
                     esp_timer_get_time() / 1000000};
        }
        core_.Led(kLedOn, ok ? kGreen : kRed);
        if (callbacks_.identified) {
            callbacks_.identified(ok ? result.id : -1, ok, result.score);
        }
        ShowResultDelay();
    } else if (result.kind == IdentifyResult::kError) {
        ESP_LOGW(TAG, "Identification failed");
    }
    core_.Led(kLedOff, 0);
    identifying_ = false;
}

void DoEnroll(int slot) {
    if (callbacks_.wake_up) {
        callbacks_.wake_up();
    }
    WakeSensor();
    core_.Led(kLedBreathe, kBlue);
    std::string shown;
    auto progress = [&shown](const EnrollProgress& p) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            enroll_ = p;
        }
        const std::string text = PromptText(p);
        if (!text.empty() && text != shown) {
            shown = text;
            const bool final = p.state == EnrollState::kDone || p.state == EnrollState::kFail;
            Prompt(text, final ? 4000 : 30000);
        }
    };
    Prompt("Finger auflegen 1/" + std::to_string(kEnrollCount), 30000);
    shown = "Finger auflegen 1/" + std::to_string(kEnrollCount);
    // During enrollment only a cancel counts, touches belong to the enrollment
    auto cancelled = []() {
        Cmd cmd;
        while (xQueueReceive(queue_, &cmd, 0) == pdTRUE) {
            if (cmd.type == CmdType::kCancel) {
                return true;
            }
        }
        return false;
    };
    const EnrollProgress result = core_.Enroll(slot, kEnrollCount, cancelled, progress);
    ESP_LOGI(TAG, "Enroll slot %d: %s %s", slot, StateName(result.state), result.msg.c_str());
    core_.Led(kLedOn, result.state == EnrollState::kDone ? kGreen : kRed);
    RefreshIds();
    enrolling_ = false;  // The next enrollment may come at once
    ShowResultDelay();
    core_.Led(kLedOff, 0);
}

void OnWakePin(void*) {
    const Cmd cmd = {CmdType::kTouch, 0};
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(queue_, &cmd, &woken);
    portYIELD_FROM_ISR(woken);
}

void Task(void* arg) {
    const bool woke_by_finger = arg != nullptr;
    uart_config_t config = {};
    config.baud_rate = kBaud;
    config.data_bits = UART_DATA_8_BITS;
    config.parity = UART_PARITY_DISABLE;
    config.stop_bits = UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;
    bool uart_ok = uart_driver_install(kPort, 512, 0, 0, nullptr, 0) == ESP_OK;
    uart_ok = uart_ok && uart_param_config(kPort, &config) == ESP_OK &&
              uart_set_pin(kPort, kTxPin, kRxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) ==
                  ESP_OK;
    if (uart_ok) {
        gpio_set_pull_mode(kRxPin, GPIO_PULLUP_ONLY);  // No noise without a sensor
        // The sensor needs 200 ms after power on
        const int64_t uptime_ms = esp_timer_get_time() / 1000;
        if (uptime_ms < 300) {
            vTaskDelay(pdMS_TO_TICKS(300 - uptime_ms));
        }
    }
    if (esp_reset_reason() == ESP_RST_POWERON) {
        rtc_present_magic_ = 0;
    }
    // After power on the sensor is awake and answers at once. After a restart or deep sleep it
    // may still sleep from before, so try longer; all of it in this task, the start goes on.
    const bool warm = esp_reset_reason() != ESP_RST_POWERON || woke_by_finger;
    auto probe = [warm]() {
        return warm ? core_.Probe(kProbeTriesWarm, kProbeTimeoutWarmMs) : core_.Probe();
    };
    bool found = uart_ok && probe();
    if (!found && uart_ok && rtc_present_magic_ == kPresentMagic) {
        ESP_LOGW(TAG, "Sensor was there before the restart, looking again later");
        for (int i = 0; i < kLateProbes && !found; i++) {
            vTaskDelay(pdMS_TO_TICKS(kLateProbeMs));
            found = core_.Probe(kProbeTriesWarm, kProbeTimeoutWarmMs);
        }
    }
    rtc_present_magic_ = found ? kPresentMagic : 0;
    if (!found) {
        ESP_LOGI(TAG, "No fingerprint sensor");
        uart_driver_delete(kPort);
        gpio_reset_pin(kTxPin);
        gpio_reset_pin(kRxPin);
        vTaskDelete(nullptr);
        return;
    }
    const int capacity = core_.ReadCapacity();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        capacity_ = capacity;
    }
    RefreshIds();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        present_ = true;
        ESP_LOGI(TAG, "Fingerprint sensor, %d slots, %d used", capacity_, (int)ids_.size());
    }

    // WAKEUP: high while a finger lies on the sensor
    rtc_gpio_deinit(kWakePin);  // Was an RTC pin during deep sleep
    gpio_config_t wake = {};
    wake.pin_bit_mask = kWakeBit;
    wake.mode = GPIO_MODE_INPUT;
    wake.pull_down_en = GPIO_PULLDOWN_ENABLE;
    wake.intr_type = GPIO_INTR_POSEDGE;
    gpio_config(&wake);
    gpio_install_isr_service(0);  // May already be installed by the touch panel
    gpio_isr_handler_add(kWakePin, OnWakePin, nullptr);

    if (woke_by_finger) {
        const Cmd cmd = {CmdType::kTouch, 0};
        xQueueSend(queue_, &cmd, 0);
    }
    core_.Led(kLedOff, 0);
    int sleep_failures = 0;
    int64_t next_sleep_ms = 0;
    int64_t quiet_until_ms = 0;
    while (true) {
        // Only an asleep sensor reports touches on the WAKEUP pin. After 3 failures in a row
        // try again every kSleepRetryMs.
        if (!asleep_ && uxQueueMessagesWaiting(queue_) == 0 && link_.NowMs() >= next_sleep_ms) {
            if (core_.Sleep() == kOk) {
                asleep_ = true;
                sleep_failures = 0;
                next_sleep_ms = 0;
            } else if (++sleep_failures >= 3) {
                if (sleep_failures == 3) {
                    ESP_LOGW(TAG, "Sensor does not go to sleep, trying again later");
                }
                next_sleep_ms = link_.NowMs() + kSleepRetryMs;
            }
        }
        const TickType_t wait =
            asleep_ ? portMAX_DELAY : pdMS_TO_TICKS(sleep_failures >= 3 ? kSleepRetryMs : 2000);
        Cmd cmd;
        if (xQueueReceive(queue_, &cmd, wait) != pdTRUE) {
            continue;
        }
        switch (cmd.type) {
            case CmdType::kTouch:
                if (link_.NowMs() < quiet_until_ms || enrolling_) {
                    break;
                }
                DoIdentify();
                quiet_until_ms = link_.NowMs() + kTouchQuietMs;
                sleep_failures = 0;
                next_sleep_ms = 0;
                break;
            case CmdType::kEnroll:
                DoEnroll(cmd.arg);
                quiet_until_ms = link_.NowMs() + kTouchQuietMs;
                sleep_failures = 0;
                next_sleep_ms = 0;
                break;
            case CmdType::kDelete:
            case CmdType::kClear: {
                WakeSensor();
                const int result = cmd.type == CmdType::kClear ? core_.Clear()
                                                                : core_.Delete(cmd.arg);
                ESP_LOGI(TAG, "%s %d: %d", cmd.type == CmdType::kClear ? "Clear" : "Delete",
                         cmd.arg, result);
                RefreshIds();
                sleep_failures = 0;
                next_sleep_ms = 0;
                break;
            }
            case CmdType::kCancel:
                break;  // Nothing running
        }
    }
}

struct ReportJob {
    std::string url;
    bool play;
};

void ReportTask(void* arg) {
    std::unique_ptr<ReportJob> job(static_cast<ReportJob*>(arg));
    std::string audio;
    int status_code = 0;
    auto http = Board::GetInstance().GetNetwork()->CreateHttp(0);
    if (http) {
        http->SetTimeout(15000);  // The server creates the speech while Boo waits
        http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
        http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
        http->SetHeader("Accept", "audio/ogg, application/ogg");
        http->SetHeader("Accept-Encoding", "identity");
        if (http->Open("GET", job->url)) {
            auto status = http->GetStatusCode();
            status_code = status ? *status : -1;
            if (status_code == 200 && job->play) {
                char buffer[1024];
                while (audio.size() < kMaxAudioBytes) {
                    auto size = http->Read(buffer, sizeof(buffer));
                    if (!size || *size == 0) {
                        break;
                    }
                    audio.append(buffer, *size);
                }
            }
        }
        http->Close();
        http.reset();
    }
    ESP_LOGI(TAG, "Report: HTTP %d, %u bytes", status_code, (unsigned)audio.size());
    // 204 or nothing: no sound and no error on the screen. A conversation goes on undisturbed.
    auto& app = Application::GetInstance();
    if (!audio.empty() && app.GetDeviceState() == kDeviceStateIdle) {
        app.PlaySound(audio);
    }
    reports_running_--;
    vTaskDelete(nullptr);
}
}  // namespace

void BooFinger::Start(Callbacks callbacks, bool woke_by_finger) {
    if (!kHasPins || queue_ != nullptr) {
        return;
    }
    callbacks_ = std::move(callbacks);
    queue_ = xQueueCreate(8, sizeof(Cmd));
    // Low priority, so that the probe never holds up the start
    xTaskCreate(Task, "boo_finger", 4096, woke_by_finger ? reinterpret_cast<void*>(1) : nullptr,
                1, nullptr);
}

bool BooFinger::Present() {
    std::lock_guard<std::mutex> lock(mutex_);
    return present_;
}

bool BooFinger::Busy() {
    return enrolling_ || identifying_ || reports_running_ > 0;
}

uint64_t BooFinger::WakeMask() {
    if (!Present() || !asleep_) {
        return 0;
    }
    return kWakeBit;
}

std::string BooFinger::GetStatusJson() {
    cJSON* root = cJSON_CreateObject();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cJSON_AddBoolToObject(root, "present", present_);
        if (present_) {
            cJSON_AddNumberToObject(root, "capacity", capacity_);
            cJSON* ids = cJSON_AddArrayToObject(root, "ids");
            for (int id : ids_) {
                cJSON_AddItemToArray(ids, cJSON_CreateNumber(id));
            }
            cJSON* enroll = cJSON_AddObjectToObject(root, "enroll");
            cJSON_AddNumberToObject(enroll, "id", enroll_.id);
            cJSON_AddNumberToObject(enroll, "step", enroll_.step);
            cJSON_AddNumberToObject(enroll, "of", enroll_.of);
            cJSON_AddStringToObject(enroll, "state", StateName(enroll_.state));
            cJSON_AddStringToObject(enroll, "msg", enroll_.msg.c_str());
            if (last_.valid) {
                cJSON* last = cJSON_AddObjectToObject(root, "last");
                cJSON_AddNumberToObject(last, "id", last_.id);
                cJSON_AddBoolToObject(last, "ok", last_.ok);
                cJSON_AddNumberToObject(last, "score", last_.score);
                cJSON_AddNumberToObject(last, "uptime_s", static_cast<double>(last_.uptime_s));
            } else {
                cJSON_AddNullToObject(root, "last");
            }
        }
    }
    char* text = cJSON_PrintUnformatted(root);
    std::string json = text != nullptr ? text : "{\"present\":false}";
    cJSON_free(text);
    cJSON_Delete(root);
    return json;
}

bool BooFinger::HandleCommand(const cJSON* command) {
    if (!cJSON_IsObject(command) || queue_ == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!present_) {
        return false;
    }
    const cJSON* enroll = cJSON_GetObjectItem(command, "enroll");
    const cJSON* remove = cJSON_GetObjectItem(command, "delete");
    if (cJSON_IsTrue(cJSON_GetObjectItem(command, "cancel"))) {
        if (!enrolling_) {
            return true;  // Nothing to cancel
        }
        const Cmd cmd = {CmdType::kCancel, 0};
        return xQueueSend(queue_, &cmd, 0) == pdTRUE;
    }
    if (enrolling_) {
        return false;
    }
    Cmd cmd = {CmdType::kTouch, 0};
    if (cJSON_IsNumber(enroll)) {
        const int slot = enroll->valueint;
        if (slot < 0 || slot >= capacity_) {
            return false;
        }
        cmd = {CmdType::kEnroll, slot};
    } else if (cJSON_IsNumber(remove)) {
        const int slot = remove->valueint;
        if (slot < 0 || slot >= capacity_) {
            return false;
        }
        cmd = {CmdType::kDelete, slot};
    } else if (cJSON_IsTrue(cJSON_GetObjectItem(command, "clear"))) {
        cmd = {CmdType::kClear, 0};
    } else {
        return false;
    }
    if (cmd.type == CmdType::kEnroll) {
        // Status at once, before the task gets to it
        EnrollTracker tracker;
        tracker.Start(cmd.arg, kEnrollCount);
        enroll_ = tracker.progress();
        enrolling_ = true;
    }
    if (xQueueSend(queue_, &cmd, 0) != pdTRUE) {
        if (cmd.type == CmdType::kEnroll) {
            enrolling_ = false;
            enroll_.state = EnrollState::kFail;
            enroll_.msg = "Beschäftigt";
        }
        return false;
    }
    return true;
}

void BooFinger::Report(const std::string& url, bool play) {
    if (url.empty() || !Present()) {
        return;
    }
    auto* job = new ReportJob{url, play};
    reports_running_++;
    if (xTaskCreate(ReportTask, "boo_finger_http", 6144, job, 2, nullptr) != pdPASS) {
        reports_running_--;
        delete job;
    }
}
