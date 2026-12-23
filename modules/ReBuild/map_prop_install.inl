/* Included inside Canvas. Only the immutable layout and a multithreaded device cross
    to BuildJob. No worker access to Canvas, native stages or the immediate context. */
struct SlotIdentity
{
    std::size_t index;
    const ModelPreview *source;
};
using PropLayout = std::unordered_map<std::string, SlotIdentity>;
std::shared_ptr<const PropLayout> prop_layout;
struct MaterialLookups
{
    using Binding = const ModelMaterialBinding *;
    std::unordered_map<std::uint64_t, Binding> by_guid;
    std::unordered_map<std::string, Binding> by_name;
    Binding lookup(const MaterialKey &key)
    {
        if (key.guid)
        {
            auto [it, fresh] = by_guid.try_emplace(std::uint64_t(key.guid), nullptr);
            if (fresh)
                it->second = map_assets_get_material_guid(key.guid);
            return it->second;
        }
        if (key.name.empty())
            return nullptr;
        auto [it, fresh] = by_name.try_emplace(key.name, nullptr);
        if (fresh)
            it->second = map_assets_get_material(key.name);
        return it->second;
    }
};
static void classify_mesh(PropMesh &mesh, PropModelGpu &model)
{
    const auto *b = mesh.binding;
    mesh.pass = mesh.material.decal || (b && b->decal) ? 1
                : b && b->additive                     ? 3
                : b && b->transparent                  ? 2
                : map::map_water_preview_kind(b)       ? 2
                                                       : 0;
    if (b && b->native && b->native->displacement.enabled)
        model.margin = std::max(model.margin, b->native->displacement.max_extent);
    if (!b && (mesh.material.guid || !mesh.material.name.empty()))
        model.missing = true;
}
static void describe_model(PropModelGpu &entry, const std::shared_ptr<const ModelPreview> &model)
{
    entry.source = model;
    entry.rig = map::animated::rig_of(model.get());
    auto valid = [&](const PreviewSubmesh &mesh) {
        return !mesh.bodymodel && mesh.index_count && mesh.index_count % 3 == 0 &&
               mesh.first_index <= model->indices.size() &&
               mesh.index_count <= model->indices.size() - mesh.first_index;
    };
    std::vector<unsigned> levels;
    for (const auto &mesh : model->submeshes)
        if (valid(mesh))
            levels.push_back(mesh.lod);
    std::sort(levels.begin(), levels.end());
    levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
    if (levels.size() > kPropLods)
        levels.resize(kPropLods);
    for (unsigned level = 0; level < levels.size(); ++level)
    {
        entry.lod_meshes[level] = std::uint32_t(entry.meshes.size());
        for (const auto &mesh : model->submeshes)
        {
            if (!valid(mesh) || mesh.lod != levels[level])
                continue;
            PropMesh out;
            out.first_index = mesh.first_index;
            out.index_count = mesh.index_count;
            out.lod = static_cast<unsigned char>(level);
            std::uint32_t slot = mesh.material_slot;
            if (!model->skin_families.empty() && slot < model->skin_families[0].size())
                slot = model->skin_families[0][slot];
            if (slot < model->materials.size())
            {
                out.material.guid = model->materials[slot].guid;
                out.material.name = model->materials[slot].name;
            }
            entry.lod_triangles[level] += mesh.index_count / 3;
            entry.meshes.push_back(std::move(out));
        }
    }
    entry.lod_count = unsigned(levels.size());
    entry.lod_meshes[entry.lod_count] = std::uint32_t(entry.meshes.size());
    // Game LOD switch distances (VG LOD table), used when they are finite and strictly increasing.
    entry.lod_by_distance = entry.lod_count > 1;
    for (unsigned level = 0; level < entry.lod_count; ++level)
    {
        const float d = levels[level] < model->lod_distances.size() ? model->lod_distances[levels[level]] : -1.f;
        entry.lod_switch[level] =
            // a negative terminal switch marks the shadow-only LOD (retail excludes it): never selected
            // for view
            d;
        if (level && level + 1 == entry.lod_count && d < 0)
        {
            entry.lod_switch[level] = std::numeric_limits<float>::infinity();
            continue;
        }
        if (level && (!std::isfinite(d) || d <= 0 || d <= entry.lod_switch[level - 1]))
            entry.lod_by_distance = false;
    }
    if (static const bool lod_trace = rsr::env_setting("RSR_LOD_TRACE") != nullptr; lod_trace && entry.lod_count > 1)
    {
        static std::atomic<int> shown = 0;
        if (shown++ < 60)
            std::fprintf(stderr, "[lodsw] %s n=%u dist=%d sw=%g %g %g %g %g tris=%llu %llu %llu\n", model->name.c_str(),
                         entry.lod_count, int(entry.lod_by_distance), entry.lod_switch[0], entry.lod_switch[1],
                         entry.lod_switch[2], entry.lod_switch[3], entry.lod_switch[4],
                         (unsigned long long)entry.lod_triangles[0], (unsigned long long)entry.lod_triangles[1],
                         (unsigned long long)entry.lod_triangles[2]);
    }
}
static void upload_model(PropModelGpu &entry, ID3D11Device *gpu, bool native)
{
    const auto &model = entry.source;
    // A moving model's vertices and tangents are rewritten by the skinning shader; every pass reads the same buffers.
    const bool moving = entry.rig && map::animated::prepare_gpu(*entry.rig, gpu);
    if (!entry.meshes.empty() && !model->vertices.empty() && model->vertices.size() <= 16777216 &&
        !reuse_shared_prop_buffers(gpu, model, native, entry.vertices, entry.indices, entry.tangents,
                                   entry.shared_buffers))
    {
        std::vector<Vertex> converted;
        converted.reserve(model->vertices.size());
        auto finite = [](float value) {
            return std::isfinite(value) && std::abs(value) <= 1e7f ? value : 0.f;
        };
        for (const auto &v : model->vertices)
        {
            Vertex out{finite(v.position[0]),
                       finite(v.position[1]),
                       finite(v.position[2]),
                       float(v.color & 255) / 255.f,
                       float((v.color >> 8) & 255) / 255.f,
                       float((v.color >> 16) & 255) / 255.f,
                       0,
                       finite(v.normal[0]),
                       finite(v.normal[1]),
                       finite(v.normal[2]),
                       finite(v.uv[0]),
                       finite(v.uv[1])};
            out.weights = {float((v.color >> 24) & 255) / 255.f, 0, 0, 0};
            converted.push_back(out);
        }
        std::vector<std::uint32_t> indices(model->indices.begin(), model->indices.end());
        const auto vertex_count = std::uint32_t(converted.size());
        for (auto &vertex_index : indices)
            if (vertex_index >= vertex_count)
                vertex_index = 0;
        D3D11_BUFFER_DESC desc{};
        const auto stream_desc = [&](std::size_t bytes) {
            desc = {};
            desc.ByteWidth = UINT(bytes);
            desc.Usage = moving ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER | (moving ? D3D11_BIND_UNORDERED_ACCESS : 0);
            desc.MiscFlags = moving ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
        };
        stream_desc(converted.size() * sizeof(Vertex));
        D3D11_SUBRESOURCE_DATA data{converted.data(), 0, 0};
        if (SUCCEEDED(create_gpu_buffer(gpu, desc, &data, &entry.vertices)))
        {
            desc = {};
            desc.ByteWidth = UINT(indices.size() * 4);
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            data.pSysMem = indices.data();
            if (FAILED(create_gpu_buffer(gpu, desc, &data, &entry.indices)))
                entry.vertices.Reset();
        }
        // Native VS-only path: per-vertex tangent stream accumulated over the mesh triangles (map_native_vs.cpp).
        if (entry.vertices && native)
        {
            const auto frames = map::native_vertex_tangents(
                reinterpret_cast<const float *>(converted.data()), sizeof(Vertex) / sizeof(float), converted.size(),
                indices.data(), indices.size()); /* tangent frame + VG uv2 (TEXCOORD1 of retail model VSs) */
            std::vector<map::NativePropTangent> stream(frames.size());
            for (std::size_t k = 0; k < frames.size(); ++k)
            {
                stream[k].frame = frames[k];
                if (k < model->vertices.size())
                {
                    stream[k].uv2[0] = finite(model->vertices[k].uv2[0]);
                    stream[k].uv2[1] = finite(model->vertices[k].uv2[1]);
                }
            }
            stream_desc(stream.size() * sizeof(map::NativePropTangent));
            data.pSysMem = stream.data();
            if (FAILED(create_gpu_buffer(gpu, desc, &data, &entry.tangents)))
                entry.tangents.Reset();
        }
        publish_shared_prop_buffers(gpu, model, entry.vertices, entry.indices, entry.tangents, entry.shared_buffers);
    }
}

