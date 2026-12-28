// C++17, installer.cpp — writes the fake homebrew test files and allowlist.txt under /data/PeerShare. Target: PS5, prospero-clang++.
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <sys/stat.h>
#include "fake_data.hpp"

namespace {
constexpr const char *kRoot = "/data/PeerShare";
constexpr const char *kTestDir = "/data/PeerShare/homebrew-test";
constexpr const char *kReceivedDir = "/data/PeerShare/received";
constexpr unsigned char kHeader[16] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0};

bool MakeDir(const char *path) { return mkdir(path, 0755) == 0 || errno == EEXIST; }

bool WriteFake(const std::string &path, uint32_t seed, uint64_t size) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    unsigned char buf[65536];
    for (uint64_t at = 0; at < size;) {
        size_t n = size - at < sizeof buf ? static_cast<size_t>(size - at) : sizeof buf;
        for (size_t i = 0; i < n; i++) buf[i] = static_cast<unsigned char>((at + i) * 31 + seed);
        if (at == 0) std::memcpy(buf, kHeader, sizeof kHeader);
        if (std::fwrite(buf, 1, n, f) != n) { std::fclose(f); return false; }
        at += n;
    }
    return std::fclose(f) == 0;
}
} // namespace

int main() {
    if (!MakeDir(kTestDir) || !MakeDir(kReceivedDir)) return 1;
    for (const auto &file : kFakeFiles) {
        if (!WriteFake(std::string(kTestDir) + "/" + file.name, file.seed, file.size)) return 2;
    }
    FILE *list = std::fopen((std::string(kRoot) + "/allowlist.txt").c_str(), "wb");
    if (!list) return 3;
    if (std::fputs(kAllowlist, list) < 0) { std::fclose(list); return 4; }
    return std::fclose(list) == 0 ? 0 : 5;
}
