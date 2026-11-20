#include "Hash.h"

namespace DekiStore
{

namespace
{

// The first 32 bits of the fractional parts of the cube roots of the first 64
// primes.
constexpr uint32_t kRounds256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

// The same for 64 bits and the first 80 primes.
constexpr uint64_t kRounds512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

uint32_t Rotate32(uint32_t value, int bits)
{
    return (value >> bits) | (value << (32 - bits));
}

uint64_t Rotate64(uint64_t value, int bits)
{
    return (value >> bits) | (value << (64 - bits));
}

}  // namespace

void WipeMemory(void* data, size_t size)
{
    // Writing through a volatile pointer keeps the compiler from dropping
    // the writes as unused.
    volatile uint8_t* bytes = static_cast<volatile uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        bytes[i] = 0;
    }
}

Sha256::Sha256()
    : m_State{ 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 }
{
}

Sha256::~Sha256()
{
    WipeMemory(m_State, sizeof(m_State));
    WipeMemory(m_Block, sizeof(m_Block));
}

void Sha256::Compress()
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
    {
        w[i] = (uint32_t{ m_Block[i * 4] } << 24) | (uint32_t{ m_Block[i * 4 + 1] } << 16) |
               (uint32_t{ m_Block[i * 4 + 2] } << 8) | uint32_t{ m_Block[i * 4 + 3] };
    }
    for (int i = 16; i < 64; ++i)
    {
        const uint32_t s0 = Rotate32(w[i - 15], 7) ^ Rotate32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = Rotate32(w[i - 2], 17) ^ Rotate32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t v[8];
    for (int i = 0; i < 8; ++i)
    {
        v[i] = m_State[i];
    }
    for (int i = 0; i < 64; ++i)
    {
        const uint32_t s1 = Rotate32(v[4], 6) ^ Rotate32(v[4], 11) ^ Rotate32(v[4], 25);
        const uint32_t choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
        const uint32_t t1 = v[7] + s1 + choose + kRounds256[i] + w[i];
        const uint32_t s0 = Rotate32(v[0], 2) ^ Rotate32(v[0], 13) ^ Rotate32(v[0], 22);
        const uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        const uint32_t t2 = s0 + majority;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; ++i)
    {
        m_State[i] += v[i];
    }
}

void Sha256::Update(const uint8_t* data, size_t size)
{
    m_Total += size;
    for (size_t i = 0; i < size; ++i)
    {
        m_Block[m_Used++] = data[i];
        if (m_Used == sizeof(m_Block))
        {
            Compress();
            m_Used = 0;
        }
    }
}

void Sha256::Finish(uint8_t digest[kDigestSize])
{
    // A 1 bit, zeros up to the last 8 bytes of a block, then the length in
    // bits.
    const uint64_t bits = m_Total * 8;
    const uint8_t one = 0x80;
    const uint8_t zero = 0;
    Update(&one, 1);
    while (m_Used != sizeof(m_Block) - 8)
    {
        Update(&zero, 1);
    }
    uint8_t length[8];
    for (int i = 0; i < 8; ++i)
    {
        length[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
    }
    Update(length, sizeof(length));

    for (int i = 0; i < 8; ++i)
    {
        digest[i * 4] = static_cast<uint8_t>(m_State[i] >> 24);
        digest[i * 4 + 1] = static_cast<uint8_t>(m_State[i] >> 16);
        digest[i * 4 + 2] = static_cast<uint8_t>(m_State[i] >> 8);
        digest[i * 4 + 3] = static_cast<uint8_t>(m_State[i]);
    }
}

Sha512::Sha512()
    : m_State{ 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
               0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL }
{
}

Sha512::~Sha512()
{
    WipeMemory(m_State, sizeof(m_State));
    WipeMemory(m_Block, sizeof(m_Block));
}

void Sha512::Compress()
{
    uint64_t w[80];
    for (int i = 0; i < 16; ++i)
    {
        uint64_t word = 0;
        for (int byte = 0; byte < 8; ++byte)
        {
            word = (word << 8) | m_Block[i * 8 + byte];
        }
        w[i] = word;
    }
    for (int i = 16; i < 80; ++i)
    {
        const uint64_t s0 = Rotate64(w[i - 15], 1) ^ Rotate64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        const uint64_t s1 = Rotate64(w[i - 2], 19) ^ Rotate64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint64_t v[8];
    for (int i = 0; i < 8; ++i)
    {
        v[i] = m_State[i];
    }
    for (int i = 0; i < 80; ++i)
    {
        const uint64_t s1 = Rotate64(v[4], 14) ^ Rotate64(v[4], 18) ^ Rotate64(v[4], 41);
        const uint64_t choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
        const uint64_t t1 = v[7] + s1 + choose + kRounds512[i] + w[i];
        const uint64_t s0 = Rotate64(v[0], 28) ^ Rotate64(v[0], 34) ^ Rotate64(v[0], 39);
        const uint64_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        const uint64_t t2 = s0 + majority;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; ++i)
    {
        m_State[i] += v[i];
    }
}

void Sha512::Update(const uint8_t* data, size_t size)
{
    m_Total += size;
    for (size_t i = 0; i < size; ++i)
    {
        m_Block[m_Used++] = data[i];
        if (m_Used == sizeof(m_Block))
        {
            Compress();
            m_Used = 0;
        }
    }
}

void Sha512::Finish(uint8_t digest[kDigestSize])
{
    // A 1 bit, zeros up to the last 16 bytes of a block, then the length in
    // bits as 128 bits. A message here is far below 2^64 bits, so the high
    // half is zero.
    const uint64_t bits = m_Total * 8;
    const uint8_t one = 0x80;
    const uint8_t zero = 0;
    Update(&one, 1);
    while (m_Used != sizeof(m_Block) - 16)
    {
        Update(&zero, 1);
    }
    uint8_t length[16] = {};
    for (int i = 0; i < 8; ++i)
    {
        length[8 + i] = static_cast<uint8_t>(bits >> (56 - i * 8));
    }
    Update(length, sizeof(length));

    for (int i = 0; i < 8; ++i)
    {
        for (int byte = 0; byte < 8; ++byte)
        {
            digest[i * 8 + byte] = static_cast<uint8_t>(m_State[i] >> (56 - byte * 8));
        }
    }
}

std::string ToHex(const uint8_t* data, size_t size)
{
    static const char kDigits[] = "0123456789abcdef";
    std::string text;
    text.reserve(size * 2);
    for (size_t i = 0; i < size; ++i)
    {
        text += kDigits[data[i] >> 4];
        text += kDigits[data[i] & 0x0f];
    }
    return text;
}

bool FromHex(const std::string& text, uint8_t* out, size_t size)
{
    if (text.size() != size * 2)
    {
        return false;
    }
    for (size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        int value = 0;
        if (c >= '0' && c <= '9')
        {
            value = c - '0';
        }
        else if (c >= 'a' && c <= 'f')
        {
            value = c - 'a' + 10;
        }
        else if (c >= 'A' && c <= 'F')
        {
            value = c - 'A' + 10;
        }
        else
        {
            return false;
        }
        if (i % 2 == 0)
        {
            out[i / 2] = static_cast<uint8_t>(value << 4);
        }
        else
        {
            out[i / 2] |= static_cast<uint8_t>(value);
        }
    }
    return true;
}

}  // namespace DekiStore
