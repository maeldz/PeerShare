// C++20, signed_catalog.cpp — Ed25519-signed catalogs, one per trusted key, with anti-rollback.
#include "signed_catalog.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include "title_id.hpp"
extern "C" {
#include "../../third_party/monocypher/monocypher-ed25519.h"
}
#include <cmath>
#include <dirent.h>
#include <fcntl.h>
#include <mutex>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace prospero {
namespace {
constexpr size_t kEnvelopeLimit = 2u << 20, kMaxApprovals = 20000;
struct Held { uint64_t seq = 0; std::string payload, key, sig; std::vector<Approval> approvals; };
std::mutex catalog_mu;
std::set<std::string> trusted;
std::map<std::string, Held> held; // key -> newest list
std::string save_dir;

bool IsHex(const std::string &s, size_t n) {
    return s.size() == n && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
void Unhex(const std::string &s, uint8_t *out) {
    auto v = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (size_t i = 0; i < s.size() / 2; i++) out[i] = static_cast<uint8_t>(v(s[2 * i]) << 4 | v(s[2 * i + 1]));
}
bool CleanVersionText(const std::string &v) {
    if (v.size() > 16) return false;
    for (char c : v) if (!((c >= '0' && c <= '9') || c == '.')) return false;
    return true;
}
std::string Envelope(const Held &h) {
    return JsonWriter().Str("payload", h.payload).Str("key", h.key).Str("sig", h.sig).Done();
}
// Checks the envelope and its payload; fills `out` without touching what is held.
bool Verify(const std::string &text, Held *out, std::string *error) {
    auto fail = [&](const char *e) { *error = e; return false; };
    if (text.size() > kEnvelopeLimit) return fail("Catalog too large");
    JsonValue env;
    if (!JsonValue::Parse(text, &env) || !env.IsObject()) return fail("Catalog is not JSON");
    out->payload = env.GetString("payload"); out->key = env.GetString("key"); out->sig = env.GetString("sig");
    if (!IsHex(out->key, 64) || !IsHex(out->sig, 128) || out->payload.empty()) return fail("Catalog envelope is malformed");
    {
        std::lock_guard<std::mutex> lock(catalog_mu);
        if (!trusted.count(out->key)) return fail("Catalog is signed by a key this console does not trust");
    }
    uint8_t key[32], sig[64];
    Unhex(out->key, key); Unhex(out->sig, sig);
    if (crypto_ed25519_check(sig, key, reinterpret_cast<const uint8_t *>(out->payload.data()), out->payload.size()) != 0)
        return fail("Catalog signature does not verify");
    JsonValue p;
    if (!JsonValue::Parse(out->payload, &p) || p.GetInt("format") != 1) return fail("Unsupported catalog format");
    auto seq = p.GetNumber("seq", -1);
    if (!(seq >= 1 && seq <= 9007199254740992.0 && std::floor(seq) == seq)) return fail("Catalog has no valid seq");
    out->seq = static_cast<uint64_t>(seq);
    const auto &titles = p.Get("titles");
    if (!titles.IsArray() || titles.items().size() > kMaxApprovals) return fail("Catalog has no valid title list");
    out->approvals.clear();
    for (const auto &t : titles.items()) {
        Approval a;
        a.title = t.GetString("title"); a.version = t.GetString("version"); a.content = t.GetString("content");
        a.name = t.GetString("name").substr(0, 255);
        auto size = t.GetNumber("size", -1);
        if (!ValidTitleId(a.title) || !IsHex(a.content, 64) || !CleanVersionText(a.version) ||
            !(size > 0 && size <= 1125899906842624.0 && std::floor(size) == size))
            return fail("Catalog has an invalid title entry");
        a.size = static_cast<uint64_t>(size);
        out->approvals.push_back(std::move(a));
    }
    return true;
}
void Save(const Held &h) {
    std::string dir;
    { std::lock_guard<std::mutex> lock(catalog_mu); dir = save_dir; }
    if (dir.empty()) return;
    mkdir(dir.c_str(), 0700);
    auto body = Envelope(h), path = dir + "/" + h.key + ".json", tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    bool ok = write(fd, body.data(), body.size()) == static_cast<ssize_t>(body.size()) && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) unlink(tmp.c_str());
}
} // namespace

