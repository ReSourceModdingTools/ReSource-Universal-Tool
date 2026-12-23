#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <stdexcept>
namespace rsr::map::bsp
{
void test_world_collision_packet()
{
    CompileResult scene;
    scene.success = true;
    scene.materials.push_back({"world/test"});
    CompileTriangle triangle;
    triangle.object = 1;
    triangle.vertices = {CompileVertex{{0, 0, 0}, {0, 0, 1}}, CompileVertex{{8, 0, 0}, {0, 0, 1}},
                         CompileVertex{{0, 8, 0}, {0, 0, 1}}};
    scene.world_triangles.push_back(triangle);
    Container image;
    GeometryInfo geometry;
    std::string error;
    if (!emit_geometry(scene, image, geometry, error))
        throw std::runtime_error(error);
    IndependentCollisionInfo info;
    if (!validate_independent_world_collision(image, info, error) || info.triangles != 1 || info.engine_ready)
        throw std::runtime_error("Original authored collision did not pass independent world decoder: " + error);
    // The engine loads header versions 44 to 47 and ignores the map revision.
    auto other = image;
    other.version = 44;
    ++other.map_revision;
    if (!validate_independent_world_collision(other, info, error))
        throw std::runtime_error("Loadable header version or revision refused: " + error);
    other.version = 43;
    if (validate_independent_world_collision(other, info, error))
        throw std::runtime_error("Unloadable header version accepted");
    auto invalid = image;
    invalid.lumps[18].bytes[48] = 255;
    if (validate_independent_world_collision(invalid, info, error))
        throw std::runtime_error("Invalid node mask index accepted");
    invalid = image;
    invalid.lumps[18].bytes[56] = (invalid.lumps[18].bytes[56] & 240) | 8;
    if (validate_independent_world_collision(invalid, info, error))
        throw std::runtime_error("Triangle batch accepted as a hull");
    auto sentinel = image;
    sentinel.lumps[0].bytes = {42};
    auto before = sentinel.lumps[0].bytes;
    std::vector<std::uint8_t> bad(12);
    if (apply_world_collision_packet(image, bad, std::string(64, 'a'), sentinel, info, error) ||
        sentinel.lumps[0].bytes != before)
        throw std::runtime_error("Rejected packet changed caller output");
}
}
