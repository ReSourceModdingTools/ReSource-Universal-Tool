void bind_props()
{
    StallTimer stall_timer{"bind-props"};
    const auto revision = map_assets_material_revision();
    const auto catalog = map_assets_catalog_revision();
    const bool all = prop_binding_catalog != catalog;
    if (!all && prop_binding_revision == revision && prop_bind_queue.empty())
        return;
    if (all || !prop_bind_queue.empty())
        ++prop_material_epoch;
    if (all)
    {
        prop_bind_queue.clear();
        for (std::size_t i = 0; i < prop_slots.size(); ++i)
            if (prop_slots[i])
                prop_bind_queue.push_back(i);
        prop_retry.clear();
        prop_lighting_ps.clear();
    }
    else if (prop_binding_revision != revision)
    {
        prop_bind_queue.insert(prop_bind_queue.end(), prop_retry.begin(), prop_retry.end());
        prop_retry.clear();
    }
    MaterialLookups materials;
    std::unordered_set<const void *> prepared;
    std::vector<std::size_t> screens;
    {
        StallTimer t{"bind-props:resolve"};
        for (auto i : prop_bind_queue)
        {
            auto &model = *prop_slots[i];
            const bool reset = model.catalog != catalog;
            const bool retry = model.missing && model.checked != revision;
            if (reset || retry || !model.bound)
            {
                if (reset)
                    model.margin = 0.f;
                model.missing = false;
                for (auto &mesh : model.meshes)
                {
                    if (!reset && model.bound && mesh.binding)
                        continue;
                    if (reset || (retry && !mesh.binding))
                    {
                        mesh.binding = materials.lookup(mesh.material);
                        if (mesh.binding)
                            ++prop_material_epoch;
                    }
                    if (reset || retry)
                        classify_mesh(mesh, model);
                    else if (!mesh.binding && (mesh.material.guid || !mesh.material.name.empty()))
                        model.missing = true;
                    const auto *b = mesh.binding;
                    if (native_stages && b && *b && b->native &&
                        prepared.insert(static_cast<const void *>(&*b->native)).second)
                    {
                        native_stages->prepare(*b->native, true, 1);
                        if (b->native_indexed)
                            native_stages->prepare(*b->native_indexed, true, 1);
                    }
                }
                model.bound = true;
                model.catalog = catalog;
                model.checked = revision;
                if (prop_margin[i] != model.margin)
                {
                    prop_margin[i] = model.margin;
                    prop_appended = true;
                    if (prop_install_async)
                    {
                        prop_install_async = false;
                        prop_dirty = true;
                    }
                }
            }
            if (model.missing)
                prop_retry.push_back(i);
            if (model.host || screen_host(i))
                screens.push_back(i);
            model.host = screen_host(i);
        }
    }
    {
        StallTimer t{"bind-props:screen"};
        for (auto i : screens)
            mark_screen_faces(i);
    }
    prop_bind_queue.clear();
    prop_binding_revision = revision;
    prop_binding_catalog = catalog;
}
