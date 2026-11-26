#include "PictureCache.h"

#include "../catalog/Hash.h"
#include "PixelFormat.h"
#include "PngDecoder.h"
#include "Sprite.h"

#include <deki/providers/Buffer.h>
#include <deki/providers/Memory.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <vector>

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

// How a w x h picture becomes a sprite in a style: shrunk to `read` so it
// covers the box at the screen's pixels, then the middle `width` x `height`
// of that kept. `density` is the screen pixels each of its pixels is drawn
// at, per layout pixel: the screen's scale for a picture big enough, less
// (down to 1) for a smaller one, which keeps its own size and is not enlarged.
struct Fit
{
    uint32_t readWidth = 0;
    uint32_t readHeight = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    double density = 1.0;
};

bool FitFor(uint32_t pictureWidth, uint32_t pictureHeight, const PictureStyle& style, Fit& fit)
{
    if (pictureWidth == 0 || pictureHeight == 0 || style.width <= 0 || style.height <= 0)
    {
        return false;
    }
    const double boxScale = std::max(1.0, static_cast<double>(style.scale));
    const double cover = std::max(style.width * boxScale / pictureWidth, style.height * boxScale / pictureHeight);
    const double scale = std::min(1.0, cover);
    fit.density = std::clamp(scale / cover * boxScale, 1.0, boxScale);
    fit.readWidth = std::max<uint32_t>(1, static_cast<uint32_t>(std::ceil(pictureWidth * scale)));
    fit.readHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::ceil(pictureHeight * scale)));
    fit.width = std::min<uint32_t>(fit.readWidth, static_cast<uint32_t>(std::lround(style.width * fit.density)));
    fit.height = std::min<uint32_t>(fit.readHeight, static_cast<uint32_t>(std::lround(style.height * fit.density)));
    return true;
}

// The PNG read once, at `width` x `height`, as RGBA: decoding is what takes
// the time on a small device, so each picture is decoded once for all the
// sizes it is wanted in.
struct Decoded
{
    Deki::Buffer<uint8_t> rgba;
    uint32_t width = 0;
    uint32_t height = 0;
};

bool Decode(const uint8_t* data, size_t size, uint32_t width, uint32_t height, Decoded& out)
{
    if (!out.rgba.Allocate(static_cast<size_t>(width) * height * 4, Deki::Memory::External))
    {
        return false;
    }
    uint8_t* pixels = out.rgba.Data();
    uint32_t gotWidth = 0;
    uint32_t gotHeight = 0;
    const Deki2D::Png::Result result = Deki2D::Png::Decode(
        data, size, width, height,
        [&](uint32_t y, const uint8_t* rgba, uint32_t)
        {
            if (y < height)
            {
                std::copy(rgba, rgba + static_cast<size_t>(width) * 4, pixels + static_cast<size_t>(y) * width * 4);
            }
            // A pause now and then: decoding takes a second on a small
            // device, and the downloads (on Tactility a task of low
            // priority) and the game need their turn meanwhile.
            if (y % 8 == 7)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        },
        gotWidth, gotHeight);
    out.width = width;
    out.height = height;
    return result == Deki2D::Png::Result::Ok && gotWidth == width && gotHeight == height;
}

// `from` shrunk to `width` x `height` (no larger than it): each pixel the
// average of the ones it covers.
bool Shrink(const Decoded& from, uint32_t width, uint32_t height, Decoded& out)
{
    if (!out.rgba.Allocate(static_cast<size_t>(width) * height * 4, Deki::Memory::External))
    {
        return false;
    }
    out.width = width;
    out.height = height;
    const uint8_t* src = from.rgba.Data();
    uint8_t* dst = out.rgba.Data();
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint32_t y0 = y * from.height / height;
        const uint32_t y1 = std::max(y0 + 1, (y + 1) * from.height / height);
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t x0 = x * from.width / width;
            const uint32_t x1 = std::max(x0 + 1, (x + 1) * from.width / width);
            uint32_t sum[4] = {};
            for (uint32_t sy = y0; sy < y1; ++sy)
            {
                const uint8_t* p = src + (static_cast<size_t>(sy) * from.width + x0) * 4;
                for (uint32_t sx = x0; sx < x1; ++sx, p += 4)
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        sum[i] += p[i];
                    }
                }
            }
            const uint32_t count = (y1 - y0) * (x1 - x0);
            uint8_t* q = dst + (static_cast<size_t>(y) * width + x) * 4;
            for (int i = 0; i < 4; ++i)
            {
                q[i] = static_cast<uint8_t>(sum[i] / count);
            }
        }
    }
    return true;
}

