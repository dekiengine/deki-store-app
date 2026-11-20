// The store's layout on screens of different sizes: the same as it was made
// on a 320 x 240 screen, and on larger ones more room, with everything still
// on the screen and nothing over anything else.

#include <gtest/gtest.h>

#include "../src/store/StoreLayout.h"

using namespace Store;

TEST(StoreLayout, A320x240ScreenKeepsItsLayout)
{
    const Layout l = LayoutFor(320, 240);
    EXPECT_EQ(l.scale, 1.0f);
    EXPECT_EQ(l.width, 320.0f);
    EXPECT_EQ(l.height, 240.0f);
    EXPECT_EQ(l.cardW, 140);
    EXPECT_EQ(l.cardH, 105);
    EXPECT_EQ(l.cardX, 168.0f);
    EXPECT_EQ(l.infoW, 144.0f);
    EXPECT_EQ(l.tileW, 58);
    EXPECT_EQ(l.tileH, 44);
    EXPECT_EQ(l.bigW, 72);
    EXPECT_EQ(l.bigH, 54);
    EXPECT_EQ(l.tilesBottom, 212.0f);
    EXPECT_EQ(l.tileSlots, 7);
    EXPECT_EQ(l.hintY, 222.0f);
    EXPECT_EQ(l.toastY, 218.0f);
    EXPECT_EQ(l.keysTop, 146.0f);
    EXPECT_EQ(l.pageW, 136);
    EXPECT_EQ(l.pageH, 102);
    EXPECT_EQ(l.pageSummaryY, 146.0f);
    EXPECT_EQ(l.buttonsY, 204.0f);
    EXPECT_EQ(l.cardStyle.scale, 1.0f);
}

TEST(StoreLayout, ALargerScreenShowsMore)
{
    struct Screen
    {
        int32_t w;
        int32_t h;
        float scale;
    };
    for (const Screen screen : { Screen{ 640, 480, 1.5f }, Screen{ 1280, 720, 2.5f }, Screen{ 1920, 1080, 3.5f },
                                 Screen{ 480, 320, 1.0f }, Screen{ 720, 720, 2.5f } })
    {
        const Layout l = LayoutFor(screen.w, screen.h);
        SCOPED_TRACE(std::to_string(screen.w) + "x" + std::to_string(screen.h));
        EXPECT_EQ(l.scale, screen.scale);
        EXPECT_FLOAT_EQ(l.width * l.scale, static_cast<float>(screen.w));
        EXPECT_FLOAT_EQ(l.height * l.scale, static_cast<float>(screen.h));
        EXPECT_GE(l.height, 240.0f);
        EXPECT_LE(l.height, 400.0f);

        // At least the room of a 320 x 240 screen for the words and pictures.
        EXPECT_GE(l.infoW, 144.0f);
        EXPECT_GE(l.cardW, 100);
        EXPECT_GE(l.tileW, 58);
        EXPECT_NEAR(l.cardW * 3.0f / 4.0f, static_cast<float>(l.cardH), 1.0f);

        // On the screen, top to bottom: the card, the row, the hints.
        EXPECT_LE(l.cardX + l.cardW, l.width - kMargin + 2);
        EXPECT_LE(kCardY + l.cardH, l.tilesBottom - l.bigH - 8);
        EXPECT_LT(l.tilesBottom, l.hintY);
        EXPECT_LE(l.hintY + 12, l.height);
        // The row has a tile for every place it can show one, and one coming in.
        EXPECT_GE(l.tileSlots * (l.tileW + kTileGap), l.tilesW + l.tileW + kTileGap);

        // An app's page: the picture, its words, then its buttons.
        EXPECT_LT(34 + l.pageH, l.pageSummaryY);
        EXPECT_LT(l.pageSummaryY + 20, l.buttonsY);
        EXPECT_LE(l.buttonsY + 26, l.height);

        // Pictures are read at the screen's pixels.
        EXPECT_EQ(l.cardStyle.scale, l.scale);
        EXPECT_EQ(l.pageStyle.width, l.pageW);
    }
}

TEST(StoreLayout, NoScreenYetIs320x240)
{
    const Layout l = LayoutFor(0, 0);
    EXPECT_EQ(l.width, 320.0f);
    EXPECT_EQ(l.height, 240.0f);
}
