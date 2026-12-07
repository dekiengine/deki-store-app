#include "DekiHttpNet.h"

#include "DekiHttp.h"

#include <algorithm>

#ifdef _WIN32
#include "WinHttpClient.h"
#elif !defined(ESP_PLATFORM)
#include "CurlHttpClient.h"
#endif

namespace Store
{

DekiHttpNet::DekiHttpNet()
{
    // In the editor, deki-http's automatic setup registered a client, and on
    // Tactility the platform's package did; a built game elsewhere has one
    // only if its boot scene sets one up, so the store brings the system's.
    if (DekiHttp::GetCurrent())
    {
        return;
    }
#ifdef _WIN32
    m_Own = std::make_unique<DekiHttp::WinHttpClient>();
#elif !defined(ESP_PLATFORM)
    m_Own = std::make_unique<DekiHttp::CurlHttpClient>();
#endif
    if (m_Own)
    {
        DekiHttp::SetCurrent(m_Own.get());
    }
}

DekiHttpNet::~DekiHttpNet()
{
    if (m_Own && DekiHttp::GetCurrent() == m_Own.get())
    {
        DekiHttp::SetCurrent(nullptr);
    }
}

NetResponse DekiHttpNet::Get(const std::string& url, size_t maxBytes)
{
    // Stopped as it arrives once past `maxBytes` (a host could send a catalog
    // of any size), and checked again here for a client that measures only
    // after. Never 0, which there means no limit.
    DekiHttp::IDekiHttpClient::Response response = DekiHttp::GetAtMost(url, std::max<uint64_t>(maxBytes, 1), {}, 15000);
    if (response.body.size() > maxBytes)
    {
        return { -1, {}, "the answer was too large" };
    }
    return { response.status, std::move(response.body), std::move(response.error) };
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
