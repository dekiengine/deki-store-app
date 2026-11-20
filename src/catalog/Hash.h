#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace DekiStore
{

/// SHA-256 (FIPS 180-4), fed in pieces so a file is hashed as it is read.
/// The store names every file by this hash.
class Sha256
{
public:
    static constexpr size_t kDigestSize = 32;

    Sha256();
    ~Sha256();

    /// Adds `size` bytes to the message.
    void Update(const uint8_t* data, size_t size);

    /// Writes the hash of everything added. Call it once, last.
    void Finish(uint8_t digest[kDigestSize]);

private:
    void Compress();

    uint32_t m_State[8];
    uint8_t m_Block[64];
    size_t m_Used = 0;
    uint64_t m_Total = 0;
};

/// SHA-512 (FIPS 180-4), fed in pieces. Ed25519 signatures are built on it.
class Sha512
{
public:
    static constexpr size_t kDigestSize = 64;

    Sha512();
    // A hash of a secret key holds that key until it is wiped.
    ~Sha512();

    /// Adds `size` bytes to the message.
    void Update(const uint8_t* data, size_t size);

    /// Writes the hash of everything added. Call it once, last.
    void Finish(uint8_t digest[kDigestSize]);

private:
    void Compress();

    uint64_t m_State[8];
    uint8_t m_Block[128];
    size_t m_Used = 0;
    uint64_t m_Total = 0;
};

/// Overwrites memory that held, or may have held, a secret, so it does not
/// stay behind after use.
void WipeMemory(void* data, size_t size);

/// `size` bytes as lowercase hex.
std::string ToHex(const uint8_t* data, size_t size);

/// Reads exactly `size` bytes from hex of either case. Returns false when the
/// text is another length or holds a character that is not hex.
bool FromHex(const std::string& text, uint8_t* out, size_t size);

}  // namespace DekiStore
