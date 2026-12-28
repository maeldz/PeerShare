#include "downloader_http.hpp"

#include <cstring>
#include <utility>

#include "ps5_http_bridge.h"

namespace prospero {
namespace {

constexpr size_t kMaxBufferedBody = 8 * 1024 * 1024;

std::string KindText(int kind, long status) {
    switch (kind) {
        case PROSPEROMGR_HTTP_ERR_INIT: return "network setup failed";
        case PROSPEROMGR_HTTP_ERR_CONNECT: return "could not reach the server";
        case PROSPEROMGR_HTTP_ERR_SEND: return "request could not be sent";
        case PROSPEROMGR_HTTP_ERR_HTTP: return "server answered HTTP " + std::to_string(status);
        case PROSPEROMGR_HTTP_ERR_READ: return "connection dropped while reading";
        case PROSPEROMGR_HTTP_ERR_WRITE: return "disk write failed";
        case PROSPEROMGR_HTTP_ERR_TIMEOUT: return "connection timed out";
        case PROSPEROMGR_HTTP_ERR_CANCELED: return "canceled";
        default: return "transfer failed";
    }
}

int DataTrampoline(const unsigned char *data, size_t len, void *opaque) {
    const auto *sink = static_cast<const DlSink *>(opaque);
    return (*sink)(data, len) ? 0 : 1;
}

int CancelTrampoline(void *opaque) {
    const auto *fn = static_cast<const std::function<bool()> *>(opaque);
    return fn && *fn && (*fn)() ? 1 : 0;
}

bool Run(const std::string &method, const std::string &url, const std::vector<DlHeader> &headers,
         const std::string &body, const std::string &content_type, const DlSink *sink,
         const std::function<bool()> *cancelled, DlResponse *out, bool follow_redirects = true) {
    std::vector<prosperomgr_ps5_header> raw;
    raw.reserve(headers.size());
    for (const DlHeader &h : headers) raw.push_back({h.name.c_str(), h.value.c_str()});

    prosperomgr_ps5_request rq{};
    rq.method = method.c_str();
    rq.no_redirects = !follow_redirects;
    rq.url = url.c_str();
    rq.headers = raw.empty() ? nullptr : raw.data();
    rq.header_count = static_cast<int>(raw.size());
    rq.body = body.empty() ? nullptr : body.data();
    rq.body_len = body.size();
    rq.content_type = content_type.empty() ? nullptr : content_type.c_str();
    rq.on_data = sink ? DataTrampoline : nullptr;
    rq.ud = const_cast<DlSink *>(sink);
    rq.cancelled = cancelled ? CancelTrampoline : nullptr;
    rq.cancel_ud = const_cast<std::function<bool()> *>(cancelled);

    prosperomgr_ps5_response resp{};
    int rc = prosperomgr_ps5_request_do(&rq, &resp);

    out->kind = resp.kind;
    out->status = resp.http_status;
    out->content_length = resp.content_length;
    out->retry_after_s = resp.retry_after_s;
    out->content_range = resp.content_range;
    out->etag = resp.etag;
    out->content_type = resp.content_type;
    out->content_disposition = resp.content_disposition;
    out->last_modified = resp.last_modified;
    if (rc == 0) {
        out->error.clear();
        return true;
    }
    out->error = KindText(resp.kind, resp.http_status);
    return false;
}

} // namespace

bool DlRequest(const std::string &method, const std::string &url, const std::vector<DlHeader> &headers,
               const std::string &body, const std::string &content_type, DlResponse *out) {
    std::string collected;
    DlSink collect = [&collected](const unsigned char *data, size_t len) {
        if (collected.size() + len > kMaxBufferedBody) return false;
        collected.append(reinterpret_cast<const char *>(data), len);
        return true;
    };
    bool ok = Run(method, url, headers, body, content_type, &collect, nullptr, out);
    out->body = std::move(collected);
    return ok;
}

bool DlStream(const std::string &url, const std::vector<DlHeader> &headers, const DlSink &sink,
              const std::function<bool()> &cancelled, DlResponse *out, bool follow_redirects) {
    return Run("GET", url, headers, std::string(), std::string(), &sink, &cancelled, out, follow_redirects);
}

} // namespace prospero
