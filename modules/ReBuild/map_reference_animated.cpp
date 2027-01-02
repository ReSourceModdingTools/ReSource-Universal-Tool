#include "foundation/map_parallel.hpp"
#include "formats/file_stat_cache.hpp"
#include "foundation/job_log.hpp"
#include "map_reference_exhibits.hpp"
#include "foundation/load_trace.hpp"
#include "map_reference_animated.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/material.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_animated_props.hpp"
#include "formats/map_asset_isolation.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>

namespace rsr::map
{
namespace
{
using animated::SequenceMotion;
constexpr double kMoveSeconds = 2; // there and back
constexpr const char *kMoveName = "reference_moving_prop";
constexpr const char *kUseMotion = "rb_use_motion"; // map_scripts_animated.inl

struct Pick
{
    fs::path package;
    std::uint64_t guid{};
    std::string model, sequence;
    double score{};               // how far the shown motion goes, as a share of the model's size
    double floor{};               // lowest point of the sequence's first frame
    std::array<float, 3> low{}, high{}; // everything the motion reaches
    double width(unsigned axis) const { return double(high[axis]) - low[axis]; }
    // Clears the model at any yaw around its own origin.
    double radius() const
    {
        return std::hypot(std::max(std::abs(low[0]), std::abs(high[0])), std::max(std::abs(low[1]), std::abs(high[1])));
    }
};
struct Search
{
    std::atomic_bool done{};
    std::string error;
    std::optional<Pick> looping, moving; // written before done
};

// The game's own packages: a map cannot count on another mod's assets.
double largest(const SequenceMotion &s)
{
    return std::max({s.high[0] - s.low[0], s.high[1] - s.low[1], s.high[2] - s.low[2]});
}
// The rule. A model qualifies when it collides (so it can be looked at and used), fits its exhibit at any yaw, and has a
// looping sequence that keeps it standing at its own size through the whole pass. Its first such sequence is shown, scored
// by how far that moves the mesh. Models with jigglebones are left out: loose parts would swing on top of the animation.
void consider(const std::vector<Package> &packages, std::size_t at, double side, std::vector<Pick> &looping,
              std::mutex &mutex)
{
    const auto &package = packages.front();
    const auto &asset = package.assets[at];
    const auto m = model_metadata(package, asset);
    const std::array<float, 3> low{m.hull_min[0], m.hull_min[1], m.hull_min[2]},
        high{m.hull_max[0], m.hull_max[1], m.hull_max[2]};
    const double height = double(high[2]) - low[2];
    if (m.bones.empty() || !m.collision || m.collision->triangles.empty() || !(height > 0))
        return;
    if (std::any_of(m.bones.begin(), m.bones.end(), [](const auto &b) { return b.jiggle.has_value(); }))
        return;
    Pick pick;
    pick.package = package.path;
    pick.guid = asset.guid;
    pick.model = asset.name;
    double floor = 0;
    animated::looping_sequences(
        packages, 0, at,
        [&](const SequenceMotion &s) {
            if (!animated::stands_like(s.low, s.high, low, high))
                return true;
            pick.sequence = s.name;
            pick.score = s.travel / largest(s);
            pick.low = s.low, pick.high = s.high;
            pick.floor = floor;
            return false;
        },
        [&](const SequenceMotion &s) {
            floor = s.low[2];
            return true;
        });
    if (pick.sequence.empty() || !(pick.score > 0) || 2 * pick.radius() > side)
        return;
    std::lock_guard lock(mutex);
    looping.push_back(std::move(pick));
}
// Whether a map can carry the model with everything it uses: packed on its own with the map build's own writer.
struct Providers // opened game packages, kept from one model to the next
{
    std::vector<Package> packages;
    std::unordered_map<std::uint64_t, std::pair<std::size_t, std::size_t>> known;
    std::set<fs::path> opened;
};
bool packs(const Pick &pick, const AssetLocator &index, Providers &in, std::string &renamed, std::string &why)
{
    auto &[packages, known, opened] = in;
    const auto open = [&](const fs::path &path) {
        if (!opened.insert(path).second)
            return;
        packages.push_back(ReferencePackages::shared()->open(path)->front());
        for (std::size_t i = 0; i < packages.back().assets.size(); ++i)
            known.try_emplace(packages.back().assets[i].guid, packages.size() - 1, i);
    };
    try
    {
        open(pick.package);
        std::vector<std::uint64_t> todo{pick.guid};
        std::set<std::uint64_t> seen{pick.guid};
        while (!todo.empty())
        {
            const auto guid = todo.back();
            todo.pop_back();
            if (!known.count(guid))
                for (const auto &path : ReferencePackages::shared()->holders(index, guid))
                    if (!known.count(guid))
                        open(path);
            const auto it = known.find(guid);
            if (it == known.end())
            {
                char text[17];
                std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(guid));
                why = std::string("no installed package holds the asset ") + text + " it uses";
                return false;
            }
            for (const auto next : packages[it->second.first].assets[it->second.second].dependencies)
                if (seen.insert(next).second)
                    todo.push_back(next);
        }
        MapAssetIsolationOptions options;
        options.map_name = "mp_reference_animated";
        const auto guids = loaded_guid_index(packages);
        const auto copies = guids->find(pick.guid);
        options.roots = {{copies[canonical_provider(packages, copies)].first, pick.guid}};
        read_streams_of(packages, options);
        MapAssetIsolationResult result;
        if (!isolate_map_assets(packages, options, result, why))
            return false;
        // The engine and the scripts find a sequence by its file name, so a packed one must still have it.
        const auto file = [](std::string_view name) { return name.substr(name.find_last_of("/\\") + 1); };
        for (const auto &id : result.identities)
            if (id.type == "aseq" && file(id.private_name) != file(id.source_name))
                renamed = "the map build renames the animation " + id.source_name + ", so nothing can play it";
        return true;
    }
    catch (const std::exception &e)
    {
        why = e.what();
        return false;
    }
}
// Takes the answer and those before it, which cannot be packed, out of `picks`. refused: without an answer, what kept the
// best of them out.
std::optional<Pick> best(std::vector<Pick> &picks, const AssetLocator &index, std::string &renamed, std::string &refused)
{
    std::sort(picks.begin(), picks.end(), [](const Pick &a, const Pick &b) {
        return a.score != b.score ? a.score > b.score : a.model < b.model;
    });
    // Several are packed at a time, best first. The first in order that packs is the answer, so once one packs only
    // those before it still matter.
    std::vector<std::string> notes(picks.size()), whys(picks.size());
    std::atomic_size_t first{picks.size()};
    std::mutex idle_mutex;
    std::vector<std::unique_ptr<Providers>> idle; // packages a pick left open, for the next one
    ParallelOptions options;
    options.memory_budget_bytes = map_parallel_max_memory; // the packages are shared (ReferencePackages)
    options.bytes_per_worker = 1;
    map_parallel_for(picks.size(), options, [&](std::size_t at) {
        if (at >= first)
            return;
        std::unique_ptr<Providers> providers;
        if (std::lock_guard lock(idle_mutex); !idle.empty())
        {
            providers = std::move(idle.back());
            idle.pop_back();
        }
        if (!providers)
            providers = std::make_unique<Providers>();
        if (packs(picks[at], index, *providers, notes[at], whys[at]))
        {
            auto known = first.load();
            while (at < known && !first.compare_exchange_weak(known, at))
                ;
        }
        std::lock_guard lock(idle_mutex);
        idle.push_back(std::move(providers));
    });
    if (first >= picks.size())
    {
        if (!picks.empty())
            refused = "none of " + std::to_string(picks.size()) + " models with a looping animation can be packed with a map. " +
                      picks.front().model + ": " + whys.front();
        return std::nullopt;
    }
    if (!notes[first].empty())
        renamed = notes[first];
    auto answer = std::move(picks[first]);
    picks.erase(picks.begin(), picks.begin() + std::ptrdiff_t(first.load()) + 1);
    return answer;
}
void find(std::shared_ptr<Search> out, std::shared_ptr<const AssetLocator> index, double side)
{
    try
    {
        // One copy of each model, whichever game package holds it first.
        std::map<fs::path, std::set<std::string>> holders;
        const auto models = index->names_of_type("mdl_");
        std::map<fs::path, bool> game;
        std::size_t taken = models.size(); // the name whose holder is found
        index->each_holder(models, [&](std::size_t at, const fs::path &package, std::string_view name,
                                       std::string_view type) {
            if (at == taken || type != "mdl_")
                return;
            auto [own, first] = game.try_emplace(package);
            if (first)
                own->second = reference_game_package(package);
            if (own->second)
                holders[package].insert(rsr::lower(std::string(name))), taken = at;
        });
        std::vector<Pick> looping;
        std::mutex mutex;
        const CompanionReadScope companions; // each STARPAK is opened once for all models it feeds
        const auto shared = ReferencePackages::shared();
        map_parallel_each(holders, [&](const auto &holder) {
            const auto &[path, names] = holder;
            try
            {
                const auto held = shared->open(path);
                const auto &packages = *held;
                std::vector<std::size_t> models;
                for (std::size_t i = 0; i < packages[0].assets.size(); ++i)
                    if (packages[0].assets[i].type == "mdl_" && names.count(rsr::lower(packages[0].assets[i].name)))
                        models.push_back(i);
                map_parallel_each(models, [&](std::size_t i) {
                    try
                    {
                        consider(packages, i, side, looping, mutex);
                    }
                    catch (const std::exception &)
                    {
                    }
                });
            }
            catch (const std::exception &)
            {
            }
        });
        rsr::load_trace("reference animated: " + std::to_string(looping.size()) + " looping models in " +
                        std::to_string(holders.size()) +
                        " packages");
        std::string looping_note, moving_note;
        out->looping = best(looping, *index, looping_note, looping_note);
        if (out->looping)
        {
            // The other prop shows another animation; the same model stands there when the game has no second one.
            std::erase_if(looping, [&](const Pick &x) { return x.sequence == out->looping->sequence; });
            std::string refused; // the same model is shown again then
            out->moving = best(looping, *index, moving_note, refused);
            if (!out->moving)
                out->moving = out->looping;
        }
        out->error = !moving_note.empty() ? moving_note : looping_note;
        rsr::load_trace("reference animated: chosen");
    }
    catch (const std::exception &e)
    {
        out->error = e.what();
    }
    out->done = true;
}
struct Run
{
    std::shared_ptr<Search> search;
    std::string why;                    // the installed asset index cannot be read
    std::map<std::string, ObjectId> made; // by exhibit name
};
Run &run()
{
    static Run r;
    return r;
}
struct Kind
{
    const char *name, *note, *missing;
    std::optional<Pick> Search::*pick;
    double side; // of its floor: room for the model at any yaw, and for the slide
};
const Kind kKinds[] = {
    {"Animated prop",
     "A dynamic prop that plays an animation over and over.\n"
     "To make one: place a prop_dynamic, choose a model that has animations, and pick one in Default animation. An "
     "animation made to loop keeps playing. Any other plays once and holds its last frame.\n"
     "Default cycle sets where it starts, from 0 to 1, so several copies do not move in step.\n"
     "The view here plays it the same way.",
     "no installed model that collides and fits has a looping animation that keeps it standing", &Search::looping,
     256},
    {"Moving prop",
     "A dynamic prop that moves when a player uses it.\n"
     "To test it in game: walk up and press Use. It slides aside, turns and comes back, and its animation keeps "
     "playing.\n"
     "To make one: place a prop_dynamic, choose its model, set its name (targetname), and set rb_use_motion to 2 "
     "numbers, how far it slides and how many seconds it takes.",
     "no installed model that collides and fits has a looping animation that keeps it standing", &Search::moving,
     512},
};
// Starts the search once the installed asset index is loaded.
bool ready()
{
    auto &r = run();
    if (!r.search)
    {
        const auto index = installed_asset_index(&r.why);
        if (!index)
            return !r.why.empty();
        r.search = std::make_shared<Search>();
        // Both props are chosen from the same models, so each one fits the smaller exhibit.
        rsr::map::Worker(find, r.search, index, std::min(kKinds[0].side, kKinds[1].side)).detach();
    }
    return r.search->done;
}
bool author(Editor &editor, const Kind &kind, Vec3 origin, std::string &error)
{
    error.clear();
    auto &r = run();
    if (!ready())
    {
        error = "the game's models are still being read";
        return false;
    }
    if (!r.search || !r.search->error.empty() || !(r.search.get()->*kind.pick))
    {
        error = !r.search ? r.why : !r.search->error.empty() ? r.search->error : kind.missing;
        return false;
    }
    const auto &pick = *(r.search.get()->*kind.pick);
    const bool moves = kind.pick == &Search::moving;
    constexpr std::string_view cls = "prop_dynamic";
    const auto anim = rb_class_role_key_s3(cls, "default_animation");
    if (anim.empty())
    {
        error = "prop_dynamic has no default animation key";
        return false;
    }
    // Facing the visitor at -y, its right is -x: it slides across the middle, as far as it is wide or there is room.
    const double slide = moves ? std::min(2 * pick.radius(), kind.side - 2 * pick.radius()) : 0;
    const Vec3 at{origin.x + kind.side / 2 + slide / 2, origin.y + kind.side / 2, origin.z - pick.floor};
    const Document before = editor.document();
    const auto id = editor.add_point_entity(std::string(cls), at);
    const auto set = [&](std::string_view key, const std::string &value) {
        std::string ignored;
        const auto *e = [&]() -> const Entity * {
            for (const auto &entity : editor.document().entities)
                if (entity.id == id)
                    return &entity;
            return nullptr;
        }();
        return e && (e->property(key) == value || editor.set_entity_property(id, std::string(key), value));
    };
    bool ok = id != 0;
    for (const auto &[key, value] : rb_class_placement_keys_s3(cls))
        ok = ok && set(key, std::string(value));
    ok = ok && set("model", pick.model) && set("angles", "0 270 0") && set(anim, pick.sequence);
    if (moves)
    {
        char motion[64];
        std::snprintf(motion, sizeof motion, "%.0f %g", std::floor(slide), kMoveSeconds);
        ok = ok && set("targetname", kMoveName) && set(kUseMotion, motion);
    }
    if (!ok)
    {
        std::string ignored;
        editor.apply_document(before, ignored);
        error = "the prop could not be placed";
        return false;
    }
    r.made[kind.name] = id;
    return true;
}
} // namespace

