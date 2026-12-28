// C++20, title_id.cpp — title IDs from param.json, param.sfo and exFAT images (reader adapted from ProsperoMgr).
#include "title_id.hpp"
#include "json_value.hpp"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>

namespace prospero {
namespace {

constexpr size_t kMaxDirBytes = 4 * 1024 * 1024, kMaxParamBytes = 1024 * 1024;
constexpr uint32_t kEndOfChain = 0xFFFFFFF8u;

uint16_t Le16(const unsigned char *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t Le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint64_t Le64(const unsigned char *p) { return Le32(p) | (static_cast<uint64_t>(Le32(p + 4)) << 32); }
uint32_t Be32(const unsigned char *p) { return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
bool EndsWith(const std::string &name, const char *suffix) {
    size_t n = std::strlen(suffix);
    if (name.size() <= n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower(static_cast<unsigned char>(name[name.size() - n + i])) != suffix[i]) return false;
    return true;
}

struct Volume {
    int fd = -1;
    uint64_t fat_offset = 0, heap_offset = 0;
    uint32_t cluster_count = 0, root_cluster = 0, cluster_size = 0;
};
struct Node {
    uint32_t first_cluster = 0;
    uint64_t length = 0;
    bool no_fat_chain = false, is_dir = false;
};

bool ReadAt(int fd, uint64_t offset, void *buffer, size_t size) {
    return pread(fd, buffer, size, static_cast<off_t>(offset)) == static_cast<ssize_t>(size);
}

// Follows a cluster chain (or a contiguous run) and returns up to `length` bytes, or up to `limit` when the length is unknown.
bool ReadClusters(const Volume &vol, const Node &node, size_t limit, std::string *out) {
    uint64_t want = node.length ? node.length : limit;
    if (want > limit) return false;
    std::string data;
    uint32_t cluster = node.first_cluster;
    for (uint32_t hops = 0; data.size() < want && hops <= vol.cluster_count; hops++) {
        if (cluster < 2 || cluster >= vol.cluster_count + 2) break;
        size_t chunk = static_cast<size_t>(std::min<uint64_t>(vol.cluster_size, want - data.size()));
        size_t at = data.size();
        data.resize(at + chunk);
        if (!ReadAt(vol.fd, vol.heap_offset + static_cast<uint64_t>(cluster - 2) * vol.cluster_size, &data[at], chunk)) return false;
        if (node.no_fat_chain) {
            cluster++;
        } else {
            unsigned char next[4];
            if (!ReadAt(vol.fd, vol.fat_offset + static_cast<uint64_t>(cluster) * 4, next, 4)) return false;
            cluster = Le32(next);
            if (cluster >= kEndOfChain) break;
        }
    }
    if (node.length && data.size() != node.length) return false;
    *out = std::move(data);
    return true;
}

bool SameName(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

bool FindNode(const Volume &vol, const Node &dir, const std::string &name, Node *found) {
    std::string data;
    if (!ReadClusters(vol, dir, kMaxDirBytes, &data)) return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(data.data());
    size_t count = data.size() / 32;
    for (size_t i = 0; i < count; i++) {
        const unsigned char *file = bytes + i * 32;
        if (file[0] == 0x00) break;
        if (file[0] != 0x85) continue;
        size_t secondary = file[1];
        Node candidate;
        candidate.is_dir = Le16(file + 4) & 0x10;
        std::string entry_name;
        size_t name_length = 0;
        for (size_t j = 1; j <= secondary && i + j < count; j++) {
            const unsigned char *part = bytes + (i + j) * 32;
            if (part[0] == 0xC0) {
                candidate.no_fat_chain = part[1] & 0x02;
                name_length = part[3];
                candidate.first_cluster = Le32(part + 20);
                candidate.length = Le64(part + 24);
            } else if (part[0] == 0xC1) {
                for (int k = 0; k < 15 && entry_name.size() < name_length; k++) {
                    unsigned ch = Le16(part + 2 + k * 2);
                    entry_name += ch < 0x80 ? static_cast<char>(ch) : '?';
                }
            }
        }
        if (SameName(entry_name, name)) { *found = candidate; return true; }
        i += secondary;
    }
    return false;
}

} // namespace

bool ValidTitleId(const std::string &id) {
    if (id.size() != 9 || id.starts_with("NPXS")) return false;
    for (size_t i = 0; i < 4; i++) if (id[i] < 'A' || id[i] > 'Z') return false;
    for (size_t i = 4; i < 9; i++) if (id[i] < '0' || id[i] > '9') return false;
    return true;
}

TitleInfo TitleFromParamJson(const std::string &body) {
    JsonValue json;
    if (!JsonValue::Parse(body, &json)) return {};
    const auto &names = json.Get("localizedParameters");
    std::string name = names.Get(names.GetString("defaultLanguage", "en-US")).GetString("titleName");
    if (name.empty()) name = names.Get("en-US").GetString("titleName");
    std::string version = json.GetString("contentVersion");
    if (version.empty()) version = json.GetString("masterVersion");
    return {json.GetString("titleId"), name, version};
}

namespace {
std::string SfoString(const std::string &body, const char *wanted) {
    const auto *p = reinterpret_cast<const unsigned char *>(body.data());
    if (body.size() < 20 || std::memcmp(p, "\0PSF", 4) != 0) return "";
    uint32_t keys = Le32(p + 8), data = Le32(p + 12), count = Le32(p + 16);
    if (count > 1024 || 20 + static_cast<uint64_t>(count) * 16 > body.size() || keys > body.size() || data > body.size()) return "";
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *e = p + 20 + i * 16;
        uint64_t key_at = static_cast<uint64_t>(keys) + Le16(e), value_at = static_cast<uint64_t>(data) + Le32(e + 12), length = Le32(e + 4);
        if (key_at >= body.size() || value_at > body.size() || length > body.size() - value_at) return "";
        size_t key_end = body.find('\0', key_at);
        if (key_end == std::string::npos || body.compare(key_at, key_end - key_at, wanted) != 0) continue;
        std::string value = body.substr(value_at, length);
        size_t nul = value.find('\0');
        return nul == std::string::npos ? value : value.substr(0, nul);
    }
    return "";
}
} // namespace

TitleInfo TitleFromParamSfo(const std::string &body) {
    std::string version = SfoString(body, "APP_VER");
    if (version.empty()) version = SfoString(body, "VERSION");
    return {SfoString(body, "TITLE_ID"), SfoString(body, "TITLE"), version};
}

bool ReadExfatFile(int fd, const std::string &inner_path, size_t max_bytes, std::string *out) {
    Volume vol;
    vol.fd = fd;
    unsigned char boot[512];
    if (!ReadAt(fd, 0, boot, sizeof(boot)) || std::memcmp(boot + 3, "EXFAT   ", 8) != 0) return false;
    unsigned sector_shift = boot[0x6C], cluster_shift = boot[0x6D];
    if (sector_shift < 9 || sector_shift > 12 || sector_shift + cluster_shift > 25) return false;
    vol.fat_offset = static_cast<uint64_t>(Le32(boot + 0x50)) << sector_shift;
    vol.heap_offset = static_cast<uint64_t>(Le32(boot + 0x58)) << sector_shift;
    vol.cluster_count = Le32(boot + 0x5C);
    vol.root_cluster = Le32(boot + 0x60);
    vol.cluster_size = 1u << (sector_shift + cluster_shift);

    Node current;
    current.first_cluster = vol.root_cluster;
    current.is_dir = true;
    size_t start = 0;
    while (start < inner_path.size()) {
        size_t end = inner_path.find('/', start);
        if (end == std::string::npos) end = inner_path.size();
        if (!current.is_dir || !FindNode(vol, current, inner_path.substr(start, end - start), &current)) return false;
        start = end + 1;
    }
    if (current.is_dir || current.length == 0) return false;
    return ReadClusters(vol, current, max_bytes, out);
}

TitleInfo ExfatTitle(int fd) {
    std::string body;
    if (ReadExfatFile(fd, "sce_sys/param.json", kMaxParamBytes, &body)) return TitleFromParamJson(body);
    if (ReadExfatFile(fd, "sce_sys/param.sfo", kMaxParamBytes, &body)) return TitleFromParamSfo(body);
    return {};
}

TitleInfo PkgTitle(int fd) {
    constexpr uint32_t kCnt = 0x7F434E54u, kFih = 0x7F464948u, kLih = 0x7F4C4948u;
    unsigned char h[0x100];
    if (!ReadAt(fd, 0, h, sizeof(h))) return {};
    uint32_t magic = Be32(h);
    if (magic == kFih || magic == kLih) {
        // PS5 packages wrap the CNT header; same offsets as ShadowMount+'s parser.
        unsigned version = h[6] | (h[7] << 8);
        uint64_t base = Le64(h + (magic == kLih ? 0x30 : 0x58));
        if (version != (magic == kLih ? 1u : 3u) || base < sizeof(h) || !ReadAt(fd, base, h, sizeof(h)) || Be32(h) != kCnt) return {};
    } else if (magic != kCnt) {
        return {};
    }
    std::string content(reinterpret_cast<const char *>(h + 0x40), strnlen(reinterpret_cast<const char *>(h + 0x40), 36));
    size_t dash = content.find('-');
    if (dash == std::string::npos || content.size() < dash + 10) return {};
    return {content.substr(dash + 1, 9), "", ""};
}

bool GameImageName(const std::string &name) {
    return EndsWith(name, ".exfat") || EndsWith(name, ".ffpkg") || EndsWith(name, ".ffpfs") || EndsWith(name, ".ffpfsc");
}
bool PkgName(const std::string &name) { return EndsWith(name, ".pkg"); }

} // namespace prospero
