// Graph browser and explicit document import. Source files stay read-only.
#include "modules/ReBuild/map_ai_graph_inspect_ui.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include "formats/map_npc_authoring.hpp"
#include <charconv>
#include <map>
#include <set>
#include <stdexcept>
#include "modules/ReBuild/map_panel_ui.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/core.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <thread>
namespace rsr::map
{
namespace
{
struct Job
{
    std::atomic_bool cancel{}, done{};
    AiGraphInspection result;
    std::string error;
    bool success{};
};
struct Id
{
    Id() { ImGui::PushID("ai-graph-inspection"); }
    ~Id() { ImGui::PopID(); }
};
std::filesystem::path browse()
{
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.lpstrFilter = L"AIN57 AI graph (*.ain)\0*.ain\0\0";
    dialog.lpstrDefExt = L"ain";
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
    return rsr::dialogs::open_file(&dialog) ? std::filesystem::path(path) : std::filesystem::path{};
}
std::size_t count(const AiGraphInspection &graph, const char *name)
{
    for (const auto &section : graph.readback.sections)
        if (section.name == name)
            return section.count;
    return 0;
}
// The file is never edited. Reconstruction affects a staged document only.
std::string packed_text(std::span<const std::uint8_t> bytes)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (auto c : bytes)
    {
        result.push_back(digits[c >> 4]);
        result.push_back(digits[c & 15]);
    }
    return result;
}
int graph_id(std::string_view text)
{
    int id = -1;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), id);
    return r.ec == std::errc{} && r.ptr == text.data() + text.size() && id >= 0 ? id : -1;
}
bool import_scripts(Editor &editor, const AiGraphInspection &graph, std::string &status)
{
    try
    {
        auto doc = editor.document();
        for (auto &entity : doc.entities)
            if (entity.property("classname") == ain_format().script_node_class)
                throw std::runtime_error(
                    "Map already has script nodes. Remove them first to preserve the incoming index order.");
        for (const auto &record : graph.script_nodes)
        {
            if (doc.next_id >= max_next_id)
                throw std::runtime_error("Map object IDs exhausted.");
            NpcPointDraft draft;
            draft.classname = ain_format().script_node_class;
            draft.targetname.clear();
            draft.origin = {record.position[0], record.position[1], record.position[2]};
            draft.fields = {{"script_version", std::to_string(graph.readback.compatibility)},
                            {"script_bits", std::to_string(record.raw_bits)}};
            Entity entity;
            if (!encode_npc_point(draft, doc.next_id++, entity, status))
                return false;
            doc.entities.push_back(std::move(entity));
        }
        if (!editor.apply_document(std::move(doc), status))
            return false;
        status = "Imported " + std::to_string(graph.script_nodes.size()) + " script nodes in source order.";
        return true;
    }
    catch (const std::exception &e)
    {
        status = e.what();
        return false;
    }
}
bool import_paths(Editor &editor, const AiGraphInspection &graph, std::span<const unsigned> indices, bool filtered,
                  unsigned hull, bool require_movement, std::string &status)
{
    try
    {
        const auto &source = editor.document();
        std::map<int, std::size_t> existing;
        std::map<std::string, std::vector<int>> by_record;
        std::set<std::pair<int, int>> pairs;
        std::set<int> reserved, claimed;
        std::size_t total_nodes = 0;
        auto edge = [](int a, int b) {
            return std::pair{std::min(a, b), std::max(a, b)};
        };
        for (std::size_t i = 0; i < source.entities.size(); ++i)
        {
            const auto &entity = source.entities[i];
            std::string cls = entity.property("classname");
            for (auto &c : cls)
                if (c >= 'A' && c <= 'Z')
                    c = char(c + ('a' - 'A'));
            const auto *profile = ai_graph_point_profile(cls);
            if (profile && profile->node)
            {
                ++total_nodes;
                int id = graph_id(entity.property("nodeid"));
                if (id < 0)
                    continue;
                if (!existing.emplace(id, i).second)
                    throw std::runtime_error("Resolve duplicate map node ID " + std::to_string(id) +
                                             " before importing.");
                reserved.insert(id);
                auto packed = entity.property("rb_ain_node");
                if (!packed.empty())
                    by_record[packed].push_back(id);
            }
            else if (cls == ai_graph_schema.link)
            {
                int a = graph_id(entity.property("startnode")), b = graph_id(entity.property("endnode"));
                if (a >= 0)
                    reserved.insert(a);
                if (b >= 0)
                    reserved.insert(b);
                if (a >= 0 && b >= 0)
                    pairs.insert(edge(a, b));
            }
        }
        std::vector<int> ids(graph.path_nodes.size(), -1);
        std::vector<bool> included(graph.path_nodes.size(), !filtered);
        if (filtered)
            for (auto i : indices)
                included[i] = true;
        // Reserve every usable source ID before assigning replacements to collisions.
        std::set<int> preferred;
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (included[i] && graph.path_nodes[i].editor_id >= 0)
                preferred.insert(graph.path_nodes[i].editor_id);
        int automatic = 1;
        std::size_t added = 0, reused = 0, remapped = 0, linked = 0, skipped = 0;
        std::vector<Entity> additions;
        auto append = [&](const NpcPointDraft &draft) {
            if (additions.size() >= max_next_id - source.next_id)
                throw std::runtime_error("Map object IDs exhausted.");
            Entity point;
            std::string error;
            if (!encode_npc_point(draft, source.next_id + additions.size(), point, error))
                throw std::runtime_error(error);
            additions.push_back(std::move(point));
        };
        auto position = [](const AiInspectPathNode &n) {
            return Vec3{n.position[0], n.position[1], n.position[2]};
        };
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            if (!included[i])
                continue;
            const auto &n = graph.path_nodes[i];
            const char *cls = n.raw_type == 2   ? "info_node"
                              : n.raw_type == 3 ? "info_node_air"
                              : n.raw_type == 4 ? "info_node_climb"
                                                : nullptr;
            if (!cls)
                throw std::runtime_error("Node " + std::to_string(i) + " has unsupported type " +
                                         std::to_string(n.raw_type) +
                                         ". Filter to a supported node type before importing.");
            const auto raw = packed_text(n.packed);
            int id = n.editor_id;
            // Re-importing the same file should not duplicate nodes remapped on the first pass.
            if (auto it = by_record.find(raw); it != by_record.end())
            {
                auto &candidates = it->second;
                if (auto match = std::find(candidates.begin(), candidates.end(), id); match != candidates.end())
                    std::iter_swap(match, candidates.end() - 1);
                while (!candidates.empty() && claimed.contains(candidates.back()))
                    candidates.pop_back();
                if (!candidates.empty())
                {
                    ids[i] = candidates.back();
                    claimed.insert(ids[i]);
                    candidates.pop_back();
                    ++reused;
                    continue;
                }
            }
            if (id < 0 || reserved.contains(id))
            {
                while (reserved.contains(automatic) || preferred.contains(automatic))
                    ++automatic;
                id = automatic++;
                ++remapped;
            }
            ++total_nodes;
            ids[i] = id;
            reserved.insert(id);
            claimed.insert(id);
            NpcPointDraft draft;
            draft.classname = cls;
            draft.targetname.clear();
            draft.origin = position(n);
            draft.angles.y = std::abs(n.yaw) <= 360 ? n.yaw : std::remainder(double(n.yaw), 360.);
            draft.fields = {{"nodeid", std::to_string(id)}, {"rb_ain_node", raw}};
            append(draft);
            ++added;
        }
        for (const auto &link : graph.path_links)
        {
            int a = ids[link.from], b = ids[link.to];
            if (a < 0 || b < 0 || (filtered && require_movement && !link.raw_movement[hull]))
                continue;
            if (!pairs.insert(edge(a, b)).second)
            {
                ++skipped;
                continue;
            }
            NpcPointDraft draft;
            draft.classname = std::string(ai_graph_schema.link);
            draft.targetname.clear();
            draft.origin = (position(graph.path_nodes[link.from]) + position(graph.path_nodes[link.to])) * .5;
            draft.fields = {{"startnode", std::to_string(a)},
                            {"endnode", std::to_string(b)},
                            {"rb_ain_link", packed_text(link.packed)}};
            append(draft);
            ++linked;
        }
        if (additions.empty())
        {
            status = "No new nodes or links to import.";
            return false;
        }
        auto summary = "Imported " + std::to_string(added) + " nodes and " + std::to_string(linked) +
                       " links. Reused " + std::to_string(reused) + " nodes, remapped " + std::to_string(remapped) +
                       " IDs and skipped " + std::to_string(skipped) + " duplicate links.";
        Document next = source;
        next.entities.reserve(next.entities.size() + additions.size());
        for (auto &point : additions)
            next.entities.push_back(std::move(point));
        next.next_id += additions.size();
        if (!editor.apply_document(std::move(next), status))
            return false;
        status = std::move(summary);
        return true;
    }
    catch (const std::exception &e)
    {
        status = std::string("Import failed. ") + e.what();
        return false;
    }
}
}
struct MapAiGraphInspectorState::Impl
{
    std::string path, status;
    std::shared_ptr<const AiGraphInspection> graph;
    std::shared_ptr<Job> job;
    std::thread worker;
    AiGraphInspectionOverlay settings;
    bool elevation{}, fit{true}, script_index_dirty{true};
    double center_x{}, center_y{}, units_per_pixel{1};
    std::vector<std::uint32_t> script_indices;
    int selected_kind{-1}, node_filter{-1}, jump_index{}, trace_start{-1};
    std::size_t selected_index{};
    bool topology_dirty{true}, route_dirty{true}, isolated_only{};
    std::array<unsigned, 256> types{};
    std::vector<std::vector<unsigned>> adjacency;
    std::vector<unsigned> visible_nodes, visible_links, route;
    static const char *type_name(unsigned type)
    {
        // r5sdk ai_node.h marks the legacy enum unconfirmed. Keep raw values visible.
        constexpr const char *names[]{"Any?", "Deleted?", "Ground", "Air", "Climb", "Water?"};
        return type < 6 ? names[type] : "Unknown";
    }
    static ImU32 type_color(unsigned type)
    {
        constexpr ImU32 colors[]{IM_COL32(203, 213, 225, 255), IM_COL32(252, 125, 125, 255),
                                 IM_COL32(110, 220, 140, 255), IM_COL32(87, 233, 238, 255),
                                 IM_COL32(237, 173, 255, 255), IM_COL32(122, 140, 255, 255)};
        return type < 6 ? colors[type] : IM_COL32(255, 215, 151, 255);
    }
    void select_node(std::size_t index, bool center)
    {
        selected_kind = 0;
        selected_index = index;
        jump_index = int(index);
        route_dirty = true;
        const auto &node = graph->path_nodes[index];
        if (center)
        {
            center_x = node.position[0];
            center_y = elevation ? double(node.position[2]) + node.hull_offsets[settings.hull] : node.position[1];
            fit = false;
            settings.path_nodes = true;
        }
    }
    void rebuild_topology()
    {
        // Filter before sampling so rare types and sparse movement masks stay visible.
        types.fill(0);
        adjacency.clear();
        adjacency.resize(graph->path_nodes.size());
        visible_nodes.clear();
        visible_links.clear();
        for (unsigned i = 0; i < graph->path_links.size(); ++i)
        {
            const auto &link = graph->path_links[i];
            if (settings.nonzero_link_byte && !link.raw_movement[settings.hull])
                continue;
            adjacency[link.from].push_back(i);
            adjacency[link.to].push_back(i);
            if (node_filter < 0 || graph->path_nodes[link.from].raw_type == node_filter ||
                graph->path_nodes[link.to].raw_type == node_filter)
                visible_links.push_back(i);
        }
        for (unsigned i = 0; i < graph->path_nodes.size(); ++i)
        {
            const auto type = graph->path_nodes[i].raw_type;
            ++types[type];
            if ((node_filter < 0 || type == node_filter) && (!isolated_only || adjacency[i].empty()))
                visible_nodes.push_back(i);
        }
        if (isolated_only)
            visible_links.clear();
        topology_dirty = false;
        route_dirty = true;
    }
    void trace()
    {
        route.clear();
        route_dirty = false;
        if (trace_start < 0 || selected_kind != 0)
            return;
        // AIN endpoints encode adjacency. This is a minimum-hop trace, not a movement simulation.
        const unsigned start = unsigned(trace_start), goal = unsigned(selected_index);
        std::vector<unsigned> parent(adjacency.size(), unsigned(adjacency.size())), queue { start };
        parent[start] = start;
        for (std::size_t i = 0; i < queue.size() && parent[goal] == adjacency.size(); ++i)
        {
            const unsigned node = queue[i];
            for (const auto edge : adjacency[node])
            {
                const auto &link = graph->path_links[edge];
                const unsigned next = link.from == node ? link.to : link.from;
                if (parent[next] != adjacency.size())
                    continue;
                parent[next] = node;
                queue.push_back(next);
            }
        }
        if (parent[goal] != adjacency.size())
        {
            for (auto node = goal; node != start; node = parent[node])
                route.push_back(node);
            route.push_back(start);
            std::reverse(route.begin(), route.end());
        }
    }
    ~Impl()
    {
        if (job)
            job->cancel.store(true, std::memory_order_relaxed);
        if (worker.joinable())
            worker.join();
    }
    void poll()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return;
        if (worker.joinable())
            worker.join();
        if (job->success && !job->cancel.load(std::memory_order_relaxed))
        {
            graph = std::make_shared<const AiGraphInspection>(std::move(job->result));
            fit = true;
            script_index_dirty = true;
            selected_kind = -1;
            node_filter = -1;
            trace_start = -1;
            jump_index = 0;
            isolated_only = false;
            topology_dirty = true;
            status = "Graph loaded. Choose Import into map to add editable path nodes and links.";
        }
        else
            status = job->cancel.load(std::memory_order_relaxed) ? "Inspection cancelled; previous graph retained."
                                                                 : "Inspection refused: " + job->error;
        job.reset();
    }
    void load()
    {
        if (job)
            return;
        const auto source = path_utf8(path);
        auto next = std::make_shared<Job>();
        worker = std::thread([next, source] {
            try
            {
                AiGraphInspectionOptions options;
                options.cancel = &next->cancel;
                next->success = load_ai_graph_inspection(source, next->result, next->error, options);
            }
            catch (const std::exception &e)
            {
                next->error = e.what();
            }
            catch (...)
            {
                next->error = "Unexpected AI inspection worker failure";
            }
            next->done.store(true, std::memory_order_release);
        });
        job = std::move(next);
        status = "Reading and checking AIN in the background...";
    }
    bool overlay{};
};
MapAiGraphInspectorState::MapAiGraphInspectorState() : impl(std::make_unique<Impl>()) {}
MapAiGraphInspectorState::~MapAiGraphInspectorState() = default;
MapAiGraphInspectorState::MapAiGraphInspectorState(MapAiGraphInspectorState &&) noexcept = default;
MapAiGraphInspectorState &MapAiGraphInspectorState::operator=(MapAiGraphInspectorState &&) noexcept = default;
AiGraphInspectionOverlay map_ai_graph_inspection_overlay(const MapAiGraphInspectorState &state)
{
    if (!state.impl || !state.impl->overlay || !state.impl->graph)
        return {};
    auto result = state.impl->settings;
    result.graph = state.impl->graph;
    return result;
}
bool draw_map_ai_graph_inspector(MapAiGraphInspectorState &state, Editor *editor)
{
    bool changed = false;
    if (!state.impl)
        state.impl = std::make_unique<MapAiGraphInspectorState::Impl>();
    auto &s = *state.impl;
    Id id;
    panel_ui::Accent accent(panel_ui::nav);
    s.poll();
    ImGui::TextColored(panel_ui::nav, "AI graph inspector");
    (void)0;
    ImGui::BeginDisabled(bool(s.job));
    ImGui::TextUnformatted("AIN graph file");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##ain-source", &s.path);
    if (ImGui::Button("Browse AI graph...", {-1, 0}))
    {
        const auto path = browse();
        if (!path.empty())
            s.path = path_text(path);
    }
    const bool start = ImGui::Button("Load graph for inspection", {-1, 0});
    ImGui::EndDisabled();
    if (start)
    {
        try
        {
            s.load();
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    }
    if (s.job && ImGui::Button("Cancel graph inspection", {-1, 0}))
        s.job->cancel.store(true, std::memory_order_relaxed);
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    if (!s.graph)
        return false;
    const auto &graph = *s.graph;
    ImGui::Separator();
    ImGui::TextWrapped("%zu legacy nodes / %zu links / %zu script nodes / %zu hints", graph.path_nodes.size(),
                       graph.path_links.size(), graph.script_nodes.size(), graph.raw_hints.size());
    ImGui::TextWrapped("Script revision %d / map revision %u", graph.readback.compatibility,
                       graph.readback.map_revision);
    ImGui::Checkbox("Show graph overlay in scene", &s.overlay);
    (void)0;
    if (ImGui::CollapsingHeader("Graph layers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Legacy path nodes", &s.settings.path_nodes);
        ImGui::Checkbox("Legacy path links", &s.settings.path_links);
        ImGui::Checkbox("Script analysis nodes", &s.settings.script_nodes);
        ImGui::Checkbox("Cluster markers", &s.settings.clusters);
        int hull = int(s.settings.hull);
        ImGui::TextUnformatted("Raw hull slot");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##ain-hull", &hull, 0, 4))
        {
            s.settings.hull = unsigned(hull);
            s.fit = true;
            s.topology_dirty = true;
        }
        if (ImGui::Checkbox("Links with nonzero raw hull byte only", &s.settings.nonzero_link_byte))
            s.topology_dirty = true;
        (void)0;
        int bit = s.settings.script_bit;
        ImGui::TextUnformatted("Script raw-bit filter (-1 = all)");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##ain-bit", &bit, -1, 63))
        {
            s.settings.script_bit = bit;
            s.script_index_dirty = true;
        }
        if (bit >= 0)
            ImGui::TextWrapped("Bit %d: %zu script nodes", bit,
                               graph.script_bit_counts[unsigned(bit)]);
    }
    if (s.script_index_dirty)
    {
        s.script_indices.clear();
        s.script_indices.reserve(graph.script_nodes.size());
        for (std::size_t i = 0; i < graph.script_nodes.size(); ++i)
            if (s.settings.script_bit < 0 || ((graph.script_nodes[i].raw_bits >> unsigned(s.settings.script_bit)) & 1))
                s.script_indices.push_back(std::uint32_t(i));
        s.script_index_dirty = false;
    }
    if (s.topology_dirty)
        s.rebuild_topology();
    if (!graph.path_nodes.empty())
    {
        if (ImGui::CollapsingHeader("Path node browser", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped("Chart filter. Names with ? are tentative SDK labels.");
            auto label = [&](unsigned type) {
                return std::to_string(type) + "  " + s.type_name(type) + "  (" + std::to_string(s.types[type]) + ")";
            };
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##node-type",
                                  s.node_filter < 0 ? "All path node types" : label(unsigned(s.node_filter)).c_str()))
            {
                if (ImGui::Selectable("All path node types", s.node_filter < 0))
                {
                    s.node_filter = -1;
                    s.topology_dirty = true;
                }
                for (unsigned type = 0; type < s.types.size(); ++type)
                    if (s.types[type])
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, s.type_color(type));
                        if (ImGui::Selectable(label(type).c_str(), s.node_filter == int(type)))
                        {
                            s.node_filter = int(type);
                            s.topology_dirty = true;
                        }
                        ImGui::PopStyleColor();
                    }
                ImGui::EndCombo();
            }
            if (ImGui::Checkbox("Only nodes without matching links", &s.isolated_only))
                s.topology_dirty = true;
            if (s.topology_dirty)
                s.rebuild_topology();
            ImGui::TextWrapped("%zu matching nodes / %zu incident links", s.visible_nodes.size(),
                               s.visible_links.size());
            ImGui::TextUnformatted("Path node index");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputInt("##node-index", &s.jump_index);
            s.jump_index = std::clamp(s.jump_index, 0, int(graph.path_nodes.size()) - 1);
            if (ImGui::Button("Center on index", {-1, 0}))
                s.select_node(unsigned(s.jump_index), true);
            if (!s.visible_nodes.empty() && ImGui::Button("Next matching node", {-1, 0}))
            {
                auto it = s.selected_kind == 0 ? std::upper_bound(s.visible_nodes.begin(), s.visible_nodes.end(),
                                                                  unsigned(s.selected_index))
                                               : s.visible_nodes.begin();
                s.select_node(it == s.visible_nodes.end() ? s.visible_nodes.front() : *it, true);
            }
        }
        if (ImGui::CollapsingHeader("Import into map"))
        {
            (void)0;
            (void)0;
            ImGui::BeginDisabled(!editor || bool(s.job));
            if (!graph.script_nodes.empty() && ImGui::Button("Import script nodes and version", {-1, 0}) && editor)
                changed = import_scripts(*editor, graph, s.status);
            if (ImGui::Button("Import all path nodes and links", {-1, 0}) && editor)
                changed = import_paths(*editor, graph, {}, false, s.settings.hull, false, s.status);
            ImGui::BeginDisabled(s.visible_nodes.empty());
            if (ImGui::Button("Import matching nodes and links", {-1, 0}) && editor)
                changed = import_paths(*editor, graph, s.visible_nodes, true, s.settings.hull,
                                       s.settings.nonzero_link_byte, s.status);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }
        if (s.selected_kind == 0 && ImGui::Button("Start trace at selection", {-1, 0}))
        {
            s.trace_start = int(s.selected_index);
            s.route_dirty = true;
        }
        if (s.trace_start >= 0)
        {
            if (ImGui::Button("Clear trace", {-1, 0}))
            {
                s.trace_start = -1;
                s.route_dirty = true;
            }
            else
                ImGui::TextWrapped(
                    "From node %d, select a destination. Trace follows undirected links using the hull filter, across "
                    "all node types. It does not check collision or movement.",
                    s.trace_start);
        }
    }
    if (s.route_dirty)
        s.trace();
    if (s.trace_start >= 0 && s.selected_kind == 0)
    {
        if (s.route.empty())
            ImGui::TextWrapped("No matching link chain to %zu.", s.selected_index);
        else
            ImGui::TextWrapped("%d to %zu in %zu hops", s.trace_start, s.selected_index, s.route.size() - 1);
    }
    bool elevation = s.elevation;
    if (ImGui::Checkbox("Side elevation (X / Z)", &elevation))
    {
        s.elevation = elevation;
        s.fit = true;
    }
    if (ImGui::Button("Fit graph", {-1, 0}))
        s.fit = true;
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), height = std::clamp(width, .01f, 420.f);
    const ImVec2 origin = ImGui::GetCursorScreenPos(), extent{width, height};
    if (s.fit)
    {
        double low_x = std::numeric_limits<double>::infinity(), low_y = low_x, high_x = -low_x, high_y = -low_x;
        auto add = [&](std::array<float, 3> point, double z = 0) {
            const double x = point[0], y = s.elevation ? double(point[2]) + z : point[1];
            low_x = std::min(low_x, x);
            high_x = std::max(high_x, x);
            low_y = std::min(low_y, y);
            high_y = std::max(high_y, y);
        };
        for (const auto &n : graph.path_nodes)
            add(n.position, n.hull_offsets[s.settings.hull]);
        for (const auto &n : graph.script_nodes)
            add(n.position);
        for (const auto &n : graph.clusters)
            add(n.position);
        if (std::isfinite(low_x))
        {
            s.center_x = std::midpoint(low_x, high_x);
            s.center_y = std::midpoint(low_y, high_y);
            s.units_per_pixel = std::max(
                {1., (high_x - low_x) / std::max(1.f, width - 20), (high_y - low_y) / std::max(1.f, height - 20)});
        }
        else
        {
            s.center_x = s.center_y = 0;
            s.units_per_pixel = 1;
        }
        s.fit = false;
    }
    ImGui::InvisibleButton("##ain-canvas", extent,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hover = ImGui::IsItemHovered();
    const auto &io = ImGui::GetIO();
    if (hover)
    {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            s.center_x -= io.MouseDelta.x * s.units_per_pixel;
            s.center_y += io.MouseDelta.y * s.units_per_pixel;
        }
        if (io.MouseWheel != 0)
            s.units_per_pixel = std::clamp(s.units_per_pixel * std::pow(1.2, -io.MouseWheel), 1e-4, 1e9);
    }
    auto project = [&](std::array<float, 3> point, double z = 0) {
        const double x = (double(point[0]) - s.center_x) / s.units_per_pixel,
                     y = ((s.elevation ? double(point[2]) + z : double(point[1])) - s.center_y) / s.units_per_pixel;
        return ImVec2{origin.x + width * .5f + float(std::clamp(x, -1e6, 1e6)),
                      origin.y + height * .5f - float(std::clamp(y, -1e6, 1e6))};
    };
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, {origin.x + width, origin.y + height}, IM_COL32(18, 26, 34, 255));
    draw->PushClipRect(origin, {origin.x + width, origin.y + height}, true);
    float nearest = 64;
    int nearest_kind = -1;
    std::size_t nearest_index = 0;
    auto marker = [&](std::array<float, 3> position, double offset, ImU32 color, int kind, std::size_t index) {
        const auto p = project(position, offset);
        draw->AddCircleFilled(p, kind == 0 ? 2.5f : 2.f, color, 6);
        if (s.selected_kind == kind && s.selected_index == index)
            draw->AddCircle(p, 6, IM_COL32(255, 235, 140, 255), 12, 2);
        if (hover)
        {
            const float dx = p.x - io.MousePos.x, dy = p.y - io.MousePos.y, d = dx * dx + dy * dy;
            if (d < nearest)
            {
                nearest = d;
                nearest_kind = kind;
                nearest_index = index;
            }
        }
    };
    auto node_xy = [&](std::size_t index) {
        const auto &node = graph.path_nodes[index];
        return project(node.position, node.hull_offsets[s.settings.hull]);
    };
    if (s.settings.path_links)
    {
        const auto step = std::max<std::size_t>(1, (s.visible_links.size() + 8191) / 8192);
        for (std::size_t i = 0; i < s.visible_links.size(); i += step)
        {
            const auto &link = graph.path_links[s.visible_links[i]];
            const bool incident =
                s.selected_kind == 0 && (link.from == s.selected_index || link.to == s.selected_index);
            draw->AddLine(node_xy(link.from), node_xy(link.to),
                          incident                             ? IM_COL32(255, 215, 120, 240)
                          : link.raw_movement[s.settings.hull] ? IM_COL32(85, 145, 185, 170)
                                                               : IM_COL32(110, 110, 110, 100),
                          incident ? 2.f : 1.f);
        }
        for (std::size_t i = 1; i < s.route.size(); ++i)
            draw->AddLine(node_xy(s.route[i - 1]), node_xy(s.route[i]), IM_COL32(255, 131, 75, 255), 3.f);
        if (s.trace_start >= 0)
            draw->AddCircle(node_xy(unsigned(s.trace_start)), 8, IM_COL32(255, 131, 75, 255), 12, 2.f);
    }
    if (s.settings.path_nodes)
    {
        auto paint = [&](std::size_t index) {
            const auto &node = graph.path_nodes[index];
            marker(node.position, node.hull_offsets[s.settings.hull], s.type_color(node.raw_type), 0, index);
        };
        const auto step = std::max<std::size_t>(1, (s.visible_nodes.size() + 4095) / 4096);
        for (std::size_t i = 0; i < s.visible_nodes.size(); i += step)
            if (s.selected_kind != 0 || s.selected_index != s.visible_nodes[i])
                paint(s.visible_nodes[i]);
        if (s.selected_kind == 0)
            paint(s.selected_index);
    }
    if (s.settings.script_nodes)
    {
        const auto step = std::max<std::size_t>(1, (s.script_indices.size() + 4095) / 4096);
        for (std::size_t i = 0; i < s.script_indices.size(); i += step)
        {
            const auto index = s.script_indices[i];
            marker(graph.script_nodes[index].position, 0, IM_COL32(100, 185, 250, 220), 1, index);
        }
    }
    if (s.settings.clusters)
    {
        const auto step = std::max<std::size_t>(1, (graph.clusters.size() + 4095) / 4096);
        for (std::size_t i = 0; i < graph.clusters.size(); i += step)
            marker(graph.clusters[i].position, 0, IM_COL32(230, 155, 90, 255), 2, i);
    }
    draw->PopClipRect();
    draw->AddRect(origin, {origin.x + width, origin.y + height}, IM_COL32(85, 110, 130, 255));
    if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (nearest_kind == 0)
            s.select_node(nearest_index, false);
        else
        {
            s.selected_kind = nearest_kind;
            s.selected_index = nearest_index;
            s.route_dirty = true;
        }
    }
    if (hover && nearest_kind == 0)
    {
        const auto &node = graph.path_nodes[nearest_index];
        ImGui::SetTooltip("Node %zu  /  %u %s  /  %zu matching links", nearest_index, unsigned(node.raw_type),
                          s.type_name(node.raw_type), s.adjacency[nearest_index].size());
    }
    (void)0;
    if (s.selected_kind == 0 && s.selected_index < graph.path_nodes.size())
    {
        const auto &n = graph.path_nodes[s.selected_index];
        ImGui::TextWrapped("Node %zu / editor ID %d / type %u %s", s.selected_index, n.editor_id, unsigned(n.raw_type),
                           s.type_name(n.raw_type));
        ImGui::TextWrapped("XYZ %.3f, %.3f, %.3f / yaw %.3f", n.position[0], n.position[1], n.position[2], n.yaw);
        ImGui::TextWrapped("Raw info 0x%08X / hull %u offset %.3f", unsigned(n.raw_info), s.settings.hull,
                           n.hull_offsets[s.settings.hull]);
        const auto &links = s.adjacency[s.selected_index];
        ImGui::TextWrapped("%zu matching links. Select a row to center on its neighbor.", links.size());
        int next = -1;
        if (!links.empty())
        {
            if (ImGui::BeginChild(
                    "##ain-neighbors",
                    ImVec2(0,
                           ImGui::GetTextLineHeightWithSpacing() * float(std::min<std::size_t>(8, links.size())) + 6),
                    0, ImGuiWindowFlags_HorizontalScrollbar))
            {
                ImGuiListClipper clipper;
                clipper.Begin(int(links.size()));
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        const auto &link = graph.path_links[links[i]];
                        const unsigned other = link.from == s.selected_index ? link.to : link.from;
                        const auto &m = link.raw_movement;
                        std::string label = "#" + std::to_string(other) + "   hull " + std::to_string(s.settings.hull) +
                                            " = " + std::to_string(m[s.settings.hull]) + "   /   " +
                                            std::to_string(link.from) + " -> " + std::to_string(link.to) + "   raw " +
                                            std::to_string(link.raw_byte) + "   /";
                        for (auto byte : m)
                            label += " " + std::to_string(byte);
                        ImGui::PushID(i);
                        if (ImGui::Selectable(label.c_str()))
                            next = int(other);
                        ImGui::PopID();
                    }
            }
            ImGui::EndChild();
        }
        if (next >= 0)
            s.select_node(unsigned(next), true);
    }
    if (s.selected_kind == 1 && s.selected_index < graph.script_nodes.size())
    {
        const auto &n = graph.script_nodes[s.selected_index];
        ImGui::TextWrapped("Script node %zu / XYZ %.3f, %.3f, %.3f", s.selected_index, n.position[0], n.position[1],
                           n.position[2]);
        ImGui::TextWrapped("Uninterpreted data: 0x%s", hex64(n.raw_bits).c_str());
    }
    if (s.selected_kind == 2 && s.selected_index < graph.clusters.size())
    {
        const auto &n = graph.clusters[s.selected_index];
        ImGui::TextWrapped("Cluster array index %zu / explicit ID %d", s.selected_index, n.id);
        ImGui::TextWrapped("XYZ %.3f, %.3f, %.3f / raw %u, %u / opaque lists %zu, %zu", n.position[0], n.position[1],
                           n.position[2], unsigned(n.raw_byte), unsigned(n.raw_trailing), n.first_refs, n.second_refs);
    }
    if (!graph.has_positions)
        ImGui::TextWrapped(
            "This graph contains no positions to plot. Manual-cover hint entries do not contain coordinates; their "
            "points are stored in map entity data.");
    if (ImGui::CollapsingHeader("Hull and section metadata"))
    {
        for (unsigned i = 0; i < 5; ++i)
        {
            const auto &h = graph.hulls[i];
            ImGui::TextWrapped("Hull %u: %d zones, %zu of %u bits set (%u words)", i, h.zones,
                               h.set_bits, unsigned(h.bits), unsigned(h.words));
        }
        ImGui::TextWrapped("%zu traverses, %zu cluster links",
                           count(graph, "traverses"), count(graph, "cluster_links"));
        if (ImGui::BeginTable("##ain-sections", 3,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Section");
            ImGui::TableSetupColumn("Count");
            ImGui::TableSetupColumn("Bytes");
            ImGui::TableHeadersRow();
            for (const auto &section : graph.readback.sections)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", section.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu", section.count);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", section.bytes);
            }
            ImGui::EndTable();
        }
    }
    if (ImGui::CollapsingHeader("Source identity and CRCs"))
    {
        ImGui::TextWrapped("%s", graph.source_path.c_str());
        ImGui::TextWrapped("SHA-256: %s", graph.source_sha256.c_str());
        ImGui::TextWrapped("Map entity CRC: %u", graph.readback.map_files_crc);
        if (graph.readback.navmesh_crc)
            ImGui::TextWrapped("Recorded Large NavMesh CRC: %u", *graph.readback.navmesh_crc);
        else
            ImGui::TextWrapped("Large NavMesh CRC footer absent.");
        ImGui::TextWrapped(
            "%zu bytes / %.2f MiB retained. CRCs are recorded values, not verified against the current map. No "
            "engine-ready or gameplay claim.",
            graph.readback.bytes, graph.retained_bytes / (1024. * 1024.));
    }
    return changed;
}
}
