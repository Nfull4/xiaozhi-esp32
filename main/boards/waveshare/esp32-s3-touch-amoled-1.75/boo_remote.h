#ifndef BOO_REMOTE_H
#define BOO_REMOTE_H

#include <functional>
#include <string>

// Small HTTP interface for the phone app. Only the own server may use it: every request has to
// carry the key that the server hands out together with the websocket settings.
namespace BooRemote {
// wake_up is called on the main task before a setting changes, extra_status returns additional
// JSON members for the status answer
void Start(std::function<void()> wake_up, std::function<std::string()> extra_status);
}  // namespace BooRemote

#endif  // BOO_REMOTE_H
