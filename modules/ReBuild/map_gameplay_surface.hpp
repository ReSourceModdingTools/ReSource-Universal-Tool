#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
struct GameplayContentsEdit
{
    GameplayContents write_mask{}, values{};
};
struct GameplayContentsStats
{
    std::size_t changed_faces{}, changed_triangles{};
};
// Whole selected individual brushes and solid Surface mesh layers only.
// Entities and decals are refused. Trigger/water child faces may only be cleared
// to None, because their special compilers do not transport these restrictions.
// Only write_mask bits change; other authored
// attributes survive. Bounded staged publication with one undo step. False on
// unchanged/failure; unchanged has empty error. Output stats remain unchanged.
bool assign_gameplay_contents(Editor &, const GameplayContentsEdit &, GameplayContentsStats &, std::string &error);
// Explicit brush-face assignment for surface picking. Refuses stale revision,
// duplicate/missing faces, atomically.
bool assign_face_gameplay_contents(Editor &, std::span<const FaceRef>, std::uint64_t expected_revision,
                                   const GameplayContentsEdit &, GameplayContentsStats &, std::string &error);
void test_map_gameplay_surface();
}
