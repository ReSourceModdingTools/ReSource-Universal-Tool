#include "map_property_sheet.hpp"

#include "formats/color_lut.hpp"
#include "formats/map_audio_entities.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_trigger_designer.hpp"
#include "foundation/rb_profile.hpp"
#include "rb_triggers_flags.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <unordered_map>

namespace rsr::map::property_sheet
{
namespace
{
using Type = S3FieldType;
using Json = rapidjson::Value;
constexpr const char *labels_file = "rebuild/entity-key-labels.json", *use_file = "rebuild/entity-key-use.json";

char fold(char c)
{
    return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
}
// The key parser of the game compares names without case.
bool same(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}
const Json *find(const Json *object, std::string_view key)
{
    if (!object || !object->IsObject())
        return nullptr;
    for (const auto &m : object->GetObject())
        if (std::string_view(m.name.GetString(), m.name.GetStringLength()) == key)
            return &m.value;
    return nullptr;
}
const Json *find_folded(const Json *object, std::string_view key)
{
    if (const auto *exact = find(object, key))
        return exact;
    if (object && object->IsObject())
        for (const auto &m : object->GetObject())
            if (same({m.name.GetString(), m.name.GetStringLength()}, key))
                return &m.value;
    return nullptr;
}
// "kind:door" names a class kind of the entity schema, anything else 1 class.
bool names_class(std::string_view entry, std::string_view classname)
{
    return entry.starts_with("kind:") ? rb_class_is_s3(entry.substr(5), classname) : same(entry, classname);
}
bool lists_class(const Json &row, std::string_view classname)
{
    for (const auto &entry : rb_profile::strings(rb_profile::member(&row, "classes")))
        if (names_class(entry, classname))
            return true;
    return false;
}
// Keys of every row of an array of {classes, keys} that names the class.
std::vector<std::string> keys_for(const char *member, std::string_view classname)
{
    std::vector<std::string> out;
    if (const auto *list = rb_profile::member(rb_profile_json(labels_file), member); list && list->IsArray())
        for (const auto &row : list->GetArray())
            if (lists_class(row, classname))
                for (auto &key : rb_profile::strings(rb_profile::member(&row, "keys")))
                    if (std::find(out.begin(), out.end(), key) == out.end())
                        out.push_back(std::move(key));
    return out;
}
bool wildcard(std::string_view pattern, std::string_view text)
{
    // * matches any run of characters; without one the whole name must match.
    std::size_t p = 0, t = 0, star = pattern.npos, mark = 0;
    while (t < text.size())
        if (p < pattern.size() && pattern[p] != '*' && fold(pattern[p]) == fold(text[t]))
            ++p, ++t;
        else if (p < pattern.size() && pattern[p] == '*')
            star = p++, mark = t;
        else if (star != pattern.npos)
            p = star + 1, t = ++mark;
        else
            return false;
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}
const S3EntityField *schema_field(std::string_view classname, std::string_view key)
{
    if (const auto *schema = rb_find_entity_s3(classname))
        for (const auto &f : schema->fields)
            if (f.is_key() && same(f.name, key))
                return &f;
    return nullptr;
}
bool link_key(std::string_view key)
{
    const auto prefix = rb_entity_semantics_s3().link.prefix;
    return !prefix.empty() && key.starts_with(prefix);
}
Control control_of(Type type)
{
    switch (type)
    {
    case Type::Boolean:
        return Control::Toggle;
    case Type::Float:
    case Type::Float16Id:
        return Control::Number;
    case Type::Integer:
    case Type::Short:
    case Type::Byte:
        return Control::Whole;
    case Type::Vector3:
        return Control::Vector;
    case Type::Color:
        return Control::Colour;
    default:
        return Control::Text;
    }
}
constexpr std::pair<std::string_view, Control> control_names[] = {
    {"text", Control::Text},     {"switch", Control::Toggle},   {"number", Control::Number},
    {"whole", Control::Whole},   {"vector", Control::Vector},   {"colour", Control::Colour},
    {"colour_brightness", Control::ColourLight}, {"choice", Control::Choice}};
std::optional<Control> named_control(std::string_view name)
{
    for (const auto &[text, control] : control_names)
        if (text == name)
            return control;
    return {};
}
void read_label(const Json *row, KeyInfo &out)
{
    if (!row)
        return;
    const auto text = [&](const char *member, std::string &to) {
        if (const auto value = rb_profile::text(*row, member); !value.empty())
            to = value;
    };
    text("label", out.label);
    text("help", out.help);
    text("unit", out.unit);
    if (const auto control = named_control(rb_profile::text(*row, "control")))
        out.control = *control;
    if (const auto *choices = rb_profile::member(row, "choices"); choices && choices->IsArray())
    {
        out.choices.clear();
        for (const auto &c : choices->GetArray())
            if (c.IsArray() && c.Size() == 2)
                out.choices.push_back({std::string(rb_profile::text(c[0])), std::string(rb_profile::text(c[1]))});
        if (!out.choices.empty())
            out.control = Control::Choice;
    }
}
// The control the class forms of RUT already know for this key.
void read_catalogs(std::string_view classname, std::string_view key, KeyInfo &out)
{
    if (const auto *audio = find_audio_entity(classname))
        for (const auto &f : audio->fields)
            if (same(f.key, key))
            {
                out.label = f.label;
                out.help = f.note;
                out.known = true;
                out.control = f.kind == AudioFieldKind::Real      ? Control::Number
                              : f.kind == AudioFieldKind::Integer ? Control::Whole
                              : f.kind == AudioFieldKind::Boolean ? Control::Toggle
                                                                  : out.control;
            }
    if (const auto *trigger = find_trigger_class(classname))
        for (const auto &f : trigger->fields)
            if (same(f.key, key))
            {
                out.known = true;
                switch (f.kind)
                {
                case TriggerFieldKind::Boolean:
                    out.control = Control::Toggle;
                    break;
                case TriggerFieldKind::Integer:
                    out.control = Control::Whole;
                    break;
                case TriggerFieldKind::Real:
                    out.control = Control::Number;
                    break;
                case TriggerFieldKind::Vector:
                    out.control = Control::Vector;
                    break;
                case TriggerFieldKind::Choice:
                    for (const auto choice : f.choices)
                        out.choices.push_back({std::string(choice), words(choice)});
                    if (!out.choices.empty())
                        out.control = Control::Choice;
                    break;
                default:
                    break;
                }
            }
}
const Json *use_row(std::string_view classname, std::string_view key)
{
    const auto *cls = find_folded(rb_profile::member(rb_profile_json(use_file), "classes"), classname);
    const auto *keys = rb_profile::member(cls, "keys");
    if (keys && keys->IsArray())
        for (const auto &row : keys->GetArray())
            if (row.IsArray() && row.Size() >= 3 && same(rb_profile::text(row[0]), key))
                return &row;
    return nullptr;
}
std::shared_ptr<const KeyInfo> make_info(std::string_view classname, std::string_view key)
{
    KeyInfo out;
    out.key = key;
    out.label = words(key);
    if (const auto *field = schema_field(classname, key))
    {
        out.known = true;
        out.type = rb_field_type_s3(*field);
        if (field->default_value)
            out.fallback = std::string(*field->default_value);
    }
    const auto &semantics = rb_entity_semantics_s3();
    for (const auto &special : semantics.special_keys)
        if (same(special.name, key))
        {
            out.known |= rb_find_entity_s3(classname) != nullptr;
            if (out.type == Type::Unknown)
                out.type = special.editor_type != Type::Unknown ? special.editor_type : special.type;
        }
    if (link_key(key))
    {
        out.known = true;
        out.type = Type::String;
    }
    out.control = control_of(out.type);
    const auto *use = use_row(classname, key);
    if (use)
    {
        out.known = true;
        out.used = (*use)[1].GetDouble();
        out.varies = (*use)[2].GetDouble();
        if (out.type == Type::Unknown && use->Size() > 3)
        {
            const auto shape = rb_profile::text((*use)[3]);
            out.control = shape == "vector" ? Control::Vector : shape == "number" ? Control::Number : out.control;
        }
    }
    read_catalogs(classname, key, out);
    for (const auto *row : rb_class_key_rows_s3(classname, key))
    {
        out.known = true;
        out.shortcut |= row->shortcut;
        if (out.help.empty())
            out.help = row->hint;
        if (row->toggle)
            out.control = Control::Toggle;
        else if (out.type == Type::Unknown && row->type != Type::Unknown)
        {
            out.type = row->type;
            out.control = control_of(row->type);
        }
    }
    const auto *labels = rb_profile_json(labels_file);
    read_label(find_folded(rb_profile::member(labels, "keys"), key), out);
    if (const auto *classes = rb_profile::member(labels, "classes"); classes && classes->IsObject())
        for (const auto &m : classes->GetObject())
            if (names_class({m.name.GetString(), m.name.GetStringLength()}, classname))
                read_label(find_folded(&m.value, key), out);
    // On and off of a whole number the class reads as flags: each bit has its own tick box.
    if (rb_is_bitmask_key_s3(key))
    {
        out.control = Control::Bits;
        for (unsigned bit = 0; bit < 32; ++bit)
            if (const auto meaning = rb_triggers::spawn_meaning(classname, bit); !meaning.empty())
                out.bits.emplace_back(bit, meaning);
    }
    // A type the parser of the game reads as text keeps its text when the profile only guesses a shape.
    for (const auto &pattern : rb_profile::strings(rb_profile::member(labels, "written_by_tools")))
        out.machine |= wildcard(pattern, key);
    const auto order = keys_for("order", classname), offer = keys_for("offer", classname);
    const auto at = std::find_if(order.begin(), order.end(), [&](const auto &k) { return same(k, key); });
    if (at != order.end())
        out.first = int(at - order.begin());
    const bool offer_row = std::any_of(offer.begin(), offer.end(), [&](const auto &k) { return same(k, key); });
    out.known |= offer_row;
    // Not set, but most objects of the class in the maps of the game set it, and not all to the same value.
    out.offered = !out.machine && (out.shortcut || out.first >= 0 || offer_row || (out.used >= 50 && out.varies > 0));
    return std::make_shared<const KeyInfo>(std::move(out));
}
// Lower is earlier: named order, editor keys of the schema, the rest by how much maps vary them, tool keys last.
auto rank(const KeyInfo &k)
{
    const int group = k.machine ? 3 : k.first >= 0 ? 0 : k.shortcut ? 1 : 2;
    return std::tuple(group, k.first, -k.varies, -k.used);
}
bool stored_by_rut(std::string_view classname, std::string_view key)
{
    return key.starts_with("_resource_") && rb_class_key_rows_s3(classname, key).empty();
}
bool header_key(const Entity &e, std::string_view classname, std::string_view key)
{
    if (rb_is_identity_key_s3(key))
        return true;
    if (rb_is_world_class_s3(classname))
        return false;
    if (key == "targetname" || key == "origin" || key == "angles")
        return true;
    if (!model_entity(e))
        return false;
    return key == "model" || key == "skin" || (key == "modelscale" && scale_kept(classname));
}
} // namespace

std::string words(std::string_view key)
{
    std::string out;
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    for (std::size_t i = 0; i < key.size(); ++i)
    {
        const char c = key[i];
        if (c == '_')
        {
            if (!out.empty() && out.back() != ' ')
                out += ' ';
            continue;
        }
        // A word starts at a capital after a small letter, and at the last capital of a run: "useHDRColor".
        const bool starts = i && upper(c) &&
                            (lower(key[i - 1]) || (upper(key[i - 1]) && i + 1 < key.size() && lower(key[i + 1])));
        const bool run = upper(c) && ((i + 1 < key.size() && upper(key[i + 1])) || (i && upper(key[i - 1]) && !starts));
        if (starts && !out.empty() && out.back() != ' ')
            out += ' ';
        out += run || out.empty() ? c : fold(c);
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    if (!out.empty() && lower(out.front()))
        out.front() = char(out.front() - 'a' + 'A');
    return out.empty() ? std::string(key) : out;
}

std::shared_ptr<const KeyInfo> key_info(std::string_view classname, std::string_view key)
{
    static std::unordered_map<std::string, std::shared_ptr<const KeyInfo>> cache;
    static const void *schema = nullptr;
    if (const void *now = rb_entity_schema_s3().data(); now != schema)
    {
        schema = now;
        cache.clear();
    }
    std::string id(classname);
    (id += '\n') += key;
    auto &slot = cache[id];
    if (!slot)
        slot = make_info(classname, key);
    return slot;
}

std::vector<std::shared_ptr<const KeyInfo>> class_keys(std::string_view classname)
{
    std::vector<std::shared_ptr<const KeyInfo>> out;
    std::set<std::string> seen;
    const auto add = [&](std::string_view key) {
        std::string folded(key);
        std::transform(folded.begin(), folded.end(), folded.begin(), fold);
        if (!key.empty() && !rb_is_identity_key_s3(key) && !stored_by_rut(classname, key) &&
            !rb_is_output_s3(classname, key) && !audio_output_key(key) && seen.insert(std::move(folded)).second)
            out.push_back(key_info(classname, key));
    };
    // The spelling of the maps of the game first: some keys are looked up with case.
    for (const auto *row : rb_class_keys_s3(classname))
        add(row->name);
    for (const auto &key : keys_for("order", classname))
        add(key);
    for (const auto &key : keys_for("offer", classname))
        add(key);
    const auto *cls = find_folded(rb_profile::member(rb_profile_json(use_file), "classes"), classname);
    if (const auto *keys = rb_profile::member(cls, "keys"); keys && keys->IsArray())
        for (const auto &row : keys->GetArray())
            if (row.IsArray() && row.Size() >= 3)
                add(rb_profile::text(row[0]));
    if (const auto *audio = find_audio_entity(classname))
        for (const auto &f : audio->fields)
            add(f.key);
    if (const auto *trigger = find_trigger_class(classname))
        for (const auto &f : trigger->fields)
            add(f.key);
    if (const auto *schema = rb_find_entity_s3(classname))
    {
        for (const auto &f : schema->fields)
            if (f.is_key())
                add(f.name);
        for (const auto &special : rb_entity_semantics_s3().special_keys)
            if (!(special.world_fixed && rb_is_world_class_s3(classname)))
                add(special.name);
    }
    std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return rank(*a) < rank(*b); });
    return out;
}

