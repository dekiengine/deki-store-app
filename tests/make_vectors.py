# Writes CryptoVectors.h: the answers the crypto tests compare against.
#
# The hashes come from Python's hashlib. The signatures come from the Ed25519
# written below straight from RFC 8032 with whole-number arithmetic, which
# shares no code and no method with the package's own. Run it again only to
# add vectors:
#
#     python make_vectors.py
import hashlib
import os

P = 2 ** 255 - 19
ORDER = 2 ** 252 + 27742317777372353535851937790883648493
D = (-121665 * pow(121666, P - 2, P)) % P
SQRT_MINUS_ONE = pow(2, (P - 1) // 4, P)


def recover_x(y, odd):
    x2 = ((y * y - 1) * pow(D * y * y + 1, P - 2, P)) % P
    x = pow(x2, (P + 3) // 8, P)
    if (x * x - x2) % P:
        x = (x * SQRT_MINUS_ONE) % P
    assert (x * x - x2) % P == 0
    return P - x if (x & 1) != odd else x


BASE_Y = (4 * pow(5, P - 2, P)) % P
BASE = (recover_x(BASE_Y, 0), BASE_Y)


def add(a, b):
    x1, y1 = a
    x2, y2 = b
    k = D * x1 * x2 * y1 * y2
    x3 = (x1 * y2 + x2 * y1) * pow(1 + k, P - 2, P)
    y3 = (y1 * y2 + x1 * x2) * pow(1 - k, P - 2, P)
    return (x3 % P, y3 % P)


def multiply(scalar, point):
    result = (0, 1)
    while scalar:
        if scalar & 1:
            result = add(result, point)
        point = add(point, point)
        scalar >>= 1
    return result


def pack(point):
    x, y = point
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def expand(seed):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:]


def public_key(seed):
    return pack(multiply(expand(seed)[0], BASE))


def sign(seed, message):
    a, prefix = expand(seed)
    key = pack(multiply(a, BASE))
    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), "little") % ORDER
    first = pack(multiply(r, BASE))
    h = int.from_bytes(hashlib.sha512(first + key + message).digest(), "little") % ORDER
    return first + ((r + h * a) % ORDER).to_bytes(32, "little")


def c_string(data):
    return '"' + data.hex() + '"'


def pattern(length):
    return bytes((i * 7 + 3) & 0xff for i in range(length))


lines = [
    "// Written by make_vectors.py; do not edit. The answers the crypto tests",
    "// compare against, from Python's hashlib and from an Ed25519 that shares",
    "// no code with the package's.",
    "#pragma once",
    "",
    "#include <cstddef>",
    "",
    "namespace DekiStoreVectors",
    "{",
    "",
    "// A message of `length` bytes where byte i is (i * 7 + 3) & 0xff.",
    "struct HashVector",
    "{",
    "    size_t length;",
    "    const char* sha256;",
    "    const char* sha512;",
    "};",
    "",
    "constexpr HashVector kHashes[] = {",
]
# Around the block sizes, where the padding changes shape.
for length in (0, 1, 3, 55, 56, 57, 63, 64, 65, 111, 112, 113, 119, 120, 121, 127, 128, 129, 1000, 4099):
    data = pattern(length)
    lines.append(f"    {{ {length}, {c_string(hashlib.sha256(data).digest())},")
    lines.append(f"      {c_string(hashlib.sha512(data).digest())} }},")
lines += [
    "};",
    "",
    "// Hex of the seed, the public key, the message and the signature.",
    "struct SignatureVector",
    "{",
    "    const char* seed;",
    "    const char* publicKey;",
    "    const char* message;",
    "    const char* signature;",
    "};",
    "",
    "constexpr SignatureVector kSignatures[] = {",
]
# The first three are RFC 8032's own (section 7.1, tests 1 to 3); the rest are
# seeds and messages made from a fixed pattern.
cases = [
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", ""),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "72"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7", "af82"),
]
for i in range(12):
    seed = hashlib.sha256(b"deki-store test seed %d" % i).digest()
    cases.append((seed.hex(), pattern(i * 37).hex()))
for seed_hex, message_hex in cases:
    seed = bytes.fromhex(seed_hex)
    message = bytes.fromhex(message_hex)
    lines.append(f"    {{ {c_string(seed)}, {c_string(public_key(seed))},")
    lines.append(f"      {c_string(message)},")
    lines.append(f"      {c_string(sign(seed, message))} }},")
lines += ["};", ""]


def point_with_y(y):
    """A point of the curve with this y, or None when there is none."""
    x2 = ((y * y - 1) * pow(D * y * y + 1, P - 2, P)) % P
    x = pow(x2, (P + 3) // 8, P)
    if (x * x - x2) % P:
        x = (x * SQRT_MINUS_ONE) % P
    if (x * x - x2) % P:
        return None
    return (x, y)


# Any point times the order lands on one of the eight points of small order.
# Walking the multiples of one that has order 8 gives all eight.
small = None
y = 2
while small is None:
    candidate = point_with_y(y)
    y += 1
    if candidate is None:
        continue
    q = multiply(ORDER, candidate)
    if multiply(4, q) != (0, 1):
        small = q
weak = []
current = (0, 1)
for _ in range(8):
    weak.append(pack(current).hex())
    current = add(current, small)
assert len(set(weak)) == 8 and current == (0, 1)
# The same points written a second way: y with the prime added (y = 0 and
# y = 1 leave room for it), and x = 0 with the "x is odd" bit set.
for value in (P, P + 1):
    weak.append(value.to_bytes(32, "little").hex())
    weak.append((value | (1 << 255)).to_bytes(32, "little").hex())
weak.append((1 | (1 << 255)).to_bytes(32, "little").hex())

lines += [
    "// Keys that are not real keys: the eight points of small order, for which",
    "// a signature can be made without any secret, then second spellings of",
    "// some of them.",
    "constexpr const char* kWeakKeys[] = {",
]
for key in weak:
    lines.append(f'    "{key}",')
lines += ["};", "", "}  // namespace DekiStoreVectors", ""]

here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "CryptoVectors.h"), "w", newline="\n") as f:
    f.write("\n".join(lines))
print("RFC test 1 public key:", public_key(bytes.fromhex(cases[0][0])).hex())
print("RFC test 1 signature: ", sign(bytes.fromhex(cases[0][0]), b"").hex())
print("RFC test 3 signature: ", sign(bytes.fromhex(cases[2][0]), bytes.fromhex("af82")).hex())
