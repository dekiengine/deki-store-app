// The hashes and the signature check a device trusts the store with. Every
// expected value comes from outside this package (CryptoVectors.h: Python's
// hashlib, and an Ed25519 written separately from RFC 8032), so a mistake
// here cannot agree with itself.
//
// The cases that matter most are the refusals: a signature must fail when
// one bit of the message, the signature or the key changes, and when it is a
// second spelling of a good signature.

#include <gtest/gtest.h>

#include <Ed25519.h>
#include <Hash.h>

#include "CryptoVectors.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace DekiStore;

namespace
{

std::vector<uint8_t> Pattern(size_t length)
{
    std::vector<uint8_t> data(length);
    for (size_t i = 0; i < length; ++i)
    {
        data[i] = static_cast<uint8_t>((i * 7 + 3) & 0xff);
    }
    return data;
}

std::vector<uint8_t> Bytes(const char* hex)
{
    const std::string text = hex;
    std::vector<uint8_t> data(text.size() / 2);
    EXPECT_TRUE(FromHex(text, data.data(), data.size())) << hex;
    return data;
}

bool Verify(const std::vector<uint8_t>& key, const std::vector<uint8_t>& signature, const std::vector<uint8_t>& message)
{
    const MessagePart part{ message.data(), message.size() };
    return Ed25519Verify(key.data(), signature.data(), &part, 1);
}

// The order of the base point, low byte first.
const uint8_t kOrder[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                             0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                             0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10 };

}  // namespace

// --- Hashes ---

TEST(StoreHash, Sha256MatchesHashlibAtEveryPaddingShape)
{
    for (const auto& vector : DekiStoreVectors::kHashes)
    {
        const std::vector<uint8_t> data = Pattern(vector.length);
        Sha256 hash;
        hash.Update(data.data(), data.size());
        uint8_t digest[Sha256::kDigestSize];
        hash.Finish(digest);
        EXPECT_EQ(ToHex(digest, sizeof(digest)), vector.sha256) << "length " << vector.length;
    }
}

TEST(StoreHash, Sha512MatchesHashlibAtEveryPaddingShape)
{
    for (const auto& vector : DekiStoreVectors::kHashes)
    {
        const std::vector<uint8_t> data = Pattern(vector.length);
        Sha512 hash;
        hash.Update(data.data(), data.size());
        uint8_t digest[Sha512::kDigestSize];
        hash.Finish(digest);
        EXPECT_EQ(ToHex(digest, sizeof(digest)), vector.sha512) << "length " << vector.length;
    }
}

TEST(StoreHash, FeedingInPiecesGivesTheSameHash)
{
    // A download arrives in chunks of any size; the hash may not depend on
    // where they split.
    for (const auto& vector : DekiStoreVectors::kHashes)
    {
        const std::vector<uint8_t> data = Pattern(vector.length);
        for (size_t chunk : { size_t{ 1 }, size_t{ 7 }, size_t{ 64 }, size_t{ 130 } })
        {
            Sha256 hash256;
            Sha512 hash512;
            for (size_t offset = 0; offset < data.size(); offset += chunk)
            {
                const size_t size = data.size() - offset < chunk ? data.size() - offset : chunk;
                hash256.Update(data.data() + offset, size);
                hash512.Update(data.data() + offset, size);
            }
            uint8_t digest256[Sha256::kDigestSize];
            uint8_t digest512[Sha512::kDigestSize];
            hash256.Finish(digest256);
            hash512.Finish(digest512);
            EXPECT_EQ(ToHex(digest256, sizeof(digest256)), vector.sha256) << vector.length << " by " << chunk;
            EXPECT_EQ(ToHex(digest512, sizeof(digest512)), vector.sha512) << vector.length << " by " << chunk;
        }
    }
}

// --- Hex ---

TEST(StoreHex, RoundTripsAndReadsEitherCase)
{
    const uint8_t data[4] = { 0x00, 0x7f, 0xa5, 0xff };
    EXPECT_EQ(ToHex(data, sizeof(data)), "007fa5ff");
    uint8_t back[4] = {};
    ASSERT_TRUE(FromHex("007FA5ff", back, sizeof(back)));
    EXPECT_EQ(ToHex(back, sizeof(back)), "007fa5ff");
}

