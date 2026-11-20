#pragma once

// The store's network through deki-http: the client the platform registered
// (WinHTTP on Windows, curl on Linux and the handhelds), or the store's own
// when nothing registered one, as in a built game, where only the editor's
// automatic setup would have.

#include "StoreNet.h"

#include "IDekiHttpClient.h"

#include <memory>

namespace Store
{

class DekiHttpNet : public IStoreNet
{
public:
    DekiHttpNet();
    ~DekiHttpNet() override;

    DekiHttpNet(const DekiHttpNet&) = delete;
    DekiHttpNet& operator=(const DekiHttpNet&) = delete;

    NetResponse Get(const std::string& url, size_t maxBytes) override;
    int Download(const std::string& url, const std::string& path, uint64_t maxBytes,
                 const std::function<void(uint64_t received, uint64_t total)>& progress,
                 const std::atomic<bool>* cancel) override;

private:
    std::unique_ptr<DekiHttp::IDekiHttpClient> m_Own;  // set up here when none was
};

}  // namespace Store
