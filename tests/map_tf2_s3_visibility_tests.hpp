#pragma once
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"

namespace rsr::map::bsp::tf2_visibility
{
inline void test_conversion()
{
    Buffer source(2064);
    put(source, 0, 0x50534272);
    put(source, 4, 37);
    put(source, 12, 127);
    auto add = [&](U id, U size) {
        const auto start = source.size();
        put(source, 16 + id * 16, U(start));
        put(source, 20 + id * 16, size);
        source.resize(start + size);
        return start;
    };
    const auto plane = add(1, 16);
    put(source, plane, std::bit_cast<U>(1.f));
    const auto split = add(0x6a, 24);
    put(source, split + 4, 1);
    put(source, split + 8, UINT32_MAX);
    put(source, split + 16, UINT32_MAX);
    put(source, split + 20, 1);
    const auto cells = add(0x6b, 16);
    put(source, cells + 4, 0xffff0001);
    put(source, cells + 12, 0xffff0001);
    add(0x75, 36);
    const auto indices = add(0x76, 6);
    source[indices + 2] = 1;
    source[indices + 4] = 2;
    const auto nodes = add(0x77, 96);
    // Root 0 owns child 2. Root 1 owns slot 0, child 2 owns slot 1.
    source[nodes + 12] = 1;
    source[nodes + 28] = 2;
    source[nodes + 32 + 13] = source[nodes + 64 + 13] = 1;
    source[nodes + 64 + 30] = 1;
    const auto ids = add(0x78, 4);
    source[ids] = 64;
    const auto boxes = add(0x79, 64);
    put(source, boxes + 16, std::bit_cast<U>(2.f));
    put(source, nodes + 32 + 16, std::bit_cast<U>(2.f));
    const auto level = add(0x7b, 28);
    put(source, level + 8, 1);
    put(source, level + 12, 1);

    Container target;
    auto &l = target.lumps;
    l[1].bytes.resize(16);
    l[3].bytes.resize(12);
    put(l[3].bytes, 0, std::bit_cast<U>(9.f));
    l[0x47].bytes.resize(20);
    l[0x4f].bytes.resize(6);
    l[0x50].bytes.resize(28);
    put(l[0x50].bytes, 4, 1);
    put(l[0x50].bytes, 24, 0x400);
    l[0x52].bytes.resize(12);
    l[0x7b].bytes.resize(36);
    put(l[0x7b].bytes, 8, 1);
    put(l[0x7b].bytes, 12, 64);
    put(l[0x7b].bytes, 16, 2);
    // 2 props without a listed model and fade distance: nothing may fade their nodes out.
    StaticPropDictionary dictionary;
    dictionary.models = {"mdl/fixture/visibility_prop.rmdl"};
    dictionary.instances.resize(2);
    std::string why;
    for (auto &prop : dictionary.instances)
        prop.model = dictionary.models[0];
    if (!encode_static_prop_dictionary(dictionary, l[0x23].bytes, why,
                                       StaticPropFormatPolicy::source_render_subdivisions))
        throw std::runtime_error("Visibility prop fixture: " + why);
    // Level info +32 counts the leading model rows that hold meshes or collision.
    l[0x0e].bytes.resize(3 * 64);
    put(l[0x0e].bytes, 28, 1);
    put(l[0x0e].bytes, 64 + 28, 1);
    const Ordinals meshes{{0, 0}}, props{{0, 1}};
    const auto counts = convert(source, target, meshes, props);
    check(counts.meshes == 1 && counts.props == 1 && !counts.deferred_water && word(l[0x6a].bytes, 0) == 1 &&
              word(l[0x7b].bytes, 32) == 2 && coordinate(l[0x51].bytes, 0) == 9.f && half(l[0x76].bytes, 4) == 2,
          "Visibility plane, bounds or occluder transfer failed");
    check(word(l[0x77].bytes, 12) == 0x40000201 && word(l[0x77].bytes, 60) == 0x40000101 &&
              word(l[0x25].bytes, 0) == 1 && half(l[0x27].bytes, 4) == 65535 && word(l[0x78].bytes, 0) == 0 &&
              word(l[0x78].bytes, 4) == 65 && coordinate(l[0x79].bytes, 48) == 2.f,
          "Visibility subtree references lost association");
    auto reject = [&](std::size_t offset, std::uint8_t value) {
        auto bad = source;
        bad[offset] = value;
        auto stage = target;
        try
        {
            convert(bad, stage, meshes, props);
        }
        catch (const std::runtime_error &)
        {
            return;
        }
        throw std::runtime_error("Malformed visibility table accepted");
    };
    reject(indices, 3);
    reject(nodes + 64 + 30, 0);
    reject(nodes + 28, 1);
    reject(ids, 63);
    reject(split + 4, 0);
}
}