TEST(StoreHex, RefusesWrongLengthAndOtherCharacters)
{
    uint8_t out[2] = {};
    EXPECT_FALSE(FromHex("00", out, sizeof(out)));
    EXPECT_FALSE(FromHex("000000", out, sizeof(out)));
    EXPECT_FALSE(FromHex("00g0", out, sizeof(out)));
    EXPECT_FALSE(FromHex("00 0", out, sizeof(out)));
    EXPECT_FALSE(FromHex("", out, sizeof(out)));
}

// --- Signatures ---

TEST(StoreEd25519, PublicKeyMatchesTheReference)
{
    for (const auto& vector : DekiStoreVectors::kSignatures)
    {
        const std::vector<uint8_t> seed = Bytes(vector.seed);
        uint8_t key[kEd25519KeySize];
        Ed25519PublicKey(seed.data(), key);
        EXPECT_EQ(ToHex(key, sizeof(key)), vector.publicKey);
    }
}

TEST(StoreEd25519, SignatureMatchesTheReference)
{
    for (const auto& vector : DekiStoreVectors::kSignatures)
    {
        const std::vector<uint8_t> seed = Bytes(vector.seed);
        const std::vector<uint8_t> message = Bytes(vector.message);
        const MessagePart part{ message.data(), message.size() };
        uint8_t signature[kEd25519SignatureSize];
        Ed25519Sign(seed.data(), &part, 1, signature);
        EXPECT_EQ(ToHex(signature, sizeof(signature)), vector.signature);
    }
}

TEST(StoreEd25519, VerifiesTheReferenceSignatures)
{
    for (const auto& vector : DekiStoreVectors::kSignatures)
    {
        EXPECT_TRUE(Verify(Bytes(vector.publicKey), Bytes(vector.signature), Bytes(vector.message)))
            << vector.publicKey;
    }
}

TEST(StoreEd25519, RefusesWhenAnyBitOfTheSignatureChanges)
{
    const auto& vector = DekiStoreVectors::kSignatures[4];
    const std::vector<uint8_t> key = Bytes(vector.publicKey);
    const std::vector<uint8_t> message = Bytes(vector.message);
    const std::vector<uint8_t> good = Bytes(vector.signature);
    ASSERT_TRUE(Verify(key, good, message));
    for (size_t bit = 0; bit < good.size() * 8; ++bit)
    {
        std::vector<uint8_t> bad = good;
        bad[bit / 8] ^= static_cast<uint8_t>(1 << (bit % 8));
        EXPECT_FALSE(Verify(key, bad, message)) << "bit " << bit;
    }
}

TEST(StoreEd25519, RefusesWhenTheMessageChanges)
{
    const auto& vector = DekiStoreVectors::kSignatures[5];
    const std::vector<uint8_t> key = Bytes(vector.publicKey);
    const std::vector<uint8_t> signature = Bytes(vector.signature);
    const std::vector<uint8_t> message = Bytes(vector.message);
    ASSERT_FALSE(message.empty());
    for (size_t i = 0; i < message.size(); ++i)
    {
        std::vector<uint8_t> changed = message;
        changed[i] ^= 0x01;
        EXPECT_FALSE(Verify(key, signature, changed)) << "byte " << i;
    }
    std::vector<uint8_t> longer = message;
    longer.push_back(0);
    EXPECT_FALSE(Verify(key, signature, longer));
    std::vector<uint8_t> shorter(message.begin(), message.end() - 1);
    EXPECT_FALSE(Verify(key, signature, shorter));
}

TEST(StoreEd25519, RefusesAnotherKey)
{
    const auto& vector = DekiStoreVectors::kSignatures[6];
    const auto& other = DekiStoreVectors::kSignatures[7];
    EXPECT_FALSE(Verify(Bytes(other.publicKey), Bytes(vector.signature), Bytes(vector.message)));

    // One bit off the right key: another point, or no point at all.
    const std::vector<uint8_t> key = Bytes(vector.publicKey);
    for (size_t bit = 0; bit < key.size() * 8; ++bit)
    {
        std::vector<uint8_t> bad = key;
        bad[bit / 8] ^= static_cast<uint8_t>(1 << (bit % 8));
        EXPECT_FALSE(Verify(bad, Bytes(vector.signature), Bytes(vector.message))) << "bit " << bit;
    }
}

