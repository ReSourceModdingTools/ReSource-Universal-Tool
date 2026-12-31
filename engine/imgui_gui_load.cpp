// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "foundation/dialogs.hpp"
#include "imgui_gui_shared.hpp"
namespace rsr
{
namespace igui
{
std::wstring wide(std::string_view s)
{
    if (s.empty())
        return {};
    auto n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n)
        throw Error("This text has characters RUT cannot read (it is not UTF-8).");
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n);
    return out;
}
std::string utf8(std::wstring_view s)
{
    if (s.empty())
        return {};
    auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    if (!n)
        throw Error("This text has characters RUT cannot read.");
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
ImVec4 color(std::uint32_t c, float a)
{
    return {float((c >> 16) & 255) / 255, float((c >> 8) & 255) / 255, float(c & 255) / 255, a};
}
void hint(const char *s)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", s);
}
// Names are shared from the immutable asset-browser snapshot; no duplicate
// package import or per-frame asset-directory scan is needed.
void synchronize_map_authoring_catalog(const std::shared_ptr<Snapshot> &snapshot)
{
    static std::weak_ptr<Snapshot> previous;
    if (previous.lock() == snapshot)
        return;
    rsr::load_trace("research: synchronize_map_authoring_catalog");
    if (!snapshot)
    {
        map::map_assets_set_packages({});
        set_map_compile_asset_isolation({});
        set_map_compile_particle_precache({});
        set_map_authoring_assets({}, {});
        previous.reset();
        return;
    }
    // Aliasing ownership retains the immutable browser snapshot without copying
    // its package catalogs or decoded storage when the build service is copied.
    std::shared_ptr<const std::vector<Package>> providers(snapshot, &snapshot->packages);
    map::map_assets_set_packages(providers);
    const auto count = std::count_if(snapshot->packages.begin(), snapshot->packages.end(),
                                     [](const Package &package) { return package.format == "rpak"; });
    set_map_compile_particle_precache(map::make_candidate_particle_precache_callback(providers),
                                      std::to_string(count) +
                                          " loaded source RPAK packages (runtime residency unverified)");
    set_map_compile_asset_isolation(
        map::make_candidate_asset_isolation_callback(providers),
        std::to_string(count) +
            " source RPAKs; only the used supported asset closure is copied into private map packages.");
    std::vector<std::string> models, effects;
    for (const auto &package : snapshot->packages)
        for (const auto &asset : package.assets)
        {
            if (asset.name.empty())
                continue;
            // The catalog validates and bounds names itself and reports what it omits.
            if (asset.type == "mdl_")
                models.push_back(asset.name);
            else if (asset.type == "efct")
                effects.push_back(asset.name);
        }
    set_map_authoring_assets(std::move(models), std::move(effects));
    previous = snapshot;
}
std::string relationship_name(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    return lower(name);
}
void rebuild(Snapshot &s)
{
    refresh_contextual_eligibility(s.packages);
    s.rows.clear();
    s.guids.clear();
    s.dependents.clear();
    s.names.clear();
    s.named_dependents.clear();
    s.profiles.clear();
    s.profiles.resize(s.packages.size());
    for (std::size_t p = 0; p < s.packages.size(); ++p)
        for (std::size_t a = 0; a < s.packages[p].assets.size(); ++a)
        {
            s.rows.push_back({p, a});
            const auto &entry = s.packages[p].assets[a];
            ++s.profiles[p][{entry.type, entry.version, entry.header.size}];
            if (!entry.name.empty())
                s.names.try_emplace(relationship_name(entry.name), Ref{p, a});
            for (const auto &name : entry.dependency_names)
            {
                auto &refs = s.named_dependents[relationship_name(name)];
                if (refs.empty() || refs.back().package != p || refs.back().asset != a)
                    refs.push_back({p, a});
            }
            for (auto guid : s.packages[p].assets[a].dependencies)
            {
                auto &refs = s.dependents[guid];
                if (refs.empty() || refs.back().package != p || refs.back().asset != a)
                    refs.push_back({p, a});
            }
            if (s.packages[p].format == "rpak")
                s.guids.try_emplace(s.packages[p].assets[a].guid, Ref{p, a});
        }
    s.rigs.clear();
    for (std::size_t p = 0; p < s.packages.size(); ++p)
        for (std::size_t i = 0; i < s.packages[p].assets.size(); ++i)
        {
            const auto &asset = s.packages[p].assets[i];
            if (asset.type == "arig" && (asset.version >= 4 && asset.version <= 7))
                try
                {
                    for (auto guid : model_animation_guids(s.packages, s.packages[p], asset))
                        s.rigs[guid].push_back({p, i});
                }
                catch (const Error &)
                {
                }
        }
    s.builder_inventory = alpha::CollectPreviewInventory(s.packages);
}
void filter(App &a)
{
    a.asset_sort_dirty = true;
    a.visible.clear();
    a.type_counts.clear();
    a.type_vpk.clear();
    a.type_total = 0;
    const auto query = lower(a.search);
    // Per-package facts are computed once per filter pass instead of once per asset row.
    struct PackageFacts
    {
        bool included = true, vpk = false;
        std::string search_name; // lowercase " <filename>" suffix of the row search text
    };
    std::vector<PackageFacts> facts(a.data->packages.size());
    for (std::size_t n = 0; n < facts.size(); ++n)
    {
        const auto &p = a.data->packages[n];
        facts[n].included = a.package_filter.empty() || path_text(p.path) == a.package_filter;
        facts[n].vpk = is_vpk_package(p);
        if (!query.empty())
            facts[n].search_name = lower(" " + path_text(p.path.filename()));
    }
    std::string haystack;
    std::set<std::tuple<std::uint64_t, unsigned, unsigned>> seen_rui;
    for (std::size_t i = 0; i < a.data->rows.size(); ++i)
    {
        auto ref = a.data->rows[i];
        const auto &p = a.data->packages[ref.package];
        const auto &x = p.assets[ref.asset];
        const auto &fact = facts[ref.package];
        if (!fact.included)
            continue;
        if (a.hide_silent_events && x.type == "miles_event")
        {
            auto found = a.silent_events.find(&p);
            if (found == a.silent_events.end())
                found = a.silent_events.emplace(&p, audio_silent_events(p)).first;
            if (ref.asset < found->second.size() && found->second[ref.asset])
                continue;
        }
        ++a.type_counts[x.type];
        auto [entry, inserted] = a.type_vpk.try_emplace(x.type, fact.vpk);
        if (!inserted)
            entry->second &= fact.vpk;
        ++a.type_total;
        if (a.hidden_types.contains(x.type))
            continue;
        if (!query.empty())
        {
            haystack.assign(x.name);
            haystack += ' ';
            haystack += hex64(x.guid);
            haystack = lower(std::move(haystack)); // reuses the buffer across rows
            haystack += fact.search_name;
            if (haystack.find(query) == std::string::npos)
                continue;
        }
        if (!a.show_rui_package_copies && a.package_filter.empty() && p.format == "rpak" && x.type == "ui" && x.guid &&
            !seen_rui.emplace(x.guid, p.version, x.version).second)
            continue;
        a.visible.push_back(i);
    }
}
// The common item dialog returns every selected file without a fixed-size name buffer, so selecting any number of
// packages works (the legacy OPENFILENAME buffer silently returned nothing once the joined names overflowed it).
std::vector<fs::path> pick_files(HWND owner)
{
    std::vector<fs::path> out;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(rsr::dialogs::create_open(&dialog)))
        throw Error("Windows could not open its file window. Try again.");
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    const COMDLG_FILTERSPEC filters[] = {{L"Assets (*.rpak;*.vpk;*.mbnk;*.wav)", L"*.rpak;*.vpk;*.mbnk;*.wav"},
                                         {L"All files", L"*.*"}};
    dialog->SetFileTypes(UINT(std::size(filters)), filters);
    if (dialog->Show(owner) != S_OK)
        return out;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count)))
        throw Error("Windows did not give the chosen files. Try again.");
    out.reserve(count);
    for (DWORD i = 0; i < count; ++i)
    {
        ComPtr<IShellItem> item;
        PWSTR raw = nullptr;
        if (FAILED(items->GetItemAt(i, &item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)))
            throw Error("A chosen file is not on a disk. Copy it to a folder first.");
        out.emplace_back(raw);
        CoTaskMemFree(raw);
    }
    return out;
}
// Modern folder picker. Each purpose remembers its last folder in the settings directory, so the dialog
// reopens there instead of at the drive root.
fs::path pick_folder(HWND owner, const wchar_t *title, const fs::path &remember)
{
    fs::path start;
    std::error_code ec;
    if (!remember.empty() && fs::is_regular_file(remember, ec) && fs::file_size(remember, ec) < 65536)
    {
        std::ifstream in(remember, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
            text.pop_back();
        try
        {
            auto candidate = path_utf8(text);
            if (!text.empty() && fs::is_directory(candidate, ec))
                start = candidate;
        }
        catch (...)
        {
        }
    }
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(rsr::dialogs::create_open(&dialog)))
        throw Error("Windows could not open its folder window. Try again.");
    struct Release
    {
        IFileOpenDialog *value;
        ~Release() { value->Release(); }
    } release{dialog};
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST);
    dialog->SetTitle(title);
    if (!start.empty())
    {
        IShellItem *folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder))))
        {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }
    if (dialog->Show(owner) != S_OK)
        return {};
    IShellItem *item = nullptr;
    if (FAILED(dialog->GetResult(&item)))
        throw Error("Windows did not give the chosen folder. Try again.");
    PWSTR raw = nullptr;
    const auto hr = item->GetDisplayName(SIGDN_FILESYSPATH, &raw);
    item->Release();
    if (FAILED(hr))
        throw Error("The chosen folder is not on a disk. Choose another one.");
    fs::path selected(raw);
    CoTaskMemFree(raw);
    if (!remember.empty())
    {
        try
        {
            fs::create_directories(remember.parent_path());
            std::ofstream out(remember, std::ios::binary | std::ios::trunc);
            out << path_text(selected, false);
        }
        catch (...)
        {
        }
    }
    return selected;
}
// Packages the user opened by hand (non-editor loads and what their dependency recovery added), by lower-case
// absolute path. A map replace keeps them; everything else in the previous snapshot is map-mounted and is released
// unless the new map mounts it too (then the open package is reused, not reread).
namespace
{
std::mutex hand_opened_mutex;
std::set<std::string> hand_opened;
std::string package_key(const fs::path &path)
{
    std::error_code ec;
    auto absolute = fs::absolute(path, ec);
    return lower(path_text(ec ? path : absolute));
}
}
std::string staged_changes(const PatchDocument &doc)
{
    std::string text;
    const auto &fields = doc.fields();
    for (std::size_t i = 0; i < fields.size(); ++i)
        if (fields[i].changed)
            text += std::to_string(i) + ' ' + std::to_string(fields[i].text.size()) + ' ' + fields[i].text;
    return text;
}
bool unsaved(const App &a)
{
    for (const auto &[path, doc] : a.documents)
    {
        if (doc->has_invalid_drafts())
            return true;
        const auto saved = a.saved_changes.find(path);
        if (doc->change_count() && (saved == a.saved_changes.end() || saved->second != staged_changes(*doc)))
            return true;
    }
    return false;
}
bool research_confirm_close(HWND owner)
{
    auto *a = reinterpret_cast<App *>(GetWindowLongPtrW(owner, GWLP_USERDATA));
    if (!a || !unsaved(*a))
        return true;
    const int answer = rsr::dialogs::message(owner, L"The changes in your packages are not saved. Save patched copies first?",
                                             L"ReSearch", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer != IDYES)
        return answer == IDNO;
    return universal_close_later(owner, [a, started = false]() mutable {
        if (a->busy)
            return CloseAnswer::Waiting;
        if (!std::exchange(started, true))
        {
            a->closing_save = true;
            save(*a, PackageSave::copy);
            if (a->busy)
                return CloseAnswer::Waiting;
        }
        a->closing_save = false;
        return unsaved(*a) ? CloseAnswer::Stopped : CloseAnswer::Done;
    });
}
void load(App &a, std::vector<fs::path> paths, bool editor, bool append)
{
    if (!editor)
        universal_preview();
    // An empty map replace is valid: it releases the previous map's packages (hand-opened and staged ones stay).
    if (a.busy || (paths.empty() && (!editor || append)))
        return;
    paths = discover_vpk_material_packages(paths);
    auto current = a.data;
    auto locator = a.locator;
    a.loading_packages = true;
    a.background_load = editor && !universal_map_editor_active() && universal_game_assets_wanted();
    a.load_percent = 0;
    a.load_started = ImGui::GetTime();
    a.load_stage = "Opening package";
    a.load_done = 0;
    a.load_total = paths.size();
    rsr::load_trace("research: load start " + std::to_string(paths.size()) + " paths");
    a.load_file = paths.empty() ? std::string{} : path_text(paths.front().filename());
    a.message("Opening " + counted(paths.size(), "package"));
    std::set<std::string> staged; // packages with open edit documents are never dropped by a map replace
    for (const auto &[path, doc] : a.documents)
        staged.insert(package_key(path));
    const auto title = "open " + counted(paths.size(), "package");
    work(a, title, [&a, current, locator, editor, append, staged = std::move(staged), paths = std::move(paths)](Result &r) {
        r.kind = Result::load;
        const auto stop = a.work_stop.get_token();
        const auto cancelled = [&stop] {
            if (stop.stop_requested())
                throw Error("Opening packages was cancelled");
        };
        r.data = std::make_shared<Snapshot>();
        if (!editor || append)
            r.data->packages = current->packages;
        else if (current)
        {
            // Map replace: keep what the user opened, what has staged edits and what the new map mounts as well
            // (shared packages stay open); the previous map's own packages are released with the old snapshot.
            std::set<std::string> wanted;
            for (const auto &input : paths)
                wanted.insert(package_key(input));
            std::size_t released = 0;
            std::lock_guard lock(hand_opened_mutex);
            for (const auto &p : current->packages)
            {
                const auto key = package_key(p.path);
                if (wanted.contains(key) || hand_opened.contains(key) || staged.contains(key))
                    r.data->packages.push_back(p);
                else
                    ++released;
            }
            rsr::load_trace("research: map replace keeps " + std::to_string(r.data->packages.size()) +
                            " open packages, releases " + std::to_string(released));
        }
        std::set<std::string> before;
        for (const auto &p : r.data->packages)
            before.insert(package_key(p.path));
        remove_shadowed_material_packages(r.data->packages, paths);
        std::set<std::string> seen;
        for (const auto &p : r.data->packages)
            seen.insert(lower(path_text(fs::absolute(p.path))));
        std::vector<fs::path> todo;
        for (const auto &input : paths)
        {
            auto path = fs::absolute(input);
            if (!seen.insert(lower(path_text(path))).second)
            {
                ++a.load_done;
                continue;
            }
            todo.push_back(std::move(path));
        }
        // Packages decode in parallel (bounded by CPU and in-flight bytes); results are appended in input order.
        std::vector<std::optional<Package>> opened(todo.size());
        std::vector<std::string> failures(todo.size());
        std::vector<std::atomic<unsigned>> parts(todo.size());
        const std::size_t already = a.load_done.load();
        auto publish = [&a, &parts, already] {
            std::uint64_t sum = 0;
            for (const auto &part : parts)
                sum += part.load();
            a.load_percent = unsigned(9200. * (double(already) + double(sum) / 10000.) /
                                      std::max<std::size_t>(1, a.load_total.load()));
        };
        rsr::job_log::step("Open packages", todo.size());
        parallel_for_budgeted(
            todo.size(), [&](std::size_t i) { return package_file_cost(todo[i]); }, parallel_package_budget,
            [&](std::size_t i) {
                cancelled();
                const auto &path = todo[i];
                {
                    std::lock_guard lock(a.mutex);
                    a.load_file = path_text(path.filename());
                }
                ScopedLoadProgress progress(
                    path, [&a, &parts, &publish, i](LoadStage stage, std::uint64_t done, std::uint64_t total) {
                        const float fraction = total ? float(double(done) / double(total)) : 0;
                        float local = 0;
                        const char *name = "Reading file";
                        switch (stage)
                        {
                        case LoadStage::reading:
                            local = .25f * fraction;
                            break;
                        case LoadStage::decompressing:
                            name = "Decompressing package";
                            local = .25f + .20f * fraction;
                            break;
                        case LoadStage::assets:
                            name = "Reading the list of assets";
                            local = .45f + .25f * fraction;
                            break;
                        case LoadStage::references:
                            name = "Linking the assets";
                            local = .70f + .30f * fraction;
                            break;
                        }
                        const unsigned step = unsigned(local * 10000);
                        if (step <= parts[i].load())
                            return;
                        parts[i] = step;
                        publish();
                        a.load_units = done;
                        a.load_units_total = total;
                        {
                            std::lock_guard lock(a.mutex);
                            a.load_stage = name;
                        }
                    });
                const auto trace_start = std::chrono::steady_clock::now();
                rsr::job_log::Item opening("package", path_text(path, false), true, false);
                try
                {
                    opened[i] = map::open_package_file(path);
                }
                catch (const std::exception &e)
                {
                    failures[i] = path_text(path.filename()) + ": " + e.what();
                    opening.fail(e.what());
                }
                rsr::load_trace("research: opened " + path_text(path.filename()) + " in " +
                                std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::steady_clock::now() - trace_start)
                                                   .count()) +
                                " ms, assets=" + std::to_string(opened[i] ? opened[i]->assets.size() : 0));
                parts[i] = 10000;
                ++a.load_done;
                publish();
            });
        rsr::load_trace("research: all packages opened");
        cancelled();
        /* One unreadable source never discards the others: it becomes a warning on the snapshot; only a load where
     nothing opened fails as a whole. */
        std::vector<std::string> failed;
        for (auto &failure : failures)
            if (!failure.empty())
                failed.push_back(std::move(failure));
        if (!todo.empty() && failed.size() == todo.size())
            throw Error(failed.front());
        const auto first_new = r.data->packages.size();
        for (auto &package : opened)
            if (package)
                r.data->packages.push_back(std::move(*package));
        if (!failed.empty() && r.data->packages.size() > first_new)
            for (auto &failure : failed)
            {
                r.data->packages[first_new].warnings.push_back("Package not loaded: " + failure);
                r.message += (r.message.empty() ? "" : "\n") + failure;
            }
        if (locator)
        {
            // Recovery looks packages up in the index, so a first start waits here until the game files are read.
            {
                std::lock_guard lock(a.mutex);
                a.load_stage = "Reading the list of the game files";
            }
            (void)wait_installed_asset_index();
            // Saved again below with every open package, so only that result is reported.
            (void)recover_model_material_packages(
                r.data->packages, *locator,
                [&a](std::size_t done, std::size_t total, std::string_view stage) {
                    a.load_percent = 9250 + unsigned(300. * double(done) / std::max<std::size_t>(1, total));
                    a.load_units = a.load_units_total = 0;
                    std::lock_guard lock(a.mutex);
                    a.load_stage = std::string(stage) + " " + std::to_string(done) + " / " + std::to_string(total);
                },
                a.settings_path.empty() ? fs::path()
                                        : a.settings_path.parent_path() / "model-material-references.cache",
                stop);
        }
        rsr::load_trace("research: recover_model_material_packages done");
        cancelled();
        {
            // Track hand-opened packages for later map replaces; forget the ones no longer open.
            std::set<std::string> now;
            for (const auto &p : r.data->packages)
                now.insert(package_key(p.path));
            std::lock_guard lock(hand_opened_mutex);
            std::erase_if(hand_opened, [&now](const std::string &key) { return !now.contains(key); });
            if (!editor)
                for (const auto &key : now)
                    if (!before.contains(key))
                        hand_opened.insert(key);
        }
        {
            std::lock_guard lock(a.mutex);
            a.load_stage = "Linking all packages";
        }
        a.load_units = 0;
        a.load_units_total = 0;
        rebuild(*r.data);
        rsr::load_trace("research: rebuild snapshot done");
        a.load_percent = 9600;
        if (locator)
        {
            locator->index(r.data->packages);
            rsr::load_trace("research: locator index done");
            a.load_percent = 9750;
            {
                std::lock_guard lock(a.mutex);
                a.load_stage = "Saving the list of assets";
            }
            r.index_warning = locator->persist();
            a.load_percent = 9900;
            {
                std::lock_guard lock(a.mutex);
                a.load_stage = "Looking for missing assets";
            }
            r.panel.emplace(*locator, r.data->packages);
        }
        rsr::load_trace("research: load worker done");
    });
}
bool auxiliary(std::string_view type)
{
    return type == "locl" || type == "subt" || type == "rtk" || type == "font" || type == "uimg" || type == "uiia";
}
std::string cell_text(const DataValue &value)
{
    if (auto v = std::get_if<bool>(&value))
        return *v ? "true" : "false";
    if (auto v = std::get_if<std::int32_t>(&value))
        return std::to_string(*v);
    if (auto v = std::get_if<float>(&value))
        return std::to_string(*v);
    if (auto v = std::get_if<std::array<float, 3>>(&value))
        return std::to_string((*v)[0]) + ", " + std::to_string((*v)[1]) + ", " + std::to_string((*v)[2]);
    return std::get<std::string>(value);
}
std::shared_ptr<Preview> decode(const Snapshot &data, Ref ref, std::shared_ptr<PatchDocument> doc)
{
    const auto &p = data.packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    auto out = std::make_shared<Preview>();
    if (p.format == "rpak" && (asset.type == "stgs" || asset.type == "wepn" || asset.type == "impa" ||
                               asset.type == "dtbl" || asset.type == "wrap"))
    {
        if (!doc)
        {
            try
            {
                doc = std::make_shared<PatchDocument>();
                doc->open(p.path);
            }
            catch (const std::exception &e)
            {
                out->error = std::string("This asset cannot be edited: ") + e.what();
                doc.reset();
            }
        }
        out->document = doc;
        if (doc)
        {
            std::map<std::size_t, std::string> drafts;
            for (const auto &d : doc->drafts())
                drafts[d.field] = d.text;
            for (auto index : doc->field_indices(asset.guid))
            {
                const auto &f = doc->fields()[index];
                if (f.kind == PatchKind::script)
                {
                    out->text = drafts.contains(index) ? drafts[index] : f.text;
                    // The code editor only lays out visible lines, so scripts of any size stay editable.
                    try
                    {
                        (void)wide(out->text);
                        out->script = index;
                    }
                    catch (...)
                    {
                        out->error = "This script has characters the editor cannot keep, so it can only be read. An export keeps it unchanged.";
                    }
                    return out;
                }
            }
            if (asset.type != "dtbl" && !doc->field_indices(asset.guid).empty())
            {
                out->columns = {"Field", "Value"};
                for (auto index : doc->field_indices(asset.guid))
                {
                    const auto &f = doc->fields()[index];
                    out->cells.push_back({f.name, drafts.contains(index) ? drafts[index] : f.text});
                    out->fields.push_back({SIZE_MAX, index});
                }
                return out;
            }
        }
    }
    if (p.format == "rpak" && asset.type == "efct")
    {
        auto d = inspect_efct(p, asset);
        auto c = compile_efct(d, data.packages);
        out->effect = c.program;
        std::ostringstream s;
        s << d.name << "\nElements: " << d.elements.size() << "\n";
        if (!c.program)
            out->error = c.blocker;
        else
        {
            s << "Simulation: native runtime, " << (c.blocker.empty() ? "fully simulated" : "partial") << "\n";
            if (!c.blocker.empty())
                s << c.blocker << "\n";
        }
        for (const auto &e : d.elements)
        {
            s << "\n" << e.name << "\nMaterial: " << e.material << "\nCapacity: " << e.maximum_particles << "\n";
            constexpr const char *names[] = {"Initializers", "Updates", "Renderers",
                                             "Emitters",     "Forces",  "Constraints"};
            for (std::size_t k = 0; k < e.groups.size(); ++k)
            {
                s << names[k] << ": " << e.groups[k].size() << "\n";
                for (const auto &op : e.groups[k])
                    s << "  " << op.name << "\n";
            }
        }
        out->text = s.str();
        out->effect_definition = std::move(d);
        return out;
    }
    if (p.format == "rpak" && ((asset.type == "mdl_" && (asset.version >= 8 && asset.version <= 21)) ||
                               (asset.type == "arig" && (asset.version >= 4 && asset.version <= 7))))
    {
        out->model =
            std::make_shared<ModelPreview>(asset.type == "arig" ? preview_rig(p, asset) : preview_model(p, asset));
        for (auto guid : model_animation_guids(data.packages, p, asset))
        {
            auto found = data.guids.find(guid);
            if (found != data.guids.end() &&
                data.packages[found->second.package].assets[found->second.asset].type == "aseq")
                out->animations.push_back(found->second);
        }
        return out;
    }
    if (p.format == "rpak" && asset.type == "aseq")
    {
        std::optional<AnimationInfo> info;
        try
        {
            info = inspect_animation(p, asset);
        }
        catch (const Error &e)
        {
            out->error = e.what();
        }
        if (auto found = data.rigs.find(asset.guid); found != data.rigs.end())
            for (auto rigref : found->second)
                try
                {
                    auto rig = std::make_shared<ModelPreview>(
                        preview_rig(data.packages[rigref.package], data.packages[rigref.package].assets[rigref.asset]));
                    auto clip = load_animation(data.packages, p, asset, *rig);
                    info = animation_info(*clip);
                    out->model = rig;
                    out->animation = std::move(clip);
                    out->error.clear();
                    for (auto guid : model_animation_guids(data.packages, data.packages[rigref.package],
                                                           data.packages[rigref.package].assets[rigref.asset]))
                        if (auto found_clip = data.guids.find(guid);
                            found_clip != data.guids.end() &&
                            data.packages[found_clip->second.package].assets[found_clip->second.asset].type == "aseq")
                            out->animations.push_back(found_clip->second);
                    break;
                }
                catch (const Error &e)
                {
                    out->error = e.what();
                }
        if (info)
            out->text = "Animation: " + info->name + "\nActivity: " + info->activity +
                        "\nFrames: " + std::to_string(info->frames) + "\nFPS: " + std::to_string(info->fps) +
                        "\nDuration: " + std::to_string(info->duration) + " s";
        else
            out->text = "Animation: " + asset.name;
        out->text += "\n\nTo play it, open the package with its model or rig, then select this animation there.";
        return out;
    }
    if (p.format == "rpak" && asset.type == "wrap")
    {
        auto bytes = read_wrap(p, asset);
        while (!bytes.empty() && bytes.back() == 0)
            bytes.pop_back();
        if (std::find(bytes.begin(), bytes.end(), 0) == bytes.end())
            out->text.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        else
            out->error = "This file has no preview. Export it to get it unchanged.";
        return out;
    }
    if (p.format == "rpak" && asset.type == "dtbl")
    {
        auto table = read_datatable(p, asset);
        for (const auto &c : table.columns)
            out->columns.push_back(c.name);
        out->cells.resize(table.row_count);
        out->fields.assign(table.row_count, std::vector<std::size_t>(table.columns.size(), SIZE_MAX));
        std::map<std::string, std::size_t> indices;
        if (doc)
            for (auto i : doc->field_indices(asset.guid))
                indices[doc->fields()[i].name] = i;
        std::map<std::size_t, std::string> drafts;
        if (doc)
            for (const auto &d : doc->drafts())
                drafts[d.field] = d.text;
        for (std::size_t row = 0; row < table.row_count; ++row)
            for (std::size_t col = 0; col < table.columns.size(); ++col)
            {
                // Field keys are only built when a patch document exposes editable cells.
                auto i = indices.end();
                if (!indices.empty())
                    i = indices.find("row[" + std::to_string(row) + "]/" + table.columns[col].name);
                if (i != indices.end())
                {
                    out->fields[row][col] = i->second;
                    out->cells[row].push_back(drafts.contains(i->second) ? drafts[i->second]
                                                                         : doc->fields()[i->second].text);
                }
                else
                    out->cells[row].push_back(cell_text(table.at(row, col).value));
            }
        return out;
    }
    if (p.format == "rpak" && asset.type == "uiia")
    {
        out->texture = decode_ui_image_dds(p, asset);
        return out;
    }
    if (p.format == "rpak" && (asset.type == "ui" || asset.type == "uimg" || asset.type == "font"))
    {
        out->ui = std::make_shared<UiPreview>(preview_ui(p, asset));
        if (!out->ui->arguments.empty())
        {
            out->columns = {"Argument", "Type", "Value", "Offset"};
            for (const auto &arg : out->ui->arguments)
            {
                std::string value;
                std::visit(
                    [&](const auto &x) {
                        using T = std::decay_t<decltype(x)>;
                        if constexpr (std::is_same_v<T, std::monostate>)
                            value = arg.blocker;
                        else if constexpr (std::is_same_v<T, std::string>)
                            value = x;
                        else if constexpr (std::is_same_v<T, bool>)
                            value = x ? "true" : "false";
                        else if constexpr (std::is_same_v<T, std::array<float, 4>>)
                            value = std::to_string(x[0]) + ", " + std::to_string(x[1]) + ", " + std::to_string(x[2]) +
                                    ", " + std::to_string(x[3]);
                        else
                            value = std::to_string(x);
                    },
                    arg.value);
                out->cells.push_back({arg.name, arg.type_name, value, std::to_string(arg.value_offset)});
            }
        }
        out->text = out->ui->blocker;
        return out;
    }
    if (p.format == "rpak" && companion_type(asset.type))
    {
        auto d = inspect_companion(p, asset);
        out->columns = std::move(d.columns);
        out->cells = std::move(d.rows);
        out->text = d.text.empty() ? d.json : d.text;
        out->error = d.blocker;
        return out;
    }
    if (p.format == "rpak" && (asset.type == "shdr" || asset.type == "shds"))
    {
        out->text = shader_preview_json(data.packages, p, asset);
        return out;
    }
    if (p.format == "rpak" && structured_type(asset.type))
    {
        out->text = preview_structured(data.packages, p, asset).text;
        return out;
    }
    if (p.format == "rpak" && auxiliary(asset.type))
    {
        auto d = inspect_auxiliary(p, asset);
        out->columns = std::move(d.columns);
        out->cells = std::move(d.rows);
        out->text = d.text.empty() ? d.json : d.text;
        return out;
    }
    if (is_vpk_package(p) && lower(asset.type) == "mdl")
    {
        Bytes source;
        out->model = std::make_shared<ModelPreview>(preview_tf2_model(p, asset, &source));
        out->studio_source = std::make_shared<Bytes>(std::move(source));
        out->studio_animations = inspect_studio_animations(*out->studio_source);
        return out;
    }
    if (p.format == "audio")
    {
        try
        {
            out->clip = std::make_shared<AudioClip>(audio_clip(p, asset));
        }
        catch (const std::exception &error)
        {
            out->error = error.what();
            out->text =
                "Audio: " + asset.name + "\n\n" + out->error +
                "\n\nKeep the MSTR files of this bank in the same folder. If it still does not play, choose the Miles "
                "decoder in Settings, Paths.";
        }
        return out;
    }
    if (asset.native_export)
    {
        auto e =
            p.format == "rpak" ? export_contextual_rpak(data.packages, p, asset, false) : export_vpk(p, asset, false);
        for (const auto &f : e.files)
        {
            auto ext = lower(path_text(path_utf8(f.path).extension()));
            if (ext == ".dds")
            {
                out->texture = f.bytes;
                return out;
            }
            if (ext == ".vtf")
            {
                out->vtf = f.bytes;
                out->vtf_info = inspect_vtf_preview(out->vtf);
                out->texture = vtf_preview_dds(out->vtf, 0, 0, 0, 0);
                return out;
            }
            if (ext == ".wav")
            {
                out->clip = std::make_shared<AudioClip>(decode_wav(f.bytes, asset.name));
                return out;
            }
            if ((ext == ".json" || ext == ".rson" || ext == ".nut" || ext == ".gnut" || ext == ".txt" ||
                 ext == ".cfg" || ext == ".vmt" || ext == ".csv"))
            {
                out->text.assign(reinterpret_cast<const char *>(f.bytes.data()), f.bytes.size());
                return out;
            }
        }
    }
    out->error = asset.blocker.empty() ? "This asset has no preview. It can still be exported." : asset.blocker;
    return out;
}
void prepare_initial_draw(const Snapshot &data, Preview &view)
{
    if (!view.model || view.animation)
        return;
    std::vector<PreviewDrawCandidate> candidates;
    if (view.studio_source)
    {
        for (const auto &entry : view.studio_animations)
            candidates.push_back({entry.info.name, entry.index, 0, entry.blocker.empty(), entry.info.delta,
                                  entry.info.frames, entry.info.fps, entry.info.activity});
    }
    else
        for (std::size_t i = 0; i < view.animations.size(); ++i)
        {
            auto ref = view.animations[i];
            const auto &p = data.packages[ref.package];
            const auto &asset = p.assets[ref.asset];
            try
            {
                AnimationInfo info;
                try
                {
                    info = inspect_animation(p, asset);
                }
                catch (const Error &)
                {
                    info = inspect_animation(data.packages, p, asset,
                                             view.animation_rig ? *view.animation_rig : *view.model);
                }
                candidates.push_back({info.name, i, 0, true, info.delta, info.frames, info.fps, info.activity});
            }
            catch (const Error &)
            {
            }
        }
    for (auto index : initial_draw_candidates(view.model->name, candidates))
    {
        auto choice = candidates[index];
        try
        {
            std::shared_ptr<const AnimationClip> clip;
            if (view.studio_source)
                clip = load_studio_animation(*view.studio_source, *view.model, unsigned(choice.sequence),
                                             unsigned(choice.variant));
            else
            {
                auto ref = view.animations[choice.sequence];
                const auto &rig = view.animation_rig ? *view.animation_rig : *view.model;
                clip = load_animation(data.packages, data.packages[ref.package],
                                      data.packages[ref.package].assets[ref.asset], rig, unsigned(choice.variant));
                if (view.animation_rig)
                    clip = bind_animation_model(*clip, *view.model);
            }
            sample_animation(*clip, 0, false);
            view.animation = std::move(clip);
            if (!view.studio_source)
                view.initial_sequence = view.animations[choice.sequence];
            view.initial_draw = true;
            break;
        }
        catch (const Error &)
        {
        }
    }
}
} // igui
} // rsr
