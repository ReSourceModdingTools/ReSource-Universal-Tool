#include "modules/ReBuild/map_brush_groups.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include <algorithm>
#include <unordered_set>

namespace rsr::map
{
bool is_editor_brush_group(const Entity &entity)
{
    return entity.property("classname") == "func_group";
}
namespace
{
bool valid_name(const std::string &name)
{
    return !name.empty() && name.size() <= 255 &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
bool brush_parent(const Entity &entity)
{
    return entity.property("classname") == "worldspawn" || is_editor_brush_group(entity);
}
bool releasable(const Entity &entity)
{
    return is_editor_brush_group(entity) || bsp::is_brush_model_entity(entity);
}
bool selected_brushes(const Editor &editor, std::unordered_set<ObjectId> &brushes, std::string &error,
                      bool ungroup = false)
{
    const std::unordered_set<ObjectId> selection(editor.selection().begin(), editor.selection().end());
    for (const auto &entity : editor.document().entities)
    {
        const bool all = selection.contains(entity.id);
        for (const auto &brush : entity.brushes)
            if (all || selection.contains(brush.id))
            {
                if (!brush_parent(entity) && !(ungroup && releasable(entity)))
                {
                    error = "Ungroup the brush from its gameplay entity before creating an editor group";
                    return false;
                }
                brushes.insert(brush.id);
            }
        if (all && entity.brushes.empty())
        {
            error = "Brush grouping requires brushes or brush groups";
            return false;
        }
    }
    for (const auto &terrain : editor.document().terrains)
        if (selection.contains(terrain.id))
        {
            error = "Terrain is not a brush group member";
            return false;
        }
    if (brushes.empty())
    {
        error = "Select brushes or brush groups first";
        return false;
    }
    return true;
}
// Reparenting does not change object identity or world geometry. Expand sky
// membership inherited from old containers before any empty container is erased.
void preserve_sky_membership(Document &document, const std::unordered_set<ObjectId> &moved)
{
    auto &assigned = document.projected_sky.objects;
    const std::unordered_set<ObjectId> existing(assigned.begin(), assigned.end());
    for (const auto &entity : document.entities)
        if (existing.contains(entity.id))
            for (const auto &brush : entity.brushes)
                if (moved.contains(brush.id) && !existing.contains(brush.id))
                    assigned.push_back(brush.id);
}
void remove_empty_groups(Document &document, const Document &original, const std::unordered_set<ObjectId> &members)
{
    std::unordered_set<ObjectId> touched;
    for (const auto &entity : original.entities)
        if (releasable(entity) && std::any_of(entity.brushes.begin(), entity.brushes.end(),
                                                         [&](const Brush &b) { return members.contains(b.id); }))
            touched.insert(entity.id);
    std::unordered_set<ObjectId> removed;
    for (const auto &entity : document.entities)
        if (touched.contains(entity.id) && entity.brushes.empty())
            removed.insert(entity.id);
    std::erase_if(document.entities, [&](const Entity &e) { return removed.contains(e.id); });
    std::erase_if(document.projected_sky.objects, [&](ObjectId id) { return removed.contains(id); });
}
}
bool ungroup_brush_entities(Document &next, const std::unordered_set<ObjectId> &members)
{
    const Document original = next;
    preserve_sky_membership(next, members);
    std::vector<Brush> moved;
    for (auto &entity : next.entities)
        if (releasable(entity))
        {
            for (auto &brush : entity.brushes)
                if (members.contains(brush.id))
                    moved.push_back(std::move(brush));
            std::erase_if(entity.brushes, [&](const Brush &b) { return members.contains(b.id); });
        }
    auto world = std::find_if(next.entities.begin(), next.entities.end(),
                              [](const Entity &e) { return e.property("classname") == "worldspawn"; });
    if (moved.empty() || world == next.entities.end())
    {
        next = original;
        return false;
    }
    for (auto &brush : moved)
        world->brushes.push_back(std::move(brush));
    remove_empty_groups(next, original, members);
    return true;
}
ObjectId group_selected_brushes(Editor &editor, std::string name, std::string &error)
{
    error.clear();
    if (name.empty())
        name = "Brush group";
    if (!valid_name(name))
    {
        error = "Group name must contain 1..255 printable bytes";
        return 0;
    }
    std::unordered_set<ObjectId> members;
    if (!selected_brushes(editor, members, error))
        return 0;
    const auto &original = editor.document();
    if (!original.next_id || original.next_id > max_object_id)
    {
        error = "Object ID range exhausted";
        return 0;
    }
    Document next = original;
    preserve_sky_membership(next, members);
    Entity group;
    group.id = next.next_id++;
    const auto id = group.id;
    group.set_property("classname", "func_group");
    group.set_property("_editor_only", "1");
    group.set_property("_editor_group_name", std::move(name));
    group.brushes.reserve(members.size());
    for (auto &entity : next.entities)
    {
        for (auto &brush : entity.brushes)
            if (members.contains(brush.id))
                group.brushes.push_back(std::move(brush));
        std::erase_if(entity.brushes, [&](const Brush &b) { return members.contains(b.id); });
    }
    remove_empty_groups(next, original, members);
    next.entities.push_back(std::move(group));
    if (!editor.apply_document(std::move(next), error))
        return 0;
    editor.select(id);
    return id;
}
bool ungroup_selected_brushes(Editor &editor, std::string &error)
{
    error.clear();
    std::unordered_set<ObjectId> members;
    if (!selected_brushes(editor, members, error, true))
        return false;
    Document next = editor.document();
    std::vector<ObjectId> selected;
    for (const auto &entity : next.entities)
        if (releasable(entity))
            for (const auto &brush : entity.brushes)
                if (members.contains(brush.id))
                    selected.push_back(brush.id);
    if (selected.empty())
    {
        error = "Selected brushes are already in worldspawn";
        return false;
    }
    if (!ungroup_brush_entities(next, members))
    {
        error = "Map has no worldspawn";
        return false;
    }
    if (!editor.apply_document(std::move(next), error))
        return false;
    return editor.select_many(selected, error);
}
bool rename_brush_group(Editor &editor, ObjectId group, std::string name, std::string &error)
{
    error.clear();
    if (!valid_name(name))
    {
        error = "Group name must contain 1..255 printable bytes";
        return false;
    }
    auto found = std::find_if(editor.document().entities.begin(), editor.document().entities.end(),
                              [&](const Entity &e) { return e.id == group && is_editor_brush_group(e); });
    if (found == editor.document().entities.end())
    {
        error = "Brush group was not found";
        return false;
    }
    if (found->property("_editor_group_name") == name)
        return true;
    if (!editor.set_entity_property(group, "_editor_group_name", std::move(name)))
    {
        error = "Group name could not be changed";
        return false;
    }
    return true;
}
}