bool model_entity(const Entity &e)
{
    const auto model = e.property("model");
    return e.brushes.empty() && !model.empty() && model.front() != '*';
}

bool scale_kept(std::string_view classname)
{
    // The static prop lump stores 1 scale per prop, an entity class keeps the key when its datamap declares it.
    return rb_class_is_s3("static_prop", classname) || schema_field(classname, "modelscale");
}

std::set<std::string, std::less<>> form_keys(const Document &doc, const Entity &e)
{
    namespace ms = map_scripts;
    std::set<std::string, std::less<>> out;
    if (!e.property(ms::script_key).empty())
    {
        out.emplace(ms::script_key);
        out.emplace(ms::bind_key);
    }
    if (const auto node = ms::deploy_node(doc, e))
    {
        const auto chosen = e.property(ms::deploy_trigger_key);
        out.emplace(ms::deploy_trigger_key);
        out.emplace(ms::deploy_delay_key);
        if ((chosen.empty() ? node->trigger : chosen) == "button")
            out.emplace(ms::deploy_button_key);
    }
    if (color_lut::graded(e))
        for (const auto *key : {color_lut::base_key, color_lut::slope_key, color_lut::offset_key, color_lut::power_key,
                                color_lut::saturation_key})
            out.emplace(key);
    return out;
}

