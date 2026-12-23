// Showcase section of the reference map (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_props.hpp"

#include "map_reference_exhibits.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/load_trace.hpp"
#include "formats/map_model_parts.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <execution>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

namespace rsr::map
{
namespace
{
// Joints and floors that meet are allowed the rounding of packed positions, in units.
constexpr double kTouch = 0.5;

struct Step
{
    std::string part;          // empty: `turn` or `side` only
    std::optional<Vec3> aim;   // where the part's side outlet, or the part itself, points
    std::optional<Vec3> turn;  // the wall goes on this way, without a corner part
    std::vector<Step> branch;  // what goes on from the side outlet; for a wall, from its face towards `side`
    std::optional<Vec3> side;
};
struct Cell // 1 thing with its own ground: a model, a stack or a run
{
    struct Item
    {
        std::string model;
        Vec3 at{};
        double yaw{};
    };
    std::vector<Item> items; // each rests on what is already under it
    std::vector<Step> run;
    Vec3 heading{0, 0, 1};
    PartForm form{};
    bool lie{}; // a pipe part laid on the ground
};
struct Spec
{
    std::string name, note;
    double width{}, depth{}, gap{};
    std::vector<std::string> surfaces; // when set, every model has to be made of 1 of these
    std::vector<Cell> cells;
};
struct Profile
{
    std::string error, section;
    std::map<std::string, std::string> models; // short name -> installed model
    std::vector<Spec> exhibits;
};
using Value = rapidjson::Value;
Vec3 vector_of(const Value &v, const char *what)
{
    if (!v.IsArray() || v.Size() < 2 || v.Size() > 3)
        throw std::runtime_error(std::string("reference-props.json: ") + what + " needs 2 or 3 numbers");
    for (const auto &n : v.GetArray())
        if (!n.IsNumber())
            throw std::runtime_error(std::string("reference-props.json: ") + what + " needs numbers");
    return {v[0].GetDouble(), v[1].GetDouble(), v.Size() > 2 ? v[2].GetDouble() : 0};
}
std::vector<Step> steps_of(const Value &rows, const Profile &p);
std::string model_of(std::string name, const Profile &p)
{
    if (!p.models.count(name))
        throw std::runtime_error("reference-props.json: \"" + name + "\" is not in models");
    return name;
}
Step step_of(const Value &v, const Profile &p)
{
    using namespace rb_profile;
    Step s;
    if (v.IsString())
    {
        s.part = model_of(v.GetString(), p);
        return s;
    }
    if (const auto *part = member(&v, "part"))
        s.part = model_of(part->GetString(), p);
    if (const auto *a = member(&v, "aim"))
        s.aim = vector_of(*a, "aim");
    if (const auto *a = member(&v, "turn"))
        s.turn = vector_of(*a, "turn");
    if (const auto *a = member(&v, "side"))
        s.side = vector_of(*a, "side");
    if (const auto *b = member(&v, "branch"))
        s.branch = steps_of(*b, p);
    if (s.part.empty() && !s.turn && !s.side)
        throw std::runtime_error("reference-props.json: a step needs a part, a turn or a side");
    return s;
}
std::vector<Step> steps_of(const Value &rows, const Profile &p)
{
    if (!rows.IsArray() || rows.Empty())
        throw std::runtime_error("reference-props.json: a run has no steps");
    std::vector<Step> out;
    for (const auto &x : rows.GetArray())
        out.push_back(step_of(x, p));
    return out;
}
Cell cell_of(const Value &v, const Profile &p, PartForm form)
{
    using namespace rb_profile;
    Cell c;
    c.form = form;
    const auto item = [&](const Value &x) {
        Cell::Item i;
        if (x.IsString())
            i.model = model_of(x.GetString(), p);
        else
        {
            i.model = model_of(std::string(text(x, "model")), p);
            i.yaw = real(x, "yaw", 0);
            if (const auto *at = member(&x, "at"))
                i.at = vector_of(*at, "at");
        }
        c.items.push_back(std::move(i));
    };
    if (v.IsObject())
    {
        if (const auto *run = member(&v, "run"))
        {
            c.run = steps_of(*run, p);
            if (const auto *h = member(&v, "heading"))
                c.heading = vector_of(*h, "heading");
            if (!(length(c.heading) > 0))
                throw std::runtime_error("reference-props.json: a heading has no direction");
            return c;
        }
        if (const auto *stack = member(&v, "stack"))
        {
            if (!stack->IsArray() || stack->Empty())
                throw std::runtime_error("reference-props.json: a stack is empty");
            for (const auto &x : stack->GetArray())
                item(x);
            return c;
        }
        const auto *lie = member(&v, "lie");
        c.lie = lie && lie->IsBool() && lie->GetBool();
    }
    item(v);
    return c;
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        try
        {
            using namespace rb_profile;
            const auto *root = rb_profile_json("rebuild/reference-props.json");
            if (!root || text(*root, "schema") != "resource-reference-props-v1")
                throw std::runtime_error("foundation/profiles/rebuild/reference-props.json is missing or has another schema");
            p.section = text(*root, "section");
            const auto *models = member(root, "models");
            if (!models || !models->IsObject())
                throw std::runtime_error("reference-props.json has no models");
            for (const auto &m : models->GetObject())
                p.models.emplace(m.name.GetString(), rsr::lower(m.value.GetString()));
            const auto *rows = member(root, "exhibits");
            if (!rows || !rows->IsArray())
                throw std::runtime_error("reference-props.json has no exhibits");
            for (const auto &x : rows->GetArray())
            {
                Spec e;
                e.name = text(x, "name");
                e.note = text(x, "note");
                const auto *size = member(&x, "size");
                if (!size)
                    throw std::runtime_error("reference-props.json: " + e.name + " has no size");
                const auto s = vector_of(*size, "size");
                e.width = s.x, e.depth = s.y;
                e.gap = real(x, "gap", 0);
                if (const auto *all = member(&x, "surfaces"))
                    for (const auto &one : all->GetArray())
                        e.surfaces.push_back(rsr::lower(one.GetString()));
                const auto form = text(x, "form") == "wall" ? PartForm::wall : PartForm::tube;
                const auto *cells = member(&x, "cells");
                if (!cells || !cells->IsArray() || cells->Empty())
                    throw std::runtime_error("reference-props.json: " + e.name + " shows nothing");
                for (const auto &c : cells->GetArray())
                    e.cells.push_back(cell_of(c, p, form));
                p.exhibits.push_back(std::move(e));
            }
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
            p.exhibits.clear();
        }
        return p;
    }();
    return loaded;
}

// ---------------------------------------------------------------- arranging
struct Model
{
    std::string asset; // name as the package has it
    ModelPart part;
    std::vector<PartJoint> tube; // ends as a pipe part; found while the drawn faces are at hand
};
using Models = std::map<std::string, Model>; // by short name
struct Placed
{
    std::string model;
    PartPose pose;
};
struct Contact // joint `a` of prop `first` lies on joint `b` of prop `second`
{
    std::size_t first{}, second{};
    PartJoint a, b;
};
struct Plan
{
    std::vector<Placed> props;
    std::vector<Contact> contacts;
};
const Model &model(const Models &models, const std::string &name)
{
    const auto at = models.find(name);
    if (at == models.end())
        throw std::runtime_error("the installed game has no " + name);
    return at->second;
}
std::vector<Vec3> world_points(const std::vector<Vec3> &local, const PartPose &pose)
{
    std::vector<Vec3> out;
    out.reserve(local.size());
    for (const auto &p : local)
        out.push_back(pose.place(p));
    return out;
}
void widen(const std::vector<Vec3> &points, Vec3 &low, Vec3 &high)
{
    for (const auto &p : points)
    {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
}
struct Runner
{
    const Models &models;
    Plan &plan;
    PartForm form;
    double thickness{};

    std::vector<PartJoint> joints(const std::string &name) const
    {
        const auto &m = model(models, name);
        auto out = form == PartForm::tube ? m.tube : part_joints(m.part, form, thickness);
        if (out.empty())
            throw std::runtime_error(name + " has no end that fits the others");
        return out;
    }
    // The wall's thickness is that of its longest part: posts and corners are entered by the faces that match it.
    void measure(const std::vector<Step> &steps, double &longest)
    {
        for (const auto &s : steps)
        {
            if (!s.part.empty())
            {
                const auto &part = model(models, s.part).part;
                const double size = std::hypot(part.solid_high.x - part.solid_low.x, part.solid_high.y - part.solid_low.y);
                if (const auto ends = part_joints(part, form); !ends.empty() && size > longest)
                    longest = size, thickness = ends.front().width;
            }
            measure(s.branch, longest);
        }
    }
    void run(const std::vector<Step> &steps, PartJoint end, std::optional<std::size_t> previous, PartJoint previous_joint)
    {
        for (const auto &s : steps)
        {
            if (s.turn)
                end = turn_wall(end, *s.turn), previous.reset();
            if (s.side)
                run(s.branch, wall_side(end, *s.side), std::nullopt, {});
            if (s.part.empty())
                continue;
            const auto all = joints(s.part);
            PartPose pose;
            std::size_t entry = 0;
            if (form == PartForm::wall)
            {
                // A wall part stays upright, so it turns the way asked by the end it is entered from.
                double best = -INFINITY;
                for (std::size_t e = 0; e < all.size(); ++e)
                {
                    const auto tried = attach_part(all[e], end, {0, 0, 1}, {0, 0, 1});
                    double score = s.aim && all.size() > 1 ? -INFINITY : 0;
                    for (std::size_t o = 0; s.aim && o < all.size(); ++o)
                        if (o != e)
                            score = std::max(score, dot(tried.turn(all[o].out), normalized(*s.aim)));
                    if (!e || score > best + 1e-6)
                        best = score, entry = e, pose = tried;
                }
            }
            else
            {
                // The outlet that bends most is the one that is aimed; a part without one is rolled by its own x side.
                Vec3 side{1, 0, 0};
                double bend = 1 - 1e-3;
                for (std::size_t o = 1; o < all.size(); ++o)
                    if (const double along = dot(all[o].out, all[0].out * -1); along < bend)
                        bend = along, side = all[o].out;
                pose = attach_part(all[0], end, side, s.aim.value_or(side));
            }
            const auto id = plan.props.size();
            plan.props.push_back({s.part, pose});
            if (previous)
                plan.contacts.push_back({*previous, id, previous_joint, all[entry]});
            // Straight on where the part allows it; its other outlet is the branch.
            std::vector<std::size_t> free;
            for (std::size_t o = 0; o < all.size(); ++o)
                if (o != entry)
                    free.push_back(o);
            std::sort(free.begin(), free.end(), [&](std::size_t a, std::size_t b) {
                return dot(pose.turn(all[a].out), end.out) > dot(pose.turn(all[b].out), end.out);
            });
            if (!s.branch.empty() && !s.side)
            {
                if (free.size() < 2)
                    throw std::runtime_error(s.part + " has no side outlet for a branch");
                run(s.branch, pose.place(all[free.back()]), id, all[free.back()]);
            }
            if (free.empty())
                previous.reset();
            else
                end = pose.place(all[free.front()]), previous = id, previous_joint = all[free.front()];
        }
    }
};
// 1 cell around its own origin, standing on z 0.
Plan arrange(const Cell &cell, const Models &models)
{
    Plan plan;
    if (!cell.run.empty())
    {
        Runner runner{models, plan, cell.form};
        double longest = 0;
        if (cell.form == PartForm::wall)
            runner.measure(cell.run, longest);
        runner.run(cell.run, {{0, 0, 0}, normalized(cell.heading), runner.thickness}, std::nullopt, {});
        double floor = INFINITY;
        for (const auto &p : plan.props)
            for (const auto &v : world_points(model(models, p.model).part.hull, p.pose))
                floor = std::min(floor, v.z);
        for (auto &p : plan.props)
            p.pose.origin.z -= floor;
        return plan;
    }
    struct Standing
    {
        std::vector<Vec3> outline;
        double top{};
    };
    std::vector<Standing> standing;
    for (const auto &item : cell.items)
    {
        const auto &m = model(models, item.model);
        auto pose = PartPose::upright(item.yaw, item.at);
        if (cell.lie && !m.tube.empty())
        {
            Vec3 side{1, 0, 0};
            for (const auto &j : m.tube)
                if (std::abs(dot(j.out, m.tube.front().out)) < 1 - 1e-3)
                    side = j.out;
            pose = attach_part(m.tube.front(), {item.at, {0, 1, 0}, 0}, side, {1, 0, 0});
        }
        auto points = world_points(m.part.hull, pose);
        Vec3 low{INFINITY, INFINITY, INFINITY}, high = low * -1;
        widen(points, low, high);
        Standing s{ground_outline(points), 0};
        const Vec3 middle = (low + high) * 0.5;
        double under = 0;
        bool held = true;
        for (const auto &other : standing)
            if (outlines_overlap(s.outline, other.outline))
            {
                const bool centre = outline_holds(other.outline, middle);
                if (other.top > under + kTouch)
                    under = other.top, held = centre;
                else if (other.top > under - kTouch)
                    under = std::max(under, other.top), held = held || centre;
            }
        // Between 2 supports the middle may lie over their gap: held when they stand on both sides of it.
        if (!held)
        {
            std::vector<Vec3> support;
            for (const auto &other : standing)
                if (std::abs(other.top - under) <= kTouch && outlines_overlap(s.outline, other.outline))
                    support.insert(support.end(), other.outline.begin(), other.outline.end());
            held = outline_holds(ground_outline(support), middle);
        }
        if (!held)
            throw std::runtime_error(item.model + " would tip off its stack");
        pose.origin.z += under - low.z;
        s.top = under + high.z - low.z;
        standing.push_back(std::move(s));
        plan.props.push_back({item.model, pose});
    }
    return plan;
}
// The whole exhibit from (0, 0, 0): its cells side by side in rows, `gap` apart, the rows centred on its ground.
Plan arrange(const Spec &spec, const Models &models)
{
    struct Measured
    {
        Plan plan;
        Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    };
    std::vector<std::vector<Measured>> rows(1);
    double used = 0, depth = 0;
    const auto wide = [](const Measured &m) { return m.high.x - m.low.x; };
    const auto deep = [](const std::vector<Measured> &row) {
        double d = 0;
        for (const auto &m : row)
            d = std::max(d, m.high.y - m.low.y);
        return d;
    };
    for (const auto &cell : spec.cells)
    {
        Measured m;
        m.plan = arrange(cell, models);
        for (const auto &p : m.plan.props)
        {
            const auto &part = model(models, p.model).part;
            widen(world_points(part.mesh, p.pose), m.low, m.high);
            widen(world_points(part.hull, p.pose), m.low, m.high);
        }
        if (!rows.back().empty() && used + spec.gap + wide(m) > spec.width)
            rows.emplace_back(), used = 0;
        used += wide(m) + (rows.back().empty() ? 0 : spec.gap);
        if (used > spec.width)
            throw std::runtime_error("needs " + std::to_string(int(std::ceil(used))) + " units of width");
        rows.back().push_back(std::move(m));
    }
    for (const auto &row : rows)
        depth += deep(row) + (depth > 0 ? spec.gap : 0);
    if (depth > spec.depth)
        throw std::runtime_error("needs " + std::to_string(int(std::ceil(depth))) + " units of depth");
    Plan out;
    double y = (spec.depth - depth) / 2;
    for (auto &row : rows)
    {
        double width = spec.gap * double(row.size() - 1);
        for (const auto &m : row)
            width += wide(m);
        double x = (spec.width - width) / 2;
        const double d = deep(row);
        for (auto &m : row)
        {
            const Vec3 move{x - m.low.x, y + (d - (m.high.y - m.low.y)) / 2 - m.low.y, 0};
            const auto base = out.props.size();
            for (auto &p : m.plan.props)
            {
                p.pose.origin = p.pose.origin + move;
                out.props.push_back(std::move(p));
            }
            for (auto c : m.plan.contacts)
            {
                c.first += base, c.second += base;
                out.contacts.push_back(c);
            }
            x += wide(m) + spec.gap;
        }
        y += d + spec.gap;
    }
    return out;
}

// ---------------------------------------------------------------- the installed models
struct Search
{
    std::atomic_bool done{};
    std::string error;                        // written before done, like the rest
    Models models;
    std::map<std::string, std::string> faults; // short name -> why it cannot be used
    std::set<std::string> absent;              // short names of models no package of this install holds
    std::vector<SurfaceType> types;
};
void read_models(std::shared_ptr<Search> out, std::shared_ptr<const AssetLocator> index)
{
    try
    {
        const auto &p = profile();
        out->types = game_surface_types();
        std::vector<std::string> shorts, names;
        for (const auto &[key, name] : p.models)
            shorts.push_back(key), names.push_back(name);
        std::map<std::filesystem::path, std::vector<std::size_t>> holders;
        std::vector<char> found(names.size());
        index->each_holder(names, [&](std::size_t at, const std::filesystem::path &package, std::string_view,
                                      std::string_view type) {
            if (type == "mdl_" && !found[at] && reference_game_package(package))
                found[at] = true, holders[package].push_back(at);
        });
        for (std::size_t i = 0; i < names.size(); ++i)
            if (!found[i])
                out->absent.insert(shorts[i]);
        std::mutex mutex;
        const auto shared = ReferencePackages::shared();
        std::for_each(std::execution::par, holders.begin(), holders.end(), [&](const auto &holder) {
            for (const auto i : holder.second)
                try
                {
                    const auto held = shared->open(holder.first);
                    const auto &package = held->front();
                    const auto asset = std::find_if(package.assets.begin(), package.assets.end(), [&](const Asset &a) {
                        return a.type == "mdl_" && rsr::lower(a.name) == names[i];
                    });
                    if (asset == package.assets.end())
                        throw std::runtime_error("is not in " + holder.first.filename().string());
                    Model m;
                    m.asset = asset->name;
                    m.part = read_model_part(package, *asset);
                    if (!m.part.solid)
                        throw std::runtime_error("has no collision");
                    m.tube = part_joints(m.part, PartForm::tube);
                    m.part.faces = {};
                    std::lock_guard lock(mutex);
                    out->models.emplace(shorts[i], std::move(m));
                }
                catch (const std::exception &e)
                {
                    std::lock_guard lock(mutex);
                    out->faults[shorts[i]] = names[i] + " " + e.what();
                }
        });
        rsr::load_trace("reference props: " + std::to_string(out->models.size()) + " of " +
                        std::to_string(names.size()) + " models read");
    }
    catch (const std::exception &e)
    {
        out->error = e.what();
    }
    out->done = true;
}
struct Made
{
    Vec3 origin{};
    std::vector<ObjectId> ids; // in the plan's order
    Plan plan;
};
struct Run
{
    std::shared_ptr<Search> search;
    std::string why; // the installed asset index cannot be read
    std::map<std::string, Made> made;
};
Run &run()
{
    static Run r;
    return r;
}
bool ready()
{
    auto &r = run();
    if (!r.search)
    {
        const auto index = installed_asset_index(&r.why);
        if (!index)
            return !r.why.empty();
        r.search = std::make_shared<Search>();
        std::thread(read_models, r.search, index).detach();
    }
    return r.search->done;
}
void add_models(const std::vector<Step> &steps, std::set<std::string> &out)
{
    for (const auto &x : steps)
    {
        if (!x.part.empty())
            out.insert(x.part);
        add_models(x.branch, out);
    }
}
std::set<std::string> models_in(const Cell &cell)
{
    std::set<std::string> out;
    add_models(cell.run, out);
    for (const auto &i : cell.items)
        out.insert(i.model);
    return out;
}
// The exhibit without the cells that need a model this install does not have. A cell is kept whole or not at all.
Spec installed_part(Spec spec, const std::set<std::string> &absent)
{
    std::erase_if(spec.cells, [&](const Cell &c) {
        const auto used = models_in(c);
        return std::any_of(used.begin(), used.end(), [&](const std::string &m) { return absent.contains(m); });
    });
    return spec;
}
bool missing(const Spec &spec)
{
    const auto &s = run().search;
    return s && s->done && s->error.empty() && !spec.cells.empty() && installed_part(spec, s->absent).cells.empty();
}
std::string surface_name(const std::vector<SurfaceType> &types, std::uint8_t id)
{
    for (const auto &t : types)
        if (t.id && *t.id == id)
            return t.name;
    return "surface " + std::to_string(id);
}
std::string numbers(Vec3 v)
{
    std::string out;
    for (const double n : {v.x, v.y, v.z})
    {
        char text[48];
        std::snprintf(text, sizeof text, "%.10g", std::round(n * 1e4) / 1e4 + 0.0);
        out += (out.empty() ? "" : " ") + std::string(text);
    }
    return out;
}
bool author(Editor &editor, const Spec &spec, Vec3 origin, std::string &error)
{
    error.clear();
    if (!ready())
    {
        error = "the game's models are still being read";
        return false;
    }
    auto &r = run();
    if (!r.search || !r.search->error.empty())
    {
        error = r.search ? r.search->error : r.why;
        return false;
    }
    const auto &s = *r.search;
    Made made;
    made.origin = origin;
    try
    {
        const auto here = installed_part(spec, s.absent);
        std::set<std::string> used;
        for (const auto &c : here.cells)
            used.merge(models_in(c));
        for (const auto &name : used)
        {
            if (const auto fault = s.faults.find(name); fault != s.faults.end())
                throw std::runtime_error(fault->second);
            const auto &ids = model(s.models, name).part.detailed_surfaces;
            const auto main = ids.empty() ? std::string("nothing") : surface_name(s.types, ids.front());
            if (!spec.surfaces.empty() && std::find(spec.surfaces.begin(), spec.surfaces.end(), main) == spec.surfaces.end())
                throw std::runtime_error(name + " is made of " + main);
        }
        made.plan = arrange(here, s.models);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    Document next = editor.document();
    for (const auto &p : made.plan.props)
    {
        const auto &m = s.models.at(p.model);
        Entity e;
        e.id = next.next_id++;
        e.properties = {{"classname", "prop_static"}};
        const auto set = [&](std::string_view key, const std::string &value) {
            for (auto &[k, v] : e.properties)
                if (k == key)
                {
                    v = value;
                    return;
                }
            e.properties.emplace_back(std::string(key), value);
        };
        for (const auto &[key, value] : rb_class_placement_keys_s3("prop_static"))
            set(key, std::string(value));
        set("origin", numbers(origin + p.pose.origin));
        set("angles", numbers(p.pose.angles()));
        set("model", m.asset);
        set("solid", std::to_string(m.part.solid_mode()));
        made.ids.push_back(e.id);
        next.entities.push_back(std::move(e));
    }
    if (!editor.apply_document(std::move(next), error))
    {
        if (error.empty())
            error = "the editor refused the exhibit";
        return false;
    }
    r.made[spec.name] = std::move(made);
    return true;
}
} // namespace

std::vector<ReferenceExhibit> reference_props_exhibits()
{
    run().made.clear();
    std::vector<ReferenceExhibit> out;
    for (const auto &spec : profile().exhibits)
    {
        ReferenceExhibit e;
        e.name = spec.name;
        e.section = profile().section;
        e.note = spec.note;
        e.width = spec.width;
        e.depth = spec.depth;
        e.ready = ready;
        e.missing = [&spec] { return missing(spec); };
        e.author = [&spec](Editor &editor, Vec3 origin, std::string &error) {
            return author(editor, spec, origin, error);
        };
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<std::string> reference_props_check(const Document &document)
{
    std::vector<std::string> out;
    if (!profile().error.empty())
        out.push_back("Showcase: " + profile().error);
    const auto &r = run();
    std::map<ObjectId, const Entity *> entities;
    for (const auto &e : document.entities)
        entities.emplace(e.id, &e);
    for (const auto &spec : profile().exhibits)
    {
        const auto bad = [&](const std::string &why) { out.push_back(spec.name + ": " + why); };
        const auto at = r.made.find(spec.name);
        if (at == r.made.end())
        {
            if (!missing(spec))
                bad("is not in the map");
            continue;
        }
        const auto &made = at->second;
        std::vector<PartPose> poses;
        for (std::size_t i = 0; i < made.ids.size(); ++i)
        {
            const auto found = entities.find(made.ids[i]);
            const auto &m = r.search->models.at(made.plan.props[i].model);
            Vec3 origin, angles;
            const auto read = [&](const char *key, Vec3 &v) {
                return std::sscanf(found->second->property(key).c_str(), "%lf %lf %lf", &v.x, &v.y, &v.z) == 3;
            };
            if (found == entities.end() || found->second->property("classname") != "prop_static" ||
                found->second->property("model") != m.asset || !read("origin", origin) || !read("angles", angles))
            {
                bad(made.plan.props[i].model + " is not in the map as placed");
                break;
            }
            if (found->second->property("solid") != std::to_string(m.part.solid_mode()))
                bad(made.plan.props[i].model + " has another collision mode than its model needs");
            poses.push_back(PartPose::from_angles(angles, origin));
            Vec3 low{INFINITY, INFINITY, INFINITY}, high = low * -1;
            widen(world_points(m.part.hull, poses.back()), low, high);
            if (low.z < made.origin.z - kTouch)
                bad(made.plan.props[i].model + " sinks into the floor");
            if (low.x < made.origin.x - kTouch || low.y < made.origin.y - kTouch ||
                high.x > made.origin.x + spec.width + kTouch || high.y > made.origin.y + spec.depth + kTouch)
                bad(made.plan.props[i].model + " leaves its ground");
        }
        if (poses.size() != made.ids.size())
            continue;
        for (const auto &c : made.plan.contacts)
        {
            const auto a = poses[c.first].place(c.a), b = poses[c.second].place(c.b);
            if (length(a.position - b.position) > kTouch || dot(a.out, b.out) > -0.999)
                bad(made.plan.props[c.second].model + " does not meet " + made.plan.props[c.first].model);
        }
    }
    return out;
}

void test_reference_props()
{
    const auto need = [](bool ok, const std::string &what) {
        if (!ok)
            throw std::runtime_error("reference props: " + what);
    };
    need(profile().error.empty(), profile().error);
    // Boxes built in memory: a 128 long wall, a post as thick as the wall, and a crate.
    const auto box = [](Vec3 low, Vec3 high) {
        Model m;
        for (const double x : {low.x, high.x})
            for (const double y : {low.y, high.y})
                for (const double z : {low.z, high.z})
                    m.part.mesh.push_back({x, y, z});
        m.part.hull = m.part.mesh;
        m.part.low = m.part.solid_low = low;
        m.part.high = m.part.solid_high = high;
        m.part.solid = true;
        return m;
    };
    Models models{{"wall", box({0, -8, 0}, {128, 8, 72})}, {"post", box({-7, -8, 0}, {0, 8, 80})},
                  {"crate", box({-10, -10, -4}, {10, 10, 16})}};
    Cell fence;
    fence.form = PartForm::wall;
    fence.heading = {1, 0, 0};
    Step post, wall, turned, side;
    post.part = "post", wall.part = "wall", turned.part = "wall";
    turned.turn = Vec3{0, 1, 0};
    side.side = Vec3{0, -1, 0};
    side.branch = {wall};
    fence.run = {post, wall, side, wall, turned};
    const auto built = arrange(fence, models);
    need(built.props.size() == 5 && built.contacts.size() == 2, "a fence run keeps its parts and joints");
    for (std::size_t a = 0; a < built.props.size(); ++a)
        for (std::size_t b = a + 1; b < built.props.size(); ++b)
            need(!outlines_overlap(ground_outline(world_points(model(models, built.props[a].model).part.hull, built.props[a].pose)),
                                   ground_outline(world_points(model(models, built.props[b].model).part.hull, built.props[b].pose))),
                 "the parts of a fence do not overlap");
    Cell stack;
    stack.items = {{"crate", {0, 0, 0}, 0}, {"crate", {24, 0, 0}, 0}, {"crate", {12, 0, 0}, 0}};
    const auto pile = arrange(stack, models);
    need(std::abs(pile.props[0].pose.origin.z - 4) < 1e-6 && std::abs(pile.props[2].pose.origin.z - 24) < 1e-6,
         "a crate rests on the floor, and across 2 crates on both");
    stack.items = {{"crate", {0, 0, 0}, 0}, {"crate", {15, 0, 0}, 0}};
    bool refused = false;
    try
    {
        arrange(stack, models);
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    need(refused, "a crate that would tip is refused");
}
} // namespace rsr::map
