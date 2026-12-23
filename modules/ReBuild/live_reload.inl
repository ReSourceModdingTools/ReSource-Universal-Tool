// "Apply in running game", driven by foundation/profiles/ai/live-reload.json: 1 row per kind of file with its console
// commands or the reason it needs a restart. A module adds a row there; nothing here names a kind.
// Included by map_editor_right.inl inside namespace rsr::map_editor_detail.
namespace live_reload
{
struct Kind
{
    std::string id, label, folder, restart, note;
    std::vector<std::string> server, client;
};
struct Table
{
    std::string paste;
    std::vector<Kind> kinds;
};
inline const Table &table()
{
    static const Table out = [] {
        Table t;
        const auto *root = rsr::map::rb_profile_json("ai/live-reload.json");
        const auto *kinds = root ? rsr::map::rb_profile::member(root, "kinds") : nullptr;
        if (!kinds || !kinds->IsArray())
            return t;
        const auto get = [](const rapidjson::Value &v, const char *key) {
            return std::string(rsr::map::rb_profile::text(v, key));
        };
        t.paste = get(*root, "paste");
        for (const auto &v : kinds->GetArray())
            t.kinds.push_back({get(v, "id"), get(v, "label"), get(v, "folder"), get(v, "restart"), get(v, "note"),
                               rsr::map::rb_profile::strings(rsr::map::rb_profile::member(&v, "server")),
                               rsr::map::rb_profile::strings(rsr::map::rb_profile::member(&v, "client"))});
        return t;
    }();
    return out;
}
// The commands, or the restart message, for 1 kind of file.
inline void draw(std::string_view kind)
{
    namespace kit = rsr::ui;
    namespace tk = tool_kit;
    const auto &t = table();
    const auto it = std::find_if(t.kinds.begin(), t.kinds.end(), [&](const Kind &k) { return k.id == kind; });
    if (it == t.kinds.end())
        return;
    ImGui::PushID(it->id.c_str());
    if (!it->restart.empty())
        kit::hint_box(it->restart.c_str());
    const auto commands = [](const char *label, const std::vector<std::string> &list) {
        if (list.empty())
            return;
        std::string text;
        for (const auto &command : list)
            text += (text.empty() ? "" : "; ") + command;
        if (kit::secondary_button(label, kit::Icon::Copy))
            ImGui::SetClipboardText(text.c_str());
        tk::tip(text.c_str());
    };
    if (!it->server.empty() || !it->client.empty())
    {
        kit::section_title("Apply in running game");
        commands("Copy server commands", it->server);
        if (!it->server.empty() && !it->client.empty())
            ImGui::SameLine();
        commands("Copy client commands", it->client);
        tk::hint(t.paste.c_str());
        if (!it->note.empty())
            tk::hint(it->note.c_str());
    }
    ImGui::PopID();
}
} // namespace live_reload