std::vector<Row> rows(const Entity &e, const std::set<std::string, std::less<>> &forms)
{
    const auto classname = e.property("classname");
    std::vector<Row> out;
    std::vector<std::shared_ptr<const KeyInfo>> info;
    std::set<std::string> header;
    const auto put = [&](std::size_t index, const std::string &key, Place place) {
        out.push_back({index, key, place});
        info.push_back(key_info(classname, key));
    };
    for (std::size_t i = 0; i < e.properties.size(); ++i)
    {
        const auto &key = e.properties[i].first;
        Place place = Place::List;
        // The header shows the first of a repeated key, the one the editor and the game read.
        if (header_key(e, classname, key) && header.insert(key).second)
            place = Place::Header;
        else if (audio_output_key(key) || rb_is_output_s3(classname, key))
            place = Place::Connections;
        else if (forms.contains(key))
            place = Place::Form;
        else if (stored_by_rut(classname, key))
            place = Place::Data;
        put(i, key, place);
    }
    for (const auto &k : class_keys(classname))
        if (k->offered && !header_key(e, classname, k->key) &&
            std::none_of(e.properties.begin(), e.properties.end(), [&](const auto &p) { return same(p.first, k->key); }))
            put(unset, k->key, Place::List);
    std::vector<std::size_t> order(out.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    // Set keys keep their places among the offered ones, so a key does not jump when it is set.
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (out[a].place != out[b].place)
            return out[a].place < out[b].place;
        if (out[a].place != Place::List)
            return out[a].index < out[b].index;
        return rank(*info[a]) < rank(*info[b]);
    });
    std::vector<Row> sorted;
    sorted.reserve(out.size());
    for (const auto i : order)
        sorted.push_back(std::move(out[i]));
    return sorted;
}

