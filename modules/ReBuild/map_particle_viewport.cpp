// Placed effects of a map in the ReBuild viewport (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "modules/ReBuild/map_particle_viewport.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"
#include "engine/efct_render.hpp"
#include "engine/map_asset_preview.hpp"
#include "engine/scene_effect_models.hpp"
#include "map_parallel.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include <foundation/core/render/preview/efct_alternate_view.h>
#include <DirectXMath.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
using Float3 = std::array<float, 3>;
std::string folded(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}
std::string value_of(const Entity &e, std::string_view key)
{
    const auto wanted = folded(key);
    for (const auto &[k, v] : e.properties)
        if (k.size() == key.size() && folded(k) == wanted)
            return v;
    return {};
}
std::vector<double> numbers(const std::string &text)
{
    std::vector<double> out;
    const char *at = text.c_str();
    for (char *end = nullptr;; at = end)
    {
        const double v = std::strtod(at, &end);
        if (end == at || !std::isfinite(v))
            return out;
        out.push_back(v);
    }
}
double number(const std::string &text, double fallback)
{
    const auto v = numbers(text);
    return v.empty() ? fallback : v[0];
}
Vec3 vector_of(const std::string &text)
{
    const auto v = numbers(text);
    return v.size() < 3 ? Vec3{} : Vec3{v[0], v[1], v[2]};
}
struct ClassRole
{
    bool drawn{};
    PlacedEffect::Kind kind{};
    std::string effect_key;
    std::vector<std::pair<int, std::string>> point_keys;
    const entity_previews::Beam *beam{}; // starts at the entity itself (entity-previews.json)
};
// The engine classes behind these are recognized by the keys only they read.
const ClassRole &class_role(std::string_view classname)
{
    static std::mutex mutex;
    static std::map<const void *, std::map<std::string, ClassRole>> cache; // per installed schema profile
    std::lock_guard lock(mutex);
    auto &roles = cache[rb_entity_schema_s3().data()];
    const auto name = folded(classname);
    if (const auto found = roles.find(name); found != roles.end())
        return found->second;
    auto &role = roles[name];
    const auto *schema = rb_find_entity_s3(classname);
    const auto has = [&](std::string_view key) {
        return schema && std::any_of(schema->fields.begin(), schema->fields.end(), [&](const S3EntityField &f) {
                   return f.is_key() && f.name.size() == key.size() && folded(f.name) == folded(key);
               });
    };
    if (const auto key = rb_class_role_key_s3(classname, "particle_effect"); !key.empty())
    {
        role.drawn = true;
        role.effect_key = key;
        constexpr std::string_view prefix = "cpoint";
        std::set<int> seen;
        if (schema)
            for (const auto &f : schema->fields)
            {
                const auto field = folded(f.name);
                if (!f.is_key() || field.size() <= prefix.size() || !field.starts_with(prefix) ||
                    !std::all_of(field.begin() + prefix.size(), field.end(),
                                 [](unsigned char c) { return std::isdigit(c); }))
                    continue;
                const int index = std::atoi(field.c_str() + prefix.size());
                if (seen.insert(index).second)
                    role.point_keys.push_back({index, field});
            }
    }
    else if (has("GlowProxySize") && has("model") && has("scale"))
    {
        role.drawn = true;
        role.kind = PlacedEffect::Kind::sprite;
        role.effect_key = "model";
    }
    else if (has("LightningStart") && has("LightningEnd") && has("BoltWidth") && has("texture"))
    {
        role.drawn = true;
        role.kind = PlacedEffect::Kind::beam;
        role.effect_key = "texture";
        role.point_keys = {{0, "LightningStart"}, {1, "LightningEnd"}};
    }
    else if (const auto *beam = entity_previews::beam(classname))
    {
        role.drawn = true;
        role.kind = PlacedEffect::Kind::beam;
        role.effect_key = beam->texture_key;
        role.beam = beam;
        if (!beam->end_target_key.empty())
            role.point_keys = {{1, beam->end_target_key}};
    }
    return role;
}
// Forward, right, up of Source angles (pitch yaw roll, degrees).
std::array<Vec3, 3> basis_of(Vec3 angles)
{
    constexpr double k = 3.14159265358979323846 / 180;
    const double sp = std::sin(angles.x * k), cp = std::cos(angles.x * k), sy = std::sin(angles.y * k),
                 cy = std::cos(angles.y * k), sr = std::sin(angles.z * k), cr = std::cos(angles.z * k);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
Float3 f3(Vec3 v)
{
    return {float(v.x), float(v.y), float(v.z)};
}
double dot3(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
struct Box
{
    Vec3 low{}, high{};
    bool valid{};
    void add(Vec3 a, Vec3 b)
    {
        if (!valid)
        {
            low = a;
            high = b;
            valid = true;
            return;
        }
        low = {std::min(low.x, a.x), std::min(low.y, a.y), std::min(low.z, a.z)};
        high = {std::max(high.x, b.x), std::max(high.y, b.y), std::max(high.z, b.z)};
    }
    void add_sphere(Vec3 c, double r) { add({c.x - r, c.y - r, c.z - r}, {c.x + r, c.y + r, c.z + r}); }
};
struct View
{
    Vec3 eye, right, up, forward;
    double px{}, py{}, far_plane{};
    bool sees(const Box &box) const
    {
        const Vec3 c{(box.low.x + box.high.x) / 2 - eye.x, (box.low.y + box.high.y) / 2 - eye.y,
                     (box.low.z + box.high.z) / 2 - eye.z};
        const Vec3 e{(box.high.x - box.low.x) / 2, (box.high.y - box.low.y) / 2, (box.high.z - box.low.z) / 2};
        const auto outside = [&](Vec3 n, double d) {
            return dot3(n, c) + d + std::abs(n.x) * e.x + std::abs(n.y) * e.y + std::abs(n.z) * e.z < 0;
        };
        const auto side = [&](Vec3 axis, double k) {
            return Vec3{forward.x + axis.x * k, forward.y + axis.y * k, forward.z + axis.z * k};
        };
        return !outside(forward, 0) && !outside({-forward.x, -forward.y, -forward.z}, far_plane) &&
               !outside(side(right, px), 0) && !outside(side(right, -px), 0) && !outside(side(up, py), 0) &&
               !outside(side(up, -py), 0);
    }
    double distance(const Box &box) const
    {
        const auto gap = [](double p, double low, double high) { return std::max({low - p, p - high, 0.}); };
        const Vec3 d{gap(eye.x, box.low.x, box.high.x), gap(eye.y, box.low.y, box.high.y),
                     gap(eye.z, box.low.z, box.high.z)};
        return std::sqrt(dot3(d, d));
    }
};
struct Texture // of a sprite or beam
{
    ComPtr<ID3D11ShaderResourceView> view;
    std::array<unsigned, 2> size{};
    bool additive{};
};
// One effect of the map with everything its simulation reads; immutable, shared with the worker.
struct Spec
{
    PlacedEffect item;
    std::vector<EfctControlPoint> points;
    std::shared_ptr<const MapParticlePreview> effect;
    std::shared_ptr<SceneEffectModels> models;
    std::optional<Texture> texture;
};
std::vector<EfctControlPoint> control_points(const PlacedEffect &item, const std::unordered_set<ObjectId> &moving,
                                             const MapParticleViewport::Transform &transform)
{
    std::vector<EfctControlPoint> out;
    for (const auto &p : item.points)
    {
        auto origin = p.origin;
        auto basis = basis_of(p.angles);
        if (transform && moving.contains(p.id))
            transform(origin, basis);
        out.push_back({p.index, f3(origin), f3(basis[0]), f3(basis[1]), f3(basis[2])});
    }
    return out;
}
struct Instance
{
    std::shared_ptr<const Spec> spec;
    std::optional<EfctLiveEffect> live;
    EfctCullRules rules;
    Box box;
    double unseen = 0;
    float ground = -1e30f; // no surface below
    bool visible = false, showed = false, models = false;
    std::uint64_t key_base = 0, last_key = 0;
    int group = -1;
    std::string error;
    // This step
    std::vector<EfctPreviewDraw::SnapshotBatch> batches;
    std::vector<EfctNativeDraw::Model> model_items;
    double depth = 0;
};
struct Group // one renderer: its visibility context tracks a fixed number of query keys
{
    EfctPreviewDraw::Snapshot snapshot;
    struct Range
    {
        ObjectId id{};
        std::size_t first{}, count{};
    };
    std::vector<Range> ranges;
};
struct Result
{
    std::vector<Group> groups;
    std::map<std::shared_ptr<SceneEffectModels>, std::vector<EfctNativeDraw::Model>> models;
    std::map<ObjectId, std::string> errors;
    bool empty() const
    {
        return models.empty() &&
               std::all_of(groups.begin(), groups.end(), [](const Group &g) { return g.snapshot.batches.empty(); });
    }
};
struct Step
{
    std::shared_ptr<const std::vector<std::shared_ptr<const Spec>>> specs;
    std::vector<std::pair<ObjectId, float>> grounds;
    std::shared_ptr<const std::set<ObjectId>> rejected; // the renderer refused these
    View view;
    EfctRenderOptions options;
    double seconds = 0;
    std::unique_ptr<Result> spent; // freed on the worker
};
void preview_basis(const std::array<Vec3, 2> &source, EfctPreviewGeometry::Basis &out)
{
    out.right = {float(source[0].x), float(source[0].z), float(source[0].y)};
    out.up = {float(source[1].x), float(source[1].z), float(source[1].y)};
}
// Simulation state. Only the running step touches it; steps never overlap.
struct Simulation
{
    // EfctPixelVisibilityContext tracks this many collections per context.
    static constexpr std::size_t query_keys = 256;
    std::map<ObjectId, Instance> instances;
    std::vector<std::size_t> group_keys;
    std::vector<std::uint64_t> group_epochs;
    std::uint64_t next_key = 0;
    std::shared_ptr<const std::vector<std::shared_ptr<const Spec>>> specs;

    void drop(std::map<ObjectId, Instance>::iterator at)
    {
        auto &i = at->second;
        if (i.group >= 0)
        {
            const auto g = std::size_t(i.group);
            group_keys[g] -= std::min<std::size_t>(group_keys[g], std::size_t(i.last_key - i.key_base));
            ++group_epochs[g]; // the context forgets the removed keys
        }
        instances.erase(at);
    }
    void reconcile(const Step &step)
    {
        for (const auto &[id, ground] : step.grounds)
            if (const auto found = instances.find(id); found != instances.end())
                found->second.ground = ground;
        if (specs == step.specs)
            return;
        specs = step.specs;
        std::set<ObjectId> kept;
        for (const auto &spec : *specs)
        {
            const auto id = spec->item.id;
            kept.insert(id);
            const auto found = instances.find(id);
            if (found != instances.end())
            {
                auto &old = found->second;
                if (old.spec == spec)
                    continue;
                if (old.spec->effect == spec->effect && old.spec->item.kind == spec->item.kind && spec->effect)
                {
                    if (old.spec->points != spec->points)
                    {
                        if (old.live)
                            old.live->set_control_points(spec->points);
                        reach(old, *spec);
                    }
                    old.spec = spec;
                    continue;
                }
                const float ground = old.ground;
                drop(found);
                instances[id].ground = ground;
            }
            auto &fresh = instances[id];
            fresh.spec = spec;
            if (spec->effect)
            {
                fresh.rules = efct_cull_rules(*spec->effect->program);
                fresh.models = efct_program_draws_models(*spec->effect->program);
                fresh.key_base = next_key;
                fresh.last_key = next_key += spec->effect->materials.size() + 1;
            }
            reach(fresh, *spec);
        }
        for (auto at = instances.begin(); at != instances.end();)
        {
            const auto here = at++;
            if (!kept.contains(here->first))
                drop(here);
        }
    }
    static Vec3 origin(const Spec &spec)
    {
        const auto &p = spec.points.front().position;
        return {p[0], p[1], p[2]};
    }
    static void reach(Instance &i, const Spec &spec)
    {
        if (spec.effect)
            i.box.add_sphere(origin(spec), efct_program_info(*spec.effect->program).fit_distance);
    }
    // A sprite or a beam as the one quad it is.
    static void quad(Instance &i, const View &view)
    {
        const auto &spec = *i.spec;
        const auto &item = spec.item;
        const auto &texture = *spec.texture;
        EfctPreviewGeometry::Sprite s{};
        const auto a = origin(spec);
        Vec3 center = a;
        std::array<Vec3, 2> axes{view.right, view.up};
        double half_width = texture.size[0] * item.size / 2, half_height = texture.size[1] * item.size / 2;
        if (item.kind == PlacedEffect::Kind::beam)
        {
            const auto &e = spec.points.back().position;
            const Vec3 d{e[0] - a.x, e[1] - a.y, e[2] - a.z};
            const double length = std::sqrt(dot3(d, d));
            center = {a.x + d.x / 2, a.y + d.y / 2, a.z + d.z / 2};
            const Vec3 look{center.x - view.eye.x, center.y - view.eye.y, center.z - view.eye.z};
            Vec3 side{look.y * d.z - look.z * d.y, look.z * d.x - look.x * d.z, look.x * d.y - look.y * d.x};
            const double n = std::sqrt(dot3(side, side));
            i.box = {};
            i.box.add_sphere(center, length / 2 + item.size);
            if (!(length > 0) || !(n > 0)) // seen exactly end on
                return;
            axes = {Vec3{side.x / n, side.y / n, side.z / n}, Vec3{d.x / length, d.y / length, d.z / length}};
            half_width = item.size / 2;
            half_height = length / 2;
        }
        else
        {
            i.box = {};
            i.box.add_sphere(center, std::hypot(half_width, half_height));
            if (item.oriented)
            {
                const auto &r = spec.points.front().right, &u = spec.points.front().up;
                axes = {Vec3{r[0], r[1], r[2]}, Vec3{u[0], u[1], u[2]}};
            }
        }
        i.visible = view.sees(i.box);
        if (!i.visible || !(half_width > 0) || !(half_height > 0))
            return;
        s.center = {float(center.x), float(center.z), float(center.y)};
        s.halfWidth = float(half_width);
        s.halfHeight = float(half_height);
        s.rgba = {item.color[0], item.color[1], item.color[2], item.color[3]};
        s.uv = {0, 0, 1, 1};
        EfctPreviewGeometry::Basis basis;
        preview_basis(axes, basis);
        s.orientedBasis = basis;
        EfctPreviewDraw::SnapshotBatch batch;
        batch.rgbaTexture = texture.view;
        batch.blend = item.additive || texture.additive ? EfctPreviewDraw::Blend::PremultipliedAdd
                                                        : EfctPreviewDraw::Blend::PremultipliedOver;
        batch.origin = s.center;
        batch.sprites.push_back(std::move(s));
        i.batches.push_back(std::move(batch));
    }
    static void simulate(Instance &i, const Step &step, bool create)
    {
        auto &spec = *i.spec;
        if (!spec.effect)
        {
            if (spec.texture)
                quad(i, step.view);
            return;
        }
        auto options = step.options;
        options.ground_height = i.ground;
        options.collection_key_base = i.key_base;
        if (!i.live)
        {
            if (!create)
                return;
            i.live.emplace(spec.effect->program, std::uint32_t(spec.item.id ^ (spec.item.id >> 32)), spec.points,
                           options);
        }
        else
        {
            // Out of view it runs on for the time the effect's own data gives, then holds its state until seen.
            i.unseen = i.visible ? 0 : i.unseen + step.seconds;
            if (!i.visible && i.unseen > i.rules.sleep_seconds)
                return;
            i.live->advance(step.seconds, options);
        }
        Float3 low, high;
        if (i.live->bounds(low, high))
            i.box.add({low[0], low[1], low[2]}, {high[0], high[1], high[2]});
        // Models are named by the frame, so an unseen effect still asks for the ones it will need.
        if (!i.visible && !i.models && (i.showed || !i.live->live_particles()))
        {
            i.showed = i.showed || i.live->live_particles() > 0;
            return;
        }
        auto frame = i.live->frame(spec.effect->materials, options);
        for (const auto &b : frame.snapshot.batches)
        {
            i.showed = i.showed || !b.sprites.empty() || !b.trails.empty();
            for (const auto &s : b.sprites) // light glows reach past the particle they belong to
                if (!b.synthetic2D && !b.alternateView)
                    i.box.add_sphere({s.center[0], s.center[2], s.center[1]}, std::hypot(s.halfWidth, s.halfHeight));
        }
        for (const auto &m : frame.extra.models)
        {
            i.showed = true;
            if (spec.models)
                i.box.add_sphere({m.origin[0], m.origin[1], m.origin[2]}, spec.models->radius(m.model) * m.scale);
        }
        i.model_items = std::move(frame.extra.models);
        if (i.visible)
            i.batches = std::move(frame.snapshot.batches);
    }
    void assign_group(Instance &i)
    {
        const auto keys = std::size_t(i.last_key - i.key_base);
        const bool queries = std::any_of(i.batches.begin(), i.batches.end(), [](const auto &b) {
            return b.commonView && EfctSpriteCommonView::NeedsQuery(*b.commonView);
        });
        if (!queries || i.group >= 0)
            return;
        std::size_t g = 0;
        while (g < group_keys.size() && group_keys[g] && group_keys[g] + keys > query_keys)
            ++g;
        if (g == group_keys.size())
        {
            group_keys.push_back(0);
            group_epochs.push_back(1);
        }
        group_keys[g] += keys;
        i.group = int(g);
    }
    std::unique_ptr<Result> run(Step step)
    {
        step.spent.reset();
        reconcile(step);
        std::vector<Instance *> all;
        std::vector<char> create;
        std::size_t warming = 0;
        const std::size_t width = map_available_cpus();
        for (auto &[id, i] : instances)
        {
            i.batches.clear();
            i.model_items.clear();
            if (!i.error.empty() || step.rejected->contains(id))
                continue;
            if (i.spec->effect)
            {
                i.visible = i.box.valid && step.view.sees(i.box);
                if (i.visible && !i.rules.distance_exempt)
                {
                    const double d = step.view.distance(i.box);
                    i.visible = d >= i.rules.minimum_distance &&
                                (!(i.rules.maximum_distance > 0) || d <= i.rules.maximum_distance);
                }
            }
            all.push_back(&i);
            // Unseen effects start (their warm-up is the expensive part) as many per step as there are threads.
            create.push_back(i.live || i.visible || !i.spec->effect || warming++ < width);
        }
        ParallelOptions options;
        options.prompt = true; // the viewport shows this step next
        map_parallel_for(all.size(), options, [&](std::size_t n) {
            auto &i = *all[n];
            try
            {
                simulate(i, step, create[n]);
            }
            catch (const std::exception &e)
            {
                i.error = e.what();
                i.live.reset();
                i.batches.clear();
                i.model_items.clear();
            }
        });
        auto out = std::make_unique<Result>();
        std::vector<Instance *> drawn;
        for (auto &[id, i] : instances)
        {
            if (i.error.empty() && i.live && !i.showed && i.live->completed_runs())
                out->errors[id] = "it ran to its end without showing a particle";
            else if (!i.error.empty())
                out->errors[id] = i.error;
            if (!i.model_items.empty() && i.spec->models)
            {
                auto &models = out->models[i.spec->models];
                models.insert(models.end(), std::make_move_iterator(i.model_items.begin()),
                              std::make_move_iterator(i.model_items.end()));
            }
            if (i.batches.empty())
                continue;
            assign_group(i);
            const auto o = origin(*i.spec);
            const Vec3 d{o.x - step.view.eye.x, o.y - step.view.eye.y, o.z - step.view.eye.z};
            i.depth = dot3(d, d);
            drawn.push_back(&i);
        }
        std::stable_sort(drawn.begin(), drawn.end(),
                         [](const Instance *a, const Instance *b) { return a->depth > b->depth; });
        if (group_keys.empty())
        {
            group_keys.push_back(0);
            group_epochs.push_back(1);
        }
        out->groups.resize(group_keys.size());
        for (std::size_t g = 0; g < group_keys.size(); ++g)
        {
            out->groups[g].snapshot.sourceRevision = 1;
            out->groups[g].snapshot.visibilityEpoch = group_epochs[g];
        }
        for (auto *i : drawn)
        {
            auto &group = out->groups[std::size_t(std::max(i->group, 0))];
            auto &batches = group.snapshot.batches;
            group.ranges.push_back({i->spec->item.id, batches.size(), i->batches.size()});
            batches.insert(batches.end(), std::make_move_iterator(i->batches.begin()),
                           std::make_move_iterator(i->batches.end()));
            i->batches.clear();
        }
        return out;
    }
};
// What the UI thread and the running step share.
struct Shared
{
    std::mutex mutex;
    std::unique_ptr<Result> finished;
    bool running = false;
    Simulation simulation;
};
// The part of the runtime report that means something is missing from the picture.
std::string missing_parts(const std::string &status)
{
    std::string out;
    for (std::size_t at = 0; at < status.size();)
    {
        const auto end = std::min(status.find("; ", at), status.size());
        const auto part = status.substr(at, end - at);
        if (part.starts_with("unsupported:") || part.starts_with("not drawn:"))
            out += (out.empty() ? "" : "; ") + part;
        at = end + 2;
    }
    return out;
}
}
bool placed_effect_class(std::string_view classname)
{
    return class_role(classname).drawn;
}
bool PlacedEffects::reached_by(ObjectId id, const Entity *now) const
{
    if (ids.contains(id))
        return true;
    if (!now)
        return false;
    if (placed_effect_class(value_of(*now, "classname")))
        return true;
    const auto name = value_of(*now, "targetname");
    return !name.empty() && targets.contains(folded(name));
}
PlacedEffects collect_placed_effects(const Document &document, const std::function<bool(const Entity &)> &hidden)
{
    static std::atomic<std::uint64_t> serial{0};
    PlacedEffects out;
    out.serial = ++serial;
    std::vector<std::pair<const Entity *, const ClassRole *>> found;
    for (const auto &e : document.entities)
        if (const auto &role = class_role(value_of(e, "classname")); role.drawn)
        {
            out.ids.insert(e.id);
            if (hidden && hidden(e))
                continue;
            found.push_back({&e, &role});
            for (const auto &[index, key] : role.point_keys)
                if (const auto target = value_of(e, key); !target.empty())
                    out.targets.insert(folded(target));
        }
    std::unordered_map<std::string, const Entity *> named;
    if (!out.targets.empty())
        for (const auto &e : document.entities)
            if (auto name = folded(value_of(e, "targetname")); !name.empty() && out.targets.contains(name))
                named.try_emplace(std::move(name), &e);
    for (const auto &[e, role] : found)
    {
        PlacedEffect item;
        item.kind = role->kind;
        item.id = e->id;
        item.classname = value_of(*e, "classname");
        item.asset = role->beam && !role->beam->texture.empty() ? role->beam->texture : value_of(*e, role->effect_key);
        const auto point = [&](int index, const Entity &at) {
            return PlacedEffect::Point{index, at.id, at.origin(), vector_of(value_of(at, "angles"))};
        };
        if (item.kind != PlacedEffect::Kind::beam || role->beam)
            item.points.push_back(point(0, *e));
        if (role->beam && role->beam->end_target_key.empty())
        {
            // A point of the entity itself, so it moves and turns with it.
            auto end = point(1, *e);
            const auto forward = basis_of(end.angles)[0];
            const auto reach = role->beam->length(*e);
            end.origin = {end.origin.x + forward.x * reach, end.origin.y + forward.y * reach,
                          end.origin.z + forward.z * reach};
            item.points.push_back(end);
        }
        for (const auto &[index, key] : role->point_keys)
            if (const auto target = named.find(folded(value_of(*e, key))); target != named.end())
            {
                item.points.push_back(point(index, *target->second));
                out.ids.insert(target->second->id);
            }
        if (item.kind != PlacedEffect::Kind::particle)
        {
            const bool beam = item.kind == PlacedEffect::Kind::beam;
            if (beam && item.points.size() != 2)
                continue; // an end is not in the map, so there is no beam
            item.size = role->beam ? role->beam->width(*e)
                                   : number(value_of(*e, beam ? "BoltWidth" : "scale"), beam ? 0 : 1);
            const auto color = numbers(value_of(*e, "rendercolor"));
            const double hdr = number(value_of(*e, "HDRColorScale"), 1);
            for (std::size_t c = 0; c < 3; ++c)
                item.color[c] =
                    float((color.size() < 3 ? 1. : std::pow(std::clamp(color[c] / 255, 0., 1.), 2.2)) * hdr);
            item.color[3] = float(std::clamp(number(value_of(*e, "renderamt"), 255) / 255, 0., 1.));
            // Source render modes that add to the scene: glow, additive, additive frame blend, world space glow.
            // Beams always add.
            const int mode = int(number(value_of(*e, "rendermode"), 0));
            item.additive = beam || mode == 3 || mode == 5 || mode == 7 || mode == 9;
            item.oriented = !beam && rb_find_entity_s3(item.classname) &&
                            folded(rb_find_entity_s3(item.classname)->native_class).find("oriented") !=
                                std::string::npos;
        }
        out.items.push_back(std::move(item));
    }
    return out;
}
struct MapParticleViewport::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ShaderResourceView> glow, strip;
    PlacedEffects effects;
    std::uint64_t asset_revision = ~std::uint64_t{0}, catalog_revision = ~std::uint64_t{0};
    bool specs_dirty = true;
    std::map<std::string, std::shared_ptr<const MapParticlePreview>> loaded;
    std::map<std::string, Texture> textures;
    std::set<std::string> imageless; // materials without a texture to draw
    std::map<std::shared_ptr<const std::vector<Package>>, std::shared_ptr<SceneEffectModels>> models;
    std::shared_ptr<const std::vector<std::shared_ptr<const Spec>>> specs =
        std::make_shared<std::vector<std::shared_ptr<const Spec>>>();
    std::shared_ptr<const std::vector<std::shared_ptr<const Spec>>> posted = specs; // by the last step
    std::unordered_set<ObjectId> moving;
    Transform transform;
    struct Ground
    {
        std::uint64_t revision = ~std::uint64_t{0};
        Vec3 origin{};
    };
    std::unordered_map<ObjectId, Ground> grounds;
    std::size_t ground_cursor = 0;
    std::vector<std::pair<ObjectId, float>> ground_updates;
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::unique_ptr<Result> current;
    std::vector<std::unique_ptr<EfctPreviewDraw::Renderer>> renderers;
    std::map<ObjectId, std::string> refused; // by the renderer, until the assets change
    std::shared_ptr<const std::set<ObjectId>> rejected = std::make_shared<std::set<ObjectId>>();
    std::shared_ptr<std::atomic<bool>> preparing = std::make_shared<std::atomic<bool>>(false);
    std::chrono::steady_clock::time_point stepped{}, drawn{};
    std::vector<std::string> problems;
    bool problems_dirty = true;

    // Rebuilt only for the effects that changed, so the simulation keeps all others.
    void build_specs()
    {
        std::map<ObjectId, std::shared_ptr<const Spec>> old;
        for (const auto &s : *specs)
            old[s->item.id] = s;
        auto next = std::make_shared<std::vector<std::shared_ptr<const Spec>>>();
        for (const auto &item : effects.items)
        {
            auto spec = std::make_shared<Spec>();
            spec->item = item;
            spec->points = control_points(item, moving, transform);
            if (item.kind == PlacedEffect::Kind::particle)
            {
                const auto found = loaded.find(item.asset);
                if (found == loaded.end())
                    continue;
                spec->effect = found->second;
                auto &m = models[spec->effect->packages];
                if (!m && efct_program_draws_models(*spec->effect->program))
                    m = std::make_shared<SceneEffectModels>(device.Get(), spec->effect->packages);
                spec->models = m;
            }
            else if (const auto found = textures.find(item.asset); found != textures.end())
                spec->texture = found->second;
            else
                continue;
            if (const auto before = old.find(item.id); before != old.end())
            {
                const auto &b = *before->second;
                if (b.item == spec->item && b.points == spec->points && b.effect == spec->effect &&
                    b.models == spec->models &&
                    (!b.texture || (spec->texture && b.texture->view == spec->texture->view)))
                {
                    next->push_back(before->second);
                    continue;
                }
            }
            next->push_back(std::move(spec));
        }
        specs = std::move(next);
        specs_dirty = false;
    }
    void find_ground(const std::function<std::optional<double>(Vec3)> &ground, std::uint64_t revision)
    {
        // One trace per frame keeps the frame time even; a new effect has none below it until its turn.
        for (std::size_t tried = 0; tried < specs->size(); ++tried)
        {
            const auto &spec = *(*specs)[ground_cursor++ % specs->size()];
            if (!spec.effect)
                continue;
            const auto &p = spec.points.front().position;
            const Vec3 origin{p[0], p[1], p[2]};
            auto &known = grounds[spec.item.id];
            if (known.revision == revision && known.origin == origin)
                continue;
            known = {revision, origin};
            const auto height = ground(origin);
            ground_updates.push_back({spec.item.id, height ? float(*height) : -1e30f});
            return;
        }
    }
    void list_problems()
    {
        problems_dirty = false;
        std::set<std::string> rows;
        const auto label = [](const PlacedEffect &item) {
            return item.classname + (item.asset.empty() ? " " + std::to_string(item.id) : ": " + item.asset);
        };
        std::map<ObjectId, const PlacedEffect *> items;
        for (const auto &item : effects.items)
        {
            items[item.id] = &item;
            if (item.asset.empty())
                rows.insert(label(item) + " has no " + (item.kind == PlacedEffect::Kind::particle ? "effect" : "material") +
                            " set");
            else if (imageless.contains(item.asset))
                rows.insert(label(item) + " is not drawn: its material has no image");
            else if (const auto found = loaded.find(item.asset);
                     item.kind == PlacedEffect::Kind::particle && found != loaded.end())
                if (const auto parts = missing_parts(efct_program_info(*found->second->program).runtime_status);
                    !parts.empty())
                    rows.insert(label(item) + " is drawn without some parts (" + parts + ")");
        }
        const auto add = [&](const std::map<ObjectId, std::string> &errors) {
            for (const auto &[id, reason] : errors)
                if (const auto item = items.find(id); item != items.end())
                    rows.insert(label(*item->second) + " is not drawn: " + reason);
        };
        add(refused);
        if (current)
        {
            add(current->errors);
            for (const auto &[owner, list] : current->models)
                for (const auto &m : list)
                    if (const auto reason = owner->problem(m.model); !reason.empty())
                        rows.insert("Effect model " + m.model + " is not drawn: " + reason);
        }
        problems.assign(rows.begin(), rows.end());
    }
};
MapParticleViewport::MapParticleViewport() : impl_(std::make_unique<Impl>()) {}
MapParticleViewport::~MapParticleViewport() = default;
void MapParticleViewport::update(const PlacedEffects &effects, ID3D11Device *device)
{
    auto &s = *impl_;
    s.device = device;
    const bool changed = s.effects.serial != effects.serial;
    if (changed)
        s.effects = effects;
    const auto assets = map_assets_revision(), catalog = map_assets_catalog_revision();
    if (!changed && assets == s.asset_revision && catalog == s.catalog_revision)
        return;
    if (assets != s.asset_revision || catalog != s.catalog_revision)
        if (!s.refused.empty())
        {
            s.refused.clear();
            s.rejected = std::make_shared<std::set<ObjectId>>();
        }
    s.asset_revision = assets;
    s.catalog_revision = catalog;
    std::map<std::string, std::shared_ptr<const MapParticlePreview>> loaded;
    std::map<std::string, Texture> textures;
    std::set<std::string> imageless;
    std::set<std::shared_ptr<const std::vector<Package>>> owners;
    {
        std::lock_guard lock(map_assets_mutex());
        for (const auto &item : s.effects.items)
        {
            if (item.asset.empty())
                continue;
            if (item.kind == PlacedEffect::Kind::particle)
            {
                if (loaded.contains(item.asset))
                    continue;
                if (auto effect = map_assets_get_particle(item.asset); effect && effect->program)
                {
                    owners.insert(effect->packages);
                    loaded.emplace(item.asset, std::move(effect));
                }
                else
                    map_assets_request_particle(item.asset);
            }
            else if (!textures.contains(item.asset))
            {
                const auto *material = map_assets_get_material(item.asset);
                if (!material)
                {
                    map_assets_request_material(item.asset);
                    continue;
                }
                Texture t;
                t.view = material->texture_hold(0);
                if (!t.view)
                    t.view = material->texture_hold(2);
                t.size = material->mapping_size;
                if (!t.size[0] || !t.size[1])
                    t.size = material->texture_dimensions(0);
                t.additive = material->additive;
                if (t.view)
                    textures.emplace(item.asset, std::move(t));
                else
                    imageless.insert(item.asset);
            }
        }
    }
    std::erase_if(s.models, [&](const auto &m) { return !owners.contains(m.first); });
    s.loaded = std::move(loaded);
    s.textures = std::move(textures);
    s.imageless = std::move(imageless);
    s.specs_dirty = s.problems_dirty = true;
}
void MapParticleViewport::set_preview(std::span<const ObjectId> moving, const Transform &transform)
{
    auto &s = *impl_;
    if (!transform && !s.transform)
        return;
    s.moving.clear();
    if (transform)
        for (const auto id : moving)
            if (s.effects.ids.contains(id))
                s.moving.insert(id);
    if (s.moving.empty() && !s.transform)
        return;
    s.transform = s.moving.empty() ? Transform{} : transform;
    s.specs_dirty = true;
}
void MapParticleViewport::step(const ParticleViewFrame &view,
                               const std::function<std::optional<double>(Vec3)> &ground,
                               std::uint64_t ground_revision)
{
    auto &s = *impl_;
    if (s.specs_dirty)
        s.build_specs();
    std::unique_ptr<Result> spent;
    {
        std::lock_guard lock(s.shared->mutex);
        if (s.shared->running)
            return;
        if (s.shared->finished)
        {
            spent = std::move(s.current);
            s.current = std::move(s.shared->finished);
            s.problems_dirty =
                s.problems_dirty || (spent ? spent->errors != s.current->errors : !s.current->errors.empty());
        }
    }
    if (s.specs->empty() && s.posted == s.specs)
        return;
    s.posted = s.specs;
    if (!s.specs->empty())
        s.find_ground(ground, ground_revision);
    if (!s.glow && s.device)
        scene_effect_textures(s.device.Get(), s.glow, s.strip);
    Step step;
    const auto now = std::chrono::steady_clock::now();
    // The engine bounds a frame to 0.1 s as well, so a stall slows effects down instead of skipping them ahead.
    step.seconds = s.stepped.time_since_epoch().count()
                       ? std::min(.1, std::chrono::duration<double>(now - s.stepped).count())
                       : 0;
    s.stepped = now;
    step.specs = s.specs;
    step.grounds.swap(s.ground_updates);
    step.rejected = s.rejected;
    step.view = {view.eye, view.right, view.up, view.forward, view.projection_x, view.projection_y, view.far_plane};
    step.spent = std::move(spent);
    auto &o = step.options;
    o.placeholder_materials = true;
    o.source_revision = 1;
    o.camera_source = f3(view.eye);
    o.camera_forward_source = f3(view.forward);
    o.glow_texture = s.glow;
    o.strip_texture = s.strip;
    o.has_view = true;
    const std::array<Vec3, 3> axes{view.right, view.up, view.forward};
    for (std::size_t row = 0; row < 3; ++row)
    {
        const auto a = f3(axes[row]);
        for (std::size_t c = 0; c < 3; ++c)
            o.world_to_view[row * 4 + c] = a[c];
        o.world_to_view[row * 4 + 3] = float(-dot3(axes[row], view.eye));
    }
    o.world_to_view[12] = o.world_to_view[13] = o.world_to_view[14] = 0;
    o.world_to_view[15] = 1;
    for (std::size_t c = 0; c < 4; ++c)
    {
        o.world_to_clip[c] = o.world_to_view[c] * view.projection_x;
        o.world_to_clip[4 + c] = o.world_to_view[4 + c] * view.projection_y;
        o.world_to_clip[8 + c] = o.world_to_view[8 + c] * view.projection33 + (c == 3 ? view.projection43 : 0.f);
        o.world_to_clip[12 + c] = o.world_to_view[8 + c];
    }
    o.screen_width = float(view.width);
    o.screen_height = float(view.height);
    o.fov_degrees = float(2 * std::atan(1. / view.projection_x) * 180 / 3.14159265358979323846);
    s.shared->running = true;
    // The step owns what it needs, so closing the viewport never waits for it.
    map_parallel_post([shared = s.shared, step = std::make_shared<Step>(std::move(step))] {
        std::unique_ptr<Result> result;
        try
        {
            result = shared->simulation.run(std::move(*step));
        }
        catch (const std::exception &)
        {
            // Nothing of this step is shown; the next one starts from the same state.
        }
        std::lock_guard lock(shared->mutex);
        shared->finished = std::move(result);
        shared->running = false;
    }, true);
}
bool MapParticleViewport::draws() const
{
    return impl_->current && !impl_->current->empty();
}
void MapParticleViewport::draw(const ParticleViewFrame &view)
{
    using namespace DirectX;
    auto &s = *impl_;
    if (!draws())
        return;
    const auto now = std::chrono::steady_clock::now();
    const float seconds =
        s.drawn.time_since_epoch().count() ? std::chrono::duration<float>(now - s.drawn).count() : 0.f;
    s.drawn = now;
    // Preview axes are Source with Y and Z exchanged; row vectors.
    const auto swapped = [](Vec3 v) { return EfctPreviewGeometry::Vec3{float(v.x), float(v.z), float(v.y)}; };
    const auto r = swapped(view.right), u = swapped(view.up), f = swapped(view.forward), eye = swapped(view.eye);
    XMFLOAT4X4 to_view{};
    for (int i = 0; i < 3; ++i)
    {
        to_view.m[i][0] = r[std::size_t(i)];
        to_view.m[i][1] = u[std::size_t(i)];
        to_view.m[i][2] = f[std::size_t(i)];
    }
    to_view._41 = float(-dot3(view.right, view.eye));
    to_view._42 = float(-dot3(view.up, view.eye));
    to_view._43 = float(-dot3(view.forward, view.eye));
    to_view._44 = 1;
    XMFLOAT4X4 projection{};
    projection._11 = view.projection_x;
    projection._22 = view.projection_y;
    projection._33 = view.projection33;
    projection._34 = 1;
    projection._43 = view.projection43;
    const auto alternate_projection = EfctAlternateView::Projection(projection, {}, view.near_plane);
    XMFLOAT4X4 matrix, alternate;
    XMStoreFloat4x4(&matrix, XMLoadFloat4x4(&to_view) * XMLoadFloat4x4(&projection));
    XMStoreFloat4x4(&alternate, XMLoadFloat4x4(&to_view) * XMLoadFloat4x4(&alternate_projection));
    const D3D11_VIEWPORT viewport{0, 0, float(view.width), float(view.height), 0, 1};
    ID3D11ShaderResourceView *none = nullptr;
    for (const auto &[owner, items] : s.current->models)
    {
        for (UINT slot = 0; slot < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT; ++slot)
            view.context->PSSetShaderResources(slot, 1, &none); // the depth is a target now
        view.context->OMSetRenderTargets(1, &view.color, view.depth_write);
        view.context->RSSetViewports(1, &viewport);
        owner->adopt();
        std::vector<EfctNativeDraw::Model> missing;
        try
        {
            missing = owner->draw(view.context, items, matrix, view.native, view.color, view.depth_write);
        }
        catch (const std::exception &e)
        {
            const auto row = std::string("Effect models are not drawn: ") + e.what();
            if (std::find(s.problems.begin(), s.problems.end(), row) == s.problems.end())
                s.problems.push_back(row);
        }
        if (!missing.empty() && !s.preparing->exchange(true))
        {
            s.problems_dirty = true;
            map_parallel_post([owner = owner, preparing = s.preparing, missing = std::move(missing)] {
                try
                {
                    owner->prepare(missing);
                }
                catch (const std::exception &)
                {
                    // The model stays missing and is asked for again.
                }
                preparing->store(false);
            });
        }
    }
    view.context->OMSetRenderTargets(1, &view.color, view.depth_read);
    view.context->RSSetViewports(1, &viewport);
    const EfctPreviewGeometry::Basis basis{r, u};
    const EfctPreviewDraw::DepthInput depth{view.depth, view.projection33, view.projection43};
    auto &groups = s.current->groups;
    while (s.renderers.size() < groups.size())
        s.renderers.push_back(std::make_unique<EfctPreviewDraw::Renderer>());
    for (std::size_t g = 0; g < groups.size(); ++g)
    {
        if (groups[g].snapshot.batches.empty())
            continue;
        const auto submit = [&](const EfctPreviewDraw::Snapshot &snapshot, float elapsed) {
            s.renderers[g]->Draw(view.device, view.context, snapshot, basis, matrix, true, &depth, &eye, &alternate, &f,
                                 elapsed);
        };
        try
        {
            submit(groups[g].snapshot, seconds);
        }
        catch (const std::exception &)
        {
            // One effect the renderer refuses must not take the others with it: find it, leave it out, say why.
            for (const auto &range : groups[g].ranges)
            {
                EfctPreviewDraw::Snapshot one;
                one.sourceRevision = groups[g].snapshot.sourceRevision;
                one.visibilityEpoch = groups[g].snapshot.visibilityEpoch;
                one.batches.assign(groups[g].snapshot.batches.begin() + std::ptrdiff_t(range.first),
                                   groups[g].snapshot.batches.begin() + std::ptrdiff_t(range.first + range.count));
                try
                {
                    submit(one, 0);
                }
                catch (const std::exception &e)
                {
                    s.refused[range.id] = e.what();
                    s.problems_dirty = true;
                }
            }
            auto rejected = std::make_shared<std::set<ObjectId>>();
            for (const auto &[id, reason] : s.refused)
                rejected->insert(id);
            s.rejected = std::move(rejected);
        }
    }
    view.context->OMSetRenderTargets(0, nullptr, nullptr);
}
const std::vector<std::string> &MapParticleViewport::problems() const
{
    if (impl_->problems_dirty)
        impl_->list_problems();
    return impl_->problems;
}
std::vector<std::string> map_particle_drawable_problems(const Document &document, std::span<const Package> packages)
{
    std::vector<std::string> out;
    std::map<std::string, std::string> checked; // effect name -> reason, empty when it draws
    for (const auto &item : collect_placed_effects(document).items)
    {
        if (item.kind != PlacedEffect::Kind::particle)
            continue;
        const auto label = item.classname + " " + std::to_string(item.id);
        if (item.asset.empty())
        {
            out.push_back(label + " has no effect set");
            continue;
        }
        auto [at, fresh] = checked.try_emplace(item.asset);
        if (fresh)
            at->second = [&]() -> std::string {
                const Package *package = nullptr;
                const Asset *asset = nullptr;
                for (const auto &p : packages)
                    for (const auto &a : p.assets)
                        if (a.type == "efct" && a.name == item.asset)
                        {
                            if (asset && asset->guid != a.guid)
                                return "2 different effects have this name";
                            if (!asset)
                            {
                                package = &p;
                                asset = &a;
                            }
                        }
                if (!asset)
                    return "no loaded package holds it";
                try
                {
                    const auto compiled = compile_efct(inspect_efct(*package, *asset), packages);
                    if (!compiled.program)
                        return compiled.blocker.empty() ? "its operators are not supported" : compiled.blocker;
                    if (const auto parts = missing_parts(efct_program_info(*compiled.program).runtime_status);
                        !parts.empty())
                        return parts;
                    for (const double time : efct_sample_times(*compiled.program))
                        if (!sample_efct(*compiled.program, time).particles.empty())
                            return {};
                    return "it shows no particle at any time";
                }
                catch (const std::exception &e)
                {
                    return e.what();
                }
            }();
        if (!at->second.empty())
            out.push_back(label + " draws nothing: " + item.asset + ": " + at->second);
    }
    return out;
}
}
