// Who can see whom from where, polygon by polygon, learned by casting rays when it is first asked and kept. Also
// where along a way something comes into view. Engine-free.
#pragma once

#include <unordered_map>
#include <vector>

#include "exposure.hpp"
#include "navigation.hpp"

namespace npci::spatial
{
enum class Sight : std::uint8_t
{
    unknown,
    none,
    some,
    full
};

class VisibilityMap
{
  public:
    // What is known, without a ray.
    Sight known(PolyKey from, PolyKey to) const;
    // Casts the rays of a pair that is not known yet. Both directions are the same rays.
    Sight look(const NavSource& nav, TraceSource& traces, const Body& body, PolyKey from, PolyKey to);
    // For a table made earlier, such as a file's.
    void put(PolyKey from, PolyKey to, Sight sight);
    // Something changed here: pairs whose line comes within the radius are asked again.
    void forget(const NavSource& nav, const Vec3& centre, float radius);
    void clear();
    std::size_t size() const;
    struct Row
    {
        PolyKey a = kNoPolygon, b = kNoPolygon;
        Sight sight = Sight::unknown;
    };
    std::vector<Row> rows() const; // every known pair, sorted
    // How open a polygon is: the share of the known pairs that see it, 0 when nothing is known.
    float openness(PolyKey polygon) const;

  private:
    static std::uint64_t pair(PolyKey a, PolyKey b);
    std::unordered_map<std::uint64_t, Sight> pairs_;
    std::unordered_map<PolyKey, std::pair<std::uint32_t, std::uint32_t>> counts_; // seen, known
};

struct Reveal
{
    float distance = 0; // along the way
    Vec3 where;         // the person
    Vec3 what;          // what comes into view
};
// The first place along a way from which each of the points is seen. Sorted along the way.
std::vector<Reveal> reveals(ExposureTracer& exposure, const std::vector<Vec3>& way, const std::vector<Vec3>& points,
                            const Body& body, const More& more);
} // namespace npci::spatial
