#include "modules/ReBuild/map_marquee.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace rsr::map
{
void test_map_marquee()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    std::string error;
    std::vector<ObjectId> out{99};
    std::vector<MarqueeCandidate> items{
        {7, 5, 5, 20, 20}, {2, -5, -5, 0, 0}, {9, 11, 11, 12, 12}, {7, 8, 8, 8, 8}, {4, 3, 3, 4, 4}};
    need(select_marquee({0, 0, 10, 10}, items, out, error) && error.empty() && out == std::vector<ObjectId>({2, 4, 7}),
         "Marquee lost intersection, rim contact, deduplication or sorted IDs");
    std::reverse(items.begin(), items.end());
    std::vector<ObjectId> reversed;
    need(select_marquee({10, 10, 0, 0}, items, reversed, error) && reversed == out,
         "Reverse drag or input order changed marquee selection");
    need(select_marquee({8, 8, 8, 8}, items, out, error) && out == std::vector<ObjectId>({7}),
         "Point marquee lost zero-extent candidate");
    need(select_marquee({30, 30, 40, 40}, items, out, error) && out.empty(), "Empty marquee preserved stale selection");
    auto nan = std::numeric_limits<double>::quiet_NaN();
    items.push_back({0, nan, nan, nan, nan, false});
    need(select_marquee({0, 0, 10, 10}, items, out, error) && out.size() == 3, "Invalid projection was not skipped");
    auto reject = [&](MarqueeRect rect, const std::vector<MarqueeCandidate> &candidates, std::size_t budget = 65536) {
        out = {77, 88};
        need(!select_marquee(rect, candidates, out, error, budget) && !error.empty() &&
                 out == std::vector<ObjectId>({77, 88}),
             "Invalid marquee changed output or omitted its explanation");
    };
    reject({nan, 0, 1, 1}, items);
    reject({0, 0, 1, 1}, items, 0);
    reject({0, 0, 1, 1}, items, 1);
    need(select_marquee({0, 0, 1e8, 1}, items, out, error) && error.empty() && out == std::vector<ObjectId>({2}),
         "Large finite marquee coordinates were rejected");
    need(select_marquee({0, 0, 10, 10}, items, out, error, items.size()) && out == std::vector<ObjectId>({2, 4, 7}),
         "Exact caller work budget was rejected");
    reject({0, 0, 1, 1}, {{0, 0, 0, 1, 1}});
    reject({0, 0, 1, 1}, {{max_next_id, 0, 0, 1, 1}});
    reject({0, 0, 1, 1}, {{1, 2, 0, 1, 1}});
    reject({0, 0, 1, 1}, {{1, 0, 0, nan, 1}});
    std::vector<MarqueeCandidate> maximum(65536, {1, 0, 0, 1, 1});
    need(select_marquee({0, 0, 1, 1}, maximum, out, error) && out == std::vector<ObjectId>({1}),
         "Maximum admitted marquee failed");
    maximum.push_back({2, 0, 0, 1, 1});
    reject({0, 0, 1, 1}, maximum, 65536);
    need(select_marquee({0, 0, 1, 1}, maximum, out, error) && out == std::vector<ObjectId>({1, 2}),
         "Unbounded marquee rejected large candidate input");
    need(select_marquee({0, 0, 1, 1}, {}, out, error) && out.empty(), "Empty candidate input retained old selection");
}
}
