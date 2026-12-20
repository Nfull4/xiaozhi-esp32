#include "crash_log.h"

#include "board.h"

#include <esp_attr.h>
#include <esp_system.h>
#include <sdkconfig.h>

#include <cstdio>

#if CONFIG_IDF_TARGET_ESP32S3
#include <esp_cpu_utils.h>
#include <esp_debug_helpers.h>
#include <esp_private/panic_internal.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <xtensa_context.h>

namespace {
constexpr uint32_t kMagic = 0xB00C4A54;
constexpr int kMaxDepth = 16;

struct CrashRecord {
    uint32_t magic;
    uint32_t cause;
    uint32_t address;
    uint32_t depth;
    uint32_t pc[kMaxDepth];
    char task[16];
};

RTC_NOINIT_ATTR CrashRecord crash_record;
}  // namespace

extern "C" void __real_esp_panic_handler(panic_info_t* info);

// Runs in panic context (IDF has re-enabled the flash cache by then): no heap, no locks
extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t* info) {
    if (crash_record.magic != kMagic && info->frame != nullptr) {
        auto* frame = static_cast<const XtExcFrame*>(info->frame);
        crash_record.cause = frame->exccause;
        crash_record.address = frame->excvaddr;
        crash_record.task[0] = '\0';
        crash_record.depth = 0;
        crash_record.magic = kMagic;

        esp_backtrace_frame_t walker = {};
        walker.pc = frame->pc;
        walker.sp = frame->a1;
        walker.next_pc = frame->a0;
        walker.exc_frame = frame;
        for (int i = 0; i < kMaxDepth; i++) {
            crash_record.pc[i] = esp_cpu_process_stack_pc(walker.pc);
            crash_record.depth = i + 1;
            if (walker.next_pc == 0 || !esp_backtrace_get_next_frame(&walker)) {
                break;
            }
        }
        TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(info->core);
        const char* name = task != nullptr ? pcTaskGetName(task) : nullptr;
        if (name != nullptr) {
            for (int i = 0; i < 15; i++) {
                crash_record.task[i] = name[i];
                crash_record.task[i + 1] = '\0';
                if (name[i] == '\0') {
                    break;
                }
            }
        }
    }
    __real_esp_panic_handler(info);
}
#endif

std::string CrashLog::GetJsonFields() {
    std::string json = "\"reset_reason\":\"";
    json += Board::ResetReasonName(esp_reset_reason());
    json += "\"";
#if CONFIG_IDF_TARGET_ESP32S3
    // After a power cycle RTC memory holds random data; the magic word and the limits guard it
    static const CrashRecord record = [] {
        CrashRecord copy = crash_record;
        crash_record.magic = 0;
        return copy;
    }();
    if (record.magic == kMagic && record.depth <= kMaxDepth) {
        char buffer[48];
        std::string task;
        for (int i = 0; i < 15 && record.task[i] != '\0'; i++) {
            char c = record.task[i];
            task += (c >= ' ' && c < 0x7F && c != '"' && c != '\\') ? c : '?';
        }
        snprintf(buffer, sizeof(buffer), "%u 0x%08x", (unsigned)record.cause,
                 (unsigned)record.address);
        json += ",\"crash\":{\"task\":\"" + task + "\",\"cause\":\"" + buffer +
                "\",\"backtrace\":\"";
        for (uint32_t i = 0; i < record.depth; i++) {
            snprintf(buffer, sizeof(buffer), "%s0x%08x", i ? " " : "", (unsigned)record.pc[i]);
            json += buffer;
        }
        json += "\"}";
    }
#endif
    return json;
}
