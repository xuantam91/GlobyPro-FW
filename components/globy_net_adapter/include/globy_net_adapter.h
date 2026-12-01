#pragma once

#include <memory>
#include <string>
#include <functional>

class Http;
class NetworkInterface;

namespace globy {

/**
 * @brief Adapter isolating GLOBY components from upstream esp-ml307 HTTP/TCP API changes.
 */
class NetAdapter {
public:
    static std::unique_ptr<Http> CreateHttp(NetworkInterface* net, int connect_id = 0);
    static std::string HttpGetText(const std::string& url, int timeout_ms = 8000);
};

} // namespace globy
