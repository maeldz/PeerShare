// C++20, tile_image.cpp — installs the home-screen tile once, through ShadowMount+'s library folder.
#include "tile_image.hpp"
#include "log.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <cstdio>
#include <string>
#include <vector>

namespace prospero {
namespace {
constexpr const char *kTileApp = "/user/app/PSHR00001";
constexpr const char *kLibrary = "/data/homebrew";
constexpr const char *kTilePath = "/data/homebrew/PeerShare.exfat";

bool Exists(const char *path) { struct stat st{}; return lstat(path, &st) == 0; }
} // namespace

void InstallTileIfNeeded() {
    if (Exists(kTileApp) || Exists(kTilePath)) return;
    if (!Exists(kLibrary) && mkdir(kLibrary, 0777) != 0) { LogEvent("tile: could not create /data/homebrew"); return; }
    std::vector<unsigned char> raw(kTileImageRawSize);
    uLongf size = raw.size();
    if (uncompress(raw.data(), &size, kTileImage, kTileImageSize) != Z_OK || size != raw.size()) { LogEvent("tile: embedded image is corrupt"); return; }
    // Written under a hidden name and renamed, so ShadowMount+ never mounts a half-written image.
    std::string tmp = std::string(kLibrary) + "/.PeerShare.exfat.tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
    if (fd < 0) { LogEvent("tile: could not write " + tmp); return; }
    size_t at = 0;
    while (at < raw.size()) {
        ssize_t n = write(fd, raw.data() + at, raw.size() - at);
        if (n <= 0) break;
        at += static_cast<size_t>(n);
    }
    bool ok = at == raw.size() && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp.c_str(), kTilePath) != 0) { unlink(tmp.c_str()); LogEvent("tile: could not install " + std::string(kTilePath)); return; }
    LogEvent("tile: wrote " + std::string(kTilePath) + "; ShadowMount+ will add the PeerShare icon");
}

} // namespace prospero
