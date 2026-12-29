// C++20, linux_host.cpp — PeerShare on Linux: the PS5 peer engine and routes, unchanged, behind
// libmicrohttpd and libcurl, so a Linux box is a peer the consoles find and download from like a PS5.
#include "config.hpp"
#include "downloader_http.hpp"
#include "file_manager.hpp"
#include "http_server.hpp"
#include "log.hpp"
#include "peer_routes.hpp"
#include "peer_transfer.hpp"
#include "signed_catalog.hpp"
#include "ui_page.hpp"
#include "json_writer.hpp"
#include <arpa/inet.h>
#include <chrono>
#include <curl/curl.h>
#include <mutex>
#include <netinet/in.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/statvfs.h>
#include <thread>
#include <unistd.h>

namespace prospero {

// The engine's PS5-only hooks.
void InstallCrashStack() {}
bool IsKernelUnsafePath(const std::string &p) { return p.starts_with("/dev") || p.starts_with("/proc") || p.starts_with("/sys"); }
bool CheckFreeSpaceAtDirectory(const std::string &p, uint64_t size, uint64_t *available, std::string *err) {
    struct statvfs st{};
    if (statvfs(p.c_str(), &st)) { if (err) *err = std::strerror(errno); return false; }
    *available = uint64_t(st.f_bavail) * st.f_frsize;
    return *available >= size;
}

namespace {
struct Call {
    const DlSink *sink = nullptr;
    const std::function<bool()> *cancel = nullptr;
    std::string *body = nullptr;
};
size_t Write(char *data, size_t size, size_t count, void *opaque) {
    auto *call = static_cast<Call *>(opaque);
    size_t n = size * count;
    if (call->body) { if (call->body->size() + n > (64u << 20)) return 0; call->body->append(data, n); return n; }
    if (call->cancel && *call->cancel && (*call->cancel)()) return 0;
    return (*call->sink)(reinterpret_cast<unsigned char *>(data), n) ? n : 0;
}
bool Perform(CURL *h, DlResponse *out) {
    char error[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(h, CURLOPT_PROXY, "");
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 5L);
    // No overall timeout: chunk streams are long. A stalled peer is caught by the speed limit.
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 30L);
    auto rc = curl_easy_perform(h);
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &out->status);
    curl_off_t length = -1;
    curl_easy_getinfo(h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
    out->content_length = length;
    out->kind = rc == CURLE_OK ? 0 : 1;
    if (rc != CURLE_OK) out->error = error[0] ? error : curl_easy_strerror(rc);
    curl_easy_cleanup(h);
    return rc == CURLE_OK;
}
curl_slist *Headers(const std::vector<DlHeader> &headers, const std::string &content_type) {
    curl_slist *list = nullptr;
    for (const auto &h : headers) list = curl_slist_append(list, (h.name + ": " + h.value).c_str());
    if (!content_type.empty()) list = curl_slist_append(list, ("Content-Type: " + content_type).c_str());
    return list;
}
} // namespace

bool DlRequest(const std::string &method, const std::string &url, const std::vector<DlHeader> &headers,
               const std::string &body, const std::string &content_type, DlResponse *out) {
    CURL *h = curl_easy_init();
    if (!h) { out->error = "curl init failed"; return false; }
    Call call;
    call.body = &out->body;
    auto *list = Headers(headers, content_type);
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method.c_str());
    if (method == "POST" || !body.empty()) {
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.data());
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(body.size()));
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &call);
    bool ok = Perform(h, out);
    curl_slist_free_all(list);
    return ok;
}

bool DlStream(const std::string &url, const std::vector<DlHeader> &headers, const DlSink &sink,
              const std::function<bool()> &cancelled, DlResponse *out, bool follow_redirects) {
    CURL *h = curl_easy_init();
    if (!h) { out->error = "curl init failed"; return false; }
    Call call;
    call.sink = &sink;
    call.cancel = &cancelled;
    auto *list = Headers(headers, "");
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, follow_redirects ? 1L : 0L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &call);
    bool ok = Perform(h, out);
    curl_slist_free_all(list);
    return ok;
}

