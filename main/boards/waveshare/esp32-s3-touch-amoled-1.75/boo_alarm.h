#ifndef BOO_ALARM_H
#define BOO_ALARM_H

#include <cJSON.h>
#include <cstdint>
#include <functional>
#include <string>

// Reminders and timers. The server hands out the list, the device keeps it in NVS and rings by
// itself, so it also works away from home and after the device has switched itself off.
namespace BooAlarm {
// wake_up is called on the main task before a reminder rings
void Start(std::function<void()> wake_up);

// Takes over the list of the server: [{"id":1,"in":60,"text":"...","rep":"d|w|7"}], "in" is
// the number of seconds from now. May be called from any task.
void SetFromJson(const cJSON* list);

// Seconds until the next reminder, negative if it is overdue, INT64_MAX if there is none
int64_t SecondsToNext();

// Address on the own server, "path" follows after /xiaozhi/. Empty if none is known.
std::string GetServerUrl(const std::string& path);

// How far switching off for a reminder got: 1 audio, 2 Wi-Fi, 3 display, 4 asleep
void SaveSleepStage(int stage);

// {"count":1,"next":60,"stage":4,"clock":1797870000} for the status answer
std::string GetStatusJson();
}  // namespace BooAlarm

#endif  // BOO_ALARM_H