// A sprite in `style` from the picture read at the style's size: the middle
// kept and its corners rounded. Its average colour goes to `rgb`.
Deki2D::Sprite* StyledSprite(const Decoded& read, const Fit& fit, const PictureStyle& style, uint8_t rgb[3])
{
    const uint32_t width = fit.width;
    const uint32_t height = fit.height;
    const uint32_t left = (read.width - width) / 2;
    const uint32_t top = (read.height - height) / 2;
    const double density = fit.density;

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
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint8_t* rgba = read.rgba.Data() + (static_cast<size_t>(top + y) * read.width + left) * 4;
        uint8_t* out = pixels + static_cast<size_t>(y) * width * 3;
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint8_t* p = rgba + x * 4;
            for (int i = 0; i < 3; ++i)
            {
                sum[i] += p[i];
            }
            DekiPixel::Store565(out + x * 3, DekiPixel::PackRGB565(p[0], p[1], p[2]));
            out[x * 3 + 2] = static_cast<uint8_t>(p[3] * Coverage(x, y, width, height, radius));
        }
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
           std::to_string(style.radius) + "s" +
           std::to_string(static_cast<int>(std::lround(style.scale * 2.0f)));  // in halves
}

}  // namespace

PictureCache::PictureCache(IStoreNet& net, std::string host, size_t keepBytes)
    : m_Net(net),
      m_Host(std::move(host)),
      m_KeepBytes(keepBytes)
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
    for (auto& [key, ready] : m_Ready)
    {
        delete ready.sprite;
    }
}

void PictureCache::BeginFrame()
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    ++m_Frame;
    std::erase_if(m_Queue, [this](const Wanted& wanted) { return IsStale(wanted.request, m_Frame); });
}

Deki2D::Sprite* PictureCache::Get(const DekiStore::CatalogImage& image, const PictureStyle& style, PictureNeed need)
{
    const std::string key = KeyOf(image, style);
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto ready = m_Ready.find(key);
    if (ready != m_Ready.end())
    {
        ready->second.kept.lastUsed = m_Frame;
        return ready->second.sprite;
    }
    for (Wanted& wanted : m_Queue)
    {
        if (wanted.key == key)
        {
            wanted.request.lastAsked = m_Frame;
            wanted.request.need = std::min(wanted.request.need, need);
            return nullptr;
        }
    }
    m_Queue.push_back({ key, image, style, PictureRequest{ m_Frame, m_Frame, need } });
    m_Wake.notify_one();
    return nullptr;
}

void PictureCache::EndFrame(const std::vector<const Deki2D::Sprite*>& shown)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    std::vector<std::map<std::string, Ready>::iterator> entries;
    std::vector<KeptPicture> kept;
    for (auto it = m_Ready.begin(); it != m_Ready.end(); ++it)
    {
        if (it->second.sprite && std::find(shown.begin(), shown.end(), it->second.sprite) != shown.end())
        {
            it->second.kept.lastUsed = m_Frame;
        }
        entries.push_back(it);
        kept.push_back(it->second.kept);
    }
    for (const size_t i : PicturesToLetGo(kept, m_Frame, m_KeepBytes))
    {
        delete entries[i]->second.sprite;
        m_Ready.erase(entries[i]);
    }
}

void PictureCache::KeepFile(const std::string& sha256, const std::string& bytes)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    File& file = m_Files[sha256];
    file.bytes = bytes;
    file.kept = { m_Frame, bytes.size() };
    std::vector<std::map<std::string, File>::iterator> entries;
    std::vector<KeptPicture> kept;
    for (auto it = m_Files.begin(); it != m_Files.end(); ++it)
    {
        entries.push_back(it);
        kept.push_back(it->second.kept);
    }
    // The one just kept is in use this frame, so it stays even when it is
    // over the budget alone.
    for (const size_t i : PicturesToLetGo(kept, m_Frame, kKeepFileBytes))
    {
        m_Files.erase(entries[i]);
    }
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

bool PictureCache::Busy()
{
    // A request leaves the queue only once its picture is made.
    std::lock_guard<std::mutex> lock(m_Mutex);
    return !m_Queue.empty();
}