std::vector<std::string> shared_keys(std::span<const Entity *const> entities)
{
    std::vector<std::string> out;
    if (entities.empty())
        return out;
    std::set<std::string> classes;
    for (const auto *e : entities)
        classes.insert(e->property("classname"));
    const auto has = [](const Entity &e, std::string_view key) {
        return std::any_of(e.properties.begin(), e.properties.end(), [&](const auto &p) { return p.first == key; });
    };
    const auto consider = [&](const std::string &key) {
        if (std::find(out.begin(), out.end(), key) != out.end())
            return;
        const bool taken = std::all_of(classes.begin(), classes.end(),
                                       [&](const auto &c) { return key_info(c, key)->known; });
        if (taken || std::all_of(entities.begin(), entities.end(), [&](const Entity *e) { return has(*e, key); }))
            out.push_back(key);
    };
    // A key only some of them have still counts when every class takes it.
    std::set<std::string> looked;
    for (const auto *e : entities)
    {
        std::string shape = e->property("classname");
        for (const auto &p : e->properties)
            (shape += '\n') += p.first;
        if (!looked.insert(std::move(shape)).second)
            continue;
        for (const auto &row : rows(*e))
            if (row.place == Place::List)
                consider(row.key);
    }
    const auto first = entities.front()->property("classname");
    std::stable_sort(out.begin(), out.end(), [&](const auto &a, const auto &b) {
        return rank(*key_info(first, a)) < rank(*key_info(first, b));
    });
    return out;
}

