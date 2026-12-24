#include "modules/ReBuild/map_multi_select.hpp"
#include "modules/ReBuild/map_typed_value.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
namespace rsr::map
{
std::vector<std::uint64_t> list_range(std::span<const std::uint64_t> shown, std::uint64_t anchor,
                                      std::uint64_t clicked)
{
    const auto a = std::find(shown.begin(), shown.end(), anchor), b = std::find(shown.begin(), shown.end(), clicked);
    if (a == shown.end() || b == shown.end())
        return {clicked};
    return {std::min(a, b), std::max(a, b) + 1};
}
std::vector<std::uint64_t> line_selection(std::span<const MoveSnapBounds> objects, Vec3 from, Vec3 to)
{
    const std::array<double, 3> p{from.x, from.y, from.z}, q{to.x, to.y, to.z};
    std::vector<std::uint64_t> out;
    for (const auto &o : objects)
    {
        const std::array<double, 3> low{o.minimum.x, o.minimum.y, o.minimum.z},
            high{o.maximum.x, o.maximum.y, o.maximum.z};
        double enter = 0, leave = 1;
        bool hit = true, around = true;
        for (std::size_t i = 0; i < 3 && hit; ++i)
        {
            around &= p[i] > low[i] && p[i] < high[i] && q[i] > low[i] && q[i] < high[i];
            const double d = q[i] - p[i];
            if (d == 0)
            {
                // Along a face is contact, not a crossing: a floor under a row of objects stays out. A flat object has
                // no inside, so there its plane counts.
                hit = low[i] < high[i] ? p[i] > low[i] && p[i] < high[i] : p[i] == low[i];
                continue;
            }
            const double t0 = (low[i] - p[i]) / d, t1 = (high[i] - p[i]) / d;
            enter = std::max(enter, std::min(t0, t1));
            leave = std::min(leave, std::max(t0, t1));
            hit = enter <= leave;
        }
        if (hit && !around)
            out.push_back(o.id);
    }
    return out;
}
void test_map_multi_select()
{
    const auto expect = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(std::string("Editing features: ") + what);
    };
    const auto typed = [](const char *keys) {
        std::string text;
        for (; *keys; ++keys)
            type_number(text, static_cast<unsigned char>(*keys));
        return text;
    };
    expect(typed_number(typed("90")) == 90., "typed 90");
    expect(typed_number(typed("-12.5")) == -12.5, "typed minus and decimals");
    expect(typed_number(typed("1,5")) == 1.5, "typed decimal comma");
    expect(typed_number(typed(".5")) == .5, "typed value starting with the point");
    expect(typed("1-2..3x4") == "12.34", "characters that do not belong in a number");
    for (const char *partial : {"", "-", ".", "-."})
        expect(!typed_number(typed(partial)), "an unfinished number has no value");

    using Ids = std::vector<std::uint64_t>;
    const Ids shown{7, 3, 9, 1, 5};
    expect(list_range(shown, 3, 1) == Ids{3, 9, 1}, "range down a list");
    expect(list_range(shown, 5, 9) == Ids{9, 1, 5}, "range up a list");
    expect(list_range(shown, 3, 3) == Ids{3}, "range of 1 row");
    expect(list_range(shown, 4, 9) == Ids{9}, "range without its start in the list");

    const auto box = [](std::uint64_t id, Vec3 at, double half) {
        return MoveSnapBounds{id, at - Vec3{half, half, half}, at + Vec3{half, half, half}};
    };
    const std::vector<MoveSnapBounds> scene{box(1, {0, 0, 32}, 16),
                                            box(2, {100, 0, 32}, 16),
                                            box(3, {200, 0, 32}, 16),
                                            box(4, {100, 80, 32}, 16),
                                            box(5, {300, 0, 32}, 16),
                                            box(6, {100, 0, 0}, 4096),
                                            {7, {-500, -500, 0}, {500, 500, 32}},
                                            {8, {150, -8, 0}, {150, 8, 64}}};
    expect(line_selection(scene, {0, 0, 32}, {200, 0, 32}) == Ids{1, 2, 3, 8}, "objects along a line");
    expect(line_selection(scene, {200, 0, 32}, {0, 0, 32}) == Ids{1, 2, 3, 8}, "objects along a line, backwards");
    expect(line_selection(scene, {100, 0, 32}, {100, 80, 32}) == Ids{2, 4}, "objects along a line on Y");
}
} // namespace rsr::map
