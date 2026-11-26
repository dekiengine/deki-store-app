#pragma once

// The apps' pictures, fetched and read on a thread of their own, only when
// the screen asks for them. Each is checked against the size and SHA-256 the
// signed catalog gives it before it is read, so a host cannot send another
// picture, and read at the size it is shown at. What is on the screen is
// fetched first, requests the screen has moved past are dropped, and the
// pictures kept are held to a budget (PicturePlan.h).

#include "../catalog/StoreCatalog.h"
#include "PicturePlan.h"
#include "StoreNet.h"

#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Deki2D
{
class Sprite;
}

namespace Store
{

/// How a picture is shown: the box it fills (cut to it, keeping its shape)
/// and the radius of its corners, in layout pixels, and how many screen
/// pixels show each of them. It is read at the screen's pixels, so a 2x
/// screen gets a picture twice as sharp, not one scaled up.
struct PictureStyle
{
    int width = 0;
    int height = 0;
    int radius = 0;
    float scale = 1;
};

class PictureCache
{
public:
    /// Keeps up to `keepBytes` of pictures (more while the screen shows them).
    PictureCache(IStoreNet& net, std::string host, size_t keepBytes = kKeepBytes);
    ~PictureCache();

    PictureCache(const PictureCache&) = delete;
    PictureCache& operator=(const PictureCache&) = delete;

    /// About 15 cards and their tiles at 640 x 480.
    static constexpr size_t kKeepBytes = 4 * 1024 * 1024;

    /// The files as downloaded, kept so a picture wanted in another size is
    /// read again instead of downloaded again. Much smaller than the pictures
    /// read from them.
    static constexpr size_t kKeepFileBytes = 1024 * 1024;

    /// Starts a frame. A picture is asked for with Get each frame it is
    /// wanted; requests not asked for since the frame before are dropped.
    void BeginFrame();

    /// `image` in `style`, or nullptr while it is on its way (or could not be
    /// had). Asks for it, as much as `need` says, while it is not here.
    Deki2D::Sprite* Get(const DekiStore::CatalogImage& image, const PictureStyle& style,
                        PictureNeed need = PictureNeed::Shown);

    /// Ends a frame: `shown` are the pictures anything still holds, which are
    /// kept; of the rest, the least lately used are let go (deleted) until
    /// the budget is met. A sprite let go must not be held anywhere.
    void EndFrame(const std::vector<const Deki2D::Sprite*>& shown);

    /// The picture's average colour, once it has been read in any style.
    bool Colour(const DekiStore::CatalogImage& image, uint8_t rgb[3]);

    /// Pictures are being downloaded or made.
    bool Busy();

private:
    struct Wanted
    {
        std::string key;
        DekiStore::CatalogImage image;
        PictureStyle style;
        PictureRequest request;
    };

    struct Ready
    {
        Deki2D::Sprite* sprite = nullptr;  // nullptr: tried and failed
        KeptPicture kept;
    };

    struct File
    {
        std::string bytes;  // checked against the catalog's SHA-256
        KeptPicture kept;
    };

    struct Colour3
    {
        uint8_t rgb[3] = {};
    };

    void Run();
    void KeepFile(const std::string& sha256, const std::string& bytes);

    IStoreNet& m_Net;
    std::string m_Host;
    std::thread m_Thread;
    std::mutex m_Mutex;
    std::condition_variable m_Wake;
    bool m_Stop = false;
    size_t m_KeepBytes;
    uint64_t m_Frame = 1;
    std::vector<Wanted> m_Queue;
    std::map<std::string, Ready> m_Ready;
    std::map<std::string, File> m_Files;       // by the picture's SHA-256
    std::map<std::string, Colour3> m_Colours;  // by the picture's SHA-256
};

}  // namespace Store
