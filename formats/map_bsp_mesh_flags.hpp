#pragma once
// Apex BSP mesh shader-category bits from formats/profiles/formats/rbsp47.json ("mesh_flags").
// A mesh row's flags (mesh +24) select its shader family; sky meshes are the sky category.
#include "foundation/rb_profile.hpp"
#include <cstdint>
#include <stdexcept>
#include <string>
namespace rsr::map
{
struct BspMeshFlags
{
    std::uint32_t shader_mask{}, sky{}, ordinary{};
    bool is_sky(std::uint32_t flags) const { return (flags & shader_mask) == sky; }
};
inline const BspMeshFlags &bsp_mesh_flags()
{
    static const BspMeshFlags flags = [] {
        namespace P = rb_profile;
        const auto *m = P::member(rb_profile_json("formats/rbsp47.json"), "mesh_flags");
        auto value = [&](const char *key) {
            const auto *v = P::member(m, key);
            const auto n = v ? P::number(*v) : 0;
            if (!n)
                throw std::runtime_error(std::string("rBSP format profile lacks mesh_flags.") + key);
            return static_cast<std::uint32_t>(n);
        };
        BspMeshFlags f;
        f.shader_mask = value("shader_mask");
        f.sky = value("sky");
        f.ordinary = value("ordinary");
        return f;
    }();
    return flags;
}
}
