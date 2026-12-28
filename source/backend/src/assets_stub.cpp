// C++20, assets_stub.cpp — PeerShare has no embedded icon; callers get 404 and use plain text.
#include "assets.hpp"
namespace prospero {
HttpResponse ServeEmbeddedAsset(const std::string &) {
    return HttpResponse::Error("No embedded assets in PeerShare", 404);
}
}
