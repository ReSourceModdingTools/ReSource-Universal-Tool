// Solid prop_static entities as NavMesh input: the props' own collision triangles, read from the installed game's
// packages, placed in the world. The engine collides with these props through the same model collision, so an NPC
// path has to go around (or over) them.
#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_static_props.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <new>
#include <numbers>
#include <optional>
#include <set>
#include <thread>

namespace rsr::map
{
void collect_nav_props(const Document &doc, NavMeshOptions &options)
{
    bsp::StaticPropDictionary dictionary;
    std::string error;
    // An unreadable prop is reported by the map build itself; it only means there is nothing to add here.
    if (!bsp::collect_static_props(doc, dictionary, error))
        return;
    for (const auto &p : dictionary.instances)
        if (p.solid)
            options.props.push_back({p.entity, p.model, p.origin, p.angles, p.scale, p.contents_remove});
}
namespace
{
// Source angles (pitch, yaw, roll) to the model's forward, left and up axes.
std::array<Vec3, 3> model_axes(const Vec3 &angles)
{
    const double to_radians = std::numbers::pi / 180;
    const double sp = std::sin(angles.x * to_radians), cp = std::cos(angles.x * to_radians),
                 sy = std::sin(angles.y * to_radians), cy = std::cos(angles.y * to_radians),
                 sr = std::sin(angles.z * to_radians), cr = std::cos(angles.z * to_radians);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
// Bytes the expanded image of a package takes while it is open. An uncompressed package is mapped and takes none.
std::size_t expanded_bytes(const fs::path &path)
{
    const auto size = std::uint64_t(fs::file_size(path));
    const auto head = read_range(path, 0, std::min<std::uint64_t>(128, size));
    const View h{head};
    if (h.size() < 128 || h.u32(0) != 0x6b615052 || h.u16(4) != 8)
        return std::size_t(size);
    const bool packed = h.u16(6) & 0x8300;
    return std::size_t((packed ? h.u64(48) : 0) + (packed || h.u16(80) ? size : 0));
}
using Meshes = std::map<std::string, CollisionMesh>;
// Collision of the models no open package holds, from the installed packages. The result is that of 1 pass over the
// models in name order, where a model takes its first package with a readable copy and an opened package also gives
// every other model it can. The index tells which packages that pass opens, so they are opened at the same time; the
// pass is repeated only when a copy the index promised could not be read.
class InstalledMeshes
{
    struct Source
    {
        fs::path path;
        std::set<std::string> holds;                              // wanted models, by the index and by the package
        std::map<std::string, std::optional<CollisionMesh>> read; // empty: this copy cannot be read
        bool failed{};                                            // the package cannot be opened
    };
    const NavMeshOptions &options;
    std::vector<std::string> wanted;
    std::vector<std::vector<Source *>> candidates; // of each wanted model, in index order
    std::map<fs::path, Source> sources;
    using Requests = std::map<Source *, std::set<std::string>>;

    // The pass over the models, with what is known so far. Copies nobody read yet count as readable and are requested.
    std::map<std::string, Source *> choose(Requests &requests) const
    {
        std::map<std::string, Source *> chosen;
        for (std::size_t m = 0; m < wanted.size(); ++m)
        {
            std::size_t unreadable = 0;
            const auto &list = candidates[m];
            for (std::size_t c = 0; c < list.size() && !chosen.contains(wanted[m]); ++c)
            {
                auto *source = list[c];
                if (source->failed)
                {
                    ++unreadable;
                    continue;
                }
                const bool known = source->read.contains(wanted[m]);
                for (const auto &name : source->holds)
                {
                    if (chosen.contains(name))
                        continue;
                    const auto copy = source->read.find(name);
                    if (copy == source->read.end())
                        requests[source].insert(name);
                    else if (!copy->second)
                        continue;
                    chosen[name] = source;
                }
                // A model with unreadable copies looks at as many further packages at once, not at 1 per pass.
                if (!known)
                    for (std::size_t next = c + 1; next < list.size() && next <= c + unreadable; ++next)
                        if (!list[next]->failed && !list[next]->read.contains(wanted[m]))
                            requests[list[next]].insert(wanted[m]);
                unreadable += !chosen.contains(wanted[m]);
            }
        }
        return chosen;
    }
    void open(Source &source, const std::set<std::string> &names) const
    {
        Package package;
        try
        {
            package = open_rpak_metadata(source.path);
        }
        catch (const std::bad_alloc &)
        {
            throw;
        }
        catch (const std::exception &)
        {
            source.failed = true;
            return;
        }
        std::vector<std::pair<std::string, const Asset *>> copies;
        for (const auto &asset : package.assets)
        {
            if (asset.type != "mdl_")
                continue;
            auto name = rsr::lower(asset.name);
            if (!std::binary_search(wanted.begin(), wanted.end(), name))
                continue;
            if (!source.holds.contains(name) || names.contains(name))
                copies.push_back({std::move(name), &asset});
        }
        std::vector<std::optional<CollisionMesh>> meshes(copies.size());
        ParallelOptions work;
        work.workers = options.workers;
        work.bytes_per_worker = 1; // a mesh is output, not scratch
        work.cancel = options.cancel;
        map_parallel_for(copies.size(), work, [&](std::size_t i) {
            try
            {
                meshes[i] = model_collision(package, *copies[i].second);
            }
            catch (const std::bad_alloc &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                // Another package may hold a readable copy; a model none can read is named in the notes.
            }
        });
        for (const auto &name : names)
            source.read[name];
        for (const auto &[name, _] : copies)
            source.holds.insert(name);
        for (std::size_t i = 0; i < copies.size(); ++i)
            if (auto &copy = source.read[copies[i].first]; !copy)
                copy = std::move(meshes[i]);
    }

  public:
    InstalledMeshes(const NavMeshOptions &o, const AssetLocator &index, std::vector<std::string> names)
        : options(o), wanted(std::move(names)), candidates(wanted.size())
    {
        index.each_holder(wanted, [&](std::size_t m, const fs::path &path, std::string_view, std::string_view type) {
            if (type != "mdl_")
                return;
            auto &source = sources[path];
            source.path = path;
            source.holds.insert(wanted[m]);
            candidates[m].push_back(&source);
        });
    }
    // False when the request was cancelled.
    bool take(Meshes &meshes)
    {
        const auto cancelled = [&] { return options.cancel && options.cancel->load(std::memory_order_relaxed); };
        for (;;)
        {
            Requests requests;
            const auto chosen = choose(requests);
            if (cancelled())
                return false;
            if (requests.empty())
            {
                for (const auto &[name, source] : chosen)
                    meshes[name] = std::move(*source->read.at(name));
                return true;
            }
            struct Job
            {
                Source *source;
                const std::set<std::string> *names;
                std::size_t bytes;
                bool memory;
            };
            std::vector<Job> jobs;
            ParallelOptions work;
            for (const auto &[source, names] : requests)
            {
                std::size_t bytes = 0;
                try
                {
                    bytes = expanded_bytes(source->path);
                }
                catch (const std::exception &)
                {
                    // Opening it says why it cannot be read.
                }
                jobs.push_back({source, &names, bytes, false});
                work.bytes_per_worker = std::max(work.bytes_per_worker, bytes);
            }
            // The largest packages first, so none is left running alone at the end.
            std::stable_sort(jobs.begin(), jobs.end(), [](const Job &a, const Job &b) { return a.bytes > b.bytes; });
            work.workers = options.workers;
            work.cancel = options.cancel;
            work.bytes_per_worker = std::min(work.bytes_per_worker, map_parallel_max_memory);
            work.memory_budget_bytes =
                std::clamp(map_memory_budget(0), work.bytes_per_worker, map_parallel_max_memory);
            map_parallel_for(jobs.size(), work, [&](std::size_t i) {
                try
                {
                    open(*jobs[i].source, *jobs[i].names);
                }
                catch (const std::bad_alloc &)
                {
                    jobs[i].memory = true;
                }
            });
            // Packages that did not fit beside the others get the memory for themselves.
            for (auto &job : jobs)
                if (job.memory && !cancelled())
                    try
                    {
                        open(*job.source, *job.names);
                    }
                    catch (const std::bad_alloc &)
                    {
                        job.source->failed = true;
                    }
            if (cancelled())
                return false;
        }
    }
};
}
std::vector<NavTriangle> nav_prop_triangles(const NavMeshOptions &options, std::vector<std::string> &notes)
{
    std::vector<NavTriangle> out;
    if (options.props.empty())
        return out;
    const auto cancelled = [&] { return options.cancel && options.cancel->load(std::memory_order_relaxed); };
    ParallelOptions work;
    work.workers = options.workers;
    work.bytes_per_worker = 1; // every job writes output only
    work.cancel = options.cancel;
    std::map<std::string, std::vector<const NavSolidProp *>> by_model;
    for (const auto &p : options.props)
        by_model[rsr::lower(p.model)].push_back(&p);
    Meshes meshes;
    if (const auto loaded = map_assets_packages())
    {
        struct Model
        {
            const std::string *name;
            std::vector<std::pair<const Package *, const Asset *>> copies;
            std::optional<CollisionMesh> mesh;
        };
        std::map<std::string_view, Model> held;
        for (const auto &pkg : *loaded)
            for (const auto &asset : pkg.assets)
                if (asset.type == "mdl_")
                    if (const auto at = by_model.find(rsr::lower(asset.name)); at != by_model.end())
                    {
                        auto &model = held[at->first];
                        model.name = &at->first;
                        model.copies.push_back({&pkg, &asset});
                    }
        std::vector<Model *> models;
        for (auto &[_, model] : held)
            models.push_back(&model);
        map_parallel_for(models.size(), work, [&](std::size_t i) {
            for (const auto &[pkg, asset] : models[i]->copies)
                try
                {
                    models[i]->mesh = model_collision(*pkg, *asset);
                    break;
                }
                catch (const std::exception &)
                {
                    // Another package may hold a readable copy; a model none can read is named in the notes.
                }
        });
        for (auto *model : models)
            if (model->mesh)
                meshes[*model->name] = std::move(*model->mesh);
    }
    if (meshes.size() < by_model.size())
    {
        std::string why;
        auto index = installed_asset_index(&why);
        while (!index && why.empty() && !cancelled())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            index = installed_asset_index(&why);
        }
        if (index)
        {
            std::vector<std::string> missing;
            for (const auto &[model, _] : by_model)
                if (!meshes.contains(model))
                    missing.push_back(model);
            if (!InstalledMeshes(options, *index, std::move(missing)).take(meshes))
                return {};
        }
    }
    if (cancelled())
        return {};
    struct Placed
    {
        const NavSolidProp *prop;
        const CollisionMesh *mesh;
        bool inward;
        std::size_t first, count;
    };
    std::vector<Placed> placed;
    for (const auto &[model, props] : by_model)
    {
        const auto mesh = meshes.find(model);
        // A model that was read and has no collision is not solid in game either: nothing to report.
        if (mesh != meshes.end() && mesh->second.triangles.empty())
            continue;
        if (mesh == meshes.end())
        {
            notes.push_back("NavMesh: " + std::to_string(props.size()) + " solid props of model " +
                            props.front()->model +
                            " have collision RUT cannot read, so NPC paths ignore them. Fix: pick another "
                            "model, or cover the prop with a navigation exclusion.");
            continue;
        }
        // Collision formats differ in winding; the mesh's signed volume says which way its faces point.
        double volume = 0;
        for (const auto &t : mesh->second.triangles)
            volume += dot(Vec3{t.a[0], t.a[1], t.a[2]}, cross(Vec3{t.b[0], t.b[1], t.b[2]}, Vec3{t.c[0], t.c[1], t.c[2]}));
        for (const auto *p : props)
            placed.push_back({p, &mesh->second, volume < 0, 0, 0});
    }
    // The prop clears these contents bits from its collision; nothing left means nothing to hit.
    const auto hit = [](const CollisionTriangle &t, const NavSolidProp &p) {
        return !t.contents || (t.contents & ~p.contents_remove);
    };
    map_parallel_for(placed.size(), work, [&](std::size_t i) {
        auto &p = placed[i];
        for (const auto &t : p.mesh->triangles)
            p.count += hit(t, *p.prop);
    });
    std::size_t total = 0;
    for (auto &p : placed)
    {
        p.first = total;
        total += p.count;
    }
    out.resize(total);
    map_parallel_for(placed.size(), work, [&](std::size_t i) {
        const auto &[p, mesh, inward, first, count] = placed[i];
        const auto axes = model_axes(p->angles);
        const auto world = [&](const PreviewVec3 &v) {
            return p->origin + axes[0] * (v[0] * p->scale) + axes[1] * (v[1] * p->scale) + axes[2] * (v[2] * p->scale);
        };
        auto at = first;
        for (const auto &t : mesh->triangles)
            if (hit(t, *p))
                out[at++] = {world(t.a), world(inward ? t.c : t.b), world(inward ? t.b : t.c)};
    });
    if (cancelled())
        return {};
    return out;
}
}