std::optional<std::string> shared_value(std::span<const Entity *const> entities, std::string_view key)
{
    if (entities.empty())
        return {};
    auto value = entities.front()->property(key);
    for (const auto *e : entities)
        if (e->property(key) != value)
            return {};
    return value;
}

std::vector<double> numbers(std::string_view value)
{
    std::vector<double> out;
    const char *at = value.data(), *end = at + value.size();
    for (;;)
    {
        while (at != end && (*at == ' ' || *at == '\t'))
            ++at;
        if (at == end)
            return out;
        if (*at == '+')
            ++at;
        double number = 0;
        const auto [next, error] = std::from_chars(at, end, number);
        if (error != std::errc{} || !std::isfinite(number) || (next != end && *next != ' ' && *next != '\t'))
            return {};
        out.push_back(number);
        at = next;
    }
}

bool fits(const KeyInfo &k, std::string_view value)
{
    if (value.empty())
        return true;
    const auto parts = numbers(value);
    const auto whole = [](double v) { return v == std::floor(v) && std::abs(v) <= 9007199254740992.; };
    switch (k.control)
    {
    case Control::Toggle:
        return value == "0" || value == "1";
    case Control::Number:
        return parts.size() == 1;
    case Control::Whole:
        return parts.size() == 1 && whole(parts[0]);
    case Control::Bits:
        return parts.size() == 1 && whole(parts[0]) && parts[0] >= -2147483648. && parts[0] <= 4294967295.;
    case Control::Vector:
        return parts.size() == 3;
    case Control::Colour:
    case Control::ColourLight:
        return (parts.size() == 4 || (k.control == Control::Colour && parts.size() == 3)) &&
               std::all_of(parts.begin(), parts.begin() + 3, [&](double v) { return whole(v) && v >= 0 && v <= 255; });
    default:
        return true;
    }
}

