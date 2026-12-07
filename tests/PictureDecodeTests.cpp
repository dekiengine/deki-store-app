// Reading a store picture at the size it is shown at, with deki-2d's own PNG
// reader: the decoder rounds its size where the store rounds up, so a row can
// be a pixel shorter than asked, and the picture must be read at the size
// the decoder gives, never past its rows.

#include <gtest/gtest.h>

#include "../src/store/PictureCache.h"
#include "../src/store/PictureDecode.h"

#include "PngDecoder.h"

#include <cstdlib>
#include <string>

// Deki::Buffer allocates through the engine, which this test does not have.
namespace Deki::Detail
{
void* BufferAllocate(size_t bytes, Memory::Region, AllocContext)
{
    return std::calloc(1, bytes == 0 ? 1 : bytes);
}
void BufferFree(void* ptr)
{
    std::free(ptr);
}
}  // namespace Deki::Detail

using namespace Store;

namespace
{

uint32_t Crc32(const std::string& data)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char byte : data)
    {
        crc ^= byte;
        for (int k = 0; k < 8; ++k)
        {
            crc = (crc & 1) ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return ~crc;
}

void PutBe32(std::string& out, uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        out += static_cast<char>((v >> shift) & 0xFF);
    }
}

std::string Chunk(const char* type, const std::string& body)
{
    std::string out;
    PutBe32(out, static_cast<uint32_t>(body.size()));
    const std::string typed = std::string(type, 4) + body;
    out += typed;
    PutBe32(out, Crc32(typed));
    return out;
}

// A w x h RGBA PNG, its zlib stream in stored blocks. Red goes from 0 at the
// left edge to 255 at the right, green the same from top to bottom, so a row
// read from the wrong place shows.
std::string MakePng(uint32_t w, uint32_t h)
{
    std::string raw;
    for (uint32_t y = 0; y < h; ++y)
    {
        raw += '\0';  // no filter
        for (uint32_t x = 0; x < w; ++x)
        {
            raw += static_cast<char>(x * 255 / (w - 1));
            raw += static_cast<char>(y * 255 / (h - 1));
            raw += static_cast<char>(7);
            raw += static_cast<char>(255);
        }
    }
    std::string zlib = "\x78\x01";
    for (size_t at = 0; at < raw.size();)
    {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        zlib += static_cast<char>(at + n == raw.size() ? 1 : 0);
        zlib += static_cast<char>(n & 0xFF);
        zlib += static_cast<char>(n >> 8);
        zlib += static_cast<char>(~n & 0xFF);
        zlib += static_cast<char>((~n >> 8) & 0xFF);
        zlib += raw.substr(at, n);
        at += n;
    }
    uint32_t a = 1;
    uint32_t b = 0;
    for (const unsigned char c : raw)
    {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    PutBe32(zlib, (b << 16) | a);

    std::string header;
    PutBe32(header, w);
    PutBe32(header, h);
    header += std::string("\x08\x06\x00\x00\x00", 5);  // 8 bits, RGBA
    return std::string("\x89PNG\r\n\x1a\n", 8) + Chunk("IHDR", header) + Chunk("IDAT", zlib) + Chunk("IEND", "");
}

const uint8_t* Bytes(const std::string& data)
{
    return reinterpret_cast<const uint8_t*>(data.data());
}

}  // namespace

TEST(PictureDecode, APictureTheDecoderReadsNarrowerIsReadAtItsOwnSize)
{
    // A 320 x 240 picture in a 20 x 64 box: the store asks for 86 x 64, the
    // decoder gives 85 x 64.
    const std::string png = MakePng(320, 240);
    PictureStyle style;
    style.width = 20;
    style.height = 64;
    PictureFit fit;
    ASSERT_TRUE(FitFor(320, 240, style, fit));
    EXPECT_EQ(fit.readWidth, 86u);
    EXPECT_EQ(fit.readHeight, 64u);

    DecodedPicture full;
    ASSERT_TRUE(DecodePicture(Bytes(png), png.size(), fit.readWidth, fit.readHeight, full));
    EXPECT_EQ(full.width, 85u);
    EXPECT_EQ(full.height, 64u);
    // Every row whole and in its place: red rises to the right edge, green
    // down the picture.
    for (uint32_t y = 0; y < full.height; ++y)
    {
        const uint8_t* row = full.rgba.Data() + static_cast<size_t>(y) * full.width * 4;
        EXPECT_LT(row[0], 8) << "row " << y;
        EXPECT_GT(row[(full.width - 1) * 4], 247) << "row " << y;
        EXPECT_EQ(row[(full.width - 1) * 4 + 3], 255) << "row " << y;
    }

    // Made to the size the store asked for, a pixel wider.
    DecodedPicture sized;
    ASSERT_TRUE(ResizePicture(full, fit.readWidth, fit.readHeight, sized));
    EXPECT_EQ(sized.width, 86u);
    EXPECT_EQ(sized.height, 64u);
    EXPECT_GT(sized.rgba.Data()[(86 - 1) * 4], 247);
}

TEST(PictureDecode, EveryPictureIsReadAtTheSizeTheDecoderGives)
{
    // Small, as the reader pauses every few rows.
    const uint32_t pictures[][2] = { { 160, 120 }, { 333, 197 }, { 100, 300 } };
    const int boxes[][2] = { { 20, 64 }, { 37, 41 }, { 64, 20 }, { 90, 70 } };
    for (const auto& picture : pictures)
    {
        const std::string png = MakePng(picture[0], picture[1]);
        for (const auto& box : boxes)
        {
            for (const float scale : { 1.0f, 2.0f })
            {
                PictureStyle style;
                style.width = box[0];
                style.height = box[1];
                style.scale = scale;
                PictureFit fit;
                ASSERT_TRUE(FitFor(picture[0], picture[1], style, fit));
                uint32_t width = 0;
                uint32_t height = 0;
                Deki2D::Png::FitSize(picture[0], picture[1], fit.readWidth, fit.readHeight, width, height);
                DecodedPicture full;
                ASSERT_TRUE(DecodePicture(Bytes(png), png.size(), fit.readWidth, fit.readHeight, full))
                    << picture[0] << "x" << picture[1] << " in " << box[0] << "x" << box[1] << " at " << scale;
                EXPECT_EQ(full.width, width);
                EXPECT_EQ(full.height, height);
                DecodedPicture sized;
                ASSERT_TRUE(ResizePicture(full, fit.readWidth, fit.readHeight, sized));
                EXPECT_GE(sized.width, fit.width);
                EXPECT_GE(sized.height, fit.height);
            }
        }
    }
}

TEST(PictureDecode, WhatIsNotAPngIsNotRead)
{
    DecodedPicture out;
    const std::string junk = "not a picture at all";
    EXPECT_FALSE(DecodePicture(Bytes(junk), junk.size(), 10, 10, out));
    std::string cut = MakePng(64, 64);
    cut.resize(cut.size() / 2);
    EXPECT_FALSE(DecodePicture(Bytes(cut), cut.size(), 10, 10, out));
}
