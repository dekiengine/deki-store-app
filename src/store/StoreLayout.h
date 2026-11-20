#pragma once

// Where everything in the store goes on a screen of some size. The store is
// laid out in its own pixels: 320 x 240 on a 320 x 240 screen, more of them on
// a larger one, so a larger screen shows more rather than the same things
// larger.

#include "PictureCache.h"

#include <cstdint>

namespace Store
{

constexpr float kMargin = 14.0f;
constexpr float kCardY = 40.0f;   // the top of the picked app's picture
constexpr float kTileGap = 8.0f;  // between the pictures in the row

/// Where everything goes on one screen, in the store's pixels.
struct Layout
{
    float scale = 1;  // screen pixels for each of the store's
    float width = 320;
    float height = 240;

    // The picked app's picture, as a card on the right.
    int cardW = 140;
    int cardH = 105;
    float cardX = 168;
    float infoW = 144;  // the words to the left of it

    // The row of pictures along the foot; the one picked is larger, and
    // their feet line up.
    float tilesW = 292;
    float tilesBottom = 212;
    int tileW = 58;
    int tileH = 44;
    int bigW = 72;
    int bigH = 54;
    int tileSlots = 7;  // what fits on the screen, and one coming in

    float hintY = 222;  // the buttons' names, along the very foot
    float toastY = 218;
    float keysTop = 146;  // the keyboard's panel

    // An app's page: its picture at the top left, what it says under it and
    // its buttons along the foot.
    int pageW = 136;
    int pageH = 102;
    float pageSummaryY = 146;
    float buttonsY = 204;

    Store::PictureStyle cardStyle;
    Store::PictureStyle tileStyle;
    Store::PictureStyle bigTileStyle;
    Store::PictureStyle pageStyle;
};

/// The layout for a screen of `screenW` x `screenH` pixels. Each of the
/// store's pixels is `scale` of the screen's, in halves: 1 on a screen under
/// 400 pixels high, 1.5 on 640 x 480, 2.5 on 1280 x 720. So the store is about
/// 240 to 370 of its pixels high, its text keeps a size that reads well, and
/// a wider or taller screen shows more. Pictures grow with the height; the
/// words take the room left beside them.
Layout LayoutFor(int32_t screenW, int32_t screenH);

}  // namespace Store
