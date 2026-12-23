#pragma once
// Which parts of cutout and see-through materials stop light, read the way the material's own shaders draw it.
#include "formats/light_mask.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace rsr::map
{
// The pyramid of a picture. share: 1 value per texel, 255 stops all light.
LightMask make_light_mask(unsigned width, unsigned height, std::vector<std::uint8_t> share);

class LightMasks
{
  public:
    using Provided = std::pair<const Package *, const Asset *>; // null when no loaded package has it
    using Find = std::function<Provided(std::uint64_t guid, std::string_view type)>;
    LightMasks(std::span<const Package> packages, Find find);
    // Reads each material that was not read before, on all workers. find is called from them.
    void read(std::span<const std::uint64_t> materials, const ParallelOptions &workers);
    // Null for a material that stops all light, and for one that could not be read: then problem says why.
    std::shared_ptr<const LightMask> mask(std::uint64_t material) const;
    std::string problem(std::uint64_t material) const;

  private:
    struct Entry
    {
        std::shared_ptr<const LightMask> mask;
        std::string problem;
    };
    std::span<const Package> packages;
    Find find;
    std::map<std::uint64_t, Entry> entries;
    std::shared_ptr<const LightMask> read(std::uint64_t material) const;
};
}
