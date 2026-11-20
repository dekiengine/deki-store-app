#include "PictureCache.h"

#include "../catalog/Hash.h"
#include "PixelFormat.h"
#include "PngDecoder.h"
#include "Sprite.h"

#include <deki/providers/Memory.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Store
{

namespace
{

// How much of a pixel at (px, py), its centre half a pixel in, lies inside a
// w x h box with corners of radius r: 1 inside, 0 outside, between on the
// curve, so the corners come out smooth.
float Coverage(uint32_t px, uint32_t py, uint32_t w, uint32_t h, float r)
{
    if (r <= 0.0f)
    {
        return 1.0f;
    }
    const float x = static_cast<float>(px) + 0.5f;
    const float y = static_cast<float>(py) + 0.5f;
    const float dx = std::max(r - x, x - (static_cast<float>(w) - r));
    const float dy = std::max(r - y, y - (static_cast<float>(h) - r));
    if (dx <= 0.0f || dy <= 0.0f)
    {
        return 1.0f;
    }
    const float d = std::sqrt(dx * dx + dy * dy);
    return std::clamp(r - d + 0.5f, 0.0f, 1.0f);
}

// A sprite of the PNG in `style`: shrunk so it covers the box, the middle of it
// kept and its corners rounded. Read row by row, so no more
// than the sprite is kept. Its average colour goes to `rgb`. A picture smaller
// than the box is not enlarged: the sprite is then as large as the picture.
Deki2D::Sprite* StyledSprite(const uint8_t* data, size_t size, const PictureStyle& style, uint8_t rgb[3])
{
    Deki2D::Png::Info info;
    if (Deki2D::Png::ReadInfo(data, size, info) != Deki2D::Png::Result::Ok || info.width == 0 || info.height == 0 ||
        style.width <= 0 || style.height <= 0)
    {
        return nullptr;
    }
    // Shrunk to cover the box at the screen's pixels, then cut to it about the
    // middle. `density` is the screen pixels each of its pixels is drawn at,
    // per layout pixel: the screen's scale for a picture big enough, less
    // (down to 1) for a smaller one, which keeps its own size.
    const double boxScale = std::max(1.0, static_cast<double>(style.scale));
    const double cover = std::max(style.width * boxScale / info.width, style.height * boxScale / info.height);
    const double scale = std::min(1.0, cover);
    const double density = std::clamp(scale / cover * boxScale, 1.0, boxScale);
    const uint32_t readWidth = std::max<uint32_t>(1, static_cast<uint32_t>(std::ceil(info.width * scale)));
    const uint32_t readHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::ceil(info.height * scale)));
    const uint32_t width = std::min<uint32_t>(readWidth, static_cast<uint32_t>(std::lround(style.width * density)));
    const uint32_t height = std::min<uint32_t>(readHeight, static_cast<uint32_t>(std::lround(style.height * density)));
    const uint32_t left = (readWidth - width) / 2;
    const uint32_t top = (readHeight - height) / 2;

    std::unique_ptr<Deki2D::Sprite> sprite(new Deki2D::Sprite());
    sprite->width = static_cast<int32_t>(width);
    sprite->height = static_cast<int32_t>(height);
    sprite->pixelsPerMeter *= static_cast<float>(density);
    sprite->format = Deki::Texture2D::TextureFormat::RGB565A8;
    sprite->hasTransparency = false;
    sprite->hasAlpha = true;
    sprite->data =
        static_cast<uint8_t*>(Deki::Memory::Allocate(static_cast<size_t>(width) * height * 3, Deki::Memory::External));
#ifdef DEKI_EDITOR
    sprite->allocatedWithBackend = true;  // freed with Deki::Memory, as the loaders' are
#endif
    if (!sprite->data)
    {
        return nullptr;
    }

    const float radius = static_cast<float>(style.radius * density);
    uint64_t sum[3] = {};
    uint8_t* pixels = sprite->data;
    uint32_t gotWidth = 0;
    uint32_t gotHeight = 0;
    const Deki2D::Png::Result result = Deki2D::Png::Decode(
        data, size, readWidth, readHeight,
        [&](uint32_t readY, const uint8_t* rgba, uint32_t)
        {
            if (readY < top || readY >= top + height)
            {
                return;
            }
            const uint32_t y = readY - top;
            uint8_t* out = pixels + static_cast<size_t>(y) * width * 3;
            for (uint32_t x = 0; x < width; ++x)
            {
                const uint8_t* p = rgba + (left + x) * 4;
                for (int i = 0; i < 3; ++i)
                {
                    sum[i] += p[i];
                }
                DekiPixel::Store565(out + x * 3, DekiPixel::PackRGB565(p[0], p[1], p[2]));
                out[x * 3 + 2] = static_cast<uint8_t>(p[3] * Coverage(x, y, width, height, radius));
            }
        },
        gotWidth, gotHeight);
    if (result != Deki2D::Png::Result::Ok || gotWidth != readWidth || gotHeight != readHeight)
    {
        return nullptr;
    }
    const uint64_t count = static_cast<uint64_t>(width) * height;
    for (int i = 0; i < 3; ++i)
    {
        rgb[i] = static_cast<uint8_t>(sum[i] / count);
    }
    return sprite.release();
}

