#pragma once

// The apps' pictures, fetched and read on a thread of their own and kept for
// as long as the store runs. Each is checked against the size and SHA-256 the
// signed catalog gives it before it is read, so a host cannot send another
// picture, and read at the size it is shown at.

#include "../catalog/StoreCatalog.h"
#include "StoreNet.h"

#include <atomic>
#include <condition_variable>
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

class PictureCache
{
public:
    PictureCache(IStoreNet& net, std::string host);
    ~PictureCache();

    PictureCache(const PictureCache&) = delete;
    PictureCache& operator=(const PictureCache&) = delete;

    /// `image` at most `width` x `height`, or nullptr while it is on its way
    /// (or could not be had). Asks for it the first time.
    Deki2D::Sprite* Get(const DekiStore::CatalogImage& image, int width, int height);

private:
    struct Wanted
    {
        std::string key;
        DekiStore::CatalogImage image;
        int width = 0;
        int height = 0;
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
};

}  // namespace Store
