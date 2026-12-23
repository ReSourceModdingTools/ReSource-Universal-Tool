// Brush entity exhibits of the reference map (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_brush_models.hpp"
#include "map_reference_world.hpp"

#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_stair_ramp.hpp"
#include "foundation/map_data_profile.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"

#include <string_view>
#include <algorithm>
#include <map>
#include <optional>
#include <stdexcept>

namespace rsr::map
{
namespace
{
struct Touch
{
    std::string shape, output, input;
    Vec3 low, high;
};
struct Kind
{
    std::string name, classname, note;
    Vec3 size;
    std::vector<std::pair<Vec3, Vec3>> blocks;
    std::vector<std::pair<std::string, std::string>> keys;
    std::optional<Touch> touch;
};
struct Profile
{
    std::string error, section;
    std::vector<Kind> kinds;
};
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(std::string(why));
}
void need(bool ok, const std::string &why)
{
    if (!ok)
        throw std::runtime_error(std::string(why));
}
std::string text(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString()) : std::string{};
}
Vec3 vector(const rapidjson::Value &v)
{
    need(v.IsArray() && v.Size() == 3 && v[0].IsNumber() && v[1].IsNumber() && v[2].IsNumber(),
         "reference-brush-models.json: a point needs 3 numbers");
    return {v[0].GetDouble(), v[1].GetDouble(), v[2].GetDouble()};
}
const rapidjson::Value &member(const rapidjson::Value &o, const char *key)
{
    need(o.IsObject() && o.HasMember(key), std::string("reference-brush-models.json: \"") + key + "\" is missing");
    return o[key];
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        try
        {
            rapidjson::Document d;
            need(data_profile::load("rebuild/reference-brush-models.json", "resource-reference-brush-models-v1", d),
                 "foundation/profiles/rebuild/reference-brush-models.json is missing or has another schema");
            p.section = text(d, "section");
            const auto &types = member(d, "types");
            need(types.IsArray(), "reference-brush-models.json: \"types\" is not a list");
            for (const auto &t : types.GetArray())
            {
                Kind k;
                k.name = text(t, "name"), k.classname = text(t, "class"), k.note = text(t, "note");
                k.size = vector(member(t, "size"));
                const auto &blocks = member(t, "blocks");
                need(blocks.IsArray() && !blocks.Empty(), "reference-brush-models.json: \"blocks\" is not a list");
                for (const auto &b : blocks.GetArray())
                {
                    need(b.IsArray() && b.Size() == 2, "reference-brush-models.json: a block needs [low, high]");
                    k.blocks.emplace_back(vector(b[0]), vector(b[1]));
                }
                if (t.HasMember("keys") && t["keys"].IsObject())
                    for (const auto &key : t["keys"].GetObject())
                        k.keys.emplace_back(key.name.GetString(), text(t["keys"], key.name.GetString()));
                if (t.HasMember("trigger"))
                {
                    const auto &v = t["trigger"];
                    k.touch = Touch{text(v, "template"), text(v, "output"), text(v, "input"), vector(member(v, "low")),
                                    vector(member(v, "high"))};
                }
                p.kinds.push_back(std::move(k));
            }
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return loaded;
}
// Entity and brush count of every exhibit made in this run.
std::map<std::string, std::pair<ObjectId, std::size_t>> &made()
{
    static std::map<std::string, std::pair<ObjectId, std::size_t>> m;
    return m;
}
bool author(Editor &editor, const Kind &kind, const std::string &material, Vec3 origin, std::string &error)
{
    if (material.empty())
    {
        error = "no game material for the brushes";
        return false;
    }
    std::vector<ObjectId> boxes;
    for (const auto &[low, high] : kind.blocks)
    {
        boxes.push_back(editor.add_box(origin + low, origin + high, material));
        need(boxes.back() != 0, "the editor refused a brush");
    }
    Document next = editor.document();
    Entity entity;
    entity.id = next.next_id++;
    const auto id = entity.id;
    const auto name = "reference_brush_entity_" + std::to_string(id);
    entity.set_property("classname", kind.classname);
    entity.set_property("targetname", name);
    for (const auto &[key, value] : kind.keys)
        entity.set_property(key, value);
    for (auto &owner : next.entities)
    {
        const auto taken = [&](const Brush &b) { return std::find(boxes.begin(), boxes.end(), b.id) != boxes.end(); };
        for (const auto &brush : owner.brushes)
            if (taken(brush))
                entity.brushes.push_back(brush);
        std::erase_if(owner.brushes, taken);
    }
    std::vector<CompileBounds> level;
    for (const auto &[low, high] : kind.blocks)
        level.push_back({origin + low, origin + high});
    for (auto &ramp : stair_ramps(level, true))
    {
        ramp.id = next.next_id++;
        entity.brushes.push_back(std::move(ramp));
    }
    const auto brushes = entity.brushes.size();
    next.entities.push_back(std::move(entity));
    if (!editor.apply_document(std::move(next), error))
        return false;
    if (kind.touch)
    {
        TriggerDraft draft;
        if (!make_trigger_template(kind.touch->shape, draft, error))
            return false;
        draft.label = kind.name;
        draft.minimum = origin + kind.touch->low;
        draft.maximum = origin + kind.touch->high;
        draft.outputs = {{kind.touch->output, name + "," + kind.touch->input + ",,0,-1"}};
        ObjectId trigger{};
        if (!trigger_draft_compilable(draft, error) || !place_trigger_draft(editor, draft, trigger, error))
            return false;
    }
    made()[kind.name] = {id, brushes};
    return true;
}
} // namespace
std::vector<ReferenceExhibit> reference_brush_model_exhibits(std::function<std::string()> wall_material)
{
    made().clear();
    std::vector<ReferenceExhibit> out;
    const auto &p = profile();
    for (const auto &kind : p.kinds)
    {
        ReferenceExhibit x;
        x.name = kind.name, x.section = p.section, x.note = kind.note;
        x.width = kind.size.x, x.depth = kind.size.y;
        x.ready = reference_world_materials_ready;
        x.author = [&kind, wall_material](Editor &editor, Vec3 origin, std::string &error) {
            try
            {
                return author(editor, kind, wall_material(), origin, error);
            }
            catch (const std::exception &e)
            {
                error = e.what();
                return false;
            }
        };
        out.push_back(std::move(x));
    }
    return out;
}
std::vector<std::string> reference_brush_model_check(const Document &document)
{
    std::vector<std::string> out;
    const auto &p = profile();
    if (!p.error.empty())
        out.push_back("Brush entities: " + p.error);
    for (const auto &kind : p.kinds)
    {
        const auto found = made().find(kind.name);
        const auto entity = found == made().end()
                                ? document.entities.end()
                                : std::find_if(document.entities.begin(), document.entities.end(),
                                               [&](const Entity &e) { return e.id == found->second.first; });
        if (entity == document.entities.end())
            out.push_back(kind.name + ": the exhibit is not in the map");
        else if (!bsp::is_brush_model_entity(*entity) || entity->brushes.size() != found->second.second)
            out.push_back(kind.name + ": the entity lost its brushes or its class has no brush model");
    }
    return out;
}
} // namespace rsr::map
