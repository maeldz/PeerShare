// C++20, digest.cpp — SHA-256 through CommonCrypto (macOS), OpenSSL (Linux) or mbedTLS (PS5), and a
// portable SHA3-256.
#include "digest.hpp"
#include <cstring>
#include <stdexcept>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#elif defined(PEER_OPENSSL)
#include <openssl/evp.h>
#else
#include <mbedtls/sha256.h>
#endif

namespace prospero {
#ifdef __APPLE__
struct Sha256::Impl { CC_SHA256_CTX ctx; };
Sha256::Sha256() : impl_(new Impl) { CC_SHA256_Init(&impl_->ctx); }
void Sha256::Add(const void *p, size_t n) {
    auto *b = static_cast<const unsigned char *>(p);
    while (n) { auto step = static_cast<CC_LONG>(n > (1u << 30) ? (1u << 30) : n); CC_SHA256_Update(&impl_->ctx, b, step); b += step; n -= step; }
}
void Sha256::Finish(unsigned char out[32]) { CC_SHA256_Final(out, &impl_->ctx); }
#elif defined(PEER_OPENSSL)
// Linux build: distribution mbedtls packages differ in API, OpenSSL's EVP does not.
struct Sha256::Impl { EVP_MD_CTX *ctx = nullptr; ~Impl() { EVP_MD_CTX_free(ctx); } };
Sha256::Sha256() : impl_(new Impl) {
    impl_->ctx = EVP_MD_CTX_new();
    if (!impl_->ctx || EVP_DigestInit_ex(impl_->ctx, EVP_sha256(), nullptr) != 1) throw std::runtime_error("SHA-256 init failed");
}
void Sha256::Add(const void *p, size_t n) { if (EVP_DigestUpdate(impl_->ctx, p, n) != 1) throw std::runtime_error("SHA-256 failed"); }
void Sha256::Finish(unsigned char out[32]) {
    unsigned n = 0;
    if (EVP_DigestFinal_ex(impl_->ctx, out, &n) != 1 || n != 32) throw std::runtime_error("SHA-256 failed");
}
#else
struct Sha256::Impl { mbedtls_sha256_context ctx; ~Impl() { mbedtls_sha256_free(&ctx); } };
Sha256::Sha256() : impl_(new Impl) {
    mbedtls_sha256_init(&impl_->ctx);
    if (mbedtls_sha256_starts(&impl_->ctx, 0)) throw std::runtime_error("SHA-256 init failed");
}
void Sha256::Add(const void *p, size_t n) {
    if (mbedtls_sha256_update(&impl_->ctx, static_cast<const unsigned char *>(p), n)) throw std::runtime_error("SHA-256 failed");
}
void Sha256::Finish(unsigned char out[32]) { if (mbedtls_sha256_finish(&impl_->ctx, out)) throw std::runtime_error("SHA-256 failed"); }
#endif
Sha256::~Sha256() = default;
std::string Sha256::FinishHex() { unsigned char d[32]; Finish(d); return HexOf(d, 32); }
void Sha256Of(const void *data, size_t size, unsigned char out[32]) { Sha256 h; h.Add(data, size); h.Finish(out); }

std::string HexOf(const unsigned char *d, size_t n) {
    std::string s; s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) { s += "0123456789abcdef"[d[i] >> 4]; s += "0123456789abcdef"[d[i] & 15]; }
    return s;
}

namespace {
constexpr uint64_t kRound[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
    0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};
constexpr int kRotate[24] = {1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44};
constexpr int kLane[24] = {10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1};
inline uint64_t Rol(uint64_t x, int s) { return (x << s) | (x >> (64 - s)); }
void KeccakF(uint64_t st[25]) {
    for (int round = 0; round < 24; round++) {
        uint64_t bc[5];
        for (int i = 0; i < 5; i++) bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (int i = 0; i < 5; i++) { uint64_t t = bc[(i + 4) % 5] ^ Rol(bc[(i + 1) % 5], 1); for (int j = 0; j < 25; j += 5) st[j + i] ^= t; }
        uint64_t t = st[1];
        for (int i = 0; i < 24; i++) { int j = kLane[i]; uint64_t next = st[j]; st[j] = Rol(t, kRotate[i]); t = next; }
        for (int j = 0; j < 25; j += 5) {
            for (int i = 0; i < 5; i++) bc[i] = st[j + i];
            for (int i = 0; i < 5; i++) st[j + i] ^= (~bc[(i + 1) % 5]) & bc[(i + 2) % 5];
        }
        st[0] ^= kRound[round];
    }
}
// Lanes are little-endian, whatever the host.
void Absorb(uint64_t st[25], const unsigned char *block, size_t n) {
    for (size_t i = 0; i < n; i++) st[i / 8] ^= static_cast<uint64_t>(block[i]) << (8 * (i % 8));
}
} // namespace

void Sha3_256(const void *data, size_t size, unsigned char out[32]) {
    constexpr size_t kRate = 136;
    uint64_t st[25] = {};
    auto *p = static_cast<const unsigned char *>(data);
    while (size >= kRate) { Absorb(st, p, kRate); KeccakF(st); p += kRate; size -= kRate; }
    unsigned char last[kRate] = {};
    std::memcpy(last, p, size);
    last[size] ^= 0x06; last[kRate - 1] ^= 0x80;
    Absorb(st, last, kRate); KeccakF(st);
    for (int i = 0; i < 32; i++) out[i] = static_cast<unsigned char>(st[i / 8] >> (8 * (i % 8)));
}
} // namespace prospero
