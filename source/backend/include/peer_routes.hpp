// C++20, peer_routes.hpp — Prospero peer transfer routes.
#pragma once
#include "http_server.hpp"
#include "config.hpp"
namespace prospero { void RegisterPeerRoutes(HttpServer *server,const Config &cfg); }
