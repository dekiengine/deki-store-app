#include "PictureDecode.h"

#include "PictureCache.h"
#include "PngDecoder.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace Store
{

bool FitFor(uint32_t pictureWidth, uint32_t pictureHeight, const PictureStyle& style, PictureFit& fit)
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

bool DecodePicture(const uint8_t* data, size_t size, uint32_t width, uint32_t height, DecodedPicture& out)
{
    // Allocated at the size the decoder reads at, not the size asked: it
    // rounds where FitFor rounds up, so its rows can be a pixel shorter (a
    // 320 x 240 picture asked for at 86 x 64 comes as 85 x 64).
    Deki2D::Png::Info info;
    if (Deki2D::Png::ReadInfo(data, size, info) != Deki2D::Png::Result::Ok)
    {
        return false;
    }
    uint32_t readWidth = 0;
    uint32_t readHeight = 0;
    Deki2D::Png::FitSize(info.width, info.height, width, height, readWidth, readHeight);
    if (!out.rgba.Allocate(static_cast<size_t>(readWidth) * readHeight * 4, Deki::Memory::External))
    {
        return false;
    }
    uint8_t* pixels = out.rgba.Data();
    uint32_t gotWidth = 0;
    uint32_t gotHeight = 0;
    bool rowsFit = true;
    const Deki2D::Png::Result result = Deki2D::Png::Decode(
        data, size, width, height,
        [&](uint32_t y, const uint8_t* rgba, uint32_t rowWidth)
        {
            // Each row as long as the decoder says it is, and only one that
            // fits.
            if (y < readHeight && rowWidth == readWidth)
            {
                std::copy(rgba, rgba + static_cast<size_t>(rowWidth) * 4,
                          pixels + static_cast<size_t>(y) * readWidth * 4);
            }
            else
            {
                rowsFit = false;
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
    out.width = readWidth;
    out.height = readHeight;
    return result == Deki2D::Png::Result::Ok && rowsFit && gotWidth == readWidth && gotHeight == readHeight;
}

bool ResizePicture(const DecodedPicture& from, uint32_t width, uint32_t height, DecodedPicture& out)
{
    if (from.width == 0 || from.height == 0 || width == 0 || height == 0 ||
        !out.rgba.Allocate(static_cast<size_t>(width) * height * 4, Deki::Memory::External))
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

}  // namespace Store
