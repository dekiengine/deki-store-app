#include "Ed25519.h"

#include "Hash.h"

namespace DekiStore
{

namespace
{

// A number modulo 2^255 - 19, as 16 limbs of 16 bits, low limb first. Limbs
// are signed and 64 bits wide, so sums and products need no carry until the
// end of a step. Every step below takes the same time whatever the values
// are, which matters when the value is a secret key.
using Field = int64_t[16];

// A point of the curve as (X, Y, Z, T) with x = X/Z, y = Y/Z, x*y = T/Z.
using Point = Field[4];

constexpr Field kZero = {};
constexpr Field kOne = { 1 };

// The curve's constant d = -121665/121666, and 2d.
constexpr Field kD = { 0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                       0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203 };
constexpr Field kD2 = { 0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                        0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406 };

// The base point: y = 4/5 and the even x that goes with it.
constexpr Field kBaseX = { 0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                           0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169 };
constexpr Field kBaseY = { 0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                           0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666 };

// A square root of -1.
constexpr Field kSqrtMinusOne = { 0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                                  0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83 };

// The number of points the base point makes, as bytes, low byte first:
// 2^252 + 27742317777372353535851937790883648493. Scalars are numbers modulo
// it.
constexpr uint8_t kOrder[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                 0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10 };

void FieldCopy(Field out, const Field in)
{
    for (int i = 0; i < 16; ++i)
    {
        out[i] = in[i];
    }
}

// Brings every limb back to 16 bits. What overflows the top limb is worth
// 2^256 = 38 modulo the prime, and is added to the lowest limb.
void FieldCarry(Field value)
{
    for (int i = 0; i < 16; ++i)
    {
        value[i] += int64_t{ 1 } << 16;
        const int64_t carry = value[i] >> 16;
        if (i < 15)
        {
            value[i + 1] += carry - 1;
        }
        else
        {
            value[0] += 38 * (carry - 1);
        }
        value[i] -= carry << 16;
    }
}

// Swaps a and b when `swap` is 1 and leaves them when it is 0, in the same
// time either way.
void FieldSwap(Field a, Field b, int64_t swap)
{
    const int64_t mask = ~(swap - 1);
    for (int i = 0; i < 16; ++i)
    {
        const int64_t difference = mask & (a[i] ^ b[i]);
        a[i] ^= difference;
        b[i] ^= difference;
    }
}

// Writes a number as its one standard form of 32 bytes: the value below the
// prime.
void FieldPack(uint8_t out[32], const Field in)
{
    Field value;
    Field reduced;
    FieldCopy(value, in);
    FieldCarry(value);
    FieldCarry(value);
    FieldCarry(value);
    // Subtract the prime twice, each time keeping the result only when it did
    // not go below zero.
    for (int round = 0; round < 2; ++round)
    {
        reduced[0] = value[0] - 0xffed;
        for (int i = 1; i < 15; ++i)
        {
            reduced[i] = value[i] - 0xffff - ((reduced[i - 1] >> 16) & 1);
            reduced[i - 1] &= 0xffff;
        }
        reduced[15] = value[15] - 0x7fff - ((reduced[14] >> 16) & 1);
        const int64_t wentBelowZero = (reduced[15] >> 16) & 1;
        reduced[14] &= 0xffff;
        FieldSwap(value, reduced, 1 - wentBelowZero);
    }
    for (int i = 0; i < 16; ++i)
    {
        out[2 * i] = static_cast<uint8_t>(value[i] & 0xff);
        out[2 * i + 1] = static_cast<uint8_t>(value[i] >> 8);
    }
}

void FieldUnpack(Field out, const uint8_t in[32])
{
    for (int i = 0; i < 16; ++i)
    {
        out[i] = in[2 * i] + (int64_t{ in[2 * i + 1] } << 8);
    }
    out[15] &= 0x7fff;
}

bool FieldEqual(const Field a, const Field b)
{
    uint8_t packedA[32];
    uint8_t packedB[32];
    FieldPack(packedA, a);
    FieldPack(packedB, b);
    uint8_t difference = 0;
    for (int i = 0; i < 32; ++i)
    {
        difference |= packedA[i] ^ packedB[i];
    }
    return difference == 0;
}

// 1 when the number is odd, in its standard form.
uint8_t FieldIsOdd(const Field value)
{
    uint8_t packed[32];
    FieldPack(packed, value);
    return packed[0] & 1;
}

void FieldAdd(Field out, const Field a, const Field b)
{
    for (int i = 0; i < 16; ++i)
    {
        out[i] = a[i] + b[i];
    }
}

void FieldSubtract(Field out, const Field a, const Field b)
{
    for (int i = 0; i < 16; ++i)
    {
        out[i] = a[i] - b[i];
    }
}

void FieldMultiply(Field out, const Field a, const Field b)
{
    int64_t product[31] = {};
    for (int i = 0; i < 16; ++i)
    {
        for (int j = 0; j < 16; ++j)
        {
            product[i + j] += a[i] * b[j];
        }
    }
    // Limb 16 and up are worth 2^256 = 38 times the limb 16 places lower.
    for (int i = 0; i < 15; ++i)
    {
        product[i] += 38 * product[i + 16];
    }
    for (int i = 0; i < 16; ++i)
    {
        out[i] = product[i];
    }
    FieldCarry(out);
    FieldCarry(out);
}

void FieldSquare(Field out, const Field a)
{
    FieldMultiply(out, a, a);
}

// 1/value, as value to the power prime - 2.
void FieldInvert(Field out, const Field value)
{
    Field result;
    FieldCopy(result, value);
    for (int bit = 253; bit >= 0; --bit)
    {
        FieldSquare(result, result);
        if (bit != 2 && bit != 4)
        {
            FieldMultiply(result, result, value);
        }
    }
    FieldCopy(out, result);
}

// value to the power (prime - 5) / 8, the step that finds a square root.
void FieldPowerForRoot(Field out, const Field value)
{
    Field result;
    FieldCopy(result, value);
    for (int bit = 250; bit >= 0; --bit)
    {
        FieldSquare(result, result);
        if (bit != 1)
        {
            FieldMultiply(result, result, value);
        }
    }
    FieldCopy(out, result);
}

// p = p + q. The same formula adds a point to itself.
void PointAdd(Point p, const Point q)
{
    Field a;
    Field b;
    Field c;
    Field d;
    Field e;
    Field f;
    Field g;
    Field h;
    Field t;

    FieldSubtract(a, p[1], p[0]);
    FieldSubtract(t, q[1], q[0]);
    FieldMultiply(a, a, t);
    FieldAdd(b, p[0], p[1]);
    FieldAdd(t, q[0], q[1]);
    FieldMultiply(b, b, t);
    FieldMultiply(c, p[3], q[3]);
    FieldMultiply(c, c, kD2);
    FieldMultiply(d, p[2], q[2]);
    FieldAdd(d, d, d);
    FieldSubtract(e, b, a);
    FieldSubtract(f, d, c);
    FieldAdd(g, d, c);
    FieldAdd(h, b, a);

    FieldMultiply(p[0], e, f);
    FieldMultiply(p[1], h, g);
    FieldMultiply(p[2], g, f);
    FieldMultiply(p[3], e, h);
}

void PointSwap(Point p, Point q, int64_t swap)
{
    for (int i = 0; i < 4; ++i)
    {
        FieldSwap(p[i], q[i], swap);
    }
}

// A point as 32 bytes: y, with the top bit saying whether x is odd.
void PointPack(uint8_t out[32], const Point p)
{
    Field inverseZ;
    Field x;
    Field y;
    FieldInvert(inverseZ, p[2]);
    FieldMultiply(x, p[0], inverseZ);
    FieldMultiply(y, p[1], inverseZ);
    FieldPack(out, y);
    out[31] ^= static_cast<uint8_t>(FieldIsOdd(x) << 7);
}

// out = scalar * q, with `scalar` 32 bytes, low byte first. q is used up.
void PointMultiply(Point out, Point q, const uint8_t scalar[32])
{
    FieldCopy(out[0], kZero);
    FieldCopy(out[1], kOne);
    FieldCopy(out[2], kOne);
    FieldCopy(out[3], kZero);
    for (int bit = 255; bit >= 0; --bit)
    {
        const int64_t set = (scalar[bit / 8] >> (bit & 7)) & 1;
        PointSwap(out, q, set);
        PointAdd(q, out);
        PointAdd(out, out);
        PointSwap(out, q, set);
    }
}

// out = scalar * the base point.
void PointMultiplyBase(Point out, const uint8_t scalar[32])
{
    Point base;
    FieldCopy(base[0], kBaseX);
    FieldCopy(base[1], kBaseY);
    FieldCopy(base[2], kOne);
    FieldMultiply(base[3], kBaseX, kBaseY);
    PointMultiply(out, base, scalar);
}

// Reads a packed point and gives its negative, which is what verifying
// needs. Returns false when the bytes are not a point of the curve.
bool PointUnpackNegated(Point out, const uint8_t packed[32])
{
    Field candidate;
    Field check;
    Field numerator;
    Field denominator;
    Field denominator2;
    Field denominator4;
    Field denominator6;

    FieldCopy(out[2], kOne);
    FieldUnpack(out[1], packed);
    // x^2 = (y^2 - 1) / (d*y^2 + 1).
    FieldSquare(numerator, out[1]);
    FieldMultiply(denominator, numerator, kD);
    FieldSubtract(numerator, numerator, out[2]);
    FieldAdd(denominator, out[2], denominator);

    FieldSquare(denominator2, denominator);
    FieldSquare(denominator4, denominator2);
    FieldMultiply(denominator6, denominator4, denominator2);
    FieldMultiply(candidate, denominator6, numerator);
    FieldMultiply(candidate, candidate, denominator);

    FieldPowerForRoot(candidate, candidate);
    FieldMultiply(candidate, candidate, numerator);
    FieldMultiply(candidate, candidate, denominator);
    FieldMultiply(candidate, candidate, denominator);
    FieldMultiply(out[0], candidate, denominator);

    // The candidate is the root, or the root times a square root of -1.
    FieldSquare(check, out[0]);
    FieldMultiply(check, check, denominator);
    if (!FieldEqual(check, numerator))
    {
        FieldMultiply(out[0], out[0], kSqrtMinusOne);
    }
    FieldSquare(check, out[0]);
    FieldMultiply(check, check, denominator);
    if (!FieldEqual(check, numerator))
    {
        return false;
    }

    if (FieldIsOdd(out[0]) == (packed[31] >> 7))
    {
        FieldSubtract(out[0], kZero, out[0]);
    }
    FieldMultiply(out[3], out[0], out[1]);
    return true;
}

// Reduces a 64-byte number modulo the order into 32 bytes. `value` holds one
// byte per entry on entry and is used as working space.
void ReduceModOrder(uint8_t out[32], int64_t value[64])
{
    for (int i = 63; i >= 32; --i)
    {
        int64_t carry = 0;
        int j = i - 32;
        for (; j < i - 12; ++j)
        {
            value[j] += carry - 16 * value[i] * kOrder[j - (i - 32)];
            carry = (value[j] + 128) >> 8;
            value[j] -= carry << 8;
        }
        value[j] += carry;
        value[i] = 0;
    }
    int64_t carry = 0;
    for (int j = 0; j < 32; ++j)
    {
        value[j] += carry - (value[31] >> 4) * kOrder[j];
        carry = value[j] >> 8;
        value[j] &= 255;
    }
    for (int j = 0; j < 32; ++j)
    {
        value[j] -= carry * kOrder[j];
    }
    for (int i = 0; i < 32; ++i)
    {
        value[i + 1] += value[i] >> 8;
        out[i] = static_cast<uint8_t>(value[i] & 255);
    }
}

// Reduces a 64-byte hash modulo the order, in place; the result is its first
// 32 bytes.
void ReduceHash(uint8_t hash[64])
{
    int64_t value[64];
    for (int i = 0; i < 64; ++i)
    {
        value[i] = hash[i];
        hash[i] = 0;
    }
    ReduceModOrder(hash, value);
}

// True when the 32-byte scalar is below the order: the one standard form.
bool ScalarIsCanonical(const uint8_t scalar[32])
{
    for (int i = 31; i >= 0; --i)
    {
        if (scalar[i] < kOrder[i])
        {
            return true;
        }
        if (scalar[i] > kOrder[i])
        {
            return false;
        }
    }
    return false;
}

// True when the 32 bytes are a point written in its one standard form: the
// y they hold is below the prime. The same point has a second spelling with
// the prime added, which must not pass for another key.
bool IsCanonicalPoint(const uint8_t packed[32])
{
    Field y;
    uint8_t again[32];
    FieldUnpack(y, packed);
    FieldPack(again, y);
    uint8_t difference = 0;
    for (int i = 0; i < 31; ++i)
    {
        difference |= again[i] ^ packed[i];
    }
    difference |= again[31] ^ (packed[31] & 0x7f);
    return difference == 0;
}

// True when the point is one of the eight that eight times over give the
// neutral point. For such a "key" a signature can be made with no secret at
// all, so it is no key. All zero bytes is one of them.
bool HasSmallOrder(const Point point)
{
    Point multiple;
    for (int i = 0; i < 4; ++i)
    {
        FieldCopy(multiple[i], point[i]);
    }
    for (int doubling = 0; doubling < 3; ++doubling)
    {
        PointAdd(multiple, multiple);
    }
    // The neutral point is x = 0, y = 1: X is zero and Y equals Z.
    return FieldEqual(multiple[0], kZero) && FieldEqual(multiple[1], multiple[2]);
}

void HashParts(Sha512& hash, const MessagePart* parts, size_t partCount)
{
    for (size_t i = 0; i < partCount; ++i)
    {
        if (parts[i].size > 0)
        {
            hash.Update(parts[i].data, parts[i].size);
        }
    }
}

// The secret scalar and the nonce prefix a seed stands for: its hash, with
// the scalar's bits fixed as the standard says.
void ExpandSeed(const uint8_t seed[kEd25519SeedSize], uint8_t expanded[64])
{
    Sha512 hash;
    hash.Update(seed, kEd25519SeedSize);
    hash.Finish(expanded);
    expanded[0] &= 248;
    expanded[31] &= 127;
    expanded[31] |= 64;
}

}  // namespace

bool Ed25519Verify(const uint8_t publicKey[kEd25519KeySize], const uint8_t signature[kEd25519SignatureSize],
                   const MessagePart* parts, size_t partCount)
{
    // The second half of a signature is a scalar. Without this check, adding
    // the order to it would give another signature that also passes.
    if (!ScalarIsCanonical(signature + 32))
    {
        return false;
    }
    Point negatedKey;
    if (!IsCanonicalPoint(publicKey) || !PointUnpackNegated(negatedKey, publicKey) || HasSmallOrder(negatedKey))
    {
        return false;
    }

    uint8_t challenge[64];
    Sha512 hash;
    hash.Update(signature, 32);
    hash.Update(publicKey, kEd25519KeySize);
    HashParts(hash, parts, partCount);
    hash.Finish(challenge);
    ReduceHash(challenge);

    // The signature holds when s*Base - challenge*Key is its first half.
    Point left;
    Point right;
    PointMultiply(left, negatedKey, challenge);
    PointMultiplyBase(right, signature + 32);
    PointAdd(left, right);

    uint8_t expected[32];
    PointPack(expected, left);
    uint8_t difference = 0;
    for (int i = 0; i < 32; ++i)
    {
        difference |= expected[i] ^ signature[i];
    }
    return difference == 0;
}

void Ed25519PublicKey(const uint8_t seed[kEd25519SeedSize], uint8_t publicKey[kEd25519KeySize])
{
    uint8_t expanded[64];
    ExpandSeed(seed, expanded);
    Point point;
    PointMultiplyBase(point, expanded);
    PointPack(publicKey, point);
    WipeMemory(expanded, sizeof(expanded));
}

void Ed25519Sign(const uint8_t seed[kEd25519SeedSize], const MessagePart* parts, size_t partCount,
                 uint8_t signature[kEd25519SignatureSize])
{
    uint8_t expanded[64];
    ExpandSeed(seed, expanded);
    uint8_t publicKey[kEd25519KeySize];
    Point point;
    PointMultiplyBase(point, expanded);
    PointPack(publicKey, point);

    // The nonce comes from the secret and the message, so signing the same
    // message twice gives the same signature and needs no random numbers.
    uint8_t nonce[64];
    {
        Sha512 hash;
        hash.Update(expanded + 32, 32);
        HashParts(hash, parts, partCount);
        hash.Finish(nonce);
    }
    ReduceHash(nonce);
    PointMultiplyBase(point, nonce);
    PointPack(signature, point);

    uint8_t challenge[64];
    {
        Sha512 hash;
        hash.Update(signature, 32);
        hash.Update(publicKey, kEd25519KeySize);
        HashParts(hash, parts, partCount);
        hash.Finish(challenge);
    }
    ReduceHash(challenge);

    // s = nonce + challenge * secret, modulo the order.
    int64_t sum[64] = {};
    for (int i = 0; i < 32; ++i)
    {
        sum[i] = nonce[i];
    }
    for (int i = 0; i < 32; ++i)
    {
        for (int j = 0; j < 32; ++j)
        {
            sum[i + j] += int64_t{ challenge[i] } * int64_t{ expanded[j] };
        }
    }
    ReduceModOrder(signature + 32, sum);

    WipeMemory(expanded, sizeof(expanded));
    WipeMemory(nonce, sizeof(nonce));
    WipeMemory(sum, sizeof(sum));
}

}  // namespace DekiStore
