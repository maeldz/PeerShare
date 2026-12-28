// C++20, content_scheme.hpp — what a catalog entry's "content" pins, and how each chunk is checked.
//
// Two schemes, chosen by the title itself:
//  - ps5pkg: a PS5 package (FIH header). Its container, at the end of the file, already lists the
//    SHA3-256 of every 64 KiB block of the image. content = SHA-256 over "peershare-content-2\0ps5pkg\n",
//    the 64 KiB header and the container. Reading those (about 0.1% of the file) pins every byte.
//  - pieces: anything else. Every file is cut into 4 MiB pieces; a pieces document lists the SHA-256
//    of each, and content = SHA-256 over "peershare-content-2\0<type>\n" and one sorted line per entry:
//    path relative to the root, '\0', size, '\0', then "d" for a folder or the SHA-256 (hex) of the
//    file's piece digests concatenated. type is "dir" or the root file's lowercase extension.
// Senders never hash anything; receivers check each chunk as it arrives. tools/catalog computes the
// same values (peershare_catalog.py).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace prospero {
constexpr uint64_t kPieceSize = 4 * 1024 * 1024;
constexpr uint64_t kPkgBlock = 0x10000;
constexpr uint64_t kPkgContainerLimit = 1ULL << 30;

struct Ps5PkgLayout {
    uint64_t size = 0;       // whole file
    uint64_t container = 0;  // offset of the container; it runs to the end of the file
    uint64_t blocks = 0;     // 64 KiB image blocks, from offset 0x10000 to the container
};
// header: at least the first 0x100 bytes. False when the file is not a PS5 package this scheme covers.
bool Ps5PkgParse(const std::string &header, uint64_t file_size, Ps5PkgLayout *out);
// Offset, inside the container, of the image's block digests (32 bytes each, byte-reversed SHA3-256).
// head: the start of the container (its entry table), container_size: its full length.
bool Ps5PkgDigests(const std::string &head, uint64_t container_size, uint64_t blocks, uint64_t *offset);
std::string Ps5PkgContentHead();

struct PieceFile { std::string path; bool dir = false; uint64_t size = 0; std::string pieces; }; // pieces: raw 32-byte digests
struct PiecesDoc { std::string type; std::vector<PieceFile> files; };
uint64_t PieceCount(uint64_t size);
bool ParsePiecesDoc(const std::string &json, PiecesDoc *out, std::string *error);
std::string PiecesDocJson(const PiecesDoc &doc);
std::string PiecesContent(const PiecesDoc &doc);
std::string ContentType(const std::string &root_name, bool dir);
} // namespace prospero
