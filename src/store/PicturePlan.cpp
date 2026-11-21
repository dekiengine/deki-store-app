#include "PicturePlan.h"

#include <algorithm>
#include <numeric>

namespace Store
{

bool IsStale(const PictureRequest& request, uint64_t frame)
{
    return request.lastAsked + 1 < frame;
}

size_t NextRequest(const std::vector<PictureRequest>& requests)
{
    size_t best = requests.size();
    for (size_t i = 0; i < requests.size(); ++i)
    {
        if (best == requests.size())
        {
            best = i;
            continue;
        }
        const PictureRequest& a = requests[i];
        const PictureRequest& b = requests[best];
        if (a.need != b.need ? a.need < b.need : a.firstAsked > b.firstAsked)
        {
            best = i;
        }
    }
    return best;
}

std::vector<size_t> PicturesToLetGo(const std::vector<KeptPicture>& kept, uint64_t frame, size_t budget)
{
    size_t total = 0;
    for (const KeptPicture& picture : kept)
    {
        total += picture.bytes;
    }
    std::vector<size_t> order(kept.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return kept[a].lastUsed < kept[b].lastUsed; });

    std::vector<size_t> letGo;
    for (const size_t i : order)
    {
        if (total <= budget || kept[i].lastUsed >= frame)
        {
            break;
        }
        letGo.push_back(i);
        total -= kept[i].bytes;
    }
    return letGo;
}

}  // namespace Store
