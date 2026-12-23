#include "map_reference_rui.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_world_rui.hpp"
#include "foundation/rb_profile.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <stdexcept>

namespace rsr::map
{
namespace
{
constexpr const char *profile_name = "rebuild/reference-rui.json";
struct Part
{
    std::string cls, model, angles, note;
    Vec3 at;
    std::vector<std::pair<std::string, std::string>> keys;
};
struct Spec
{
    std::string name, note;
    double width{}, depth{};
    std::vector<Part> parts;
};
struct Profile
{
    std::string section, error;
    std::vector<Spec> specs;
};
const Profile &profile()
{
    static const Profile data = [] {
        Profile out;
        const auto *root = rb_profile_json(profile_name);
        if (!root || rb_profile::text(*root, "schema") != "resource-reference-rui-v1")
        {
            out.error = std::string("profiles/") + profile_name + " is missing or not readable";
            return out;
        }
        out.section = rb_profile::text(*root, "section");
        const auto *rows = rb_profile::member(root, "exhibits");
        if (rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                Spec s;
                s.name = rb_profile::text(r, "name"), s.note = rb_profile::text(r, "note");
                s.width = rb_profile::real(r, "width", 0), s.depth = rb_profile::real(r, "depth", 0);
                if (const auto *parts = rb_profile::member(&r, "objects"); parts && parts->IsArray())
                    for (const auto &o : parts->GetArray())
                    {
                        Part p;
                        p.cls = rb_profile::text(o, "class"), p.model = rb_profile::text(o, "model");
                        p.angles = rb_profile::text(o, "angles"), p.note = rb_profile::text(o, "note");
                        const auto *at = rb_profile::member(&o, "at");
                        const bool placed = at && at->IsArray() && at->Size() == 3 && (*at)[0].IsNumber() &&
                                            (*at)[1].IsNumber() && (*at)[2].IsNumber();
                        if (placed)
                            p.at = {(*at)[0].GetDouble(), (*at)[1].GetDouble(), (*at)[2].GetDouble()};
                        if (const auto *k = rb_profile::member(&o, "keys"); k && k->IsObject())
                            for (auto i = k->MemberBegin(); i != k->MemberEnd(); ++i)
                                p.keys.emplace_back(i->name.GetString(), std::string(rb_profile::text(i->value)));
                        if (!placed || p.cls.empty() || p.note.empty())
                            out.error = std::string("profiles/") + profile_name + ": an object of " + s.name +
                                        " needs a class, a place and a note";
                        s.parts.push_back(std::move(p));
                    }
                if (s.name.empty() || !(s.width > 0 && s.depth > 0) || s.parts.empty())
                    out.error = std::string("profiles/") + profile_name + ": an exhibit needs a name, a size and objects";
                out.specs.push_back(std::move(s));
            }
        if (out.section.empty() || out.specs.empty())
            out.error = std::string("profiles/") + profile_name + " has no section or no exhibits";
        return out;
    }();
    return data;
}
struct Made
{
    Vec3 origin;
    std::vector<ObjectId> ids; // in the order of Spec::parts
};
std::map<std::string, Made> &made()
{
    static std::map<std::string, Made> m;
    return m;
}
std::string vector_text(Vec3 v)
{
    char b[96];
    std::snprintf(b, sizeof b, "%.6g %.6g %.6g", v.x, v.y, v.z);
    return b;
}
// "$origin" in a value is the object's own place, for RUIs that take their world position as an argument.
std::string placed_value(std::string text, Vec3 at)
{
    constexpr std::string_view token = "$origin";
    for (auto i = text.find(token); i != text.npos; i = text.find(token, i))
        text.replace(i, token.size(), vector_text(at));
    return text;
}
bool index_ready()
{
    std::string why;
    return installed_asset_index(&why) || !why.empty();
}
// Whether the exhibit needs a model that no installed package holds.
bool missing(const Spec &s)
{
    const auto index = installed_asset_index();
    return index && std::any_of(s.parts.begin(), s.parts.end(), [&](const Part &p) {
               if (p.model.empty())
                   return false;
               const auto found = index->find_name(p.model).candidates;
               return std::none_of(found.begin(), found.end(), [](const auto &c) { return c.type == "mdl_"; });
           });
}
bool author(Editor &editor, const Spec &s, Vec3 origin, std::string &error)
{
    std::string why;
    if (std::any_of(s.parts.begin(), s.parts.end(), [](const Part &p) { return !p.model.empty(); }) &&
        !installed_asset_index(&why))
        return error = why.empty() ? "the installed asset index is still loading" : why, false;
    Document next = editor.document();
    Made record{origin, {}};
    for (const auto &p : s.parts)
    {
        Entity e;
        e.id = next.next_id++;
        const Vec3 at = origin + p.at;
        for (const auto &[key, value] : rb_class_placement_keys_s3(p.cls))
            e.set_property(std::string(key), std::string(value));
        e.set_property("classname", p.cls);
        e.set_property("origin", vector_text(at));
        e.set_property("angles", p.angles.empty() ? "0 0 0" : p.angles);
        if (!p.model.empty())
            e.set_property("model", p.model);
        for (const auto &[key, value] : p.keys)
            e.set_property(key, placed_value(value, at));
        Annotation n;
        n.id = next_annotation_id(next.annotations);
        n.target = e.id;
        n.position = at;
        n.text = p.note;
        next.annotations.push_back(std::move(n));
        record.ids.push_back(e.id);
        next.entities.push_back(std::move(e));
    }
    if (!editor.apply_document(std::move(next), error))
        return false;
    made()[s.name] = std::move(record);
    return true;
}
} // namespace

std::vector<ReferenceExhibit> reference_rui_exhibits()
{
    made().clear();
    std::vector<ReferenceExhibit> out;
    if (!profile().error.empty())
        return out;
    for (const auto &s : profile().specs)
    {
        ReferenceExhibit e;
        e.name = s.name, e.section = profile().section, e.note = s.note;
        e.width = s.width, e.depth = s.depth;
        if (std::any_of(s.parts.begin(), s.parts.end(), [](const Part &p) { return !p.model.empty(); }))
            e.ready = index_ready, e.missing = [&s] { return missing(s); };
        e.author = [&s](Editor &editor, Vec3 origin, std::string &error) { return author(editor, s, origin, error); };
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<std::pair<ObjectId, double>> reference_rui_models()
{
    std::vector<std::pair<ObjectId, double>> out;
    for (const auto &s : profile().specs)
        if (const auto it = made().find(s.name); it != made().end())
            for (std::size_t i = 0; i < s.parts.size(); ++i)
                if (!s.parts[i].model.empty())
                    out.emplace_back(it->second.ids[i], it->second.origin.z);
    return out;
}
bool check_reference_rui(const Document &document, std::vector<std::string> &failures)
{
    const auto before = failures.size();
    if (!profile().error.empty())
        failures.push_back(profile().error);
    Document panels;
    panels.next_id = document.next_id;
    for (const auto &s : profile().specs)
    {
        const auto bad = [&](const std::string &why) { failures.push_back("RUI exhibit " + s.name + ": " + why); };
        const auto it = made().find(s.name);
        if (it == made().end())
        {
            if (!missing(s))
                bad("was not made");
            continue;
        }
        for (std::size_t i = 0; i < s.parts.size(); ++i)
        {
            const auto &p = s.parts[i];
            const auto id = it->second.ids[i];
            const auto e = std::find_if(document.entities.begin(), document.entities.end(),
                                        [&](const Entity &x) { return x.id == id; });
            if (e == document.entities.end())
            {
                bad(p.cls + " is not in the map");
                continue;
            }
            const auto at = it->second.origin + p.at;
            for (const auto &[key, value] : p.keys)
                if (e->property(key) != placed_value(value, at))
                    bad(p.cls + " has another value for " + key);
            if (e->property("classname") != p.cls || e->property("model") != p.model)
                bad(p.cls + " has another class or model");
            if (std::none_of(document.annotations.begin(), document.annotations.end(),
                             [&](const Annotation &n) { return n.target == id && !n.text.empty(); }))
                bad(p.cls + " has no note");
            if (!e->property(map_scripts::world_rui_key).empty() || !e->property(map_scripts::vgui_key).empty())
            {
                WorldRuiShape shape;
                if (!world_rui_shape(*e, shape))
                    bad("its panel has no surface");
                const auto lo = it->second.origin;
                for (const auto v : shape.outline)
                    for (const auto w : {v, v + shape.move})
                        if (w.x < lo.x || w.y < lo.y || w.z < lo.z || w.x > lo.x + s.width || w.y > lo.y + s.depth)
                        {
                            bad("its panel leaves the floor reserved for it");
                            goto placed;
                        }
            placed:;
            }
            panels.entities.push_back(*e);
        }
    }
    try
    {
        map_scripts::compile(panels, "mp_reference_rui", nullptr);
    }
    catch (const std::exception &e)
    {
        failures.push_back(std::string("RUI exhibits: ") + e.what());
    }
    return failures.size() == before;
}
} // namespace rsr::map