public:
struct PropInstall
{
    ComPtr<ID3D11Device> gpu;
    bool native{};
    std::shared_ptr<const PropLayout> base, layout;
    std::uint64_t serial{}, compatible_from{};
    std::vector<std::size_t> previous;
    std::vector<std::string> removed;
    std::unordered_map<std::size_t, PropModelGpu> fresh;
    void map_slots(const Geometry &g)
    {
        serial = g.prop_serial;
        const auto n = g.prop_models.size();
        previous.assign(n, SIZE_MAX);
        bool same = base && base->size() == n;
        if (base)
            for (std::size_t i = 0; i < n; ++i)
            {
                const auto it = base->find(g.prop_model_keys[i]);
                if (it != base->end() && it->second.source == g.prop_models[i].get())
                    previous[i] = it->second.index;
                if (previous[i] != i)
                    same = false;
            }
        if (same)
        {
            layout = base;
            return;
        }
        auto next = std::make_shared<PropLayout>();
        next->reserve(n);
        for (std::size_t i = 0; i < n; ++i)
            next->try_emplace(g.prop_model_keys[i], SlotIdentity{i, g.prop_models[i].get()});
        if (base)
            for (const auto &[name, id] : *base)
                if (!next->contains(name))
                    removed.push_back(name);
        layout = std::move(next);
    }
    template <class Check> void prepare(Geometry &g, Check checkpoint)
    {
        /* Same cell reductions as build_prop_grid and cull_props. Consume only
      while the instance hashes still cover the exact worker grid. */
        {
            StallTimer t{"build-props:grid"};
            auto &grid = g.prop_grid;
            grid.selected.assign(grid.bounds.size(), 0);
            grid.fade.assign(grid.bounds.size(), 0.f);
            for (std::size_t cell = 0; cell < grid.bounds.size(); ++cell)
            {
                if (!(cell % 256))
                    checkpoint();
                bool unlimited = false;
                for (auto k = grid.start[cell]; k < grid.start[cell + 1]; ++k)
                {
                    const auto &p = g.props[grid.items[k]];
                    if (p.selected)
                        grid.selected[cell] = 1;
                    if (p.fade_squared <= 0)
                        unlimited = true;
                    else
                        grid.fade[cell] = std::max(grid.fade[cell], p.fade_squared);
                }
                if (unlimited)
                    grid.fade[cell] = 0.f;
            }
        }
        {
            StallTimer t{"build-props:slots"};
            map_slots(g);
        }
        StallTimer t{"build-props:models"};
        const auto catalog = map_assets_catalog_revision();
        const auto revision = map_assets_material_revision();
        MaterialLookups materials;
        for (std::size_t i = 0; i < previous.size(); ++i)
        {
            if (previous[i] != SIZE_MAX || !g.prop_models[i])
                continue;
            checkpoint();
            auto &entry = fresh[i];
            describe_model(entry, g.prop_models[i]);
            if (gpu)
            {
                StallTimer upload{"build-props:upload"};
                upload_model(entry, gpu.Get(), native);
            }
            /* Guard lookup AND dereference. A catalog reset invalidates the entire
       memo, including previous models. UI checks the stamp before use. */
            StallTimer resolve{"build-props:resolve"};
            std::lock_guard lock(map_assets_mutex());
            if (catalog != map_assets_catalog_revision())
                continue;
            for (auto &mesh : entry.meshes)
            {
                mesh.binding = materials.lookup(mesh.material);
                classify_mesh(mesh, entry);
            }
            entry.catalog = catalog;
            entry.checked = revision;
        }
    }
};
void snapshot_props(PropInstall &plan) const
{
    plan.base = prop_layout;
    if (device && !(device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED))
        plan.gpu = device;
    plan.native = bool(native_stages);
}
void queue_props(PropInstall &&plan)
{
    pending_props = std::move(plan);
}

