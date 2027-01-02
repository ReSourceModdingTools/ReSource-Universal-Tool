// NPC settings, behavior selectors and schedules of the installed game or a mod. Reads and writes go through the
// "ai-data" worker tool (modules/ReBuild/ai_authoring), names and limits come from foundation/profiles/ai/schema.json.
// Included by map_editor_right.inl inside namespace rsr::map_editor_detail, after live_reload.inl.
namespace ai_data
{
namespace kit = rsr::ui;
namespace tk = tool_kit;

enum Page
{
    SettingsPage,
    SelectorPage,
    SchedulePage
};
struct Job
{
    std::atomic<bool> done{false};
    int code = 0;
    std::string out;
};
struct FileView // a selector or the schedule file after `ops`
{
    std::string name;
    std::vector<std::string> ops; // JSON objects, applied in order by the worker
    std::shared_ptr<rapidjson::Document> data;
};
struct Panel
{
    int page = SettingsPage;
    int save_as = 0;
    std::string mod; // folder that receives saved files and is read before the game
    std::shared_ptr<Job> job;
    std::function<void(std::shared_ptr<rapidjson::Document>)> landed;
    std::function<void()> failed;
    std::string error, message;
    std::vector<std::string> profiles, selectors;
    std::filesystem::path listed_game;
    std::string listed_mod;
    bool listed = false;
    // Settings
    std::string profile, search, new_key, new_value, type_name, type_selector;
    std::shared_ptr<rapidjson::Document> settings;
    std::map<std::string, std::optional<std::string>> edits; // key -> value; nullopt removes the key
    int show = 0;
    bool type_owns_selector = false;
    ObjectId followed{};
    // Selectors and schedules
    FileView files[2];
    std::string schedule, rewrite;
    int rewrite_line = -1;
};
inline Panel &panel_state()
{
    // Never destroyed: a worker may still be running when static destruction runs at exit.
    static Panel &p = *new Panel;
    return p;
}

inline std::string utf8(const std::filesystem::path &path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}
// ------------------------------------------------------------------ json
inline const rapidjson::Value *get(const rapidjson::Value &v, const char *key)
{
    if (!v.IsObject())
        return nullptr;
    const auto it = v.FindMember(key);
    return it == v.MemberEnd() ? nullptr : &it->value;
}
inline std::string text(const rapidjson::Value &v, const char *key)
{
    const auto *x = get(v, key);
    return x && x->IsString() ? std::string(x->GetString(), x->GetStringLength()) : std::string{};
}
inline int whole(const rapidjson::Value &v, const char *key, int fallback = 0)
{
    const auto *x = get(v, key);
    return x && x->IsInt() ? x->GetInt() : fallback;
}
inline bool yes(const rapidjson::Value &v, const char *key)
{
    const auto *x = get(v, key);
    return x && x->IsBool() && x->GetBool();
}
inline std::vector<std::string> strings(const rapidjson::Value *v)
{
    std::vector<std::string> out;
    if (v && v->IsArray())
        for (const auto &x : v->GetArray())
            if (x.IsString())
                out.emplace_back(x.GetString(), x.GetStringLength());
            else if (x.IsObject())
                out.push_back(text(x, "name"));
    return out;
}
struct Operation
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> out{buffer};
    explicit Operation(const char *op)
    {
        out.StartObject();
        set("op", op);
    }
    Operation &set(const char *key, const std::string &value)
    {
        out.Key(key);
        out.String(value.data(), rapidjson::SizeType(value.size()));
        return *this;
    }
    Operation &set(const char *key, int value)
    {
        out.Key(key);
        out.Int(value);
        return *this;
    }
    std::string json()
    {
        out.EndObject();
        return buffer.GetString();
    }
};
inline std::string list_of(const std::vector<std::string> &ops)
{
    std::string out = "[";
    for (const auto &op : ops)
        out += (out.size() > 1 ? "," : "") + op;
    return out + "]";
}
// Names of 1 list of schema.json ("tasks", "schedules", ...), read once.
inline const std::vector<std::string> &names(const std::string &list)
{
    static std::unordered_map<std::string, std::vector<std::string>> cache;
    const auto [it, fresh] = cache.try_emplace(list);
    if (fresh)
        if (const auto *root = rsr::map::rb_profile_json("ai/schema.json"))
            it->second = strings(get(*root, list.c_str()));
    return it->second;
}
inline const rapidjson::Value *schedule_format()
{
    const auto *root = rsr::map::rb_profile_json("ai/schema.json");
    return root ? get(*root, "schedule_format") : nullptr;
}

