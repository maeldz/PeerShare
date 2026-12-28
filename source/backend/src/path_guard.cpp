// C++20, path_guard.cpp — kernel-unsafe path refusal and destination free-space check for PeerShare.
// Extracted from ProsperoMgr's file_manager.cpp: same rules, same reserve.
#include "file_manager.hpp"

#include <sys/statvfs.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

namespace prospero {
namespace {

constexpr uint64_t kUploadReserve = 32ull * 1024ull * 1024ull;

// Walking these panics the console, so they are refused everywhere.
bool KernelUnsafe(const fs::path &path) {
    static const char *const roots[] = {"/dev", "/proc", "/sys", "/kern"};
    std::string text = path.string();
    for (const char *root : roots) {
        size_t len = std::strlen(root);
        if (text.compare(0, len, root) == 0 && (text.size() == len || text[len] == '/')) return true;
    }
    return false;
}

bool NormalizeAbsolute(const std::string &raw, fs::path *out, std::string *err) {
    if (raw.empty() || raw.front() != '/') {
        if (err) *err = "path must be absolute";
        return false;
    }
    fs::path input(raw);
    for (const auto &part : input) {
        if (part == "..") {
            if (err) *err = "parent traversal is not allowed";
            return false;
        }
    }
    fs::path normalized = input.lexically_normal();
    if (!normalized.is_absolute()) {
        if (err) *err = "path must be absolute";
        return false;
    }
    if (KernelUnsafe(normalized)) {
        if (err) *err = "this path is a kernel device tree and cannot be browsed safely";
        return false;
    }
    *out = normalized;
    return true;
}

bool ProtectedRoot(const fs::path &path) {
    static const std::set<std::string> protected_paths = {
        "/", "/data", "/user", "/mnt", "/system", "/system_data", "/dev", "/proc", "/sys", "/kern"};
    if (protected_paths.count(path.string()) != 0) return true;
    // Mount points are protected, but their contents remain writable.
    return path.parent_path() == "/mnt";
}

} // namespace

bool IsKernelUnsafePath(const std::string &path) { return KernelUnsafe(fs::path(path)); }

bool IsProtectedNativeRoot(const std::string &path) {
    return ProtectedRoot(fs::path(path).lexically_normal());
}

bool CheckFreeSpaceAtDirectory(const std::string &raw_dir, uint64_t bytes, uint64_t *available, std::string *err) {
    fs::path dir;
    if (!NormalizeAbsolute(raw_dir, &dir, err)) return false;
    std::error_code ec;
    fs::path probe = dir;
    while (!fs::is_directory(probe, ec) && probe.has_parent_path() && probe != probe.parent_path()) {
        ec.clear();
        probe = probe.parent_path();
    }
    struct statvfs usage {};
    if (statvfs(probe.c_str(), &usage) != 0) {
        if (err) *err = std::string("could not inspect destination storage: ") + std::strerror(errno);
        return false;
    }
    uint64_t free_bytes = static_cast<uint64_t>(usage.f_bavail) * usage.f_frsize;
    if (available) *available = free_bytes;
    if (bytes > free_bytes || (free_bytes - bytes) < kUploadReserve) {
        if (err) *err = "not enough free space (32 MB safety reserve required)";
        return false;
    }
    return true;
}

} // namespace prospero
