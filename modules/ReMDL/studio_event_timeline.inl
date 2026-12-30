// Script animation windows of a sequence events file: 1 row per window, both ends draggable.
// Reads and writes the --events JSON ([{Frame|Cycle, Id, Type, Name, Options}]). Events that form no window and
// unknown keys stay as they are. Pairing follows modules/ReMDL/studio/source/AnimationWindows.cs.
struct StudioWindowUi
{
    bool server{};
    std::string name, identifier, settings;
    rapidjson::SizeType begin{};
    int end = -1; // event index; -1 = no end event
};
struct StudioWindowSetting
{
    std::string name, type;
};
struct StudioEventTimeline
{
    std::string path, error, settingsFolder;
    fs::file_time_type stamp{};
    rapidjson::Document events;
    std::vector<StudioWindowUi> windows;
    std::vector<StudioWindowSetting> settings;
    double lastFrame = 0;
    int selected = -1;
};
rapidjson::Value *studio_event_member(rapidjson::Value &event, const char *key)
{
    if (event.IsObject())
        for (auto m = event.MemberBegin(); m != event.MemberEnd(); ++m)
            if (!_stricmp(m->name.GetString(), key))
                return &m->value;
    return nullptr;
}
std::string studio_event_text(rapidjson::Value &event, const char *key)
{
    const auto *v = studio_event_member(event, key);
    return v && v->IsString() ? std::string(v->GetString(), v->GetStringLength()) : std::string{};
}
void studio_event_set(rapidjson::Document &doc, rapidjson::Value &event, const char *key, rapidjson::Value value)
{
    if (auto *old = studio_event_member(event, key))
        *old = value;
    else
        event.AddMember(rapidjson::Value(key, doc.GetAllocator()), value, doc.GetAllocator());
}
bool studio_event_uses_cycle(rapidjson::Value &event)
{
    const auto *v = studio_event_member(event, "Cycle");
    return v && v->IsNumber();
}
double studio_event_time(rapidjson::Value &event)
{
    const auto *v = studio_event_member(event, studio_event_uses_cycle(event) ? "Cycle" : "Frame");
    return v && v->IsNumber() ? v->GetDouble() : 0;
}
// The engine's animation events, from profiles/remdl/animation-events.json.
struct StudioAnimationEvent
{
    int id{};
    std::string name;
    int window{}; // 0 = no window event, else 1 client begin, 2 client end, 3 server begin, 4 server end
};
const std::vector<StudioAnimationEvent> &studio_animation_events()
{
    static const auto events = [] {
        namespace profile = rsr::map::rb_profile;
        std::vector<StudioAnimationEvent> out;
        const auto *list = profile::member(rsr::map::rb_profile_json("remdl/animation-events.json"), "events");
        if (list && list->IsArray())
            for (const auto &entry : list->GetArray())
            {
                const auto *id = profile::member(&entry, "id");
                const auto window = profile::text(entry, "window");
                const bool server = profile::text(entry, "side") == "server";
                out.push_back({id ? int(profile::number(*id)) : 0, std::string(profile::text(entry, "name")),
                               window.empty() ? 0 : (server ? 3 : 1) + (window == "end")});
            }
        return out;
    }();
    return events;
}
int studio_window_kind(rapidjson::Value &event)
{
    // The engine reads the name when there is one, else the number.
    const auto name = studio_event_text(event, "Name");
    const auto *id = studio_event_member(event, "Id");
    for (const auto &known : studio_animation_events())
        if (name.empty() ? id && id->IsInt() && id->GetInt() == known.id : !_stricmp(name.c_str(), known.name.c_str()))
            return known.window;
    return 0;
}
void studio_timeline_pair(StudioEventTimeline &t)
{
    t.windows.clear();
    std::vector<rapidjson::SizeType> order;
    for (rapidjson::SizeType i = 0; i < t.events.Size(); ++i)
    {
        if (!studio_event_uses_cycle(t.events[i]))
            t.lastFrame = std::max(t.lastFrame, studio_event_time(t.events[i]));
        if (studio_window_kind(t.events[i]))
            order.push_back(i);
    }
    // An end comes first at an equal time: the next window of the same name can open there.
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        const double x = studio_event_time(t.events[a]), y = studio_event_time(t.events[b]);
        return x != y ? x < y : studio_window_kind(t.events[a]) % 2 < studio_window_kind(t.events[b]) % 2;
    });
    std::map<std::pair<bool, std::string>, size_t> open;
    for (auto i : order)
    {
        const int kind = studio_window_kind(t.events[i]);
        std::istringstream words(studio_event_text(t.events[i], "Options"));
        StudioWindowUi w;
        w.server = kind > 2;
        w.begin = i;
        words >> w.name;
        if (w.name.empty())
            continue;
        const auto key = std::pair(w.server, w.name);
        if (kind % 2)
        {
            words >> w.identifier;
            std::getline(words >> std::ws, w.settings);
            if (w.settings.empty())
                continue;
            open[key] = t.windows.size();
            t.windows.push_back(std::move(w));
        }
        else if (auto found = open.find(key); found != open.end())
        {
            t.windows[found->second].end = static_cast<int>(i);
            open.erase(found);
        }
    }
    if (t.selected >= static_cast<int>(t.windows.size()))
        t.selected = -1;
}
void studio_timeline_load(StudioEventTimeline &t, const std::string &path)
{
    std::error_code ec;
    const auto stamp = fs::last_write_time(path_utf8(path), ec);
    if (t.path == path && t.stamp == stamp)
        return;
    t.path = path;
    t.stamp = stamp;
    t.error.clear();
    t.windows.clear();
    t.lastFrame = 0;
    t.events.SetArray();
    if (ec)
        return;
    try
    {
        const auto bytes = read_file(path_utf8(path));
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag>(
            reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (doc.HasParseError() || !doc.IsArray())
            throw Error("The events file is not a JSON list of events.");
        t.events.Swap(doc);
        studio_timeline_pair(t);
    }
    catch (const std::exception &e)
    {
        t.events.SetArray();
        t.error = e.what();
    }
}
void studio_timeline_save(StudioEventTimeline &t)
{
    rapidjson::StringBuffer out;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(out);
    t.events.Accept(writer);
    const auto target = path_utf8(t.path);
    auto draft = target;
    draft += L".tmp";
    std::error_code ec;
    {
        std::ofstream file(draft, std::ios::binary | std::ios::trunc);
        file.write(out.GetString(), static_cast<std::streamsize>(out.GetSize()));
        file.put('\n');
        file.close();
        if (!file)
            ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec)
        fs::rename(draft, target, ec);
    if (ec)
        t.error = "Could not save the events file: " + ec.message();
    else
        t.error.clear();
    t.stamp = fs::last_write_time(target, ec);
}
// Structured stgs exports of ReSearch whose layout is an animation window argument layout.
void studio_timeline_settings(StudioEventTimeline &t, const std::string &folder)
{
    t.settingsFolder = folder;
    t.settings.clear();
    std::error_code ec;
    for (fs::recursive_directory_iterator it(path_utf8(folder), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        if (lower(path_text(it->path().extension())) != ".json")
            continue;
        try
        {
            const auto bytes = read_file(it->path());
            rapidjson::Document doc;
            doc.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            const auto *data = doc.HasParseError() ? nullptr : rsr::map::rb_profile::member(&doc, "data");
            const auto *layout = rsr::map::rb_profile::member(data, "layout");
            if (!layout || rsr::map::rb_profile::text(doc, "asset_type") != "stgs")
                continue;
            constexpr std::string_view stem = "settings_scriptanimwindowarguments_";
            const std::string name(rsr::map::rb_profile::text(*layout, "name"));
            const auto at = lower(name).find(stem);
            if (at != std::string::npos)
                t.settings.push_back({std::string(rsr::map::rb_profile::text(doc, "name")),
                                      path_text(path_utf8(name.substr(at + stem.size())).stem())});
        }
        catch (const std::exception &)
        {
            // Other JSON files in the folder are not settings exports.
        }
    }
    std::ranges::sort(t.settings, {}, &StudioWindowSetting::name);
    if (t.settings.empty())
        t.error = "This folder has no exported animation window settings.";
}
void studio_timeline_time(StudioEventTimeline &t, rapidjson::SizeType index, double value)
{
    auto &event = t.events[index];
    if (studio_event_uses_cycle(event))
        studio_event_set(t.events, event, "Cycle", rapidjson::Value(std::clamp(value, 0., 1.)));
    else
        studio_event_set(t.events, event, "Frame",
                         rapidjson::Value(static_cast<int>(std::lround(std::clamp(value, 0., t.lastFrame)))));
}
void studio_event_timeline(const std::string &path)
{
    if (path.empty())
        return;
    static StudioEventTimeline t;
    // A drag in progress lives in memory until the mouse is released.
    static bool dragging = false;
    if (!dragging)
        studio_timeline_load(t, path);
    const auto &m = sui::met();
    const auto &c = sui::tok();
    ImGui::PushID("event_timeline");
    if (!t.error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, c.err);
        ImGui::TextWrapped("%s", t.error.c_str());
        ImGui::PopStyleColor();
    }
    if (t.windows.empty())
    {
        ImGui::PopID();
        return;
    }
    bool changed = false;
    int last = static_cast<int>(t.lastFrame);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Last frame");
    ImGui::SameLine(0, m.space_s);
    ImGui::SetNextItemWidth(m.label_w);
    if (ImGui::InputInt("##last", &last))
        t.lastFrame = std::max(last, 0);
    tip("Length of the time scale. Set it to the last frame of the sequence.");
    auto *draw = ImGui::GetWindowDrawList();
    const float width = std::max(ImGui::GetContentRegionAvail().x, m.label_w), handle = m.space_s;
    for (int i = 0; i < static_cast<int>(t.windows.size()); ++i)
    {
        auto &w = t.windows[i];
        ImGui::PushID(i);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float height = m.control_h, usable = std::max(width - handle, 1.f);
        auto range = [&](rapidjson::SizeType e) {
            return studio_event_uses_cycle(t.events[e]) ? 1. : std::max(t.lastFrame, 1.);
        };
        auto place = [&](rapidjson::SizeType e) {
            return at.x + static_cast<float>(std::clamp(studio_event_time(t.events[e]) / range(e), 0., 1.)) * usable;
        };
        const float left = place(w.begin), right = w.end >= 0 ? place(w.end) : at.x + usable;
        draw->AddRectFilled(at, {at.x + width, at.y + height}, c.raised, m.radius_s);
        draw->AddRectFilled({left, at.y}, {std::max(right, left) + handle, at.y + height},
                            i == t.selected ? c.accent_soft : c.hover, m.radius_s);
        auto end_handle = [&](const char *id, float x, rapidjson::SizeType e, bool start) {
            ImGui::SetCursorScreenPos({x, at.y});
            ImGui::InvisibleButton(id, {handle, height});
            const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
            draw->AddRectFilled({x, at.y}, {x + handle, at.y + height}, hot ? c.accent : c.dim, m.radius_s);
            if (hot)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (ImGui::IsItemActivated())
            {
                t.selected = i;
                dragging = true;
            }
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0))
            {
                double value = (ImGui::GetIO().MousePos.x - at.x - handle / 2) / usable * range(e);
                // Begin and end of 1 window cannot cross when both use the same unit.
                const int other = start ? w.end : static_cast<int>(w.begin);
                if (other >= 0 && studio_event_uses_cycle(t.events[other]) == studio_event_uses_cycle(t.events[e]))
                {
                    const double limit = studio_event_time(t.events[other]);
                    value = start ? std::min(value, limit) : std::max(value, limit);
                }
                studio_timeline_time(t, e, value);
            }
            if (ImGui::IsItemDeactivated())
            {
                dragging = false;
                changed = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(studio_event_uses_cycle(t.events[e]) ? "Cycle %.3f" : "Frame %.0f",
                                  studio_event_time(t.events[e]));
        };
        // With both ends on 1 frame the end handle sits beside the begin handle and stays reachable.
        const float end_x = w.end >= 0 ? std::min(std::max(right, left + handle), at.x + width - handle) : 0;
        if (w.end >= 0)
            end_handle("end", end_x, static_cast<rapidjson::SizeType>(w.end), false);
        end_handle("begin", w.end >= 0 ? std::min(left, end_x - handle) : left, w.begin, true);
        const float body = left + handle;
        if ((w.end >= 0 ? end_x : at.x + width) > body)
        {
            ImGui::SetCursorScreenPos({body, at.y});
            if (ImGui::InvisibleButton("body", {(w.end >= 0 ? end_x : at.x + width) - body, height}))
                t.selected = i == t.selected ? -1 : i;
        }
        const std::string label = w.name + (w.server ? " (server)" : "") + (w.end < 0 ? " (no end event)" : "");
        draw->PushClipRect(at, {at.x + width, at.y + height}, true);
        draw->AddText({std::min(left + handle + m.space_xs,
                                std::max(at.x + m.space_xs, at.x + width - ImGui::CalcTextSize(label.c_str()).x -
                                                                 handle - m.space_xs)),
                       at.y + (height - ImGui::GetTextLineHeight()) / 2},
                      w.end < 0 ? c.warn : c.text, label.c_str());
        draw->PopClipRect();
        ImGui::SetCursorScreenPos({at.x, at.y + height + m.space_xs});
        ImGui::Dummy({0, 0});
        ImGui::PopID();
    }
    if (t.selected >= 0 && !dragging)
    {
        auto &w = t.windows[t.selected];
        const auto oldName = w.name;
        auto field = [&](const char *label, std::string &value, float reserve) {
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, c.dim);
            ImGui::TextUnformatted(label);
            ImGui::PopStyleColor();
            ImGui::SameLine(m.label_w);
            ImGui::SetNextItemWidth(reserve > 0 ? -reserve : -FLT_MIN);
            ImGui::PushID(label);
            ImGui::InputText("##text", &value);
            ImGui::PopID();
            return ImGui::IsItemDeactivatedAfterEdit();
        };
        bool edited = field("Window", w.name, 0);
        edited |= field("Identifier", w.identifier, 0);
        edited |= field("Settings", w.settings, ImGui::GetFrameHeight() + m.space_xs);
        ImGui::SameLine(0, m.space_xs);
        if (rsr::browse_icon(true))
            if (auto folder = pick(true); !folder.empty())
                studio_timeline_settings(t, folder);
        tip("Folder with settings exported by ReSearch");
        auto key = [](std::string_view s) {
            std::string k = lower(std::string(s));
            std::ranges::replace(k, '\\', '/');
            if (k.starts_with('$'))
                k.erase(0, 1);
            std::erase(k, '"');
            return k.ends_with(".rpak") ? k.substr(0, k.size() - 5) : k;
        };
        if (!t.settings.empty())
        {
            const auto current = std::ranges::find_if(t.settings, [&](auto &s) { return key(s.name) == key(w.settings); });
            const auto shown = current == t.settings.end() ? std::string("Not in this folder") : current->type;
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, c.dim);
            ImGui::TextUnformatted("Type");
            ImGui::PopStyleColor();
            ImGui::SameLine(m.label_w);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##type", shown.c_str()))
            {
                for (auto &s : t.settings)
                    if (ImGui::Selectable((s.type + "  " + s.name).c_str(), key(s.name) == key(w.settings)))
                    {
                        w.settings = s.name;
                        edited = true;
                    }
                ImGui::EndCombo();
            }
        }
        if (edited)
        {
            auto spaced = [](const std::string &s) { return s.empty() || s.find_first_of(" \t\r\n") != std::string::npos; };
            const auto options = w.name + " " + w.identifier + " " + w.settings;
            if (spaced(w.name) || spaced(w.identifier) || w.settings.empty())
                t.error = "A window needs a name and an identifier without spaces, and a settings asset.";
            else if (options.size() > 255)
                t.error = "Event options hold 255 bytes, this window needs " + std::to_string(options.size()) + ".";
            else
            {
                auto &pool = t.events.GetAllocator();
                studio_event_set(t.events, t.events[w.begin], "Options", rapidjson::Value(options.c_str(), pool));
                if (w.end >= 0 && w.name != oldName)
                {
                    auto &last_event = t.events[static_cast<rapidjson::SizeType>(w.end)];
                    auto text = studio_event_text(last_event, "Options");
                    const auto from = text.find_first_not_of(" \t"), to = text.find_first_of(" \t", from);
                    text = w.name + (to == std::string::npos ? std::string{} : text.substr(to));
                    studio_event_set(t.events, last_event, "Options", rapidjson::Value(text.c_str(), pool));
                }
                changed = true;
            }
        }
    }
    if (changed)
    {
        studio_timeline_save(t);
        studio_timeline_pair(t);
    }
    ImGui::PopID();
}