// ------------------------------------------------------------------ worker
// mod: settings edits are by key and fit any copy. Selector and schedule edits are by line and fit only the copy they
// were made on, so those pass the mod that was read (listed_mod), not one chosen since.
inline std::vector<std::string> roots(const std::string &mod, const std::filesystem::path &game)
{
    std::vector<std::string> out;
    if (!mod.empty())
        out.insert(out.end(), {"--root", mod});
    out.insert(out.end(), {"--root", utf8(game)});
    return out;
}
// 1 job at a time. ops travel in a file: a command line has a length limit, an edit list has none.
inline void start(Panel &p, std::vector<std::string> args, const std::string &ops,
                  std::function<void(std::shared_ptr<rapidjson::Document>)> landed, std::function<void()> failed = {})
{
    if (p.job)
        return;
    p.error.clear();
    p.landed = std::move(landed);
    p.failed = std::move(failed);
    p.job = std::make_shared<Job>();
    rsr::map::Worker([job = p.job, args = std::move(args), ops]() mutable {
        std::filesystem::path file;
        try
        {
            if (!ops.empty())
            {
                static std::atomic<unsigned> serial{0};
                file = std::filesystem::temp_directory_path() /
                       ("rut-ai-data-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++serial) + ".json");
                std::ofstream(file, std::ios::binary) << ops;
                args.insert(args.end(), {"--ops", "@" + utf8(file)});
            }
            args.insert(args.begin(), "ai-data");
            job->code = universal_run_capture(args, job->out);
        }
        catch (const std::exception &error)
        {
            job->code = 1;
            job->out = error.what();
        }
        std::error_code ignored;
        if (!file.empty())
            std::filesystem::remove(file, ignored);
        job->done.store(true, std::memory_order_release);
    }).detach();
}
inline void poll(Panel &p)
{
    if (!p.job || !p.job->done.load(std::memory_order_acquire))
        return;
    const auto job = std::exchange(p.job, nullptr);
    const auto landed = std::exchange(p.landed, nullptr);
    const auto failed = std::exchange(p.failed, nullptr);
    auto data = std::make_shared<rapidjson::Document>();
    if (const auto at = job->out.find('{'); at != std::string::npos)
        data->Parse<rapidjson::kParseStopWhenDoneFlag>(job->out.data() + at, job->out.size() - at);
    if (job->code || data->HasParseError() || !data->IsObject())
    {
        p.error = data->HasParseError() || !data->IsObject() ? job->out : text(*data, "error");
        if (p.error.empty())
            p.error = "The NPC data tool stopped without a message.";
        if (failed)
            failed();
    }
    else if (landed)
        landed(std::move(data));
}
inline std::string saved_message(const rapidjson::Value &result)
{
    std::string out;
    for (const auto &file : strings(get(result, "written")))
        out += (out.empty() ? "Saved " : ", ") + utf8(path_utf8(file).filename());
    return out;
}

// ------------------------------------------------------------------ shared rows
// Combo with a filter; returns true when another name was picked.
inline bool pick(const char *id, std::string &current, const std::vector<std::string> &list, const char *empty = "Choose")
{
    bool changed = false;
    if (!ImGui::BeginCombo(id, current.empty() ? empty : current.c_str(), ImGuiComboFlags_HeightLarge))
        return false;
    static std::string filter;
    if (ImGui::IsWindowAppearing())
    {
        filter.clear();
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "Search", &filter);
    std::vector<const std::string *> rows;
    for (const auto &name : list)
        if (filter.empty() || tk::contains_ci(name, filter))
            rows.push_back(&name);
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            if (ImGui::Selectable(rows[std::size_t(i)]->c_str(), *rows[std::size_t(i)] == current))
            {
                changed = *rows[std::size_t(i)] != current;
                current = *rows[std::size_t(i)];
            }
    ImGui::EndCombo();
    return changed;
}
inline constexpr const char *line_payload = "RUT_AI_LINE";
// Drag handle of a line; the row it is dropped on tells where the line goes.
inline void line_grip(int line, const char *label)
{
    ImGui::AlignTextToFramePadding();
    ImGui::Selectable(label, false, ImGuiSelectableFlags_None, {ImGui::GetFrameHeight(), 0});
    tk::tip("Drag to reorder");
    if (ImGui::BeginDragDropSource())
    {
        ImGui::SetDragDropPayload(line_payload, &line, sizeof line);
        ImGui::TextUnformatted(label);
        ImGui::EndDragDropSource();
    }
}
inline std::optional<int> line_drop()
{
    std::optional<int> out;
    if (ImGui::BeginDragDropTarget())
    {
        if (const auto *payload = ImGui::AcceptDragDropPayload(line_payload))
            out = *static_cast<const int *>(payload->Data);
        ImGui::EndDragDropTarget();
    }
    return out;
}
inline void refresh_files(Panel &p, const std::filesystem::path &game)
{
    p.listed = true;
    p.listed_game = game;
    p.listed_mod = p.mod;
    p.settings.reset();
    p.files[0].data.reset();
    p.files[1].data.reset();
    auto args = roots(p.mod, game);
    args.insert(args.begin(), "list");
    start(p, std::move(args), {}, [&p](auto data) {
        p.profiles = strings(get(*data, "settings"));
        p.selectors = strings(get(*data, "selectors"));
    });
}
inline void mod_row(Panel &p)
{
    kit::prop_label("Mod folder");
    const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - gap);
    static std::string typed;
    static bool editing = false;
    if (!editing)
        typed = p.mod;
    if (kit::path_input("##mod", "Folder to save to", &typed, ImGuiInputTextFlags_EnterReturnsTrue) ||
        ImGui::IsItemDeactivatedAfterEdit())
        p.mod = typed;
    editing = ImGui::IsItemActive();
    ImGui::SameLine(0, gap);
    if (kit::icon_button("##pick-mod", kit::Icon::Folder, "Choose the mod folder"))
        try
        {
            if (const auto picked = map_choose_paths(true, false, L"Mod folder", nullptr, nullptr); !picked.empty())
                p.mod = utf8(picked.front());
        }
        catch (const std::exception &error)
        {
            p.error = error.what();
        }
}

