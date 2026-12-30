#pragma once
// Trigger catalog data from foundation/profiles/rebuild/triggers.json: class families, the
// ordered native key rules, script and client fields, outputs, script geometry and
// spawn flag meanings. Loaded once; every view lives for the process.
#include "formats/map_trigger_designer.hpp"
#include "foundation/rb_profile.hpp"

#include <algorithm>
#include <charconv>
#include <deque>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::rb_triggers
{
using Name = std::string_view;

struct ProfileField
{
    Name key;
    TriggerFieldKind kind{TriggerFieldKind::Text};
    Name value;
    std::span<const Name> choices{};
};
// Matches when the class is in "any" (or "any" is empty) and not in "none", or
// when it is in "also". Entries starting with @ name a set.
struct ProfileCondition
{
    std::vector<Name> any, none, also;
    bool present{};
};
struct ProfileRule
{
    ProfileCondition when;
    std::vector<ProfileField> add;
    struct Choices
    {
        Name key, set;
    };
    std::vector<Choices> set_choices;
    Name choice_description;
    struct Rename
    {
        Name key, to;
        TriggerFieldKind kind;
    };
    std::vector<Rename> rename;
    bool schema_fields{}, stop{};
};
struct ClassNote
{
    Name description, evidence, io_note, spawnflags_note;
};
struct ScriptGeometry
{
    Name shape;
    std::vector<Name> arguments;
};
struct SpawnRule
{
    ProfileCondition when;
    std::map<unsigned, Name> bits;
    std::vector<unsigned> blank_for_script_geometry;
};

struct TriggerProfile
{
    std::deque<std::string> text;
    std::map<std::string, std::vector<Name>, std::less<>> sets, choice_sets;
    std::map<TriggerFieldKind, Name> kind_defaults;
    double integer_min{}, integer_max{}, other_min{}, other_max{};
    Name native_description, schema_description, client_description, script_argument_description;
    std::vector<ProfileRule> native_rules;
    // schema_fields
    std::vector<Name> special_key_skip, client_special_key_skip, schema_key_skip;
    std::map<std::string, std::vector<Name>, std::less<>> schema_key_skip_by_class;
    ProfileField script_flag;
    Name editorclass_key;
    std::vector<Name> editorclass_handlers, editorclass_all_classes;
    std::size_t editorclass_general_count{};
    std::vector<ProfileField> script_fields, client_fields;
    std::map<std::string, std::vector<ProfileField>, std::less<>> script_class_fields, class_extra;
    // alias fields
    std::vector<TriggerFieldKind> alias_skip_kinds;
    std::vector<Name> alias_skip_keys, keep_wait_classes;
    Name wait_key, filter_prefix;
    ProfileCondition filter_classes; // classes that keep filter-prefixed keys
    std::map<std::string, ClassNote, std::less<>> class_notes;
    Name note_script_geometry, note_multiple, note_default, note_evidence;
    std::map<std::string, ScriptGeometry, std::less<>> script_geometry;
    std::vector<Name> client_volumes;
    std::map<std::string, std::vector<Name>, std::less<>> brush_parents;
    std::vector<Name> events, repeatable_named, audio_output_classes, client_legacy;
    std::vector<SpawnRule> spawn_rules;

    Name keep(Name s) { return text.emplace_back(s); }
    std::vector<Name> names(const rapidjson::Value *v)
    {
        std::vector<Name> out;
        for (auto &s : rb_profile::strings(v))
            out.push_back(keep(s));
        return out;
    }
    static bool kind_of(Name n, TriggerFieldKind &out)
    {
        static constexpr std::pair<Name, TriggerFieldKind> kinds[] = {
            {"Boolean", TriggerFieldKind::Boolean},   {"Integer", TriggerFieldKind::Integer},
            {"Real", TriggerFieldKind::Real},         {"Identifier", TriggerFieldKind::Identifier},
            {"FlagList", TriggerFieldKind::FlagList}, {"Choice", TriggerFieldKind::Choice},
            {"Text", TriggerFieldKind::Text},         {"Vector", TriggerFieldKind::Vector}};
        for (auto &[name, kind] : kinds)
            if (name == n)
            {
                out = kind;
                return true;
            }
        return false;
    }
    ProfileCondition condition(const rapidjson::Value *v)
    {
        ProfileCondition c;
        if (!v)
            return c;
        c.present = true;
        c.any = names(rb_profile::member(v, "any"));
        c.none = names(rb_profile::member(v, "none"));
        c.also = names(rb_profile::member(v, "also"));
        return c;
    }
    ProfileField field(const rapidjson::Value &row)
    {
        ProfileField f;
        if (!row.IsArray() || row.Size() < 2)
            return f;
        f.key = keep(rb_profile::text(row[0]));
        kind_of(rb_profile::text(row[1]), f.kind);
        f.value = row.Size() > 2 ? keep(rb_profile::text(row[2])) : kind_defaults[f.kind];
        if (row.Size() > 3)
            if (auto set = choice_sets.find(rb_profile::text(row[3])); set != choice_sets.end())
                f.choices = set->second;
        return f;
    }
    std::vector<ProfileField> fields(const rapidjson::Value *v)
    {
        std::vector<ProfileField> out;
        if (v && v->IsArray())
            for (const auto &row : v->GetArray())
                out.push_back(field(row));
        return out;
    }
    // [minimum, maximum] pair; both bounds stay unchanged unless the profile holds two numbers.
    static void range(const rapidjson::Value *r, double &minimum, double &maximum)
    {
        if (r && r->IsArray() && r->Size() == 2 && (*r)[0].IsNumber() && (*r)[1].IsNumber())
        {
            minimum = (*r)[0].GetDouble();
            maximum = (*r)[1].GetDouble();
        }
    }
    template <class T, class F> void each_member(const rapidjson::Value *v, F &&f)
    {
        if (v && v->IsObject())
            for (auto it = v->MemberBegin(); it != v->MemberEnd(); ++it)
                f(std::string(it->name.GetString(), it->name.GetStringLength()), it->value);
    }

    TriggerProfile()
    {
        const auto *root = rb_profile_json("rebuild/triggers.json");
        if (!root)
            return;
        using rb_profile::member;
        each_member<void>(member(root, "sets"), [&](std::string k, const rapidjson::Value &v) { sets[k] = names(&v); });
        each_member<void>(member(root, "choice_sets"),
                          [&](std::string k, const rapidjson::Value &v) { choice_sets[k] = names(&v); });
        each_member<void>(member(root, "kind_defaults"), [&](std::string k, const rapidjson::Value &v) {
            TriggerFieldKind kind;
            if (kind_of(k, kind))
                kind_defaults[kind] = keep(rb_profile::text(v));
        });
        range(member(member(root, "ranges"), "Integer"), integer_min, integer_max);
        range(member(member(root, "ranges"), "other"), other_min, other_max);
        const auto *d = member(root, "descriptions");
        if (d)
        {
            native_description = keep(rb_profile::text(*d, "native"));
            schema_description = keep(rb_profile::text(*d, "schema"));
            client_description = keep(rb_profile::text(*d, "client"));
            script_argument_description = keep(rb_profile::text(*d, "script_argument"));
        }
        if (const auto *rules = member(root, "native_rules"); rules && rules->IsArray())
            for (const auto &r : rules->GetArray())
            {
                ProfileRule rule;
                rule.when = condition(member(&r, "when"));
                rule.add = fields(member(&r, "add"));
                if (const auto *sc = member(&r, "set_choices"); sc && sc->IsArray())
                    for (const auto &c : sc->GetArray())
                        rule.set_choices.push_back(
                            {keep(rb_profile::text(c, "key")), keep(rb_profile::text(c, "choices"))});
                rule.choice_description = keep(rb_profile::text(r, "choice_description"));
                if (const auto *rn = member(&r, "rename"); rn && rn->IsArray())
                    for (const auto &c : rn->GetArray())
                    {
                        ProfileRule::Rename x{keep(rb_profile::text(c, "key")), keep(rb_profile::text(c, "to")),
                                              TriggerFieldKind::Text};
                        kind_of(rb_profile::text(c, "kind"), x.kind);
                        rule.rename.push_back(x);
                    }
                if (const auto *b = member(&r, "schema_fields"))
                    rule.schema_fields = b->IsTrue();
                if (const auto *b = member(&r, "stop"))
                    rule.stop = b->IsTrue();
                native_rules.push_back(std::move(rule));
            }
        if (const auto *s = member(root, "schema_fields"))
        {
            special_key_skip = names(member(s, "special_key_skip"));
            client_special_key_skip = names(member(s, "client_special_key_skip"));
            if (const auto *f = member(s, "script_flag"))
                script_flag = field(*f);
            if (const auto *e = member(s, "editorclass"))
            {
                editorclass_key = keep(rb_profile::text(*e, "key"));
                editorclass_handlers = names(member(e, "handlers"));
                editorclass_all_classes = names(member(e, "all_handlers_classes"));
                editorclass_general_count = static_cast<std::size_t>(rb_profile::real(*e, "general_count", 0));
            }
            script_fields = fields(member(s, "script_fields"));
            each_member<void>(member(s, "script_class_fields"),
                              [&](std::string k, const rapidjson::Value &v) { script_class_fields[k] = fields(&v); });
            client_fields = fields(member(s, "client_fields"));
            schema_key_skip = names(member(s, "schema_key_skip"));
            each_member<void>(member(s, "schema_key_skip_by_class"), [&](std::string k, const rapidjson::Value &v) {
                schema_key_skip_by_class[k] = names(&v);
            });
            each_member<void>(member(s, "class_extra"),
                              [&](std::string k, const rapidjson::Value &v) { class_extra[k] = fields(&v); });
        }
        if (const auto *a = member(root, "alias_fields"))
        {
            for (auto &k : rb_profile::strings(member(a, "skip_kinds")))
            {
                TriggerFieldKind kind;
                if (kind_of(k, kind))
                    alias_skip_kinds.push_back(kind);
            }
            alias_skip_keys = names(member(a, "skip_keys"));
            keep_wait_classes = names(member(a, "keep_wait_classes"));
            wait_key = keep(rb_profile::text(*a, "wait_key"));
            filter_prefix = keep(rb_profile::text(*a, "filter_prefix"));
            filter_classes = condition(member(a, "filter_classes"));
        }
        each_member<void>(member(root, "class_notes"), [&](std::string k, const rapidjson::Value &v) {
            class_notes[k] = {keep(rb_profile::text(v, "description")), keep(rb_profile::text(v, "evidence")),
                              keep(rb_profile::text(v, "io_note")), keep(rb_profile::text(v, "spawnflags_note"))};
        });
        if (const auto *n = member(root, "category_notes"))
        {
            note_script_geometry = keep(rb_profile::text(*n, "script_geometry"));
            note_multiple = keep(rb_profile::text(*n, "multiple"));
            note_default = keep(rb_profile::text(*n, "default"));
            note_evidence = keep(rb_profile::text(*n, "evidence"));
        }
        each_member<void>(member(root, "script_geometry"), [&](std::string k, const rapidjson::Value &v) {
            script_geometry[k] = {keep(rb_profile::text(v, "shape")), names(member(&v, "arguments"))};
        });
        if (const auto *o = member(root, "outputs"))
        {
            events = names(member(o, "events"));
            repeatable_named = names(member(o, "repeatable_named"));
            audio_output_classes = names(member(o, "audio_output_classes"));
            client_legacy = names(member(o, "client_legacy"));
        }
        if (const auto *rules = member(root, "spawnflag_meanings"); rules && rules->IsArray())
            for (const auto &r : rules->GetArray())
            {
                SpawnRule rule;
                rule.when = condition(member(&r, "when"));
                each_member<void>(member(&r, "bits"), [&](std::string k, const rapidjson::Value &v) {
                    // Keys are decimal bit values; a key that is not one is skipped, not thrown from static init.
                    unsigned bit = 0;
                    const auto [end, error] = std::from_chars(k.data(), k.data() + k.size(), bit);
                    if (error == std::errc{} && end == k.data() + k.size())
                        rule.bits[bit] = keep(rb_profile::text(v));
                });
                if (const auto *b = member(&r, "blank_for_script_geometry"); b && b->IsArray())
                    for (const auto &x : b->GetArray())
                        if (x.IsUint())
                            rule.blank_for_script_geometry.push_back(x.GetUint());
                spawn_rules.push_back(std::move(rule));
            }
        designer(member(root, "designer"));
    }

    // Designer classes, templates and tool surfaces ("designer" in triggers.json).
    struct DesignerClass
    {
        Name classname, label, description, evidence;
        std::vector<Name> field_sets;
        bool audio_fields{};
    };
    struct DesignerTemplate
    {
        TriggerTemplateSpec spec;
        std::vector<std::pair<Name, Name>> properties;
    };
    // Start values of a class; a later rule replaces the values of an earlier one.
    struct ClassDefaults
    {
        ProfileCondition when;
        std::vector<std::pair<Name, Name>> properties;
    };
    // What the build writes for a class the game does nothing for.
    struct CompileAs
    {
        Name classname;
        unsigned spawnflags{}; // added to the bits of the trigger
    };
    struct NeededKey
    {
        ProfileCondition when;
        Name key;                      // ends in * for any key that starts with it
        std::vector<Name> editorclass; // empty: any
        bool missing(const std::map<std::string, std::string> &properties) const
        {
            if (!editorclass.empty())
            {
                const auto found = properties.find("editorclass");
                if (found == properties.end() ||
                    std::find(editorclass.begin(), editorclass.end(), found->second) == editorclass.end())
                    return false;
            }
            const bool prefix = key.ends_with('*');
            const auto name = prefix ? key.substr(0, key.size() - 1) : key;
            return std::none_of(properties.begin(), properties.end(), [&](const auto &row) {
                return !row.second.empty() && (prefix ? row.first.starts_with(name) : row.first == name);
            });
        }
    };
    // Named places (map_places.hpp): what a Location trigger becomes and how the game is told its name.
    struct Places
    {
        struct Tier
        {
            Name choice, zone_class;
            int tier{};
        };
        std::vector<Name> classes, unused_keys, other_columns;
        Name classname, editorclass, name_key, zone_key, tier_key, sound, register_function, table, trigger_column,
            name_column;
        std::vector<Tier> tiers;
        std::vector<std::pair<Name, Name>> tier_zone;
        int sound_from_tier{};
        std::size_t networked{};
        bool authored(Name kind) const { return std::find(classes.begin(), classes.end(), kind) != classes.end(); }
    };
    Places places;
    std::vector<ClassDefaults> class_defaults;
    std::map<std::string, CompileAs, std::less<>> compile_as;
    std::vector<NeededKey> needed_keys;
    Name filter_use_new, filter_legacy;
    unsigned filter_legacy_mask{};
    std::deque<std::vector<Name>> name_lists;
    std::map<std::string, std::vector<TriggerFieldSpec>, std::less<>> designer_fields;
    std::vector<DesignerClass> designer_classes;
    std::map<std::string, std::vector<Name>, std::less<>> designer_requirements;
    // Requirements of templates generated for catalog classes without a profile template, by readiness.
    std::map<std::string, std::vector<Name>, std::less<>> generated_requirements;
    std::vector<DesignerTemplate> designer_templates;
    Name audio_field_description, tool_material_default;
    std::map<std::string, Name, std::less<>> tool_material_by_class;

    void designer(const rapidjson::Value *d)
    {
        using rb_profile::member;
        if (!d)
            return;
        each_member<void>(member(d, "fields"), [&](std::string k, const rapidjson::Value &rows) {
            auto &out = designer_fields[k];
            if (!rows.IsArray())
                return;
            for (const auto &r : rows.GetArray())
            {
                TriggerFieldSpec f;
                f.key = keep(rb_profile::text(r, "key"));
                f.label = keep(rb_profile::text(r, "label"));
                f.description = keep(rb_profile::text(r, "description"));
                f.suggested_value = keep(rb_profile::text(r, "value"));
                kind_of(rb_profile::text(r, "kind"), f.kind);
                range(member(&r, "range"), f.minimum, f.maximum);
                if (const auto *c = member(&r, "choices"))
                    f.choices = name_lists.emplace_back(names(c));
                out.push_back(f);
            }
        });
        if (const auto *a = member(d, "audio_field"))
            audio_field_description = keep(rb_profile::text(*a, "description"));
        if (const auto *rows = member(d, "classes"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                DesignerClass c{keep(rb_profile::text(r, "classname")), keep(rb_profile::text(r, "label")),
                                keep(rb_profile::text(r, "description")), keep(rb_profile::text(r, "evidence")),
                                names(member(&r, "fields"))};
                if (const auto *a = member(&r, "audio_fields"))
                    c.audio_fields = a->IsBool() && a->GetBool();
                designer_classes.push_back(std::move(c));
            }
        each_member<void>(member(d, "requirements"),
                          [&](std::string k, const rapidjson::Value &v) { designer_requirements[k] = names(&v); });
        each_member<void>(member(d, "generated_requirements"),
                          [&](std::string k, const rapidjson::Value &v) { generated_requirements[k] = names(&v); });
        const auto pairs = [&](const rapidjson::Value *v) {
            std::vector<std::pair<Name, Name>> out;
            each_member<void>(v, [&](std::string k, const rapidjson::Value &value) {
                out.emplace_back(keep(k), keep(rb_profile::text(value)));
            });
            return out;
        };
        if (const auto *rows = member(d, "class_defaults"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                class_defaults.push_back({condition(member(&r, "when")), pairs(member(&r, "properties"))});
        if (const auto *f = member(d, "filter"))
        {
            filter_use_new = keep(rb_profile::text(*f, "use_new"));
            filter_legacy = keep(rb_profile::text(*f, "legacy"));
            if (const auto *bits = member(f, "legacy_bits"); bits && bits->IsArray())
                for (const auto &bit : bits->GetArray())
                    if (bit.IsUint() && bit.GetUint() < 32)
                        filter_legacy_mask |= 1u << bit.GetUint();
        }
        if (const auto *rows = member(d, "needs"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                needed_keys.push_back({condition(member(&r, "when")), keep(rb_profile::text(r, "key")),
                                       names(member(&r, "editorclass"))});
        if (const auto *p = member(d, "places"))
        {
            places.classes = names(member(p, "classes"));
            if (const auto *w = member(p, "writes"))
                places.classname = keep(rb_profile::text(*w, "classname")),
                places.editorclass = keep(rb_profile::text(*w, "editorclass"));
            if (const auto *k = member(p, "keys"))
            {
                places.name_key = keep(rb_profile::text(*k, "name"));
                places.zone_key = keep(rb_profile::text(*k, "zone"));
                places.tier_key = keep(rb_profile::text(*k, "tier"));
                places.unused_keys = names(member(k, "unused"));
            }
            if (const auto *rows = member(p, "tiers"); rows && rows->IsArray())
                for (const auto &r : rows->GetArray())
                    places.tiers.push_back({keep(rb_profile::text(r, "choice")), keep(rb_profile::text(r, "zone_class")),
                                            static_cast<int>(rb_profile::real(r, "tier", 0))});
            places.tier_zone = pairs(member(p, "tier_zone"));
            places.sound = keep(rb_profile::text(*p, "sound"));
            places.sound_from_tier = static_cast<int>(rb_profile::real(*p, "sound_from_tier", 0));
            places.register_function = keep(rb_profile::text(*p, "register"));
            places.table = keep(rb_profile::text(*p, "table"));
            if (const auto *c = member(p, "columns"))
            {
                places.trigger_column = keep(rb_profile::text(*c, "trigger"));
                places.name_column = keep(rb_profile::text(*c, "name"));
                places.other_columns = names(member(c, "other"));
            }
            places.networked = static_cast<std::size_t>(rb_profile::real(*p, "networked_places", 0));
        }
        each_member<void>(member(d, "compile_as"), [&](std::string k, const rapidjson::Value &v) {
            compile_as[k] = {keep(rb_profile::text(v, "classname")),
                             static_cast<unsigned>(rb_profile::real(v, "spawnflags", 0))};
        });
        if (const auto *rows = member(d, "templates"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                DesignerTemplate t;
                t.spec.id = keep(rb_profile::text(r, "id"));
                t.spec.label = keep(rb_profile::text(r, "label"));
                t.spec.classname = keep(rb_profile::text(r, "classname"));
                t.spec.description = keep(rb_profile::text(r, "description"));
                t.spec.evidence = keep(rb_profile::text(r, "evidence"));
                if (auto q = designer_requirements.find(rb_profile::text(r, "requirements"));
                    q != designer_requirements.end())
                    t.spec.requirements = q->second;
                t.properties = pairs(member(&r, "properties"));
                designer_templates.push_back(std::move(t));
            }
        if (const auto *m = member(d, "client_volumes"))
        {
            client_volumes = names(member(m, "classes"));
            each_member<void>(member(m, "brush_parents"), [&](std::string k, const rapidjson::Value &v) {
                brush_parents[k] = names(&v);
            });
        }
        if (const auto *m = member(d, "tool_materials"))
        {
            tool_material_default = keep(rb_profile::text(*m, "default"));
            each_member<void>(member(m, "by_class"), [&](std::string k, const rapidjson::Value &v) {
                tool_material_by_class[k] = keep(rb_profile::text(v));
            });
        }
    }
    // Properties a new trigger of the class starts with.
    std::map<std::string, std::string> defaults(Name classname) const
    {
        std::map<std::string, std::string> out;
        for (const auto &rule : class_defaults)
            if (match(rule.when, classname))
                for (const auto &[key, value] : rule.properties)
                    out[std::string(key)] = std::string(value);
        return out;
    }
    // Classname the build writes for a trigger class.
    Name compiled_class(Name classname) const
    {
        const auto found = compile_as.find(classname);
        return found == compile_as.end() ? classname : found->second.classname;
    }
    // Designer class whose fields include the native audio entity's properties.
    bool audio_class(Name classname) const
    {
        for (const auto &c : designer_classes)
            if (c.classname == classname)
                return c.audio_fields;
        return false;
    }
    // Client entity whose brush model the game reads as convex plane sets. It is not a touch trigger.
    bool client_volume(Name classname) const
    {
        return std::find(client_volumes.begin(), client_volumes.end(), classname) != client_volumes.end();
    }
    // Classes of the brush entity a client volume rides on; null for a volume that needs none.
    const std::vector<Name> *brush_parent_classes(Name classname) const
    {
        const auto found = brush_parents.find(classname);
        return found == brush_parents.end() ? nullptr : &found->second;
    }
    // Volume whose brushes compile to plane sets the client reads.
    bool plane_set_class(Name classname) const
    {
        return client_volume(classname) || audio_class(classname);
    }
    // Brush surface written for a trigger volume of this class.
    Name tool_material(Name classname) const
    {
        if (auto m = tool_material_by_class.find(classname); m != tool_material_by_class.end())
            return m->second;
        return tool_material_default;
    }

    bool in(Name c, std::span<const Name> list) const
    {
        for (auto entry : list)
        {
            if (entry.starts_with('@'))
            {
                if (auto s = sets.find(entry.substr(1));
                    s != sets.end() && std::find(s->second.begin(), s->second.end(), c) != s->second.end())
                    return true;
            }
            else if (entry == c)
                return true;
        }
        return false;
    }
    bool match(const ProfileCondition &w, Name c) const
    {
        if (!w.present)
            return true;
        return ((w.any.empty() || in(c, w.any)) && !in(c, w.none)) || in(c, w.also);
    }
    std::span<const Name> set(Name name) const
    {
        if (auto s = sets.find(name); s != sets.end())
            return s->second;
        return {};
    }
    std::span<const Name> choices(Name name) const
    {
        if (auto s = choice_sets.find(name); s != choice_sets.end())
            return s->second;
        return {};
    }
    const ClassNote *note(Name c) const
    {
        auto n = class_notes.find(c);
        return n == class_notes.end() ? nullptr : &n->second;
    }
    const ScriptGeometry *geometry(Name c) const
    {
        auto g = script_geometry.find(c);
        return g == script_geometry.end() ? nullptr : &g->second;
    }
    // Arguments of the first class drawn with the given script shape.
    std::span<const Name> shape_arguments(Name shape) const
    {
        for (auto &[c, g] : script_geometry)
            if (g.shape == shape)
                return g.arguments;
        return {};
    }
    double minimum(TriggerFieldKind k) const { return k == TriggerFieldKind::Integer ? integer_min : other_min; }
    double maximum(TriggerFieldKind k) const { return k == TriggerFieldKind::Integer ? integer_max : other_max; }
};

// Defined once in formats/rb_entity_schema_s3.cpp. As an inline function, every translation unit that included this header
// compiled the whole profile loader again.
const TriggerProfile &trigger_profile();
} // namespace rsr::map::rb_triggers
