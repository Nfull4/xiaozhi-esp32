#ifndef BOO_WAKE_MODE_H
#define BOO_WAKE_MODE_H

// When "Hallo Boo" is listened for. Without the wake word the microphones, the audio engine and
// the I2S input stop, tapping the screen and the BOOT button still start a conversation.
// Pure logic, tested on the host.
namespace BooWakeMode {
constexpr int kOff = 0;
constexpr int kAlways = 1;   // as before 2.16
constexpr int kUsbOnly = 2;  // only while the USB cable supplies power

// Unknown values (e.g. a damaged NVS entry) keep the old behaviour
inline int Clamp(int mode) { return mode < kOff || mode > kUsbOnly ? kAlways : mode; }

inline bool Allowed(int mode, bool usb_power) {
    switch (Clamp(mode)) {
        case kOff:
            return false;
        case kUsbOnly:
            return usb_power;
        default:
            return true;
    }
}

enum class Action { kNone, kStart, kStop };

// What to do when the permission changes. A start only happens in idle; in a conversation the
// next return to idle starts detection by itself.
inline Action Decide(bool was_allowed, bool now_allowed, bool idle) {
    if (was_allowed == now_allowed) {
        return Action::kNone;
    }
    if (!now_allowed) {
        return Action::kStop;
    }
    return idle ? Action::kStart : Action::kNone;
}
}  // namespace BooWakeMode

#endif  // BOO_WAKE_MODE_H
