#ifndef BOO_FINGER_H
#define BOO_FINGER_H

#include <cJSON.h>

#include <cstdint>
#include <functional>
#include <string>

// Hi-Link HLK-ZW0922 fingerprint sensor on UART1 (protocol in boo_finger_core.h).
// Without a sensor nothing happens: one short handshake in its own task, then no more traffic.
namespace BooFinger {
struct Callbacks {
    // Text for the screen during enrollment, any task
    std::function<void(const std::string& text, int duration_ms)> prompt;
    // Someone touched the sensor: ok with the slot, or an unknown finger. Any task.
    std::function<void(int id, bool ok, int score)> identified;
    // Enrollment starts: screen on, stay awake. Any task.
    std::function<void()> wake_up;
};

// woke_by_finger: the device came out of deep sleep through the WAKEUP pin, identify at once
void Start(Callbacks callbacks, bool woke_by_finger);

bool Present();
// Enrolling or identifying: do not switch off
bool Busy();
// Pin mask for ext1 wakeup (high while a finger lies on it), 0 without a sensor
uint64_t WakeMask();

// "finger" member of the status, {"present":false} without a sensor
std::string GetStatusJson();

// {"enroll":3} | {"cancel":true} | {"delete":3} | {"clear":true}. Any task, returns at once.
// False if it cannot be done (no sensor, enrollment running, invalid slot).
bool HandleCommand(const cJSON* command);

// GET to the own server (boo/finger). The answer is played only if "play" is set, the server
// sent audio (200, not 204) and the device is idle; a conversation is never interrupted.
// Main task (the address comes from the settings), the request runs in its own task.
void Report(const std::string& url, bool play);
}  // namespace BooFinger

#endif  // BOO_FINGER_H