TEST(StoreEd25519, RefusesTheSecondSpellingOfAGoodSignature)
{
    // Adding the order to the scalar half gives a signature the curve maths
    // accepts just the same. Only the standard form may pass, or anyone could
    // make a second valid signature from a first.
    const auto& vector = DekiStoreVectors::kSignatures[3];
    std::vector<uint8_t> signature = Bytes(vector.signature);
    ASSERT_TRUE(Verify(Bytes(vector.publicKey), signature, Bytes(vector.message)));
    int carry = 0;
    for (int i = 0; i < 32; ++i)
    {
        const int sum = signature[32 + i] + kOrder[i] + carry;
        signature[32 + i] = static_cast<uint8_t>(sum & 0xff);
        carry = sum >> 8;
    }
    ASSERT_EQ(carry, 0);
    EXPECT_FALSE(Verify(Bytes(vector.publicKey), signature, Bytes(vector.message)));
}

TEST(StoreEd25519, AMessageInPiecesIsTheMessageJoined)
{
    const auto& vector = DekiStoreVectors::kSignatures[9];
    const std::vector<uint8_t> seed = Bytes(vector.seed);
    const std::vector<uint8_t> key = Bytes(vector.publicKey);
    const std::vector<uint8_t> message = Bytes(vector.message);
    ASSERT_GT(message.size(), size_t{ 10 });

    const MessagePart pieces[3] = { { message.data(), 4 }, { nullptr, 0 }, { message.data() + 4, message.size() - 4 } };
    uint8_t signature[kEd25519SignatureSize];
    Ed25519Sign(seed.data(), pieces, 3, signature);
    EXPECT_EQ(ToHex(signature, sizeof(signature)), vector.signature);
    EXPECT_TRUE(Ed25519Verify(key.data(), signature, pieces, 3));

    // The same pieces in another order are another message.
    const MessagePart swapped[2] = { { message.data() + 4, message.size() - 4 }, { message.data(), 4 } };
    EXPECT_FALSE(Ed25519Verify(key.data(), signature, swapped, 2));
}

TEST(StoreEd25519, RefusesAKeyThatIsNotOnTheCurve)
{
    // y = 2 has no x on the curve.
    std::vector<uint8_t> key(32, 0);
    key[0] = 2;
    const std::vector<uint8_t> signature(64, 0);
    EXPECT_FALSE(Verify(key, signature, {}));
}

TEST(StoreEd25519, RefusesKeysAnyoneCanSignFor)
{
    // Eight points of the curve come back to the start after at most eight
    // steps. With one of them as the "key", a signature made of fixed bytes
    // passes for about one message in eight or more, and for the all-zero
    // key (a key list slot nobody filled) one in four, with no secret at all.
    // So they are not keys, and neither are their second spellings.
    for (const char* weak : DekiStoreVectors::kWeakKeys)
    {
        const std::vector<uint8_t> key = Bytes(weak);
        // The first eight entries are the points themselves; each is tried as
        // the first half of the signature too, over a zero second half.
        for (int half = 0; half < 8; ++half)
        {
            std::vector<uint8_t> signature = Bytes(DekiStoreVectors::kWeakKeys[half]);
            signature.resize(64, 0);
            for (int i = 0; i < 64; ++i)
            {
                const std::vector<uint8_t> message(static_cast<size_t>(i) + 1, static_cast<uint8_t>(i));
                EXPECT_FALSE(Verify(key, signature, message)) << weak << " first half " << half << " message " << i;
            }
        }
    }
}

TEST(StoreEd25519, AKeyWrittenASecondWayIsNotTheKey)
{
    // Setting the unused top bit pattern is covered by the bit flips above;
    // this is the reference key with the prime added to its y, which only
    // fits for a y below 19, so it is checked on the neutral point instead:
    // "ee ff .. 7f" is 1 + prime, the same point as "01 00 .. 00".
    const std::vector<uint8_t> signature(64, 0);
    EXPECT_FALSE(Verify(Bytes("eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f"), signature, {}));
}

TEST(StoreHash, WipeMemoryClearsWhatItIsGiven)
{
    uint8_t secret[40];
    for (size_t i = 0; i < sizeof(secret); ++i)
    {
        secret[i] = static_cast<uint8_t>(i + 1);
    }
    WipeMemory(secret, sizeof(secret));
    for (uint8_t byte : secret)
    {
        EXPECT_EQ(byte, 0);
    }
}
