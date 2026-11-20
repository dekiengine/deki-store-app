#include "DekiHttpNet.h"

#include "DekiHttp.h"

namespace Store
{

NetResponse DekiHttpNet::Get(const std::string& url, size_t maxBytes)
{
    DekiHttp::IDekiHttpClient::Response response = DekiHttp::Get(url, {}, 15000);
    if (response.body.size() > maxBytes)
    {
        return {};
    }
    return { response.status, std::move(response.body) };
}

int DekiHttpNet::Download(const std::string& url, const std::string& path, uint64_t maxBytes,
                          const std::function<void(uint64_t received, uint64_t total)>& progress,
                          const std::atomic<bool>* cancel)
{
    DekiHttp::HttpDownloadOptions options;
    options.maxBytes = maxBytes;
    options.progress = progress;
    options.cancel = cancel;
    return DekiHttp::Download(url, path, options);
}

}  // namespace Store
