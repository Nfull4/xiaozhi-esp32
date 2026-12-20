#ifndef LOCAL_SERVER_H
#define LOCAL_SERVER_H

#include <string>

// The server may report addresses for its own LAN next to the public ones
// ("local_url" and "local_ota" in the "websocket" section of the OTA response).
// They are stored in NVS and preferred whenever the device is in the same network, so a
// conversation at home needs neither the internet nor a tunnel.
namespace LocalServer {

// Return the stored address if its host is an IPv4 address in the current Wi-Fi
// subnet and accepts a TCP connection right now; otherwise an empty string.
// Blocks for at most ~400 ms, and not at all in a foreign network.
std::string GetReachableUrl(const char* key);

}  // namespace LocalServer

#endif  // LOCAL_SERVER_H
