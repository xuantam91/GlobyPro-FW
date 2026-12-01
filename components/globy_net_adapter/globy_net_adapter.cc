#include "globy_net_adapter.h"
#include <esp_http_client.h>
#include <esp_log.h>
#include <network_interface.h>
#include <http.h>

static const char* TAG = "GlobyNet";

namespace globy {

std::unique_ptr<Http> NetAdapter::CreateHttp(NetworkInterface* net, int connect_id) {
    if (!net) return nullptr;
    return net->CreateHttp(connect_id);
}

std::string NetAdapter::HttpGetText(const std::string& url, int timeout_ms) {
    std::string resp;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = timeout_ms;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 512;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return resp;

    if (esp_http_client_open(client, 0) == ESP_OK) {
        int content_length = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            char buf[512];
            int total = 0;
            const int max_bytes = (content_length > 0 && content_length < 32768) ? content_length : 32768;
            while (total < max_bytes) {
                int r = esp_http_client_read(client, buf, sizeof(buf));
                if (r <= 0) break;
                resp.append(buf, r);
                total += r;
            }
        } else {
            ESP_LOGW(TAG, "HTTP GET %s -> status %d", url.c_str(), status);
        }
        esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    return resp;
}

} // namespace globy
