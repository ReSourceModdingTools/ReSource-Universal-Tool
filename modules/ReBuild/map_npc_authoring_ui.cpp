#include "modules/ReBuild/map_npc_authoring_ui.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <unordered_map>
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <utility>
namespace rsr::map
{
namespace
{
struct Id
{
    explicit Id(const char *label) { ImGui::PushID(label); }
    ~Id() { ImGui::PopID(); }
};
struct Disabled
{
    explicit Disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
    ~Disabled() { ImGui::EndDisabled(); }
};
void help(const char *value)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
        ImGui::TextUnformatted(value);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
bool text(const char *label, const char *id, std::string &value)
{
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputText(id, &value);
}
bool vector(const char *label, const char *id, Vec3 &p)
{
    Id scope(id);
    ImGui::TextWrapped("%s", label);
    double v[] = {p.x, p.y, p.z};
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::InputScalarN("##xyz", ImGuiDataType_Double, v, 3, nullptr, nullptr, "%.9g"))
        return false;
    p = {v[0], v[1], v[2]};
    return true;
}
bool number(const char *label, const char *id, double &n)
{
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputDouble(id, &n, 0, 0, "%.9g");
}

bool same_letter(char a, char b)
{
    auto fold = [](char c) {
        return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c);
    };
    return fold(a) == fold(b);
}
bool matches(std::string_view value, std::string_view search)
{
    return search.empty() ||
           std::search(value.begin(), value.end(), search.begin(), search.end(), same_letter) != value.end();
}
void inspect(Editor &editor, MapNpcPanelState &s)
{
    if (editor.selection().size() != 1)
    {
        s.status = "Select 1 NPC or AI entity first.";
        return;
    }
    NpcPointDraft d;
    std::string error;
    const auto id = editor.selection().front();
    if (!inspect_npc_point(editor.document(), id, d, error))
    {
        s.status = error;
        return;
    }
    s.draft = std::move(d);
    s.inspected_id = id;
    s.inspected_revision = editor.revision();
    s.dirty = false;
    s.status = "Loaded the selected entity.";
}
std::string suggested_name(const Editor &editor, const NpcPointDraft &d)
{
    return (d.classname == "assault_assaultpoint" ? "assault_goal" : d.classname) + "_" +
           std::to_string(editor.document().next_id);
}
void new_class(Editor &editor, MapNpcPanelState &s)
{
    const auto *p = find_npc_point_profile(s.pending_class);
    if (!p)
        return;
    NpcPointDraft next;
    next.classname = p->classname;
    next.origin = s.draft.origin;
    next.angles = s.draft.angles;
    next.fields = npc_point_defaults(next.classname, next.origin);
    if (npc_point_named(next.classname))
        next.targetname = suggested_name(editor, next);
    else
        next.targetname.clear();
    s.draft = std::move(next);
    s.inspected_id = 0;
    s.inspected_revision = 0;
    s.dirty = false;
    s.status.clear();
}
void choose_class(Editor &editor, MapNpcPanelState &s)
{
    const auto *profile = find_npc_point_profile(s.draft.classname);
    ImGui::TextUnformatted("Entity type");
    ImGui::SetNextItemWidth(-1);
    bool changed = false;
    if (ImGui::BeginCombo("##npc-kind", profile ? profile->label.data() : "Choose a class",
                          ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::IsWindowAppearing())
        {
            s.class_search.clear();
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##find", "Search by name or classname", &s.class_search);
        ImGui::Separator();
        bool any = false;
        for (const auto &item : npc_point_catalog())
        {
            if (!matches(item.label, s.class_search) && !matches(item.classname, s.class_search))
                continue;
            any = true;
            Id row(item.classname.data());
            const bool active = s.draft.classname == item.classname;
            if (ImGui::Selectable(item.label.data(), active) && !active)
            {
                s.pending_class = item.classname;
                changed = true;
            }
            help(item.classname.data());
        }
        if (!any)
            ImGui::TextDisabled("No matching classes");
        ImGui::EndCombo();
    }
    if (changed)
    {
        if (s.dirty)
            ImGui::OpenPopup("Change entity type?");
        else
            new_class(editor, s);
    }
    if (ImGui::BeginPopupModal("Change entity type?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("Start a new %s draft?", s.pending_class.c_str());
        ImGui::TextUnformatted("Only the position and angles will carry over.");
        if (ImGui::Button("Start new draft"))
        {
            new_class(editor, s);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep draft"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

std::string folded(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + ('a' - 'A'));
    return s;
}
std::string field_value(const Entity &e, std::string_view key)
{
    for (const auto &[k, v] : e.properties)
        if (std::equal(k.begin(), k.end(), key.begin(), key.end(), same_letter))
            return v;
    return {};
}
void put_field(Entity &e, std::string_view key, const std::string &value)
{
    for (auto &[k, v] : e.properties)
        if (std::equal(k.begin(), k.end(), key.begin(), key.end(), same_letter))
        {
            v = value;
            return;
        }
    e.set_property(std::string(key), value);
}
bool path_node(std::string_view cls)
{
    const auto *profile = ai_graph_point_profile(cls);
    return profile && profile->node;
}
bool waypoint(std::string_view cls)
{
    return (cls.starts_with("path_") || cls == "patrol_path") && find_npc_point_profile(cls);
}
// Move targets are chained by GUID links (the game's assault script follows link_to_guid_*), not by target names.
bool move_target(const Entity &e)
{
    return e.property("editorclass") == "info_move_target";
}
std::string free_link_guid(const Document &doc, ObjectId id)
{
    std::set<std::string> used;
    for (const auto &e : doc.entities)
        used.insert(folded(e.property("link_guid")));
    for (std::uint64_t n = id;; ++n)
    {
        char text[17];
        const auto end = std::to_chars(text, text + sizeof text, n, 16).ptr;
        std::string guid(text, end);
        if (!used.contains(guid))
            return guid;
    }
}
int node_number(const Entity &e, std::string_view key)
{
    const auto s = field_value(e, key);
    if (s.empty())
        return -1;
    int n{};
    auto result = std::from_chars(s.data(), s.data() + s.size(), n);
    return result.ec == std::errc{} && result.ptr == s.data() + s.size() && n >= -1 ? n : -2;
}
std::set<int> occupied_ids(const Document &doc)
{
    std::set<int> used;
    for (const auto &e : doc.entities)
    {
        auto cls = e.property("classname");
        if (path_node(cls))
            used.insert(node_number(e, "nodeid"));
        if (cls == "info_node_link")
        {
            // An orphaned link must never silently attach to a newly assigned ID.
            used.insert(node_number(e, "startnode"));
            used.insert(node_number(e, "endnode"));
        }
    }
    return used;
}
int free_node_id(const std::set<int> &used, int start = 1)
{
    while (used.contains(start))
        ++start;
    return start;
}
bool commit_route(Editor &editor, MapNpcPanelState &s, bool nodes, bool ids_only, bool loop)
{
    try
    {
        Document doc = editor.document();
        std::vector<std::string> names;
        std::vector<int> ids;
        std::set<std::pair<int, int>> links;
        auto &order = s.route_indices;
        if (nodes)
        {
            auto used = occupied_ids(doc);
            std::set<int> explicit_ids;
            for (const auto &e : doc.entities)
            {
                const auto cls = e.property("classname");
                if (path_node(cls))
                {
                    const int n = node_number(e, "nodeid");
                    if (n >= 0 && !explicit_ids.insert(n).second)
                    {
                        s.route_status = "Duplicate node ID " + std::to_string(n) + ". Fix it before linking.";
                        return false;
                    }
                }
                else if (cls == "info_node_link")
                {
                    int a = node_number(e, "startnode"), b = node_number(e, "endnode");
                    links.emplace(std::min(a, b), std::max(a, b));
                }
            }
            int next = 1;
            for (auto i : order)
            {
                auto &e = doc.entities.at(i);
                int id = node_number(e, "nodeid");
                if (id == -2)
                {
                    s.route_status = "Invalid node ID on entity #" + std::to_string(e.id);
                    return false;
                }
                if (id == -1)
                {
                    id = free_node_id(used, next);
                    next = id + 1;
                    put_field(e, "nodeid", std::to_string(id));
                }
                ids.push_back(id);
            }
        }
        else
        {
            std::map<std::string, int> counts;
            for (const auto &e : doc.entities)
                ++counts[folded(field_value(e, "targetname"))];
            for (auto i : order)
            {
                auto &e = doc.entities.at(i);
                auto name = field_value(e, "targetname");
                if (name.empty())
                {
                    name = "waypoint_" + std::to_string(e.id);
                    while (counts.contains(name))
                        name += "_";
                    ++counts[name];
                    put_field(e, "targetname", name);
                }
                if (counts[folded(name)] != 1)
                {
                    s.route_status = "Ambiguous waypoint name " + name;
                    return false;
                }
                names.push_back(name);
            }
        }
        if (!ids_only)
            for (std::size_t i = 0; i < order.size() - 1 + std::size_t(loop); ++i)
            {
                const auto j = (i + 1) % order.size();
                auto &source = doc.entities.at(order[i]);
                if (nodes)
                {
                    if (!links.emplace(std::min(ids[i], ids[j]), std::max(ids[i], ids[j])).second)
                        continue;
                    NpcPointDraft link;
                    link.classname = "info_node_link";
                    link.targetname.clear();
                    link.origin = (source.origin() + doc.entities.at(order[j]).origin()) * .5;
                    link.fields = {{"startnode", std::to_string(ids[i])}, {"endnode", std::to_string(ids[j])}};
                    Entity result;
                    if (!encode_npc_point(link, doc.next_id, result, s.route_status))
                        return false;
                    ++doc.next_id;
                    doc.entities.push_back(std::move(result));
                }
                else if (move_target(source))
                {
                    auto &next = doc.entities.at(order[j]);
                    auto guid = field_value(next, "link_guid");
                    if (guid.empty())
                    {
                        guid = free_link_guid(doc, next.id);
                        put_field(next, "link_guid", guid);
                    }
                    const auto old = field_value(source, "link_to_guid_0");
                    if (!old.empty() && folded(old) != folded(guid) && !s.replace_targets)
                    {
                        s.route_status = names[i] + " already links to another entity. Enable replacement to reroute it.";
                        return false;
                    }
                    put_field(source, "link_to_guid_0", guid);
                }
                else
                {
                    const auto old = field_value(source, "target");
                    if (!old.empty() && folded(old) != folded(names[j]) && !s.replace_targets)
                    {
                        s.route_status = names[i] + " already points to " + old + ". Enable replacement to reroute it.";
                        return false;
                    }
                    put_field(source, "target", names[j]);
                }
            }
        s.route_status.clear();
        if (!editor.apply_document(std::move(doc), s.route_status))
        {
            if (s.route_status.empty())
                s.route_status = "The selection already matches.";
            return false;
        }
        s.route_status = ids_only ? "Assigned missing node IDs."
                         : nodes  ? "Connected nodes. Bake the AI graph to export links."
                                  : "Linked waypoint targets.";
        s.replace_targets = false;
        return true;
    }
    catch (const std::exception &e)
    {
        s.route_status = e.what();
        return false;
    }
}
void route_preview(const Document &doc, const std::vector<std::size_t> &order, bool loop, bool nodes)
{
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetFontSize() * 9};
    const auto top = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##route-preview", size);
    if (!ImGui::IsItemVisible())
        return;
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(top, {top.x + size.x, top.y + size.y}, IM_COL32(19, 27, 34, 255), 4.f);
    draw->PushClipRect(top, {top.x + size.x, top.y + size.y}, true);
    std::vector<Vec3> points;
    points.reserve(order.size());
    for (auto index : order)
        points.push_back(doc.entities.at(index).origin());
    auto low = points.front(), high = low;
    for (auto p : points)
    {
        low.x = std::min(low.x, p.x);
        low.y = std::min(low.y, p.y);
        high.x = std::max(high.x, p.x);
        high.y = std::max(high.y, p.y);
    }
    const double scale = std::min(std::max(1.f, size.x - 46) / std::max(1., high.x - low.x),
                                  std::max(1.f, size.y - 38) / std::max(1., high.y - low.y));
    auto projected = [&](Vec3 p) {
        return ImVec2{top.x + size.x * .5f + float((p.x - (low.x + high.x) * .5) * scale),
                      top.y + size.y * .5f - float((p.y - (low.y + high.y) * .5) * scale)};
    };
    const auto line = IM_COL32(100, 190, 224, 255);
    for (std::size_t i = 0; i + 1 < points.size() + std::size_t(loop); ++i)
    {
        auto a = projected(points[i]), b = projected(points[(i + 1) % points.size()]);
        draw->AddLine(a, b, line, 2.f);
        const float x = b.x - a.x, y = b.y - a.y, len = std::sqrt(x * x + y * y);
        if (!nodes && len > 24.f)
        {
            const float cx = (a.x + b.x) * .5f, cy = (a.y + b.y) * .5f, u = x / len, v = y / len;
            draw->AddTriangleFilled({cx + 5 * u, cy + 5 * v}, {cx - 4 * u - 4 * v, cy - 4 * v + 4 * u},
                                    {cx - 4 * u + 4 * v, cy - 4 * v - 4 * u}, line);
        }
    }
    const auto mouse = ImGui::GetMousePos();
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const auto pos = projected(points[i]);
        draw->AddCircleFilled(pos, 4.f, i ? IM_COL32(210, 228, 237, 255) : IM_COL32(186, 226, 88, 255));
        if (points.size() < 40)
            draw->AddText({pos.x + 5, pos.y - 8}, IM_COL32_WHITE, std::to_string(i + 1).c_str());
        if (ImGui::IsItemHovered() && std::abs(mouse.x - pos.x) < 7 && std::abs(mouse.y - pos.y) < 7)
        {
            const auto &e = doc.entities[order[i]];
            ImGui::SetTooltip("%s #%llu\n%.1f  %.1f  %.1f", e.property("classname").c_str(),
                              static_cast<unsigned long long>(e.id), points[i].x, points[i].y, points[i].z);
        }
    }
    draw->PopClipRect();
}
bool draw_routes(Editor &editor, MapNpcPanelState &s, bool can_edit)
{
    if (!ImGui::CollapsingHeader("Connect nodes or waypoints"))
        return false;
    auto &order = s.route_indices;
    const auto &doc = editor.document();
    if (s.route_revision != editor.revision() || s.route_selection != editor.selection_revision() ||
        s.route_owner != &editor)
    {
        order.clear();
        s.route_owner = &editor;
        s.route_revision = editor.revision();
        if (s.route_selection != editor.selection_revision())
            s.route_status.clear();
        s.route_selection = editor.selection_revision();
        s.replace_targets = false;
        std::unordered_map<ObjectId, std::size_t> indices;
        if (!editor.selection().empty())
        {
            for (std::size_t i = 0; i < doc.entities.size(); ++i)
                indices.emplace(doc.entities[i].id, i);
            for (auto id : editor.selection())
                if (auto it = indices.find(id); it != indices.end())
                    order.push_back(it->second);
        }
    }
    bool nodes = !order.empty() && order.size() == editor.selection().size(), paths = nodes;
    std::size_t targets = 0;
    for (auto i : order)
    {
        const auto &e = doc.entities.at(i);
        const auto cls = e.property("classname");
        nodes &= e.brushes.empty() && path_node(cls);
        paths &= e.brushes.empty() && (waypoint(cls) || move_target(e));
        targets += move_target(e);
    }
    // The 2 kinds of waypoint link in different ways, so 1 route holds only 1 kind.
    paths &= targets == 0 || targets == order.size();
    if (!nodes && !paths)
    {
        ImGui::TextWrapped(
            "Select path nodes or path waypoints in route order. Cover and hint-only points cannot be endpoints.");
        return false;
    }
    ImGui::TextWrapped(
        nodes
            ? "Bidirectional links in selection order. Missing IDs are assigned automatically."
            : "Each waypoint targets the next in selection order. Missing names are assigned automatically. The last "
              "target stays unchanged on open routes.");
    const bool can_loop = order.size() >= (nodes ? 3u : 2u);
    if (can_loop)
        ImGui::Checkbox("Close loop", &s.close_route);
    const bool loop = can_loop && s.close_route;
    if (order.size() > 1 && ImGui::Button("Reverse order"))
        std::reverse(order.begin(), order.end());
    ImGui::TextDisabled("Proposed route (XY)  /  %zu points", order.size());
    route_preview(doc, order, loop, nodes);
    if (paths)
        ImGui::Checkbox("Replace existing targets", &s.replace_targets);
    Disabled disabled(!can_edit);
    if (nodes && ImGui::Button("Assign missing IDs only", {-1, 0}) && commit_route(editor, s, true, true, false))
        return true;
    if (order.size() > 1 && ImGui::Button(nodes ? "Connect selected nodes" : "Connect selected waypoints", {-1, 0}) &&
        commit_route(editor, s, nodes, false, loop))
        return true;
    if (!s.route_status.empty())
        ImGui::TextWrapped("%s", s.route_status.c_str());
    return false;
}

void draw_properties(MapNpcPanelState &s, const Editor &editor, Vec3 camera)
{
    auto &d = s.draft;
    const auto schema = npc_point_fields(d.classname);
    if (!schema.empty() && ImGui::CollapsingHeader("Class properties", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextWrapped("Leave a field empty to omit its key.");
        for (const auto &[key, label] : schema)
        {
            Id scope(key.data());
            auto field = std::find_if(d.fields.begin(), d.fields.end(), [&](const auto &pair) {
                return std::equal(key.begin(), key.end(), pair.first.begin(), pair.first.end(), same_letter);
            });
            std::string value = field == d.fields.end() ? std::string{} : field->second;
            bool changed = text(label.data(), "##value", value);
            help(key.data());
            if (key == "spawnclass")
            {
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##spawnclass", "Choose NPC class"))
                {
                    for (const auto &item : npc_point_catalog())
                        if (item.classname.starts_with("npc_") &&
                            ImGui::Selectable(item.classname.data(), item.classname == value))
                        {
                            value = item.classname;
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
            }
            if (key == "aiClass" || key == "leveled_aisettings")
            {
                std::string_view cls = d.classname;
                if (cls == "spawner")
                    for (const auto &[k, v] : d.fields)
                        if (folded(k) == "spawnclass")
                        {
                            cls = v;
                            break;
                        }
                // Settings the installed game really has for this class.
                if (const auto game = npc_game_data())
                {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##installed", "Choose installed settings"))
                    {
                        for (const auto &st : game->settings)
                            if (st.classname == cls && ImGui::Selectable(st.name.c_str(), st.name == value))
                            {
                                value = st.name;
                                changed = true;
                            }
                        ImGui::EndCombo();
                    }
                }
                // Only those the chosen game has, by itself or from a mod.
                std::vector<std::string_view> settings;
                for (const auto name : npc_ai_settings(cls))
                    if (npc_in_game(cls, name))
                        settings.push_back(name);
                if (!settings.empty())
                {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##preset", "Choose TF|2 settings"))
                    {
                        for (auto name : settings)
                            if (ImGui::Selectable(name.data(), name == value))
                            {
                                value = name;
                                changed = true;
                            }
                        ImGui::EndCombo();
                    }
                }
            }
            if (key == "nodeid" && path_node(d.classname) && ImGui::SmallButton("Use next free ID"))
            {
                value = std::to_string(free_node_id(occupied_ids(editor.document())));
                changed = true;
            }
            if (key == "end" && d.classname == "rb_nav_jump" && ImGui::SmallButton("Use view target as landing"))
            {
                value = std::to_string(camera.x) + " " + std::to_string(camera.y) + " " + std::to_string(camera.z);
                changed = true;
            }
            if (changed)
            {
                if (field == d.fields.end())
                {
                    if (!value.empty())
                        d.fields.emplace_back(key, std::move(value));
                }
                else if (value.empty())
                    d.fields.erase(field);
                else
                    field->second = std::move(value);
                s.dirty = true;
            }
        }
    }
    if (ImGui::CollapsingHeader("Raw properties and outputs"))
    {
        ImGui::TextWrapped(
            "Class properties also appear here. Use separate rows for repeated outputs. Placement and goal fields have "
            "dedicated controls.");
        for (std::size_t i = 0; i < d.fields.size();)
        {
            ImGui::PushID(static_cast<int>(i));
            auto &[key, value] = d.fields[i];
            ImGui::Separator();
            ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Remove").x - 2 * ImGui::GetStyle().FramePadding.x -
                                    ImGui::GetStyle().ItemSpacing.x);
            s.dirty |= ImGui::InputTextWithHint("##key", "Key or output name", &key);
            ImGui::SameLine();
            const bool remove = ImGui::Button("Remove");
            ImGui::SetNextItemWidth(-1);
            s.dirty |= ImGui::InputTextWithHint("##value", "Value", &value);
            ImGui::PopID();
            if (remove)
            {
                d.fields.erase(d.fields.begin() + i);
                s.dirty = true;
            }
            else
                ++i;
        }
        if (ImGui::Button("Add key or output", {-1, 0}))
        {
            d.fields.emplace_back();
            s.dirty = true;
        }
    }
}
}
MapNpcPanelAction draw_map_npc_panel(Editor &editor, MapNpcPanelState &s, Vec3 camera, bool can_edit)
{
    Id panel("npc-cover-authoring");
    MapNpcPanelAction action = MapNpcPanelAction::None;
    ImGui::TextColored({.71f, .82f, .40f, 1}, "NPC / AI authoring");
    if (draw_routes(editor, s, can_edit))
        return MapNpcPanelAction::Changed;
    if (ImGui::Button("Inspect selected entity", {-1, 0}))
    {
        if (s.dirty)
            ImGui::OpenPopup("Discard NPC draft changes?");
        else
            inspect(editor, s);
    }
    if (ImGui::BeginPopupModal("Discard NPC draft changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Replace draft values with the selected entity's settings?");
        if (ImGui::Button("Discard and inspect"))
        {
            inspect(editor, s);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep draft"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    auto &d = s.draft;
    if (s.inspected_id)
    {
        ImGui::Text("Editing entity #%llu", static_cast<unsigned long long>(s.inspected_id));
        const bool stale = s.inspected_revision != editor.revision();
        if (stale)
            ImGui::TextWrapped("The map changed. Inspect the entity again before updating it.");
        {
            Disabled disabled(stale);
            if (ImGui::Button("Select and frame entity", {-1, 0}))
            {
                const ObjectId id = s.inspected_id;
                std::string error;
                if (editor.select_many(std::span<const ObjectId>(&id, 1), error))
                    action = MapNpcPanelAction::Selected;
                else
                    s.status = error;
            }
        }
        if (ImGui::Button("Prepare a copy", {-1, 0}))
        {
            s.inspected_id = 0;
            s.inspected_revision = 0;
            if (!d.targetname.empty())
                d.targetname = suggested_name(editor, d);
            if (path_node(d.classname))
                std::erase_if(d.fields, [](const auto &pair) { return folded(pair.first) == "nodeid"; });
            s.dirty = true;
            s.status = "Copy prepared. Check the position, node IDs and connections before adding.";
        }
        help("Keep all draft properties and detach the draft from the inspected entity.");
    }
    ImGui::Separator();
    choose_class(editor, s);
    const auto *profile = find_npc_point_profile(d.classname);
    if (profile)
    {
        ImGui::TextDisabled("%s", d.classname.c_str());
        ImGui::TextWrapped("%.*s", int(profile->description.size()), profile->description.data());
        if (profile->readiness != NpcPointReadiness::PointDataExperimental)
            ImGui::TextColored({1, .72f, .30f, 1}, "AI graph required");
        ImGui::TextWrapped("%.*s", int(profile->requirements.size()), profile->requirements.data());
    }
    Id class_scope(d.classname.c_str());
    const bool goal = d.classname == "assault_assaultpoint";
    if (ImGui::CollapsingHeader("Placement", ImGuiTreeNodeFlags_DefaultOpen))
    {
        s.dirty |= text(goal ? "Target name (required)" : "Target name (optional)", "##target", d.targetname);
        s.dirty |= text("Script name (optional)", "##scriptname", d.script_name);
        s.dirty |= vector("Origin (X / Y / Z)", "origin", d.origin);
        if (ImGui::Button("Use view target", {-1, 0}))
        {
            d.origin = camera;
            s.dirty = true;
        }
        help("Use the surface under the view center or a point ahead of the camera.");
        s.dirty |= vector("Angles (pitch / yaw / roll)", "angles", d.angles);
    }
    if (goal && ImGui::CollapsingHeader("Goal behavior", ImGuiTreeNodeFlags_DefaultOpen))
    {
        s.dirty |= number("Allowed diversion radius", "##diversion", d.diversion_radius);
        s.dirty |= number("Arrival tolerance", "##arrival", d.arrival_tolerance);
        s.dirty |= ImGui::Checkbox("Face goal angles", &d.face_angles);
        s.dirty |= ImGui::Checkbox("Final destination", &d.final_destination);
    }
    if (profile)
        draw_properties(s, editor, camera);
    std::string readiness;
    const bool ready = npc_point_placement_readiness(d, readiness);
    if (!ready)
        ImGui::TextWrapped("%s", readiness.c_str());
    if (s.dirty)
        ImGui::TextDisabled("Unapplied changes");
    if (!s.inspected_id)
    {
        Disabled disabled(!can_edit || !ready);
        if (ImGui::Button("Add entity to map", {-1, 0}))
        {
            ObjectId id{};
            std::string error;
            if (place_npc_point(editor, d, editor.revision(), id, error))
            {
                s.inspected_id = id;
                s.inspected_revision = editor.revision();
                s.dirty = false;
                s.status = "Added entity to map source.";
                action = MapNpcPanelAction::Changed;
            }
            else
                s.status = error;
        }
    }
    else
    {
        Disabled disabled(!can_edit || !ready || s.inspected_revision != editor.revision());
        if (ImGui::Button("Update inspected entity", {-1, 0}))
        {
            std::string error;
            if (edit_npc_point(editor, s.inspected_id, d, s.inspected_revision, error))
            {
                s.inspected_revision = editor.revision();
                s.dirty = false;
                s.status = "Updated entity in map source.";
                action = MapNpcPanelAction::Changed;
            }
            else if (error.empty())
            {
                s.dirty = false;
                s.status = "Entity already matches the draft.";
            }
            else
                s.status = error;
        }
    }
    if (!can_edit)
        ImGui::TextWrapped("Finish the active editing gesture before changing the map.");
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    if (ImGui::CollapsingHeader("Inspect existing AI graph"))
        if (draw_map_ai_graph_inspector(s.graph_inspector, can_edit ? &editor : nullptr))
            action = MapNpcPanelAction::Changed;
    return action;
}
}