std::vector<ReferenceExhibit> reference_animated_exhibits()
{
    run().made.clear();
    std::vector<ReferenceExhibit> out;
    for (const auto &kind : kKinds)
    {
        ReferenceExhibit e;
        e.name = kind.name;
        e.section = "animated";
        e.note = kind.note;
        e.width = e.depth = kind.side;
        e.ready = ready;
        e.author = [&kind](Editor &editor, Vec3 origin, std::string &error) {
            return author(editor, kind, origin, error);
        };
        out.push_back(std::move(e));
    }
    return out;
}

bool check_reference_animated(const Document &document, std::vector<std::string> &failures)
{
    const auto before = failures.size();
    auto &r = run();
    for (const auto &kind : kKinds)
    {
        const auto bad = [&](const std::string &why) { failures.push_back(std::string(kind.name) + ": " + why); };
        const auto made = r.made.find(kind.name);
        const Entity *entity = nullptr;
        if (made != r.made.end())
            for (const auto &e : document.entities)
                if (e.id == made->second)
                    entity = &e;
        if (!entity)
        {
            bad("is not in the map");
            continue;
        }
        const auto &pick = *(r.search.get()->*kind.pick);
        const auto cls = entity->property("classname");
        const auto sequence = entity->property(rb_class_role_key_s3(cls, "default_animation"));
        // Without it the engine spawns the prop not solid (CDynamicProp_Spawn).
        for (const auto &[key, value] : rb_class_placement_keys_s3(cls))
            if (entity->property(key) != value)
                bad("has " + std::string(key) + " \"" + entity->property(key) + "\", not \"" + std::string(value) + "\"");
        if (std::atoi(entity->property("solid").c_str()) == 0)
            bad("is not solid, so players walk through it");
        if (entity->property("model") != pick.model)
            bad("does not have the chosen model");
        // Read the model again: the document, not the search, is what is checked.
        bool loops = false;
        try
        {
            std::vector<Package> packages;
            packages.push_back(open_rpak_metadata(pick.package));
            for (std::size_t i = 0; i < packages[0].assets.size(); ++i)
            {
                const auto &a = packages[0].assets[i];
                if (a.type != "mdl_" || rsr::lower(a.name) != rsr::lower(entity->property("model")))
                    continue;
                animated::looping_sequences(
                    packages, 0, i,
                    [&](const SequenceMotion &) {
                        loops = true;
                        return false;
                    },
                    [&](const SequenceMotion &s) { return rsr::lower(s.name) == rsr::lower(sequence); });
            }
        }
        catch (const std::exception &e)
        {
            bad(std::string("its model cannot be read: ") + e.what());
            continue;
        }
        if (!loops)
            bad("\"" + sequence + "\" is not a looping sequence that moves its model");
        if (kind.pick == &Search::moving &&
            (entity->property("targetname").empty() || entity->property(kUseMotion).empty()))
            bad("has no name or no use option, so nothing moves it");
    }
    return failures.size() == before;
}
} // namespace rsr::map
