// Adapts our authored Alpha DrawPakScriptSearch/DrawScriptSearch controls and
// virtualized results. Uses the existing decoded-script search implementation.
#include "formats/imgui_script_search.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/script_search.hpp"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <atomic>
#include <thread>
#include <mutex>
#include "engine/gui_actions.hpp"
namespace rsr
{
struct ImGuiScriptSearchPanel::Impl
{
    bool opened = false, busy = false, sensitive = false, request_focus = false;
    int workers = 0, maximum = 100000;
    std::string query, error;
    std::size_t package = SIZE_MAX, selected = SIZE_MAX;
    bool scroll = false;
    std::shared_ptr<const void> selector_owner, result_owner;
    std::span<const Package> result_packages;
    std::optional<ScriptSearchResult> result;
    struct Job
    {
        std::shared_ptr<const void> owner;
        std::span<const Package> packages;
        std::size_t base = 0;
        std::atomic_bool cancel{false}, done{false};
        std::optional<ScriptSearchResult> result;
        std::string error;
    };
    std::shared_ptr<Job> job;
    rsr::map::Worker worker;
    ~Impl()
    {
        if (job)
            job->cancel = true;
        if (worker.joinable())
            worker.join();
    }
    void collect()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return;
        if (worker.joinable())
            worker.join();
        busy = false;
        result_owner = job->owner;
        result_packages = job->packages;
        result = std::move(job->result);
        error = std::move(job->error);
        selected = SIZE_MAX;
        job.reset();
    }
    void start(std::shared_ptr<const void> owner, std::span<const Package> packages)
    {
        if (busy)
            return;
        if (!owner)
            throw Error("Script search requires an immutable package owner");
        if (query.empty())
            return;
        ScriptSearchOptions options;
        options.query = query;
        options.case_sensitive = sensitive;
        options.threads = static_cast<unsigned>(std::max(workers, 0));
        options.maximum_matches = static_cast<std::size_t>(std::max(maximum, 1));
        auto fresh = std::make_shared<Job>();
        fresh->owner = std::move(owner);
        fresh->packages = packages;
        fresh->base = package;
        job = fresh;
        busy = true;
        error.clear();
        result.reset();
        result_owner.reset();
        result_packages = {};
        try
        {
            worker = rsr::map::Worker([fresh, options] {
                try
                {
                    auto input = fresh->packages;
                    const bool single = fresh->base != SIZE_MAX;
                    if (single)
                    {
                        if (fresh->base >= input.size())
                            throw Error("The chosen package is no longer open. Choose another one.");
                        input = input.subspan(fresh->base, 1);
                    }
                    auto found = search_scripts(input, options, &fresh->cancel);
                    if (single)
                        for (auto &match : found.matches)
                            match.package += fresh->base;
                    fresh->result = std::move(found);
                }
                catch (const std::exception &e)
                {
                    fresh->error = e.what();
                }
                fresh->done.store(true, std::memory_order_release);
            });
        }
        catch (...)
        {
            job.reset();
            busy = false;
            throw;
        }
    }
    std::optional<ScriptSearchNavigation> navigation(std::size_t at)
    {
        if (!result || at >= result->matches.size())
            return {};
        const auto &match = result->matches[at];
        selected = at;
        return ScriptSearchNavigation{result_owner, match.package, match.asset,
                                      match.line,   match.column,  result->options.query.size()};
    }
};
ImGuiScriptSearchPanel::ImGuiScriptSearchPanel() : impl_(std::make_unique<Impl>()) {}
ImGuiScriptSearchPanel::~ImGuiScriptSearchPanel() = default;
void ImGuiScriptSearchPanel::open()
{
    impl_->opened = true;
    impl_->request_focus = true;
}
bool ImGuiScriptSearchPanel::is_open() const
{
    return impl_->opened;
}
void ImGuiScriptSearchPanel::cancel()
{
    if (impl_->job)
        impl_->job->cancel = true;
}
std::optional<ScriptSearchNavigation> ImGuiScriptSearchPanel::draw(std::shared_ptr<const void> owner,
                                                                   std::span<const Package> packages)
{
    auto &state = *impl_;
    state.collect();
    if (!state.opened)
        return {};
    std::optional<ScriptSearchNavigation> navigate;
    if (state.selector_owner != owner)
    {
        state.selector_owner = owner;
        state.package = SIZE_MAX;
    }
    ImGui::SetNextWindowSize(ImVec2(1000, 620), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Search VScript contents", &state.opened))
    {
        if (!state.opened)
            cancel();
        ImGui::End();
        return {};
    }
    if (!state.opened)
        cancel();
    ImGui::TextDisabled("Searches the text of all scripts in the open packages");
    ImGui::BeginDisabled(state.busy || packages.empty());
    std::string label =
        state.package < packages.size() ? path_text(packages[state.package].path.filename()) : "All open packages";
    if (ImGui::BeginCombo("Packages", label.c_str()))
    {
        if (ImGui::Selectable("All open packages", state.package == SIZE_MAX))
            state.package = SIZE_MAX;
        for (std::size_t i = 0; i < packages.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            auto name = path_text(packages[i].path.filename());
            if (ImGui::Selectable(name.c_str(), state.package == i))
                state.package = i;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", path_text(packages[i].path).c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    if (state.request_focus)
    {
        ImGui::SetKeyboardFocusHere();
        state.request_focus = false;
    }
    const bool enter = ImGui::InputTextWithHint("##ScriptContentQuery", "Search VScript contents...", &state.query,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Checkbox("Case sensitive", &state.sensitive);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Capital and small letters must match");
    if (ImGui::CollapsingHeader("Search limits"))
    {
        ImGui::SetNextItemWidth(120);
        ImGui::InputInt("Processor cores to use (0 = automatic)", &state.workers);
        state.workers = std::max(state.workers, 0);
        ImGui::SetNextItemWidth(120);
        ImGui::InputInt("Maximum matches", &state.maximum);
        state.maximum = std::max(state.maximum, 1);
    }
    bool go = rsr::aligned_button("Search contents") || enter;
    ImGui::EndDisabled();
    if (go && !state.busy && !packages.empty() && !state.query.empty())
        try
        {
            state.start(owner, packages);
        }
        catch (const std::exception &e)
        {
            state.error = e.what();
        }
    if (state.busy)
    {
        ImGui::SameLine();
        if (rsr::aligned_button("Cancel search"))
            cancel();
        ImGui::SameLine();
        ImGui::TextDisabled("Searching...");
    }
    if (!state.error.empty())
        ImGui::TextWrapped("The search stopped: %s", state.error.c_str());
    if (state.result)
    {
        auto &result = *state.result;
        const bool stale = state.result_owner != owner;
        ImGui::Separator();
        ImGui::Text("%zu matches in %zu scripts", result.matches.size(), result.scripts_searched);
        if (result.scripts_unavailable)
            ImGui::TextDisabled("%zu more scripts could not be read", result.scripts_unavailable);
        if (result.truncated || result.cancelled)
            ImGui::TextColored(ImVec4(1, .7f, .25f, 1), "%s",
                               result.cancelled ? "The search was cancelled, so there may be more matches."
                                                : "There are more matches. Raise \"Maximum matches\" to see them.");
        if (stale)
            ImGui::TextColored(
                ImVec4(1, .7f, .25f, 1),
                "Other packages are open now. Search again for new results.");
        ImGui::TextDisabled("Searched for: %s", result.options.query.c_str());
        ImGui::BeginDisabled(result.matches.empty() || stale);
        const bool previous = rsr::aligned_button("Previous");
        ImGui::SameLine();
        const bool next = rsr::aligned_button("Next");
        if ((previous || next) && !result.matches.empty())
        {
            const auto count = result.matches.size();
            state.selected = state.selected >= count
                                 ? (previous ? count - 1 : 0)
                                 : (previous ? (state.selected + count - 1) % count : (state.selected + 1) % count);
            state.scroll = true;
            navigate = state.navigation(state.selected);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (rsr::aligned_button("Copy JSON report"))
        {
            try
            {
                const auto report = script_search_json(state.result_packages, result);
                ImGui::SetClipboardText(report.c_str());
            }
            catch (const std::exception &e)
            {
                state.error = e.what();
            }
        }
        if (!result.errors.empty() && ImGui::CollapsingHeader("Unavailable scripts"))
        {
            ImGui::BeginChild("##ScriptSearchErrors", ImVec2(0, 100), ImGuiChildFlags_Borders);
            ImGuiListClipper errors;
            errors.Begin(static_cast<int>(result.errors.size()));
            while (errors.Step())
                for (int i = errors.DisplayStart; i < errors.DisplayEnd; ++i)
                    ImGui::TextUnformatted(result.errors[i].c_str());
            ImGui::EndChild();
        }
        if (ImGui::BeginTable("##ScriptContentResults", 5,
                              ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX,
                              ImVec2(0, 0)))
        {
            ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthFixed, 260);
            ImGui::TableSetupColumn("Package", ImGuiTableColumnFlags_WidthFixed, 160);
            ImGui::TableSetupColumn("Line", ImGuiTableColumnFlags_WidthFixed, 65);
            ImGui::TableSetupColumn("Column", ImGuiTableColumnFlags_WidthFixed, 65);
            ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_WidthFixed, 600);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(result.matches.size()));
            if (state.scroll && state.selected < result.matches.size())
                clipper.IncludeItemByIndex(static_cast<int>(state.selected));
            while (clipper.Step())
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                {
                    const auto &match = result.matches[i];
                    if (match.package >= state.result_packages.size() ||
                        match.asset >= state.result_packages[match.package].assets.size())
                        continue;
                    const auto &package = state.result_packages[match.package];
                    const auto &asset = package.assets[match.asset];
                    ImGui::PushID(i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(stale);
                    if (ImGui::Selectable(asset.name.c_str(), state.selected == static_cast<std::size_t>(i),
                                          ImGuiSelectableFlags_SpanAllColumns))
                        navigate = state.navigation(i);
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", asset.name.c_str());
                    if (state.scroll && state.selected == static_cast<std::size_t>(i))
                    {
                        ImGui::SetScrollHereY(.5f);
                        state.scroll = false;
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(path_text(package.path.filename()).c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", match.line);
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", match.column);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(match.text.c_str());
                    ImGui::PopID();
                }
            ImGui::EndTable();
        }
    }
    else if (packages.empty())
        ImGui::TextDisabled("Open an RPAK or VPK first.");
    ImGui::End();
    return navigate;
}
}
