#include "DekiHttpNet.h"

#include "DekiHttp.h"

#ifdef _WIN32
#include "WinHttpClient.h"
#else
#include "CurlHttpClient.h"
#endif

namespace Store
{

DekiHttpNet::DekiHttpNet()
{
    // In the editor, deki-http's automatic setup registered a client; a built
    // game has one only if its boot scene sets one up, so the store brings
    // the platform's own. (A Tactility build needs its own client still.)
    if (DekiHttp::GetCurrent())
    {
        return;
    }
#ifdef _WIN32
    m_Own = std::make_unique<DekiHttp::WinHttpClient>();
#else
    m_Own = std::make_unique<DekiHttp::CurlHttpClient>();
#endif
    DekiHttp::SetCurrent(m_Own.get());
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
