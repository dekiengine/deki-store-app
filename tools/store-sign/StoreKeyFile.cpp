#include "StoreKeyFile.h"

#include "Hash.h"

#include <filesystem>
#include <fstream>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <bcrypt.h>
#include <dpapi.h>
#include <io.h>
#else
#include <cstdio>
#include <unistd.h>
#endif

namespace DekiStore
{

namespace
{

namespace fs = std::filesystem;

constexpr const char* kKeyHeader = "deki-store-key 1";

#ifdef _WIN32

// Locks `secret` to the Windows account running the editor.
bool Protect(const uint8_t* secret, size_t size, std::vector<uint8_t>& locked)
{
    DATA_BLOB in;
    in.pbData = const_cast<BYTE*>(secret);
    in.cbData = static_cast<DWORD>(size);
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"Deki store signing key", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
    {
        return false;
    }
    locked.assign(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool Unprotect(const std::vector<uint8_t>& locked, std::vector<uint8_t>& secret)
{
    DATA_BLOB in;
    in.pbData = const_cast<BYTE*>(locked.data());
    in.cbData = static_cast<DWORD>(locked.size());
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
    {
        return false;
    }
    secret.assign(out.pbData, out.pbData + out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

#else

bool Protect(const uint8_t*, size_t, std::vector<uint8_t>&)
{
    return false;
}

bool Unprotect(const std::vector<uint8_t>&, std::vector<uint8_t>&)
{
    return false;
}

#endif

// Makes the file and writes `text` to it, only if nothing is at `path` yet.
// The check and the making are one step, so a file put there in between is
// never written over, and on Linux and macOS the file is the owner's alone
// from the moment it exists.
bool WriteNewFile(const fs::path& path, const std::string& text)
{
#ifdef _WIN32
    const int file = _wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (file < 0)
    {
        return false;
    }
    const int written = _write(file, text.data(), static_cast<unsigned int>(text.size()));
    const bool closed = _close(file) == 0;
#else
    const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    if (file < 0)
    {
        return false;
    }
    const auto written = write(file, text.data(), text.size());
    const bool closed = close(file) == 0;
#endif
    return closed && written >= 0 && static_cast<size_t>(written) == text.size();
}

}  // namespace

bool AccountProtectionAvailable()
{
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

bool RandomBytes(uint8_t* out, size_t size)
{
#ifdef _WIN32
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    FILE* source = std::fopen("/dev/urandom", "rb");
    if (!source)
    {
        return false;
    }
    const size_t read = std::fread(out, 1, size, source);
    std::fclose(source);
    return read == size;
#endif
}

bool CreateKeyFile(const std::string& path, KeyProtection protection, uint8_t publicKey[kEd25519KeySize],
                   std::string& error)
{
    if (protection == KeyProtection::Account && !AccountProtectionAvailable())
    {
        error = "a key can be locked to the user's account on Windows only; make a plain key here";
        return false;
    }

    uint8_t seed[kEd25519SeedSize];
    if (!RandomBytes(seed, sizeof(seed)))
    {
        error = "the system gave no random bytes";
        return false;
    }

    std::string text = std::string(kKeyHeader) + "\n";
    if (protection == KeyProtection::Account)
    {
        std::vector<uint8_t> locked;
        if (!Protect(seed, sizeof(seed), locked))
        {
            WipeMemory(seed, sizeof(seed));
            error = "Windows could not lock the key to this account";
            return false;
        }
        text += "account\n" + ToHex(locked.data(), locked.size()) + "\n";
    }
    else
    {
        text += "plain\n" + ToHex(seed, sizeof(seed)) + "\n";
    }
    Ed25519PublicKey(seed, publicKey);
    WipeMemory(seed, sizeof(seed));

    const bool made = WriteNewFile(fs::path(path), text);
    WipeMemory(text.data(), text.size());
    if (!made)
    {
        std::error_code ec;
        error = fs::exists(fs::path(path), ec) ? "'" + path + "' exists already; a key file is never written over"
                                               : "could not write '" + path + "'";
        return false;
    }

    // Read it back: a key file that does not load is found now, not on the
    // day the backup is needed.
    uint8_t loaded[kEd25519SeedSize];
    uint8_t loadedKey[kEd25519KeySize];
    std::string loadError;
    bool same = LoadKeyFile(path, loaded, loadError);
    if (same)
    {
        Ed25519PublicKey(loaded, loadedKey);
        for (size_t i = 0; i < kEd25519KeySize; ++i)
        {
            same = same && loadedKey[i] == publicKey[i];
        }
    }
    WipeMemory(loaded, sizeof(loaded));
    if (!same)
    {
        std::error_code ec;
        fs::remove(fs::path(path), ec);
        error = "the key file did not read back as it was written" + (loadError.empty() ? "" : ": " + loadError);
        return false;
    }
    return true;
}

bool LoadKeyFile(const std::string& path, uint8_t seed[kEd25519SeedSize], std::string& error)
{
    std::ifstream file(fs::path(path), std::ios::binary);
    std::string header;
    std::string protection;
    std::string hex;
    if (!file || !std::getline(file, header) || !std::getline(file, protection) || !std::getline(file, hex))
    {
        error = "could not read the key file '" + path + "'";
        return false;
    }
    for (std::string* line : { &header, &protection, &hex })
    {
        if (!line->empty() && line->back() == '\r')
        {
            line->pop_back();
        }
    }

    bool loaded = false;
    if (header != kKeyHeader)
    {
        error = "'" + path + "' is not a store key file";
    }
    else if (protection == "plain")
    {
        loaded = FromHex(hex, seed, kEd25519SeedSize);
        if (!loaded)
        {
            error = "the key in '" + path + "' is damaged";
        }
    }
    else if (protection == "account")
    {
        std::vector<uint8_t> locked(hex.size() / 2);
        std::vector<uint8_t> secret;
        if (locked.empty() || !FromHex(hex, locked.data(), locked.size()))
        {
            error = "the key in '" + path + "' is damaged";
        }
        else if (!Unprotect(locked, secret) || secret.size() != kEd25519SeedSize)
        {
            error = "this key is locked to the Windows account that made it, and this is another account or "
                    "computer";
        }
        else
        {
            for (size_t i = 0; i < kEd25519SeedSize; ++i)
            {
                seed[i] = secret[i];
            }
            loaded = true;
        }
        if (!secret.empty())
        {
            WipeMemory(secret.data(), secret.size());
        }
    }
    else
    {
        error = "'" + path + "' is protected in a way this editor does not know";
    }
    // A plain key's hex is the secret itself.
    WipeMemory(hex.data(), hex.size());
    if (!loaded)
    {
        WipeMemory(seed, kEd25519SeedSize);
    }
    return loaded;
}

}  // namespace DekiStore

