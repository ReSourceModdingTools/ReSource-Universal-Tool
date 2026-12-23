#pragma once
// BSP header extent (magic..lump table end) from a format profile's "header" block.
#include "foundation/rb_profile.hpp"
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace rsr::map
{
inline std::size_t bsp_header_bytes(const char *profile)
{
    namespace P = rb_profile;
    const auto *h = P::member(rb_profile_json(profile), "header");
    auto value = [&](const char *key) {
        const auto *v = P::member(h, key);
        const auto n = v ? P::number(*v) : 0;
        if (!n)
            throw std::runtime_error(std::string(profile) + " lacks header." + key);
        return static_cast<std::size_t>(n);
    };
    return value("lump_table_offset") + value("lump_entry_size") * value("lump_count");
}
// TF|2 vertex lumps (bsp37.json "lumps.vertex_lumps"): vertex type -> lump id and record stride.
struct Bsp37VertexLump
{
    unsigned type{}, id{};
    std::size_t stride{};
};
struct Bsp37VertexLumps
{
    std::vector<Bsp37VertexLump> lumps;
    std::uint32_t type_mask{};
    unsigned type_shift{};
    const Bsp37VertexLump *for_type(unsigned type) const
    {
        for (const auto &l : lumps)
            if (l.type == type)
                return &l;
        return nullptr;
    }
    const Bsp37VertexLump *for_flags(std::uint32_t flags) const { return for_type((flags & type_mask) >> type_shift); }
};
inline const Bsp37VertexLumps &bsp37_vertex_lumps()
{
    static const Bsp37VertexLumps table = [] {
        namespace P = rb_profile;
        Bsp37VertexLumps out;
        const auto *v = P::member(P::member(rb_profile_json("formats/bsp37.json"), "lumps"), "vertex_lumps");
        if (!v || !v->IsObject())
            throw std::runtime_error("formats/bsp37.json lacks vertex_lumps");
        for (auto it = v->MemberBegin(); it != v->MemberEnd(); ++it)
        {
            if (!it->value.IsObject())
                continue;
            const auto *type = P::member(&it->value, "type");
            const auto *id = P::member(&it->value, "id");
            const auto *stride = P::member(&it->value, "stride");
            if (type && id && stride)
                out.lumps.push_back({static_cast<unsigned>(P::number(*type)), static_cast<unsigned>(P::number(*id)),
                                     static_cast<std::size_t>(P::number(*stride))});
        }
        const auto *mask = P::member(v, "type_mask");
        const auto *shift = P::member(v, "type_shift");
        if (out.lumps.empty() || !mask || !shift)
            throw std::runtime_error("formats/bsp37.json vertex_lumps is incomplete");
        out.type_mask = static_cast<std::uint32_t>(P::number(*mask));
        out.type_shift = static_cast<unsigned>(P::number(*shift));
        return out;
    }();
    return table;
}
inline std::size_t bsp37_vertex_stride(unsigned lump)
{
    for (const auto &l : bsp37_vertex_lumps().lumps)
        if (l.id == lump)
            return l.stride;
    return 0;
}
inline std::size_t bsp37_header_bytes()
{
    static const std::size_t n = bsp_header_bytes("formats/bsp37.json");
    return n;
}
inline std::size_t bsp47_header_bytes()
{
    static const std::size_t n = bsp_header_bytes("formats/rbsp47.json");
    return n;
}
}
