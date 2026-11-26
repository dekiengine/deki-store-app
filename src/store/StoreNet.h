#pragma once

// How the store reaches its host. The app uses DekiHttpNet; the tests use a
// stand-in, so everything above this runs without a network.

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace Store
{

struct NetResponse
{
    int status = -1;  // the HTTP status, or -1 when nothing came
    std::string body;
    std::string error;  // why nothing came, when the system says
};

class IStoreNet
{
public:
    virtual ~IStoreNet() = default;

    /// A small answer kept in memory, refused past `maxBytes`.
    virtual NetResponse Get(const std::string& url, size_t maxBytes) = 0;

    /// A file written to `path` as it arrives (see DekiHttp::Download):
    /// returns the status, -1 when nothing usable came.
    virtual int Download(const std::string& url, const std::string& path, uint64_t maxBytes,
                         const std::function<void(uint64_t received, uint64_t total)>& progress,
                         const std::atomic<bool>* cancel) = 0;
};

}  // namespace Store
