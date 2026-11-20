#pragma once

#include <cstddef>
#include <cstdint>

namespace DekiStore
{

/// Ed25519 signatures (RFC 8032), the pure form: the message is signed as it
/// is, not a hash of it.
///
/// A device only ever calls Ed25519Verify, with public keys built into the
/// app. Signing happens on the store owner's computer.
constexpr size_t kEd25519KeySize = 32;
constexpr size_t kEd25519SeedSize = 32;
constexpr size_t kEd25519SignatureSize = 64;

/// One piece of a message. A message given as several pieces is signed and
/// verified as the pieces joined, without copying them into one buffer.
struct MessagePart
{
    const uint8_t* data = nullptr;
    size_t size = 0;
};

/// True when `signature` is `publicKey`'s signature of the message. It is
/// false for a wrong signature and also for one that is not in its one
/// standard form, so a signature cannot be altered and still pass.
///
/// It is also false for a `publicKey` that is not a real key: one not in its
/// standard form, or one of the few values (all zero bytes among them) that
/// anyone can make a passing signature for without a secret.
bool Ed25519Verify(const uint8_t publicKey[kEd25519KeySize],
                                  const uint8_t signature[kEd25519SignatureSize], const MessagePart* parts,
                                  size_t partCount);

/// The public key of the secret `seed`.
void Ed25519PublicKey(const uint8_t seed[kEd25519SeedSize], uint8_t publicKey[kEd25519KeySize]);

/// Signs the message with the secret `seed`.
void Ed25519Sign(const uint8_t seed[kEd25519SeedSize], const MessagePart* parts, size_t partCount,
                                uint8_t signature[kEd25519SignatureSize]);

}  // namespace DekiStore
