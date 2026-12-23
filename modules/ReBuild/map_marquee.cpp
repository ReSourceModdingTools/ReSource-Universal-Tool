#include "modules/ReBuild/map_marquee.hpp"
#include <algorithm>
#include <cmath>

namespace rsr::map
{
namespace
{
bool admitted(double value)
{
    return std::isfinite(value);
}
}
bool select_marquee(MarqueeRect drag, std::span<const MarqueeCandidate> candidates, std::vector<ObjectId> &out,
                    std::string &error, std::size_t work_budget)
{
    error.clear();
    if (!work_budget || candidates.size() > work_budget)
    {
        error = "Marquee candidate count exceeds the caller work budget.";
        return false;
    }
    if (!admitted(drag.left) || !admitted(drag.top) || !admitted(drag.right) || !admitted(drag.bottom))
    {
        error = "Marquee rectangle must contain finite screen coordinates.";
        return false;
    }
    if (drag.left > drag.right)
        std::swap(drag.left, drag.right);
    if (drag.top > drag.bottom)
        std::swap(drag.top, drag.bottom);
    std::vector<ObjectId> result;
    result.reserve(candidates.size());
    for (const auto &item : candidates)
    {
        if (!item.valid)
            continue;
        if (!item.id || item.id > max_object_id || !admitted(item.left) || !admitted(item.top) ||
            !admitted(item.right) || !admitted(item.bottom) || item.left > item.right || item.top > item.bottom)
        {
            error = "Marquee candidate has an invalid ID or invalid projected bounds.";
            return false;
        }
        if (item.left <= drag.right && item.right >= drag.left && item.top <= drag.bottom && item.bottom >= drag.top)
            result.push_back(item.id);
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    out.swap(result);
    return true;
}
}
