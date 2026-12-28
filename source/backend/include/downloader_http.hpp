#pragma once
// C++ front for the concurrent sceHttp session API: buffered calls for the debrid REST APIs and
// streamed calls for file transfers.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace prospero {

struct DlHeader {
    std::string name;
    std::string value;
};

struct DlResponse {
    int kind = 0;               // PROSPEROMGR_HTTP_* (see ps5_http_bridge.h)
    long status = 0;            // 0 if no response
    long long content_length = -1;
    long long retry_after_s = -1;
    std::string content_range;
    std::string etag;
    std::string content_type, content_disposition, last_modified;
    std::string body;           // DlRequest only
    std::string error;          // readable reason when the call failed

    bool Ok() const { return kind == 0; }
};

// Returns false on any failure; out->error then says why. An HTTP error keeps status and the first
// 64 KiB of body, so the caller can read the provider's message.
bool DlRequest(const std::string &method, const std::string &url, const std::vector<DlHeader> &headers,
               const std::string &body, const std::string &content_type, DlResponse *out);

// Return false from sink to stop; the call then fails as canceled.
using DlSink = std::function<bool(const unsigned char *data, size_t len)>;

bool DlStream(const std::string &url, const std::vector<DlHeader> &headers, const DlSink &sink,
              const std::function<bool()> &cancelled, DlResponse *out, bool follow_redirects = true);

} // namespace prospero
