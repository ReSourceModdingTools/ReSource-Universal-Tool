// ReBuild Properties: entity script bindings and the map's own level scripts (rsr/map_scripts.hpp).
// Included inside map_editor_detail from map_editor_right_column.cpp.
namespace entity_scripts_ui
{
struct ScriptUi
{
    int open = -1;                  // index into Document::scripts being edited
    std::string buffer;             // unsaved text of that script
    bool dirty = false;
    rsr::CodeEditor code;
    std::string new_name = "entity_script.gnut", filter;
    int kind = 0;
    std::string game_name, game_text; // a game script shown to read, when open is -1
    bool scroll = false;              // bring the text into view once
    int placed_frame = -2;            // last frame the Scripts category showed the map's scripts
};
inline ScriptUi &ui_of(const State &s)
{
    static std::map<const State *, ScriptUi> all;
    return all[&s];
}
inline void report(State &s, bool ok, const std::string &error, const char *done)
{
    if (ok)
    {
        changed(s);
        s.status = done;
    }
    else
        s.status = error;
}
inline void save_open(State &s, ScriptUi &u)
{
    auto scripts = s.editor.document().scripts;
    if (!u.dirty || u.open < 0 || u.open >= int(scripts.size()))
        return;
    scripts[std::size_t(u.open)].text = u.buffer;
    std::string error;
    report(s, s.editor.set_scripts(std::move(scripts), error), error, "Script saved");
    u.dirty = false;
}
inline void open_script(State &s, ScriptUi &u, int index)
{
    save_open(s, u);
    const auto &scripts = s.editor.document().scripts;
    u.open = index >= 0 && index < int(scripts.size()) ? index : -1;
    u.buffer = u.open >= 0 ? scripts[std::size_t(u.open)].text : std::string();
    u.game_name.clear();
    u.game_text.clear();
    u.code = {};
    u.code.reload = true;
    u.dirty = false;
}
inline int find_script(const State &s, const std::string &name)
{
    const auto &scripts = s.editor.document().scripts;
    for (std::size_t i = 0; i < scripts.size(); ++i)
        if (!scripts[i].level && scripts[i].name == name)
            return int(i);
    return -1;
}
// Script text editor for the open script, drawn in the panel (no popout).
inline void editor_body(State &s, ScriptUi &u)
{
    const auto &scripts = s.editor.document().scripts;
    const bool project = u.open >= 0 && u.open < int(scripts.size());
    if (!project && u.game_name.empty())
        return;
    if (std::exchange(u.scroll, false))
        ImGui::SetScrollHereY(0);
    ImGui::TextUnformatted(
        (project ? rsr::map::map_scripts::display_name(scripts[std::size_t(u.open)]) : u.game_name).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", project ? scripts[std::size_t(u.open)].realm.c_str() : "Game script, read only");
    if (ImGui::BeginChild("script-text", ImVec2(-1, ImGui::GetFontSize() * 24), ImGuiChildFlags_Borders))
    {
        rsr::ui::push_font_mono();
        u.dirty |= rsr::code_editor(u.code, ImGui::GetFont(), project ? u.buffer : u.game_text, project);
        u.code.reload = false;
        ImGui::PopFont();
    }
    ImGui::EndChild();
    if (project)
    {
        ImGui::BeginDisabled(!u.dirty);
        if (ImGui::Button("Save script"))
            save_open(s, u);
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    if (ImGui::Button("Close"))
        open_script(s, u, -1);
}
void open_script_at(State &s, int document, const std::filesystem::path &file, const std::string &name,
                    std::size_t offset, std::size_t length)
{
    auto &u = ui_of(s);
    if (document < 0 || u.open != document)
        open_script(s, u, document);
    if (document < 0)
    {
        std::ifstream in(file, std::ios::binary);
        u.game_text.assign(std::istreambuf_iterator<char>(in), {});
        if (!in && u.game_text.empty())
        {
            s.status = "Could not read " + name;
            return;
        }
        u.game_name = name;
    }
    // The text shows under the map's own scripts, where nothing is selected.
    s.editor.clear_selection();
    selection_changed(s);
    const auto size = (document < 0 ? u.game_text : u.buffer).size();
    u.code.goto_offset = std::min(offset, size);
    u.code.goto_length = std::min(length, size - u.code.goto_offset);
    u.code.focus = true;
    u.scroll = true;
}

// Entity binding: attach a project script, or take a shipped binding the game scripts register.
inline bool entity_section(State &s, const Entity &e)
{
    namespace ms = rsr::map::map_scripts;
    auto &u = ui_of(s);
    if (!rsr::ui::section_header("Script", -1, !e.property(ms::script_key).empty()))
        return false;
    ImGui::PushID("entity-script");
    const auto id = e.id;
    const auto classname = e.property("classname");
    bool edited = false;
    std::string error;
    if (const auto attached = e.property(ms::script_key); !attached.empty())
    {
        ImGui::Text("%s", attached.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("bound by %s", e.property(ms::bind_key).c_str());
        if (ImGui::Button("Edit"))
            open_script(s, u, find_script(s, attached));
        ImGui::SameLine();
        if (ImGui::Button("Detach"))
        {
            report(s, ms::detach_entity_script(s.editor, id, error), error, "Script detached");
            edited = true;
        }
    }
    else
    {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .5f);
        ImGui::InputText("##name", &u.new_name);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        std::string kinds;
        for (auto k : ms::binding_kinds)
            kinds.append(k).push_back('\0');
        ImGui::Combo("##kind", &u.kind, kinds.c_str());
        const bool exists = find_script(s, u.new_name) >= 0;
        if (ImGui::Button(exists ? "Attach existing script" : "Attach new script"))
        {
            const bool ok = ms::attach_entity_script(s.editor, id, u.new_name,
                                                     ms::binding_kinds[std::size_t(u.kind)], error);
            report(s, ok, error, "Script attached");
            if (ok)
                open_script(s, u, find_script(s, u.new_name));
            edited = true;
        }
    }
    // Shipped bindings: what the game scripts register for this entity now, and the ones it can take.
    if (!edited)
        if (auto catalog = ms::shipped_catalog())
        {
            for (const auto *b : catalog->for_entity(e))
                ImGui::TextDisabled("Used by %s, %s", b->file.c_str(), b->function.c_str());
            if (rsr::ui::section_header("Names game scripts look for", -1, false))
            {
                ImGui::SetNextItemWidth(-1);
                ImGui::InputTextWithHint("##filter", "Search", &u.filter);
                if (ImGui::BeginChild("bindings", ImVec2(-1, ImGui::GetFontSize() * 12), ImGuiChildFlags_Borders))
                    for (const auto &b : catalog->bindings)
                    {
                        if (b.kind == "classname" || (!b.classname.empty() && b.classname != classname))
                            continue;
                        const auto &name = b.kind == "editorclass" ? b.editorclass : b.value;
                        if (!u.filter.empty() && !contains_text(name, u.filter) && !contains_text(b.file, u.filter))
                            continue;
                        ImGui::PushID(&b);
                        if (ImGui::Selectable(name.c_str()))
                        {
                            report(s, ms::apply_binding(s.editor, id, b, error), error,
                                   "The game script now handles this entity");
                            edited = true;
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Sets %s\nUsed by %s, %s", b.kind.c_str(), b.file.c_str(),
                                              b.function.c_str());
                        ImGui::PopID();
                        if (edited)
                            break;
                    }
                ImGui::EndChild();
            }
        }
    if (!edited)
        editor_body(s, u);
    ImGui::PopID();
    return edited;
}

// The map's own level scripts (scripts/levels/<map>.rson), like every shipped map.
inline void map_section(State &s)
{
    namespace ms = rsr::map::map_scripts;
    auto &u = ui_of(s);
    rsr::ui::section_title("Level scripts");
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Code that runs only in this map. Click one to add it or to edit it");
    ImGui::PopTextWrapPos();
    ImGui::PushID("map-scripts");
    const auto scripts = s.editor.document().scripts;
    // 1 block per place a level script runs in, then the map's other scripts.
    struct Block
    {
        std::string label, about;
        rsr::ui::Icon icon = rsr::ui::Icon::Code;
        int script = -1;            // index into Document::scripts
        std::string_view add_realm; // it is not in the map yet
    };
    std::vector<Block> blocks;
    for (const auto realm : ms::realms)
    {
        Block b;
        b.label = ms::display_name(ms::level_template(realm));
        if (const auto *rows = rb_profile::member(rsr::map::rb_profile_json("rebuild/level-scripts.json"), "scripts");
            rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                if (rb_profile::text(row, "realm") == realm)
                {
                    b.about = rb_profile::text(row, "about");
                    b.icon = rsr::ui::icon_named(rb_profile::text(row, "icon"));
                }
        const auto found = std::find_if(scripts.begin(), scripts.end(),
                                        [&](const auto &m) { return m.level && m.realm == realm; });
        if (found == scripts.end())
            b.add_realm = realm;
        else
            b.script = int(found - scripts.begin());
        b.about += b.script < 0 ? "\nNot in this map yet" : "\nIn this map";
        blocks.push_back(std::move(b));
    }
    for (std::size_t i = 0; i < scripts.size(); ++i)
        if (std::none_of(blocks.begin(), blocks.end(), [&](const Block &b) { return b.script == int(i); }))
            blocks.push_back({ms::display_name(scripts[i]), "Script of this map", rsr::ui::Icon::Code, int(i), {}});
    int clicked_block = -1;
    place_ui::grid(
        "blocks", 3, blocks.size(),
        [&](std::size_t i) { return place_ui::GridCell{blocks[i].label.c_str(), blocks[i].about.c_str()}; },
        [&](std::size_t i) { return blocks[i].script >= 0 && blocks[i].script == u.open; },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
            rsr::ui::draw_icon(ImGui::GetWindowDrawList(), blocks[i].icon, {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f},
                               std::min(hi.x - lo.x, hi.y - lo.y) * .5f, rsr::ui::tok().text);
        },
        [&](std::size_t i, bool clicked) {
            if (clicked)
                clicked_block = int(i);
        });
    if (clicked_block >= 0)
    {
        const auto &b = blocks[std::size_t(clicked_block)];
        if (b.script >= 0)
            open_script(s, u, b.script);
        else
        {
            save_open(s, u);
            auto next = s.editor.document().scripts;
            next.push_back(ms::level_template(b.add_realm));
            std::string error;
            report(s, s.editor.set_scripts(next, error), error, "Level script added");
            open_script(s, u, int(next.size()) - 1);
        }
    }
    if (u.open >= 0 && ImGui::Button("Remove script"))
    {
        auto next = s.editor.document().scripts;
        if (u.open < int(next.size()))
            next.erase(next.begin() + u.open);
        u.dirty = false;
        std::string error;
        report(s, s.editor.set_scripts(next, error), error, "Script removed");
        open_script(s, u, -1);
    }
    editor_body(s, u);
    ImGui::PopID();
}
} // namespace entity_scripts_ui
void place_map_scripts(State &s)
{
    entity_scripts_ui::ui_of(s).placed_frame = ImGui::GetFrameCount();
    entity_scripts_ui::map_section(s);
}
