#pragma once
// The colour surfaces send light back in, read from the textures and constants their own shader draws with.
#include "formats/map_compile.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace rsr
{
struct ModelPreview;
}
namespace rsr::map
{
class LightMasks;
class SurfaceColors
{
  public:
    using Provided = std::pair<const Package *, const Asset *>; // null when no loaded package has it
    using Find = std::function<Provided(std::uint64_t guid, std::string_view type)>;
    SurfaceColors(std::span<const Package> packages, Find find);
    ~SurfaceColors();
    // Reads each material that was not read before, on all workers. find is called from them. The textures of all of
    // them are decoded together on the GPU, on the calling thread.
    void read(std::span<const std::uint64_t> materials, const ParallelOptions &workers);
    // Mean over the whole texture. Empty when it could not be read; problem says why.
    std::optional<CompileSurfaceColor> color(std::uint64_t material) const;
    std::string problem(std::uint64_t material) const;
    // The shape and colours of a model as light meets them, and what lets light through. Its materials must have been
    // read by both.
    CompileModelSurface surface(const ModelPreview &model, const LightMasks &masks) const;

  private:
    struct Entry;
    struct Job;
    struct Decoder;
    std::span<const Package> packages;
    Find find;
    std::map<std::uint64_t, std::unique_ptr<Entry>> entries;
    std::unique_ptr<Decoder> decoder; // 1 GPU decoder for the textures of every read
    void prepare(Job &job) const;     // what the material draws with, and the planes of its textures
    void finish(Job &job) const;      // its colour, from the decoded planes
};
}
