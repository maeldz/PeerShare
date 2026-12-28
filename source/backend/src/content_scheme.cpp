// C++20, content_scheme.cpp — the ps5pkg and pieces content schemes (see content_scheme.hpp).
#include "content_scheme.hpp"
#include "digest.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace prospero {
namespace {
uint64_t Le64(const std::string &s, size_t o) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | static_cast<unsigned char>(s[o + i]); return v; }
uint32_t Be32(const std::string &s, size_t o) {
    return (static_cast<uint32_t>(static_cast<unsigned char>(s[o])) << 24) | (static_cast<uint32_t>(static_cast<unsigned char>(s[o + 1])) << 16) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[o + 2])) << 8) | static_cast<unsigned char>(s[o + 3]);
}
bool SafeRelative(const std::string &p) {
    if (p.empty()) return true; // the root itself
    if (p.size() > 1024 || p.front() == '/' || p.back() == '/') return false;
    size_t start = 0;
    for (;;) {
        size_t end = p.find('/', start);
        auto part = p.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (part.empty() || part == "." || part == "..") return false;
        for (unsigned char c : part) if (c < 32 || c == 127 || c == '\\') return false;
        if (end == std::string::npos) return true;
        start = end + 1;
    }
}
bool HexDecode(const std::string &hex, std::string *out) {
    if (hex.size() % 2) return false;
    out->resize(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            char c = hex[i + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        (*out)[i / 2] = static_cast<char>(v);
    }
    return true;
}
} // namespace

bool Ps5PkgParse(const std::string &h, uint64_t file_size, Ps5PkgLayout *out) {
    if (h.size() < 0x100 || Be32(h, 0) != 0x7F464948u) return false;
    unsigned version = static_cast<unsigned char>(h[6]) | (static_cast<unsigned char>(h[7]) << 8);
    uint64_t place = Le64(h, 0x10), image = Le64(h, 0x18), container = Le64(h, 0x58);
    if (version != 3 || place != kPkgBlock || image == 0 || image % kPkgBlock || image > file_size) return false;
    if (container != place + image || container >= file_size || file_size - container > kPkgContainerLimit) return false;
    *out = {file_size, container, image / kPkgBlock};
    return true;
}

bool Ps5PkgDigests(const std::string &c, uint64_t container_size, uint64_t blocks, uint64_t *offset) {
    if (c.size() < 0x20 || Be32(c, 0) != 0x7F434E54u) return false;
    uint64_t count = Be32(c, 0x10), table = Be32(c, 0x18);
    if (count > 4096 || table + count * 32 > c.size()) return false;
    for (uint64_t i = 0; i < count; i++) {
        size_t o = static_cast<size_t>(table + i * 32);
        if (Be32(c, o) != 0x040A) continue;
        uint64_t at = Be32(c, o + 16), size = Be32(c, o + 20);
        if (size != blocks * 32 || at + size > container_size) return false;
        *offset = at;
        return true;
    }
    return false;
}

std::string Ps5PkgContentHead() { return std::string("peershare-content-2") + '\0' + "ps5pkg\n"; }

uint64_t PieceCount(uint64_t size) { return (size + kPieceSize - 1) / kPieceSize; }

std::string ContentType(const std::string &root_name, bool dir) {
    if (dir) return "dir";
    std::string leaf = root_name;
    std::transform(leaf.begin(), leaf.end(), leaf.begin(), [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; });
    auto dot = leaf.rfind('.');
    return dot == std::string::npos ? "" : leaf.substr(dot + 1);
}

bool ParsePiecesDoc(const std::string &json, PiecesDoc *out, std::string *error) {
    auto fail = [&](const char *e) { *error = e; return false; };
    JsonValue j;
    if (!JsonValue::Parse(json, &j) || !j.IsObject()) return fail("Pieces document is not JSON");
    if (j.GetInt("format") != 1 || j.GetInt("piece_size") != static_cast<long long>(kPieceSize)) return fail("Unsupported pieces document");
    out->type = j.GetString("type");
    if (out->type.size() > 16 || out->type.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") != std::string::npos)
        return fail("Pieces document has an invalid type");
    const auto &files = j.Get("files");
    if (!files.IsArray() || files.items().empty() || files.items().size() > 20000) return fail("Pieces document has no file list");
    std::set<std::string> paths;
    out->files.clear();
    bool root = false;
    for (const auto &f : files.items()) {
        PieceFile p;
        p.path = f.GetString("path"); p.dir = f.GetBool("dir");
        auto size = f.GetNumber("size", -1);
        if (!SafeRelative(p.path) || !f.Get("dir").IsBool() || !(size >= 0 && size <= 1125899906842624.0 && std::floor(size) == size))
            return fail("Pieces document has an invalid entry");
        p.size = static_cast<uint64_t>(size);
        if (!paths.insert(p.path).second) return fail("Pieces document repeats a path");
        if (p.dir) {
            if (p.size || !f.GetString("pieces").empty()) return fail("Pieces document has a folder with data");
        } else if (!HexDecode(f.GetString("pieces"), &p.pieces) || p.pieces.size() != PieceCount(p.size) * 32) {
            return fail("Pieces document has the wrong number of pieces");
        }
        root = root || p.path.empty();
        out->files.push_back(std::move(p));
    }
    if (!root) return fail("Pieces document has no root");
    if ((out->type == "dir") != std::any_of(out->files.begin(), out->files.end(), [](const PieceFile &f) { return f.path.empty() && f.dir; }))
        return fail("Pieces document type does not match its root");
    for (const auto &f : out->files)
        if (!f.path.empty()) {
            auto slash = f.path.rfind('/');
            auto parent = slash == std::string::npos ? std::string() : f.path.substr(0, slash);
            if (!paths.count(parent)) return fail("Pieces document has an entry outside a listed folder");
        }
    return true;
}

std::string PiecesDocJson(const PiecesDoc &doc) {
    std::vector<std::string> files;
    for (const auto &f : doc.files) {
        auto pieces = HexOf(reinterpret_cast<const unsigned char *>(f.pieces.data()), f.pieces.size());
        files.push_back(JsonWriter().Str("path", f.path).Bool("dir", f.dir).Int("size", static_cast<long long>(f.size)).Str("pieces", pieces).Done());
    }
    return JsonWriter().Int("format", 1).Str("type", doc.type).Int("piece_size", static_cast<long long>(kPieceSize)).Raw("files", JsonWriter::Array(files)).Done();
}

std::string PiecesContent(const PiecesDoc &doc) {
    std::vector<std::string> lines;
    for (const auto &f : doc.files) {
        std::string digest = "d";
        if (!f.dir) { unsigned char d[32]; Sha256Of(f.pieces.data(), f.pieces.size(), d); digest = HexOf(d, 32); }
        lines.push_back(f.path + '\0' + std::to_string(f.size) + '\0' + digest + '\n');
    }
    std::sort(lines.begin(), lines.end());
    Sha256 h;
    auto head = std::string("peershare-content-2") + '\0' + doc.type + '\n';
    h.Add(head.data(), head.size());
    for (const auto &l : lines) h.Add(l.data(), l.size());
    return h.FinishHex();
}
} // namespace prospero
