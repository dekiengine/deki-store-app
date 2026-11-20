#include "PictureCache.h"

#include "../catalog/Hash.h"
#include "PngSprite.h"
#include "Sprite.h"

namespace Store
{

PictureCache::PictureCache(IStoreNet& net, std::string host)
    : m_Net(net),
      m_Host(std::move(host))
{
    m_Thread = std::thread([this]() { Run(); });
}

PictureCache::~PictureCache()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Stop = true;
    }
    m_Wake.notify_all();
    m_Thread.join();
    for (auto& [key, sprite] : m_Ready)
    {
        delete sprite;
    }
}

Deki2D::Sprite* PictureCache::Get(const DekiStore::CatalogImage& image, int width, int height)
{
    const std::string key = image.sha256 + "@" + std::to_string(width) + "x" + std::to_string(height);
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto ready = m_Ready.find(key);
    if (ready != m_Ready.end())
    {
        return ready->second;
    }
    for (const Wanted& wanted : m_Queue)
    {
        if (wanted.key == key)
        {
            return nullptr;
        }
    }
    m_Queue.push_back({ key, image, width, height });
    m_Wake.notify_one();
    return nullptr;
}

void PictureCache::Run()
{
    for (;;)
    {
        Wanted wanted;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Wake.wait(lock, [this]() { return m_Stop || !m_Queue.empty(); });
            if (m_Stop)
            {
                return;
            }
            wanted = m_Queue.front();
        }

        Deki2D::Sprite* sprite = nullptr;
        const NetResponse response = m_Net.Get(m_Host + "/" + wanted.image.path, wanted.image.sizeBytes);
        if (response.status >= 200 && response.status <= 299 && response.body.size() == wanted.image.sizeBytes)
        {
            DekiStore::Sha256 hash;
            hash.Update(reinterpret_cast<const uint8_t*>(response.body.data()), response.body.size());
            uint8_t digest[DekiStore::Sha256::kDigestSize];
            hash.Finish(digest);
            if (DekiStore::ToHex(digest, sizeof(digest)) == wanted.image.sha256)
            {
                sprite = Deki2D::CreateSpriteFromPng(reinterpret_cast<const uint8_t*>(response.body.data()),
                                                     response.body.size(), wanted.width, wanted.height);
            }
        }

        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Ready[wanted.key] = sprite;
        m_Queue.erase(m_Queue.begin());
    }
}

}  // namespace Store
