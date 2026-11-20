#pragma once

// The apps' pictures, fetched and read on a thread of their own and kept for
// as long as the store runs. Each is checked against the size and SHA-256 the
// signed catalog gives it before it is read, so a host cannot send another
// picture, and read at the size it is shown at.

#include "../catalog/StoreCatalog.h"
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
    PictureCache(IStoreNet& net, std::string host);
    ~PictureCache();

    PictureCache(const PictureCache&) = delete;
    PictureCache& operator=(const PictureCache&) = delete;

    /// `image` in `style`, or nullptr while it is on its way (or could not be
    /// had). Asks for it the first time.
    Deki2D::Sprite* Get(const DekiStore::CatalogImage& image, const PictureStyle& style);

    /// The picture's average colour, once it has been read in any style.
    bool Colour(const DekiStore::CatalogImage& image, uint8_t rgb[3]);

private:
    struct Wanted
    {
        std::string key;
        DekiStore::CatalogImage image;
        PictureStyle style;
    };

    struct Colour3
    {
        uint8_t rgb[3] = {};
    };

    void Run();

    IStoreNet& m_Net;
    std::string m_Host;
    std::thread m_Thread;
    std::mutex m_Mutex;
    std::condition_variable m_Wake;
    bool m_Stop = false;
    std::vector<Wanted> m_Queue;
    std::map<std::string, Deki2D::Sprite*> m_Ready;  // nullptr: tried and failed
    std::map<std::string, Colour3> m_Colours;        // by the picture's SHA-256
};

}  // namespace Store
