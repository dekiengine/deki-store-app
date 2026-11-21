#pragma once

// What the picture cache fetches next and which pictures it lets go, kept
// apart from the fetching and reading so it can be tested on its own.
//
// Pictures are asked for each frame they are wanted, so a request or a
// picture not asked for lately is one the screen has moved past.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Store
{

/// How much a picture is wanted: the card of the app picked and an app's
/// page first, then the tiles on the screen, then the tiles just past its
/// edges, fetched ahead so they are there when the row moves.
enum class PictureNeed : uint8_t
{
    Now = 0,
    Shown = 1,
    Ahead = 2,
};

/// A picture asked for and not fetched yet.
struct PictureRequest
{
    uint64_t firstAsked = 0;  // the frame it was first asked for
    uint64_t lastAsked = 0;   // the last frame it was asked for
    PictureNeed need = PictureNeed::Shown;
};

/// A picture fetched and kept.
struct KeptPicture
{
    uint64_t lastUsed = 0;  // the last frame it was asked for or shown
    size_t bytes = 0;
};

/// A request is stale once it has not been asked for this frame or the one
/// before: its tile has left the screen, or the page has closed.
bool IsStale(const PictureRequest& request, uint64_t frame);

/// The request to fetch next, or `requests.size()` when there is none: the
/// one wanted most, and of those the newest, so a picture scrolled to is
/// fetched before ones the row went past.
size_t NextRequest(const std::vector<PictureRequest>& requests);

/// The pictures to let go so the rest fit in `budget` bytes, least lately
/// used first. One used this frame is never let go, even over the budget:
/// something on the screen shows it.
std::vector<size_t> PicturesToLetGo(const std::vector<KeptPicture>& kept, uint64_t frame, size_t budget);

}  // namespace Store
