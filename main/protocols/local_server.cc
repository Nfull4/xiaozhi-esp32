#include "local_server.h"

#include "settings.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <fcntl.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>

#include <cstdio>

#define TAG "LocalServer"

namespace {

constexpr int kProbeTimeoutMs = 400;

bool ParseIpv4Url(const std::string& url, in_addr* address, int* port) {
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) {
        return false;
    }
    const std::string scheme = url.substr(0, scheme_end);
    int default_port;
    if (scheme == "ws" || scheme == "http") {
        default_port = 80;
    } else if (scheme == "wss" || scheme == "https") {
        default_port = 443;
    } else {
        return false;
    }
    const auto host_start = scheme_end + 3;
    const auto path_start = url.find('/', host_start);
    std::string host = url.substr(
        host_start, path_start == std::string::npos ? std::string::npos : path_start - host_start);
    *port = default_port;
    const auto colon = host.find(':');
    if (colon != std::string::npos) {
        if (sscanf(host.c_str() + colon + 1, "%d", port) != 1 || *port < 1 || *port > 65535) {
            return false;
        }
        host.resize(colon);
    }
    return inet_pton(AF_INET, host.c_str(), address) == 1;
}

bool IsInCurrentSubnet(const in_addr& address) {
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info = {};
    if (netif == nullptr || esp_netif_get_ip_info(netif, &info) != ESP_OK || info.ip.addr == 0) {
        return false;
    }
    return (address.s_addr & info.netmask.addr) == (info.ip.addr & info.netmask.addr);
}

bool AcceptsConnection(const in_addr& address, int port) {
    const int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        return false;
    }
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);

    sockaddr_in target = {};
    target.sin_family = AF_INET;
    target.sin_port = htons(static_cast<uint16_t>(port));
    target.sin_addr = address;

    bool connected = connect(sock, reinterpret_cast<sockaddr*>(&target), sizeof(target)) == 0;
    if (!connected && errno == EINPROGRESS) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(sock, &writable);
        timeval timeout = {.tv_sec = 0, .tv_usec = kProbeTimeoutMs * 1000};
        if (select(sock + 1, nullptr, &writable, nullptr, &timeout) == 1) {
            int error = 0;
            socklen_t length = sizeof(error);
            connected = getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0;
        }
    }
    close(sock);
    return connected;
}

}  // namespace

std::string LocalServer::GetReachableUrl(const char* key) {
    std::string url = Settings("websocket", false).GetString(key);
    in_addr address = {};
    int port = 0;
    if (url.empty() || !ParseIpv4Url(url, &address, &port) || !IsInCurrentSubnet(address)) {
        return "";
    }
    if (!AcceptsConnection(address, port)) {
        ESP_LOGI(TAG, "Local server does not answer: %s", url.c_str());
        return "";
    }
    ESP_LOGI(TAG, "Using local server: %s", url.c_str());
    return url;
}