// Tracker (PEERSHARE_TRACKER=1): peers on other networks announce themselves here and discovery
// asks for the list. The address recorded is the one the announce came from, never a claimed one,
// so a peer can only list itself. Entries expire unless renewed.
namespace {
using Clock = std::chrono::steady_clock;
std::mutex tracker_mu;
std::map<std::string, Clock::time_point> tracker_peers;
bool tracker_enabled = false;
bool behind_proxy = false;  // PEERSHARE_PROXY=1: a local reverse proxy passes the client's address in X-Real-IP
std::string bind_address;   // PEERSHARE_BIND: listen on this IPv4 address only (default: every address)
constexpr auto kTrackerTtl = std::chrono::minutes(10);
void TrackerAdd(const std::string &host) {
    std::lock_guard<std::mutex> lock(tracker_mu);
    auto now = Clock::now();
    std::erase_if(tracker_peers, [&](const auto &p) { return now - p.second > kTrackerTtl; });
    if (tracker_peers.size() < 256 || tracker_peers.count(host)) tracker_peers[host] = now;
}
std::string TrackerList() {
    std::lock_guard<std::mutex> lock(tracker_mu);
    auto now = Clock::now();
    std::vector<std::string> peers;
    for (const auto &[host, seen] : tracker_peers)
        if (now - seen <= kTrackerTtl) peers.push_back(JsonWriter().Str("host", host).Int("port", Config::kHttpPort).Done());
    return JsonWriter().Raw("peers", JsonWriter::Array(peers)).Done();
}
std::string ClientIpv4(MHD_Connection *conn) {
    auto *info = MHD_get_connection_info(conn, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
    if (!info || !info->client_addr || info->client_addr->sa_family != AF_INET) return "";
    char text[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in *>(info->client_addr)->sin_addr, text, sizeof text);
    return text;
}
// The announcing peer's address. Behind a local reverse proxy (PEERSHARE_PROXY=1), the proxy's
// X-Real-IP; it is trusted only on connections from this machine.
std::string AnnouncerIpv4(MHD_Connection *conn) {
    auto ip = ClientIpv4(conn);
    if (!behind_proxy || ip != "127.0.0.1") return ip;
    const char *real = MHD_lookup_connection_value(conn, MHD_HEADER_KIND, "X-Real-IP");
    in_addr addr{};
    return real && inet_pton(AF_INET, real, &addr) == 1 ? real : "";
}
} // namespace

// Only what peer_routes and the page need from the PS5 HttpServer: small bodies, buffered replies.
namespace {
struct Conn { std::string body; };
MHD_Result Collect(void *cls, MHD_ValueKind, const char *key, const char *value) {
    (*static_cast<std::map<std::string, std::string> *>(cls))[key] = value ? value : "";
    return MHD_YES;
}
} // namespace

HttpServer::HttpServer(uint16_t port) : port_(port) {}
HttpServer::~HttpServer() { Stop(); }
void HttpServer::Route(const std::string &method, const std::string &path, RouteHandler handler) {
    routes_[method + " " + path].handler = std::move(handler);
}
void HttpServer::SetStaticFallback(StaticHandler handler) { static_handler_ = std::move(handler); }

HttpResponse HttpServer::Dispatch(const HttpRequest &req) const {
    auto path = req.url.substr(0, req.url.find('?'));
    auto it = routes_.find(req.method + " " + path);
    if (it != routes_.end()) return it->second.handler(req);
    if (req.method == "GET" && static_handler_) return static_handler_(path);
    return HttpResponse::Error("Not found", 404);
}

MHD_Result HttpServer::OnRequest(void *cls, MHD_Connection *conn, const char *url, const char *method,
                                 const char *, const char *upload_data, size_t *upload_data_size, void **con_cls) {
    auto *self = static_cast<HttpServer *>(cls);
    if (!*con_cls) { *con_cls = new Conn; return MHD_YES; }
    auto *c = static_cast<Conn *>(*con_cls);
    if (*upload_data_size) {
        if (c->body.size() + *upload_data_size > (1u << 20)) return MHD_NO;
        c->body.append(upload_data, *upload_data_size);
        *upload_data_size = 0;
        return MHD_YES;
    }
    HttpRequest req;
    req.method = method;
    req.url = url;
    req.body = std::move(c->body);
    MHD_get_connection_values(conn, MHD_GET_ARGUMENT_KIND, Collect, &req.query);
    req.client = ClientIpv4(conn);
    HttpResponse resp;
    std::string path = req.url.substr(0, req.url.find('?'));
    if (tracker_enabled && req.method == "POST" && path == "/api/tracker/announce") {
        auto ip = AnnouncerIpv4(conn);
        if (ip.empty()) resp = HttpResponse::Error("IPv4 only");
        else { TrackerAdd(ip); resp = HttpResponse::Json(JsonWriter().Str("host", ip).Done()); }
    } else if (tracker_enabled && req.method == "GET" && path == "/api/tracker/peers") {
        resp = HttpResponse::Json(TrackerList());
    } else try { resp = self->Dispatch(req); } catch (const std::exception &e) { resp = HttpResponse::Error(e.what(), 500); }
    auto *r = MHD_create_response_from_buffer(resp.body.size(), resp.body.data(), MHD_RESPMEM_MUST_COPY);
    MHD_add_response_header(r, "Content-Type", resp.content_type.c_str());
    for (const auto &[k, v] : resp.extra_headers) MHD_add_response_header(r, k.c_str(), v.c_str());
    auto ret = MHD_queue_response(conn, resp.status, r);
    MHD_destroy_response(r);
    return ret;
}
void HttpServer::OnCompleted(void *, MHD_Connection *, void **con_cls, MHD_RequestTerminationCode) {
    delete static_cast<Conn *>(*con_cls);
    *con_cls = nullptr;
}
bool HttpServer::Start() {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (!bind_address.empty() && inet_pton(AF_INET, bind_address.c_str(), &addr.sin_addr) != 1) return false;
    daemon_ = MHD_start_daemon(MHD_USE_THREAD_PER_CONNECTION | MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                               port_, nullptr, nullptr, &HttpServer::OnRequest, this,
                               MHD_OPTION_SOCK_ADDR, reinterpret_cast<sockaddr *>(&addr),
                               MHD_OPTION_NOTIFY_COMPLETED, &HttpServer::OnCompleted, this,
                               MHD_OPTION_CONNECTION_TIMEOUT, 120u, MHD_OPTION_END);
    return daemon_ != nullptr;
}
void HttpServer::Stop() {
    if (daemon_) MHD_stop_daemon(daemon_);
    daemon_ = nullptr;
}

} // namespace prospero

