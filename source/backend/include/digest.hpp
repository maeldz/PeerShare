// C++20, digest.hpp — SHA-256 (the platform's implementation) and SHA3-256 (built in).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace prospero {
class Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    void Add(const void *data, size_t size);
    void Finish(unsigned char out[32]);
    std::string FinishHex();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
void Sha256Of(const void *data, size_t size, unsigned char out[32]);
// SHA3-256 (FIPS 202), as PS5 packages use for their 64 KiB block digests.
void Sha3_256(const void *data, size_t size, unsigned char out[32]);
std::string HexOf(const unsigned char *data, size_t size);
} // namespace prospero
