// store-sign: the store owner's signing tool, on their own computer.
//
//   store-sign keygen --key <file> [--portable]
//   store-sign public-key --key <file>
//   store-sign sign --catalog <file> --key <file> (--previous <file> | --first)
//                   [--signature <file>] [--previous-signature <file>] [--other-key <hex>]...
//   store-sign verify --catalog <file> --trust <hex>... [--signature <file>] [--last-sequence <n>]
//   store-sign hash <file>
//
// Each prints what it did as one JSON object. A secret key is only ever read
// from or written to a file: it is never an argument and never printed.

#include "../../src/catalog/Hash.h"
#include "../../src/catalog/StoreCatalog.h"
#include "StoreKeyFile.h"
#include "StorePublish.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
// `text` as a JSON string.
std::string Quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += c;
        }
        else if (static_cast<unsigned char>(c) < 0x20)
        {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned char>(c));
            out += escaped;
        }
        else
        {
            out += c;
        }
    }
    return out + "\"";
}

std::string QuotedList(const std::vector<std::string>& items)
{
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i)
    {
        out += (i ? "," : "") + Quoted(items[i]);
    }
    return out + "]";
}

// The command line after the command: --name value pairs, --flags, and
// plain words.
struct Arguments
{
    std::vector<std::pair<std::string, std::string>> named;
    std::vector<std::string> flags;
    std::vector<std::string> words;

    std::string Value(const std::string& name, const std::string& fallback = "") const
    {
        for (const auto& [key, value] : named)
        {
            if (key == name)
            {
                return value;
            }
        }
        return fallback;
    }

    std::vector<std::string> Values(const std::string& name) const
    {
        std::vector<std::string> out;
        for (const auto& [key, value] : named)
        {
            if (key == name)
            {
                out.push_back(value);
            }
        }
        return out;
    }

    bool Flag(const std::string& name) const
    {
        for (const auto& flag : flags)
        {
            if (flag == name)
            {
                return true;
            }
        }
        return false;
    }
};

// The options that take no value; every other --name takes the next word.
bool IsFlag(const std::string& name)
{
    return name == "portable" || name == "first";
}

bool Parse(int argc, char** argv, Arguments& args, std::string& error)
{
    for (int i = 2; i < argc; ++i)
    {
        const std::string word = argv[i];
        if (word.rfind("--", 0) != 0)
        {
            args.words.push_back(word);
            continue;
        }
        const std::string name = word.substr(2);
        if (IsFlag(name))
        {
            args.flags.push_back(name);
            continue;
        }
        if (i + 1 >= argc)
        {
            error = word + " needs a value";
            return false;
        }
        args.named.emplace_back(name, argv[++i]);
    }
    return true;
}

bool Required(const Arguments& args, const char* name, std::string& out, std::string& error)
{
    out = args.Value(name);
    if (out.empty())
    {
        error = std::string("--") + name + " is required";
        return false;
    }
    return true;
}

bool HexKeys(const std::vector<std::string>& texts, std::vector<std::string>& out, std::string& error)
{
    for (const auto& text : texts)
    {
        uint8_t bytes[DekiStore::kEd25519KeySize];
        if (!DekiStore::FromHex(text, bytes, sizeof(bytes)))
        {
            error = "a public key is 64 hex characters: " + text;
            return false;
        }
        out.push_back(text);
    }
    return true;
}

bool Keygen(const Arguments& args, std::string& result, std::string& error)
{
    std::string keyPath;
    if (!Required(args, "key", keyPath, error))
    {
        return false;
    }
    const bool portable = args.Flag("portable") || !DekiStore::AccountProtectionAvailable();
    uint8_t publicKey[DekiStore::kEd25519KeySize];
    if (!DekiStore::CreateKeyFile(
            keyPath, portable ? DekiStore::KeyProtection::Plain : DekiStore::KeyProtection::Account, publicKey, error))
    {
        return false;
    }
    result = "{\"key_path\":" + Quoted(keyPath) + ",\"protection\":" + Quoted(portable ? "plain" : "account") +
             ",\"public_key\":" + Quoted(DekiStore::ToHex(publicKey, sizeof(publicKey))) + "}";
    return true;
}

bool PublicKey(const Arguments& args, std::string& result, std::string& error)
{
    std::string keyPath;
    if (!Required(args, "key", keyPath, error))
    {
        return false;
    }
    uint8_t seed[DekiStore::kEd25519SeedSize];
    if (!DekiStore::LoadKeyFile(keyPath, seed, error))
    {
        return false;
    }
    uint8_t publicKey[DekiStore::kEd25519KeySize];
    DekiStore::Ed25519PublicKey(seed, publicKey);
    DekiStore::WipeMemory(seed, sizeof(seed));
    result = "{\"public_key\":" + Quoted(DekiStore::ToHex(publicKey, sizeof(publicKey))) + "}";
    return true;
}

