#pragma once
#include "formats/map_document.hpp"
#include <functional>
#include <optional>
#include <string>
#include <vector>
// Guard posts and patrol paths: how they lie in the document, and the edits of the tool that draws them. No UI.
namespace rsr::map::duty
{
struct Post
{
    ObjectId id{};
    Vec3 at{};
    double yaw{};
    std::string owner;
};
struct Path
{
    std::vector<ObjectId> ids; // in the order they are walked
    std::vector<Vec3> points;
    std::optional<std::size_t> loop; // the point after the last one; none: they turn round there
    std::string owner;
};
struct Layout
{
    std::vector<Post> posts;
    std::vector<Path> paths;
    // The path of a point and its place in it, the first path when several share it.
    struct Place
    {
        std::size_t path{}, index{};
    };
    std::optional<Place> find(ObjectId point) const;
    const Post *post(ObjectId id) const;
};
// Who can be given one: every soldier and every squad that has a name.
struct Owner
{
    std::string name;
    bool squad{};
    std::vector<ObjectId> men;
};
Layout read(const Document &document);
std::vector<Owner> owners(const Document &document);
// The posts and paths a soldier of the map does not already walk through his own target key.
std::vector<ObjectId> needs_plugin(const Document &document);

ObjectId add_post(Document &document, Vec3 at, double yaw, std::string &error);
// `after` 0 begins a new path. A closed path stays closed.
ObjectId add_point(Document &document, Vec3 at, ObjectId after, std::string &error);
// `to` 0 opens the path at `from`.
bool link(Document &document, ObjectId from, ObjectId to);
bool reverse(Document &document, ObjectId point);
// The points that change when others are deleted: the ones around a deleted point are linked to each other, and the
// path keeps its owner. Every deletion in the editor goes through this (Editor::erase_selection).
std::vector<Entity> relinked(const Document &document, const std::function<bool(ObjectId)> &gone);
// Of a post, or of the whole path of a point. Empty: anyone.
bool set_owner(Document &document, ObjectId id, const std::string &owner);
// The name of a soldier; he gets one when he has none.
std::string soldier_name(Document &document, ObjectId soldier);
bool is_soldier(const Entity &entity);
void test_map_guard_duty();
}