std::string number_text(double v)
{
    char text[64];
    const auto [end, error] = std::to_chars(text, text + sizeof text, v == 0 ? 0. : v);
    std::string out(text, error == std::errc{} ? end : text);
    // The game reads plain decimals everywhere; an exponent is not read by every key.
    if (out.find('e') != out.npos)
    {
        char plain[512];
        const auto [stop, bad] = std::to_chars(plain, plain + sizeof plain, v, std::chars_format::fixed);
        if (bad == std::errc{})
            out.assign(plain, stop);
    }
    return out;
}

std::string rounded(double v, int digits)
{
    char text[512];
    const auto [end, error] = std::to_chars(text, text + sizeof text, v, std::chars_format::fixed, digits);
    if (error != std::errc{})
        return number_text(v);
    std::string out(text, end);
    if (out.find('.') != out.npos)
    {
        while (out.back() == '0')
            out.pop_back();
        if (out.back() == '.')
            out.pop_back();
    }
    return out == "-0" ? "0" : out;
}

std::vector<std::string> profile_problems()
{
    std::vector<std::string> out;
    const auto *labels = rb_profile_json(labels_file), *use = rb_profile_json(use_file);
    if (!labels || rb_profile::text(*labels, "format") != "rut-entity-key-labels")
        return {std::string("profiles/") + labels_file + " is missing or not readable"};
    if (!use || rb_profile::text(*use, "format") != "rut-entity-key-use")
        return {std::string("profiles/") + use_file + " is missing or not readable"};
    const auto check = [&](const Json &keys, const std::string &where) {
        for (const auto &m : keys.GetObject())
        {
            const std::string name = where + m.name.GetString();
            if (rb_profile::text(m.value, "label").empty())
                out.push_back(name + " has no label");
            if (const auto control = rb_profile::text(m.value, "control"); !control.empty() && !named_control(control))
                out.push_back(name + " names the unknown control " + std::string(control));
        }
    };
    if (const auto *keys = rb_profile::member(labels, "keys"); keys && keys->IsObject())
        check(*keys, "");
    else
        out.push_back("keys is missing");
    if (const auto *classes = rb_profile::member(labels, "classes"); classes && classes->IsObject())
        for (const auto &m : classes->GetObject())
            if (m.value.IsObject())
                check(m.value, std::string(m.name.GetString()) + " ");
    for (const char *member : {"order", "offer"})
        if (const auto *list = rb_profile::member(labels, member); list && list->IsArray())
            for (const auto &row : list->GetArray())
                if (rb_profile::strings(rb_profile::member(&row, "classes")).empty() ||
                    rb_profile::strings(rb_profile::member(&row, "keys")).empty())
                    out.push_back(std::string(member) + " has a row without classes or keys");
    return out;
}
} // namespace rsr::map::property_sheet
