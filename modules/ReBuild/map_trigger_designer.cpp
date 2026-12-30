#include "formats/rb_triggers_io.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "map_spawn_presets.hpp"
#include "formats/map_audio_entities.hpp"
// Original trigger draft validation and versioned interchange.
#include "formats/map_trigger_designer.hpp"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool printable(std::string_view text)
{
    return std::all_of(text.begin(), text.end(),
                       [](unsigned char c) { return c >= 32 && c != 127 && c != '"' && c != '\\'; });
}
bool identifier(std::string_view s)
{
    if (s.empty())
        return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
               c == '.';
    });
}
bool flag_list(std::string_view s)
{
    if (s.empty())
        return false;
    while (true)
    {
        auto end = s.find(',');
        auto token = s.substr(0, end);
        while (!token.empty() && token.front() == ' ')
            token.remove_prefix(1);
        while (!token.empty() && token.back() == ' ')
            token.remove_suffix(1);
        if (!identifier(token))
            return false;
        if (end == s.npos)
            return true;
        s.remove_prefix(end + 1);
    }
}
bool value_ok(const TriggerFieldSpec &field, std::string_view value)
{
    if (field.kind == TriggerFieldKind::Text)
        return value.empty() || printable(value);
    if (!printable(value) || value.empty())
        return false;
    if (field.kind == TriggerFieldKind::Vector)
        return rb_triggers::vector_value(value);
    if (field.kind == TriggerFieldKind::Identifier)
        return identifier(value);
    if (field.kind == TriggerFieldKind::FlagList)
        return flag_list(value);
    if (field.kind == TriggerFieldKind::Choice)
        return printable(value);
    if (field.kind == TriggerFieldKind::Boolean)
    {
        std::int32_t n{};
        auto r = std::from_chars(value.data(), value.data() + value.size(), n);
        return r.ec == std::errc{} && r.ptr == value.data() + value.size();
    }
    if (field.kind == TriggerFieldKind::Integer)
    {
        std::int64_t n{};
        auto r = std::from_chars(value.data(), value.data() + value.size(), n);
        return r.ec == std::errc{} && r.ptr == value.data() + value.size() && n >= INT32_MIN && n <= INT32_MAX;
    }
    double n{};
    auto r = std::from_chars(value.data(), value.data() + value.size(), n);
    return r.ec == std::errc{} && r.ptr == value.data() + value.size() && std::isfinite(n) &&
           std::isfinite(static_cast<float>(n));
}
using J = rapidjson::Document;
using V = rapidjson::Value;
void object_keys(const V &value, std::initializer_list<std::string_view> expected)
{
    need(value.IsObject(), "Trigger draft record must be an object");
    std::set<std::string> seen;
    for (auto i = value.MemberBegin(); i != value.MemberEnd(); ++i)
    {
        std::string name(i->name.GetString(), i->name.GetStringLength());
        need(seen.insert(name).second, "Duplicate trigger draft field");
        need(std::find(expected.begin(), expected.end(), name) != expected.end(), "Unsupported trigger draft field");
    }
    need(seen.size() == expected.size(), "Missing trigger draft field");
}
std::string text(const V &value)
{
    need(value.IsString(), "Invalid trigger draft text");
    return {value.GetString(), value.GetStringLength()};
}
Vec3 xyz(const V &value)
{
    need(value.IsArray() && value.Size() == 3, "Trigger bounds require three coordinates");
    double n[3];
    for (unsigned i = 0; i < 3; ++i)
    {
        need(value[i].IsNumber(), "Trigger bound is not numeric");
        n[i] = value[i].GetDouble();
    }
    return {n[0], n[1], n[2]};
}
void json_depth(std::string_view input)
{
    unsigned depth = 0;
    bool quote = false, escape = false;
    for (char c : input)
    {
        if (quote)
        {
            if (escape)
                escape = false;
            else if (c == '\\')
                escape = true;
            else if (c == '"')
                quote = false;
        }
        else if (c == '"')
            quote = true;
        else if (c == '{' || c == '[')
            need(++depth <= 8, "Trigger draft JSON is nested too deeply");
        else if (c == '}' || c == ']')
        {
            need(depth != 0, "Unbalanced trigger JSON");
            --depth;
        }
    }
}
}
}
namespace rsr::map
{
std::span<const TriggerClassSpec> trigger_catalog()
{
    // Designer classes, their field sets and suggested values come from foundation/profiles/rebuild/triggers.json "designer".
    static const auto extended = [] {
        const auto &p = rb_triggers::trigger_profile();
        std::vector<std::vector<TriggerFieldSpec>> storage;
        storage.reserve(p.designer_classes.size());
        std::vector<TriggerClassSpec> base;
        for (const auto &c : p.designer_classes)
        {
            auto &v = storage.emplace_back();
            for (auto set : c.field_sets)
                if (auto f = p.designer_fields.find(set); f != p.designer_fields.end())
                    v.insert(v.end(), f->second.begin(), f->second.end());
            if (c.audio_fields)
                if (const auto *audio = find_audio_entity(c.classname))
                    for (const auto &f : audio->fields)
                    {
                        if (std::any_of(v.begin(), v.end(), [&](const auto &x) { return x.key == f.key; }))
                            continue;
                        auto kind = TriggerFieldKind::Text;
                        if (f.kind == AudioFieldKind::Boolean)
                            kind = TriggerFieldKind::Boolean;
                        else if (f.kind == AudioFieldKind::Integer)
                            kind = TriggerFieldKind::Integer;
                        else if (f.kind == AudioFieldKind::Real)
                            kind = TriggerFieldKind::Real;
                        v.push_back({f.key, f.label, p.audio_field_description, f.initial, kind, p.minimum(kind),
                                     p.maximum(kind)});
                    }
            base.push_back({c.classname, c.label, c.description, c.evidence, v});
        }
        return rb_triggers::Catalog(base);
    }();
    return extended.classes;
}
const TriggerClassSpec *find_trigger_class(std::string_view name)
{
    for (const auto &item : trigger_catalog())
        if (item.classname == name)
            return &item;
    return nullptr;
}
std::span<const TriggerTemplateSpec> trigger_templates()
{
    static const auto all = [] {
        const auto &p = rb_triggers::trigger_profile();
        std::vector<TriggerTemplateSpec> result;
        for (const auto &t : p.designer_templates)
            result.push_back(t.spec);
        auto generated = [&](std::string_view key) -> std::span<const std::string_view> {
            if (auto g = p.generated_requirements.find(key); g != p.generated_requirements.end())
                return g->second;
            return {};
        };
        for (const auto &item : trigger_catalog())
        {
            if (std::any_of(result.begin(), result.end(), [&](const auto &t) { return t.classname == item.classname; }))
                continue;
            const bool draft = rb_triggers::draft_only(item.classname);
            result.push_back(
                {item.classname, item.label, item.classname, item.description, item.evidence,
                 generated(draft ? "draft_only" : "native"),
                 draft ? TriggerTemplateReadiness::ServerScript : TriggerTemplateReadiness::NativeAabbExperimental});
        }
        return result;
    }();
    return all;
}
bool make_trigger_template(std::string_view id, TriggerDraft &output, std::string &error)
{
    try
    {
        error.clear();
        auto templates = trigger_templates();
        auto selected =
            std::find_if(templates.begin(), templates.end(), [&](const auto &item) { return item.id == id; });
        need(selected != templates.end(), "Unsupported trigger template");
        TriggerDraft next;
        next.label = selected->label;
        next.classname = selected->classname;
        // Every template starts with the defaults of its class; the properties of a profile template go on top.
        next.properties = rb_triggers::trigger_profile().defaults(next.classname);
        for (const auto &t : rb_triggers::trigger_profile().designer_templates)
            if (t.spec.id == id)
                for (const auto &[key, value] : t.properties)
                    next.properties[std::string(key)] = std::string(value);
        if (!validate_trigger_draft(next, error))
            return false;
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
TriggerTemplateApplyResult request_trigger_template(MapTriggerDesignerState &state, std::string_view id,
                                                    bool discard_approved, std::string &error)
{
    TriggerDraft next;
    if (!make_trigger_template(id, next, error))
        return TriggerTemplateApplyResult::Failed;
    if (state.dirty && !discard_approved)
    {
        state.pending_template = id;
        return TriggerTemplateApplyResult::NeedsConfirmation;
    }
    state.draft = std::move(next);
    state.draft_path.clear();
    state.dirty = true;
    state.pending_template.clear();
    state.active_template = id;
    state.editing_entity = 0;
    state.editing_revision = 0;
    ++state.template_generation;
    state.status = "Template chosen. Position the preview, then click Add trigger to map.";
    return TriggerTemplateApplyResult::Applied;
}
bool set_trigger_draft_class(TriggerDraft &draft, std::string_view name, std::string &error)
{
    try
    {
        error.clear();
        auto spec = find_trigger_class(name);
        need(spec, "Unsupported trigger class; choose a catalog entry");
        const auto &profile = rb_triggers::trigger_profile();
        // An empty draft of the class is a new trigger that still needs its start values.
        if (draft.classname == name && !draft.properties.empty())
            return false;
        TriggerDraft next = draft;
        next.classname = name;
        // Start values the author left alone follow the class; everything the author set stays.
        if (draft.classname != name)
            for (const auto &[key, value] : profile.defaults(draft.classname))
                if (const auto kept = next.properties.find(key); kept != next.properties.end() && kept->second == value)
                    next.properties.erase(kept);
        for (const auto &[key, value] : profile.defaults(name))
            next.properties.try_emplace(key, value);
        std::erase_if(next.outputs, [&](const auto &pair) { return !rb_triggers::output(name, pair.first); });
        for (auto i = next.properties.begin(); i != next.properties.end();)
        {
            if (rb_triggers::link_key(name, i->first))
            {
                ++i;
                continue;
            }
            auto field = std::find_if(spec->fields.begin(), spec->fields.end(),
                                      [&](const auto &entry) { return entry.key == i->first; });
            if (field != spec->fields.end() && !value_ok(*field, i->second))
                throw std::runtime_error("Invalid trigger property: " + i->first);
            ++i;
        }
        draft = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_trigger_draft(const TriggerDraft &input, std::string &error)
{
    try
    {
        error.clear();
        auto spec = find_trigger_class(input.classname);
        need(spec, "Unsupported trigger class; choose a catalog entry");
        need(!input.label.empty() && printable(input.label), "Trigger label must contain plain characters");
        const double low[] = {input.minimum.x, input.minimum.y, input.minimum.z},
                     high[] = {input.maximum.x, input.maximum.y, input.maximum.z};
        for (unsigned i = 0; i < 3; ++i)
        {
            need(std::isfinite(low[i]) && std::isfinite(high[i]) && std::isfinite(float(low[i])) &&
                     std::isfinite(float(high[i])),
                 "Trigger coordinates must fit finite float32");
            need(high[i] > low[i] && float(high[i]) > float(low[i]),
                 "Trigger bounds must have positive noncollapsed extent on every axis");
        }
        need(!(input.properties.contains("scr_flagTrueAll") && input.properties.contains("scr_flagTrueAny")),
             "Choose All true or Any true flags, not both");
        need(!(input.properties.contains("scr_flagFalseAll") && input.properties.contains("scr_flagFalseAny")),
             "Choose All false or Any false flags, not both");
        if (input.classname == "trigger_multiple_clientside" && input.properties.contains("script_flag"))
            need(input.properties.at("script_flag").size() <= 63,
                 "Client script_flag exceeds the 63-byte native limit");
        for (const auto &[key, value] : input.outputs)
        {
            need(rb_triggers::output(input.classname, key) && printable(value), "Invalid trigger output");
            if (!rb_triggers::trigger_profile().audio_class(input.classname))
                need(rb_triggers::connection(value), "Expected target,input,parameter,delay,count");
        }
        // Admit only the complete installed trigger_skydive payload after bounds checks.
        if (input.classname == "trigger_multiple" && input.properties.contains("editorclass"))
        {
            static const auto skydive = [] {
                std::map<std::string, std::string> fields(spawn_presets::trigger.begin(), spawn_presets::trigger.end());
                fields.erase("classname");
                return fields;
            }();
            if (input.properties == skydive)
                return true;
        }
        if (rb_triggers::trigger_profile().audio_class(input.classname))
        {
            for (const auto &[key, value] : input.properties)
            {
                need(!key.empty() && key != "model" && key != "modelindex" && key != "classname" && key != "origin" &&
                         !key.starts_with('*') && !key.starts_with("_resource_") && printable(key) &&
                         (value.empty() || printable(value)),
                     "Invalid soundscape property");
                auto f =
                    std::find_if(spec->fields.begin(), spec->fields.end(), [&](const auto &x) { return x.key == key; });
                if (f != spec->fields.end() && !value.empty())
                    need(value_ok(*f, value), ("Invalid typed soundscape field: " + key).c_str());
            }
            return true;
        }
        for (const auto &[key, value] : input.properties)
        {
            if (rb_triggers::link_key(input.classname, key))
            {
                need(rb_triggers::guid_value(value), "Expected a hexadecimal link GUID");
                continue;
            }
            auto field =
                std::find_if(spec->fields.begin(), spec->fields.end(), [&](const auto &f) { return f.key == key; });
            need(!key.empty() && key != "model" && key != "modelindex" && key != "classname" && key != "origin" &&
                     !key.starts_with('*') && !key.starts_with("_resource_") && printable(key) &&
                     (value.empty() || printable(value)),
                 "Invalid or generated trigger property");
            if (field != spec->fields.end() && !value_ok(*field, value))
                throw std::runtime_error("Invalid trigger property: " + key);
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool trigger_native_export_readiness(const TriggerDraft &draft, std::string &error)
{
    return trigger_draft_compilable(draft, error);
}
bool inspect_trigger_flag_connections(const Document &source, std::vector<TriggerFlagConnection> &output,
                                      std::string &error)
{
    try
    {
        std::map<std::string, TriggerFlagConnection> rows;
        for (const auto &entity : source.entities)
        {
            const auto *spec = find_trigger_class(entity.property("classname"));
            if (!spec)
                continue;
            for (const auto &[key, value] : entity.properties)
            {
                auto field = std::find_if(spec->fields.begin(), spec->fields.end(), [&](const auto &f) {
                    return f.key == key && f.kind == TriggerFieldKind::FlagList && f.key != "script_flag";
                });
                if (field == spec->fields.end())
                    continue;
                need(value_ok(*field, value), "Invalid script flag list in placed trigger");
                std::string_view remaining = value;
                std::set<std::string> entity_flags;
                while (true)
                {
                    auto comma = remaining.find(',');
                    auto token = remaining.substr(0, comma);
                    while (!token.empty() && token.front() == ' ')
                        token.remove_prefix(1);
                    while (!token.empty() && token.back() == ' ')
                        token.remove_suffix(1);
                    std::string flag(token);
                    if (entity_flags.insert(flag).second)
                    {
                        auto &row = rows[flag];
                        row.flag = flag;
                        auto &links = key == "scr_flagSet"     ? row.setters
                                      : key == "scr_flagClear" ? row.clearers
                                                               : row.conditions;
                        if (std::find(links.begin(), links.end(), entity.id) == links.end())
                            links.push_back(entity.id);
                    }
                    if (comma == remaining.npos)
                        break;
                    remaining.remove_prefix(comma + 1);
                }
            }
        }
        std::vector<TriggerFlagConnection> next;
        next.reserve(rows.size());
        for (auto &[key, row] : rows)
            next.push_back(std::move(row));
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

bool serialize_trigger_draft(const TriggerDraft &input, std::string &output, std::string &error)
{
    try
    {
        if (!validate_trigger_draft(input, error))
            return false;
        J j;
        j.SetObject();
        auto &a = j.GetAllocator();
        auto str = [&](std::string_view s) {
            return V(s.data(), rapidjson::SizeType(s.size()), a);
        };
        j.AddMember("schema", str(input.outputs.empty() ? "resource-trigger-draft-v1" : "resource-trigger-draft-v2"),
                    a);
        j.AddMember("target", rapidjson::StringRef(map_target_profile_id), a);
        j.AddMember("label", str(input.label), a);
        j.AddMember("classname", str(input.classname), a);
        auto vec = [&](Vec3 p) {
            V v(rapidjson::kArrayType);
            v.PushBack(p.x, a).PushBack(p.y, a).PushBack(p.z, a);
            return v;
        };
        j.AddMember("minimum", vec(input.minimum), a);
        j.AddMember("maximum", vec(input.maximum), a);
        V fields(rapidjson::kObjectType);
        for (const auto &[key, value] : input.properties)
            fields.AddMember(str(key), str(value), a);
        j.AddMember("properties", fields, a);
        if (!input.outputs.empty())
        {
            V connections(rapidjson::kArrayType);
            for (const auto &[key, value] : input.outputs)
            {
                V pair(rapidjson::kArrayType);
                pair.PushBack(str(key), a);
                pair.PushBack(str(value), a);
                connections.PushBack(pair, a);
            }
            j.AddMember("outputs", connections, a);
        }
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>, rapidjson::CrtAllocator,
                          rapidjson::kWriteValidateEncodingFlag>
            writer(buffer);
        need(j.Accept(writer), "Cannot encode trigger draft: invalid UTF-8 text");
        std::string next(buffer.GetString(), buffer.GetSize());
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool parse_trigger_draft(std::string_view input, TriggerDraft &output, std::string &error)
{
    try
    {
        need(!input.empty(), "Trigger draft is empty");
        need(input.find('\0') == input.npos, "Trigger draft contains embedded NUL");
        json_depth(input);
        J j;
        j.Parse<rapidjson::kParseValidateEncodingFlag>(input.data(), input.size());
        need(!j.HasParseError(), "Invalid trigger draft JSON");
        const bool v2 = j.IsObject() && j.HasMember("outputs");
        if (v2)
            object_keys(j, {"schema", "target", "label", "classname", "minimum", "maximum", "properties", "outputs"});
        else
            object_keys(j, {"schema", "target", "label", "classname", "minimum", "maximum", "properties"});
        need(text(j["schema"]) == (v2 ? "resource-trigger-draft-v2" : "resource-trigger-draft-v1") &&
                 text(j["target"]) == map_target_profile_id,
             "Unsupported trigger draft schema or target");
        TriggerDraft next;
        next.label = text(j["label"]);
        next.classname = text(j["classname"]);
        next.minimum = xyz(j["minimum"]);
        next.maximum = xyz(j["maximum"]);
        const auto &properties = j["properties"];
        need(properties.IsObject(), "Invalid or excessive trigger draft properties");
        for (auto i = properties.MemberBegin(); i != properties.MemberEnd(); ++i)
            need(next.properties.emplace(text(i->name), text(i->value)).second, "Duplicate trigger property");
        if (v2)
        {
            const auto &rows = j["outputs"];
            need(rows.IsArray() && rows.Size() <= 1024, "Invalid trigger output list");
            for (const auto &pair : rows.GetArray())
            {
                need(pair.IsArray() && pair.Size() == 2, "Invalid trigger output pair");
                next.outputs.emplace_back(text(pair[0u]), text(pair[1u]));
            }
        }
        if (!validate_trigger_draft(next, error))
            return false;
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
