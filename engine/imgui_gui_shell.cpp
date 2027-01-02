// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
#include "foundation/source_games.hpp"
#include "foundation/map_parallel.hpp"
namespace rsr::ui
{
/* S3 notifications: fixed ring of the last 100 notices (toasts and the bell's center). Strings are
   copied once on notify; drawing formats nothing but the relative age of visible center rows. */
namespace
{
struct NoticeEntry
{
    NotifyKind kind = NotifyKind::Info;
    char title[64]{};
    char detail[160]{};
    char action[20]{};
    void (*action_fn)(void *) = nullptr;
    void *action_data = nullptr;
    double time = 0;
    bool toast = false;
};
struct NoticeRing
{
    std::array<NoticeEntry, 100> items{};
    std::size_t head = 0, count = 0;
    int unread = 0;
};
NoticeRing &notice_ring()
{
    static NoticeRing ring;
    return ring;
}
void notice_copy(char *out, std::size_t size, const char *in)
{
    if (!in)
    {
        out[0] = 0;
        return;
    }
    std::snprintf(out, size, "%s", in);
}
void (*palette_opener)() = nullptr;
}
void notify(NotifyKind kind, const char *title, const char *detail, const char *action_label, void (*action)(void *),
            void *action_data)
{
    auto &ring = notice_ring();
    auto &e = ring.items[ring.head];
    e = NoticeEntry{};
    e.kind = kind;
    notice_copy(e.title, sizeof(e.title), title);
    notice_copy(e.detail, sizeof(e.detail), detail);
    notice_copy(e.action, sizeof(e.action), action_label);
    e.action_fn = action;
    e.action_data = action_data;
    e.time = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
    e.toast = true;
    ring.head = (ring.head + 1) % ring.items.size();
    ring.count = std::min(ring.count + 1, ring.items.size());
    ++ring.unread;
}
void set_palette_opener(void (*open)())
{
    palette_opener = open;
}
bool open_palette()
{
    if (!palette_opener)
        return false;
    palette_opener();
    return true;
}
}
namespace rsr
{
namespace igui
{
void unload(App &a, bool all, std::optional<std::size_t> package, bool confirm)
{
    if (a.busy)
        return;
    if (confirm && unsaved(a) &&
        rsr::dialogs::message(a.window, L"The changes in these packages are not saved. Unload them and lose the changes?", L"Unsaved changes",
                    MB_YESNO | MB_ICONQUESTION, {L"&Unload", L"&Keep"}) != IDYES)
        return;
    std::set<std::size_t> removed;
    if (package)
        removed.insert(*package);
    else if (all)
    {
        for (std::size_t i = 0; i < a.data->packages.size(); ++i)
            removed.insert(i);
    }
    else
        for (auto i : a.selected)
            if (i < a.data->rows.size())
                removed.insert(a.data->rows[i].package);
    auto next = std::make_shared<Snapshot>();
    for (std::size_t i = 0; i < a.data->packages.size(); ++i)
        if (!removed.contains(i))
            next->packages.push_back(a.data->packages[i]);
        else
            a.documents.erase(a.data->packages[i].path);
    a.player.stop();
    a.animation_audio.clear();
    clear_scene_view(a.scene);
    a.texture->clear();
    a.silent_events.clear();
    a.data = std::move(next);
    a.panel.reset();
    universal_rui_packages({a.data, &a.data->packages});
    a.ui_textures.clear();
    rebuild(*a.data);
    a.active = SIZE_MAX;
    a.selected.clear();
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
    a.package_filter.clear();
    filter(a);
}
void saved_result(App &a, Result &r)
{
    for (auto &[path, changes] : r.copied)
        a.saved_changes[path] = std::move(changes);
    for (auto &[path, fresh] : r.overwritten)
    {
        auto old = a.documents.contains(path) ? a.documents.at(path) : std::shared_ptr<PatchDocument>{};
        if (fresh)
            a.documents[path] = fresh;
        else
            a.documents.erase(path);
        if (old && a.view && a.view->document == old)
            a.view->document = fresh;
    }
    std::istringstream lines(r.message);
    std::string line, summary;
    std::getline(lines, summary);
    while (std::getline(lines, line))
        a.message(line);
    a.message(summary);
    if (r.save_failures)
        a.error = r.message;
    if (r.saved_outputs.empty() || a.closing_save)
        return;
    std::wstring list;
    for (const auto &path : r.saved_outputs)
        list += L"\n    " + path.wstring();
    const auto prompt =
        wide(summary) + L"\n\nOpen what was saved now?" + list +
        (r.overwritten.empty()
             ? L""
             : L"\n\nOverwritten packages are opened again, so that previews and exports show the new version.");
    if (rsr::dialogs::message(a.window, prompt.c_str(), L"Package saved", MB_YESNO | MB_ICONINFORMATION) != IDYES)
        return;
    for (const auto &[path, fresh] : r.overwritten)
    {
        const auto key = lower(path_text(fs::absolute(path)));
        for (std::size_t i = 0; i < a.data->packages.size(); ++i)
            if (lower(path_text(fs::absolute(a.data->packages[i].path))) == key)
            {
                unload(a, false, i, false);
                break;
            }
    }
    load(a, r.saved_outputs);
}
void choose_associations(App &a)
{
    std::array<wchar_t, 32768> module{};
    const auto n = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!n || n >= module.size())
        throw Error("RUT could not find its own program file, so Windows cannot open files with it.");
    auto write = [](const std::wstring &key, const wchar_t *name, const std::wstring &value) {
        HKEY handle = nullptr;
        const auto created =
            RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &handle, nullptr);
        if (created != ERROR_SUCCESS)
            throw Error("Windows did not let RUT add itself to the programs that open packages.");
        const auto result = RegSetValueExW(handle, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                                           static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(handle);
        if (result != ERROR_SUCCESS)
            throw Error("Windows did not let RUT add itself to the programs that open packages.");
    };
    const std::wstring prog = L"ReSourceReSearch.Package";
    write(L"Software\\Classes\\" + prog, nullptr, L"ReSource asset package");
    write(L"Software\\Classes\\" + prog + L"\\shell\\open\\command", nullptr,
          L"\"" + std::wstring(module.data()) + L"\" --open \"%1\"");
    for (auto extension : {L".rpak", L".vpk"})
    {
        write(L"Software\\Classes\\" + std::wstring(extension) + L"\\OpenWithProgids", prog.c_str(), L"");
        write(L"Software\\ReSourceReSearch\\Capabilities\\FileAssociations", extension, prog);
    }
    write(L"Software\\ReSourceReSearch\\Capabilities", L"ApplicationName", L"ReSource ReSearch");
    write(L"Software\\ReSourceReSearch\\Capabilities", L"ApplicationDescription",
          L"Browse and export ReSource asset packages");
    write(L"Software\\RegisteredApplications", L"ReSource ReSearch", L"Software\\ReSourceReSearch\\Capabilities");
    for (const wchar_t *legacy :
         {/*kRenamed*/ L"Software\\Classes\\ReSourceExplorer.Package", /*kRenamed*/ L"Software\\ReSourceExplorer",
          /*kRenamed*/ L"Software\\Classes\\ReSourceRetriever.Package", /*kRenamed*/ L"Software\\ReSourceRetriever"})
        RegDeleteTreeW(HKEY_CURRENT_USER, legacy);
    for (auto extension : {L".rpak", L".vpk"})
        RegDeleteKeyValueW(HKEY_CURRENT_USER,
                           (L"Software\\Classes\\" + std::wstring(extension) + L"\\OpenWithProgids").c_str(),
                           /*kRenamed*/ L"ReSourceExplorer.Package");
    for (auto extension : {L".rpak", L".vpk"})
        RegDeleteKeyValueW(HKEY_CURRENT_USER,
                           (L"Software\\Classes\\" + std::wstring(extension) + L"\\OpenWithProgids").c_str(),
                           /*kRenamed*/ L"ReSourceRetriever.Package");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", /*kRenamed*/ L"ReSource Retriever");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    ShellExecuteW(a.window, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
    a.message("In the Windows Settings window, choose ReSource ReSearch for .rpak and .vpk files.");
}
void choose_codec(App &a)
{
    if (a.busy)
        return;
    const auto file = rsr::dialogs::choose_one(
        {.title = L"Choose the Miles decoder of your game", .types = L"Miles decoder (*.dll)\0*.dll\0", .owner = a.window});
    if (file.empty())
        return;
    set_audio_codec_path(file);
    a.preferences.audio_codec = path_text(audio_codec_path(), false);
    if (!a.preferences_failed)
        save_preferences_preserving_roam(a.settings_path, a.preferences);
    a.message("Miles decoder set. Sound previews use it from now on.");
    if (a.active < a.data->rows.size())
        select(a, a.active);
}
void choose_oodle(App &a)
{
    if (a.busy)
        return;
    const auto file = rsr::dialogs::choose_one(
        {.title = L"Choose the Oodle library of your game", .types = L"Oodle library (*.dll)\0*.dll\0", .owner = a.window});
    if (file.empty())
        return;
    set_wrap_oodle_library(file);
    a.preferences.wrap_codec = path_text(wrap_oodle_library(), false);
    if (!a.preferences_failed)
        save_preferences_preserving_roam(a.settings_path, a.preferences);
    auto current = a.data;
    work(a, "read the open packages again", [current](Result &r) {
        r.kind = Result::load;
        r.data = std::make_shared<Snapshot>(*current);
        for (auto &p : r.data->packages)
            if (p.format == "rpak")
                for (auto &asset : p.assets)
                    if (asset.type == "wrap")
                    {
                        asset.blocker = wrap_blocker(p, asset);
                        asset.native_export = asset.blocker.empty();
                    }
        rebuild(*r.data);
    });
    a.message("Oodle library set. Compressed files open with it from now on.");
}
std::optional<Ref> selected_rui(const App &a)
{
    if (!a.data || a.selected.size() != 1 || *a.selected.begin() >= a.data->rows.size())
        return std::nullopt;
    const auto ref = a.data->rows[*a.selected.begin()];
    const auto &package = a.data->packages[ref.package];
    const auto &asset = package.assets[ref.asset];
    if (package.format == "rpak" && package.version == 8 && asset.type == "ui" && asset.version == 39)
        return ref;
    return std::nullopt;
}
std::optional<Ref> selected_efct(const App &a)
{
    if (!a.data || a.selected.size() != 1 || *a.selected.begin() >= a.data->rows.size())
        return std::nullopt;
    const auto ref = a.data->rows[*a.selected.begin()];
    const auto &package = a.data->packages[ref.package];
    if (package.format == "rpak" && package.assets[ref.asset].type == "efct")
        return ref;
    return std::nullopt;
}
void decompile_selected_rui(const App &a, const Ref &ref)
{
    const auto &package = a.data->packages[ref.package];
    universal_decompile_rui(path_text(package.path, false), hex64(package.assets[ref.asset].guid));
}
void port_selection(App &a)
{
    if (a.busy || a.selected.empty())
        return;
    std::vector<PortingSelection> selection;
    selection.reserve(a.selected.size());
    for (auto i : a.selected)
        if (i < a.data->rows.size())
        {
            auto ref = a.data->rows[i];
            selection.push_back({ref.package, ref.asset});
        }
    if (selection.empty())
        return;
    std::array<wchar_t, 32768> module{};
    GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
    auto request =
        fs::temp_directory_path() / ("resource-universal-selection-" + std::to_string(GetCurrentProcessId()) + "-" +
                                     std::to_string(GetTickCount64()) + ".json");
    write_porting_request(request, a.data->packages, selection, module.data());
    universal_selection(path_text(request, false));
    a.message("The selection was added to RePort.");
}
namespace
{
// One file through the common dialog (filter pairs end with a double NUL); empty when cancelled.
fs::path pick_one_file(HWND owner, const wchar_t *title, const wchar_t *filter, const wchar_t *extension, bool saving,
                       const fs::path &initial = {})
{
    return rsr::dialogs::choose_one(
        {.title = title, .types = filter, .extension = extension, .start = initial, .save = saving, .owner = owner});
}
}
void preview_descriptor_dialog(App &a, bool saving)
{
    fs::path path = pick_one_file(a.window, saving ? L"Save preview settings" : L"Open preview settings",
                                  L"ReSource preview (*.rpreview)\0*.rpreview\0\0", L"rpreview", saving);
    if (path.empty())
        return;
    if (!saving)
    {
        auto descriptor = load_preview_descriptor(path);
        auto packages = descriptor.packages;
        a.pending_descriptor = std::move(descriptor);
        if (!packages.empty())
            load(a, std::move(packages));
        return;
    }
    if (!a.view || !a.view->model)
        return;
    PreviewDescriptor descriptor = a.view->saved_descriptor.value_or(PreviewDescriptor{});
    if (a.view->saved_settings)
        descriptor.settings = *a.view->saved_settings;
    descriptor.packages.clear();
    if (a.active < a.data->rows.size())
    {
        auto ref = a.data->rows[a.active];
        const auto &asset = a.data->packages[ref.package].assets[ref.asset];
        descriptor.model_guid = asset.guid;
        descriptor.model = path_utf8(asset.name);
    }
    if (a.view->animation_rig)
        descriptor.rig_guid = a.view->animation_rig->source_guid;
    if (a.view->companion)
        descriptor.hands_guid = a.view->companion->source_guid;
    for (const auto &package : a.data->packages)
        descriptor.packages.push_back(package.path);
    scene_capture_preview_settings(a.scene, descriptor.settings);
    descriptor.first_person = scene_viewmodel_settings(a.scene).firstPerson;
    auto state = scene_view_status(a.scene);
    descriptor.settings.skin = state.model_skin;
    descriptor.settings.lod = state.model_lod;
    std::vector<std::uint64_t> bodies(a.view->model->bodyparts.size());
    for (auto [part, body] : a.model_bodies)
        if (part < bodies.size())
            bodies[part] = body;
    descriptor.settings.bodygroups = std::move(bodies);
    descriptor.settings.playing = a.animation_playing;
    descriptor.settings.looping = a.animation_loop;
    descriptor.settings.playback_speed = a.animation_speed;
    descriptor.settings.base_frame = a.base_frame;
    descriptor.settings.animation_audio = a.animation_sounds;
    descriptor.settings.animation_audio_volume = a.animation_volume;
    descriptor.settings.animation_audio_folder = path_text(a.animation_bank);
    descriptor.settings.show_hands = a.show_hands;
    descriptor.settings.additive_weight = a.additive_weight;
    descriptor.settings.pose_blending = a.pose_grid;
    if (a.animation && a.pose_grid)
    {
        auto grid = animation_blend_grid(*a.animation);
        for (unsigned axis = 0; axis < 2; ++axis)
            if (!grid.axes[axis].name.empty())
                descriptor.settings.pose_parameters[grid.axes[axis].name] = a.pose_parameters[axis];
    }
    // A clip is saved by its package asset, its model-embedded sequence index or its loose file, whichever names it.
    auto sequence_settings = [&](const std::string &name) {
        PreviewSequenceSettings saved;
        saved.name = name;
        for (std::size_t i = 0; i < a.view->animations.size(); ++i)
        {
            auto clip = a.view->animations[i];
            const auto &entry = a.data->packages[clip.package].assets[clip.asset];
            if (entry.name == name)
            {
                saved.guid = entry.guid;
                saved.index = int(i);
                break;
            }
        }
        for (const auto &entry : a.view->studio_animations)
            if (entry.info.name == name)
                saved.index = int(entry.index);
        for (std::size_t i = 0; i < a.view->loose_animations.size(); ++i)
            if (a.view->loose_animations[i].info.name == name)
            {
                saved.name = path_text(a.view->loose_animations[i].path.stem());
                saved.index = int(i);
                break;
            }
        return saved;
    };
    if (a.animation)
    {
        PreviewSequenceSettings sequence = sequence_settings(animation_info(*a.animation).name);
        sequence.variant = int(a.active_variant);
        descriptor.settings.sequence = std::move(sequence);
        if (a.base_animation)
        {
            descriptor.settings.base_animation = sequence_settings(animation_info(*a.base_animation).name);
            descriptor.settings.base_animation->variant = int(a.base_variant);
            descriptor.settings.base_chosen = true;
        }
        descriptor.settings.frame = float(a.animation_time * clock_info(a).fps);
    }
    save_preview_descriptor(path, descriptor);
    a.message("Saved preview settings: " + path_text(path));
}
namespace
{
// Dependencies and dependants of one loaded asset, each with Browse to select it in the asset list.
void builder_links(App &a, std::uint64_t guid, const char *what)
{
    auto found = a.data->guids.find(guid);
    if (found == a.data->guids.end())
        return;
    const auto &asset = a.data->packages[found->second.package].assets[found->second.asset];
    const auto &names = a.data->builder_inventory.names;
    std::vector<Ref> dependants;
    if (auto it = a.data->dependents.find(asset.guid); it != a.data->dependents.end())
        dependants = it->second;
    if (auto it = a.data->named_dependents.find(relationship_name(asset.name)); it != a.data->named_dependents.end())
        for (auto r : it->second)
            if (std::none_of(dependants.begin(), dependants.end(),
                             [&](const Ref &e) { return e.package == r.package && e.asset == r.asset; }))
                dependants.push_back(r);
    const auto &t = ui::tok();
    auto row = [&](std::uint64_t target, const std::string &label, std::optional<Ref> ref) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (!ref)
            ImGui::PushStyleColor(ImGuiCol_Text, t.warn);
        ImGui::TextUnformatted(label.c_str());
        if (!ref)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered() && target)
            ImGui::SetTooltip(ref ? "GUID %s"
                                  : "No open package has this asset. File, Find missing packages finds the package that "
                                    "does.\nGUID %s",
                              hex64(target).c_str());
        ImGui::TableSetColumnIndex(1);
        if (ref && ui::link_button("Browse"))
            navigate_asset(a, *ref);
    };
    auto table = [&](const char *id, auto &&body) {
        if (ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("browse", ImGuiTableColumnFlags_WidthFixed);
            body();
            ImGui::EndTable();
        }
    };
    ImGui::PushID(what);
    const auto title = std::string(what) + " dependencies";
    if (ui::section_header(title.c_str(), int(asset.dependencies.size() + asset.dependency_names.size()), false))
        table("dependencies", [&] {
            int n = 0;
            for (auto target : asset.dependencies)
            {
                if (!target)
                    continue;
                ImGui::PushID(n++);
                auto name = names.find(target);
                auto ref = a.data->guids.find(target);
                row(target, name != names.end() ? name->second : hex64(target),
                    ref != a.data->guids.end() ? std::optional<Ref>(ref->second) : std::nullopt);
                ImGui::PopID();
            }
            for (const auto &name : asset.dependency_names)
            {
                ImGui::PushID(n++);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(name.c_str());
                ImGui::PopID();
            }
        });
    const auto used = std::string(what) + " is used by";
    if (ui::section_header(used.c_str(), int(dependants.size()), false))
    {
        hint("Assets in the open packages that use this one. Packages that are not open are not searched.");
        table("dependants", [&] {
            int n = 0;
            for (auto r : dependants)
            {
                ImGui::PushID(n++);
                const auto &user = a.data->packages[r.package].assets[r.asset];
                row(user.guid, user.name.empty() ? hex64(user.guid) : user.name, r);
                ImGui::PopID();
            }
        });
    }
    ImGui::PopID();
}
// A path field with its Browse button on the same row; true when the path changed.
bool builder_path(App &a, const char *label, std::string &value, const wchar_t *filter, const wchar_t *extension,
                  const char *purpose)
{
    ImGui::PushID(label);
    const auto &m = ui::met();
    ui::prop_label(label);
    const float browse = m.space_l * 2 + ImGui::CalcTextSize("Browse").x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - browse));
    bool changed = ui::path_input("##path", filter ? "File" : "Folder", &value);
    ImGui::SameLine();
    if (ui::secondary_button("Browse"))
    {
        fs::path picked;
        if (filter)
            picked = pick_one_file(a.window, L"Choose file", filter, extension, false, path_utf8(value));
        else
            picked = pick_folder(a.window, L"Choose folder", folder_memory(a, purpose));
        if (!picked.empty())
        {
            value = path_text(picked, false);
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}
PreviewDescriptor builder_loose_descriptor(const alpha::PreviewBuilder &b)
{
    PreviewDescriptor descriptor;
    descriptor.layout = loose_preview_layout;
    descriptor.model = path_utf8(b.looseModel);
    descriptor.rig = path_utf8(b.looseRig);
    descriptor.animations = path_utf8(b.looseAnimations);
    descriptor.asset_root = path_utf8(b.looseRoot);
    descriptor.hands = path_utf8(b.looseHands);
    descriptor.first_person = b.selection.first_person;
    return descriptor;
}
template <class T> bool builder_ready(rsr::map::Task<T> &job)
{
    return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
}
void sequences_builder_section(App &a)
{
    auto &b = a.builder;
    const auto &inventory = a.data->builder_inventory;
    const auto &m = ui::met();
    static constexpr const wchar_t *model_filter = L"Loose model (*.rmdl)\0*.rmdl\0\0";
    static constexpr const wchar_t *rig_filter = L"Loose rig (*.rrig)\0*.rrig\0\0";
    // Background loose-file work finishes here, on the UI thread that owns the builder.
    if (builder_ready(b.related))
        try
        {
            auto found = b.related.get();
            b.looseRoot = path_text(found.root, false);
            b.looseRig = path_text(found.rig, false);
            b.looseAnimations = path_text(found.animations, false);
            b.status = found.rigs.empty()       ? "No rig was found near this model. Choose the rig and the animation folder."
                       : found.rigs.size() > 1  ? std::format("{} rigs were found. Choose the one this model uses.", found.rigs.size())
                       : found.animations.empty() ? "The rig was found, but no animations. Choose the animation folder."
                                                  : "The rig and its animations were found.";
        }
        catch (const std::exception &error)
        {
            b.status = error.what();
        }
    if (builder_ready(b.check))
        try
        {
            b.status = b.check.get();
        }
        catch (const std::exception &error)
        {
            b.status = error.what();
        }
    dim_text("Choose assets, then preview them in the scene.");
    // First person applies to the live scene at once and is carried into the preview the creator builds.
    const bool live = a.scene_ready && a.view && a.view->model;
    if (live)
        b.selection.first_person = scene_viewmodel_settings(a.scene).firstPerson;
    if (ImGui::Checkbox("Use first person view", &b.selection.first_person) && live)
    {
        auto viewmodel = scene_viewmodel_settings(a.scene);
        viewmodel.firstPerson = b.selection.first_person;
        set_scene_viewmodel_settings(a.scene, viewmodel);
    }
    const char *tabs[] = {"Loaded RPAKs", "Loose files"};
    ui::text_tabs("preview-creator-source", tabs, nullptr, 2, &b.tab);
    ImGui::Dummy({0, m.space_xs});
    if (b.tab == 0)
    {
        if (inventory.models.empty())
            dim_text("Open RPAKs that hold models, rigs and animations to choose them here.");
        else
        {
            if (b.DrawLoadedChoices(inventory))
                b.status.clear();
            if (!b.missing.empty())
            {
                const auto title = counted(b.missing.size(), "used asset is not open", "used assets are not open");
                ImGui::PushID("missing");
                if (ui::section_header(title.c_str(), int(b.missing.size()), false))
                    for (auto guid : b.missing)
                        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().warn), "%s", hex64(guid).c_str());
                ImGui::PopID();
            }
            if (ui::primary_button("Preview animations", ui::Icon::None, {0, 0}, b.CanCreate() && !a.busy))
                try
                {
                    build_preview(a);
                    b.status.clear();
                }
                catch (const std::exception &error)
                {
                    b.status = error.what();
                }
            if (b.selection.model)
                builder_links(a, b.selection.model, "Model");
            const auto rig = b.selection.rig            ? b.selection.rig
                             : b.linkedRigs.size() == 1 ? b.linkedRigs.front()
                                                        : 0;
            if (rig)
                builder_links(a, rig, "Rig");
        }
    }
    else
    {
        const bool working = b.related.valid() || b.check.valid();
        if (builder_path(a, "Model", b.looseModel, model_filter, L"rmdl", "preview-model") &&
            fs::is_regular_file(path_utf8(b.looseModel)) && !working)
            b.related = rsr::map::map_async([model = path_utf8(b.looseModel)] {
                return find_loose_related(model);
            });
        if (ui::secondary_button("Find related files", ui::Icon::Search, {0, 0}, !working && !b.looseModel.empty()))
            b.related = rsr::map::map_async([model = path_utf8(b.looseModel)] {
                return find_loose_related(model);
            });
        if (builder_path(a, "Rig", b.looseRig, rig_filter, L"rrig", "preview-rig") &&
            fs::is_regular_file(path_utf8(b.looseRig)))
            if (auto folder = find_loose_animation_folder(path_utf8(b.looseRig)); !folder.empty())
                b.looseAnimations = path_text(folder, false);
        builder_path(a, "Animations", b.looseAnimations, nullptr, nullptr, "preview-animations");
        ImGui::PushID("optional");
        if (ui::section_header("Optional files", -1, false))
        {
            builder_path(a, "Export root", b.looseRoot, nullptr, nullptr, "preview-export-root");
            dim_text("The folder that holds the exported mdl, material and texture folders. Without it the model shows "
                     "no materials.");
            builder_path(a, "Hands", b.looseHands, model_filter, L"rmdl", "preview-hands");
        }
        ImGui::PopID();
        if (ui::secondary_button("Check files", ui::Icon::None, {0, 0}, !working && !b.looseModel.empty()))
        {
            b.status = "Checking files";
            b.check = rsr::map::map_async([descriptor = builder_loose_descriptor(b)] {
                return check_loose_preview(descriptor);
            });
        }
        ImGui::SameLine();
        if (ui::primary_button("Save rpreview and open", ui::Icon::None, {0, 0}, !working && !a.busy &&
                                                                                    !b.looseModel.empty()))
            try
            {
                const auto descriptor = builder_loose_descriptor(b);
                check_loose_preview(descriptor);
                auto initial = b.looseOutput.empty() ? fs::path(descriptor.model).replace_extension(".rpreview")
                                                     : path_utf8(b.looseOutput);
                auto output = pick_one_file(a.window, L"Save animation preview",
                                            L"ReSource preview (*.rpreview)\0*.rpreview\0\0", L"rpreview", true,
                                            initial);
                if (!output.empty())
                {
                    save_preview_descriptor(output, descriptor);
                    b.looseOutput = path_text(output, false);
                    a.pending_descriptor = load_preview_descriptor(output);
                    b.status = "Saved " + path_text(output.filename()) + " and opened the animation preview.";
                }
            }
            catch (const std::exception &error)
            {
                b.status = error.what();
            }
        if (working)
            dim_text("Reading files");
        ImGui::PushID("formats");
        if (ui::section_header("Format support", -1, false))
            ImGui::TextWrapped("%s", loose_preview_format_support);
        ImGui::PopID();
    }
    ImGui::BeginDisabled(!(a.view && a.view->model));
    if (ui::secondary_button("Save current preview"))
        try
        {
            preview_descriptor_dialog(a, true);
        }
        catch (const std::exception &error)
        {
            b.status = error.what();
        }
    ImGui::EndDisabled();
    if (!b.status.empty())
        ImGui::TextWrapped("%s", b.status.c_str());
}
void snapshot(App &a)
{
    const auto file = rsr::dialogs::choose_one({.title = L"Save preview PNG",
                                                .types = L"PNG image (*.png)\0*.png\0",
                                                .extension = L"png",
                                                .save = true,
                                                .owner = a.window});
    if (file.empty())
        return;
    save_scene_preview_png(a.scene, file);
    a.message("Saved preview: " + path_text(file));
}
void custom_palette_contents(App &a)
{
    bool changed = false;
    auto edit = [&](const char *name, std::uint32_t &value) {
        auto original = color(value);
        float rgb[] = {original.x, original.y, original.z};
        if (ImGui::ColorEdit3(name, rgb))
        {
            // Round, not truncate, so an untouched channel keeps its exact 8-bit value.
            auto byte = [](float c) { return unsigned(std::clamp(c, 0.f, 1.f) * 255.f + .5f); };
            value = (byte(rgb[0]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[2]);
            changed = true;
        }
    };
    auto &palette = a.preferences.custom;
    edit("Background", palette.background);
    edit("Panels", palette.pane);
    edit("Text", palette.text);
    edit("Editor", palette.editor);
    edit("Editor text", palette.editor_text);
    edit("Dividers", palette.splitter);
    constexpr const char *names[] = {"Other assets", "Models",  "Textures", "Animations",
                                     "Materials",    "Scripts", "Effects"};
    static_assert(std::size(names) == std::tuple_size<decltype(palette.types)>::value);
    for (std::size_t i = 0; i < std::size(names); ++i)
        edit(names[i], palette.types[i]);
    if (changed)
    {
        a.preferences.theme = Theme::custom;
        theme(a);
    }
    const bool resetPalette = rsr::aligned_button("Reset custom palette");
    RSR_TUT_TARGET("settings.theme.reset_palette");
    if (resetPalette)
    {
        palette = Palette{};
        a.preferences.theme = Theme::custom;
        theme(a);
    }
    ImGui::TextDisabled("Saved with your ReSearch settings.");
}
void custom_palette(App &a)
{
    if (!a.custom_palette_open)
        return;
    ImGui::SetNextWindowSize({430, 540}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Custom palette", &a.custom_palette_open))
        custom_palette_contents(a);
    ImGui::End();
}
void locator_window(App &a)
{
    if (!a.locator_open)
        return;
    ImGui::SetNextWindowSize({800, 590}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Missing packages###Dependency locator", &a.locator_open))
    {
        ImGui::TextWrapped("The open packages use assets that are in other packages. This finds those packages in your "
                           "game and in the folders you add.");
        // The index keeps itself up to date with the installed game; the packages opened by hand are added to it here.
        const auto index = installed_asset_index_status();
        if (index.reading && index.total)
        {
            ImGui::TextDisabled("Reading game files: %zu of %zu", index.done, index.total);
            ImGui::ProgressBar(float(index.done) / float(index.total));
        }
        if (!index.failure.empty())
            ImGui::TextWrapped("%s", index.failure.c_str());
        if (!index.notice.empty() && ImGui::TreeNode("Game files with problems"))
        {
            ImGui::TextWrapped("%s", index.notice.c_str());
            ImGui::TreePop();
        }
        static std::uint64_t shown = 0;
        if (shown != index.version && !a.busy)
        {
            shown = index.version;
            a.panel.reset();
        }
        if (!a.panel)
        {
            if (!a.busy)
            {
                work(a, "look for the missing assets", [locator = a.locator, data = a.data](Result &r) {
                    r.kind = Result::located;
                    (void)wait_installed_asset_index();
                    locator->index(data->packages);
                    r.index_warning = locator->persist();
                    r.panel.emplace(*locator, data->packages);
                });
            }
            ImGui::TextDisabled("Looking for the missing assets...");
            ImGui::End();
            return;
        }
        const auto &panel = *a.panel;
        {
            auto stats = panel.stats;
            ImGui::TextDisabled("Searched %s with %s.", counted(stats.packages, "package").c_str(),
                                counted(stats.assets, "asset").c_str());
        }
        ImGui::BeginDisabled(a.busy);
        if (rsr::aligned_button("Search another folder..."))
        {
            auto folder = pick_folder(a.window, L"Choose a folder with packages", folder_memory(a, "package-source"));
            if (!folder.empty())
            {
                if (std::find(a.locator_roots.begin(), a.locator_roots.end(), folder) == a.locator_roots.end())
                    a.locator_roots.push_back(folder);
                a.locator_stop = std::stop_source{};
                a.locator_done = 0;
                a.locator_total = 0;
                work(a, "search " + path_text(folder, false), [&a, locator = a.locator, folder, data = a.data, token = a.locator_stop.get_token()](Result &r) {
                    r.kind = Result::located;
                    const fs::path roots[]{folder};
                    auto progress = locator->scan(roots, {}, token, [&a](const LocatorProgress &p) {
                        a.locator_done = p.completed;
                        a.locator_total = p.discovered;
                    });
                    r.index_warning = locator->persist();
                    r.panel.emplace(*locator, data->packages);
                    r.message = "Searched " + counted(progress.indexed + progress.reused, "package") +
                                (progress.rejected ? ". " + counted(progress.rejected, "file") + " could not be read"
                                                   : std::string());
                    for (const auto &error : progress.errors)
                        r.message += "\n" + error;
                });
            }
        }
        ImGui::EndDisabled();
        if (a.busy && a.locator_total)
        {
            ImGui::ProgressBar(float(a.locator_done) / float(a.locator_total));
            if (rsr::aligned_button("Cancel search"))
                a.locator_stop.request_stop();
        }
        ImGui::Separator();
        ImGui::BeginDisabled(a.busy);
        ImGui::SetNextItemWidth(-160);
        ImGui::InputTextWithHint("##lookup", "Full name of an asset", &a.locator_query);
        ImGui::SameLine();
        ImGui::Checkbox("GUID", &a.locator_guid);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Search by the asset's GUID instead of its name");
        ImGui::SameLine();
        if (rsr::aligned_button("Find"))
        {
            work(a, "find " + std::string(a.locator_query), [locator = a.locator, query = a.locator_query, guid = a.locator_guid](Result &r) {
                r.kind = Result::lookup;
                r.matches = locator_panel_lookup(*locator, query, guid);
            });
        }
        // Index IDs: one package can provide several candidates, so path IDs would collide.
        for (std::size_t c = 0; c < a.locator_matches.candidates.size(); ++c)
        {
            const auto &candidate = a.locator_matches.candidates[c];
            ImGui::PushID(int(c));
            ImGui::TextWrapped("%s   %s", candidate.name.c_str(), path_text(candidate.source.package).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Open"))
                load(a, {candidate.source.package});
            ImGui::PopID();
        }
        const auto &found = panel.found;
        const auto ambiguous = panel.ambiguous;
        if (panel.missing.empty())
            ImGui::TextUnformatted("Nothing is missing.");
        else
            ImGui::TextWrapped("%s missing, %s found.%s", counted(panel.missing.size(), "asset").c_str(),
                               counted(found.size(), "package").c_str(),
                               ambiguous ? (" " + counted(ambiguous, "asset is", "assets are") +
                                            " in several packages: select it below and choose 1.")
                                               .c_str()
                                         : "");
        ImGui::BeginDisabled(found.empty());
        if (rsr::aligned_button("Open the packages that were found"))
            load(a, std::vector<fs::path>(found.begin(), found.end()));
        ImGui::EndDisabled();
        ImGui::BeginChild("##missing-dependencies", {0, std::max(80.f, ImGui::GetContentRegionAvail().y * .6f)},
                          ImGuiChildFlags_Borders);
        ImGuiListClipper clip;
        clip.Begin(int(panel.missing.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &missing = panel.missing[std::size_t(i)];
                ImGui::PushID(i);
                const auto name = missing.guid ? hex64(missing.guid) : missing.name;
                auto label = name + "  <-  " + missing.owner_name;
                if (ImGui::Selectable(label.c_str(), a.locator_selected == i))
                    a.locator_selected = i;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", label.c_str());
                ImGui::PopID();
            }
        ImGui::EndChild();
        ImGui::BeginChild("##dependency-candidates", {0, 0}, ImGuiChildFlags_Borders);
        if (a.locator_selected >= 0 && std::size_t(a.locator_selected) < panel.missing.size())
        {
            const auto &missing = panel.missing[std::size_t(a.locator_selected)];
            ImGui::TextWrapped("%s", missing.owner_name.c_str());
            if (missing.lookup.candidates.empty())
                ImGui::TextWrapped("No package with this asset was found. If you have it, add its folder with \"Search "
                                   "another folder\".");
            for (std::size_t c = 0; c < missing.lookup.candidates.size(); ++c)
            {
                const auto &candidate = missing.lookup.candidates[c];
                ImGui::PushID(int(c));
                ImGui::TextWrapped("%s", path_text(candidate.source.package).c_str());
                if (ImGui::SmallButton("Open this package"))
                    load(a, {candidate.source.package});
                ImGui::PopID();
            }
        }
        else
            ImGui::TextDisabled("Select a missing asset to see the packages that have it.");
        ImGui::EndChild();
        ImGui::EndDisabled();
    }
    ImGui::End();
}
void open_blender_panel(App &a)
{
    // The panel lives in ReSearch's Asset info and dock, which exist only there and only with a model.
    if (universal_tools_active() || !(a.view && a.view->model))
    {
        a.blender.show_settings();
        return;
    }
    a.info_open = true;
    a.blender.show();
    if (a.blender.layout() != BlenderLayout::dock)
        ImGui::SetWindowFocus("Asset info");
}
int capture_info_tab(const App &a, const std::vector<const char *> &labels)
{
    // Read once per process. Not gated on capture_path: --ui-capture only sets it after its frame loop.
    (void)a;
    static bool consumed = false;
    if (consumed)
        return -1;
    wchar_t value[64]{};
    if (!rsr::env_setting_w(L"RUT_CAPTURE_INFO_TAB", value, 64) || !*value)
    {
        consumed = true;
        return -1;
    }
    const auto wanted = lower(utf8(value));
    for (std::size_t i = 0; i < labels.size(); ++i)
        if (lower(labels[i]) == wanted)
        {
            consumed = true;
            return int(i);
        }
    return -1;
}
// Capture-only input driver exercises the same buttons as an interactive click.
bool capture_action(const App &a, const wchar_t *action)
{
    if (a.capture_path.empty())
        return false;
    wchar_t value[64]{};
    return rsr::env_setting_w(L"RSR_GUI_CAPTURE_ACTION", value, 64) && std::wstring_view(value) == action;
}
void capture_click(App &a, const wchar_t *action)
{
    if (!capture_action(a, action))
        return;
    auto &io = ImGui::GetIO();
    if (a.frames == 16)
        ImGui::SetScrollHereY(.5f);
    if (a.frames == 20)
    {
        auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        io.AddMousePosEvent((lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f);
        io.AddMouseButtonEvent(0, true);
    }
    else if (a.frames == 21)
        io.AddMouseButtonEvent(0, false);
}
ShellState &shell()
{
    static ShellState s;
    return s;
}
App *shell_app = nullptr;
void open_activity_action(void *)
{
    if (shell_app)
    {
        shell_app->activity_open = true;
        universal_preview();
        if (auto *w = ImGui::FindWindowByName("Activity"))
            ImGui::FocusWindow(w);
    }
}
ui::Icon notice_icon(ui::NotifyKind kind)
{
    switch (kind)
    {
    case ui::NotifyKind::Ok:
        return ui::Icon::Check;
    case ui::NotifyKind::Warn:
        return ui::Icon::Warning;
    case ui::NotifyKind::Err:
        return ui::Icon::Error;
    default:
        return ui::Icon::Info;
    }
}
ui::Tone notice_tone(ui::NotifyKind kind)
{
    switch (kind)
    {
    case ui::NotifyKind::Ok:
        return ui::Tone::Ok;
    case ui::NotifyKind::Warn:
        return ui::Tone::Warn;
    case ui::NotifyKind::Err:
        return ui::Tone::Err;
    default:
        return ui::Tone::Accent;
    }
}
void notice_body(ui::NoticeEntry &e, bool toast)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    ImGui::BeginGroup();
    ui::icon(notice_icon(e.kind), ui::tone_color(notice_tone(e.kind)));
    ImGui::EndGroup();
    ImGui::SameLine(0, m.space_s);
    ImGui::BeginGroup();
    ui::push_font_semibold();
    ImGui::TextUnformatted(e.title);
    ui::pop_font();
    if (e.detail[0])
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (toast ? 250 : 270) * m.scale);
        ImGui::TextUnformatted(e.detail);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    if (e.action[0] && e.action_fn && ui::link_button(e.action))
    {
        e.action_fn(e.action_data);
        e.toast = false;
        if (!toast)
            ImGui::CloseCurrentPopup();
    }
    ImGui::EndGroup();
}
/* Toasts: bottom-right above the status bar, 320 px, at most 3; Info/Ok/Warn hide after 4 s, errors stay. */
void notification_toasts()
{
    auto &ring = ui::notice_ring();
    if (!ring.count)
        return;
    const double now = ImGui::GetTime();
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *vp = ImGui::GetMainViewport();
    float bottom = vp->WorkPos.y + vp->WorkSize.y - m.space_m;
    int shown = 0;
    for (std::size_t k = 0; k < ring.count && shown < 3; ++k)
    {
        const std::size_t i = (ring.head + ring.items.size() - 1 - k) % ring.items.size();
        auto &e = ring.items[i];
        if (!e.toast)
            continue;
        if (e.time <= 0)
            e.time = now;
        if (e.kind != ui::NotifyKind::Err && now - e.time > 4.0)
        {
            e.toast = false;
            continue;
        }
        ImGui::SetNextWindowPos({vp->WorkPos.x + vp->WorkSize.x - m.space_m, bottom}, ImGuiCond_Always, {1, 1});
        ImGui::SetNextWindowSize({320 * m.scale, 0});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, m.radius_l);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
        ImGui::PushStyleColor(ImGuiCol_WindowBg, t.popup);
        ImGui::PushStyleColor(ImGuiCol_Border, t.line);
        char id[24];
        std::snprintf(id, sizeof(id), "##toast%zu", i);
        if (ImGui::Begin(id, nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav))
        {
            const float right = ImGui::GetWindowContentRegionMax().x;
            notice_body(e, true);
            ImGui::SetCursorPos({right - m.icon_button + m.space_s, m.space_s * .5f});
            if (ui::icon_button("close", ui::Icon::Close, "Dismiss"))
                e.toast = false;
            bottom -= ImGui::GetWindowHeight() + m.space_s;
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        ++shown;
    }
}
/* Bell panel: last 100 notices, newest first, with Clear. */
void notification_center()
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::SetNextWindowSizeConstraints({340 * m.scale, 0}, {340 * m.scale, 460 * m.scale});
    if (!ImGui::BeginPopup("Notifications"))
        return;
    auto &ring = ui::notice_ring();
    ring.unread = 0;
    ui::push_font_title();
    ImGui::TextUnformatted("NOTIFICATIONS");
    ui::pop_font();
    if (ring.count)
    {
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize("Clear").x - m.space_s);
        if (ui::link_button("Clear"))
        {
            ring.count = 0;
            ring.head = 0;
        }
    }
    if (!ring.count)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted("Nothing new.");
        ImGui::PopStyleColor();
    }
    const double now = ImGui::GetTime();
    for (std::size_t k = 0; k < ring.count; ++k)
    {
        const std::size_t i = (ring.head + ring.items.size() - 1 - k) % ring.items.size();
        auto &e = ring.items[i];
        ImGui::PushID(int(i));
        ImGui::Dummy({0, m.space_xs});
        const ImVec2 top = ImGui::GetCursorScreenPos();
        notice_body(e, false);
        const int minutes = int((now - e.time) / 60);
        char age[16];
        if (minutes < 1)
            std::snprintf(age, sizeof(age), "now");
        else
            std::snprintf(age, sizeof(age), "%d min", minutes);
        // The age is drawn at the row's top right without moving the layout cursor: restoring a cursor past the last
        // item and then ending the popup is an ImGui user error (assert, which aborts the app).
        const float right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
        ImGui::GetWindowDrawList()->AddText({right - ImGui::CalcTextSize(age).x, top.y}, ImGui::GetColorU32(t.faint),
                                            age);
        ImGui::PopID();
    }
    ImGui::EndPopup();
}
/* Module ids of the Window menu mapped to workspace pages (universal.cpp WorkspacePage). */
int module_page(ui::Module module)
{
    return universal_module_page(int(module));
}
void open_module(ui::Module module)
{
    universal_open_page(module_page(module));
}
void open_preferences(int category)
{
    shell().pref_category = category;
    shell().pref_search[0] = 0;
    universal_settings();
}
void new_window()
{
    std::array<wchar_t, 32768> module{};
    if (!GetModuleFileNameW(nullptr, module.data(), DWORD(module.size())))
        return;
    std::wstring command = L"\"" + std::wstring(module.data()) + L"\" gui";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}
fs::path layout_file(const App &a)
{
    return rsr::adopt_renamed_file(fs::path(a.settings_path).parent_path() / "retriever-layout.ini",
                                   fs::path(a.settings_path).parent_path() / /*kRenamed*/ "explorer-layout.ini");
}
bool shell_icon(const char *id, ui::Icon icon, const char *tooltip, int badge)
{
    const auto &m = ui::met();
    const bool clicked = ui::icon_button(id, icon, tooltip);
    if (badge > 0)
    {
        auto *draw = ImGui::GetWindowDrawList();
        const auto max = ImGui::GetItemRectMax(), min = ImGui::GetItemRectMin();
        const ImVec2 c{max.x - m.space_xs - 1, min.y + m.space_xs + 1};
        char text[8];
        std::snprintf(text, sizeof(text), "%d", std::min(badge, 99));
        ui::push_font_small();
        const auto size = ImGui::CalcTextSize(text);
        const float r = std::max(size.y * .42f, size.x * .5f + 2);
        draw->AddCircleFilled(c, r, ui::tok().accent);
        draw->AddText({c.x - size.x * .5f, c.y - size.y * .5f}, ui::tok().on_accent, text);
        ui::pop_font();
    }
    return clicked;
}
/* Top bar (ui3 3.1 and 3.4): logo, five one-level menus, search pill, jobs, bell, gear. */
/* Tutorial requests about the menu bar, the command search and the status bar. */
void shell_tutorial(App &a)
{
    auto &sh = shell();
    RSR_TUT_STATE("shell.palette.open", ui::palette::is_open());
    RSR_TUT_STATE("shell.status.shown", a.preferences.status_bar);
    RSR_TUT_STATE("shell.activity.shown", a.activity_open);
    if (const char *query = RSR_TUT_REQUEST("shell.palette.show"))
    {
        ui::tutorial::on_exit([] { ui::palette::close(); });
        ui::palette::open(query);
    }
    if (RSR_TUT_DO("shell.palette.hide"))
        ui::palette::close();
    if (RSR_TUT_DO("shell.notifications.show"))
        sh.open_center = true;
    if (RSR_TUT_DO("shell.jobs.show"))
        sh.open_jobs = true;
    const auto keep = [&] {
        ui::tutorial::on_exit([&a, status = a.preferences.status_bar, info = a.info_open, activity = a.activity_open] {
            a.preferences.status_bar = status;
            a.info_open = info;
            a.activity_open = activity;
        });
    };
    if (RSR_TUT_REQUEST("shell.view.keep"))
        keep();
    if (RSR_TUT_REQUEST("shell.status.show"))
    {
        keep();
        a.preferences.status_bar = true;
    }
    if (RSR_TUT_REQUEST("shell.activity.show"))
    {
        keep();
        a.activity_open = true;
    }
}
void menu(App &a)
{
    auto &sh = shell();
    const auto &m = ui::met();
    const auto &t = ui::tok();
    shell_app = &a;
    const bool compact = universal_compact_studio();
    if (!compact)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {m.space_s, m.space_s * .85f});
        if (!ImGui::BeginMainMenuBar())
        {
            ImGui::PopStyleVar();
            return;
        }
        {
            const float h = ImGui::GetFrameHeight() - m.space_s;
            auto p = ImGui::GetCursorScreenPos();
            p.y += (ImGui::GetFrameHeight() - h) * .5f;
            auto *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(p, {p.x + h, p.y + h}, IM_COL32(24, 26, 31, 255), m.radius_s);
            ui::push_font_semibold();
            const ImVec2 sR = ImGui::CalcTextSize("R"), se = ImGui::CalcTextSize("e");
            const float x0 = p.x + (h - sR.x - se.x) * .5f;
            const float y0 = p.y + (h - sR.y) * .5f;
            draw->AddText({x0, y0}, IM_COL32(255, 255, 255, 255), "R");
            draw->AddText({x0 + sR.x, y0}, IM_COL32(255, 122, 26, 255), "e");
            ui::pop_font();
            ImGui::Dummy({h + m.space_xs, h});
        }
        const bool canSave = !a.busy && patch_save_state(a).changes;
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Open packages...", rsr::keys::label("research.open").c_str(), false, !a.busy))
                load(a, pick_files(a.window));
            if (const auto how = package_save_items(canSave, rsr::keys::label("research.save").c_str()))
                save(a, *how);
            ImGui::Separator();
            if (ImGui::MenuItem("Unload selected packages", nullptr, false, !a.busy && !a.selected.empty()))
                unload(a, false);
            if (ImGui::MenuItem("Unload all packages", nullptr, false, !a.busy && !a.data->packages.empty()))
                unload(a, true);
            if (ImGui::MenuItem("Find missing packages..."))
                a.locator_open = true;
            ImGui::Separator();
            if (ImGui::MenuItem("Exit"))
                PostMessageW(a.window, WM_CLOSE, 0, 0);
            ImGui::EndMenu();
        }
        RSR_TUT_CONTROL("shell.menu.file");
        if (ImGui::BeginMenu("Edit"))
        {
            if (ImGui::MenuItem("Find text", rsr::keys::label("research.find").c_str()))
                a.show_find = !a.show_find;
            if (ImGui::MenuItem("Search all VScripts...", rsr::keys::label("research.search_scripts").c_str()))
                a.script_search.open();
            if (ImGui::MenuItem("Command palette", "F3", false, ui::palette_opener != nullptr))
                ui::open_palette();
            ImGui::Separator();
            if (ImGui::MenuItem("Settings"))
                open_preferences(0);
            ImGui::EndMenu();
        }
        RSR_TUT_CONTROL("shell.menu.edit");
        if (ImGui::BeginMenu("View"))
        {
            if (ImGui::MenuItem("Module ribbon", nullptr, !universal_modules_collapsed()))
                universal_toggle_modules();
            ImGui::MenuItem("Asset info", nullptr, &a.info_open);
            ImGui::MenuItem("Activity", nullptr, &a.activity_open);
            ImGui::MenuItem("Status bar", nullptr, &a.preferences.status_bar);
            if (ImGui::MenuItem("Reset layout"))
                a.layout_reset = true;
            ImGui::Separator();
            ImGui::TextDisabled("Frame rate");
            PreviewFrameRate::DrawSettings();
            ImGui::Separator();
            ImGui::TextDisabled("Theme");
            if (ImGui::RadioButton("Dark", a.preferences.theme == Theme::dark))
            {
                a.preferences.theme = Theme::dark;
                theme(a);
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("Light", a.preferences.theme == Theme::light))
            {
                a.preferences.theme = Theme::light;
                theme(a);
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("Custom", a.preferences.theme == Theme::custom))
            {
                a.preferences.theme = Theme::custom;
                theme(a);
            }
            if (ImGui::MenuItem("Theme and appearance..."))
                open_preferences(1);
            ImGui::EndMenu();
        }
        RSR_TUT_CONTROL("shell.menu.view");
        if (ImGui::BeginMenu("Window"))
        {
            const char *group = nullptr;
            for (int i = 0; i < ui::kModuleCount; ++i)
            {
                const auto module = ui::Module(i);
                if (module == ui::Module::Settings || !ui::module_listed(module))
                    continue;
                const auto &info = ui::module_info(module);
                if (group && std::strcmp(group, info.group) != 0)
                    ImGui::Separator();
                group = info.group;
                if (ImGui::MenuItem(info.name))
                    open_module(module);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("New window"))
                new_window();
            if (ImGui::MenuItem("Save layout"))
            {
                const auto path = layout_file(a);
                ImGui::SaveIniSettingsToDisk(path_text(path, false).c_str());
                a.message("Layout saved to " + path_text(path));
            }
            if (ImGui::MenuItem("Load layout"))
            {
                const auto path = layout_file(a);
                std::error_code ec;
                if (fs::exists(path, ec))
                    ImGui::LoadIniSettingsFromDisk(path_text(path, false).c_str());
                else
                    ui::notify(ui::NotifyKind::Warn, "No saved layout", "Use Window, Save layout first.");
            }
            ImGui::EndMenu();
        }
        RSR_TUT_CONTROL("shell.menu.window");
        if (ImGui::BeginMenu("Help"))
        {
            if (ImGui::MenuItem("Shortcuts"))
                open_preferences(2);
            if (ImGui::MenuItem("Controls"))
                open_preferences(5);
            if (ImGui::MenuItem("RePackage guide"))
                open_module(ui::Module::RePackage);
            ImGui::Separator();
            ui::tutorial::menu_items(universal_current_module());
            ImGui::Separator();
            if (ImGui::MenuItem("About and credits"))
                sh.about = true;
            ImGui::EndMenu();
        }
        RSR_TUT_CONTROL("shell.menu.help");
        if (ImGui::BeginMenu("Tutorials"))
        {
            ui::tutorial::menu_items(universal_current_module());
            ImGui::EndMenu();
        }
        RSR_TUT_TARGET("shell.menu.tutorials");
        // Keep the restore control in the menu bar even when no module row is drawn.
        const bool collapsed = universal_modules_collapsed();
        if (shell_icon("module-visibility", collapsed ? ui::Icon::ChevronDown : ui::Icon::ChevronUp,
                       collapsed ? "Expand module ribbon" : "Collapse module ribbon", 0))
            universal_toggle_modules();
        if (collapsed)
        {
            ImGui::SameLine(0, m.space_xs);
            if (shell_icon("module-picker", ui::Icon::Grid, "All modules", 0))
                universal_show_module_grid();
        }
        /* right side: search pill, jobs, bell, gear */
        const float pill = 220 * m.scale, icons = 3 * (m.icon_button + m.space_xs);
        const float log = a.preferences.status_bar ? 0 : m.icon_button + m.space_xs; // else it is in the status bar
        // The game that is built for is always shown; the search gives way first.
        const float game = universal_game_choice_width() + m.space_m;
        const float x = ImGui::GetWindowWidth() - pill - icons - log - m.space_l;
        const bool room = x - game > ImGui::GetCursorPosX() + m.space_l;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                      room ? x - game : ImGui::GetWindowWidth() - log - m.space_s - game));
        if (universal_game_choice())
            open_preferences(3);
        if (room)
        {
            ImGui::SetCursorPosX(x);
            const float h = ImGui::GetFrameHeight() - m.space_xs * 1.5f;
            auto p = ImGui::GetCursorScreenPos();
            p.y += (ImGui::GetFrameHeight() - h) * .5f;
            ImGui::PushID("search-pill");
            const bool hit = ImGui::InvisibleButton("##pill", {pill, ImGui::GetFrameHeight()});
            RSR_TUT_CONTROL("shell.search");
            if (capture_action(a, L"palette") && !a.busy && a.stable_frames == 3 && !ui::palette::is_open())
                ui::open_palette();
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            auto *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(p, {p.x + pill, p.y + h}, hovered ? t.hover : t.raised, m.radius_m);
            ui::draw_icon(draw, ui::Icon::Search, {p.x + h * .5f + 2, p.y + h * .5f}, h * .55f, t.dim);
            draw->AddText({p.x + h + 2, p.y + (h - ImGui::GetFontSize()) * .5f}, t.faint, "Search");
            ui::push_font_small();
            const auto ks = ImGui::CalcTextSize("F3");
            draw->AddRectFilled({p.x + pill - ks.x - m.space_m, p.y + 3}, {p.x + pill - m.space_xs, p.y + h - 3},
                                t.panel, m.radius_s);
            draw->AddText({p.x + pill - ks.x - m.space_s, p.y + (h - ks.y) * .5f}, t.dim, "F3");
            ui::pop_font();
            if (hit && !ui::open_palette())
                ui::notify(ui::NotifyKind::Info, "The search is still starting", "Try again in a moment.");
            if (hovered)
                ImGui::SetTooltip("Search commands, modules, settings and assets");
            ImGui::SameLine(0, m.space_s);
            if (shell_icon("jobs", ui::Icon::Jobs, a.busy ? "Working" : "Jobs", a.busy ? 1 : 0))
                ImGui::OpenPopup("Jobs");
            ImGui::SameLine(0, m.space_xs);
            if (shell_icon("bell", ui::Icon::Bell, "Notifications", ui::notice_ring().unread))
                ImGui::OpenPopup("Notifications");
            ImGui::SameLine(0, m.space_xs);
            if (shell_icon("gear", ui::Icon::Gear, "Settings", 0))
                open_preferences(sh.pref_category);
        }
        if (log)
        {
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() - log - m.space_s);
            universal_job_log_button();
        }
    }
    shell_tutorial(a);
    // Keep palette-triggered popups available even without the shared menu bar.
    if (sh.open_center)
    {
        sh.open_center = false;
        ImGui::OpenPopup("Notifications");
    }
    if (sh.open_jobs)
    {
        sh.open_jobs = false;
        ImGui::OpenPopup("Jobs");
    }
    notification_center();
    ImGui::SetNextWindowSize({320 * m.scale, 0});
    if (ImGui::BeginPopup("Jobs"))
    {
        ui::push_font_title();
        ImGui::TextUnformatted("JOBS");
        ui::pop_font();
        if (a.busy)
        {
            ui::push_font_semibold();
            ImGui::TextUnformatted(a.loading_packages ? "Opening packages" : "Working");
            ui::pop_font();
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("%s", a.status.c_str());
            ImGui::PopTextWrapPos();
            if (a.loading_packages)
                ui::progress_bar(std::min(1.f, float(a.load_percent.load()) / 10000.f));
        }
        const auto index = installed_asset_index_status();
        if (index.reading && index.read)
        {
            ui::push_font_semibold();
            ImGui::TextUnformatted("Reading game files");
            ui::pop_font();
            ImGui::TextDisabled("%zu of %zu packages", index.done, index.total);
            ui::progress_bar(index.total ? float(index.done) / float(index.total) : 0.f);
        }
        else if (!a.busy)
            ImGui::TextDisabled("No running jobs.");
        if (ui::link_button("Open Activity", ui::Icon::Log))
        {
            open_activity_action(nullptr);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!compact)
    {
        ImGui::EndMainMenuBar();
        ImGui::PopStyleVar();
    }
    if (sh.about)
    {
        ImGui::OpenPopup("About");
        sh.about = false;
    }
    ImGui::SetNextWindowSize({420 * m.scale, 0});
    if (ImGui::BeginPopup("About"))
    {
        ui::push_font_display();
        ImGui::TextUnformatted("ReSource Universal Tool");
        ui::pop_font();
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Browse, port, pack and edit assets for ReSource");
        ImGui::Spacing();
        ImGui::TextUnformatted("Credits");
        ImGui::TextDisabled(
            "Dear ImGui (MIT), RapidJSON (MIT), Zstandard (BSD). Oodle and Miles decoders are loaded from your own "
            "game install.");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
}
/* What the status bar says, in the window it is drawn in: hints for the hovered area, the active job, quiet chips. */
void status_line(App &a)
{
    auto &sh = shell();
    const auto &m = ui::met();
    const auto &t = ui::tok();
    if (universal_tools_active() && universal_job_status(ImGui::GetWindowHeight()))
        return; // It has a click and a tip of its own.
    if (universal_atlas_status(ImGui::GetWindowHeight()) || universal_camo_status(ImGui::GetWindowHeight()))
    {
        if (ImGui::IsWindowHovered())
        {
            ImGui::SetTooltip(
                "%s\n%zu packages, %zu assets, %zu selected\nClick for jobs. F3 Search, Ctrl+O Open, Del Remove",
                a.status.c_str(), a.data->packages.size(), a.data->rows.size(), a.selected.size());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                sh.open_jobs = true;
        }
    }
    else
    {
        auto *draw = ImGui::GetWindowDrawList();
        const auto wp = ImGui::GetWindowPos();
        ui::push_font_small();
        ImGui::SetCursorPosY((ImGui::GetWindowHeight() - ImGui::GetFrameHeight()) * .5f);
        ImGui::AlignTextToFramePadding();
        if (universal_project_status(sh.open_jobs))
        {
            ui::pop_font();
            return;
        }
        const ImGuiWindow *leaf = GImGui->HoveredWindow;
        const char *area = leaf ? leaf->Name : "";
        auto gap = [&] {
            ImGui::SameLine(0, m.space_l);
        };
        // Rebindable actions show their current binding; unbound actions show no hint.
        auto bound_hint = [](const char *id, const char *action) {
            const auto key = rsr::keys::label(id);
            if (!key.empty())
                ui::status_hint(key.c_str(), action);
            return !key.empty();
        };
        if (!universal_engineer_status() && !universal_reaudition_status())
        {
            if (universal_packing_active())
            {
                ui::status_hint("Drag", "Add files");
                gap();
                ui::status_hint("Ctrl+B", "Build RPAK");
                gap();
                ui::status_hint("Ctrl+S", "Save list");
                gap();
                ui::status_hint("Del", "Remove");
                gap();
                ui::status_hint("Tab", "Switch Properties and Advanced");
            }
            else if (universal_tools_active())
            {
                ui::status_hint("F3", "Search");
                gap();
                bound_hint("research.open", "Open");
            }
            else if (a.scene_ready && !std::strstr(area, "Asset explorer"))
            {
                const bool roam = scene_view_status(a.scene).camera == SceneCameraMode::free_roam;
                if (!roam)
                {
                    ui::status_hint("LMB", "Orbit");
                    gap();
                }
                if (roam)
                {
                    ui::status_hint(free_roam_look_button() ? "RMB" : "LMB", "Free roam");
                    gap();
                }
                else
                {
                    ui::status_hint("View", "Free roam");
                    gap();
                }
                ui::status_hint("WASD", "Move");
                gap();
                bound_hint("research.export", "Export");
                if (a.blender.visible())
                {
                    gap();
                    ui::status_hint("Ctrl+Enter", "Send to Blender");
                }
            }
            else if (std::strstr(area, "Asset explorer"))
            {
                ui::status_hint("Click", "Select");
                gap();
                ui::status_hint("Ctrl", "Add");
                gap();
                ui::status_hint("Shift", "Range");
                gap();
                ui::status_hint("Dbl", "Export");
            }
            else
            {
                ui::status_hint("F3", "Search");
                gap();
                if (bound_hint("research.open", "Open"))
                    gap();
                bound_hint("research.export", "Export");
            }
            if (universal_packing_active() && !a.busy)
            {
                const auto *label = universal_packing_footer();
                const float x = ImGui::GetWindowWidth() - ImGui::CalcTextSize(label).x - m.space_l;
                if (x > ImGui::GetItemRectMax().x - wp.x + m.space_l)
                {
                    ImGui::SameLine(x);
                    ImGui::TextDisabled("%s", label);
                }
            }
            else
            {
                /* right: selection, packages, assets (cached text, rebuilt on change) */
                const std::size_t packages = a.data->packages.size(), assets = a.data->rows.size(),
                                  selected = a.selected.size();
                if (packages != sh.chip_packages || assets != sh.chip_assets)
                {
                    sh.chip_packages = packages;
                    sh.chip_assets = assets;
                    std::snprintf(sh.chips[0], sizeof(sh.chips[0]), "%zu package%s", packages,
                                  packages == 1 ? "" : "s");
                    std::snprintf(sh.chips[1], sizeof(sh.chips[1]), "%zu asset%s", assets, assets == 1 ? "" : "s");
                }
                if (selected != sh.chip_selected)
                {
                    sh.chip_selected = selected;
                    std::snprintf(sh.chip_sel, sizeof(sh.chip_sel), "%zu selected", selected);
                }
                float w = ImGui::CalcTextSize(sh.chips[0]).x + ImGui::CalcTextSize(sh.chips[1]).x + m.space_l * 2;
                if (selected)
                    w += ImGui::CalcTextSize(sh.chip_sel).x + m.space_l;
                /* centre: the running job, or the last status line dimmed; it ends before the counts at the right */
                const float centre = ImGui::GetWindowWidth() * .36f;
                if (ImGui::GetItemRectMax().x - wp.x + m.space_l < centre)
                    ImGui::SameLine(centre);
                else
                    gap();
                {
                    const float width = std::clamp(ImGui::GetWindowWidth() - w - m.space_l - ImGui::GetCursorPosX(), 1.f,
                                                   ImGui::GetWindowWidth() * .32f);
                    const auto start = ImGui::GetCursorScreenPos();
                    ImGui::PushID("job");
                    ImGui::InvisibleButton("##job", {width, std::max(ImGui::GetFrameHeight(), 1.f)});
                    RSR_TUT_CONTROL("shell.status.job");
                    const bool hover = ImGui::IsItemHovered();
                    if (ImGui::IsItemClicked())
                        sh.open_jobs = true;
                    ImGui::PopID();
                    const float fh = ImGui::GetFontSize();
                    const float y = start.y + (ImGui::GetFrameHeight() - fh) * .5f;
                    // Pixel offsets follow the UI scale like the rest of the status bar.
                    const float s = m.scale, bar = 80 * s;
                    float x = start.x;
                    const auto index = installed_asset_index_status();
                    const bool indexing = !a.busy && index.reading && index.read;
                    const std::string line = indexing ? "Reading game files: " + std::to_string(index.done) + " of " +
                                                            std::to_string(index.total)
                                             : !a.busy && !index.failure.empty() ? index.failure
                                                                                 : a.status;
                    if (a.busy || indexing)
                    {
                        ui::draw_icon(draw, ui::Icon::Refresh, {x + 6 * s, y + fh * .5f}, fh * .8f, t.accent);
                        x += 18 * s;
                    }
                    const float clip = width - (a.busy ? bar + 12 * s : 0.f);
                    ui::text_fit(draw, {x, y}, start.x + clip, a.busy || indexing ? t.text : t.faint, line.c_str());
                    if (a.busy && a.loading_packages)
                    {
                        const float f = std::min(1.f, float(a.load_percent.load()) / 10000.f);
                        const ImVec2 b0{start.x + width - bar - 4 * s,
                                        start.y + ImGui::GetFrameHeight() * .5f - 1.5f * s};
                        draw->AddRectFilled(b0, {b0.x + bar, b0.y + 3 * s}, t.raised, 2 * s);
                        draw->AddRectFilled(b0, {b0.x + bar * f, b0.y + 3 * s}, t.accent, 2 * s);
                    }
                    if (hover && !line.empty())
                        ImGui::SetTooltip("%s", line.c_str());
                }
                ImGui::SameLine(0, m.space_l);
                ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - w));
                ImGui::AlignTextToFramePadding();
                ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
                if (selected)
                {
                    ImGui::TextUnformatted(sh.chip_sel);
                    ImGui::SameLine(0, m.space_l);
                }
                ImGui::TextUnformatted(sh.chips[0]);
                ImGui::SameLine(0, m.space_l);
                ImGui::TextUnformatted(sh.chips[1]);
                ImGui::PopStyleColor();
            }
        }
        ui::pop_font();
    }
}
/* Status bar (26 px): the status line, and at its right end the button of the job log. */
void status_bar(App &a)
{
    if (!a.preferences.status_bar || universal_compact_studio())
        return;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *vp = ImGui::GetMainViewport();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, 0});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, t.bg);
    const bool open = ImGui::BeginViewportSideBar("##status", vp, ImGuiDir_Down, std::round(26 * m.scale),
                                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                                                      ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (open)
    {
        const auto p = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        const float button = m.icon_button + m.space_s;
        ImGui::GetWindowDrawList()->AddLine(p, {p.x + size.x, p.y}, t.line);
        ImGui::SetCursorPos({0, 0});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, 0});
        ImGui::BeginChild("line", {size.x - button, size.y}, ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        status_line(a);
        ImGui::EndChild();
        ImGui::SetCursorPos({size.x - button + m.space_xs, (size.y - m.icon_button) * .5f});
        universal_job_log_button();
    }
    ImGui::End();
}
/* ---- Settings (ui3 3.6): search above the category list, filters across every category ---- */
bool contains_text(const char *hay, const char *needle)
{
    if (!needle[0])
        return true;
    for (; *hay; ++hay)
    {
        std::size_t i = 0;
        while (needle[i] && hay[i] && std::tolower((unsigned char)hay[i]) == std::tolower((unsigned char)needle[i]))
            ++i;
        if (!needle[i])
            return true;
    }
    return false;
}
void path_chip(int state)
{
    if (state == PathFound)
        ui::chip("Found", ui::Tone::Ok);
    else if (state == PathMissing)
        ui::chip("Missing", ui::Tone::Err);
    else
        ui::chip("Optional", ui::Tone::Dim);
}
int path_state(const std::string &value, bool optional)
{
    if (value.empty())
        return optional ? PathOptional : PathMissing;
    std::error_code ec;
    if (fs::exists(path_utf8(value), ec))
        return PathFound;
    if (value.find_first_of("/\\") == std::string::npos)
    {
        const auto name = wide(value);
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, name.c_str(), L".exe", MAX_PATH, found, nullptr))
            return PathFound;
    }
    return optional ? PathOptional : PathMissing;
}
void pref_section(const char *title);
/* The folders the files of each source game are read from. The first folder that has a file counts. */
void source_games_section()
{
    const auto &m = ui::met();
    pref_section("Source games");
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("RUT ports assets from your own files of these games. A folder can be the installed game, its packed files or its "
                        "unpacked files. Your folders come before the installed game, in this order. Files are only read.");
    ImGui::PopTextWrapPos();
    if (!source_games::error().empty())
        ImGui::TextWrapped("%s", source_games::error().c_str());
    else if (!source_games::read() && source_games::list().empty())
        ImGui::TextDisabled("Looking at the folders...");
    for (const auto &game : source_games::list())
    {
        ImGui::PushID(game.id.c_str());
        const bool checking = source_games::checking(game.id);
        bool first = true;
        for (const auto &folder : game.folders)
        {
            ImGui::PushID(folder.path.c_str());
            const auto kinds = folder.problem.empty() ? source_games::kinds(folder) : std::string("Not used");
            const float chip = std::max(92 * m.scale, ImGui::CalcTextSize(kinds.c_str()).x + m.space_m * 2);
            ui::prop_label(first ? game.label.c_str() : "");
            ImGui::SetNextItemWidth(-chip - m.icon_button * 2 - m.space_s * 3);
            auto path = folder.path;
            ImGui::InputText("##v", &path, ImGuiInputTextFlags_ReadOnly);
            if (first)
                RSR_TUT_TARGET_N("settings.path.", game.label);
            ui::item_tooltip(folder.chosen ? "Chosen by you" : "Found by RUT");
            ImGui::SameLine(0, m.space_xs);
            ImGui::BeginDisabled(!folder.chosen || first || !source_games::read());
            if (ui::icon_button("up", ui::Icon::ChevronUp, "Use this folder before the one above"))
                source_games::raise(game.id, folder.path);
            ImGui::EndDisabled();
            ImGui::SameLine(0, m.space_xs);
            ImGui::BeginDisabled(!folder.chosen || !source_games::read());
            if (ui::icon_button("remove", ui::Icon::Close, "Stop using this folder. Its files stay."))
                source_games::remove(game.id, folder.path);
            ImGui::EndDisabled();
            ImGui::SameLine(0, m.space_s);
            ui::chip(kinds.c_str(), folder.problem.empty() ? ui::Tone::Ok : ui::Tone::Err, false, folder.problem.empty() ? nullptr : folder.problem.c_str());
            ImGui::PopID();
            first = false;
        }
        ui::prop_label(first ? game.label.c_str() : "");
        if (checking)
        {
            ImGui::TextDisabled("Checking the folder...");
            ImGui::SameLine(0, m.space_m);
            if (ui::link_button("Cancel"))
                source_games::cancel();
        }
        else if (ui::link_button("Add folder", ui::Icon::Folder))
            source_games::choose(game.id);
        if (first)
            RSR_TUT_TARGET_N("settings.path.", game.label);
        if (const auto &problem = source_games::problem(game.id); !problem.empty())
            ImGui::TextWrapped("%s", problem.c_str());
        else if (!source_games::used(&game))
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Not found. %s", game.expected.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::PopID();
    }
}
void pref_section(const char *title)
{
    ImGui::Dummy({0, ui::met().space_xs});
    ui::push_font_semibold();
    ImGui::TextUnformatted(title);
    ui::pop_font();
}
void path_display_row(const char *id, const char *label, std::string text, ui::Icon action, const char *tooltip,
                      int state, bool &clicked)
{
    const auto &m = ui::met();
    const float chipw = 92 * m.scale;
    ImGui::PushID(id);
    ui::prop_label(label);
    ImGui::SetNextItemWidth(-chipw - m.icon_button - m.space_s * 2);
    ImGui::BeginDisabled();
    ImGui::InputText("##v", &text, ImGuiInputTextFlags_ReadOnly);
    ImGui::EndDisabled();
    RSR_TUT_TARGET_N("settings.path.", label);
    ImGui::SameLine(0, m.space_xs);
    clicked = ui::icon_button("act", action, tooltip);
    ImGui::SameLine(0, m.space_s);
    path_chip(state);
    ImGui::PopID();
}
bool setting_control(App &a, const char *key, const char *label)
{
    const auto &s = setting(key);
    label = label ? label : s.label;
    if (const auto *tick = std::get_if<bool Preferences::*>(&s.field))
        return ImGui::Checkbox(label, &(a.preferences.*(*tick)));
    return ImGui::Combo(label, &(a.preferences.*std::get<int Preferences::*>(s.field)), s.choices);
}
void pref_category_body(App &a, int category)
{
    const auto &m = ui::met();
    auto &sh = shell();
    switch (category)
    {
    case 0:
        setting_control(a, "full_paths");
        RSR_TUT_BOOL("settings.interface.paths", &a.research_paths);
        {
            bool copies = setting_control(a, "rui_package_copies");
            copies |= RSR_TUT_BOOL("settings.interface.rui_copies", &a.show_rui_package_copies);
            if (copies)
                filter(a);
        }
        setting_control(a, "status_bar");
        RSR_TUT_BOOL("settings.interface.status_bar", &a.preferences.status_bar);
        setting_control(a, "details_table");
        RSR_TUT_BOOL("settings.interface.table", &a.research_table);
        if (ui::secondary_button("Reset panel layout", ui::Icon::Refresh))
            a.layout_reset = true;
        if (ui::section_header("Tutorials", -1, true))
            ui::tutorial::draw_settings();
        break;
    case 1: {
        static const char *const themes[]{"Dark", "Light", "Custom"};
        int value = a.preferences.theme == Theme::light ? 1 : a.preferences.theme == Theme::custom ? 2 : 0;
        ui::prop_label("ReSearch theme");
        if (ui::segmented("theme", &value, themes, 3))
        {
            a.preferences.theme = value == 1 ? Theme::light : value == 2 ? Theme::custom : Theme::dark;
            theme(a);
        }
        if (ui::section_header("Custom palette", -1, a.preferences.theme == Theme::custom))
            custom_palette_contents(a);
        if (ui::section_header("More colors", -1, true))
            draw_appearance_settings();
        break;
    }
    case 2:
        rsr::keys::draw_settings();
        break;
    case 3: {
        const auto *host = preference_paths_host();
        // RUT finds the game and Python itself and ships its other tools (slot = index in path_state).
        constexpr int python_slot = 1, blender_slot = 2, oodle_slot = 3, miles_slot = 4;
        static_assert(miles_slot < int(std::tuple_size<decltype(sh.path_state)>::value));
        if (ImGui::GetTime() >= sh.path_check)
        {
            sh.path_check = ImGui::GetTime() + 1.0;
            if (host)
            {
                sh.path_state[python_slot] =
                    path_state(host->python->empty() ? *host->python_found : *host->python, false);
            }
            sh.path_state[blender_slot] = path_state(a.blender.executable(), true);
            sh.path_state[oodle_slot] = path_state(path_text(wrap_oodle_library(), false), true);
            sh.path_state[miles_slot] = path_state(path_text(audio_codec_path(), false), true);
        }
        const float chipw = 92 * m.scale;
        auto row = [&](const char *label, std::string *value, bool folder, int state, const char *tip,
                       const char *hint = "") {
            ImGui::PushID(label);
            ui::prop_label(label);
            ImGui::SetNextItemWidth(-chipw - m.icon_button - m.space_s * 2);
            ImGui::InputTextWithHint("##v", hint, value);
            RSR_TUT_TARGET_N("settings.path.", label);
            if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip);
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                host->save();
                sh.path_check = 0;
            }
            ImGui::SameLine(0, m.space_xs);
            if (ui::icon_button("browse", ui::Icon::Folder, "Browse"))
            {
                auto picked = host->pick(folder);
                if (!picked.empty())
                {
                    *value = picked;
                    host->save();
                    sh.path_check = 0;
                }
            }
            ImGui::SameLine(0, m.space_s);
            path_chip(state);
            ImGui::PopID();
        };
        if (host)
        {
            pref_section("Game");
            universal_game_settings([&] { return host->pick(true); });
            source_games_section();
            pref_section("Mods and plugins");
            if (ImGui::Checkbox("Keep a backup of each install", host->backups))
                host->save();
            RSR_TUT_TARGET("settings.backups");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("Each change made with ReDeploy can then be undone with Roll back. Backups are compressed.\n"
                                  "When off, the old files are deleted once the change has worked. Files that RUT did not "
                                  "make are always kept.");
            pref_section("External programs");
            row("Python", host->python, false, sh.path_state[python_slot],
                "Leave empty to let RUT choose. It uses the Python it ships with, or one installed on this PC.",
                host->python_found->c_str());
        }
        else
        {
            pref_section("External programs");
            ImGui::TextDisabled("Open Settings from the gear to change these paths.");
        }
        bool clicked = false;
        path_display_row("blender", "Blender",
                         a.blender.executable().empty() ? std::string("Set in the Blender panel")
                                                        : a.blender.executable(),
                         ui::Icon::Link, "Blender connection and transfer settings", sh.path_state[blender_slot],
                         clicked);
        if (clicked)
            open_blender_panel(a);
        pref_section("Decoders");
        path_display_row("oodle", "Oodle library",
                         wrap_oodle_library().empty() ? std::string("Looked for in the game folder when a file needs it")
                                                      : path_text(wrap_oodle_library()), ui::Icon::Folder,
                         "Choose the Oodle decoder library", sh.path_state[oodle_slot], clicked);
        if (clicked)
        {
            choose_oodle(a);
            sh.path_check = 0;
        }
        {
            const auto path = audio_codec_path();
            path_display_row("miles", "Miles decoder",
                             path.empty() ? std::string("Detected when opening a game bank") : path_text(path),
                             ui::Icon::Folder, "Choose the audio decoder library", sh.path_state[miles_slot],
                             clicked);
            if (clicked)
            {
                choose_codec(a);
                sh.path_check = 0;
            }
        }
        ImGui::TextDisabled("Both are part of the game and are found by RUT. Set them only if a file does not open.");
        ImGui::Dummy({0, m.space_s});
        if (ui::secondary_button("Find missing packages", ui::Icon::Search))
            a.locator_open = true;
        ImGui::SameLine(0, m.space_m);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Settings save automatically");
        break;
    }
    case 4:
        export_scope_controls(a);
        setting_control(a, "export_raw");
        RSR_TUT_BOOL("settings.export.raw", &a.raw);
        hint("Files are written exactly as the package stores them, without converting them.");
        pref_section("Textures");
        ui::prop_label("Format");
        ImGui::SetNextItemWidth(-1);
        setting_control(a, "texture_format", "##texfmt");
        RSR_TUT_INT("settings.export.texture_format", &a.texture_export_format);
        setting_control(a, "export_all_mips");
        RSR_TUT_BOOL("settings.export.mips", &a.texture_export_all_mips);
        pref_section("Models and rigs");
        ui::prop_label("Format");
        ImGui::SetNextItemWidth(-1);
        setting_control(a, "model_format", "##mdlfmt");
        RSR_TUT_INT("settings.export.model_format", &a.model_export_format);
        ImGui::TextDisabled("A model is exported with the LOD and skin you chose in its preview.");
        break;
    case 5: {
        PreviewFrameRate::DrawSettings();
        free_roam_binding_control(a);
        auto c = color(a.preferences.scene_background);
        float rgb[] = {c.x, c.y, c.z};
        if (ImGui::ColorEdit3("3D background", rgb))
        {
            // Rounded and clamped like the custom palette so untouched channels keep their 8-bit value.
            const auto r = unsigned(std::clamp(rgb[0], 0.f, 1.f) * 255.f + .5f);
            const auto g = unsigned(std::clamp(rgb[1], 0.f, 1.f) * 255.f + .5f);
            const auto b = unsigned(std::clamp(rgb[2], 0.f, 1.f) * 255.f + .5f);
            a.preferences.scene_background = (r << 16) | (g << 8) | b;
            set_scene_background(a.scene, RGB(r, g, b));
            publish_scene_background(a.preferences.scene_background);
        }
        RSR_TUT_TARGET("settings.preview.background");
        ImGui::TextDisabled("The color behind models in every 3D preview.");
        break;
    }
    case 6:
        ImGui::TextDisabled("Send models to Blender and choose what goes along.");
        {
            int layout = int(a.blender.layout());
            ui::prop_label("Layout");
            if (ui::segmented("blender-layout", &layout, blender_layout_names, 3))
                a.blender.set_layout(BlenderLayout(layout));
        }
        if (ui::secondary_button("Blender connection and transfer settings", ui::Icon::Link))
            open_blender_panel(a);
        capture_click(a, L"blender");
        break;
    case 7:
        if (ui::secondary_button("File associations...", ui::Icon::File))
            choose_associations(a);
        ImGui::TextDisabled("Open RPAK, VPK and Miles bank files with this tool.");
        break;
    }
}
/* A tutorial may try any option on these pages. This puts every one of them back when it ends. */
void settings_tutorial(App &a)
{
    auto &sh = shell();
    if (RSR_TUT_REQUEST("settings.guard"))
        ui::tutorial::on_exit([&a, preferences = a.preferences, display = PreviewFrameRate::Settings(),
                               blender = a.blender.layout()] {
            const bool list = a.preferences.rui_package_copies != preferences.rui_package_copies ||
                              a.preferences.hide_silent_events != preferences.hide_silent_events;
            a.preferences = preferences;
            PreviewFrameRate::Settings() = display;
            ImGui::MarkIniSettingsDirty();
            if (a.blender.layout() != blender)
                a.blender.set_layout(blender);
            theme(a);
            const auto back = preferences.scene_background;
            set_scene_background(a.scene, RGB(back >> 16 & 255, back >> 8 & 255, back & 255));
            publish_scene_background(back);
            publish_free_roam_look_button(preferences.free_roam_button);
            if (list)
                filter(a);
            shell().save_at = 0;
            try
            {
                save_preferences(a.settings_path, a.preferences);
            }
            catch (const std::exception &e)
            {
                ui::notify(ui::NotifyKind::Err, "Settings not saved", e.what());
            }
        });
    if (const char *page = RSR_TUT_REQUEST("settings.page"))
    {
        ui::tutorial::on_exit([category = sh.pref_category, search = std::string(sh.pref_search)] {
            auto &shown = shell();
            shown.pref_category = category;
            std::snprintf(shown.pref_search, sizeof shown.pref_search, "%s", search.c_str());
        });
        for (int i = 0; i < int(std::size(kPrefCategories)); ++i)
            if (std::string_view(page) == kPrefCategories[i].name)
                sh.pref_category = i;
        sh.pref_search[0] = 0;
    }
}
void application_settings(App &a)
{
    auto &sh = shell();
    const auto &m = ui::met();
    const auto &t = ui::tok();
    shell_app = &a;
    settings_tutorial(a);
    if (capture_action(a, L"blender"))
        sh.pref_category = 6;
    if (!a.capture_path.empty() && a.frames < 4)
    {
        wchar_t category[8]{};
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PREFS", category, 8))
            sh.pref_category =
                std::clamp(int(wcstol(category, nullptr, 10)), 0, int(std::size(kPrefCategories)) - 1);
    }
    const auto panes = ui::pane_sides(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail(),
                                      {"settings.categories", 220 * m.scale, ui::pane_list_least()}, {},
                                      ui::pane_form_least(), m.space_xl);
    ImGui::BeginChild("prefs-categories", {panes.first, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ui::search_field("##prefs-search", sh.pref_search, int(sizeof(sh.pref_search)), "Search settings", nullptr, -1);
    ImGui::Dummy({0, m.space_xs});
    const bool searching = sh.pref_search[0] != 0;
    bool found = false;
    for (int i = 0; i < int(std::size(kPrefCategories)); ++i)
    {
        const auto &c = kPrefCategories[i];
        if (!contains_text(c.name, sh.pref_search) && !contains_text(c.keywords, sh.pref_search))
            continue;
        found = true;
        ImGui::PushID(i);
        const bool active = !searching && sh.pref_category == i;
        const auto p = ImGui::GetCursorScreenPos();
        const float h = m.row_h - 4;
        if (ImGui::InvisibleButton("##cat", {std::max(1.f, ImGui::GetContentRegionAvail().x), h}))
        {
            sh.pref_category = i;
            sh.pref_search[0] = 0;
        }
        RSR_TUT_CONTROL_N("settings.category.", c.name);
        auto *draw = ImGui::GetWindowDrawList();
        if (active || ImGui::IsItemHovered())
            draw->AddRectFilled(p, ImGui::GetItemRectMax(), active ? t.accent_soft : t.hover, m.radius_m);
        ui::draw_icon(draw, c.icon, {p.x + m.space_m + 7, p.y + h * .5f}, ImGui::GetFontSize() * .85f,
                      active ? t.accent : t.dim);
        draw->AddText({p.x + m.space_m * 2 + 14, p.y + (h - ImGui::GetFontSize()) * .5f}, active ? t.text : t.dim,
                      c.name);
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, m.space_xl);
    ImGui::BeginChild("prefs-body", {0, 0});
    RSR_TUT_TARGET_WINDOW("settings.body");
    if (!found)
    {
        ImGui::TextWrapped("No setting matches \"%s\". Try another word.", sh.pref_search);
        if (ui::secondary_button("Show all settings"))
            sh.pref_search[0] = 0;
        ImGui::Dummy({0, m.space_m});
    }
    for (int i = 0; i < int(std::size(kPrefCategories)); ++i)
    {
        const auto &c = kPrefCategories[i];
        if (searching ? !(contains_text(c.name, sh.pref_search) || contains_text(c.keywords, sh.pref_search))
                      : i != sh.pref_category)
            continue;
        ImGui::PushID(i);
        ui::push_font_display(); // page heading: ui_kit type scale, no window font scaling
        ImGui::TextUnformatted(c.name);
        ui::pop_font();
        ImGui::TextDisabled("%s", c.blurb);
        ImGui::Dummy({0, m.space_s});
        ImGui::PushItemWidth(-1);
        pref_category_body(a, i);
        ImGui::PopItemWidth();
        ImGui::Dummy({0, m.space_l});
        ImGui::PopID();
    }
    /* save on change: an edit in the page schedules one write shortly after. A list opened from the page is a window of
       its own, so the pointer may be over any window of RUT. */
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) &&
        (ImGui::IsMouseReleased(0) || ImGui::IsKeyReleased(ImGuiKey_Enter)))
        sh.save_at = ImGui::GetTime() + .4;
    if (sh.save_at > 0 && ImGui::GetTime() >= sh.save_at)
    {
        sh.save_at = 0;
        try
        {
            save_preferences_preserving_roam(a.settings_path, a.preferences);
        }
        catch (const std::exception &e)
        {
            ui::notify(ui::NotifyKind::Err, "Settings not saved", e.what());
        }
    }
    const bool saveNow = ui::link_button("Save now");
    RSR_TUT_TARGET("settings.save_now");
    if (saveNow)
    {
        // Same failure path as the deferred save: a write error must not escape the frame.
        try
        {
            save_preferences_preserving_roam(a.settings_path, a.preferences);
            sh.save_at = 0;
            a.message("Settings saved");
        }
        catch (const std::exception &e)
        {
            ui::notify(ui::NotifyKind::Err, "Settings not saved", e.what());
        }
    }
    capture_click(a, L"save-preferences");
    ImGui::EndChild();
}
// The map editor draws package progress inside its own layout, so it only needs the numbers.
void publish_editor_asset_load(App &a)
{
    auto &load = map_editor_host_load;
    load.loading = a.loading_packages;
    load.fraction = a.load_percent.load() / 10000.f;
    load.done = a.load_done.load();
    load.total = a.load_total.load();
    load.seconds = load.loading ? ImGui::GetTime() - a.load_started : 0;
    load.error = a.error;
    if (load.loading)
    {
        std::lock_guard lock(a.mutex);
        load.file = a.load_file;
        load.stage = a.load_stage;
    }
}
void loading_window(App &a)
{
    if (universal_map_editor_active() || a.background_load)
    {
        publish_editor_asset_load(a);
        return;
    }
    if (a.loading_packages)
        ImGui::OpenPopup("Loading packages##progress");
    auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(720.f, viewport->Size.x - 32), 0}, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24, 22});
    if (ImGui::BeginPopupModal("Loading packages##progress", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings))
    {
        if (!a.loading_packages)
        {
            ImGui::CloseCurrentPopup();
        }
        else
        {
            std::string file, stage;
            {
                std::lock_guard lock(a.mutex);
                file = a.load_file;
                stage = a.load_stage;
            }
            ui::push_font_display(); // ui_kit type scale, no window font scaling
            ImGui::TextUnformatted("Opening your packages");
            ui::pop_font();
            ImGui::Spacing();
            ImGui::TextWrapped("%s", file.c_str());
            ImGui::TextDisabled("%s", stage.c_str());
            ImGui::Spacing();
            const float percent = a.load_percent.load() / 100.f;
            char label[96];
            snprintf(label, sizeof(label), "%.0f%%", percent);
            ImGui::ProgressBar(percent / 100.f, {-1, 32}, label);
            ImGui::Text("%zu of %s open", a.load_done.load(), counted(a.load_total.load(), "package").c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("   %.0f seconds", ImGui::GetTime() - a.load_started);
            ImGui::Spacing();
            // The packages that were open before stay as they are.
            const bool stopping = a.work_stop.stop_requested();
            if (ui::secondary_button(stopping ? "Stopping" : "Cancel", ui::Icon::Stop, {0, 0}, !stopping))
                a.work_stop.request_stop();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
// Project handoffs use the existing readers and preview adoption path. A loose
// sequence is deliberately not opened without the owning model/rig context.
void project_preview(App &a, const std::vector<std::string> &files)
{
    if (files.empty())
        throw Error("Select a file in Project to preview it.");
    std::vector<fs::path> paths;
    for (const auto &file : files)
    {
        auto path = fs::absolute(path_utf8(file));
        if (!fs::is_regular_file(path))
            throw Error("This file is no longer there: " + file + ". Make it again, or remove it from the project.");
        paths.push_back(std::move(path));
    }
    const auto extension = lower(path_text(paths.front().extension()));
    if (extension == ".rpak" || extension == ".vpk" || extension == ".mbnk" || extension == ".wav")
    {
        for (const auto &path : paths)
        {
            const auto e = lower(path_text(path.extension()));
            if (e != ".rpak" && e != ".vpk" && e != ".mbnk" && e != ".wav")
                throw Error("Packages and sounds can be previewed together, other files 1 at a time.");
        }
        load(a, std::move(paths));
        return;
    }
    if (paths.size() != 1)
        throw Error("Choose 1 file to preview.");
    const auto path = paths.front();
    universal_preview();
    if (extension == ".rpreview")
    {
        auto descriptor = load_preview_descriptor(path);
        auto packages = descriptor.packages;
        a.pending_descriptor = std::move(descriptor);
        if (!packages.empty())
            load(a, std::move(packages));
        return;
    }
    if (extension != ".rmdl" && extension != ".rrig" && extension != ".dds" && extension != ".vtf")
        throw Error("This kind of file has no preview of its own. Preview the model or package it belongs to.");
    a.active = SIZE_MAX;
    a.selected.clear();
    work(a, "preview " + path_text(path.filename()), [path, extension](Result &result) {
        result.kind = Result::preview;
        result.view = std::make_shared<Preview>();
        if (extension == ".rmdl")
            result.view->model = load_loose_model(path);
        else if (extension == ".rrig")
            result.view->model = load_loose_rig(path);
        else
        {
            auto bytes = read_file(path); // no size cap: the decoders validate the texture headers
            if (extension == ".dds")
                result.view->texture = std::move(bytes);
            else
            {
                result.view->vtf = std::move(bytes);
                result.view->vtf_info = inspect_vtf_preview(result.view->vtf);
                result.view->texture = vtf_preview_dds(result.view->vtf, 0, 0, 0, 0);
            }
        }
    });
}
void ensure_research_scene(App &a)
{
    if (a.scene || GetTickCount64() < a.scene_retry)
        return;
    SceneCreateOptions options{};
    options.shared_device = a.device.Get();
    options.shared_context = a.context.Get();
    options.offscreen = true;
    a.scene = create_scene_view(a.window, 180, options);
    if (!a.scene)
    {
        a.scene_retry = GetTickCount64() + 500;
        a.scene_failure = scene_creation_error();
        return;
    }
    a.scene_failure.clear();
    set_scene_orientation_helpers(a.scene, true, true);
    const auto bg = a.preferences.scene_background; // stored as 0xRRGGBB, passed through exactly
    set_scene_background(a.scene, RGB((bg >> 16) & 255, (bg >> 8) & 255, bg & 255));
}
void frame(App &a)
{
    ensure_research_scene(a);
    collect(a);
    // The map workspace is an editor, not a package-browser tab. Keep its file
    // identity in the native title bar and update only when that title changes.
    static std::string previousTitle;
    static const std::string appTitle = "ReSource Universal Tool";
    const bool mapTitle = universal_map_editor_active();
    const std::string mapEditorTitle = mapTitle ? map_editor_window_title() : std::string{};
    const std::string &wantedTitle = mapTitle ? mapEditorTitle : appTitle; // no per-frame copy of the app title
    if (wantedTitle != previousTitle)
    {
        auto native = wide(wantedTitle);
        SetWindowTextW(a.window, native.c_str());
        previousTitle = wantedTitle;
    }
    if (a.rui_decompile_requested)
    {
        const auto requested = *a.rui_decompile_requested;
        a.rui_decompile_requested.reset();
        if (const auto current = selected_rui(a);
            current && current->package == requested.package && current->asset == requested.asset)
            decompile_selected_rui(a, requested);
    }
    if (!a.busy && a.blender_export_row)
    {
        const auto index = *a.blender_export_row;
        a.blender_export_row.reset();
        if (a.active == index && a.view->model)
            open_blender_panel(a);
        else
            a.message("The model could not be sent to Blender. The notes under the preview say why.");
    }
    universal_set_research_busy(a.busy, a.loading_packages, a.load_done.load(), a.load_total.load());
    if (!a.busy)
    {
        if (const auto move = universal_take_game_move())
            follow_game(a, move->first, move->second);
    }
    if (!a.busy)
    {
        // An empty request still replaces: a map without providers must not keep the previous map's packages.
        if (auto providers = universal_take_map_providers())
        {
            std::vector<fs::path> paths;
            for (const auto &path : *providers)
                paths.push_back(path_utf8(path));
            load(a, std::move(paths), true, universal_append_map_providers());
            rsr::load_trace("ui: load() returned");
        }
    }
    if (!a.busy)
    {
        auto files = universal_take_preview_files();
        if (!files.empty())
            project_preview(a, files);
    }
    if (a.pending_descriptor && !a.busy)
        restore_descriptor(a);
    universal_set_research_busy(a.busy, a.loading_packages, a.load_done.load(), a.load_total.load());
    if (auto nav = a.script_search.draw(a.data, a.data->packages); nav && !a.busy && nav->owner.get() == a.data.get())
    {
        std::size_t index = nav->asset;
        for (std::size_t p = 0; p < nav->package; ++p)
            index += a.data->packages[p].assets.size();
        a.selected.clear();
        a.selected.insert(index);
        a.pending_navigation = std::move(nav);
        select(a, index);
    }
    rsr::load_trace("ui: f1");
    if (universal_map_editor_active())
    {
        if (!a.busy)
            synchronize_map_authoring_catalog(a.data);
        universal_map_menu();
    }
    else
    {
        /* Other modules that preview game assets mount the same package set into the shared asset loader. */
        if (!a.busy && universal_game_assets_wanted())
            synchronize_map_authoring_catalog(a.data);
        menu(a);
    }
    rsr::load_trace("ui: f2");
    universal_navigation();
    rsr::load_trace("ui: f3");
    // Builder entry points (View menu, row menu, palette) reveal the inline creator in the Sequences tab.
    if (a.builder.open && !universal_tools_active())
    {
        a.builder.open = false;
        a.builder.reveal = a.builder.requested = true;
        show_info_tab(a, info_tab_sequences);
    }
    rsr::load_trace("ui: f4");
    loading_window(a);
    if (universal_tools_active())
        universal_game_folder_prompt();
    rsr::load_trace("ui: f5");
    auto *viewport = ImGui::GetMainViewport();
    if (!universal_map_editor_active())
        status_bar(a);
    auto workspace = static_cast<ImGuiViewportP *>(viewport)->GetBuildWorkRect();
    if (universal_tools_active())
    {
        ImGui::SetNextWindowPos(workspace.Min);
        ImGui::SetNextWindowSize({std::max(1.f, workspace.GetWidth()), std::max(1.f, workspace.GetHeight())});
        universal_draw([&a] { application_settings(a); }, a.device.Get());
    }
    else
    {
        ImVec2 page = workspace.GetSize();
        universal_job_log_below(workspace.Min, page);
        workspace.Max = {workspace.Min.x + page.x, workspace.Min.y + page.y};
        ImGui::SetNextWindowPos(workspace.Min);
        ImGui::SetNextWindowSize({std::max(1.f, workspace.GetWidth()), std::max(1.f, workspace.GetHeight())});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##workspace", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        auto id = ImGui::GetID(/*kRenamed*/ "workspace-dock-explorer-d"); // saved dock layouts hash this id
        if (!ImGui::DockBuilderGetNode(id) || a.layout_reset)
        {
            a.layout_reset = false;
            ImGui::DockBuilderRemoveNode(id);
            ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(id, ImGui::GetContentRegionAvail());
            ImGuiID left, center, right;
            ImGui::DockBuilderSplitNode(id, ImGuiDir_Left, .195f, &left, &center);
            ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, .269f, &right, &center);
            ImGui::DockBuilderDockWindow("Asset explorer", left);
            ImGui::DockBuilderDockWindow("Preview", center);
            ImGui::DockBuilderDockWindow("Universal tools", center);
            ImGui::DockBuilderDockWindow("Asset info", right);
            ImGui::DockBuilderDockWindow("Activity", right);
            ImGui::DockBuilderFinish(id);
        }
        ImGui::DockBuilderSetNodePos(id, workspace.Min);
        ImGui::DockSpace(id, {std::max(1.f, workspace.GetWidth()), std::max(1.f, workspace.GetHeight())},
                         ImGuiDockNodeFlags_AutoHideTabBar);
        ImGui::End();
        ImGui::PopStyleVar();
        ui::ModuleAccent accent(ui::Module::ReSearch);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::tok().panel);
        research_panel(a);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::tok().bg);
        sync_blender(a);
        preview_panel(a);
        ImGui::PopStyleColor();
        info_panel(a);
        ImGui::PopStyleColor();
        if (a.activity_open)
        {
            ImGui::Begin("Activity", &a.activity_open);
            if (ImGui::SmallButton("Clear"))
                a.log.clear();
            ImGui::SameLine();
            ImGui::TextDisabled(a.busy ? "Working..." : "Ready");
            ImGui::Separator();
            ImGui::BeginChild("##messages");
            ImGui::TextUnformatted(a.log.c_str());
            ImGui::EndChild();
            ImGui::End();
        }
    }
    locator_window(a);
    a.blender.draw_settings();
    if (auto notice = a.blender.update())
    {
        a.message(*notice);
        if (notice->find("saved") != std::string::npos)
            a.notify(*notice);
    }
    if (!a.error.empty())
    {
        shell_app = &a;
        const std::string first = a.error.substr(0, a.error.find('\n'));
        a.message("Error: " + a.error);
        // Work the user stopped is no failure.
        if (first.ends_with("cancelled"))
            ui::notify(ui::NotifyKind::Info, first.c_str());
        else
            ui::notify(ui::NotifyKind::Err,
                       a.failed_work.empty() ? "That did not work" : ("Could not " + a.failed_work).c_str(),
                       first.c_str(), "Details", open_activity_action);
        a.error.clear();
        a.failed_work.clear();
    }
    notification_toasts();
    // First-visit module tutorial card; one compare per frame while none is open.
    ui::tutorial::frame(universal_current_module());
    if (!a.busy && !universal_map_editor_active())
    {
        if (!universal_packing_active() && rsr::keys::pressed("research.open"))
            load(a, pick_files(a.window));
        // Every other module saves its own work with this key.
        if (universal_current_module() == int(ui::Module::ReSearch) && rsr::keys::pressed("research.save"))
            save(a, PackageSave::copy);
        if (rsr::keys::pressed("research.export"))
            export_selection(a);
        if (rsr::keys::pressed("research.search_scripts"))
            a.script_search.open();
        if (rsr::keys::pressed("research.find"))
            a.show_find = !a.show_find;
    }
    rsr::ui::palette::set_assets({a.data.get(), a.data ? a.data->rows.size() : 0, &a,
                                  [](void *u, std::size_t i) {
                                      auto &x = *static_cast<App *>(u);
                                      const auto r = x.data->rows[i];
                                      const auto &s = x.data->packages[r.package].assets[r.asset];
                                      return s.name.empty() ? hex64(s.guid) : s.name;
                                  },
                                  [](void *u, std::size_t i) {
                                      auto &x = *static_cast<App *>(u);
                                      const auto r = x.data->rows[i];
                                      return std::string(x.data->packages[r.package].assets[r.asset].type);
                                  },
                                  [](void *u, std::size_t i) {
                                      auto &x = *static_cast<App *>(u);
                                      universal_preview();
                                      x.selected = {i};
                                      x.scroll_to_asset = i;
                                      select(x, i);
                                  }});
    // upal: app-wide command palette (Space, F3) and asset quick-open; after all module UI so module keys win.
    rsr::ui::palette::frame();
}
} // igui
} // rsr
