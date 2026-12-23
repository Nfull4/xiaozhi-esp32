#ifndef BOO_REMOTE_H
#define BOO_REMOTE_H

#include <cstdint>
#include <functional>
#include <string>

// Small HTTP interface for the phone app. Away from home the same settings arrive as tool calls
// over the conversation link, or together with the answer to the start request.
// Only the own server may use it: every request has to
// carry the key that the server hands out together with the websocket settings.
namespace BooRemote {
// wake_up is called on the main task before a setting changes, extra_status returns additional
// JSON members for the status answer
// shake(1 or 0 to switch it, -1 to keep it, try it now) runs on the main task as well
// boot_mode(0 talk, 1 screen off and sleep, 2 screen off) as well
// orientation(mode or -1, direction or 0, calibrate) runs on the main task as well
// wake_mode(0 off, 1 always, 2 only on USB power) as well
// pet(care for the pet mode or its settings) as well
// What the device is for
enum UseMode { kBoth, kAssistantOnly, kPetOnly };

// Without the assistant there is nothing to choose
int StoredUseMode();

struct PetCommand {
    std::string action;  // apfel, nudeln, kuchen, karotte, klo, waschen, medizin, streicheln,
                         // schlafen, sterne, training
    int show = -1;       // 1 opens the pet mode, 0 closes it
    int scene = -1;
    int sound = -1;
    int remind = -1;
    int wear = -1;  // Puts this thing on or takes it off
    int bars = -1;          // Needs and level around the edge
    int sky = -1;           // Sky of this time of day behind the figure
    std::string figure;     // Which one is shown, each has its own level and things
    bool restart = false;
};
void Start(std::function<void()> wake_up,
           std::function<void(int, int, bool)> orientation,
           std::function<void(int, bool)> shake, std::function<void(int)> boot_mode,
           std::function<void(int)> wake_mode, std::function<void(const PetCommand&)> pet,
           std::function<void(int)> use_mode,
           std::function<std::string()> extra_status);
// Asks the server for the pictures of another figure. done runs on the main task: true if they are
// loaded with the next start.
void RequestFigure(const std::string& figure, std::function<void(bool)> done);
// Pet only: nothing connects to the server any more, so away from home the device asks it whether
// the app wants something. may: whether it makes sense now, called on its own task.
void StartPost(std::function<bool()> may);
// When the app last asked something, in microseconds since the start
int64_t LastRequestUs();
}  // namespace BooRemote

#endif  // BOO_REMOTE_H