private:
PropInstall pending_props;
std::vector<std::size_t> prop_bind_queue, prop_retry;
bool prop_install_async{};
bool screen_host(std::size_t i) const
{
    return i < prop_screen_models.size() && prop_screen_models[i];
}
Camera prop_cull_camera;
bool same_cull_camera(const Camera &cam) const
{
    const auto &last = prop_cull_camera;
    auto equal = [](Vec3 a, Vec3 b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    return equal(cam.eye, last.eye) && cam.projection_scale == last.projection_scale &&
           equal(cam.forward(), last.forward()) && equal(cam.right(), last.right()) && equal(cam.up(), last.up());
}
// A partial install already has its layout. Resume only the outstanding
// uploads and publish small batches so culling can reuse its current scene.
std::vector<std::size_t> deferred_uploads;
std::vector<std::size_t> ready_uploads;
std::chrono::steady_clock::time_point last_prop_publish{};
void resume_prop_uploads(const Geometry &geo)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::microseconds(std::int64_t(stream_left_ms(4) * 1000));
    while (!deferred_uploads.empty())
    {
        const auto i = deferred_uploads.back();
        auto &entry = prop_cache.at(geo.prop_model_keys[i]);
        const auto &source = geo.prop_models[i];
        if (entry.source != source)
        {
            StallTimer timer{"sync-props:upload"};
            PropModelGpu next;
            describe_model(next, source);
            upload_model(next, device.Get(), bool(native_stages));
            entry = std::move(next);
        }
        if (entry.vertices && entry.indices)
            ready_uploads.push_back(i);
        deferred_uploads.pop_back();
        if (Clock::now() >= deadline)
            break;
    }
    prop_sync_time = Clock::now();
    prop_sync_partial = !deferred_uploads.empty();
    if (ready_uploads.empty())
        return;
    if (prop_sync_partial && prop_sync_time - last_prop_publish < std::chrono::milliseconds(50))
        return;
    for (const auto i : ready_uploads)
    {
        auto &entry = prop_cache.at(geo.prop_model_keys[i]);
        if (entry.source != geo.prop_models[i])
            continue;
        prop_slots[i] = &entry;
        prop_margin[i] = entry.margin;
        prop_bind_queue.push_back(i);
    }
    ready_uploads.clear();
    last_prop_publish = prop_sync_time;
    ++margin_epoch;
    prop_appended = true;
}
void sync_props(const Geometry &geo, const Camera &cam, const float (&view)[24])
{
    StallTimer stall_timer{"sync-props"};
    prop_install_async = false;
    const auto n = geo.prop_models.size();
    if (prop_slots_serial == geo.prop_serial && prop_slots.size() == n)
    {
        if (prop_sync_partial)
            resume_prop_uploads(geo);
        return;
    }
    // An append or replacement remaps by source; completed GPU buffers
    // remain in prop_cache and obsolete slot indices must never be reused.
    deferred_uploads.clear();
    ready_uploads.clear();
    auto plan = std::exchange(pending_props, PropInstall{});
    const bool planned = plan.serial == geo.prop_serial && plan.layout && plan.previous.size() == n;
    if (!planned || plan.base != prop_layout)
    {
        StallTimer t{"sync-props:remap"};
        /* Streaming can append between poll and render. Retain prepared entries
      for that prefix only. Each slot still checks its source before adoption. */
        if (!planned && plan.serial != geo.prop_append_from_serial)
            plan = {};
        if (!planned)
            plan.compatible_from = 0;
        plan.removed.clear();
        plan.base = prop_layout;
        plan.map_slots(geo);
    }
    const bool append_only = (prop_slots_serial == geo.prop_serial ||
                              (geo.prop_append_from_serial && prop_slots_serial == geo.prop_append_from_serial)) &&
                             (prop_cull_serial == geo.prop_serial ||
                              (geo.prop_append_from_serial && prop_cull_serial == geo.prop_append_from_serial)) &&
                             n >= prop_slots.size();
    /* Identical instance/slot and lighting-class hashes, different record payload.
     Require the actual front list to match too. Never infer coverage from a prefix. */
    prop_install_async =
        plan.compatible_from && plan.compatible_from == prop_slots_serial && prop_cull_serial == prop_slots_serial &&
        grid_serial == prop_slots_serial && grid_count == geo.props.size() && grid_layout.layout_count == grid_count &&
        same_cull_camera(cam) && !prop_occ_pending && !prop_sync_partial && !prop_dirty && !prop_appended &&
        !prop_transform_pending && !prop_occ_gen && !prop_async_last && prop_sky_serial == geo.sky_props_serial &&
        geo.sky_props.empty() && prop_transform_seen == geo.prop_transform_serial && prop_hashes_prefix_valid(geo) &&
        geo.prop_hash.props == geo.props.size() && prop_slots.size() == n &&
        std::memcmp(prop_camera.data(), view, sizeof(view)) == 0 &&
        prop_binding_catalog == map_assets_catalog_revision() &&
        prop_binding_revision == map_assets_material_revision();
    prop_slots_serial = geo.prop_serial;
    /* A rebuild can replace instances without changing any GPU slot. Keep
     retry indices and margins in place, including for a pending revision. */
    if (!prop_sync_partial && plan.layout == prop_layout && prop_slots.size() == n &&
        prop_screen_models == geo.prop_model_screen)
    {
        stall_note("sync-props:reuse-slots");
        finish_prop_install(append_only, false);
        return;
    }
    prop_screen_models = geo.prop_model_screen;
    prop_bind_queue.clear();
    prop_retry.clear();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::microseconds(std::int64_t(stream_left_ms(4) * 1000));
    bool partial = false, uploaded = false;
    std::vector<PropModelGpu *> slots(n, nullptr);
    std::vector<float> margins(n, 0.f);
    {
        StallTimer t{"sync-props:install"};
        for (std::size_t i = 0; i < n; ++i)
        {
            const auto &source = geo.prop_models[i];
            if (!source)
                continue;
            const auto old = plan.previous[i];
            auto *entry = old < prop_slots.size() ? prop_slots[old] : nullptr;
            if (!entry || entry->source != source)
            {
                prop_install_async = false;
                entry = &prop_cache.try_emplace(geo.prop_model_keys[i]).first->second;
                if (entry->source != source)
                {
                    auto it = plan.fresh.find(i);
                    if (it != plan.fresh.end() && it->second.source == source)
                    {
                        *entry = std::move(it->second);
                        if (plan.gpu.Get() != device.Get() || plan.native != bool(native_stages))
                        {
                            entry->vertices.Reset();
                            entry->indices.Reset();
                            entry->tangents.Reset();
                            entry->shared_buffers.reset();
                        }
                    }
                    else
                        *entry = {};
                    if (!entry->vertices || !entry->indices)
                    {
                        if (uploaded && std::chrono::steady_clock::now() >= deadline)
                        {
                            *entry = {};
                            deferred_uploads.push_back(i);
                            partial = true;
                            continue;
                        }
                        StallTimer u{"sync-props:upload"};
                        if (!entry->source)
                            describe_model(*entry, source);
                        upload_model(*entry, device.Get(), bool(native_stages));
                        uploaded = true;
                    }
                }
            }
            if (!entry->vertices || !entry->indices)
                continue;
            slots[i] = entry;
            margins[i] = entry->margin;
            if (!entry->bound || entry->host != screen_host(i))
                prop_bind_queue.push_back(i);
            else if (entry->missing)
                prop_retry.push_back(i);
        }
    }
    {
        StallTimer t{"sync-props:retire"};
        for (const auto &name : plan.removed)
            prop_cache.erase(name);
    }
    prop_layout = std::move(plan.layout);
    prop_slots.swap(slots);
    if (prop_install_async && (prop_margin != margins || !prop_bind_queue.empty()))
        prop_install_async = false;
    prop_margin.swap(margins);
    ++margin_epoch;
    std::reverse(deferred_uploads.begin(), deferred_uploads.end());
    last_prop_publish = std::chrono::steady_clock::now();
    finish_prop_install(append_only, partial);
}
void finish_prop_install(bool append_only, bool partial)
{
    if (append_only || prop_install_async)
        prop_appended = true;
    else
    {
        prop_dirty = true;
        stall_note("dirty:props-replaced");
    }
    if (prop_install_async)
        stall_note("install:reuse-front");
    prop_sync_partial = partial;
    prop_sync_time = std::chrono::steady_clock::now();
}
