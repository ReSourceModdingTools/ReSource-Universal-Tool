// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
#include "foundation/spawn.hpp"
#include "foundation/map_parallel.hpp"
namespace rsr
{
namespace igui
{
void select(App &a, std::size_t index)
{
    if (a.busy || index >= a.data->rows.size())
        return;
    a.file_info_package = a.data->rows[index].package;
    a.preview_focus = 4;
    a.player.stop();
    a.audio_panel.reset();
    a.animation_audio.stop();
    a.active = index;
    auto data = a.data;
    const auto ref = data->rows[index];
    auto path = data->packages[ref.package].path;
    auto doc = a.documents.contains(path) ? a.documents.at(path) : std::shared_ptr<PatchDocument>{};
    work(a, "preview " + data->packages[ref.package].assets[ref.asset].name, [data, ref, doc](Result &r) {
        r.kind = Result::preview;
        r.view = decode(*data, ref, doc);
        prepare_initial_draw(*data, *r.view);
    });
}
void adopt_animation(App &a, std::shared_ptr<const AnimationClip> clip,
                     std::vector<std::shared_ptr<const AnimationClip>> variants)
{
    a.playing_sequence.reset();
    a.animation_audio.clear();
    a.animation = std::move(clip);
    set_scene_viewmodel_animation_clip(a.scene, a.animation);
    a.animation_variants = std::move(variants);
    if (a.animation_variants.empty())
        a.animation_variants.push_back(a.animation);
    a.animation_time = 0;
    a.animation_uploaded = -1;
    a.animation_playing = true;
    a.pose_grid = false;
    a.active_variant = 0;
    if (animation_info(*a.animation).blends > 1)
        try
        {
            auto grid = animation_blend_grid(*a.animation);
            a.pose_grid = true;
            // Each axis starts from the rig parameter's last value (shared across sequences of the rig), else 0.
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                const int parameter = grid.axes[axis].parameter;
                const float value = parameter >= 0 && std::size_t(parameter) < a.rig_pose_values.size()
                                        ? a.rig_pose_values[std::size_t(parameter)]
                                        : 0.f;
                a.pose_parameters[axis] = std::clamp(value, std::min(grid.axes[axis].start, grid.axes[axis].end),
                                                     std::max(grid.axes[axis].start, grid.axes[axis].end));
            }
        }
        catch (const Error &error)
        {
            a.message(error.what());
        }
    a.audio_cues = animation_audio_cues(animation_events(*a.animation));
    a.animation_audio_key =
        animation_info(*a.animation).name + ":" + std::to_string(reinterpret_cast<uintptr_t>(a.animation.get()));
    if (a.active < a.data->rows.size())
    {
        const auto ref = a.data->rows[a.active];
        a.animation_bank = find_animation_audio_bank(a.data->packages[ref.package].path);
    }
    a.companion_clip.reset();
    a.companion_variants.clear();
    a.companion_base.reset();
    if (a.view->companion)
    {
        a.companion_clip = bind_animation_model(*a.animation, *a.view->companion);
        for (const auto &variant : a.animation_variants)
            a.companion_variants.push_back(bind_animation_model(*variant, *a.view->companion));
        if (a.base_animation)
            a.companion_base = bind_animation_model(*a.base_animation, *a.view->companion);
    }
}
const AnimationInfo &clock_info(const App &a)
{
    if (a.animation_variants.empty() || !a.pose_grid)
        return animation_info(*a.animation);
    return animation_info(*a.animation_variants[animation_timeline_variant(a.animation_variants, a.active_variant)]);
}
std::vector<std::shared_ptr<const AnimationClip>> load_variants(const Snapshot &data, Ref ref, const Preview &view,
                                                                bool blends)
{
    std::vector<std::shared_ptr<const AnimationClip>> result;
    const auto &p = data.packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    const auto &rig = view.animation_rig ? *view.animation_rig : *view.model;
    auto first = load_animation(data.packages, p, asset, rig);
    if (view.animation_rig)
        first = bind_animation_model(*first, *view.model);
    const auto count = animation_info(*first).blends;
    result.push_back(first);
    for (unsigned blend = 1; blends && blend < count; ++blend)
    {
        auto clip = load_animation(data.packages, p, asset, rig, blend);
        if (view.animation_rig)
            clip = bind_animation_model(*clip, *view.model);
        result.push_back(std::move(clip));
    }
    return result;
}
std::vector<std::shared_ptr<const AnimationClip>> load_loose_variants(const Preview &preview, const fs::path &path)
{
    const auto *view = &preview;
    const auto &rig = view->animation_rig ? *view->animation_rig : *view->model;
    PreviewSettings saved;
    for (std::size_t i = 0; i < view->loose_animations.size(); ++i)
        if (view->loose_animations[i].path == path)
        {
            saved.sequence = PreviewSequenceSettings{view->loose_animations[i].info.name, 0, int(i), 0};
            break;
        }
    Bytes metadata;
    if (view->saved_descriptor && !view->saved_descriptor->rig.empty())
    {
        metadata = read_file(view->saved_descriptor->rig);
    }
    auto state = prepare_loose_animation_composition(saved, view->loose_animations, rig, *view->model, metadata);
    if (state.variants.empty())
        throw Error(state.warnings.empty() ? "This animation cannot be played." : state.warnings.front());
    return std::move(state.variants);
}
std::vector<std::shared_ptr<const AnimationClip>> load_studio_variants(const Bytes &source, const ModelPreview &model,
                                                                       unsigned index, bool blends)
{
    std::vector<std::shared_ptr<const AnimationClip>> result{load_studio_animation(source, model, index)};
    for (unsigned blend = 1; blends && blend < animation_info(*result.front()).blends; ++blend)
        result.push_back(load_studio_animation(source, model, index, blend));
    return result;
}
void build_preview(App &a)
{
    // A running job would reject the work below, so the selection must not move first.
    if (a.busy)
        return;
    const auto choice = a.builder.selection;
    auto primary = a.data->guids.find(choice.model);
    if (primary == a.data->guids.end())
        throw Error("The model of this preview is not open. Open its package and try again.");
    auto data = a.data;
    auto ref = primary->second;
    std::size_t row = ref.asset;
    for (std::size_t p = 0; p < ref.package; ++p)
        row += data->packages[p].assets.size();
    a.active = row;
    a.selected = {row};
    work(a, "preview " + data->packages[ref.package].assets[ref.asset].name, [data, ref, choice](Result &r) {
        r.kind = Result::preview;
        r.view = decode(*data, ref, {});
        r.view->first_person = choice.first_person;
        if (choice.rig)
        {
            auto rig = data->guids.find(choice.rig);
            if (rig == data->guids.end())
                throw Error("The rig of this animation is not open. Open its package and try again.");
            const auto &p = data->packages[rig->second.package];
            const auto &asset = p.assets[rig->second.asset];
            r.view->animation_rig = std::make_shared<ModelPreview>(preview_rig(p, asset));
            r.view->animations.clear();
            for (auto guid : model_animation_guids(data->packages, p, asset))
                if (auto found = data->guids.find(guid); found != data->guids.end())
                    r.view->animations.push_back(found->second);
        }
        if (choice.hands)
        {
            auto hands = data->guids.find(choice.hands);
            if (hands == data->guids.end())
                throw Error("The second model of this preview is not open. Open its package and try again.");
            r.view->companion = alpha::LoadPreviewCompanion(
                data->packages[hands->second.package], data->packages[hands->second.package].assets[hands->second.asset]);
        }
    });
}
void restore_descriptor(App &a)
{
    auto descriptor = std::move(*a.pending_descriptor);
    a.pending_descriptor.reset();
    if (descriptor.layout != "loaded-rpaks")
    {
        a.active = SIZE_MAX;
        a.selected.clear();
        const auto title = "preview " + path_text(descriptor.model.filename());
        work(a, title, [descriptor = std::move(descriptor)](Result &r) {
            r.kind = Result::preview;
            auto loose = load_loose_preview(descriptor);
            r.view = std::make_shared<Preview>();
            r.view->model = std::move(loose.model);
            r.view->animation_rig = std::move(loose.rig);
            r.view->companion = std::move(loose.hands);
            r.view->loose_animations = std::move(loose.animations);
            r.view->animation = std::move(loose.selected);
            r.view->restored_base = std::move(loose.base);
            r.view->prepared_composition = loose.prepared_composition
                                               ? std::optional<AnimationComposition>(*loose.prepared_composition)
                                               : std::nullopt;
            r.view->saved_descriptor = descriptor;
            r.view->first_person = descriptor.first_person;
            r.view->saved_settings = descriptor.settings;
            for (const auto &warning : loose.warnings)
                r.view->error += warning + "\n";
        });
        return;
    }
    auto data = a.data;
    std::optional<Ref> primary;
    if (descriptor.model_guid)
    {
        if (auto found = data->guids.find(descriptor.model_guid); found != data->guids.end())
            primary = found->second;
    }
    else
        for (auto ref : data->rows)
        {
            const auto &asset = data->packages[ref.package].assets[ref.asset];
            if (lower(asset.name) == lower(path_text(descriptor.model)))
            {
                if (primary)
                    throw Error("Several open models have the name this preview was saved with. Close the packages you do not need.");
                primary = ref;
            }
        }
    if (!primary)
        throw Error("The model of this preview is not open. Open its package and try again.");
    auto ref = *primary;
    std::size_t row = ref.asset;
    for (std::size_t p = 0; p < ref.package; ++p)
        row += data->packages[p].assets.size();
    a.active = row;
    a.selected = {row};
    work(a, "preview " + data->packages[ref.package].assets[ref.asset].name, [data, ref, descriptor = std::move(descriptor)](Result &r) {
        r.kind = Result::preview;
        r.view = decode(*data, ref, {});
        auto &view = *r.view;
        if (!view.model)
            throw Error("This preview file does not name a model RUT can show.");
        if (descriptor.rig_guid)
        {
            auto found = data->guids.find(descriptor.rig_guid);
            if (found == data->guids.end())
                throw Error("The rig of this preview is not open. Open its package and try again.");
            auto rig = found->second;
            view.animation_rig = std::make_shared<ModelPreview>(
                preview_rig(data->packages[rig.package], data->packages[rig.package].assets[rig.asset]));
            view.animations.clear();
            for (auto guid : model_animation_guids(data->packages, data->packages[rig.package],
                                                   data->packages[rig.package].assets[rig.asset]))
                if (auto clip = data->guids.find(guid); clip != data->guids.end())
                    view.animations.push_back(clip->second);
        }
        if (descriptor.hands_guid)
        {
            auto found = data->guids.find(descriptor.hands_guid);
            if (found == data->guids.end())
                throw Error("The second model of this preview is not open. Open its package and try again.");
            auto hands = found->second;
            view.companion =
                alpha::LoadPreviewCompanion(data->packages[hands.package], data->packages[hands.package].assets[hands.asset]);
        }
        auto load_saved_clip = [&](const PreviewSequenceSettings &selected) {
            if (view.studio_source)
            {
                std::vector<PreviewSequenceSettings> available;
                for (const auto &entry : view.studio_animations)
                    available.push_back({entry.info.name, 0, int(entry.index), selected.variant});
                auto index = find_preview_sequence(selected, available);
                if (index < 0)
                    throw Error("The model no longer has the animation this preview was saved with.");
                return load_studio_animation(*view.studio_source, *view.model,
                                             view.studio_animations[std::size_t(index)].index,
                                             unsigned(selected.variant));
            }
            std::vector<PreviewSequenceSettings> available;
            for (std::size_t i = 0; i < view.animations.size(); ++i)
            {
                auto clip = view.animations[i];
                const auto &asset = data->packages[clip.package].assets[clip.asset];
                available.push_back({asset.name, asset.guid, int(i), selected.variant});
            }
            auto index = find_preview_sequence(selected, available);
            if (index < 0)
                throw Error("The animation of this preview is not open. Open its package and try again.");
            auto clip = view.animations.at(std::size_t(index));
            const auto &rig = view.animation_rig ? *view.animation_rig : *view.model;
            auto result =
                load_animation(data->packages, data->packages[clip.package],
                               data->packages[clip.package].assets[clip.asset], rig, unsigned(selected.variant));
            return view.animation_rig ? bind_animation_model(*result, *view.model) : result;
        };
        if (descriptor.settings.sequence)
        {
            auto composition = restore_animation_composition(
                descriptor.settings, [&](const PreviewSequenceSettings &choice, bool require_nonadditive) {
                    auto selected = choice;
                    selected.variant = 0;
                    std::vector<std::shared_ptr<const AnimationClip>> variants;
                    auto clip = load_saved_clip(selected);
                    if (require_nonadditive && animation_info(*clip).delta)
                        throw Error("The base animation of this preview is an additive one, so it cannot be a base.");
                    const auto blends = animation_info(*clip).blends;
                    variants.push_back(clip);
                    for (unsigned blend = 1; blend < blends; ++blend)
                    {
                        selected.variant = int(blend);
                        variants.push_back(load_saved_clip(selected));
                    }
                    return variants;
                });
            if (composition.variants.empty())
                throw Error(composition.warnings.empty() ? "This animation cannot be played."
                                                         : composition.warnings.front());
            view.animation = composition.variants[composition.variant];
            if (!composition.base_variants.empty())
                view.restored_base = composition.base_variants[composition.base_variant];
            view.prepared_composition = std::move(composition);
        }
        else
            prepare_initial_draw(*data, view);
        view.saved_descriptor = descriptor;
        view.first_person = descriptor.first_person;
        view.saved_settings = descriptor.settings;
    });
}
void collect(App &a)
{
    if (a.worker.joinable() && !a.worker.ended())
        return;
    std::unique_ptr<Result> r;
    {
        std::lock_guard lock(a.mutex);
        // Keep a completed 3D load intact until the panel can adopt it, but only while the 3D view can still appear:
        // once its creation failed, holding the result would keep the job slot busy forever (queued map packages,
        // later jobs and closing would all wait on it).
        if (!a.scene && a.scene_failure.empty() && a.result && a.result->error.empty() &&
            (a.result->kind == Result::collision || (a.result->kind == Result::preview && a.result->view &&
                                                     (a.result->view->effect || a.result->view->model))))
            return;
        r = std::move(a.result);
    }
    if (!r)
        return;
    rsr::load_trace("ui: collect got result");
    if (a.worker.joinable())
        a.worker.join();
    rsr::load_trace("ui: worker joined");
    a.busy = false;
    a.locator_total = 0;
    if (a.loading_packages)
    {
        a.loading_packages = false;
        a.load_notice_until = ImGui::GetTime() + 4.;
    }
    if (!r->graphModule.empty())
        try
        {
            universal_record_outputs(r->graphModule, r->graphAction, r->graphInputs, r->graphOutputs,
                                     r->error.empty() ? 0 : 2);
        }
        catch (const std::exception &e)
        {
            a.failed_work = "add the result to the project";
            a.error = e.what();
        }
    if (!r->error.empty())
    {
        if (r->kind == Result::located && !a.panel)
            a.locator_open = false;
        if (r->kind == Result::preview)
        {
            a.view = std::make_shared<Preview>();
            a.view->error = r->error;
            a.scene_ready = false;
            clear_scene_view(a.scene);
            a.texture->clear();
        }
        a.error = r->error;
        a.failed_work = r->what;
        a.message(r->error);
        return;
    }
    if (r->kind == Result::lookup)
    {
        a.locator_matches = std::move(r->matches);
        return;
    }
    if (!r->index_warning.empty())
    {
        a.message("Warning: " + r->index_warning);
        ui::notify(ui::NotifyKind::Warn, "The list of assets was not saved", r->index_warning.c_str(), "Details",
                   open_activity_action);
    }
    if (r->panel)
    {
        a.panel = std::move(r->panel);
        a.locator_selected = -1;
        a.locator_matches = {};
    }
    if (r->kind == Result::load)
    {
        rsr::load_trace("ui: load result received");
        a.silent_events.clear();
        a.data = std::move(r->data);
        universal_rui_packages({a.data, &a.data->packages});
        rsr::load_trace("ui: rui packages done");
        a.animation_audio.clear();
        a.ui_textures.clear();
        a.selected.clear();
        a.active = SIZE_MAX;
        a.view = std::make_shared<Preview>();
        a.scene_ready = false;
        a.animation.reset();
        a.animation_playing = false;
        // The previous snapshot's preview state (clips, variants, companion, collision view) goes with it.
        a.base_animation.reset();
        a.companion_clip.reset();
        a.companion_base.reset();
        a.animation_variants.clear();
        a.companion_variants.clear();
        a.base_variants.clear();
        a.base_variant = 0;
        a.collision_viewmodel.reset();
        a.audio_panel.reset();
        clear_scene_view(a.scene);
        a.texture->clear();
        filter(a);
        rsr::load_trace("ui: filter done");
        // Packages that could not be opened next to the ones that were.
        if (!r->message.empty())
        {
            a.message(r->message);
            ui::notify(ui::NotifyKind::Warn, "Some packages could not be opened",
                       r->message.substr(0, r->message.find('\n')).c_str(), "Details", open_activity_action);
        }
        a.message(counted(a.data->rows.size(), "asset") + " in " + counted(a.data->packages.size(), "package"));
        if (a.capture_asset || !a.capture_name.empty())
        {
            auto found = a.data->guids.find(a.capture_asset);
            std::optional<Ref> captured;
            if (found != a.data->guids.end())
                captured = found->second;
            else
                for (auto ref : a.data->rows)
                {
                    const auto &package = a.data->packages[ref.package];
                    if (package.format == "audio" && package.assets[ref.asset].guid == a.capture_asset)
                    {
                        captured = ref;
                        break;
                    }
                }
            if (!captured && !a.capture_name.empty())
                for (const auto wanted = relationship_name(a.capture_name); auto ref : a.data->rows)
                    if (relationship_name(a.data->packages[ref.package].assets[ref.asset].name) == wanted)
                    {
                        captured = ref;
                        break;
                    }
            if (captured)
            {
                std::size_t index = captured->asset;
                for (std::size_t p = 0; p < captured->package; ++p)
                    index += a.data->packages[p].assets.size();
                a.selected = {index};
                a.scroll_to_asset = index;
                select(a, index);
            }
            a.capture_asset = 0;
            a.capture_name.clear();
        }
    }
    else if (r->kind == Result::base_animation)
    {
        a.base_animation = std::move(r->clip);
        a.base_variants = std::move(r->variants);
        a.base_variant = 0;
        for (std::size_t i = 0; i < a.base_variants.size(); ++i)
            if (a.base_variants[i] == a.base_animation)
                a.base_variant = unsigned(i);
        a.base_frame = std::clamp(a.base_frame, 0.f, float(std::max(1u, animation_info(*a.base_animation).frames) - 1));
        if (a.view->companion)
            a.companion_base = bind_animation_model(*a.base_animation, *a.view->companion);
        a.animation_uploaded = -1;
        a.message("Additive base ready");
    }
    else if (r->kind == Result::animation)
    {
        adopt_animation(a, std::move(r->clip), std::move(r->variants));
        a.playing_sequence = r->sequence;
        a.message("Animation ready: " + animation_info(*a.animation).name);
    }
    else if (r->kind == Result::collision)
    {
        a.view->collision = r->view->collision;
        PreviewSettings camera;
        scene_capture_preview_settings(a.scene, camera);
        a.collision_viewmodel = scene_viewmodel_settings(a.scene);
        auto state = set_scene_model(a.scene, a.view->collision, a.data, a.data->packages, 0);
        a.scene_ready = state.ready;
        if (state.ready)
        {
            auto settings = scene_viewmodel_settings(a.scene);
            settings.firstPerson = false;
            set_scene_viewmodel_settings(a.scene, settings);
            scene_restore_preview_settings(a.scene, camera);
            a.collision_view = true;
        }
        else
            a.error = state.blocker;
        a.message(r->message);
    }
    else if (r->kind == Result::preview)
    {
        a.preview_focus = 4;
        a.animation_audio.clear();
        a.companion_clip.reset();
        a.animation_variants.clear();
        a.base_animation.reset();
        a.base_variants.clear();
        a.base_variant = 0;
        a.rig_pose_values.clear();
        a.animation.reset();
        a.animation_time = 0;
        a.animation_playing = false;
        a.view = std::move(r->view);
        a.audio_panel.reset();
        a.collision_view = false;
        a.collision_viewmodel.reset();
        a.model_bodies.clear();
        a.ui_image = 0;
        a.ui_filter.clear();
        a.paused = false;
        a.show_bones = false;
        if (a.view->document)
            a.documents[a.view->document->source()] = a.view->document;
        a.scene_ready = false;
        std::uint64_t source_guid = a.view->model ? a.view->model->source_guid : 0;
        if (a.active < a.data->rows.size())
        {
            const auto ref = a.data->rows[a.active];
            source_guid = a.data->packages[ref.package].assets[ref.asset].guid;
        }
        if (a.view->effect)
        {
            auto s = set_scene_effect(a.scene, a.view->effect, a.data, a.data->packages, source_guid);
            a.scene_ready = s.ready;
            if (s.ready)
                reset_scene_camera(a.scene);
            if (!s.ready)
                a.view->error = s.blocker;
            a.scene_note = s.ready ? s.blocker : std::string{};
        }
        else if (a.view->model)
        {
            auto s = set_scene_model(a.scene, a.view->model, a.data, a.data->packages, source_guid);
            a.scene_ready = s.ready;
            if (!s.ready || s.blocker.find("Unresolved surfaces") != std::string::npos)
                a.view->error = s.blocker;
            if (s.ready && a.view->model->vertices.empty())
            {
                a.show_bones = true;
                set_scene_model_bones(a.scene, true);
            }
        }
        else
            clear_scene_view(a.scene);
        a.texture->clear();
        a.texture_frame = a.texture_face = a.texture_slice = a.texture_layer = a.texture_mip = 0;
        if (!a.view->texture.empty())
            a.texture->set(a.view->texture);
        if (a.view->companion && a.scene_ready)
            set_scene_companion_model(a.scene, a.show_hands ? a.view->companion : nullptr);
        if (a.view->animation && a.scene_ready &&
            (a.capture_path.empty() || !rsr::env_setting_w(L"RSR_GUI_CAPTURE_STATIC_MODEL", nullptr, 0)))
        {
            adopt_animation(a, a.view->animation,
                            a.view->prepared_composition ? a.view->prepared_composition->variants
                                                         : std::vector<std::shared_ptr<const AnimationClip>>{});
            if (a.view->prepared_composition)
            {
                const auto &composition = *a.view->prepared_composition;
                a.active_variant = composition.variant;
                a.pose_grid = composition.pose_blending;
                a.base_frame = composition.base_frame;
                a.animation_time = composition.frame / std::max(.001f, animation_composition_timeline(composition).fps);
                a.restore_frame = composition.restore_frame;
                for (const auto &warning : composition.warnings)
                    a.message(warning);
            }
            if (a.view->initial_draw)
            {
                a.playing_sequence = a.view->initial_sequence;
                a.animation_loop = false;
            }
        }
        // First-person choice without saved settings (preview creator); saved settings apply it after their camera.
        if (a.view->first_person && a.scene_ready && !a.view->saved_settings)
        {
            auto viewmodel = scene_viewmodel_settings(a.scene);
            viewmodel.firstPerson = *a.view->first_person;
            set_scene_viewmodel_settings(a.scene, viewmodel);
        }
        if (a.view->saved_settings && a.scene_ready)
        {
            const auto &settings = *a.view->saved_settings;
            if (a.view->restored_base)
            {
                a.base_animation = a.view->restored_base;
                if (a.view->prepared_composition)
                {
                    a.base_variants = a.view->prepared_composition->base_variants;
                    a.base_variant = a.view->prepared_composition->base_variant;
                }
                if (a.view->companion)
                    a.companion_base = bind_animation_model(*a.base_animation, *a.view->companion);
            }
            scene_restore_preview_settings(a.scene, settings);
            a.base_frame = settings.base_frame.value_or(0);
            a.restore_frame = true;
            a.animation_sounds = settings.animation_audio.value_or(a.animation_sounds);
            a.animation_volume = settings.animation_audio_volume.value_or(a.animation_volume);
            a.show_hands = settings.show_hands.value_or(true);
            if (!a.show_hands)
                set_scene_companion_model(a.scene, {});
            if (settings.animation_audio_folder)
            {
                auto path = path_utf8(*settings.animation_audio_folder);
                a.animation_bank =
                    lower(path_text(path.extension())) == ".mbnk" ? path : find_animation_audio_bank(path);
                a.animation_audio.clear();
            }
            if (a.view->first_person)
            {
                auto viewmodel = scene_viewmodel_settings(a.scene);
                viewmodel.firstPerson = *a.view->first_person;
                set_scene_viewmodel_settings(a.scene, viewmodel);
            }
            if (settings.skin)
                set_scene_model_skin(a.scene, unsigned(*settings.skin));
            if (settings.lod)
                set_scene_model_lod(a.scene, unsigned(*settings.lod));
            if (settings.bodygroups)
                for (std::size_t i = 0; i < settings.bodygroups->size(); ++i)
                {
                    auto choice = unsigned((*settings.bodygroups)[i]);
                    a.model_bodies[unsigned(i)] = choice;
                    set_scene_model_body(a.scene, unsigned(i), choice);
                }
            if (settings.playback_speed)
                a.animation_speed = *settings.playback_speed;
            if (settings.additive_weight)
                a.additive_weight = *settings.additive_weight;
            if (a.animation && a.pose_grid)
            {
                auto grid = animation_blend_grid(*a.animation);
                for (unsigned axis = 0; axis < 2; ++axis)
                    if (auto saved = settings.pose_parameters.find(grid.axes[axis].name);
                        saved != settings.pose_parameters.end())
                        a.pose_parameters[axis] =
                            std::clamp(saved->second, std::min(grid.axes[axis].start, grid.axes[axis].end),
                                       std::max(grid.axes[axis].start, grid.axes[axis].end));
            }
            if (settings.looping)
                a.animation_loop = *settings.looping;
            if (settings.playing)
                a.animation_playing = *settings.playing;
            if (a.animation && settings.frame)
            {
                const auto &info = clock_info(a);
                a.animation_time = std::clamp(double(*settings.frame) / std::max(.001f, info.fps), 0., info.duration);
                a.animation_uploaded = -1;
            }
        }
        if (a.pending_navigation && a.pending_navigation->owner.get() == a.data.get())
        {
            auto nav = *a.pending_navigation;
            std::size_t offset = 0;
            for (std::size_t line = 1; line < nav.line && offset < a.view->text.size(); ++line)
            {
                auto end = a.view->text.find('\n', offset);
                offset = end == std::string::npos ? a.view->text.size() : end + 1;
            }
            a.goto_offset = std::min(a.view->text.size(), offset + (nav.column ? nav.column - 1 : 0));
            a.goto_length = nav.matchBytes;
            a.pending_navigation.reset();
        }
        a.message(a.view->error.empty() ? "Preview ready" : a.view->error);
    }
    else if (r->kind == Result::saved)
        saved_result(a, *r);
    else if (r->kind == Result::located)
    {
        if (!r->message.empty())
            a.message(r->message);
    }
    else
        a.message(r->message);
}
PatchSaveState patch_save_state(const App &a)
{
    PatchSaveState s;
    for (const auto &[path, doc] : a.documents)
    {
        if (!doc)
            continue;
        if (doc->has_invalid_drafts())
            s.invalid.push_back(path);
        if (const auto n = doc->change_count())
        {
            ++s.documents;
            s.changes += n;
        }
    }
    return s;
}
bool streamed_changes(const PatchDocument &doc)
{
    for (const auto &field : doc.fields())
        if (field.changed && field.streamed)
            return true;
    return false;
}
void save(App &a, PackageSave how)
{
    const bool overwrite = how == PackageSave::overwrite;
    if (a.busy)
        return;
    const auto state = patch_save_state(a);
    if (!state.invalid.empty())
    {
        a.failed_work = "save";
        a.error = "A changed value in " + path_text(state.invalid.front().filename()) +
                  " is not valid. Correct it in Asset info, or click Reset there.";
        a.message(a.error);
        return;
    }
    std::vector<std::pair<fs::path, std::shared_ptr<PatchDocument>>> docs;
    for (const auto &[path, doc] : a.documents)
        if (doc && doc->change_count())
            docs.emplace_back(path, doc);
    if (docs.empty())
    {
        a.message("Nothing to save: no value was changed.");
        return;
    }
    std::vector<char> copy(docs.size(), overwrite ? 0 : 1);
    std::vector<char> next(docs.size(), 0);
    if (how == PackageSave::next_patch)
        for (const auto &[path, doc] : docs)
            if (streamed_changes(*doc))
            {
                a.failed_work = "save";
                a.error = path_text(path.filename()) +
                          " has changes in a STARPAK. A next patch file cannot hold them. Save a patched copy.";
                a.message(a.error);
                return;
            }
    if (overwrite)
    {
        std::wstring names, streamed;
        for (std::size_t i = 0; i < docs.size(); ++i)
        {
            const auto line =
                L"\n    " + docs[i].first.wstring() + L"  (" + wide(counted(docs[i].second->change_count(), "change")) + L")";
            if (streamed_changes(*docs[i].second))
            {
                copy[i] = 1;
                streamed += line;
            }
            else
                names += line;
        }
        std::wstring text;
        if (!names.empty())
            text =
                L"Overwrite the original RPAK with your changes?" + names +
                L"\n\nA backup is written beside each original first. Its name ends in .bak and the date.";
        if (!streamed.empty())
            text +=
                (text.empty() ? L"" : L"\n\n") +
                std::wstring(
                    L"These packages have changes in a STARPAK. Other packages may use the same STARPAK, so it is not "
                    L"overwritten. They are saved as patched copies in a folder you choose:") +
                streamed;
        if (rsr::dialogs::message(a.window, text.c_str(), L"Overwrite original RPAK",
                        MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK)
            return;
    }
    fs::path folder;
    if (how == PackageSave::next_patch)
    {
        for (std::size_t i = 0; i < docs.size(); ++i)
        {
            const auto place = ask_package_save(a.window, how, docs[i].first, folder_memory(a, "patch"), folder);
            if (!place)
                return;
            folder = place->folder;
            next[i] = place->how == PackageSave::next_patch;
        }
    }
    else if (std::find(copy.begin(), copy.end(), 1) != copy.end())
    {
        folder = pick_folder(a.window, L"Save patched package copy", folder_memory(a, "save"));
        if (folder.empty())
            return;
    }
    const auto packer = pack_tool();
    a.message(overwrite ? "Saving. The originals are backed up first." : "Saving patched copies.");
    work(a, "save patched packages", [docs, copy, next, folder, packer](Result &r) {
        r.kind = Result::saved;
        std::size_t saved = 0;
        std::string lines;
        rsr::job_log::step("Save packages", docs.size());
        for (std::size_t i = 0; i < docs.size(); ++i)
        {
            const auto &[path, doc] = docs[i];
            const auto name = path_text(path.filename());
            rsr::job_log::Item saving("package", path_text(path, false), true);
            try
            {
                if (next[i])
                {
                    const auto done = save_edited_package(doc->edited(), {PackageSave::next_patch, folder}, packer);
                    r.copied.emplace_back(path, staged_changes(*doc));
                    r.saved_outputs.push_back(done.file);
                    lines += "\n" + name + ": " + done.text;
                }
                else if (copy[i])
                {
                    auto output = doc->save_copy(folder);
                    r.copied.emplace_back(path, staged_changes(*doc));
                    r.saved_outputs.push_back(output);
                    lines += "\n" + name + ": patched copy saved: " + path_text(output);
                }
                else
                {
                    auto backup = doc->overwrite_original();
                    r.saved_outputs.push_back(path);
                    lines += "\n" + name + ": original overwritten. Backup: " + path_text(backup);
                    // The saved document still describes the old bytes; adopt a fresh one opened on the new original.
                    std::shared_ptr<PatchDocument> fresh = std::make_shared<PatchDocument>();
                    try
                    {
                        fresh->open(path);
                    }
                    catch (const std::exception &e)
                    {
                        fresh.reset();
                        lines += " (open it again to go on editing: " + std::string(e.what()) + ")";
                    }
                    r.overwritten.emplace_back(path, std::move(fresh));
                }
                ++saved;
            }
            catch (const std::exception &e)
            {
                ++r.save_failures;
                saving.fail(e.what());
                lines += "\n" + name + ": not saved: " + e.what();
            }
        }
        r.message =
            "Saved " + std::to_string(saved) + " of " + counted(docs.size(), "package") + "." + lines;
        if (!saved)
            r.error = r.message;
    });
}
void patch_save_button(App &a, const char *id)
{
    const auto state = patch_save_state(a);
    ImGui::PushID(id);
    const bool blocked = !state.invalid.empty();
    ImGui::BeginDisabled(a.busy || !state.changes || blocked);
    const auto label = state.changes ? "Save patched RPak (" + std::to_string(state.changes) + ")..."
                                     : std::string("Save patched RPak...");
    if (rsr::aligned_button(label.c_str()))
        ImGui::OpenPopup("patch-save");
    RSR_TUT_TARGET("research.save_patched");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        if (blocked)
            ImGui::SetTooltip("A changed value in %s is not valid. Correct or reset it first.",
                              path_text(state.invalid.front().filename()).c_str());
        else if (!state.changes)
            ImGui::SetTooltip("Nothing was changed yet. Change a value in Asset info first.");
        else
            ImGui::SetTooltip(
                "%s in %s. Save a patched copy (%s), or overwrite the original and keep a backup.",
                counted(state.changes, "change").c_str(), counted(state.documents, "package").c_str(),
                rsr::keys::label("research.save").c_str());
    }
    if (ImGui::BeginPopup("patch-save"))
    {
        if (const auto how = package_save_items(true, rsr::keys::label("research.save").c_str()))
            save(a, *how);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}
static void change_package(App &a, std::size_t index, PackageChange change, bool put, PackageSave how)
{
    change.package = a.data->packages[index].path;
    if (const auto open = a.documents.find(change.package);
        open != a.documents.end() && open->second && (open->second->change_count() || open->second->has_invalid_drafts()))
    {
        a.error = path_text(change.package.filename()) + " has changed values. Save or reset them first.";
        a.message(a.error);
        return;
    }
    if (put)
    {
        const auto from = pick_files(a.window);
        if (from.empty())
            return;
        for (const auto &file : from)
            change.put.push_back({file, {}});
        if (!change.take.empty()) // Only these assets, from the package that has them.
        {
            for (const auto guid : std::exchange(change.take, {}))
                for (auto &source : change.put)
                    source.assets.emplace_back(guid, guid);
            if (change.put.size() > 1)
            {
                a.error = "Choose 1 package to replace assets from.";
                a.message(a.error);
                return;
            }
        }
    }
    const auto place = ask_package_save(a.window, how, change.package, folder_memory(a, "patch"));
    if (!place)
        return;
    const auto packer = pack_tool();
    a.message("Saving " + path_text(change.package.filename()) + "...");
    work(a, "change " + path_text(change.package.filename()), [change, place = *place, packer](Result &r) {
        r.kind = Result::saved;
        rsr::job_log::step("Change package");
        const auto done = save_edited_package(edit_package(change, packer), place, packer);
        r.saved_outputs.push_back(done.file);
        if (place.how == PackageSave::overwrite)
            r.overwritten.emplace_back(change.package, nullptr);
        r.message = "Saved 1 package.\n" + path_text(change.package.filename()) + ": " + done.text;
    });
}
void package_change_menu(App &a, std::size_t package, const std::vector<std::uint64_t> &guids)
{
    if (a.data->packages[package].format != "rpak")
        return;
    const auto entry = [&](const char *label, bool enabled, bool selection, bool put) {
        if (!ImGui::BeginMenu(label, enabled && !a.busy))
            return;
        if (const auto how = package_save_items(true))
            change_package(a, package, {{}, {}, selection ? guids : std::vector<std::uint64_t>{}}, put, *how);
        ImGui::EndMenu();
    };
    entry("Replace from a package", !guids.empty(), true, true);
    entry("Take out of the package", !guids.empty(), true, false);
    entry("Add assets of a package", true, false, true);
}
// Consume the native exporter's exact transaction ownership, never a folder crawl.
rapidjson::Document read_export_report(const fs::path &report)
{
    if (!fs::is_regular_file(report))
        throw Error("The export ended without its list of files. Export again, and look in the Job log if it comes back.");
    std::ifstream input(report, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(input)), {});
    rapidjson::Document data;
    data.Parse(text.c_str());
    return data;
}
std::vector<std::string> project_export_outputs(const fs::path &output, const rapidjson::Document &data,
                                                std::vector<std::string> *source_inputs)
{
    if (data.HasParseError() || !data.IsObject() || !data.HasMember("schema") || !data["schema"].IsString() ||
        std::string(data["schema"].GetString()) != "resource-explorer-export-v1" || !data.HasMember("passed") ||
        !data["passed"].IsBool() || !data["passed"].GetBool() || !data.HasMember("files") || !data["files"].IsArray())
        throw Error("The export did not finish. Export again, and look in the Job log if it comes back.");
    if (source_inputs && data.HasMember("automaticDependencies") && data["automaticDependencies"].IsObject())
    {
        const auto &discovery = data["automaticDependencies"];
        if (discovery.HasMember("loadedPackages") && discovery["loadedPackages"].IsArray())
            for (const auto &item : discovery["loadedPackages"].GetArray())
                if (item.IsString())
                    source_inputs->push_back(item.GetString());
    }
    const auto root = fs::canonical(output);
    std::vector<std::string> outputs;
    std::set<fs::path> seen;
    for (const auto &file : data["files"].GetArray())
    {
        if (!file.IsObject() || !file.HasMember("path") || !file["path"].IsString())
            throw Error("The list of exported files is damaged. Export again.");
        const auto relative = checked_relative(file["path"].GetString());
        const auto path = fs::canonical(root / relative);
        (void)checked_relative(path_text(fs::relative(path, root)));
        if (!fs::is_regular_file(path))
            throw Error("An exported file is missing: " + path_text(relative) + ". Export again.");
        if (seen.insert(path).second)
            outputs.push_back(path_text(path, false));
    }
    return outputs;
}
void export_scope_controls(App &a)
{
    ImGui::SetNextItemWidth(250);
    setting_control(a, "export_scope");
    RSR_TUT_INT("settings.export.scope", &a.export_dependency_scope);
    hint(
        "Automatic exports a rig with its animations, and everything else with what it uses. All referenced assets adds "
        "models, materials, textures and shaders.");
    ImGui::SetNextItemWidth(250);
    setting_control(a, "model_format");
    RSR_TUT_INT("research.export_format", &a.model_export_format);
    hint(
        "QC + SMD writes a .qc with its skeleton and animation SMDs, ready to compile again. SMD only writes no .qc.");
}
fs::path folder_memory(const App &a, const char *purpose)
{
    return a.settings_path.empty() ? fs::path()
                                   : a.settings_path.parent_path() / (std::string("last-folder-") + purpose + ".txt");
}
void discard_running_export(App &a)
{
    std::shared_ptr<ExportRun> run;
    {
        std::lock_guard lock(a.export_mutex);
        run = a.export_run;
    }
    if (run)
    {
        run->cancel();
        run->discard();
    }
}
void run_export_isolated(App &a, const std::vector<std::string> &args, const fs::path &output, const fs::path &report,
                         std::stop_token stop)
{
    std::array<wchar_t, 32768> module{};
    const auto moduleLength = GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
    if (!moduleLength || moduleLength >= module.size())
        throw Error("RUT could not find its own program file to export with.");
    std::array<wchar_t, MAX_PATH + 1> temp{};
    // A too-small buffer returns the required length and leaves it unwritten.
    if (const auto tempLength = GetTempPathW(DWORD(temp.size()), temp.data()); !tempLength || tempLength >= temp.size())
        throw Error("Windows gave no temporary folder to export with.");
    const auto argvFile = fs::path(temp.data()) / ("rut-export-" + std::to_string(GetCurrentProcessId()) + "-" +
                                                   std::to_string(GetTickCount64()) + ".json");
    {
        std::string json = "[";
        for (const auto &x : args)
        {
            if (json.size() > 1)
                json += ',';
            json += json_string(x);
        }
        json += ']';
        std::ofstream file(argvFile, std::ios::binary);
        file << json;
        if (!file)
            throw Error("The temporary folder could not be written. Check that the disk is not full.");
    }
    struct RemoveArgv
    {
        fs::path path;
        ~RemoveArgv()
        {
            std::error_code e;
            fs::remove(path, e);
        }
    } removeArgv{argvFile};
    auto run = std::make_shared<ExportRun>();
    run->output = output;
    run->report = report;
    {
        std::error_code e;
        run->hadOutput = fs::exists(output, e);
        run->hadReport = fs::exists(report, e);
    }
    run->job = CreateJobObjectW(nullptr, nullptr);
    if (!run->job)
        throw Error("Windows could not start the export. Close some programs and try again.");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(run->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        throw Error("Windows could not start the export. Close some programs and try again.");
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + std::wstring(module.data()) + L"\" --retriever-argv \"" + argvFile.wstring() + L"\"";
    if (!spawn_process(nullptr, cmd.data(), CREATE_NO_WINDOW, nullptr, si, pi, run->job))
    {
        const auto code = GetLastError();
        CloseHandle(rd);
        CloseHandle(wr);
        throw Error("Windows could not start the export (error " + std::to_string(code) + ")");
    }
    CloseHandle(wr);
    run->process = pi.hProcess;
    CloseHandle(pi.hThread);
    {
        std::lock_guard lock(a.export_mutex);
        a.export_run = run;
    }
    struct Unpublish
    {
        App &a;
        ~Unpublish()
        {
            std::lock_guard lock(a.export_mutex);
            a.export_run.reset();
        }
    } unpublish{a};
    std::string tail;
    rsr::job_log::Program program(pi.dwProcessId, path_text(fs::path(cmd), false));
    {
        std::stop_callback onStop(stop, [&run] { run->cancel(); });
        const rsr::map::PermitPause pause; // the core belongs to the program now
        char buffer[8192];
        DWORD read = 0;
        while (ReadFile(rd, buffer, sizeof(buffer), &read, nullptr) && read)
        {
            tail.append(buffer, read);
            rsr::job_log::beat();
            if (tail.size() > 256 * 1024)
                tail.erase(0, tail.size() - 128 * 1024);
        }
        CloseHandle(rd);
        WaitForSingleObject(pi.hProcess, INFINITE);
    }
    if (stop.stop_requested())
    {
        run->discard();
        throw Error("Export cancelled");
    }
    DWORD code = 2;
    GetExitCodeProcess(pi.hProcess, &code);
    program.ended(code);
    // An export that left assets out is finished too. Its report, the last thing it prints, names them.
    const auto report_end = tail.rfind("\"complete\":false");
    if (!code || (code == 2 && report_end != std::string::npos && tail.find('\n', report_end) + 1 >= tail.size()))
        return;
    // The CLI reports failures as a final {"passed":false,"error":...} line.
    std::string message;
    for (std::size_t end = tail.size(); end && message.empty();)
    {
        const auto start = tail.rfind('\n', end - 1);
        const auto begin = start == std::string::npos ? 0 : start + 1;
        rapidjson::Document line;
        line.Parse(tail.data() + begin, end - begin);
        if (!line.HasParseError() && line.IsObject() && line.HasMember("error") && line["error"].IsString())
            message = line["error"].GetString();
        if (start == std::string::npos)
            break;
        end = start;
    }
    throw Error(message.empty() ? "The export stopped without saying why (code " + std::to_string(code) + "). Look in the Job log." : message);
}
void export_selection(App &a)
{
    if (a.busy || a.selected.empty())
        return;
    auto folder = pick_folder(a.window, L"Choose export folder", folder_memory(a, "export"));
    if (folder.empty())
        return;
    const fs::path output = folder;
    std::vector<std::string> args{"export"}, graphInputs;
    for (const auto &p : a.data->packages)
    {
        args.push_back(path_text(p.path));
        graphInputs.push_back(path_text(p.path, false));
    }
    for (auto i : a.selected)
    {
        const auto ref = a.data->rows[i];
        const auto &p = a.data->packages[ref.package];
        const auto &x = p.assets[ref.asset];
        args.push_back(p.format == "rpak" ? "--guid" : "--name-exact");
        args.push_back(p.format == "rpak" ? hex64(x.guid) : x.name);
    }
    if (a.raw)
        args.push_back("--raw");
    if (!a.raw)
    {
        args.push_back("--model-format");
        constexpr const char *formats[] = {"native", "smd", "cast", "rmax", "qc", "qci", "obj", "stl"};
        args.push_back(formats[std::clamp(a.model_export_format, 0, int(std::size(formats)) - 1)]);
        if (a.view->model && a.scene_ready)
        {
            auto state = scene_view_status(a.scene);
            args.push_back("--model-lod");
            args.push_back(std::to_string(state.model_lod));
            args.push_back("--model-skin");
            args.push_back(std::to_string(state.model_skin));
        }
    }
    if (!a.raw && a.texture_export_format)
    {
        args.push_back("--texture-format");
        args.push_back(a.texture_export_format == 1 ? "dds" : a.texture_export_format == 2 ? "png" : "metadata");
        args.push_back("--mip");
        args.push_back(a.texture_export_all_mips ? "all" : std::to_string(a.texture_mip));
    }
    bool rig_selection = true, has_rig = false;
    for (auto i : a.selected)
    {
        const auto ref = a.data->rows[i];
        const auto &asset = a.data->packages[ref.package].assets[ref.asset];
        has_rig |= asset.type == "arig";
        rig_selection &= asset.type == "arig" || asset.type == "aseq" || asset.type == "asqd";
    }
    const bool rig_scope =
        a.export_dependency_scope == 2 || (a.export_dependency_scope == 0 && rig_selection && has_rig);
    const bool full_scope = a.export_dependency_scope == 3 || (a.export_dependency_scope == 0 && !rig_scope);
    if (rig_scope)
        args.push_back("--rig-animations");
    else if (full_scope)
        args.push_back("--with-dependencies");
    if (rig_scope || full_scope)
        for (const auto &root : a.locator_roots)
        {
            args.push_back("--dependency-root");
            args.push_back(path_text(root));
        }
    args.push_back("--out");
    args.push_back(path_text(output));
    auto report = output.parent_path() / (output.filename().wstring() + L".export-report.json");
    args.push_back("--report");
    args.push_back(path_text(report));
    universal_set_research_busy(true);
    work(a, "export " + counted(a.selected.size(), "asset"), [&a, args = std::move(args), output, report, graphInputs = std::move(graphInputs)](Result &r) {
        r.kind = Result::exported;
        r.graphModule = "retriever";
        r.graphAction = "export";
        r.graphInputs = graphInputs;
        run_export_isolated(a, args, output, report, a.work_stop.get_token());
        const auto data = read_export_report(report);
        r.graphOutputs = project_export_outputs(output, data, &r.graphInputs);
        std::size_t qcs = 0, smds = 0;
        for (const auto &path : r.graphOutputs)
        {
            const auto extension = lower(path_text(path_utf8(path).extension()));
            qcs += extension == ".qc";
            smds += extension == ".smd";
        }
        std::size_t failedCount = 0;
        std::string firstFailure;
        constexpr std::string_view failed_prefix = "Export failed: ";
        if (data.HasMember("assets") && data["assets"].IsArray())
            for (const auto &x : data["assets"].GetArray())
            {
                if (!x.IsObject() || !x.HasMember("skipReason") || !x["skipReason"].IsString())
                    continue;
                const std::string_view why = x["skipReason"].GetString();
                if (!why.starts_with(failed_prefix))
                    continue;
                ++failedCount;
                rsr::job_log::Item(x.HasMember("type") && x["type"].IsString() ? x["type"].GetString() : "asset",
                                   x.HasMember("name") && x["name"].IsString() ? x["name"].GetString() : "unnamed")
                    .fail(why.substr(failed_prefix.size()));
                if (firstFailure.empty())
                {
                    if (x.HasMember("name") && x["name"].IsString())
                        firstFailure = std::string(x["name"].GetString()) + ": ";
                    firstFailure += why.substr(failed_prefix.size());
                }
            }
        // Counts every published file; QC/SMD totals are added only when the export produced them.
        r.message = "Exported " + counted(r.graphOutputs.size(), "file") +
                    (qcs || smds ? " (" + std::to_string(qcs) + " QC, " + std::to_string(smds) + " SMD)"
                                 : std::string()) +
                    " to " + path_text(output) +
                    (failedCount ? "\n" + counted(failedCount, "asset") +
                                       " could not be exported and " + (failedCount == 1 ? "was" : "were") +
                                       " skipped. First: " + firstFailure + "\nAll reasons are in the Job log."
                                 : std::string());
    });
}
} // igui
} // rsr
