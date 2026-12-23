// Uses the same MDL/ARIG references, target rig mapping and pose sampler as
// animation_preview.cpp. Keep the provider snapshot alive only during a job.
struct PropClipRef
{
    std::size_t package{}, asset{};
    std::string label;
};
struct PropPreviewResult
{
    std::vector<PropClipRef> sequences;
    std::shared_ptr<const AnimationClip> clip;
    std::shared_ptr<const ModelPreview> frame; // bind-pose model, selected bodies remapped to bodymodel 0
    std::vector<unsigned> frame_body;
    std::shared_ptr<const std::vector<PreviewMatrix>> skinning; // pose palette, skinned on the GPU
    std::string message;
};

PropPreviewResult prop_sequences(const PropPackages &packages, std::uint64_t guid)
{
    PropPreviewResult result;
    const Package *owner = nullptr;
    const Asset *mdl = nullptr;
    for (const auto &p : *packages)
        for (const auto &a : p.assets)
            if (a.guid == guid && a.type == "mdl_")
            {
                if (mdl)
                    throw std::runtime_error("Multiple model providers share this GUID.");
                owner = &p;
                mdl = &a;
            }
    if (!mdl)
        throw std::runtime_error("The source model is absent from the loaded packages.");
    const auto refs = model_animation_guids(*packages, *owner, *mdl);
    std::unordered_set<std::uint64_t> wanted(refs.begin(), refs.end());
    std::unordered_map<std::uint64_t, PropClipRef> found;
    std::unordered_set<std::uint64_t> ambiguous;
    for (std::size_t i = 0; i < packages->size(); ++i)
    {
        const auto &assets = packages->at(i).assets;
        for (std::size_t j = 0; j < assets.size(); ++j)
        {
            const auto &a = assets[j];
            if (!wanted.contains(a.guid))
                continue;
            if (!found.emplace(a.guid, PropClipRef{i, j, a.name + "  " + std::to_string(a.guid)}).second)
                ambiguous.insert(a.guid);
        }
    }
    for (auto id : refs)
        if (found.contains(id) && !ambiguous.contains(id))
            result.sequences.push_back(found.at(id));
    if (refs.empty())
        result.message = "No sequence references resolved.";
    else if (result.sequences.size() != refs.size())
        result.message =
            std::to_string(refs.size() - result.sequences.size()) + " missing or ambiguous sequence providers.";
    return result;
}

