// Particle section of the reference map (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "foundation/map_parallel.hpp"
#include "map_reference_exhibits.hpp"
#include "formats/package_parts.hpp"
#include "foundation/load_trace.hpp"
#include "map_reference_particles.hpp"

#include "formats/efct_program_internal.hpp"
#include "formats/asset_locator.hpp"
#include "engine/efct_render.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/contextual_export.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_authoring_tools.hpp"
#include "formats/map_particle_precache.hpp"
#include "modules/ReBuild/map_particle_viewport.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace rsr::map
{
namespace
{
struct KindSpec
{
    std::string kind, name, note;
    bool replay{};
    double light{}; // share of the exhibit's face the effect has to light, on average over time
    double rise{};  // share of the particles' travel that has to go up
};
struct ParticleProfile
{
    std::string error, section;
    Vec3 size{};
    double minimum{};
    std::string replay_template, replay_output, replay_note;
    double replay_depth{}, replay_height{}, replay_gap{}, replay_delay{};
    std::vector<KindSpec> kinds;
    std::set<std::string> withdrawn;            // effect names, lower case
    std::vector<std::string> withdrawn_folders; // starts of material names, lower case
};
const ParticleProfile &particle_profile()
{
    static const ParticleProfile profile = [] {
        ParticleProfile p;
        try
        {
            using namespace rb_profile;
            const auto *root = rb_profile_json("rebuild/reference-particles.json");
            if (!root || text(*root, "schema") != "resource-reference-particles-v1")
                throw std::runtime_error("foundation/profiles/rebuild/reference-particles.json is missing or has another schema");
            p.section = text(*root, "section");
            const auto *size = member(root, "size");
            if (!size || !size->IsArray() || size->Size() != 3)
                throw std::runtime_error("reference-particles.json: size needs 3 numbers");
            p.size = {(*size)[0].GetDouble(), (*size)[1].GetDouble(), (*size)[2].GetDouble()};
            p.minimum = real(*root, "minimum", 0);
            if (const auto *r = member(root, "replay"))
            {
                p.replay_template = text(*r, "template");
                p.replay_output = text(*r, "output");
                p.replay_note = text(*r, "note");
                p.replay_depth = real(*r, "depth", 0);
                p.replay_height = real(*r, "height", 0);
                p.replay_gap = real(*r, "gap", 0);
                p.replay_delay = real(*r, "delay", 0);
            }
            if (const auto *w = member(root, "withdrawn"); w && w->IsArray())
                for (const auto &x : w->GetArray())
                {
                    if (const auto name = text(x, "effect"); !name.empty())
                        p.withdrawn.insert(rsr::lower(std::string(name)));
                    if (const auto folder = text(x, "materials"); !folder.empty())
                        p.withdrawn_folders.push_back(rsr::lower(std::string(folder)));
                }
            const auto *rows = member(root, "exhibits");
            if (!rows || !rows->IsArray())
                throw std::runtime_error("reference-particles.json has no exhibits");
            for (const auto &x : rows->GetArray())
            {
                const auto *replay = member(&x, "replay");
                p.kinds.push_back({std::string(text(x, "kind")), std::string(text(x, "name")),
                                   std::string(text(x, "note")), replay && replay->IsBool() && replay->GetBool(),
                                   real(x, "light", 0), real(x, "rise", 0)});
            }
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return profile;
}

// ---------------------------------------------------------------- what an effect does
struct Behaviour
{
    std::string kind;     // empty: none of the kinds, or not fit to be shown alone
    std::string rejected; // then: why, worded for a count of effects
    std::string detail;
    Vec3 low{}, high{};
    // By material and whether a trail draws it: area times brightness of the particles, on average over time, as if
    // the picture of the material were plain white.
    std::map<std::pair<std::string, bool>, double> light;
    double rise{}; // height gained per distance travelled: 1 straight up, -1 straight down
};
constexpr double kSampleFrame = 1. / 30;
// A lone info_particle_system supplies control point 0 only; the effect's own operators may set others. True when, over
// the time the effect is shown, any of its systems reads a control point that nothing set.
bool needs_more_control_points(const EfctProgram &program, double duration)
{
    const auto &native = *program.native;
    EfctNative::WorkLedger ledger;
    ledger.maxTicks = native.workTicks;
    ledger.maxPool = native.workPool;
    EfctNative::EvaluateOptions options;
    options.ledger = &ledger;
    EfctNative::Runner runner(native, 0, options);
    const double end = duration + double(native.elements[native.instances.front().element].warmup);
    for (double shown = 0; runner.RootTime() < end;)
    {
        runner.Step(float(EfctNative::Step));
        if (runner.RootTime() < shown)
            continue;
        runner.Render(); // renderers read control points too
        shown = runner.RootTime() + kSampleFrame;
    }
    return std::any_of(runner.Systems().begin(), runner.Systems().end(),
                       [](const auto &system) { return system->ControlPoints().Unsupplied() != 0; });
}
Behaviour emission_of(const EfctProgram &program, const EfctProgramInfo &info)
{
    Behaviour out;
    struct Life
    {
        double birth{}, lifetime{};
        Vec3 first{}, last{};
        double radius{};
    };
    std::map<std::tuple<std::size_t, std::uint32_t, double>, Life> lives;
    bool any = false, dark_after = false, returned = false;
    constexpr double frame = kSampleFrame;
    const auto frames = std::size_t(std::ceil(info.duration / frame));
    for (std::size_t n = 0; n <= frames; ++n)
    {
        bool lit = false;
        for (const auto &p : sample_efct(program, double(n) * frame).particles)
        {
            const double radius = double(p.radius) * p.render_size;
            if (!(p.color[3] * p.alpha2 * p.render_opacity > 0) || !(radius > 0))
                continue;
            const Vec3 at{p.center[0], p.center[1], p.center[2]};
            const double reach = std::max(radius, double(p.trail_length));
            const Vec3 low = at - Vec3{reach, reach, reach}, high = at + Vec3{reach, reach, reach};
            if (!any)
                out.low = low, out.high = high;
            any = lit = true;
            const auto &layer = info.layers.at(p.layer);
            const double glow = std::max({p.color[0], p.color[1], p.color[2], 0.f}) * double(p.color[3]) * p.alpha2 *
                                p.render_opacity;
            out.light[{layer.material, layer.trail}] +=
                std::min(glow, 1.) * 4 * radius * (layer.trail ? reach : radius) / double(frames + 1);
            out.low = {std::min(out.low.x, low.x), std::min(out.low.y, low.y), std::min(out.low.z, low.z)};
            out.high = {std::max(out.high.x, high.x), std::max(out.high.y, high.y), std::max(out.high.z, high.z)};
            auto [life, fresh] = lives.try_emplace({p.layer, p.sequence, p.birth_time});
            if (fresh)
                life->second = {double(n) * frame, p.lifetime, at, at, radius};
            life->second.last = at;
        }
        returned = returned || (dark_after && lit);
        dark_after = any && !lit;
    }
    if (lives.empty())
    {
        out.rejected = "show no particle on their own";
        return out;
    }
    out.rejected = "are of no kind shown here";
    double first = info.duration, last = 0, longest = 0, climbed = 0, moved = 0;
    Vec3 mean{};
    for (const auto &[key, l] : lives)
    {
        first = std::min(first, l.birth);
        last = std::max(last, l.birth);
        longest = std::max(longest, l.lifetime);
        mean = mean + l.first;
        const Vec3 t = l.last - l.first;
        climbed += t.z;
        moved += std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
    }
    out.rise = moved > 0 ? climbed / moved : 0;
    const double count = double(lives.size());
    mean = {mean.x / count, mean.y / count, mean.z / count};
    if (!info.indefinite)
    {
        if (!returned && last - first < longest)
            out.kind = "burst";
        return out;
    }
    if (returned)
    {
        out.kind = "looping";
        return out;
    }
    if (last - first < longest || last < info.duration / 2)
        return out; // it stopped emitting: a still picture, not a kind of emission
    double spread = 0, travel = 0;
    for (const auto &[key, l] : lives)
    {
        const Vec3 s = l.first - mean, t = l.last - l.first;
        spread += std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
        travel += std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z) + l.radius;
    }
    out.kind = spread > travel ? "ambient" : "continuous";
    return out;
}
Behaviour behaviour_of(const Package &package, const Asset &asset, std::span<const Package> packages)
{
    Behaviour out;
    const auto compiled = compile_efct(inspect_efct(package, asset), packages);
    if (!compiled.program || !compiled.blocker.empty()) // a blocker beside a program: parts would be missing
    {
        out.rejected = "cannot be simulated exactly";
        out.detail = compiled.blocker;
        return out;
    }
    const auto &program = *compiled.program;
    if (efct_cull_rules(program).distance_exempt)
    {
        out.rejected = "belong to a view model or the screen";
        return out;
    }
    const auto info = efct_program_info(program);
    out = emission_of(program, info);
    if (!out.kind.empty() && needs_more_control_points(program, info.duration))
    {
        out = {};
        out.rejected = "need more than 1 control point";
    }
    return out;
}

// ---------------------------------------------------------------- background search
struct Choice
{
    std::string effect;
    Vec3 low{}, high{};
};
struct Search
{
    std::mutex mutex;
    std::map<std::string, Choice> found; // by kind
    // By kind: the brightest effect that lights less than its kind asks for. Shown when no other effect does better.
    std::map<std::string, std::pair<double, Choice>> dimmer;
    std::map<std::pair<std::string, bool>, double> pictures; // brightness of materials, see picture_light
    std::map<std::string, std::size_t> rejected; // reason -> effects
    std::size_t examined{};
    std::string why;
    std::atomic_bool done{};
    std::shared_ptr<const std::vector<Package>> loaded; // while searching
    std::weak_ptr<const std::vector<Package>> searched; // the same set afterwards, only to be recognized
    std::shared_ptr<const std::vector<Package>> providers; // packages opened for the materials of candidates
    std::shared_ptr<const AssetLocator> index;
    rsr::map::StopWorker worker; // last: joined before what it uses goes
};
bool fits(const Behaviour &b)
{
    const auto &p = particle_profile();
    const Vec3 size = b.high - b.low;
    return size.x <= p.size.x && size.y <= p.size.y && size.z <= p.size.z &&
           std::max({size.x, size.y, size.z}) >= p.minimum;
}
// A document with 1 entity per effect: what the build reads to find and check the packages of the effects.
Document effects_document(const std::set<std::string> &effects)
{
    Document document;
    Entity world;
    world.id = document.next_id = 1;
    world.set_property("classname", "worldspawn");
    document.entities.push_back(std::move(world));
    for (const auto &effect : effects)
    {
        Entity system;
        system.id = ++document.next_id;
        system.set_property("classname", "info_particle_system");
        system.set_property("effect_name", effect);
        system.set_property("origin", "0 0 0");
        document.entities.push_back(std::move(system));
    }
    ++document.next_id;
    return document;
}
// The build's own rule: everything the effect needs is there, so the game loads and plays it. As in the build, what
// `providers` lacks (an effect and its materials are seldom in 1 package) is taken from the installed game.
bool plays_in_game(const std::string &effect, std::shared_ptr<const std::vector<Package>> &providers, std::string &why)
{
    const auto document = effects_document({effect});
    providers = complete_document_providers(document, providers);
    ParticlePrecachePlan plan;
    if (!plan_particle_precache(document, "mp_reference", "resource.reference", *providers, plan, why))
        return false;
    if (plan.effects.size() == 1 && plan.effects.front().precached)
        return true;
    why = plan.blockers.empty() ? std::string() : plan.blockers.front();
    return false;
}
// Average brightness of the picture a particle material draws, 0 to 1. A material that only refracts has no picture:
// it bends what is behind it and shows nothing of its own.
double picture_light(std::span<const Package> packages, const std::string &material, bool trail)
{
    const auto picture = efct_material_picture(packages, material, trail);
    if (!picture || picture->normal_map)
        return 0;
    const auto &package = packages[picture->package];
    ui::ThumbSource source;
    for (auto &file : export_contextual_rpak(packages, package, package.assets[picture->asset]).files)
        if (rsr::lower(file.path).ends_with(".dds"))
        {
            source.dds = std::make_shared<const std::vector<std::uint8_t>>(file.bytes.begin(), file.bytes.end());
            break;
        }
    if (!source.dds)
        return 0;
    const ui::TextureDecodeSession session;
    const auto info = ui::texture_source_info(source);
    double sum = 0;
    std::size_t pixels = 0;
    for (unsigned layer = 0; layer < info.layers; ++layer) // the frames of a sheet
    {
        const auto image = ui::decode_texture_mip(source, info.mips - 1, layer); // the smallest mip is the average
        for (std::size_t k = 0; k + 3 < image.rgba.size(); k += 4, ++pixels)
            sum += std::max({image.rgba[k], image.rgba[k + 1], image.rgba[k + 2]}) / 255. * image.rgba[k + 3] / 255.;
    }
    return pixels ? sum / double(pixels) : 0;
}
// Share of the exhibit's face the effect lights. Overlapping particles add up, as they do on screen.
double lit_share(Search &s, const Behaviour &b, std::span<const Package> packages)
{
    double light = 0;
    for (const auto &[drawn, amount] : b.light)
    {
        auto known = s.pictures.find(drawn);
        if (known == s.pictures.end())
            known = s.pictures.emplace(drawn, picture_light(packages, drawn.first, drawn.second)).first;
        light += amount * known->second;
    }
    const auto &size = particle_profile().size;
    return light / (size.x * size.z);
}
const KindSpec &kind_spec(const std::string &kind)
{
    for (const auto &k : particle_profile().kinds)
        if (k.kind == kind)
            return k;
    static const KindSpec not_shown; // the profile has no exhibit of this kind, so it asks for nothing
    return not_shown;
}
bool complete(Search &s)
{
    std::lock_guard lock(s.mutex);
    const auto &kinds = particle_profile().kinds;
    return std::all_of(kinds.begin(), kinds.end(), [&](const KindSpec &k) { return s.found.contains(k.kind); });
}
// Simulates the effects in parallel and takes them in name order, so the choice does not depend on thread timing.
// Each effect of a package that can be asked for by its name.
void each_effect(const Package &package, const auto &use)
{
    const auto divided = divided_assets(package);
    for (const auto &a : package.assets)
        if (a.type == "efct" && a.guid && !a.name.empty() && (a.part || !divided.contains(a.index)))
            use(a);
}
void consider(Search &s, const std::stop_token &stop, std::vector<std::pair<const Package *, const Asset *>> effects,
              std::span<const Package> packages, const WithdrawnEffects &withdrawn)
{
    std::sort(effects.begin(), effects.end(),
              [](const auto &a, const auto &b) { return a.second->name < b.second->name; });
    effects.erase(std::unique(effects.begin(), effects.end(),
                              [](const auto &a, const auto &b) { return a.second->name == b.second->name; }),
                  effects.end());
    {
        auto providers = s.providers ? *s.providers : std::vector<Package>();
        for (const auto &p : packages)
            if (std::none_of(providers.begin(), providers.end(), [&](const Package &q) { return q.path == p.path; }))
                providers.push_back(p);
        s.providers = std::make_shared<const std::vector<Package>>(std::move(providers));
    }
    std::vector<std::optional<Behaviour>> results(effects.size());
    struct Relock
    {
        std::unique_lock<std::mutex> &lock;
        explicit Relock(std::unique_lock<std::mutex> &held) : lock(held) {}
        ~Relock() { lock.lock(); }
    };
    std::atomic_bool enough{false};
    std::mutex order;
    std::size_t taken = 0;
    bool taking = false; // a job takes the results in order; the others go on with the next effect meanwhile
    map_parallel_each(effects, [&](const auto &effect) {
        const auto n = std::size_t(&effect - effects.data());
        if (enough || stop.stop_requested())
            return;
        Behaviour b;
        try
        {
            const auto &[package, asset] = effect;
            if (withdrawn.covers(asset->name, efct_provider_references(*package, *asset).materials))
                b.rejected = "were withdrawn from the map or look like one that was";
            else
                b = behaviour_of(*package, *asset, packages);
        }
        catch (const std::exception &e)
        {
            b.kind.clear();
            b.rejected = "could not be read or simulated";
            b.detail = e.what();
        }
        std::unique_lock lock(order);
        results[n] = std::move(b);
        if (taking)
            return;
        taking = true;
        for (; !enough && taken < results.size() && results[taken]; ++taken)
        {
            const auto &r = *results[taken];
            lock.unlock(); // nobody else touches this result or `taken`
            const Relock again(lock);
            const auto &name = effects[taken].second->name;
            std::string reason = r.kind.empty() ? r.rejected : std::string(), detail = r.detail;
            {
                std::lock_guard found(s.mutex);
                ++s.examined;
                if (!r.kind.empty() && s.found.contains(r.kind))
                    continue;
            }
            if (reason.empty() && !fits(r))
                reason = "are too large or too small for the exhibit";
            if (reason.empty() && r.rise < kind_spec(r.kind).rise)
                reason = "do not rise as their kind should";
            double light = 0;
            try
            {
                if (reason.empty() && !plays_in_game(name, s.providers, detail))
                    reason = "miss something they need to play in game";
                if (reason.empty() && !((light = lit_share(s, r, *s.providers)) > 0))
                    reason = "only bend the light behind them or draw nothing bright";
            }
            catch (const std::exception &e)
            {
                reason = "miss something they need to play in game";
                detail = e.what();
            }
            {
                std::lock_guard found(s.mutex);
                if (reason.empty() && light < kind_spec(r.kind).light)
                {
                    reason = "are too faint to be seen clearly";
                    if (auto &best = s.dimmer[r.kind]; light > best.first)
                        best = {light, {name, r.low, r.high}};
                }
                if (reason.empty())
                    s.found[r.kind] = {name, r.low, r.high};
                else
                    ++s.rejected[reason];
            }
#ifdef RMP_PROBE
            RMP_PROBE(name, r, reason, detail);
#endif
            enough = complete(s);
        }
        taking = false;
    });
}
void search(std::stop_token stop, Search &s)
{
    try
    {
        const auto shared = ReferencePackages::shared();
        std::set<std::filesystem::path> seen;
        std::vector<Package> packages;
        if (s.loaded)
            packages = *s.loaded;
        const auto withdrawn = withdrawn_effects(packages, s.index.get());
        std::vector<std::pair<const Package *, const Asset *>> effects;
        for (const auto &p : packages)
        {
            seen.insert(p.path);
            if (reference_game_package(p.path))
                each_effect(p, [&](const Asset &a) { effects.push_back({&p, &a}); });
        }
        consider(s, stop, std::move(effects), packages, withdrawn);
        if (s.index && !complete(s))
        {
            std::vector<std::filesystem::path> more;
            s.index->each_holder(s.index->names_of_type("efct"), [&](std::size_t, const std::filesystem::path &package,
                                                                     std::string_view, std::string_view type) {
                if (type == "efct" && !seen.contains(package) && reference_game_package(package))
                    seen.insert(package), more.push_back(package);
            });
            for (const auto &path : more)
            {
                if (stop.stop_requested() || complete(s))
                    break;
                try
                {
                    packages.push_back(shared->open(path)->front());
                }
                catch (const std::exception &)
                {
                    continue;
                }
                effects.clear();
                each_effect(packages.back(), [&](const Asset &a) { effects.push_back({&packages.back(), &a}); });
                consider(s, stop, std::move(effects), packages, withdrawn);
                packages.pop_back();
            }
        }
    }
    catch (const std::exception &e)
    {
        std::lock_guard lock(s.mutex);
        s.why = e.what();
    }
    {
        std::lock_guard lock(s.mutex);
        for (const auto &[kind, best] : s.dimmer)
            s.found.try_emplace(kind, best.second);
    }
    s.providers.reset();
    s.loaded.reset();
    rsr::load_trace("reference particles: searched");
    s.done = true;
}
std::unique_ptr<Search> &running()
{
    static std::unique_ptr<Search> search;
    return search;
}
bool search_ready(const std::string &kind)
{
    auto &s = running();
    if (!s)
    {
        std::string why;
        auto index = installed_asset_index(&why);
        if (!index && why.empty())
            return false; // the index is still being read
        s = std::make_unique<Search>();
        s->loaded = map_assets_packages();
        s->searched = s->loaded;
        s->index = std::move(index);
        s->worker = rsr::map::StopWorker([&search_state = *s](std::stop_token stop) { search(std::move(stop), search_state); });
        return false;
    }
    if (s->done)
        return true;
    std::lock_guard lock(s->mutex);
    return s->found.contains(kind);
}

// ---------------------------------------------------------------- authoring
std::string note_text(std::string note, const std::string &effect)
{
    constexpr std::string_view mark = "{effect}";
    if (const auto at = note.find(mark); at != std::string::npos)
        note.replace(at, mark.size(), effect);
    return note;
}
bool author(Editor &editor, const KindSpec &kind, Vec3 origin, std::string &error)
{
    const auto &p = particle_profile();
    Choice choice;
    {
        auto &s = running();
        if (!s)
            throw std::runtime_error("the effects of the game were not searched");
        std::lock_guard lock(s->mutex);
        const auto found = s->found.find(kind.kind);
        if (found == s->found.end())
        {
            std::string text = "no effect of the installed game can be shown here. Of " +
                               std::to_string(s->examined) + " examined";
            for (const auto &[reason, count] : s->rejected)
                text += ", " + std::to_string(count) + " " + reason;
            throw std::runtime_error(text + (s->why.empty() ? "" : " (" + s->why + ")"));
        }
        choice = found->second;
    }
    std::vector<std::pair<ObjectId, std::string>> notes;
    const double back = kind.replay ? p.replay_depth + p.replay_gap : 0;
    // The middle of what the effect covers stands in the middle of the exhibit, its lowest particle on the floor.
    const Vec3 at{origin.x + p.size.x / 2 - (choice.low.x + choice.high.x) / 2,
                  origin.y + back + p.size.y / 2 - (choice.low.y + choice.high.y) / 2,
                  origin.z + std::max(0., -choice.low.z)};
    ParticlePlacementOptions options;
    options.effect_name = choice.effect;
    ObjectId effect{};
    if (!place_particle(editor, at, options, effect, error))
        return false;
    notes.emplace_back(effect, kind.name + "\n" + note_text(kind.note, choice.effect));
    if (kind.replay)
    {
        const auto target = "reference_" + kind.kind + "_effect_" + std::to_string(effect);
        if (!editor.set_entity_property(effect, "targetname", target))
            throw std::runtime_error("the editor refused the name of the effect");
        TriggerDraft draft;
        if (!make_trigger_template(p.replay_template, draft, error))
            return false;
        draft.label = kind.name;
        draft.minimum = origin;
        draft.maximum = origin + Vec3{p.size.x, p.replay_depth, p.replay_height};
        draft.outputs = {{p.replay_output, target + ",Stop,,0,-1"},
                         {p.replay_output, target + ",Start,," + std::to_string(p.replay_delay) + ",-1"}};
        ObjectId trigger{};
        if (!trigger_draft_compilable(draft, error) || !place_trigger_draft(editor, draft, trigger, error))
            return false;
        notes.emplace_back(trigger, p.replay_note);
    }
    auto all = editor.document().annotations;
    for (const auto &[id, text] : notes)
    {
        Annotation a;
        a.id = next_annotation_id(all);
        a.target = id;
        a.text = text;
        for (const auto &e : editor.document().entities)
            if (e.id == id)
                object_anchor(e, a.position);
        all.push_back(std::move(a));
    }
    return editor.set_annotations(std::move(all), error) || error.empty();
}
}
bool WithdrawnEffects::covers(const std::string &effect,
                              const std::vector<std::vector<std::string>> &effect_materials) const
{
    if (names.contains(rsr::lower(effect)))
        return true;
    for (const auto &alternatives : effect_materials)
        for (const auto &alternative : alternatives)
        {
            const auto name = rsr::lower(alternative);
            if (materials.contains(name) || std::any_of(folders.begin(), folders.end(), [&](const std::string &folder) {
                    return name.starts_with(folder);
                }))
                return true;
        }
    return false;
}
WithdrawnEffects withdrawn_effects(std::span<const Package> loaded, const AssetLocator *index)
{
    const auto &p = particle_profile();
    if (!p.error.empty())
        throw std::runtime_error(p.error);
    WithdrawnEffects out{p.withdrawn, {}, p.withdrawn_folders};
    std::set<std::string> unread = p.withdrawn;
    const auto read = [&](const Package &package) {
        for (const auto &a : package.assets)
            if (a.type == "efct" && unread.contains(rsr::lower(a.name)))
                try
                {
                    for (const auto &alternatives : efct_provider_references(package, a).materials)
                        for (const auto &name : alternatives)
                            out.materials.insert(rsr::lower(name));
                    unread.erase(rsr::lower(a.name));
                }
                catch (const std::exception &)
                {
                    // Unreadable here: another package may hold the effect too.
                }
    };
    for (const auto &package : loaded)
        if (reference_game_package(package.path))
            read(package);
    if (index && !unread.empty())
    {
        const std::vector<std::string> wanted(unread.begin(), unread.end());
        std::map<std::string, std::vector<std::filesystem::path>> holders;
        index->each_holder(wanted, [&](std::size_t at, const std::filesystem::path &package, std::string_view,
                                       std::string_view type) {
            if (type == "efct" && reference_game_package(package))
                holders[wanted[at]].push_back(package);
        });
        const auto shared = ReferencePackages::shared();
        for (const auto &[name, packages] : holders)
            for (const auto &path : packages)
            {
                if (!unread.contains(name))
                    break;
                try
                {
                    read(shared->open(path)->front());
                }
                catch (const std::exception &)
                {
                    // Unreadable package: the next holder is asked.
                }
            }
    }
    return out; // an effect no package holds cannot be picked either; its name stays listed
}
std::vector<ReferenceExhibit> reference_particle_exhibits()
{
    const auto &p = particle_profile();
    if (!p.error.empty())
        throw std::runtime_error(p.error);
    // The search result belongs to the game and the loaded packages; the same ones are not searched again.
    if (auto &s = running(); s && (s->searched.lock() != map_assets_packages() || s->index != installed_asset_index()))
        s.reset();
    std::vector<ReferenceExhibit> out;
    for (const auto &kind : p.kinds)
    {
        ReferenceExhibit x;
        x.name = kind.name;
        x.section = p.section;
        x.note = note_text(kind.note, "one like it");
        x.width = p.size.x;
        x.depth = p.size.y + (kind.replay ? p.replay_depth + p.replay_gap : 0);
        x.ready = [name = kind.kind] { return search_ready(name); };
        x.author = [kind](Editor &editor, Vec3 origin, std::string &error) {
            const auto before = editor.document();
            try
            {
                if (author(editor, kind, origin, error))
                    return true;
            }
            catch (const std::exception &e)
            {
                error = e.what();
            }
            std::string ignored;
            editor.apply_document(before, ignored);
            return false;
        };
        out.push_back(std::move(x));
    }
    return out;
}
std::vector<std::string> reference_particle_check(const Document &document)
{
    std::set<std::string> effects;
    for (const auto &item : collect_placed_effects(document).items)
        if (item.kind == PlacedEffect::Kind::particle && !item.asset.empty())
            effects.insert(item.asset);
    std::vector<std::string> problems;
    for (const auto &effect : effects)
        if (particle_profile().withdrawn.contains(rsr::lower(effect)))
            problems.push_back("The effect " + effect + " was withdrawn from the map but is still placed");
    try
    {
        for (auto &problem : map_particle_drawable_problems(
                 document, *complete_document_providers(effects_document(effects), map_assets_packages())))
            problems.push_back(std::move(problem));
    }
    catch (const std::exception &e)
    {
        problems.push_back(std::string("The packages of the effects could not be read: ") + e.what());
    }
    return problems;
}
} // namespace rsr::map
