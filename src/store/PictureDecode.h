#pragma once

// Reading a picture at the size it is shown at (PictureCache): the size it is
// read at, the read itself, and the shrinking for a smaller style. Apart from
// the cache, so it can be tried without the engine.

#include <deki/providers/Buffer.h>

#include <cstddef>
#include <cstdint>

namespace Store
{

struct PictureStyle;

/// How a w x h picture becomes a sprite in a style: shrunk to `read` so it
/// covers the box at the screen's pixels, then the middle `width` x `height`
/// of that kept. `density` is the screen pixels each of its pixels is drawn
/// at, per layout pixel: the screen's scale for a picture big enough, less
/// (down to 1) for a smaller one, which keeps its own size and is not enlarged.
struct PictureFit
{
    uint32_t readWidth = 0;
    uint32_t readHeight = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    double density = 1.0;
};

bool FitFor(uint32_t pictureWidth, uint32_t pictureHeight, const PictureStyle& style, PictureFit& fit);

/// A picture read as RGBA, `width` x `height`.
struct DecodedPicture
{
    Deki::Buffer<uint8_t> rgba;
    uint32_t width = 0;
    uint32_t height = 0;
};

/// The PNG read once, to fit in `width` x `height`, as RGBA. The decoder
/// rounds its own size, so `out` can be a pixel narrower or shorter than
/// asked: `out.width` and `out.height` say what it is.
bool DecodePicture(const uint8_t* data, size_t size, uint32_t width, uint32_t height, DecodedPicture& out);

/// `from` made `width` x `height`: each pixel the average of the ones it
/// covers. Smaller than `from`, or a pixel larger where the decoder rounded
/// down.
bool ResizePicture(const DecodedPicture& from, uint32_t width, uint32_t height, DecodedPicture& out);

}  // namespace Store
