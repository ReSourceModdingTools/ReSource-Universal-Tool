// Original asynchronous proposal/review/apply workflow, not a native AI bake.
#include "modules/ReBuild/map_cover_candidates_ui.hpp"
#include "foundation/map_parallel.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "engine/ui_kit.hpp"
#include <thread>
#include <climits>
#include <cmath>
#include <cstdio>
#include <set>
#include <unordered_set>
#include <algorithm>
namespace rsr::map
{
namespace
{
struct Job
{
    std::atomic_bool cancel{}, done{};
    CoverCandidateResult result;
    std::string error;
    bool success{};
    std::uint64_t revision{};
};
std::vector<ObjectId> floor_scope(const Editor &e)
{
    std::set<ObjectId> result;
    const std::unordered_set<ObjectId> wanted(e.selection().begin(), e.selection().end());
    if (wanted.empty())
        return {};
    for (const auto &t : e.document().terrains)
        if (wanted.contains(t.id) && t.kind == TerrainMeshKind::Surface)
            result.insert(t.id);
    for (const auto &entity : e.document().entities)
    {
        if (wanted.contains(entity.id) && entity.property("classname") == "worldspawn")
            for (const auto &b : entity.brushes)
                result.insert(b.id);
        for (const auto &b : entity.brushes)
            if (wanted.contains(b.id))
                result.insert(b.id);
    }
    return {result.begin(), result.end()};
}
}
struct MapCoverCandidatePanelState::Impl
{
    CoverCandidateOptions options;
    bool selected_only = true, show = true, flip{}, auto_place{};
    std::string status;
    std::shared_ptr<Job> job;
    rsr::map::Worker worker;
    std::shared_ptr<const CoverCandidateResult> result;
    std::vector<std::uint8_t> included;
    std::uint64_t revision{};
    ~Impl()
    {
        if (job)
            job->cancel = true;
        if (worker.joinable())
            worker.join();
    }
    void poll()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return;
        if (worker.joinable())
            worker.join();
        if (job->success && !job->cancel.load())
        {
            result = std::make_shared<const CoverCandidateResult>(std::move(job->result));
            included.assign(result->candidates.size(), 1);
            revision = job->revision;
            status.clear();
        }
        else
        {
            status = job->cancel.load() ? std::string{} : job->error;
            auto_place = false;
        }
        job.reset();
    }
    void start(const Editor &editor)
    {
        if (job)
            return;
        std::string error;
        if (!admit_cover_candidate_source(editor.document(), options.memory_budget, error))
        {
            status = error;
            return;
        }
        auto settings = options;
        if (selected_only)
        {
            settings.floor_objects = floor_scope(editor);
            if (settings.floor_objects.empty())
            {
                status = "Select a SOLID floor brush or Surface terrain layer first, or disable Selected floors only.";
                return;
            }
        }
        auto document = editor.document();
        auto next = std::make_shared<Job>();
        next->revision = editor.revision();
        worker = rsr::map::Worker([next, document = std::move(document), settings]() mutable {
            try
            {
                settings.cancel = &next->cancel;
                next->success = generate_cover_candidates(document, settings, next->result, next->error);
            }
            catch (const std::exception &e)
            {
                next->error = e.what();
            }
            catch (...)
            {
                next->error = "Unexpected cover analysis failure";
            }
            next->done.store(true, std::memory_order_release);
        });
        job = std::move(next);
        status.clear();
    }
};
MapCoverCandidatePanelState::MapCoverCandidatePanelState() : impl(std::make_unique<Impl>()) {}
MapCoverCandidatePanelState::~MapCoverCandidatePanelState() = default;
MapCoverCandidatePanelState::MapCoverCandidatePanelState(MapCoverCandidatePanelState &&) noexcept = default;
MapCoverCandidatePanelState &MapCoverCandidatePanelState::operator=(MapCoverCandidatePanelState &&) noexcept = default;
CoverCandidateOverlay map_cover_candidate_overlay(const MapCoverCandidatePanelState &state)
{
    if (!state.impl || !state.impl->show || !state.impl->result)
        return {};
    const auto &s = *state.impl;
    return {s.result, s.included, s.revision, s.flip};
}
// One button: generate cover along walls (selected floors, or every floor) and add it in one undo.
bool draw_map_cover_candidate_panel(Editor &editor, MapCoverCandidatePanelState &state, bool can_edit)
{
    if (!state.impl)
        state.impl = std::make_unique<MapCoverCandidatePanelState::Impl>();
    auto &s = *state.impl;
    s.poll();
    ImGui::PushID("cover-generator");
    struct Pop
    {
        ~Pop() { ImGui::PopID(); }
    } pop;
    bool changed = false;
    if (s.result && s.revision != editor.revision())
    {
        s.result.reset();
        s.included.clear();
        s.auto_place = false;
    }
    if (s.result && s.auto_place)
    {
        s.auto_place = false;
        std::vector<ObjectId> ids;
        std::string error;
        if (s.result->candidates.empty())
            s.status = "No open wall spots found";
        else if (can_edit && place_cover_candidates(editor, s.result->candidates, s.revision, ids, error))
        {
            editor.select_many(ids, error);
            s.status = std::to_string(ids.size()) + " cover points added";
            changed = true;
        }
        else
            s.status = error;
        s.result.reset();
        s.included.clear();
    }
    if (s.job)
    {
        if (ImGui::Button("Cancel", {-1, 0}))
            s.job->cancel = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Stop generating cover");
    }
    else
    {
        ImGui::BeginDisabled(!can_edit);
        if (ImGui::Button("Generate cover", {-1, 0}))
        {
            s.selected_only = !floor_scope(editor).empty();
            s.auto_place = true;
            s.start(editor);
            if (!s.job)
                s.auto_place = false;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Add cover along walls");
        ImGui::EndDisabled();
    }
    if (!s.status.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", s.status.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushID("cover-advanced");
    const bool advanced = rsr::ui::section_header("Advanced", -1, false);
    ImGui::PopID();
    if (advanced)
    {
        ImGui::BeginDisabled(bool(s.job));
        auto number = [](const char *label, const char *id, double &v, double lo, double hi, const char *tip) {
            rsr::ui::prop_label(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::DragScalar(id, ImGuiDataType_Double, &v, .5f, &lo, &hi, "%.0f u", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tip);
        };
        number("Spacing", "##cover-spacing", s.options.spacing, 1, 4096, "Distance between tested spots");
        number("Body radius", "##cover-radius", s.options.radius, 1, 256, "Space a character needs");
        number("Wall reach", "##cover-reach", s.options.wall_reach, 1, 1024, "How far a wall may be from the spot");
        int limit = int(std::min<std::size_t>(s.options.candidate_limit, std::size_t(INT_MAX)));
        rsr::ui::prop_label("Max points");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::DragInt("##cover-limit", &limit, 1, 0, INT_MAX, limit ? "%d" : "Auto", ImGuiSliderFlags_AlwaysClamp))
            s.options.candidate_limit = std::size_t(limit);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Most cover points added by one run");
        ImGui::EndDisabled();
    }
    return changed;
}
}
