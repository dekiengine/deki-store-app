#pragma once

// The store's network through deki-http: the client the platform registered
// (WinHTTP on Windows, curl on Linux and the handhelds).

#include "StoreNet.h"

namespace Store
{

class DekiHttpNet : public IStoreNet
{
public:
    NetResponse Get(const std::string& url, size_t maxBytes) override;
    int Download(const std::string& url, const std::string& path, uint64_t maxBytes,
                 const std::function<void(uint64_t received, uint64_t total)>& progress,
                 const std::atomic<bool>* cancel) override;
};

}  // namespace Store