std::string KeyOf(const DekiStore::CatalogImage& image, const PictureStyle& style)
{
    return image.sha256 + "@" + std::to_string(style.width) + "x" + std::to_string(style.height) + "r" +
           std::to_string(style.radius) + "s" + std::to_string(style.scale);
}

}  // namespace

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

Deki2D::Sprite* PictureCache::Get(const DekiStore::CatalogImage& image, const PictureStyle& style)
{
    const std::string key = KeyOf(image, style);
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
    m_Queue.push_back({ key, image, style });
    m_Wake.notify_one();
    return nullptr;
}

bool PictureCache::Colour(const DekiStore::CatalogImage& image, uint8_t rgb[3])
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto found = m_Colours.find(image.sha256);
    if (found == m_Colours.end())
    {
        return false;
    }
    std::copy(found->second.rgb, found->second.rgb + 3, rgb);
    return true;
}

void PictureCache::Run()
{
    for (;;)
    {
        // The first picture wanted, in every style it is wanted in: it is
        // fetched once for all of them.
        std::vector<Wanted> styles;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Wake.wait(lock, [this]() { return m_Stop || !m_Queue.empty(); });
            if (m_Stop)
            {
                return;
            }
            for (const Wanted& wanted : m_Queue)
            {
                if (wanted.image.sha256 == m_Queue.front().image.sha256)
                {
                    styles.push_back(wanted);
                }
            }
        }

        const DekiStore::CatalogImage& image = styles.front().image;
        std::vector<Deki2D::Sprite*> sprites(styles.size(), nullptr);
        Colour3 colour;
        const NetResponse response = m_Net.Get(m_Host + "/" + image.path, image.sizeBytes);
        if (response.status >= 200 && response.status <= 299 && response.body.size() == image.sizeBytes)
        {
            DekiStore::Sha256 hash;
            hash.Update(reinterpret_cast<const uint8_t*>(response.body.data()), response.body.size());
            uint8_t digest[DekiStore::Sha256::kDigestSize];
            hash.Finish(digest);
            if (DekiStore::ToHex(digest, sizeof(digest)) == image.sha256)
            {
                for (size_t i = 0; i < styles.size(); ++i)
                {
                    sprites[i] = StyledSprite(reinterpret_cast<const uint8_t*>(response.body.data()),
                                              response.body.size(), styles[i].style, colour.rgb);
                }
            }
        }

        std::lock_guard<std::mutex> lock(m_Mutex);
        for (size_t i = 0; i < styles.size(); ++i)
        {
            m_Ready[styles[i].key] = sprites[i];
            if (sprites[i])
            {
                m_Colours[image.sha256] = colour;
            }
            m_Queue.erase(std::find_if(m_Queue.begin(), m_Queue.end(),
                                       [&](const Wanted& wanted) { return wanted.key == styles[i].key; }));
        }
    }
}

}  // namespace Store