struct PropPreview
{
    std::weak_ptr<const ModelPreview> source;
    std::weak_ptr<const std::vector<Package>> providers;
    ObjectId id{};
    std::vector<unsigned> body;
    std::vector<PropClipRef> sequences;
    std::shared_ptr<const AnimationClip> clip;
    std::shared_ptr<const ModelPreview> frame;
    std::vector<unsigned> frame_body;
    std::shared_ptr<const std::vector<PreviewMatrix>> skinning;
    std::future<PropPreviewResult> pending;
    enum class Job
    {
        List,
        Load,
        Pose,
        Discard
    } job = Job::Discard;
    std::string message, filter;
    float cycle{};
    std::string authored_cycle, authored_anim;
    int packed = -2;
    bool playing{}, dirty{}, repeat{}, loaded{};
    double last{}, last_pose{};
    void sync(ObjectId selected_id, const std::shared_ptr<const ModelPreview> &model, const PropPackages &packages)
    {
        loaded = false;
        if (id != selected_id || source.lock() != model || providers.lock() != packages)
        {
            id = selected_id;
            source = model;
            providers = packages;
            job = Job::Discard;
            sequences.clear();
            clip.reset();
            frame.reset();
            frame_body.clear();
            skinning.reset();
            body.assign(model->bodyparts.size(), 0);
            packed = -2;
            authored_cycle.clear();
            authored_anim.clear();
            message.clear();
            filter.clear();
            cycle = 0;
            playing = dirty = false;
        }
        if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            auto result = pending.get();
            if (job == Job::Discard)
                return;
            if (job == Job::List)
                sequences = std::move(result.sequences);
            if (job == Job::Load)
            {
                clip = std::move(result.clip);
                cycle = 0;
                dirty = true;
                playing = false;
                loaded = true;
                repeat = clip && animation_info(*clip).looping;
            }
            if (job == Job::Pose)
            {
                frame = std::move(result.frame);
                frame_body = std::move(result.frame_body);
                skinning = std::move(result.skinning);
            }
            if (job != Job::Pose)
                message = std::move(result.message);
        }
        catch (const std::exception &ex)
        {
            if (job != Job::Discard)
            {
                message = ex.what();
                playing = false;
            }
        }
    }
    template <class F> void launch(Job kind, F work)
    {
        try
        {
            pending = std::async(std::launch::async, std::move(work));
            job = kind;
        }
        catch (const std::exception &ex)
        {
            message = ex.what();
            playing = false;
        }
    }
};
std::optional<PropEdit> prop_preview_panel(PropPreview &view, ID3D11Device *device, const Entity &e,
                                           const std::shared_ptr<const ModelPreview> &model)
{
    auto packages = map_assets_packages();
    view.sync(e.id, model, packages);
    std::optional<PropEdit> apply;
    const auto classname = e.property("classname");
    // Animation keys of this class (entity schema class_keys roles); empty for classes without them.
    const std::string anim_key(rb_class_role_key_s3(classname, "default_animation")),
        cycle_key(rb_class_role_key_s3(classname, "default_cycle"));
    const bool dynamic = !anim_key.empty() && !cycle_key.empty();
    const bool writable = prop_native_key(classname, "body") != nullptr;
    const int packed = prop_body_value(e);
    if (view.packed != packed)
    {
        const bool refresh = view.packed != -2 || packed > 0;
        view.packed = packed;
        for (std::size_t i = 0; i < view.body.size(); ++i)
            view.body[i] = prop_model_digit(model->bodyparts[i], std::max(0, packed));
        if (refresh)
            view.dirty = true;
    }
    // The game only looks for DefaultCycle after nonempty DefaultAnim.
    const auto anim = dynamic ? e.property(anim_key) : std::string{};
    const auto cycle = dynamic ? e.property(cycle_key) : std::string{};
    const bool changed_cycle = view.authored_cycle != cycle || view.authored_anim != anim;
    view.authored_cycle = cycle;
    view.authored_anim = anim;
    if (dynamic && view.clip && anim == animation_info(*view.clip).name && !anim.empty() &&
        (changed_cycle || view.loaded))
    {
        float value = 0;
        if (std::istringstream(cycle) >> value && std::isfinite(value))
        {
            view.cycle = std::clamp(value, 0.f, 1.f);
            view.dirty = true;
            view.playing = false;
        }
    }
    const bool busy = view.pending.valid();
    ImGui::BeginDisabled(busy || !packages || !model->source_guid);
    if (ImGui::Button("Find animation sequences"))
    {
        view.launch(PropPreview::Job::List,
                    [packages, guid = model->source_guid] { return prop_sequences(packages, guid); });
    }
    ImGui::EndDisabled();
    if (packages && !view.sequences.empty())
    {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##clip-search", "Filter by asset name or GUID", &view.filter);
        ImGui::BeginDisabled(view.pending.valid());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##sequences", "Load animation clip"))
        {
            // Clipped: a rig can carry thousands of clips; only visible rows are submitted.
            std::vector<std::size_t> shown;
            for (std::size_t i = 0; i < view.sequences.size(); ++i)
                if (contains_text(view.sequences[i].label, view.filter))
                    shown.push_back(i);
            const PropClipRef *picked = nullptr;
            ImGuiListClipper clip;
            clip.Begin(int(shown.size()));
            while (clip.Step())
                for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                    if (const auto &ref = view.sequences[shown[std::size_t(row)]];
                        ImGui::Selectable(ref.label.c_str()))
                        picked = &ref;
            if (picked)
            {
                view.playing = false;
                view.launch(PropPreview::Job::Load, [packages, model, ref = *picked] {
                    const auto &p = packages->at(ref.package);
                    PropPreviewResult out;
                    out.clip = load_animation(*packages, p, p.assets.at(ref.asset), *model);
                    return out;
                });
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }
    if (view.clip)
    {
        const auto &info = animation_info(*view.clip);
        ImGui::TextWrapped("%s  %u frames  %.2f s", info.name.c_str(), info.frames, info.duration);
        for (const auto &warning : info.warnings)
            ImGui::TextWrapped("%s", warning.c_str());
        ImGui::BeginDisabled(view.pending.valid() && view.job == PropPreview::Job::Load);
        if (dynamic && !info.name.empty() && ImGui::Button(("Use as " + anim_key).c_str()))
            apply = PropEdit{anim_key, info.name};
        ImGui::EndDisabled();
        if (info.duration > 0 && std::isfinite(info.duration))
        {
            ImGui::Checkbox("Repeat preview", &view.repeat);
            if (ImGui::Button(view.playing ? "Pause" : "Play"))
            {
                if (!view.playing && view.cycle >= 1)
                    view.cycle = 0;
                view.playing = !view.playing;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderFloat("##sequence-cycle", &view.cycle, 0, 1, "%.3f"))
            {
                view.playing = false;
                view.dirty = true;
            }
            if (dynamic && ImGui::Button(("Save " + cycle_key).c_str()))
                apply = PropEdit{cycle_key, std::to_string(view.cycle)};
            if (prop_native_key(classname, "cycle") && ImGui::Button("Save cycle"))
                apply = PropEdit{"cycle", std::to_string(view.cycle)};
            const double now = ImGui::GetTime();
            if (view.playing)
            {
                const double next = view.cycle + std::min(0.1, now - view.last) / info.duration;
                view.cycle = view.repeat ? float(std::fmod(next, 1.0)) : float(std::min(next, 1.0));
                if (!view.repeat && next >= 1)
                    view.playing = false;
                view.dirty = true;
            }
            view.last = now;
        }
        if (ImGui::Button("Bind pose"))
        {
            view.playing = false;
            view.clip.reset();
            view.dirty = true;
        }
    }
    if (!view.message.empty())
        ImGui::TextWrapped("%s", view.message.c_str());
    if (!view.body.empty() && ImGui::TreeNode("Bodygroups"))
    {
        if (!writable)
            ImGui::TextWrapped("Preview only. No native body key for this class.");
        else if (packed < 0)
            ImGui::TextWrapped("Resolve duplicate or invalid body values before saving choices.");
        else
            ImGui::TextWrapped("Choices update body. SetBodyGroup is preserved separately.");
        for (std::size_t i = 0; i < view.body.size(); ++i)
        {
            const auto &part = model->bodyparts[i];
            if (part.models.empty())
                continue;
            ImGui::PushID(int(i));
            ImGui::TextWrapped("%s", part.name.c_str());
            auto label = [&](unsigned index) {
                return std::to_string(index) + "  " + (part.models[index].empty() ? "Blank" : part.models[index]);
            };
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##body", label(view.body[i]).c_str()))
            {
                for (unsigned j = 0; j < part.models.size(); ++j)
                    if (ImGui::Selectable(label(j).c_str(), view.body[i] == j))
                    {
                        if (writable)
                        {
                            const auto next = prop_replace_digit(packed, part.base, unsigned(part.models.size()), j);
                            if (next >= 0)
                                apply = PropEdit{"body", std::to_string(next)};
                            else
                                view.message = "Cannot encode this choice. Check body, model base and integer range.";
                        }
                        else
                        {
                            view.body[i] = j;
                            view.dirty = true;
                        }
                    }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    // A single outstanding pose, paced independently of the editor frame rate.
    if (view.dirty && !view.pending.valid() && (!view.playing || ImGui::GetTime() - view.last_pose >= 1.0 / 30))
    {
        view.last_pose = ImGui::GetTime();
        view.dirty = false;
        view.launch(PropPreview::Job::Pose, [model, clip = view.clip, cycle = view.cycle, body = view.body,
                                             frame = view.frame, frame_body = view.frame_body] {
            PropPreviewResult out;
            // map_model_thumbnail admits bodymodel 0. Remap a private bind-pose copy, rebuilt only when the bodies
            // change; an animation frame is only a skinning palette, skinned on the GPU by the thumbnail renderer.
            if (frame && frame_body == body)
                out.frame = frame;
            else
            {
                auto remapped = std::make_shared<ModelPreview>(*model);
                for (auto &mesh : remapped->submeshes)
                {
                    const auto selected_body = mesh.bodypart < body.size() ? body[mesh.bodypart] : 0u;
                    mesh.bodymodel = mesh.bodymodel == selected_body ? 0u : 1u;
                }
                out.frame = std::move(remapped);
            }
            out.frame_body = body;
            if (clip)
                out.skinning = std::make_shared<const std::vector<PreviewMatrix>>(
                    sample_animation(*clip, cycle * animation_info(*clip).duration, false).skinning);
            return out;
        });
    }
    if (view.pending.valid() && view.job != PropPreview::Job::Pose)
        ImGui::TextDisabled("Loading sequence data...");
    const float edge = std::clamp(ImGui::GetContentRegionAvail().x, 1.f, 192.f);
    const auto thumb = map_model_thumbnail(device, view.frame ? view.frame : model, map_assets_catalog_revision(),
                                           std::uint64_t(ImGui::GetFrameCount()),
                                           view.frame ? ModelThumbnailPose::as_given : ModelThumbnailPose::reference,
                                           view.frame ? view.skinning : nullptr, {}, 0, tool_kit::thumbnail_pixels(edge));
    if (thumb.image)
    {
        ImGui::Image((ImTextureID)(intptr_t)thumb.image, {edge, edge});
    }
    if (!thumb.blocker.empty())
        ImGui::TextWrapped("%s", thumb.blocker.c_str());
    ImGui::TextWrapped("Neutral geometry preview. Skin materials are excluded.");
    return apply;
}
