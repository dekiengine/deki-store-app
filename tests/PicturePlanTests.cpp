// Which picture the store fetches next and which it lets go: what is on the
// screen first and the newest of it, requests the screen has moved past
// dropped, and kept pictures held to a budget, never one on the screen.

#include <gtest/gtest.h>

#include "../src/store/PicturePlan.h"

using namespace Store;

TEST(PicturePlan, ARequestIsStaleOnceNotAskedForAFrame)
{
    PictureRequest request;
    request.lastAsked = 10;
    EXPECT_FALSE(IsStale(request, 10));
    EXPECT_FALSE(IsStale(request, 11));  // asked last frame: still on the screen
    EXPECT_TRUE(IsStale(request, 12));
}

TEST(PicturePlan, WhatIsWantedMostComesFirst)
{
    std::vector<PictureRequest> requests(3);
    requests[0] = { 1, 5, PictureNeed::Ahead };
    requests[1] = { 2, 5, PictureNeed::Shown };
    requests[2] = { 3, 5, PictureNeed::Now };
    EXPECT_EQ(NextRequest(requests), 2u);
    requests.pop_back();
    EXPECT_EQ(NextRequest(requests), 1u);
    EXPECT_EQ(NextRequest({}), 0u);  // none
}

TEST(PicturePlan, TheNewestTileComesBeforeOnesScrolledPast)
{
    // A fast scroll asks for tile after tile; the one stopped on was asked
    // for last and is fetched first.
    std::vector<PictureRequest> requests;
    for (uint64_t frame = 1; frame <= 5; ++frame)
    {
        requests.push_back({ frame, 5, PictureNeed::Shown });
    }
    EXPECT_EQ(NextRequest(requests), 4u);
}

TEST(PicturePlan, KeptPicturesFitTheBudgetLeastLatelyUsedFirst)
{
    std::vector<KeptPicture> kept = { { 3, 100 }, { 1, 100 }, { 9, 100 }, { 2, 100 } };
    const std::vector<size_t> letGo = PicturesToLetGo(kept, 10, 200);
    ASSERT_EQ(letGo.size(), 2u);
    EXPECT_EQ(letGo[0], 1u);                              // used at frame 1
    EXPECT_EQ(letGo[1], 3u);                              // then frame 2
    EXPECT_TRUE(PicturesToLetGo(kept, 10, 400).empty());  // all fit
}

TEST(PicturePlan, APictureOnTheScreenIsNeverLetGo)
{
    // Over the budget with everything shown this frame: all kept.
    std::vector<KeptPicture> kept = { { 7, 300 }, { 7, 300 } };
    EXPECT_TRUE(PicturesToLetGo(kept, 7, 100).empty());
    // One shown before: only that one goes, though the rest is still over.
    kept.push_back({ 6, 300 });
    const std::vector<size_t> letGo = PicturesToLetGo(kept, 7, 100);
    ASSERT_EQ(letGo.size(), 1u);
    EXPECT_EQ(letGo[0], 2u);
}
