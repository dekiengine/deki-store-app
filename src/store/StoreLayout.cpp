#include "StoreLayout.h"

#include <algorithm>
#include <cmath>

namespace Store
{

// Halves, so text and pictures drawn at the screen's pixels stay sharp.
namespace
{

float RoundToHalf(float value)
{
    return std::round(value * 2.0f) / 2.0f;
}

}  // namespace

Layout LayoutFor(int32_t screenW, int32_t screenH)
{
    Layout l;
    if (screenW <= 0 || screenH <= 0)
    {
        screenW = 320;
        screenH = 240;
    }
    l.scale = std::max(1.0f, RoundToHalf(static_cast<float>(screenH) / 320.0f));
    l.width = static_cast<float>(screenW) / l.scale;
    l.height = static_cast<float>(screenH) / l.scale;

    const float grow = std::max(1.0f, l.height / 240.0f);
    l.tileW = static_cast<int>(std::lround(58 * grow));
    l.tileH = static_cast<int>(std::lround(44 * grow));
    l.bigW = static_cast<int>(std::lround(72 * grow));
    l.bigH = static_cast<int>(std::lround(54 * grow));
    l.tilesW = l.width - 2 * kMargin;
    l.tilesBottom = l.height - 28;
    l.tileSlots = static_cast<int>(std::ceil(l.tilesW / (l.tileW + kTileGap))) + 2;

    // The card fills the room above the row, and takes at most half the
    // width, leaving the words beside it at least the room they have on a
    // 320 x 240 screen.
    const float widest = std::min(l.width / 2, l.width - 2 * kMargin - 10 + 2 - 144);
    l.cardH = static_cast<int>(l.tilesBottom - l.bigH - 13 - kCardY);
    l.cardW = static_cast<int>(std::lround(l.cardH * 4.0f / 3.0f));
    if (l.cardW > widest)
    {
        l.cardW = static_cast<int>(widest);
        l.cardH = static_cast<int>(std::lround(l.cardW * 3.0f / 4.0f));
    }
    l.cardX = l.width - kMargin + 2 - l.cardW;
    l.infoW = l.cardX - 10 - kMargin;

    l.hintY = l.height - 18;
    l.toastY = l.height - 22;
    l.keysTop = l.height - 94;

    l.pageW = static_cast<int>(std::min(std::lround(136 * grow), std::lround(l.width * 0.45f)));
    l.pageH = static_cast<int>(std::lround(l.pageW * 3.0f / 4.0f));
    l.pageSummaryY = 34 + l.pageH + 10;
    l.buttonsY = l.height - 36;

    l.cardStyle = { l.cardW, l.cardH, 12, l.scale };
    l.tileStyle = { l.tileW, l.tileH, 9, l.scale };
    l.bigTileStyle = { l.bigW, l.bigH, 10, l.scale };
    l.pageStyle = { l.pageW, l.pageH, 12, l.scale };
    return l;
}

}  // namespace Store
