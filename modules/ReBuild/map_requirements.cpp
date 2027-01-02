#include "formats/map_requirements.hpp"
#include "formats/animation_preview.hpp"
#include "formats/asset_locator.hpp"
#include "formats/rpak.hpp"
#include "foundation/core.hpp"
#include "foundation/game_session.hpp"
#include "foundation/guid.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/map_guard_duty.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/map_material_names.hpp"
#include "formats/material.hpp"
#include "modules/ReAudition/map_audio_sources.hpp"
#include "formats/map_audio_entities.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "modules/ReBuild/map_reference_exhibits.hpp"
#include "modules/ReBuild/map_spawn_profile.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <chrono>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <optional>
#include <sstream>
#include <cstring>
#include <thread>
#include <windows.h>
#include <unordered_map>
#include <unordered_set>
namespace rsr::map
{
namespace
{
constexpr std::string_view profile_name = "rebuild/map-requirements.json";
const Entity *world_of(const Document &document)
{
    const auto at = std::find_if(document.entities.begin(), document.entities.end(),
                                 [](const Entity &e) { return rb_is_world_class_s3(e.property("classname")); });
    return at == document.entities.end() ? nullptr : &*at;
}
std::string npc_class(const Entity &e)
{
    for (const char *key : {"classname", "spawnclass"}) // the NPC itself, or what a spawner makes
        if (auto name = e.property(key); npc_actor_class(name))
            return name;
    return {};
}
void replace_all(std::string &text, std::string_view what, const std::string &with)
{
    for (std::size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += with.size())
        text.replace(at, what.size(), with);
}
// The parts 1 requirement affects.
struct Affected
{
    std::size_t count{};
    ObjectId first{};
    std::set<std::string> names;
    void add(ObjectId id, const std::string &name, std::size_t uses = 1)
    {
        if (!count)
            first = id;
        count += uses;
        const auto cut = name.find_last_of("/\\");
        auto shown = cut == std::string::npos ? name : name.substr(cut + 1);
        names.insert(shown.substr(0, shown.find('.')));
    }
};
// The form the asset index compares names in.
std::string asset_key(std::string name)
{
    name = rsr::lower(std::move(name));
    std::replace(name.begin(), name.end(), '\\', '/');
    return name;
}
std::string file_part(const std::string &name)
{
    return name.substr(name.find_last_of('/') + 1);
}
MapRequirement fill(const rapidjson::Value &rule, const Affected &a, const std::string &mod = {})
{
    MapRequirement out;
    out.id = rb_profile::text(rule, "id");
    out.need = rb_profile::text(rule, "need");
    out.affects = rb_profile::text(rule, "affects");
    out.object = a.first;
    const auto *basic = rb_profile::member(&rule, "basic");
    out.basic = basic && basic->IsBool() && basic->GetBool();
    std::string names, count = std::to_string(a.count);
    for (const auto &n : a.names)
        names += (names.empty() ? "" : ", ") + n;
    if (const auto *unit = rb_profile::member(&rule, "unit"); unit && unit->IsArray() && unit->Size() == 2)
        count += " " + std::string(rb_profile::text((*unit)[a.count == 1 ? 0 : 1]));
    for (auto *text : {&out.need, &out.affects})
    {
        replace_all(*text, "{count}", count);
        replace_all(*text, "{names}", names);
        replace_all(*text, "{mod}", mod);
    }
    return out;
}
std::string mod_title(const std::filesystem::path &mod)
{
    const auto name = rsr::game::vdf_value(mod / "mod.vdf", "name");
    return name.empty() ? path_text(mod.filename()) : name;
}
std::vector<std::string> strings_of(const rapidjson::Value &rule, const char *key)
{
    std::vector<std::string> out;
    if (const auto *list = rb_profile::member(&rule, key); list && list->IsArray())
        for (const auto &v : list->GetArray())
            if (const auto text = rb_profile::text(v); !text.empty())
                out.emplace_back(text);
    return out;
}
// NPCs whose target or editor link is an entity of one of the classes.
Affected npcs_that_target(const Document &document, const std::vector<std::string> &classes)
{
    std::set<std::string> names, guids;
    for (const auto &e : document.entities)
        if (std::find(classes.begin(), classes.end(), e.property("classname")) != classes.end())
        {
            names.insert(rsr::lower(e.property("targetname")));
            guids.insert(rsr::lower(e.property("link_guid")));
        }
    names.erase("");
    guids.erase("");
    Affected out;
    for (const auto &e : document.entities)
    {
        const auto cls = npc_class(e);
        if (cls.empty())
            continue;
        const bool hit = std::any_of(e.properties.begin(), e.properties.end(), [&](const auto &p) {
            return (p.first == "target" && names.contains(rsr::lower(p.second))) ||
                   (p.first.starts_with("link_to_guid_") && guids.contains(rsr::lower(p.second)));
        });
        if (hit)
            out.add(e.id, cls);
    }
    return out;
}
}
// Waits for the game's AI settings and asset index. False without an index: nothing can be said about a model then.
static bool installed_game_read(const std::atomic_bool *cancel)
{
    for (std::string why;;)
    {
        const auto index = installed_asset_index(&why);
        if (npc_game_data() && (index || !why.empty()))
            return bool(index);
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Map build cancelled before publication");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
ModelSourceLookup installed_model_sources(const std::atomic_bool *cancel, std::string map)
{
    return [cancel, map = std::move(map)](const std::string &model) -> std::optional<NpcAssetSource> {
        if (!installed_game_read(cancel))
            return {};
        return npc_asset_source(model, map);
    };
}
std::set<std::string> script_models_to_carry(const Document &document, const ModelSourceLookup &lookup)
{
    std::set<std::string> out;
    auto names = map_scripts::scene_models(document);
    names.merge(map_scripts::plain_script_models(document));
    for (const auto &name : names)
        if (const auto source = lookup ? lookup(name) : std::nullopt;
            source && source->installed && (!source->loaded || !source->mods.empty()))
            out.insert(asset_key(name));
    return out;
}
namespace
{
// What the enabled mods put over the game beside packages: text settings by relative path, and sound banks.
struct ModExtras
{
    struct Text
    {
        std::string folder, mod; // folder below scripts, title of the mod
        bool game{};             // the game has the same file
    };
    std::map<std::string, std::vector<Text>> texts;            // by lower-case file stem
    std::map<std::uint64_t, std::set<std::string>> sounds;     // event id to mod titles; only what the game lacks
    std::set<std::uint64_t> game_sounds;
};
ModExtras read_mod_extras(const std::string &own_mod, std::vector<std::string> &problems, const std::atomic_bool *cancel)
{
    namespace fs = std::filesystem;
    ModExtras out;
    const auto data = npc_game_data();
    const auto *root = rb_profile_json("rebuild/npc-game-data.json");
    const auto *rule = root ? rb_profile::member(root, "aisettings") : nullptr;
    if (!data || data->game.empty() || !rule)
        return out;
    std::vector<fs::path> game_folders;
    for (const auto &sub : strings_of(*rule, "search"))
        game_folders.push_back(sub.empty() ? data->game : data->game / fs::path(sub));
    for (const auto &[id, banks] : index_game_audio_events().index.matches)
        out.game_sounds.insert(id);
    std::error_code ec;
    std::vector<fs::path> mods;
    for (fs::directory_iterator at(data->game / "mods", fs::directory_options::skip_permission_denied, ec), end;
         !ec && at != end; at.increment(ec))
        mods.push_back(at->path());
    std::sort(mods.begin(), mods.end());
    for (const auto &mod : mods)
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Map build cancelled before publication");
        const auto id = rsr::game::vdf_value(mod / "mod.vdf", "id");
        if (id.empty() || id == own_mod || rsr::game::vdf_value(mod.parent_path() / "mods.vdf", id) == "0")
            continue;
        const auto title = mod_title(mod);
        for (const auto &sub : strings_of(*rule, "mod_search"))
        {
            const auto base = mod / fs::path(sub);
            std::error_code skip;
            for (fs::recursive_directory_iterator at(base, fs::directory_options::skip_permission_denied, skip), end;
                 !skip && at != end; at.increment(skip))
            {
                const auto relative = at->path().lexically_relative(base);
                if (rsr::lower(path_text(at->path().extension())) != ".txt" || !relative.has_parent_path())
                    continue;
                const bool game = std::any_of(game_folders.begin(), game_folders.end(), [&](const fs::path &f) {
                    std::error_code none;
                    return fs::is_regular_file(f / relative, none);
                });
                out.texts[rsr::lower(path_text(at->path().stem()))].push_back(
                    {path_text(relative.parent_path().generic_wstring()), title, game});
            }
        }
        std::error_code skip;
        for (fs::recursive_directory_iterator at(mod / "audio", fs::directory_options::skip_permission_denied, skip), end;
             !skip && at != end; at.increment(skip))
            if (rsr::lower(path_text(at->path().extension())) == ".mbnk")
                try
                {
                    sound_script::Results bank;
                    sound_script::index_bank(at->path(), bank);
                    for (const auto &[event, banks] : bank.matches)
                        if (!out.game_sounds.contains(event))
                            out.sounds[event].insert(title);
                }
                catch (const std::exception &e)
                {
                    problems.push_back("The sounds of the mod " + title + " could not be read, so the map's use of them is "
                                       "not listed: " + e.what());
                }
    }
    return out;
}
}
std::vector<OutsideAsset> collect_outside_assets(const Document &document, const std::vector<map_scripts::File> &scripts,
                                                 const std::set<std::string> &packed, std::string_view map,
                                                 const ModelSourceLookup &lookup, std::vector<std::string> &problems,
                                                 const std::atomic_bool *cancel)
{
    std::vector<OutsideAsset> out;
    struct Use
    {
        std::string shown;
        std::set<std::string> where;
        ObjectId object{};
        bool asset{}; // a script writes it as an asset ($"..."), so it is the name of 1 for certain
    };
    std::map<std::string, Use> used;
    const auto add = [&](const std::string &name, std::string where, ObjectId object, bool asset = false) {
        if (name.empty() || name.front() == '*')
            return;
        auto &use = used[asset_key(name)];
        if (use.shown.empty())
            use = {name, {}, object, asset};
        use.where.insert(std::move(where));
        use.asset |= asset;
    };
    for (const auto &e : document.entities)
        for (const auto &[key, value] : e.properties)
            add(value, e.property("classname") + "." + key, e.id);
    for (const auto &file : scripts)
        for (const auto &literal : map_scripts::script_literals(file.text))
            add(literal, path_text(std::filesystem::path(file.path).filename()), {},
                file.text.find("$\"" + literal + "\"") != file.text.npos);
    const auto own_mod = bsp::default_map_mod_id(map);
    const auto extras = read_mod_extras(own_mod, problems, cancel);
    const auto index = installed_asset_index();
    const auto &materials = map_material_names();
    std::set<std::string> files; // file names of what the map or the game delivers
    for (const auto &name : packed)
        files.insert(file_part(name));
    for (const auto &[key, use] : used)
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Map build cancelled before publication");
        if (packed.contains(key))
            continue;
        OutsideAsset found{{}, use.shown, {use.where.begin(), use.where.end()}, {}, {}, use.object};
        // A material is named without its folder and shader family.
        std::vector<std::string> names{key};
        if (key.find('/') != key.npos && key.find('.') == key.npos)
            for (const auto &family : material_shader_families())
                names.push_back(asset_key(materials.packed_path(materials.source_key(key), family.code)));
        if (std::any_of(names.begin(), names.end(), [&](const std::string &n) { return packed.contains(n); }))
            continue;
        // The engine finds what a script writes as an asset by the GUID of that text; its package can list another name.
        if (use.asset && index)
            for (const auto &candidate : index->find_guid(string_to_guid(key)).candidates)
                names.push_back(candidate.name);
        bool game = false, known = false;
        std::set<std::string> titles;
        for (const auto &name : names)
        {
            const auto source = lookup ? lookup(name) : std::nullopt;
            if (!source || !source->installed)
                continue;
            game |= source->loaded && source->mods.empty();
            std::filesystem::path holder;
            if (index)
                for (const auto &candidate : index->find_name(name).candidates)
                {
                    const auto mod = candidate.source.package.parent_path().parent_path().parent_path();
                    if (rsr::game::vdf_value(mod / "mod.vdf", "id") == own_mod)
                        continue; // an earlier build of this map
                    holder = candidate.source.package;
                    if (found.type.empty())
                        found.type = candidate.type;
                    break;
                }
            for (const auto &mod : source->mods)
                if (rsr::game::vdf_value(mod / "mod.vdf", "id") != own_mod)
                    titles.insert(mod_title(mod));
            if (found.package.empty())
                found.package = path_text(holder.filename());
            known |= !titles.empty() || !holder.empty();
        }
        if (game)
        {
            files.insert(file_part(key));
            continue;
        }
        if (!known)
        {
            if (const auto text = extras.texts.find(key); text != extras.texts.end())
            {
                if (std::any_of(text->second.begin(), text->second.end(), [](const auto &t) { return t.game; }))
                    continue;
                for (const auto &t : text->second)
                {
                    found.type = t.folder;
                    titles.insert(t.mod);
                }
            }
            else if (const auto sound = extras.sounds.find(point_audio::sound_id(use.shown)); sound != extras.sounds.end())
            {
                found.type = "sound";
                titles = sound->second;
            }
            else if (key.ends_with(".rmdl"))
                found.type = "mdl_";
            else if (use.asset)
                found.type = "asset";
            else
                continue; // no asset name, or an alternative that this install has no copy of
        }
        found.mods.assign(titles.begin(), titles.end());
        if (!found.mods.empty())
            found.package.clear();
        out.push_back(std::move(found));
    }
    // A scene lists a sequence under every path it may have, and takes the first one its model has. The engine finds a
    // sequence by its file name too, so 1 delivered path is enough.
    std::erase_if(out, [&](const OutsideAsset &a) { return a.type == "aseq" && files.contains(file_part(asset_key(a.name))); });
    return out;
}
std::string outside_assets_json(const std::vector<OutsideAsset> &assets)
{
    const auto list = [](const std::vector<std::string> &values) {
        std::string out = "[";
        for (const auto &v : values)
            out += (out.size() > 1 ? "," : "") + json_string(v);
        return out + "]";
    };
    std::string out = "[";
    for (const auto &a : assets)
        out += std::string(out.size() > 1 ? "," : "") + "{\"type\":" + json_string(a.type) + ",\"name\":" +
               json_string(a.name) + ",\"used_in\":" + list(a.used_in) + ",\"mods\":" + list(a.mods) +
               ",\"package\":" + json_string(a.package) + "}";
    return out + "]";
}
NpcModelLookup installed_npc_models(const std::atomic_bool *cancel, std::string map)
{
    return [cancel, map = std::move(map)](const Entity &e) -> NpcModelUse {
        const auto cls = npc_class(e);
        if (cls.empty() || !installed_game_read(cancel))
            return {};
        std::string settings;
        if (const auto *root = rb_profile_json("rebuild/npc-game-data.json"))
            if (const auto *rule = rb_profile::member(root, "aisettings"))
                for (const auto &key : strings_of(*rule, "select_keys"))
                    if (settings = e.property(key); !settings.empty())
                        break;
        NpcModelUse out{npc_model(cls, settings), {}, npc_in_game(cls, settings) ? "" : settings.empty() ? cls : settings};
        if (!out.model.empty())
            out.source = npc_asset_source(out.model, map);
        return out;
    };
}
namespace
{
constexpr std::string_view model_slots_name = "rebuild/model-slots.json";
const rapidjson::Value &model_slots_profile()
{
    const auto *root = rb_profile_json(model_slots_name);
    if (!root || !root->IsObject())
        throw std::runtime_error("profiles/" + std::string(model_slots_name) + " is missing or cannot be read");
    return *root;
}
std::size_t model_slots_number(const char *key)
{
    const auto *value = rb_profile::member(&model_slots_profile(), key);
    if (!value || !value->IsUint64())
        throw std::runtime_error("profiles/" + std::string(model_slots_name) + " has no number " + key);
    return value->GetUint64();
}
std::string code_bytes(std::string_view hex)
{
    std::string out;
    std::istringstream in{std::string(hex)};
    for (unsigned b; in >> std::hex >> b;)
        out += char(b);
    return out;
}
// The size a program gives its table of models; nothing when it has no such table.
std::optional<std::size_t> model_table_size(std::string_view file)
{
    const auto &rules = model_slots_profile();
    const auto at = [&](std::size_t offset, auto value) {
        if (offset > file.size() || sizeof(value) > file.size() - offset)
            throw std::out_of_range("program");
        std::memcpy(&value, file.data() + offset, sizeof(value));
        return value;
    };
    try
    {
        const auto pe = at(0x3c, std::uint32_t{});
        if (at(0, std::uint16_t{}) != IMAGE_DOS_SIGNATURE || at(pe, std::uint32_t{}) != IMAGE_NT_SIGNATURE)
            return {};
        const auto head = at(pe + 4, IMAGE_FILE_HEADER{});
        std::vector<IMAGE_SECTION_HEADER> sections;
        for (std::size_t i = 0; i < head.NumberOfSections; ++i)
            sections.push_back(at(pe + 4 + sizeof(head) + head.SizeOfOptionalHeader + i * sizeof(IMAGE_SECTION_HEADER),
                                  IMAGE_SECTION_HEADER{}));
        const auto part = [&](const IMAGE_SECTION_HEADER &s) {
            return s.PointerToRawData < file.size() ? file.substr(s.PointerToRawData, s.SizeOfRawData) : std::string_view{};
        };
        const auto name = std::string(1, '\0').append(rb_profile::text(rules, "table")).append(1, '\0');
        std::set<std::uint64_t> names; // where the program keeps the name
        for (const auto &s : sections)
            for (std::size_t f = 0; (f = part(s).find(name, f)) != std::string_view::npos; ++f)
                names.insert(s.VirtualAddress + f + 1);
        const auto address = code_bytes(rb_profile::text(rules, "address")), number = code_bytes(rb_profile::text(rules, "number"));
        for (const auto &s : sections)
            if (s.Characteristics & IMAGE_SCN_MEM_EXECUTE && !names.empty())
                for (std::size_t f = 0; (f = part(s).find(address, f)) != std::string_view::npos; ++f)
                {
                    const auto next = f + address.size() + 4;
                    const auto raw = s.PointerToRawData + next;
                    if (!names.contains(std::uint64_t(s.VirtualAddress) + next + at(raw - 4, std::int32_t{})))
                        continue;
                    if (const auto n = file.substr(raw, model_slots_number("within")).find(number); n != std::string_view::npos)
                        return at(raw + n + number.size(), std::uint32_t{});
                }
    }
    catch (const std::out_of_range &) // no whole program
    {
    }
    return {};
}
}
ModelSlots installed_model_slots(const std::filesystem::path &game)
{
    ModelSlots out{model_slots_number("storage"), model_slots_number("game"), false};
    std::error_code ec;
    for (std::filesystem::directory_iterator it(game, ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code e;
        if (asset_key(path_text(it->path().extension(), false)) != ".exe" || !it->is_regular_file(e))
            continue;
        const auto bytes = read_file(it->path());
        if (const auto size = model_table_size({reinterpret_cast<const char *>(bytes.data()), bytes.size()}))
            out.limit = (std::min)(out.limit, *size), out.read = true;
    }
    return out;
}
std::size_t count_map_models(std::size_t brush_models, std::span<const std::string_view> texts)
{
    constexpr std::string_view kind = ".rmdl";
    std::set<std::string> names;
    for (const auto text : texts)
        for (std::size_t end = 0; (end = text.find(kind, end)) != std::string_view::npos; end += kind.size())
        {
            auto begin = end;
            while (begin && text[begin - 1] != '"' && std::uint8_t(text[begin - 1]) >= ' ')
                --begin;
            names.insert(asset_key(std::string(text.substr(begin, end + kind.size() - begin))));
        }
    return names.size() + (brush_models ? brush_models - 1 : 0);
}
std::string model_slots_problem(std::size_t map_models, const ModelSlots &slots)
{
    if (map_models + slots.game <= slots.limit)
        return {};
    std::string text(rb_profile::text(model_slots_profile(), "text"));
    replace_all(text, "{map}", std::to_string(map_models));
    replace_all(text, "{limit}", std::to_string(slots.limit));
    replace_all(text, "{game}", std::to_string(slots.game));
    return text;
}
MapRequirements collect_map_requirements(const Document &document, const std::vector<UnpackedAsset> &unpacked,
                                         const NpcModelLookup &lookup, const ModelSourceLookup &models,
                                         const std::vector<OutsideAsset> &outside, const std::set<std::string> &packed)
{
    MapRequirements out;
    const auto *root = rb_profile_json(profile_name);
    const auto *rules = root ? rb_profile::member(root, "rules") : nullptr;
    if (!rules || !rules->IsArray())
        throw std::runtime_error("profiles/" + std::string(profile_name) + " is missing or has no rules");
    std::map<std::string, Affected> by_mod, scenes_by_mod; // mod title, or titles when any of them will do
    Affected absent, scenes_absent;
    std::set<std::string> told; // models the scene rules speak about
    const auto titles_of = [](const std::vector<std::filesystem::path> &mods) {
        std::set<std::string> titles;
        for (const auto &mod : mods)
            titles.insert(mod_title(mod));
        std::string any;
        for (const auto &t : titles)
            any += (any.empty() ? "" : " or ") + t;
        return any;
    };
    for (const auto &e : document.entities)
    {
        const auto use = lookup ? lookup(e) : NpcModelUse{};
        if (!use.unknown.empty())
        {
            out.problems.push_back({e.id, "NPC \"" + use.unknown +
                                              "\" is not in the chosen game: neither the game nor an enabled mod has its AI "
                                              "settings, so it does not spawn. Fix: install or enable the mod that has it, or "
                                              "choose another NPC."});
            continue;
        }
        if (use.model.empty())
            continue;
        if (!use.source.installed)
            absent.add(e.id, use.model);
        else if (!use.source.loaded)
            out.problems.push_back({e.id, "NPC model \"" + use.model +
                                              "\" is installed, but neither the game nor an enabled mod loads it on this "
                                              "map, so the NPC does not show. Fix: choose other AI settings, or list its "
                                              "package in the preload.rson of its mod, for every map, or in the "
                                              "mod's PakList for this map."});
        else if (!use.source.mods.empty())
            by_mod[titles_of(use.source.mods)].add(e.id, use.model);
    }
    // Scenes made in ReDirect and attached to the map name their models in the script. count is the number of scenes.
    for (const auto &s : document.scripts)
    {
        const auto scene = models ? map_scripts::scene_script(s) : std::nullopt;
        if (!scene)
            continue;
        std::set<Affected *> counted;
        const auto add = [&](Affected &a, const std::string &model) {
            a.add({}, model, counted.insert(&a).second ? 1 : 0);
        };
        for (const auto &model : scene->models)
        {
            if (packed.contains(asset_key(model)))
                continue;
            told.insert(asset_key(model));
            const auto source = models(model);
            if (!source)
                continue;
            if (!source->installed)
                add(scenes_absent, model);
            else if (!source->loaded)
                out.problems.push_back({ObjectId{}, "Scene script \"" + map_scripts::display_name(s) + "\" uses the model \"" +
                                                        model + "\", which is installed, but neither the game nor an "
                                                        "enabled mod loads it on this map, so that part is left out. "
                                                        "Fix: list its package in the preload.rson of its mod, for "
                                                        "every map, or in the mod's PakList for this map."});
            else if (!source->mods.empty())
                add(scenes_by_mod[titles_of(source->mods)], model);
        }
    }
    std::map<std::string, Affected> outside_by_mod;
    Affected outside_unloaded;
    for (const auto &a : outside)
    {
        if (told.contains(asset_key(a.name)))
            continue;
        std::string any;
        for (const auto &title : a.mods)
            any += (any.empty() ? "" : " or ") + title;
        (a.mods.empty() ? outside_unloaded : outside_by_mod[any]).add(a.object, a.name);
    }
    const auto *world = world_of(document);
    for (const auto &rule : rules->GetArray())
    {
        const auto when = rb_profile::text(rule, "when");
        if (when == "always")
            out.needs.push_back(fill(rule, {}));
        else if (when == "world_key")
        {
            if (world && world->property(rb_profile::text(rule, "key")) == rb_profile::text(rule, "value"))
                out.needs.push_back(fill(rule, {}));
        }
        else if (when == "script_calls")
        {
            const auto names = strings_of(rule, "names");
            if (std::any_of(document.scripts.begin(), document.scripts.end(), [&](const MapScript &s) {
                    return std::any_of(names.begin(), names.end(),
                                       [&](const std::string &n) { return s.text.find(n) != std::string::npos; });
                }))
                out.needs.push_back(fill(rule, {}));
        }
        else if (when == "npc_targets")
        {
            if (const auto a = npcs_that_target(document, strings_of(rule, "classes")); a.count)
                out.needs.push_back(fill(rule, a));
        }
        else if (when == "guard_duty")
        {
            Affected open;
            for (const auto id : duty::needs_plugin(document))
                open.add(id, {});
            if (open.count)
                out.needs.push_back(fill(rule, open));
        }
        else if (when == "npc_model_mod")
        {
            for (const auto &[mod, a] : by_mod)
                out.needs.push_back(fill(rule, a, mod));
        }
        else if (when == "npc_model_absent")
        {
            if (absent.count)
                out.needs.push_back(fill(rule, absent));
        }
        else if (when == "scene_model_mod")
        {
            for (const auto &[mod, a] : scenes_by_mod)
                out.needs.push_back(fill(rule, a, mod));
        }
        else if (when == "scene_model_absent")
        {
            if (scenes_absent.count)
                out.needs.push_back(fill(rule, scenes_absent));
        }
        else if (when == "outside_mod")
        {
            for (const auto &[mod, a] : outside_by_mod)
                out.needs.push_back(fill(rule, a, mod));
        }
        else if (when == "outside_unloaded")
        {
            if (outside_unloaded.count)
                out.needs.push_back(fill(rule, outside_unloaded));
        }
        else if (when == "unpacked")
        {
            Affected a;
            for (const auto &u : unpacked)
                if (u.type == rb_profile::text(rule, "type"))
                    a.add(u.first, u.name, u.uses);
            if (a.count)
                out.needs.push_back(fill(rule, a));
        }
        else
            throw std::runtime_error("profiles/" + std::string(profile_name) + ": unknown signal \"" +
                                     std::string(when) + "\"");
    }
    return out;
}
std::string map_requirements_label(const Document &document, const MapRequirements &found)
{
    const auto *world = world_of(document);
    if (!world || world->property(map_scripts::show_requirements_key) == "0" ||
        std::all_of(found.needs.begin(), found.needs.end(), [](const MapRequirement &r) { return r.basic; }))
        return {};
    std::string out;
    for (const auto &r : found.needs)
        out += (out.empty() ? "" : " ") + r.need + ": " + r.affects + ".";
    // Property text is 1 line without quotes; the panel wraps by itself.
    for (auto &c : out)
        c = c == '"' ? '\'' : static_cast<unsigned char>(c) < ' ' ? ' ' : c;
    return out;
}
std::optional<Entity> map_requirements_entity(const Document &document)
{
    const auto *world = world_of(document);
    const auto text = world ? world->property(map_scripts::requirements_key) : std::string();
    const auto *root = rb_profile_json(profile_name);
    const auto *styles = rb_profile_json("rebuild/reference-map.json");
    const auto *style = styles ? rb_profile::member(styles, "label") : nullptr;
    if (text.empty() || !root || !style)
        return {};
    const Entity *spawn = nullptr;
    for (const auto &role : s3_spawns.roles) // the order players join by
    {
        for (const auto &e : document.entities)
            if (!spawn && rsr::lower(e.property("classname")) == role)
                spawn = &e;
        if (spawn)
            break;
    }
    const auto rui = rb_profile::text(*style, "rui");
    const double width = rb_profile::real(*style, "width", 0), height = rb_profile::real(*style, "height", 0),
                 reach = rb_profile::real(*style, "reach", 0);
    if (!spawn || rui.empty() || width <= 0 || height <= 0 || reach <= 0)
        return {};
    const auto numbers = [](std::initializer_list<double> values) {
        std::string out;
        for (const double v : values)
        {
            char b[64];
            std::snprintf(b, sizeof b, "%.6g", v);
            out += (out.empty() ? "" : " ") + std::string(b);
        }
        return out;
    };
    // Half its height in front of the player, so it is read whole from where players appear.
    const double yaw =
        spawn->property("angles").empty() ? 0 : spawn_vector(*spawn, "angles").y * std::numbers::pi / 180;
    auto at = spawn_vector(*spawn, "origin");
    at.x += std::cos(yaw) * height / 2;
    at.y += std::sin(yaw) * height / 2;
    at.z += rb_profile::real(*style, "lift", 0);
    const auto where = numbers({at.x, at.y, at.z});
    Entity e;
    e.id = document.next_id;
    e.set_property("classname", "info_target");
    e.set_property("origin", where);
    e.set_property(std::string(map_scripts::world_rui_key), std::string(rui));
    e.set_property(std::string(map_scripts::world_rui_size_key), numbers({width, height}));
    e.set_property(std::string(map_scripts::world_rui_face_key), "1");
    e.set_property(std::string(map_scripts::world_rui_on_radius_key), numbers({reach}));
    const auto arg = [&](std::string_view name, const std::string &value) {
        if (!name.empty())
            e.set_property(std::string(map_scripts::world_rui_arg_prefix) + std::string(name), value);
    };
    if (const auto *args = rb_profile::member(style, "args"); args && args->IsObject())
        for (auto a = args->MemberBegin(); a != args->MemberEnd(); ++a)
            arg(rb_profile::text(a->name), std::string(rb_profile::text(a->value)));
    arg(rb_profile::text(*style, "title_arg"), "string:" + std::string(rb_profile::text(*root, "title")));
    arg(rb_profile::text(*style, "note_arg"), "string:" + text);
    arg(rb_profile::text(*style, "origin_arg"), "float3:" + where);
    return e;
}
std::set<map_scripts::EventName> collect_event_names(const Document &document,
                                                     const std::vector<map_scripts::File> &scripts,
                                                     const NpcModelLookup &npcs, std::vector<std::string> &problems,
                                                     const std::atomic_bool *cancel, const std::filesystem::path &keep)
{
    std::set<map_scripts::EventName> out;
    const auto *rules = rb_profile_json("rebuild/map-script-names.json");
    if (!rules)
        throw std::runtime_error("profiles/rebuild/map-script-names.json is missing or not valid");
    const auto types = rb_profile::strings(rb_profile::member(rules, "sequence_types"));
    const auto still = rb_profile::strings(rb_profile::member(rules, "still_classes"));
    const auto among = [](const std::vector<std::string> &list, std::string_view value) {
        return std::find(list.begin(), list.end(), value) != list.end();
    };
    if (!installed_game_read(cancel))
    {
        problems.push_back("The installed assets could not be read, so signals and flags in animations are not registered.");
        return out;
    }
    const auto index = installed_asset_index();
    std::set<std::string> names;
    for (const auto &e : document.entities)
    {
        if (among(still, e.property("classname")))
            continue;
        for (const auto &[key, value] : e.properties)
            if (value.find('/') != value.npos)
                names.insert(value);
        if (npcs)
            if (auto model = npcs(e).model; !model.empty())
                names.insert(std::move(model));
    }
    for (const auto &file : scripts)
        for (auto &literal : map_scripts::script_literals(file.text))
            if (literal.find('/') != literal.npos)
                names.insert(literal);
    if (baked_cache::load_events(keep, names, *index, out))
        return out;
    const auto problems_before = problems.size();
    struct Opened
    {
        Package package;
        std::unordered_map<std::uint64_t, const Asset *> assets;
    };
    std::map<std::filesystem::path, std::unique_ptr<Opened>> opened; // null: could not be read
    const auto open = [&](const std::filesystem::path &path) -> const Opened * {
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Map build cancelled before publication");
        const auto [at, first] = opened.try_emplace(path);
        if (first)
            try
            {
                auto made = std::make_unique<Opened>();
                made->package = open_rpak_metadata(path);
                for (const auto &a : made->package.assets)
                    made->assets.emplace(a.guid, &a);
                at->second = std::move(made);
            }
            catch (const std::exception &e)
            {
                problems.push_back("The animations in " + path_text(path) + " could not be read: " + e.what());
            }
        return at->second.get();
    };
    struct Visit
    {
        const Opened *in;
        const Asset *asset;
    };
    std::vector<Visit> queue;
    std::set<std::pair<const Opened *, std::uint64_t>> seen;
    const auto visit = [&](const Opened *in, std::uint64_t guid) {
        if (!in)
            return false;
        const auto at = in->assets.find(guid);
        if (at == in->assets.end())
            return false;
        if (seen.emplace(in, guid).second)
            queue.push_back({in, at->second});
        return true;
    };
    // A mod may hold its own version of a model, so every mod's copy counts beside 1 of the game's.
    for (const auto &name : names)
    {
        bool game = false;
        for (const auto &c : index->find_name(name).candidates)
        {
            if (c.type != "mdl_" && !among(types, c.type))
                continue;
            const bool own = reference_game_package(c.source.package);
            if (own && game)
                continue;
            if (visit(open(c.source.package), c.guid))
                game |= own;
        }
    }
    // What an asset refers to is in its own package, or in another one the game has open beside it.
    std::unordered_set<std::uint64_t> elsewhere;
    std::size_t unread = 0;
    std::string example;
    while (!queue.empty())
    {
        const auto [in, asset] = queue.back();
        queue.pop_back();
        if (asset->type == "aseq")
            try
            {
                for (const auto &event : sequence_events(in->package, *asset))
                    for (auto &n : map_scripts::event_names(event.options))
                        if (map_scripts::valid_script_name(n.name))
                            out.insert(std::move(n));
            }
            catch (const std::exception &e)
            {
                if (!unread++)
                    example = (asset->name.empty() ? hex64(asset->guid) : asset->name) + ": " + e.what();
            }
        for (const auto guid : asset->dependencies)
        {
            if (const auto at = in->assets.find(guid); at != in->assets.end())
            {
                if (among(types, at->second->type))
                    visit(in, guid);
                continue;
            }
            if (!elsewhere.insert(guid).second)
                continue;
            auto found = index->find_guid(guid).candidates;
            std::erase_if(found, [&](const LocatedAsset &c) { return !among(types, c.type); });
            // Already open first, then the game's own, then a mod's.
            std::stable_sort(found.begin(), found.end(), [&](const LocatedAsset &a, const LocatedAsset &b) {
                const auto rank = [&](const LocatedAsset &c) {
                    return opened.contains(c.source.package) ? 0 : reference_game_package(c.source.package) ? 1 : 2;
                };
                return rank(a) < rank(b);
            });
            for (const auto &c : found)
                if (visit(open(c.source.package), guid))
                    break;
        }
    }
    if (unread)
        problems.push_back("The events of " + std::to_string(unread) + (unread == 1 ? " animation" : " animations") +
                           " could not be read, so signals and flags in them are not registered (" + example + ").");
    if (problems.size() == problems_before) // else the next build tries again
    {
        baked_cache::KeptEvents made{out, {elsewhere.begin(), elsewhere.end()}, {}};
        for (const auto &one : opened)
            made.opened.push_back(one.first);
        baked_cache::store_events(keep, names, *index, made);
    }
    return out;
}
void test_map_requirements()
{
    const auto check = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(std::string("map requirements: ") + what);
    };
    Document d;
    const auto add = [&](std::initializer_list<std::pair<const char *, const char *>> keys) -> Entity & {
        Entity e;
        e.id = d.next_id++;
        for (const auto &[k, v] : keys)
            e.set_property(k, v);
        d.entities.push_back(std::move(e));
        return d.entities.back();
    };
    add({{"classname", "worldspawn"}});
    add({{"classname", "info_player_start"}, {"origin", "100 0 0"}, {"angles", "0 90 0"}});
    const auto has = [](const MapRequirements &r, std::string_view id) {
        return std::any_of(r.needs.begin(), r.needs.end(), [&](const MapRequirement &n) { return n.id == id; });
    };
    const std::string_view texts[] = {"\"model\" \"mdl/a/crate.rmdl\"\n\"model\" \"mdl/a/crate.rmdl\"\n\"model\" \"*1\"",
                                      "PrecacheModel( $\"mdl/a/barrel.rmdl\" )"};
    check(count_map_models(3, texts) == 4, "the models of a map are not counted once each");
    check(model_slots_problem(4, {10, 6, true}).empty() && !model_slots_problem(5, {10, 6, true}).empty(),
          "a map with too many models is not told");
    const NpcModelLookup none;
    check(map_requirements_label(d, collect_map_requirements(d, {}, none)).empty(),
          "a map without special needs has a label");
    d.entities[0].set_property(std::string(map_scripts::show_volumes_key), "1");
    add({{"classname", "path_patrol_point"}, {"targetname", "patrol"}, {"origin", "0 0 0"}});
    add({{"classname", "npc_soldier"}, {"target", "patrol"}, {"origin", "0 0 0"}});
    add({{"classname", "npc_soldier"}, {"origin", "0 0 0"}});
    std::size_t asked = 0;
    const auto found = collect_map_requirements(d, {{"model", "mdl/a/crate.rmdl", 1, 2}}, [&](const Entity &e) {
        NpcModelUse use;
        if (e.property("classname") == "npc_soldier")
            use = {"mdl/a/soldier.rmdl", {asked != 0, asked != 0, {}}, {}}; // the first is absent, the second is the game's own
        asked += !use.model.empty();
        return use;
    });
    check(has(found, "volumes") && has(found, "linked_patrol") && has(found, "npc_absent") &&
              has(found, "unpacked_models"),
          "a need of the map is not found");
    const auto stranger = collect_map_requirements(d, {}, [](const Entity &e) {
        return NpcModelUse{{}, {}, e.property("classname") == "npc_soldier" ? "npc_soldier" : ""};
    });
    check(std::count_if(stranger.problems.begin(), stranger.problems.end(),
                        [](const auto &p) { return p.second.find("not in the chosen game") != std::string::npos; }) == 2,
          "an NPC that the game does not have is not told");
    check(!has(found, "npc_mod") && !has(found, "unpacked_materials") && !has(found, "material_control"),
          "a need is claimed without a cause");
    d.scripts.push_back({"scene.nut", "SERVER",
                         "global function RutSeq_scene_Init\nvoid function RutSeq_scene_Init()\n{\n"
                         "\tPrecacheModel( $\"mdl/a/ported.rmdl\" )\n\tPrecacheModel( $\"mdl/a/gone.rmdl\" )\n"
                         "\tPrecacheModel( $\"mdl/a/lost.rmdl\" )\n\tPrecacheModel( $\"mdl/a/stock.rmdl\" )\n}\n",
                         false});
    const auto scenes = collect_map_requirements(d, {}, none, [](const std::string &model) -> std::optional<NpcAssetSource> {
        if (model.find("ported") != model.npos)
            return NpcAssetSource{true, true, {"mods/porter"}};
        return NpcAssetSource{model.find("stock") != model.npos, model.find("stock") != model.npos, {}};
    });
    check(has(scenes, "scene_mod") && has(scenes, "scene_absent") && !has(scenes, "npc_absent"),
          "the models of a scene are not found");
    check(map_requirements_label(d, scenes).find("gone, lost in 1 scene.") != std::string::npos,
          "the scene text is not filled in");
    check(!has(collect_map_requirements(d, {}, none), "scene_absent"), "a scene need is claimed without a lookup");
    // What the map packs is no need any more, and what it still names elsewhere is.
    const auto own = collect_map_requirements(
        d, {}, none, [](const std::string &) { return std::optional(NpcAssetSource{true, true, {"mods/porter"}}); },
        {{"efct", "P_ported", {"scene.nut"}, {"Porter"}, {}, 0}},
        {"mdl/a/ported.rmdl", "mdl/a/gone.rmdl", "mdl/a/lost.rmdl", "mdl/a/stock.rmdl"});
    check(!has(own, "scene_mod") && has(own, "outside_mod"), "a packed model is still a need, or an effect of a mod is none");
    // Origin decides what a map carries: a mod's model and one of a package that is not loaded, never the game's own.
    d.scripts.push_back({"plain.nut", "SERVER", "void function Plain()\n{\n\tPrecacheModel( $\"mdl/b/ported.rmdl\" )\n}\n", false});
    const auto carried = script_models_to_carry(d, [](const std::string &model) -> std::optional<NpcAssetSource> {
        if (model.find("gone") != model.npos)
            return NpcAssetSource{};
        if (model.find("ported") != model.npos)
            return NpcAssetSource{true, true, {"mods/porter"}};
        return NpcAssetSource{true, model.find("stock") != model.npos, {}};
    });
    check(carried == std::set<std::string>{"mdl/a/ported.rmdl", "mdl/a/lost.rmdl", "mdl/b/ported.rmdl"},
          "the models a map carries do not follow their origin");
    std::vector<std::string> unread;
    const auto outside = collect_outside_assets(d, {{"scripts/plain.nut", "$\"mdl/a/ported.rmdl\" $\"mdl/b/none.rmdl\" $\"P_requirements_none\" \"plain text\""}},
                                                {"mdl/a/ported.rmdl"}, "mp_requirements_test", {}, unread);
    check(outside.size() == 2 && outside[0].name == "mdl/b/none.rmdl" && outside[1].name == "P_requirements_none" &&
              outside[0].used_in == std::vector<std::string>{"plain.nut"},
          "an asset that nothing delivers is not listed, or a plain text is");
    d.scripts.clear();
    const auto text = map_requirements_label(d, found);
    check(text.find("1 NPC (soldier)") != text.npos && text.find("2 objects (crate)") != text.npos &&
              text.find('{') == text.npos,
          "the label text is not filled in");
    d.entities[0].set_property(std::string(map_scripts::requirements_key), text);
    const auto label = map_requirements_entity(d);
    check(label && std::abs(label->origin().x - 100) < 0.01 && label->origin().y > 0,
          "the label does not stand in front of the player start");
    bool written = false;
    for (const auto &file : map_scripts::compile(d, "mp_requirements_test", nullptr))
        written |= file.text.find("2 objects (crate)") != file.text.npos;
    check(written, "the label is not in the map's scripts");
    d.entities[0].set_property(std::string(map_scripts::show_requirements_key), "0");
    check(map_requirements_label(d, found).empty(), "a label that is off is still written");
}
}