// PEERSHARE_ROOT (default /data/PeerShare) holds the cached catalog and transfer state; PEERSHARE_LIBRARY
// (default /data/homebrew) is the shared and receiving library, as on the console.
// PEERSHARE_TRACKER=1 also runs the tracker; PEERSHARE_PUBLIC_HOST is then this machine's public IPv4,
// listed as a peer. PEERSHARE_TRACKER_URL announces this peer to a tracker elsewhere every 2 minutes.
// PEERSHARE_BIND=127.0.0.1 listens on this machine only, for a tracker published by a reverse proxy;
// PEERSHARE_PROXY=1 then records the announcer's address from the proxy's X-Real-IP header.
int main() {
    using namespace prospero;
    signal(SIGPIPE, SIG_IGN);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const char *root = std::getenv("PEERSHARE_ROOT");
    const char *library = std::getenv("PEERSHARE_LIBRARY");
    Config cfg;
    cfg.root_dir = root && *root ? root : "/data/PeerShare";
    PeerSetShadowMountUrl(""); // no ShadowMount+ here: titles come from the library scan
    // The catalog's signing key, as baked into the console build (CATALOG_KEY).
    if (const char *keys = std::getenv("PEERSHARE_CATALOG_KEY")) SignedCatalogSetKeys(SignedCatalogParseKeys(keys));
    PeerInit(cfg.root_dir, library && *library ? library : "/data/homebrew");
    if (const char *bind = std::getenv("PEERSHARE_BIND")) bind_address = bind;
    if (const char *proxy = std::getenv("PEERSHARE_PROXY")) behind_proxy = std::string(proxy) == "1";
    HttpServer server(Config::kHttpPort);
    RegisterPeerRoutes(&server, cfg); // calls PeerInit(cfg.root_dir) again with the default library
    PeerInit(cfg.root_dir, library && *library ? library : "/data/homebrew");
    server.SetStaticFallback([](const std::string &url) {
        if (url == "/" || url == "/index.html") {
            HttpResponse page;
            page.content_type = "text/html; charset=utf-8";
            page.body = PeerShareHtml();
            return page;
        }
        return HttpResponse::Error("Not found", 404);
    });
    if (!server.Start()) { std::fprintf(stderr, "PeerShare: cannot listen on port %d\n", Config::kHttpPort); return 1; }
    const char *tracker = std::getenv("PEERSHARE_TRACKER");
    const char *public_host = std::getenv("PEERSHARE_PUBLIC_HOST");
    const char *tracker_url = std::getenv("PEERSHARE_TRACKER_URL");
    tracker_enabled = tracker && std::string(tracker) == "1";
    if (tracker_url && *tracker_url) PeerSetTrackerUrl(tracker_url);
    // The catalog folder (signed lists and piece lists), as CATALOG_URL in the console build.
    if (const char *catalog = std::getenv("PEERSHARE_CATALOG_URL")) PeerSetCatalogUrl(catalog);
    std::thread([public_host] {
        for (;;) {
            if (tracker_enabled && public_host && *public_host) TrackerAdd(public_host);
            auto url = PeerTrackerUrl();
            if (!url.empty() && !tracker_enabled) {
                DlResponse r;
                DlRequest("POST", url + "/api/tracker/announce", {}, "{}", "application/json", &r);
            }
            PeerSyncCatalog(); // picks up catalog changes merged since the last round
            std::this_thread::sleep_for(std::chrono::minutes(2));
        }
    }).detach();
    std::printf("PeerShare (Linux) listening on port %d, state %s\n", Config::kHttpPort, cfg.root_dir.c_str());
    std::fflush(stdout);
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(60));
}