// Problems the worker found, in red when the game would stop on them; true when there is such a problem.
inline bool problem_rows(const rapidjson::Value &data)
{
    bool fatal = false;
    if (const auto *problems = get(data, "problems"); problems && problems->IsArray())
        for (const auto &row : problems->GetArray())
        {
            const bool error = text(row, "level") == "error";
            fatal |= error;
            const auto line = get(row, "line") ? "Line " + std::to_string(whole(row, "line")) + ": " : std::string{};
            ImGui::PushStyleColor(ImGuiCol_Text, kit::tone_color(error ? kit::Tone::Err : kit::Tone::Warn));
            ImGui::TextWrapped("%s%s", line.c_str(), text(row, "message").c_str());
            ImGui::PopStyleColor();
        }
    return fatal;
}
// ------------------------------------------------------------------ settings
inline void load_settings(Panel &p, const std::filesystem::path &game, const std::string &profile)
{
    p.profile = profile;
    p.settings.reset();
    auto args = roots(p.mod, game);
    args.insert(args.begin(), "settings");
    args.insert(args.end(), {"--name", profile, "--original", utf8(game)});
    start(p, std::move(args), {}, [&p](auto data) { p.settings = std::move(data); },
          [&p] { p.settings = std::make_shared<rapidjson::Document>(rapidjson::kObjectType); });
}
inline std::string settings_ops(const Panel &p)
{
    std::vector<std::string> ops;
    for (const auto &[key, value] : p.edits)
        ops.push_back(value ? Operation("set").set("key", key).set("value", *value).json()
                            : Operation("remove").set("key", key).json());
    return list_of(ops);
}
inline void sync_preview(const Panel &p)
{
    auto &preview = ai_settings_preview();
    preview.profile = p.settings ? p.profile : std::string{};
    preview.edits.clear();
    preview.mod.clear();
    if (!p.settings)
        return;
    for (const auto &[key, value] : p.edits)
        if (value)
            preview.edits[rsr::lower(key)] = *value;
    if (const auto *keys = get(*p.settings, "keys"); keys && keys->IsArray())
        for (const auto &row : keys->GetArray())
            if (get(row, "original"))
                preview.mod[rsr::lower(text(row, "key"))] = text(row, "value");
}
inline void settings_save(State &s, Panel &p, const std::filesystem::path &game, bool can_edit)
{
    kit::section_title("Save as");
    const char *const kinds[] = {"This map", "Mod file", "New NPC type"};
    kit::segmented("##save-as", &p.save_as, kinds, 3);
    std::string blocked;
    if (p.save_as == 0)
    {
        const auto id = gameplay_tools::selected_entity(s);
        const auto *e = id ? gameplay_tools::entity(s.editor.document(), id) : nullptr;
        const auto *data = rsr::map::rb_profile_json("rebuild/npc-game-data.json");
        const auto *rule = data ? get(*data, "aisettings") : nullptr;
        const auto prefix = rule ? text(*rule, "override_prefix") : std::string{};
        const bool removes = std::any_of(p.edits.begin(), p.edits.end(), [](const auto &x) { return !x.second; });
        if (!can_edit || prefix.empty())
            blocked = "The map cannot be edited now.";
        else if (!e || rsr::lower(ai_settings_name(*e)) != rsr::lower(p.profile))
            blocked = "Select an NPC of the map that uses " + p.profile + ".";
        else if (removes)
            blocked = "A map can change a key but not remove it. Save removed keys to a mod file.";
        tk::hint("Changes every NPC of this type on this map only. The keys are stored on the selected NPC.");
        if (!blocked.empty())
            tk::hint(blocked.c_str());
        if (kit::primary_button("Save to this map", kit::Icon::None, {-FLT_MIN, 0}, blocked.empty() && !p.edits.empty()))
        {
            gameplay_tools::edit(s, [&](Document &d) {
                auto *x = gameplay_tools::entity(d, id);
                if (!x)
                    return false;
                for (const auto &[key, value] : p.edits)
                    x->set_property(prefix + key, *value);
                return true;
            });
            p.message = "Saved " + std::to_string(p.edits.size()) + (p.edits.size() == 1 ? " change" : " changes") +
                        " to this map";
            p.edits.clear();
        }
        return;
    }
    mod_row(p);
    if (p.mod.empty())
        blocked = "Choose the mod folder first.";
    if (p.save_as == 1)
    {
        if (!blocked.empty())
            tk::hint(blocked.c_str());
        if (kit::primary_button("Save to the mod", kit::Icon::None, {-FLT_MIN, 0},
                                blocked.empty() && !p.edits.empty() && !p.job))
        {
            auto args = roots(p.mod, game);
            args.insert(args.begin(), "settings");
            args.insert(args.end(), {"--name", p.profile, "--output", p.mod});
            start(p, std::move(args), settings_ops(p), [&p](auto data) {
                p.message = saved_message(*data);
                p.edits.clear();
                p.listed = false;
            });
        }
        return;
    }
    kit::prop_label("Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##type-name", "npc_my_type", &p.type_name);
    tk::toggle("Give it its own behavior selector", p.type_owns_selector,
               "Copies the selector too, so that you can edit it without changing other NPCs");
    if (p.type_owns_selector)
    {
        kit::prop_label("Selector");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##type-selector", "behavior_my_type", &p.type_selector);
    }
    if (blocked.empty() && (p.type_name.empty() || (p.type_owns_selector && p.type_selector.empty())))
        blocked = "Type a name.";
    tk::hint(("Copies " + p.profile + " with your changes and adds it to the game's list of NPC types.").c_str());
    if (!blocked.empty())
        tk::hint(blocked.c_str());
    if (kit::primary_button("Create NPC type", kit::Icon::None, {-FLT_MIN, 0}, blocked.empty() && !p.job))
    {
        auto args = roots(p.mod, game);
        args.insert(args.begin(), "new-type");
        args.insert(args.end(), {"--source", p.profile, "--name", p.type_name, "--output", p.mod});
        if (p.type_owns_selector)
            args.insert(args.end(), {"--selector", p.type_selector});
        start(p, std::move(args), settings_ops(p), [&p, name = p.type_name](auto data) {
            p.message = saved_message(*data);
            p.edits.clear();
            p.profile = name;
            p.listed = false;
        });
    }
}
inline void settings_page(State &s, Panel &p, const std::filesystem::path &game, bool can_edit)
{
    // Follows the selected NPC while nothing is waiting to be saved.
    if (const auto id = gameplay_tools::selected_entity(s); id != p.followed && p.edits.empty() && !p.job)
    {
        const auto *e = id ? gameplay_tools::entity(s.editor.document(), id) : nullptr;
        const auto name = e ? ai_settings_name(*e) : std::string{};
        if (!e || !name.empty())
            p.followed = id;
        if (!name.empty() && name != p.profile)
            load_settings(p, game, name);
    }
    kit::prop_label("NPC type");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(p.job != nullptr || !p.edits.empty());
    auto profile = p.profile;
    if (pick("##profile", profile, p.profiles))
        load_settings(p, game, profile);
    ImGui::EndDisabled();
    if (!p.edits.empty())
        tk::tip("Save or discard your changes to open another type");
    if (p.profile.empty())
        return;
    if (!p.settings)
    {
        if (!p.job)
            load_settings(p, game, p.profile);
        return;
    }
    const char *const filters[] = {"Set here", "Changed", "All"};
    kit::segmented("##show", &p.show, filters, 3);
    tk::search("##key-search", p.search, "Search keys");
    const auto *keys = get(*p.settings, "keys");
    if (!keys || !keys->IsArray())
        return;
    std::vector<const rapidjson::Value *> rows;
    for (const auto &row : keys->GetArray())
    {
        const auto key = text(row, "key");
        const bool changed = get(row, "original") || p.edits.contains(key);
        if ((p.search.empty() || tk::contains_ci(key, p.search)) &&
            (p.show == 2 || (p.show == 1 ? changed : changed || yes(row, "own"))))
            rows.push_back(&row);
    }
    const float line = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginTable("##keys", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                          {0, line * std::clamp(float(rows.size()) + 1.5f, 3.f, 14.f)}))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(rows.size()), line);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &row = *rows[std::size_t(i)];
                const auto key = text(row, "key");
                const auto edit = p.edits.find(key);
                const bool edited = edit != p.edits.end(), removed = edited && !edit->second;
                ImGui::PushID(key.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if (edited)
                    ImGui::PushStyleColor(ImGuiCol_Text, kit::tone_color(kit::Tone::Accent));
                else if (!yes(row, "known"))
                    ImGui::PushStyleColor(ImGuiCol_Text, kit::tone_color(kit::Tone::Warn));
                ImGui::TextUnformatted(key.c_str());
                if (edited || !yes(row, "known"))
                    ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                {
                    std::string about;
                    const auto add = [&](const std::string &label, const std::string &value) {
                        if (!value.empty())
                            about += (about.empty() ? "" : "\n") + label + value;
                    };
                    add("", text(row, "note"));
                    add("Type: ", text(row, "type"));
                    std::string scope;
                    for (const auto &side : strings(get(row, "scope")))
                        scope += (scope.empty() ? "" : " and ") + side;
                    add("Read by: ", scope);
                    add("Engine default: ", text(row, "default"));
                    if (get(row, "original"))
                        add("In the original game: ",
                            text(row, "original").empty() ? "not set" : text(row, "original"));
                    if (const auto file = text(row, "file"); !file.empty())
                        add("File: ", file + " line " + std::to_string(whole(row, "line")));
                    add("", text(row, "problem"));
                    tk::tip(about.c_str());
                }
                ImGui::TableNextColumn();
                std::string value = removed ? "" : edited ? *edit->second : text(row, "value");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputTextWithHint("##value", removed ? "removed" : "", &value))
                {
                    if (value == text(row, "value"))
                        p.edits.erase(key);
                    else
                        p.edits[key] = value;
                }
                ImGui::TableNextColumn();
                const auto source = text(row, "source");
                const bool own = yes(row, "own");
                const float button = ImGui::GetFrameHeight();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", edited ? "your change" : source.empty() ? "engine" : own ? "this file" : source.c_str());
                if (edited || own)
                {
                    ImGui::SameLine(std::max(0.f, ImGui::GetColumnWidth() - button));
                    if (kit::icon_button("##undo", edited ? kit::Icon::Refresh : kit::Icon::Trash,
                                         edited ? "Discard this change" : "Remove from this file"))
                    {
                        if (edited)
                            p.edits.erase(key);
                        else
                            p.edits[key] = std::nullopt;
                    }
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    // Any key can be added; one the game does not read is kept and marked.
    const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth((ImGui::GetContentRegionAvail().x - button - gap * 2) * .6f);
    ImGui::InputTextWithHint("##new-key", "Add a key", &p.new_key);
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - gap);
    ImGui::InputTextWithHint("##new-value", "Value", &p.new_value);
    ImGui::SameLine(0, gap);
    if (kit::icon_button("##add-key", kit::Icon::Plus, "Add the key") && !p.new_key.empty())
    {
        auto name = p.new_key;
        for (const auto &row : keys->GetArray())
            if (rsr::lower(text(row, "key")) == rsr::lower(name))
                name = text(row, "key");
        p.edits[name] = p.new_value;
        p.new_key.clear();
        p.new_value.clear();
    }
    for (const auto &[key, value] : p.edits)
        if (value && std::none_of(keys->Begin(), keys->End(), [&](const auto &row) { return text(row, "key") == key; }))
            ImGui::TextWrapped("%s %s: not read by the game", key.c_str(), value->c_str());
    problem_rows(*p.settings);
    if (!p.edits.empty())
    {
        if (kit::secondary_button("Discard changes"))
            p.edits.clear();
    }
    settings_save(s, p, game, can_edit);
}

