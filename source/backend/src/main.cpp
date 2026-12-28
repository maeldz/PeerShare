// C++20, main.cpp — PeerShare entry point: LAN file and folder transfer between PS5 consoles.
#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>
#include <thread>

#include "config.hpp"
#include "downloader_http.hpp"
#include "http_server.hpp"
#include "jailbreak.hpp"
#include "log.hpp"
#include "peer_routes.hpp"
#include "tile_image.hpp"
#include "ui_page.hpp"

int main() {
    using namespace prospero;

    // A half-closed socket would otherwise kill the process with SIGPIPE.
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);

    std::string jb_err;
    if (EscalatePrivileges(&jb_err)) {
        LogEvent("Privilege escalation OK");
    } else if (!jb_err.empty()) {
        LogEvent("Privilege escalation skipped: " + jb_err);
    }

    Config cfg = Config::Load();
    ConfigurePersistentLog(cfg.log_file);

    // Stop a PeerShare that is already running, so this one is the only one on the port.
    DlResponse previous;
    if (DlRequest("POST", "http://127.0.0.1:" + std::to_string(Config::kHttpPort) + "/api/peer/quit", {}, "{}", "application/json", &previous) &&
        previous.status == 200) {
        LogEvent("Replaced the PeerShare that was already running");
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }

    HttpServer server(Config::kHttpPort);
    RegisterPeerRoutes(&server, cfg);
    server.SetStaticFallback([](const std::string &url) {
        if (url == "/" || url == "/index.html") {
            HttpResponse page;
            page.content_type = "text/html; charset=utf-8";
            page.body = PeerShareHtml();
            return page;
        }
        return HttpResponse::Error("Not found", 404);
    });

    if (!server.Start()) {
        std::fprintf(stderr, "[PeerShare] failed to start HTTP server on port %d\n", Config::kHttpPort);
        return 1;
    }
    LogEvent("PeerShare listening on port " + std::to_string(Config::kHttpPort));
    // The PeerShare app (PPSA99173) is the home-screen entry now; it starts this payload when needed.
    // PEERSHARE_WEB_TILE builds the older browser tile that opens http://127.0.0.1:7173/ instead.
#ifdef PEERSHARE_WEB_TILE
    InstallTileIfNeeded();
#endif

    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(60));
    }
}