bool Sign(const Arguments& args, std::string& result, std::string& error)
{
    DekiStore::SignRequest request;
    if (!Required(args, "catalog", request.catalogPath, error) || !Required(args, "key", request.keyPath, error) ||
        !HexKeys(args.Values("other-key"), request.otherKeys, error))
    {
        return false;
    }
    request.signaturePath = args.Value("signature", request.catalogPath + ".sig");
    request.previousCatalogPath = args.Value("previous");
    request.previousSignaturePath = args.Value("previous-signature");
    request.first = args.Flag("first");
    DekiStore::SignedCatalogInfo info;
    if (!DekiStore::SignCatalogFile(request, info, error))
    {
        return false;
    }
    result = "{\"signature_path\":" + Quoted(request.signaturePath) + ",\"sequence\":" + std::to_string(info.sequence) +
             ",\"previous_sequence\":" + std::to_string(info.previousSequence) +
             ",\"apps\":" + std::to_string(info.appCount) + ",\"pulled\":" + QuotedList(info.pulledIds) +
             ",\"public_key\":" + Quoted(info.publicKey) + "}";
    return true;
}

bool Verify(const Arguments& args, std::string& result, std::string& error)
{
    std::string catalogPath;
    std::vector<std::string> keyTexts;
    if (!Required(args, "catalog", catalogPath, error) || !HexKeys(args.Values("trust"), keyTexts, error))
    {
        return false;
    }
    if (keyTexts.empty())
    {
        error = "--trust <hex public key> is required, once for each key a device trusts";
        return false;
    }
    const std::string sequenceText = args.Value("last-sequence", "0");
    char* end = nullptr;
    const long long lastSequence = std::strtoll(sequenceText.c_str(), &end, 10);
    if (sequenceText.empty() || *end != '\0' || lastSequence < 0)
    {
        error = "--last-sequence is a whole number, 0 or above";
        return false;
    }
    std::vector<DekiStore::TrustedKey> keys(keyTexts.size());
    for (size_t i = 0; i < keyTexts.size(); ++i)
    {
        DekiStore::FromHex(keyTexts[i], keys[i].bytes, sizeof(keys[i].bytes));
    }
    std::string catalogText;
    std::string signatureText;
    // Read past the limit by one byte, so a device's "too large" answer is the
    // one reported.
    if (!DekiStore::ReadWholeFile(catalogPath, DekiStore::kMaxCatalogBytes + 1, catalogText, error) ||
        !DekiStore::ReadWholeFile(args.Value("signature", catalogPath + ".sig"), 4096, signatureText, error))
    {
        return false;
    }
    DekiStore::Catalog catalog;
    const DekiStore::CatalogResult read =
        DekiStore::ReadCatalog(catalogText, signatureText, keys.data(), keys.size(), lastSequence, catalog);
    std::vector<std::string> pulled;
    for (const DekiStore::PulledApp& app : catalog.pulled)
    {
        pulled.push_back(app.id);
    }
    result = std::string("{\"accepted\":") + (read == DekiStore::CatalogResult::Ok ? "true" : "false") +
             ",\"result\":" + Quoted(DekiStore::CatalogResultName(read)) +
             ",\"sequence\":" + std::to_string(catalog.sequence) + ",\"issued\":" + std::to_string(catalog.issuedAt) +
             ",\"apps\":" + std::to_string(catalog.apps.size()) + ",\"pulled\":" + QuotedList(pulled) + "}";
    return true;
}

bool Hash(const Arguments& args, std::string& result, std::string& error)
{
    if (args.words.size() != 1)
    {
        error = "hash takes one file";
        return false;
    }
    std::string sha256;
    uint64_t sizeBytes = 0;
    if (!DekiStore::HashFile(args.words[0], sha256, sizeBytes, error))
    {
        return false;
    }
    result = "{\"sha256\":" + Quoted(sha256) + ",\"sizeBytes\":" + std::to_string(sizeBytes) + "}";
    return true;
}

void Usage()
{
    std::fputs("store-sign: the Deki store owner's signing tool.\n"
               "  store-sign keygen --key <file> [--portable]\n"
               "  store-sign public-key --key <file>\n"
               "  store-sign sign --catalog <file> --key <file> (--previous <file> | --first)\n"
               "                  [--signature <file>] [--previous-signature <file>] [--other-key <hex>]...\n"
               "  store-sign verify --catalog <file> --trust <hex>... [--signature <file>] [--last-sequence <n>]\n"
               "  store-sign hash <file>\n",
               stderr);
}
}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        Usage();
        return 2;
    }
    const std::string command = argv[1];
    Arguments args;
    std::string error;
    std::string result;
    bool ok = Parse(argc, argv, args, error);
    if (ok)
    {
        if (command == "keygen")
        {
            ok = Keygen(args, result, error);
        }
        else if (command == "public-key")
        {
            ok = PublicKey(args, result, error);
        }
        else if (command == "sign")
        {
            ok = Sign(args, result, error);
        }
        else if (command == "verify")
        {
            ok = Verify(args, result, error);
        }
        else if (command == "hash")
        {
            ok = Hash(args, result, error);
        }
        else
        {
            Usage();
            return 2;
        }
    }
    if (!ok)
    {
        std::fprintf(stderr, "store-sign %s: %s\n", command.c_str(), error.c_str());
        return 1;
    }
    std::printf("%s\n", result.c_str());
    return 0;
}