void PictureCache::Run()
{
    for (;;)
    {
        // The picture wanted most, in every style it is wanted in: it is
        // fetched once for all of them.
        std::vector<Wanted> styles;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Wake.wait(lock, [this]() { return m_Stop || !m_Queue.empty(); });
            if (m_Stop)
            {
                return;
            }
            std::vector<PictureRequest> requests;
            for (const Wanted& wanted : m_Queue)
            {
                requests.push_back(wanted.request);
            }
            const std::string sha256 = m_Queue[NextRequest(requests)].image.sha256;
            for (const Wanted& wanted : m_Queue)
            {
                if (wanted.image.sha256 == sha256)
                {
                    styles.push_back(wanted);
                }
            }
        }

        // The file: kept from before, or downloaded and checked.
        const DekiStore::CatalogImage& image = styles.front().image;
        std::string file;
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const auto kept = m_Files.find(image.sha256);
            if (kept != m_Files.end())
            {
                kept->second.kept.lastUsed = m_Frame;
                file = kept->second.bytes;
                have = true;
            }
        }
        if (!have)
        {
            NetResponse response = m_Net.Get(m_Host + "/" + image.path, image.sizeBytes);
            if (response.status >= 200 && response.status <= 299 && response.body.size() == image.sizeBytes)
            {
                DekiStore::Sha256 hash;
                hash.Update(reinterpret_cast<const uint8_t*>(response.body.data()), response.body.size());
                uint8_t digest[DekiStore::Sha256::kDigestSize];
                hash.Finish(digest);
                have = DekiStore::ToHex(digest, sizeof(digest)) == image.sha256;
                if (have)
                {
                    file = std::move(response.body);
                    KeepFile(image.sha256, file);
                }
            }
        }

        std::vector<Deki2D::Sprite*> sprites(styles.size(), nullptr);
        Colour3 colour;
        if (have)
        {
            // Decoded once, at the largest size wanted, and shrunk from that
            // for the others.
            const auto* data = reinterpret_cast<const uint8_t*>(file.data());
            Deki2D::Png::Info info;
            std::vector<Fit> fits(styles.size());
            std::vector<bool> fitted(styles.size(), false);
            size_t largest = styles.size();
            if (Deki2D::Png::ReadInfo(data, file.size(), info) == Deki2D::Png::Result::Ok)
            {
                for (size_t i = 0; i < styles.size(); ++i)
                {
                    fitted[i] = FitFor(info.width, info.height, styles[i].style, fits[i]);
                    if (fitted[i] && (largest == styles.size() || fits[i].readWidth > fits[largest].readWidth))
                    {
                        largest = i;
                    }
                }
            }
            Decoded full;
            if (largest < styles.size() &&
                Decode(data, file.size(), fits[largest].readWidth, fits[largest].readHeight, full))
            {
                for (size_t i = 0; i < styles.size(); ++i)
                {
                    if (!fitted[i])
                    {
                        continue;
                    }
                    if (fits[i].readWidth == full.width && fits[i].readHeight == full.height)
                    {
                        sprites[i] = StyledSprite(full, fits[i], styles[i].style, colour.rgb);
                        continue;
                    }
                    Decoded smaller;
                    if (Shrink(full, fits[i].readWidth, fits[i].readHeight, smaller))
                    {
                        sprites[i] = StyledSprite(smaller, fits[i], styles[i].style, colour.rgb);
                    }
                }
            }
        }

        // Kept as last used now; a request dropped while it was fetched is
        // kept too, and let go first when there is too much.
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (size_t i = 0; i < styles.size(); ++i)
        {
            std::erase_if(m_Queue, [&](const Wanted& wanted) { return wanted.key == styles[i].key; });
            Ready& ready = m_Ready[styles[i].key];
            if (ready.sprite)
            {
                // Already here (something may hold it): the new one goes.
                delete sprites[i];
                sprites[i] = nullptr;
                continue;
            }
            ready.sprite = sprites[i];
            ready.kept.lastUsed = m_Frame;
            ready.kept.bytes =
                sprites[i] ? static_cast<size_t>(sprites[i]->width) * static_cast<size_t>(sprites[i]->height) * 3 : 0;
            if (sprites[i])
            {
                m_Colours[image.sha256] = colour;
            }
        }
    }
}

}  // namespace Store