std::vector<std::string> SignedCatalogParseKeys(const std::string &list) {
    std::vector<std::string> keys; size_t start = 0;
    while (start <= list.size()) {
        auto end = list.find(',', start); if (end == std::string::npos) end = list.size();
        auto k = list.substr(start, end - start);
        k.erase(0, k.find_first_not_of(" \t")); k.erase(k.find_last_not_of(" \t") + 1);
        for (auto &c : k) if (c >= 'A' && c <= 'F') c = static_cast<char>(c + 32);
        if (IsHex(k, 64)) keys.push_back(k);
        start = end + 1;
    }
    return keys;
}
void SignedCatalogSetKeys(const std::vector<std::string> &keys) {
    std::lock_guard<std::mutex> lock(catalog_mu);
    trusted.clear();
    for (const auto &k : keys) if (IsHex(k, 64)) trusted.insert(k);
    std::erase_if(held, [](const auto &h) { return !trusted.count(h.first); });
}
bool SignedCatalogEnabled() { std::lock_guard<std::mutex> lock(catalog_mu); return !trusted.empty(); }
size_t SignedCatalogKeyCount() { std::lock_guard<std::mutex> lock(catalog_mu); return trusted.size(); }
std::vector<std::string> SignedCatalogKeys() { std::lock_guard<std::mutex> lock(catalog_mu); return {trusted.begin(), trusted.end()}; }
void SignedCatalogReset() { std::lock_guard<std::mutex> lock(catalog_mu); held.clear(); }

void SignedCatalogInit(const std::string &dir) {
    { std::lock_guard<std::mutex> lock(catalog_mu); save_dir = dir; held.clear(); }
    if (dir.empty()) return;
    DIR *d = opendir(dir.c_str()); if (!d) return;
    std::vector<std::string> files;
    while (auto *e = readdir(d)) { std::string n = e->d_name; if (n.size() == 69 && n.ends_with(".json")) files.push_back(n); }
    closedir(d);
    for (const auto &n : files) {
        int fd = open((dir + "/" + n).c_str(), O_RDONLY | O_NOFOLLOW); if (fd < 0) continue;
        std::string body; std::vector<char> buf(65536); ssize_t got;
        while ((got = read(fd, buf.data(), buf.size())) > 0 && body.size() <= kEnvelopeLimit) body.append(buf.data(), static_cast<size_t>(got));
        close(fd);
        Held h; std::string error;
        if (!Verify(body, &h, &error) || n != h.key + ".json") continue;
        std::lock_guard<std::mutex> lock(catalog_mu);
        auto &slot = held[h.key]; if (h.seq > slot.seq) slot = std::move(h);
    }
}
bool SignedCatalogAccept(const std::string &envelope, std::string *error) {
    Held h;
    if (!Verify(envelope, &h, error)) return false;
    {
        std::lock_guard<std::mutex> lock(catalog_mu);
        auto it = held.find(h.key);
        if (it != held.end()) {
            if (h.seq == it->second.seq && h.payload == it->second.payload) return true;
            if (h.seq <= it->second.seq) { *error = "Catalog is older than the one this console holds"; return false; }
        }
        held[h.key] = h;
    }
    Save(h);
    return true;
}
std::string SignedCatalogJson() {
    std::lock_guard<std::mutex> lock(catalog_mu);
    std::vector<std::string> items;
    for (const auto &[key, h] : held) items.push_back(Envelope(h));
    return JsonWriter().Raw("catalogs", JsonWriter::Array(items)).Done();
}
std::map<std::string, uint64_t> SignedCatalogSeqs() {
    std::lock_guard<std::mutex> lock(catalog_mu);
    std::map<std::string, uint64_t> out;
    for (const auto &[key, h] : held) out[key] = h.seq;
    return out;
}
std::vector<Approval> SignedCatalogApprovals() {
    std::lock_guard<std::mutex> lock(catalog_mu);
    std::vector<Approval> out;
    for (const auto &[key, h] : held) out.insert(out.end(), h.approvals.begin(), h.approvals.end());
    return out;
}
} // namespace prospero
