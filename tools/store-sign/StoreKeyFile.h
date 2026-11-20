#pragma once

// The store owner's signing key, kept in a file on their computer. Only the
// editor's tools use this; nothing here is built into an app.
#include "Ed25519.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace DekiStore
{

// A key file, three lines of text:
//
//     deki-store-key 1
//     account | plain
//     <hex>
//
// With `account` the hex is the secret locked by Windows to the user account
// that made it. A copy of the file is then useless on another computer and to
// another user of this one. It does not stop a program running as that same
// user: anything the user runs can ask Windows to unlock it, as the editor
// does. Against that, keep the key on a hardware key instead.
//
// With `plain` the hex is the secret itself, for a backup key kept on a
// stick that stays unplugged.

enum class KeyProtection : uint8_t
{
    Account,  // locked to this Windows account
    Plain,    // the secret as it is
};

/// True where a key can be locked to the user's account (Windows).
bool AccountProtectionAvailable();

/// Fills `out` with random bytes from the system. Returns false when the
/// system gives none.
bool RandomBytes(uint8_t* out, size_t size);

/// Makes a new key and writes it to `path`, which must not exist yet: a key
/// is never written over. The file is read back before this returns true, so
/// a key that would not load is found at once. Gives the public key. On
/// failure returns false and says why in `error`.
bool CreateKeyFile(const std::string& path, KeyProtection protection, uint8_t publicKey[kEd25519KeySize],
                                  std::string& error);

/// Reads the secret from a key file. The caller wipes `seed` when done
/// (WipeMemory in Hash.h).
bool LoadKeyFile(const std::string& path, uint8_t seed[kEd25519SeedSize], std::string& error);

}  // namespace DekiStore

