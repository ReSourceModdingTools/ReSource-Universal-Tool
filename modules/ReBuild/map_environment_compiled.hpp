#pragma once
#include "foundation/map_apex_worldlights.hpp"
#include "formats/map_environment_lights.hpp"
#include <map>

namespace rsr::map::environment_lights
{
// A compiled radius can differ from the zero of the underlying polynomial.
// Index once per geometry build. Never borrow another light's coefficients
// by proximity, or override a changed half-distance or radius.
class CompiledFalloff
{
    using Key = std::array<float, 5>;
    std::map<Key, std::size_t> index;
    worldlights::Bytes bytes;

  public:
    explicit CompiledFalloff(worldlights::Bytes data) : bytes(data)
    {
        if (!worldlights::valid(bytes))
            return;
        for (std::size_t i = 0; i < bytes.size() / sizeof(worldlights::Record); ++i)
        {
            const auto r = worldlights::read(bytes, i);
            if (!(r.flags & 32) || (r.type != 1 && r.type != 2) || !(r.radius > 0))
                continue;
            Key key{r.position[0], r.position[1], r.position[2], r.radius, float(r.type)};
            if (!std::all_of(key.begin(), key.end(), [](float v) { return std::isfinite(v); }))
                continue;
            auto [it, unique] = index.emplace(key, i);
            if (!unique)
                it->second = bytes.size();
        }
    }

    void apply(const Entity &e, Light &light) const
    {
        if (index.empty() || light.shape[2] >= 0 || e.property("spawnclass") != "reLight")
            return;
        const auto p = light.position;
        const auto it =
            index.find(Key{float(p.x), float(p.y), float(p.z), -light.shape[2], light.shape[0] > 0 ? 2.f : 1.f});
        if (it == index.end() || it->second >= bytes.size())
            return;
        const auto r = worldlights::read(bytes, it->second);
        double fraction{};
        if (!parse(e.property("_half_bright_fraction"), {&fraction}) || !(fraction > 0 && fraction < 1))
            return;
        const double q = (.5 - fraction) / (fraction * (1 - fraction));
        if (std::abs(q - light.shape[3]) > 1e-5 || !(r.linear < 0) || r.constant != 1)
            return;
        // Verify both L*d = -1-q and Q*d*d = q for the same positive d.
        const double d = (-1 - q) / r.linear;
        if (!(d > 0 && std::abs(r.quadratic * d * d - q) < 1e-5))
            return;
        const auto h = worldlights::convert(r, 0.f);
        if (std::isfinite(h.quadratic) && std::abs(h.quadratic) <= 1.f)
            light.shape[3] = h.quadratic;
    }
};
}