// ------------------------------------------------------------------ selectors and schedules
inline const char *file_kind(int page) { return page == SelectorPage ? "selector" : "schedule"; }
inline void load_file(Panel &p, const std::filesystem::path &game, int page, bool drop_last_on_error = false)
{
    auto &f = p.files[page - SelectorPage];
    auto args = roots(p.listed_mod, game);
    args.insert(args.begin(), file_kind(page));
    if (!f.name.empty())
        args.insert(args.end(), {"--name", f.name});
    start(p, std::move(args), f.ops.empty() ? std::string{} : list_of(f.ops), [&f](auto data) { f.data = std::move(data); },
          [&f, drop_last_on_error] {
              if (drop_last_on_error && !f.ops.empty())
                  f.ops.pop_back();
              else
                  f.data = std::make_shared<rapidjson::Document>(rapidjson::kObjectType);
          });
}
inline void apply(Panel &p, const std::filesystem::path &game, int page, std::string op)
{
    if (p.job)
        return;
    p.files[page - SelectorPage].ops.push_back(std::move(op));
    p.rewrite_line = -1;
    p.rewrite.clear();
    load_file(p, game, page, true);
}
inline void file_footer(Panel &p, const std::filesystem::path &game, int page)
{
    auto &f = p.files[page - SelectorPage];
    const bool fatal = problem_rows(*f.data);
    if (!f.ops.empty())
    {
        if (kit::secondary_button("Undo last change"))
        {
            f.ops.pop_back();
            load_file(p, game, page);
        }
        ImGui::SameLine();
        if (kit::secondary_button("Discard changes"))
        {
            f.ops.clear();
            load_file(p, game, page);
        }
    }
    kit::section_title("Save as");
    if (const auto reason = text(*f.data, "map_reason"); !reason.empty())
        tk::hint(reason.c_str());
    mod_row(p);
    if (fatal)
        tk::hint("Fix the red lines first. The game would stop on this file.");
    else if (p.mod.empty())
        tk::hint("Choose the mod folder first.");
    if (kit::primary_button("Save to the mod", kit::Icon::None, {-FLT_MIN, 0},
                            !fatal && !p.mod.empty() && !f.ops.empty() && !p.job))
    {
        auto args = roots(p.listed_mod, game);
        args.insert(args.begin(), file_kind(page));
        if (!f.name.empty())
            args.insert(args.end(), {"--name", f.name});
        args.insert(args.end(), {"--output", p.mod});
        start(p, std::move(args), list_of(f.ops), [&p, &f](auto data) {
            p.message = saved_message(*data);
            f.ops.clear();
            p.listed = false;
        });
    }
}
inline void selector_page(Panel &p, const std::filesystem::path &game)
{
    auto &f = p.files[0];
    if (f.name.empty() && p.settings)
        f.name = text(*p.settings, "selector");
    kit::prop_label("Selector");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(p.job != nullptr || !f.ops.empty());
    if (pick("##selector", f.name, p.selectors))
        f.data.reset();
    ImGui::EndDisabled();
    if (f.name.empty())
        return;
    if (!f.data)
    {
        if (!p.job)
            load_file(p, game, SelectorPage);
        return;
    }
    const auto *states = get(*f.data, "items");
    if (!states || !states->IsArray())
        return;
    // Schedule functions: the classes this file already uses first, then the ones every NPC has, then the rest.
    std::vector<std::string> choices;
    {
        std::set<std::string> classes;
        const auto owner = [](const std::string &name) { return rsr::lower(name.substr(0, name.find("::"))); };
        for (const auto &group : states->GetArray())
            if (const auto *rules = get(group, "rules"); rules && rules->IsArray())
                for (const auto &rule : rules->GetArray())
                    if (const auto name = text(rule, "schedule"); name.find("::") != std::string::npos)
                        classes.insert(owner(name));
        choices = names("selectors");
        std::stable_sort(choices.begin(), choices.end(), [&](const auto &a, const auto &b) {
            const auto rank = [&](const std::string &x) {
                return x.find("::") == std::string::npos ? 1 : classes.contains(owner(x)) ? 0 : 2;
            };
            return rank(a) < rank(b);
        });
    }
    const auto condition = text(*f.data, "condition"), below = text(*f.data, "operator");
    const auto *range = get(*f.data, "fraction");
    const double low = range && range->IsArray() && range->Size() == 2 ? (*range)[0].GetDouble() : 0,
                 high = range && range->IsArray() && range->Size() == 2 ? (*range)[1].GetDouble() : 1;
    std::string op;
    tk::hint("The NPC uses the first rule that applies. Drag the number to change the order.");
    ImGui::BeginDisabled(p.job != nullptr);
    std::set<std::string> used;
    for (const auto &group : states->GetArray())
    {
        const auto name = text(group, "name");
        used.insert(rsr::lower(name));
        ImGui::PushID(whole(group, "line"));
        if (kit::section_header(name.c_str()))
        {
            int number = 0;
            if (const auto *rules = get(group, "rules"); rules && rules->IsArray())
                for (const auto &rule : rules->GetArray())
                {
                    const int line = whole(rule, "line");
                    const auto schedule = text(rule, "schedule"), compare = text(rule, "operator"),
                               fraction = text(rule, "fraction");
                    const auto with = [&](Operation &x, const std::string &s, const std::string &o,
                                          const std::string &v) -> Operation & {
                        x.set("schedule", s);
                        if (!o.empty())
                            x.set("operator", o).set("fraction", v);
                        return x;
                    };
                    ImGui::PushID(line);
                    ImGui::BeginGroup();
                    line_grip(line, std::to_string(++number).c_str());
                    ImGui::SameLine();
                    const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
                    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - gap);
                    auto chosen = schedule;
                    if (pick("##schedule", chosen, choices))
                        op = with(Operation("set").set("line", line), chosen, compare, fraction).json();
                    ImGui::SameLine(0, gap);
                    if (kit::icon_button("##remove", kit::Icon::Trash, "Remove this rule"))
                        op = Operation("remove").set("line", line).json();
                    ImGui::Indent(button + gap);
                    bool conditional = !compare.empty();
                    if (tk::toggle(conditional ? ("Only when " + condition + " " + compare).c_str()
                                               : ("Only when " + condition + " is low").c_str(),
                                   conditional))
                        op = conditional ? with(Operation("set").set("line", line), schedule, below, "0.5").json()
                                         : with(Operation("set").set("line", line), schedule, {}, {}).json();
                    if (!compare.empty())
                    {
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(-FLT_MIN);
                        static int typing = -1;
                        static double typed = 0;
                        double value = typing == line ? typed : std::atof(fraction.c_str());
                        ImGui::DragScalar("##fraction", ImGuiDataType_Double, &value, .005f, &low, &high, "%.2f",
                                          ImGuiSliderFlags_AlwaysClamp);
                        if (ImGui::IsItemActive())
                        {
                            typing = line;
                            typed = value;
                        }
                        else if (typing == line)
                            typing = -1;
                        if (ImGui::IsItemDeactivatedAfterEdit())
                            op = with(Operation("set").set("line", line), schedule, compare, std::format("{:.2f}", value))
                                     .json();
                    }
                    if (yes(rule, "never"))
                    {
                        kit::hint_box("The game never picks this rule.");
                        if (p.rewrite_line != line && kit::secondary_button("Fix this rule"))
                        {
                            p.rewrite_line = line;
                            p.rewrite.clear();
                        }
                        if (p.rewrite_line == line)
                        {
                            ImGui::TextWrapped("What does the NPC do when %s %s %s?", condition.c_str(), below.c_str(),
                                               fraction.c_str());
                            ImGui::SetNextItemWidth(-FLT_MIN);
                            pick("##opposite", p.rewrite, choices);
                            if (!p.rewrite.empty())
                            {
                                tk::hint(("Writes 2 rules: " + p.rewrite + " " + condition + " " + below + " " + fraction +
                                          ", then " + schedule + " without a condition.")
                                             .c_str());
                                if (kit::primary_button("Write the 2 rules"))
                                    op = Operation("rewrite").set("line", line).set("schedule", p.rewrite).json();
                            }
                            if (kit::secondary_button("Cancel"))
                                p.rewrite_line = -1;
                        }
                    }
                    ImGui::Unindent(button + gap);
                    ImGui::EndGroup();
                    if (const auto from = line_drop(); from && *from != line)
                        op = Operation("move").set("line", *from).set("before", line).json();
                    ImGui::PopID();
                }
            std::string added;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (pick("##add", added, choices, "Add a rule"))
                op = Operation("add").set("state", name).set("schedule", added).json();
            if (const auto from = line_drop(); from && get(group, "end") && get(group, "end")->IsInt())
                op = Operation("move").set("line", *from).set("before", whole(group, "end")).json();
        }
        ImGui::PopID();
    }
    std::vector<std::string> missing;
    for (const auto &name : strings(get(*f.data, "states")))
        if (!used.contains(rsr::lower(name)))
            missing.push_back(name);
    static std::string new_state;
    if (!missing.empty())
    {
        if (std::find(missing.begin(), missing.end(), new_state) == missing.end())
            new_state.clear();
        kit::prop_label("New state");
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemInnerSpacing.x) / 2;
        ImGui::SetNextItemWidth(half);
        pick("##state", new_state, missing);
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(half);
        ImGui::BeginDisabled(new_state.empty());
        std::string first;
        if (pick("##first", first, choices, "First rule"))
            op = Operation("add").set("state", new_state).set("schedule", first).json();
        ImGui::EndDisabled();
    }
    ImGui::EndDisabled();
    file_footer(p, game, SelectorPage);
    if (!op.empty())
        apply(p, game, SelectorPage, std::move(op));
}
// A task value: a number, or 1 of the engine's typed values (activity, schedule, flag, memory, state).
inline bool task_value(std::string &value)
{
    const auto *format = schedule_format();
    const auto *kinds = format ? get(*format, "values") : nullptr;
    if (!kinds || !kinds->IsObject())
        return false;
    const auto colon = value.find(':');
    const auto prefix = colon == std::string::npos ? std::string{} : value.substr(0, colon);
    auto rest = colon == std::string::npos ? value : value.substr(colon + 1);
    bool changed = false;
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x, width = ImGui::GetContentRegionAvail().x;
    const auto *table = static_cast<const rapidjson::Value *>(nullptr);
    std::string shown = "number";
    for (const auto &kind : kinds->GetObj())
        if (rsr::lower(kind.name.GetString()) == rsr::lower(prefix) && !prefix.empty())
        {
            table = &kind.value;
            shown = rsr::lower(prefix);
        }
    ImGui::SetNextItemWidth(width * .35f);
    if (ImGui::BeginCombo("##kind", shown.c_str()))
    {
        if (ImGui::Selectable("number", prefix.empty()) && !prefix.empty())
        {
            value = "0";
            changed = true;
        }
        for (const auto &kind : kinds->GetObj())
            if (const std::string name = kind.name.GetString();
                ImGui::Selectable(rsr::lower(name).c_str(), shown == rsr::lower(name)) && shown != rsr::lower(name))
            {
                const auto list = kind.value.IsString() ? names(kind.value.GetString()) : std::vector<std::string>{};
                value = name + ":" + (list.empty() ? std::string{} : list.front());
                changed = true;
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (changed)
        return true;
    if (table && table->IsString())
    {
        if (!pick("##name", rest, names(table->GetString())))
            return false;
    }
    else
    {
        static ImGuiID active = 0;
        static std::string typed;
        const auto id = ImGui::GetID("##text");
        std::string &buffer = active == id ? typed : rest;
        ImGui::InputText("##text", &buffer);
        const bool commit = ImGui::IsItemDeactivatedAfterEdit();
        if (ImGui::IsItemActive() && active != id)
        {
            typed = rest;
            active = id;
        }
        if (commit)
            rest = buffer;
        if (!ImGui::IsItemActive() && active == id)
            active = 0;
        if (!commit)
            return false;
    }
    value = prefix.empty() ? rest : prefix + ":" + rest;
    return true;
}
inline void schedule_page(Panel &p, const std::filesystem::path &game)
{
    auto &f = p.files[1];
    if (!f.data)
    {
        if (!p.job)
            load_file(p, game, SchedulePage);
        return;
    }
    if (const auto restart = text(*f.data, "restart"); !restart.empty())
        kit::hint_box(restart.c_str());
    const auto *blocks = get(*f.data, "items");
    if (!blocks || !blocks->IsArray())
        return;
    std::string op;
    ImGui::BeginDisabled(p.job != nullptr);
    kit::prop_label("Schedule");
    ImGui::SetNextItemWidth(-FLT_MIN);
    pick("##schedule", p.schedule, strings(blocks));
    const auto free = strings(get(*f.data, "free"));
    kit::prop_label("Add schedule");
    ImGui::SetNextItemWidth(-FLT_MIN);
    std::string added;
    if (pick("##add-schedule", added, free, "Engine schedules not in the file"))
    {
        op = Operation("add_schedule").set("name", added).json();
        p.schedule = added;
    }
    const rapidjson::Value *block = nullptr;
    for (const auto &row : blocks->GetArray())
        if (text(row, "name") == p.schedule)
            block = &row;
    if (block)
    {
        const auto *tasks = get(*block, "tasks");
        const auto *format = schedule_format();
        const int limit = format ? whole(*format, "max_tasks") : 0, count = tasks && tasks->IsArray() ? int(tasks->Size()) : 0;
        kit::section_title(("Tasks " + std::to_string(count) + " of " + std::to_string(limit)).c_str());
        if (format)
            tk::tip(text(*format, "max_tasks_reason").c_str());
        int last = -1, number = 0;
        if (tasks && tasks->IsArray())
            for (const auto &row : tasks->GetArray())
            {
                const int line = whole(row, "line");
                last = line;
                ImGui::PushID(line);
                ImGui::BeginGroup();
                line_grip(line, std::to_string(++number).c_str());
                ImGui::SameLine();
                const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button - gap);
                auto task = text(row, "task"), value = text(row, "value");
                bool changed = pick("##task", task, names("tasks"));
                ImGui::SameLine(0, gap);
                if (kit::icon_button("##remove", kit::Icon::Trash, "Remove this task"))
                    op = Operation("remove_task").set("schedule", p.schedule).set("line", line).json();
                ImGui::Indent(button + gap);
                changed |= task_value(value);
                ImGui::Unindent(button + gap);
                ImGui::EndGroup();
                if (changed)
                    op = Operation("set_task")
                             .set("schedule", p.schedule)
                             .set("line", line)
                             .set("task", task)
                             .set("value", value)
                             .json();
                if (const auto from = line_drop(); from && *from != line)
                    op = Operation("move_task").set("schedule", p.schedule).set("line", *from).set("before", line).json();
                ImGui::PopID();
            }
        std::string task;
        ImGui::BeginDisabled(limit > 0 && count >= limit);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (pick("##add-task", task, names("tasks"), "Add a task"))
            op = Operation("add_task").set("schedule", p.schedule).set("task", task).set("value", "0").json();
        ImGui::EndDisabled();
        if (const auto from = line_drop(); from && last >= 0 && *from != last)
            op = Operation("move_task").set("schedule", p.schedule).set("line", *from).set("before", last + 1).json();
        kit::section_title("Stops early on");
        if (const auto *interrupts = get(*block, "interrupts"); interrupts && interrupts->IsArray())
            for (const auto &row : interrupts->GetArray())
            {
                const auto condition = text(row, "condition");
                ImGui::PushID(condition.c_str());
                if (kit::icon_button("##remove", kit::Icon::Trash, "Remove this condition"))
                    op = Operation("remove_interrupt")
                             .set("schedule", p.schedule)
                             .set("line", whole(row, "line"))
                             .set("condition", condition)
                             .json();
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(condition.c_str());
                ImGui::PopID();
            }
        std::string condition;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (pick("##add-condition", condition, names("conditions"), "Add a condition"))
            op = Operation("add_interrupt").set("schedule", p.schedule).set("condition", condition).json();
    }
    ImGui::EndDisabled();
    file_footer(p, game, SchedulePage);
    if (!op.empty())
        apply(p, game, SchedulePage, std::move(op));
}

// ------------------------------------------------------------------ panel
inline void panel(State &s, bool can_edit)
{
    if (!panel_ui::group("NPC behavior files"))
        return;
    auto &p = panel_state();
    poll(p);
    const auto data = rsr::map::npc_game_data();
    if (!data)
    {
        tk::hint("Reading the game's NPC settings.");
        return;
    }
    if (data->game.empty())
    {
        tk::hint(data->error.c_str());
        return;
    }
    ImGui::PushID("ai-data");
    const bool pending = !p.edits.empty() || !p.files[0].ops.empty() || !p.files[1].ops.empty();
    if (!p.job && (!p.listed || p.listed_game != data->game || (p.listed_mod != p.mod && !pending)))
        refresh_files(p, data->game);
    const char *const pages[] = {"Settings", "Selectors", "Schedules"};
    kit::segmented("##page", &p.page, pages, 3);
    if (p.page == SettingsPage)
        settings_page(s, p, data->game, can_edit);
    else if (p.page == SelectorPage)
        selector_page(p, data->game);
    else
        schedule_page(p, data->game);
    if (p.job)
        tk::hint("Working");
    if (!p.error.empty())
        kit::hint_box(p.error.c_str(), kit::Tone::Err);
    if (!p.message.empty())
        tk::hint(p.message.c_str());
    live_reload::draw(p.page == SettingsPage ? "aisettings" : file_kind(p.page));
    sync_preview(p);
    ImGui::PopID();
}
} // namespace ai_data
