// C++20, assets.hpp — PeerShare embeds no assets; the notification module falls back to text.
#pragma once
#include <string>
#include "http_server.hpp"
namespace prospero {
HttpResponse ServeEmbeddedAsset(const std::string &url);
}
