#pragma once
#include "modules/ReBuild/map_compile_visibility.hpp"

namespace rsr::map::bsp
{
inline void test_compile_visibility(const CompileResult &scene, const GeometryInfo &geometry, const Container &source,
                                    const StaticPropModelBounds &model)
{
    auto reject = [](auto operation) {
        try
        {
            operation();
        }
        catch (const std::runtime_error &)
        {
            return;
        }
        throw std::runtime_error("Malformed visibility data accepted");
    };
    auto image = source;
    const std::array<ObjectId, 1> selected{scene.world_triangles.at(0).object};
    compile_visibility::emit_occluders(scene, selected, image);
    std::string error;
    if (!validate_candidate(image, error))
        throw std::runtime_error(error);
    compile_visibility::check_portals(image);
    compile_visibility::check_bounds(image, geometry, std::span(&model, 1));
    image.lumps[0x76].bytes.at(0) = 255;
    image.lumps[0x76].bytes.at(1) = 255;
    if (validate_candidate(image, error))
        throw std::runtime_error("Bad occluder index accepted");
    image = source;
    image.lumps[0x6b].bytes.at(0) = 1;
    reject([&] { compile_visibility::check_portals(image); });
    image = source;
    auto &boxes = image.lumps[0x79].bytes;
    const auto offset = geometry.meshes.size() * 32;
    std::copy_n(boxes.begin() + offset, 12, boxes.begin() + offset + 16);
    reject([&] { compile_visibility::check_bounds(image, geometry, std::span(&model, 1)); });

    // At 360000 degrees the float32 step exceeds 0.01 degrees.
    // A long offset box makes the rounded yaw move the entire footprint.
    auto provider = model;
    provider.bounds = {{10000, 0, 0}, {10001, 1, 1}};
    StaticPropInstance prop;
    prop.model = model.model;
    prop.angles.y = 359999.99;
    CompileBounds result;
    if (!static_prop_transformed_bounds(prop, provider, result, error) || result.minimum.y > -1.7 ||
        result.maximum.y < .99)
        throw std::runtime_error("Authored and serialized yaw envelopes must both survive");
}
}
