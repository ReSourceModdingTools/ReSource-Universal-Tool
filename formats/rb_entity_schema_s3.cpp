#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/map_spawn_markers.hpp"
#include "formats/rb_triggers_profile.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/universal.hpp"
#include "foundation/rb_entity_exe_s3.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <tuple>
#include <deque>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace rsr::map
{

std::filesystem::path rb_profile_path(std::string_view relative)
{
    const std::filesystem::path rel(std::u8string(reinterpret_cast<const char8_t *>(relative.data()), relative.size()));
    return rsr::profile_path(rel);
}

namespace
{
std::unique_ptr<rapidjson::Document> parse_file(const std::filesystem::path &path)
{
    if (path.empty())
        return nullptr;
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return nullptr;
    std::ostringstream text;
    text << file.rdbuf();
    auto doc = std::make_unique<rapidjson::Document>();
    doc->Parse(text.str().c_str());
    if (doc->HasParseError() || !doc->IsObject())
        return nullptr;
    return doc;
}
// Every profile asked for, parsed once and kept for the process.
struct ProfileStore
{
    std::mutex lock;
    std::map<std::string, std::unique_ptr<rapidjson::Document>, std::less<>> cache;
};
ProfileStore &profile_store()
{
    static ProfileStore store;
    return store;
}
} // namespace

const rapidjson::Value *rb_profile_json(std::string_view relative)
{
    auto &store = profile_store();
    std::lock_guard guard(store.lock);
    auto found = store.cache.find(relative);
    if (found == store.cache.end())
        found = store.cache.emplace(std::string(relative), parse_file(rb_profile_path(relative))).first;
    return found->second.get();
}

std::vector<std::string> rb_profile_names()
{
    auto &store = profile_store();
    std::lock_guard guard(store.lock);
    std::vector<std::string> names;
    names.reserve(store.cache.size());
    for (const auto &profile : store.cache)
        names.push_back(profile.first);
    return names;
}

namespace
{

// Bounds-checked profile reads: malformed rows are skipped instead of reaching rapidjson's unchecked accessors.
int compare_names(std::string_view a, std::string_view b) noexcept
{
    const auto fold = [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : static_cast<int>(c);
    };
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
    {
        const int difference = fold(a[i]) - fold(b[i]);
        if (difference)
            return difference;
    }
    return (a.size() > b.size()) - (a.size() < b.size());
}

std::string utf8_name(const std::filesystem::path &path)
{
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

// Entity classes read from the installed game's executable, with the rules of foundation/profiles/rebuild/entity-rules.json.
struct Catalog
{
    std::string error;            // why the class list is empty
    std::filesystem::path game;   // the folder the classes were read from
    std::deque<std::string> text; // stable storage behind every string_view
    std::vector<std::vector<S3EntityField>> fields;
    std::vector<S3EntityClass> classes;
    std::vector<S3SpecialKey> special;
    std::vector<std::string_view> special_names, bitmask, blocked;
    struct Override
    {
        std::string_view declared_by, name;
        S3FieldType type;
    };
    std::vector<Override> overrides;
    std::vector<std::pair<std::string_view, std::string_view>> descriptions;
    struct IconRule
    {
        std::vector<std::string_view> words;
        std::string_view icon;
        bool slash = false;
    };
    std::vector<IconRule> icon_rules;
    std::vector<std::string_view> icon_negations;
    S3EntitySemantics semantics;
    // profile "class_kinds", "class_keys", "class_notes"
    struct Kind
    {
        std::vector<std::string_view> exact, prefixes, contains, kinds, except, native_keys, datamaps;
        int registered{-1}; // -1 any, 0 unregistered only, 1 registered only
    };
    std::unordered_map<std::string_view, Kind> kinds;
    struct Selector
    {
        std::string_view kind;
        std::vector<std::string_view> classes, datamaps;
    };
    struct KeyRow
    {
        Selector on;
        std::vector<S3ClassKey> keys;
    };
    struct NoteRow
    {
        Selector on;
        S3ClassNote note;
        std::vector<std::pair<std::string_view, std::string_view>> when, unless;
    };
    std::deque<KeyRow> key_rows;
    std::deque<NoteRow> note_rows;

    std::vector<std::string_view> keep_all(const rapidjson::Value *v)
    {
        std::vector<std::string_view> out;
        for (auto &s : rb_profile::strings(v))
            out.push_back(keep(s));
        return out;
    }
    Selector selector(const rapidjson::Value &row)
    {
        return {keep(rb_profile::text(row, "kind")), keep_all(rb_profile::member(&row, "classes")),
                keep_all(rb_profile::member(&row, "datamaps"))};
    }
    std::vector<std::pair<std::string_view, std::string_view>> pairs(const rapidjson::Value *v)
    {
        std::vector<std::pair<std::string_view, std::string_view>> out;
        if (v && v->IsArray())
            for (const auto &p : v->GetArray())
                if (p.IsArray() && p.Size() == 2)
                    out.emplace_back(keep(p[0]), keep(p[1]));
        return out;
    }
    void load_kinds(const rapidjson::Value &root)
    {
        if (const auto *table = rb_profile::member(&root, "class_kinds"); table && table->IsObject())
            for (auto it = table->MemberBegin(); it != table->MemberEnd(); ++it)
            {
                const auto &m = *it;
                if (!m.value.IsObject())
                    continue; // "meaning"
                Kind k;
                k.exact = keep_all(rb_profile::member(&m.value, "exact"));
                k.prefixes = keep_all(rb_profile::member(&m.value, "prefixes"));
                k.contains = keep_all(rb_profile::member(&m.value, "contains"));
                k.kinds = keep_all(rb_profile::member(&m.value, "kinds"));
                k.except = keep_all(rb_profile::member(&m.value, "except_kinds"));
                k.native_keys = keep_all(rb_profile::member(&m.value, "native_keys"));
                k.datamaps = keep_all(rb_profile::member(&m.value, "datamaps"));
                if (const auto *r = rb_profile::member(&m.value, "registered"); r && r->IsBool())
                    k.registered = r->GetBool() ? 1 : 0;
                kinds.emplace(keep(std::string_view(m.name.GetString(), m.name.GetStringLength())), std::move(k));
            }
        if (const auto *rows = rb_profile::member(&root, "class_keys"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
            {
                KeyRow out{selector(row), {}};
                S3ClassKey base;
                base.source = keep(rb_profile::text(row, "source"));
                base.hint = keep(rb_profile::text(row, "hint"));
                base.role = keep(rb_profile::text(row, "role"));
                base.value = keep(rb_profile::text(row, "value"));
                auto flag = [&](const char *key, bool fallback) {
                    const auto *b = rb_profile::member(&row, key);
                    return b && b->IsBool() ? b->GetBool() : fallback;
                };
                base.extra = flag("extra", false);
                base.toggle = flag("toggle", false);
                base.shortcut = flag("shortcut", false);
                base.suggest = flag("suggest", true);
                if (const auto *list = rb_profile::member(&row, "keys"); list && list->IsArray())
                    for (const auto &k : list->GetArray())
                    {
                        auto key = base;
                        if (k.IsString())
                            key.name = keep(k);
                        else if (k.IsArray() && k.Size() >= 1)
                        {
                            key.name = keep(k[0]);
                            if (k.Size() >= 2 && k[1].IsUint())
                                key.type = static_cast<S3FieldType>(k[1].GetUint());
                            if (k.Size() >= 3)
                                key.source = keep(k[2]);
                        }
                        else
                            continue;
                        out.keys.push_back(key);
                    }
                key_rows.push_back(std::move(out));
            }
        if (const auto *rows = rb_profile::member(&root, "class_notes"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
            {
                auto &n = note_rows.emplace_back(NoteRow{selector(row),
                                                         {},
                                                         pairs(rb_profile::member(&row, "when")),
                                                         pairs(rb_profile::member(&row, "unless"))});
                n.note.note = keep(rb_profile::text(row, "note"));
                n.note.section = keep(rb_profile::text(row, "section"));
                n.note.when = n.when;
                n.note.unless = n.unless;
            }
    }

    std::string_view keep(std::string_view s) { return text.emplace_back(s); }
    std::string_view keep(const rapidjson::Value &v) { return keep(rb_profile::text(v)); }

    Catalog(const ExeEntityTable &table, std::filesystem::path folder, std::string why)
        : error(std::move(why)), game(std::move(folder))
    {
        if (const auto *doc = rb_profile_json("rebuild/entity-descriptions.json"))
            if (const auto *rows = rb_profile::member(doc, "descriptions"); rows && rows->IsArray())
                for (const auto &row : rows->GetArray())
                    if (row.IsArray() && row.Size() == 2)
                        descriptions.emplace_back(keep(row[0]), keep(row[1]));
        if (const auto *doc = rb_profile_json("rebuild/entity-icons.json"))
        {
            if (const auto *words = rb_profile::member(doc, "negate"))
                icon_negations = keep_all(words);
            if (const auto *rows = rb_profile::member(doc, "rules"); rows && rows->IsArray())
                for (const auto &row : rows->GetArray())
                {
                    const auto *slash = rb_profile::member(&row, "slash");
                    icon_rules.push_back({keep_all(rb_profile::member(&row, "words")),
                                          keep(rb_profile::text(row, "icon")),
                                          slash && slash->IsBool() && slash->GetBool()});
                }
        }

        const auto *doc = rb_profile_json("rebuild/entity-rules.json");
        if (!doc)
        {
            return;
        }
        const rapidjson::Value &root = *doc;
        semantics.build_id = keep(table.build_id);
        std::vector<std::vector<S3EntityField>> own(table.maps.size());
        std::vector<std::string_view> names;
        for (std::size_t i = 0; i < table.maps.size(); ++i)
        {
            names.push_back(keep(table.maps[i].name));
            for (const auto &f : table.maps[i].fields)
            {
                S3EntityField field{keep(f.name), keep(f.member), keep(f.declared_by),
                                    static_cast<S3FieldType>(f.type), f.flags, f.descriptor};
                if (f.default_value)
                {
                    field.default_value = keep(*f.default_value);
                    field.constructor_va = f.constructor;
                }
                own[i].push_back(field);
            }
        }
        // Derived first, then each base map up the parent chain, which visits every map at most once.
        fields.resize(own.size());
        for (std::size_t i = 0; i < own.size(); ++i)
        {
            std::size_t steps = 0;
            for (int j = int(i); j >= 0 && steps++ < own.size(); j = table.maps[std::size_t(j)].parent)
                fields[i].insert(fields[i].end(), own[std::size_t(j)].begin(), own[std::size_t(j)].end());
        }
        for (const auto &f : table.factories)
            classes.push_back({keep(f.classname), keep(f.native_class), names[f.map], f.registration,
                               table.maps[f.map].address, fields[f.map]});
        std::stable_sort(classes.begin(), classes.end(),
                         [](const auto &a, const auto &b) { return compare_names(a.classname, b.classname) < 0; });

        if (const auto *rows = rb_profile::member(&root, "special_keys"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
            {
                S3SpecialKey key{keep(rb_profile::text(row, "name"))};
                if (const auto *t = rb_profile::member(&row, "type"); t && t->IsUint())
                    key.type = static_cast<S3FieldType>(t->GetUint());
                if (const auto *b = rb_profile::member(&row, "world_fixed"))
                    key.world_fixed = b->IsTrue();
                if (const auto *b = rb_profile::member(&row, "position"))
                    key.position = b->IsTrue();
                if (const auto *t = rb_profile::member(&row, "editor_type"); t && t->IsUint())
                    key.editor_type = static_cast<S3FieldType>(t->GetUint());
                if (const auto *b = rb_profile::member(&row, "server_only"))
                    key.server_only = b->IsTrue();
                special.push_back(key);
            }
        for (const auto &key : special)
            special_names.push_back(key.name);
        for (auto &s : rb_profile::strings(rb_profile::member(&root, "bitmask_keys")))
            bitmask.push_back(keep(s));
        for (auto &s : rb_profile::strings(rb_profile::member(&root, "map_output_blocked_inputs")))
            blocked.push_back(keep(s));
        if (const auto *rows = rb_profile::member(&root, "type_overrides"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                if (const auto *t = rb_profile::member(&row, "type"); t && t->IsUint())
                    overrides.push_back({keep(rb_profile::text(row, "declared_by")),
                                         keep(rb_profile::text(row, "name")), static_cast<S3FieldType>(t->GetUint())});
        if (const auto *link = rb_profile::member(&root, "link_key"))
        {
            semantics.link.prefix = keep(rb_profile::text(*link, "prefix"));
            semantics.link.suffix_charset = keep(rb_profile::text(*link, "suffix_charset"));
            semantics.link.max_key_bytes = static_cast<std::size_t>(rb_profile::real(*link, "max_key_bytes", 0));
            semantics.link.value_max_hex_digits =
                static_cast<std::size_t>(rb_profile::real(*link, "value_max_hex_digits", 0));
        }
        semantics.identity_key = keep(rb_profile::text(root, "identity_key"));
        semantics.world_class = keep(rb_profile::text(root, "world_class"));
        semantics.special_keys = special;
        semantics.bitmask_keys = bitmask;
        semantics.map_output_blocked_inputs = blocked;
        load_kinds(root);
    }
};

ExeDatamapLayout exe_layout()
{
    const auto *rules = rb_profile_json("rebuild/entity-rules.json");
    const auto *layout = rules ? rb_profile::member(rules, "exe_layout") : nullptr;
    const auto at = [&](const char *key) {
        const auto *v = layout ? rb_profile::member(layout, key) : nullptr;
        if (!v || !v->IsUint())
            throw std::runtime_error("foundation/profiles/rebuild/entity-rules.json is missing or damaged. Reinstall the tool.");
        return v->GetUint();
    };
    ExeDatamapLayout l;
    l.stride = at("stride"), l.type = at("type"), l.member = at("member"), l.offset = at("offset");
    l.count = at("count"), l.flags = at("flags"), l.name = at("name"), l.embedded = at("embedded");
    l.map_fields = at("map_fields"), l.map_count = at("map_count"), l.map_name = at("map_name");
    l.map_size = at("map_size"), l.map_base = at("map_base");
    l.named_flags = at("named_flags"), l.embedded_type = at("embedded_type");
    return l;
}

using ExeStamp = std::tuple<std::filesystem::path, std::filesystem::file_time_type, std::uintmax_t>;
std::vector<ExeStamp> programs_in(const std::filesystem::path &folder)
{
    std::vector<ExeStamp> out;
    std::error_code ec;
    if (!folder.empty())
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code e;
            if (compare_names(utf8_name(it->path().extension()), ".exe") == 0 && it->is_regular_file(e))
                out.emplace_back(it->path(), it->last_write_time(e), it->file_size(e));
        }
    std::sort(out.begin(), out.end());
    return out;
}

// The classes of the installed game. Its program is recognised by the class table inside it, never by a name: the saved game
// folder is tried first, then every install found on this PC. Read again when the saved folder or its programs change;
// earlier tables stay alive because callers keep views into them.
const Catalog &catalog()
{
    static std::mutex lock;
    static std::vector<std::unique_ptr<const Catalog>> kept;
    static std::map<ExeStamp, ExeEntityTable> read;
    static std::vector<ExeStamp> saved_programs;
    static std::filesystem::path saved_folder;
    static std::atomic<const Catalog *> current{};
    static std::atomic<ULONGLONG> checked{};
    const auto fresh = [&]() -> const Catalog * {
        const auto *table = current.load();
        return table && GetTickCount64() - checked.load() < 1000 ? table : nullptr;
    };
    if (const auto *table = fresh())
        return *table;
    std::lock_guard guard(lock);
    if (const auto *table = fresh())
        return *table;
    const auto folder = environment_game_folder();
    const auto programs = programs_in(folder);
    if (const auto *table = current.load(); table && folder == saved_folder && programs == saved_programs)
    {
        checked = GetTickCount64();
        return *table;
    }
    std::string why;
    std::filesystem::path game;
    const auto best = [&](const std::filesystem::path &in, const std::vector<ExeStamp> &list) {
        const ExeEntityTable *out = nullptr;
        for (const auto &program : list)
        {
            auto found = read.find(program);
            if (found == read.end())
            {
                ExeEntityTable table;
                try
                {
                    table = read_exe_entities(std::get<0>(program), exe_layout());
                }
                catch (const std::exception &e)
                {
                    why = e.what();
                }
                found = read.emplace(program, std::move(table)).first;
            }
            if (!found->second.factories.empty() && (!out || found->second.factories.size() > out->factories.size()))
                out = &found->second;
        }
        if (out)
            game = in;
        return out;
    };
    const auto *table = best(folder, programs);
    if (!table)
        for (const auto &name : universal_game_candidates())
        {
            const auto in = normalize_game_install(std::filesystem::path(std::u8string(name.begin(), name.end())));
            if ((table = best(in, programs_in(in))) != nullptr)
                break;
        }
    static const ExeEntityTable none;
    std::string text;
    if (!table)
        text = game_folder_missing_text() +
               (why.empty() ? std::string{} : "\n" + why);
    kept.push_back(std::make_unique<const Catalog>(table ? *table : none, game, std::move(text)));
    current = kept.back().get();
    saved_folder = folder;
    saved_programs = programs;
    checked = GetTickCount64();
    return *kept.back();
}

bool contains(std::span<const std::string_view> list, std::string_view key)
{
    return std::find(list.begin(), list.end(), key) != list.end();
}
} // namespace

std::string_view rb_entity_description_s3(std::string_view classname)
{
    for (const auto &[name, text] : catalog().descriptions)
        if (compare_names(name, classname) == 0)
            return text;
    return {};
}

S3EntityIcon rb_entity_icon_s3(std::string_view classname)
{
    // Classnames split into words at '_'; the first rule (profile order) naming any word wins.
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at <= classname.size();)
    {
        const auto cut = std::min(classname.find('_', at), classname.size());
        if (cut > at)
            words.push_back(classname.substr(at, cut - at));
        at = cut + 1;
    }
    auto has = [&](std::span<const std::string_view> list) {
        for (auto w : words)
            for (auto l : list)
                if (compare_names(w, l) == 0)
                    return true;
        return false;
    };
    const auto &c = catalog();
    for (const auto &rule : c.icon_rules)
        if (has(rule.words))
            return {rule.icon, rule.slash || has(c.icon_negations)};
    return {};
}

std::span<const S3EntityClass> rb_entity_schema_s3()
{
    return catalog().classes;
}

std::string_view rb_entity_schema_error_s3()
{
    return catalog().error;
}

bool rb_entity_game_in_s3(const std::filesystem::path &folder)
{
    for (const auto &program : programs_in(normalize_game_install(folder)))
        try
        {
            if (!read_exe_entities(std::get<0>(program), exe_layout()).factories.empty())
                return true;
        }
        catch (const std::exception &)
        {
            // Not the game's program; the folder may hold another one.
        }
    return false;
}

const std::filesystem::path &rb_entity_game_folder_s3()
{
    return catalog().game;
}

const S3EntityClass *rb_find_entity_s3(std::string_view classname)
{
    const auto classes = rb_entity_schema_s3();
    const auto found = std::lower_bound(
        classes.begin(), classes.end(), classname,
        [](const S3EntityClass &entry, std::string_view key) { return compare_names(entry.classname, key) < 0; });
    if (found == classes.end() || compare_names(found->classname, classname) != 0)
        return nullptr;
    return &*found;
}

bool rb_is_output_s3(std::string_view classname, std::string_view key)
{
    if (const auto *cls = rb_find_entity_s3(classname))
        for (const auto &field : cls->fields)
            if (field.is_output() && compare_names(field.name, key) == 0)
                return true;
    return false;
}

std::span<const std::string_view> rb_entity_special_keys_s3() noexcept
{
    return catalog().special_names;
}

const S3EntitySemantics &rb_entity_semantics_s3()
{
    return catalog().semantics;
}

S3FieldType rb_field_type_s3(const S3EntityField &field)
{
    for (const auto &o : catalog().overrides)
        if (o.name == field.name && o.declared_by == field.declared_by)
            return o.type;
    return field.type;
}

const S3SpecialKey *rb_special_key_s3(std::string_view key)
{
    for (const auto &k : catalog().special)
        if (k.name == key)
            return &k;
    return nullptr;
}

bool rb_is_bitmask_key_s3(std::string_view key)
{
    return contains(catalog().bitmask, key);
}
bool rb_is_world_class_s3(std::string_view classname)
{
    const auto world = catalog().semantics.world_class;
    return !world.empty() && classname == world;
}
bool rb_is_identity_key_s3(std::string_view key)
{
    const auto id = catalog().semantics.identity_key;
    return !id.empty() && key == id;
}
bool rb_is_position_key_s3(std::string_view key)
{
    const auto *k = rb_special_key_s3(key);
    return k && k->position;
}
bool rb_map_output_blocked_s3(std::string_view input)
{
    return contains(catalog().blocked, input);
}

namespace
{
bool starts_with_name(std::string_view name, std::string_view prefix)
{
    return name.size() >= prefix.size() && compare_names(name.substr(0, prefix.size()), prefix) == 0;
}
bool contains_name(std::string_view name, std::string_view part)
{
    if (part.size() > name.size())
        return false;
    for (std::size_t i = 0; i + part.size() <= name.size(); ++i)
        if (compare_names(name.substr(i, part.size()), part) == 0)
            return true;
    return false;
}
bool kind_matches(std::string_view kind, std::string_view classname, int depth)
{
    const auto &c = catalog();
    const auto found = c.kinds.find(kind);
    // Kinds reference other kinds; the profile's own kind count bounds a valid chain.
    if (found == c.kinds.end() || depth > static_cast<int>(c.kinds.size()))
        return false;
    const auto &k = found->second;
    const S3EntityClass *registered = nullptr;
    bool looked = false;
    auto schema = [&] {
        if (!looked)
        {
            registered = rb_find_entity_s3(classname);
            looked = true;
        }
        return registered;
    };
    for (auto e : k.except)
        if (kind_matches(e, classname, depth + 1))
            return false;
    if (k.registered >= 0 && (schema() != nullptr) != (k.registered == 1))
        return false;
    const bool positive = !k.exact.empty() || !k.prefixes.empty() || !k.contains.empty() || !k.kinds.empty() ||
                          !k.native_keys.empty() || !k.datamaps.empty();
    if (!positive)
        return k.registered >= 0;
    for (auto n : k.exact)
        if (compare_names(n, classname) == 0)
            return true;
    for (auto p : k.prefixes)
        if (starts_with_name(classname, p))
            return true;
    for (auto p : k.contains)
        if (contains_name(classname, p))
            return true;
    for (auto sub : k.kinds)
        if (kind_matches(sub, classname, depth + 1))
            return true;
    if (const auto *cls = schema())
    {
        for (auto d : k.datamaps)
            if (cls->datamap == d)
                return true;
        for (auto key : k.native_keys)
            for (const auto &f : cls->fields)
                if (f.is_key() && f.name == key)
                    return true;
    }
    return false;
}
bool selected_by(const Catalog::Selector &on, std::string_view classname)
{
    for (auto n : on.classes)
        if (compare_names(n, classname) == 0)
            return true;
    if (!on.datamaps.empty())
        if (const auto *cls = rb_find_entity_s3(classname))
            for (auto d : on.datamaps)
                if (cls->datamap == d)
                    return true;
    return !on.kind.empty() && kind_matches(on.kind, classname, 0);
}
} // namespace

bool rb_class_is_s3(std::string_view kind, std::string_view classname)
{
    return kind_matches(kind, classname, 0);
}
std::span<const std::string_view> rb_class_names_s3(std::string_view kind)
{
    const auto &c = catalog();
    const auto found = c.kinds.find(kind);
    if (found == c.kinds.end())
        return {};
    return found->second.exact;
}
std::string_view rb_class_of_kind_s3(std::string_view kind)
{
    const auto names = rb_class_names_s3(kind);
    return names.empty() ? std::string_view{} : names.front();
}
std::vector<const S3ClassKey *> rb_class_keys_s3(std::string_view classname)
{
    std::vector<const S3ClassKey *> out;
    for (const auto &row : catalog().key_rows)
        if (selected_by(row.on, classname))
            for (const auto &k : row.keys)
                out.push_back(&k);
    return out;
}
std::vector<const S3ClassKey *> rb_class_key_rows_s3(std::string_view classname, std::string_view key)
{
    std::vector<const S3ClassKey *> out;
    for (const auto *k : rb_class_keys_s3(classname))
        if (k->name == key)
            out.push_back(k);
    return out;
}
std::string_view rb_class_role_key_s3(std::string_view classname, std::string_view role)
{
    for (const auto *k : rb_class_keys_s3(classname))
        if (k->role == role)
            return k->name;
    return {};
}
std::vector<std::pair<std::string_view, std::string_view>> rb_class_placement_keys_s3(std::string_view classname)
{
    std::vector<std::pair<std::string_view, std::string_view>> out;
    for (const auto *k : rb_class_keys_s3(classname))
        if (!k->value.empty())
            out.emplace_back(k->name, k->value);
    return out;
}
std::vector<const S3ClassNote *> rb_class_notes_s3(std::string_view classname, std::string_view section)
{
    std::vector<const S3ClassNote *> out;
    for (const auto &row : catalog().note_rows)
        if (row.note.section == section && selected_by(row.on, classname))
            out.push_back(&row.note);
    return out;
}

} // namespace rsr::map

// Profile singletons: one definition here, so their loaders are compiled in this translation unit only.
namespace rsr::map::rb_triggers
{
const TriggerProfile &trigger_profile()
{
    static const TriggerProfile profile;
    return profile;
}
} // namespace rsr::map::rb_triggers

namespace rsr::map::spawn_markers
{
const Profile &profile()
{
    static const Profile loaded = load_spawn_marker_profile();
    return loaded;
}
} // namespace rsr::map::spawn_markers
