#pragma once
// Our Alpha preview builder selector, adapted only at its data boundary.
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/model_preview.hpp"
#include "formats/loose_preview.hpp"
#include <imgui.h>
#include <atomic>
#include <cfloat>
#include <format>
#include <future>
#include <map>
#include <unordered_map>
#include <unordered_set>
namespace rsr::alpha
{
struct PreviewChoice
{
    uint64_t guid;
    std::string name;
    std::string lowered; // Search key; filled by CollectPreviewInventory, derived on demand otherwise.
};
struct PreviewLink
{
    uint64_t from, to;
    std::string kind;
};
struct PreviewInventory
{
    std::vector<PreviewChoice> models, rigs;
    std::vector<PreviewLink> links;
    std::map<uint64_t, std::string> names;
    uint64_t generation = 0; // Identifies one collection, so per-frame consumers can cache results.
};
inline std::string LowerPreview(std::string value)
{
    return rsr::lower(std::move(value));
}
// The searchable choice list of a combo or popup; closes the enclosing popup when a filtered pick changes.
inline bool PreviewChoiceList(uint64_t &selected, const std::vector<PreviewChoice> &choices, char *search,
                              size_t searchSize, const char *none, bool *filterEnabled = nullptr,
                              std::string_view modelSubstring = {})
{
    bool changed = false;
    if (filterEnabled && ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    if (filterEnabled)
        ImGui::SetNextItemWidth(-FLT_MIN);
    bool filterChanged = ImGui::InputTextWithHint("##search", "Search", search, searchSize);
    const auto needle = LowerPreview(search);

    if (filterEnabled)
    {
        const auto filterLabel = std::string_view(modelSubstring) == "ptpov_"
                                     ? std::string("Only ptpov_ / atpov_ models")
                                     : std::format("Only {} models", modelSubstring);
        filterChanged |= ImGui::Checkbox(filterLabel.c_str(), filterEnabled);
        ImGui::BeginChild("Results", ImVec2(0, 8 * ImGui::GetTextLineHeightWithSpacing()));
        if (filterChanged)
            ImGui::SetScrollY(0);
    }

    if (ImGui::Selectable(none, selected == 0))
    {
        selected = 0;
        changed = true;
    }

    const bool restrictModels = filterEnabled && *filterEnabled;
    bool hasMatches = false;
    for (const auto &item : choices)
    {
        if (restrictModels || !needle.empty())
        {
            const auto name = item.lowered.empty() ? LowerPreview(item.name) : item.lowered;
            const bool matchesModel =
                name.find(modelSubstring) != std::string::npos ||
                (std::string_view(modelSubstring) == "ptpov_" && name.find("atpov_") != std::string::npos);
            if ((restrictModels && !matchesModel) || name.find(needle) == std::string::npos)
                continue;
        }

        hasMatches = true;
        ImGui::PushID(std::format("{:016x}", item.guid).c_str());
        if (ImGui::Selectable(item.name.c_str(), selected == item.guid))
        {
            selected = item.guid;
            changed = true;
        }
        ImGui::PopID();
    }

    if (filterEnabled)
    {
        if (!hasMatches)
            ImGui::TextDisabled("No matching models");
        if (changed)
            ImGui::CloseCurrentPopup();
        ImGui::EndChild();
    }
    return changed;
}
inline bool PreviewChoiceCombo(const char *label, uint64_t &selected, const std::vector<PreviewChoice> &choices,
                               char *search, size_t searchSize, const char *none, bool *filterEnabled = nullptr,
                               std::string_view modelSubstring = {})
{
    const auto found =
        std::find_if(choices.begin(), choices.end(), [&](const auto &item) { return item.guid == selected; });
    bool changed = false;
    ImGui::PushID(label);
    const auto comboFlags = filterEnabled ? ImGuiComboFlags_HeightLarge : ImGuiComboFlags_None;
    if (ImGui::BeginCombo(label, found == choices.end() ? none : found->name.c_str(), comboFlags))
    {
        changed = PreviewChoiceList(selected, choices, search, searchSize, none, filterEnabled, modelSubstring);
        ImGui::EndCombo();
    }
    ImGui::PopID();
    return changed;
}
// First-person arms (companion hands): any loaded rpak model is a candidate (PreviewInventory::models); the list
// starts filtered to names containing PreviewHandsFilter, and the user can clear that filter.
inline constexpr std::string_view PreviewHandsFilter = "pilot";
inline constexpr const char *PreviewHandsNone = "Choose hands";
inline bool PreviewHandsList(uint64_t &selected, const PreviewInventory &inventory, char *search, size_t searchSize,
                             bool *handsOnly)
{
    return PreviewChoiceList(selected, inventory.models, search, searchSize, PreviewHandsNone, handsOnly,
                             PreviewHandsFilter);
}
inline bool PreviewHandsCombo(const char *label, uint64_t &selected, const PreviewInventory &inventory, char *search,
                              size_t searchSize, bool *handsOnly)
{
    return PreviewChoiceCombo(label, selected, inventory.models, search, searchSize, PreviewHandsNone, handsOnly,
                              PreviewHandsFilter);
}
// Loads a chosen hands model as the scene companion. Bind each primary clip to it with bind_animation_model and
// pose it with set_scene_companion_pose on the same clock; its materials come from the scene's package snapshot.
inline std::shared_ptr<const ModelPreview> LoadPreviewCompanion(const Package &package, const Asset &asset)
{
    return std::make_shared<ModelPreview>(preview_model(package, asset));
}
inline std::shared_ptr<const ModelPreview> LoadPreviewCompanion(std::span<const Package> packages, uint64_t guid)
{
    for (const auto &package : packages)
        if (package.format == "rpak")
            for (const auto &asset : package.assets)
                if (asset.guid == guid && asset.type == "mdl_")
                    return LoadPreviewCompanion(package, asset);
    throw Error("Selected companion model is not loaded");
}
inline std::vector<uint64_t> MissingPreviewClosure(const PreviewInventory &inventory, uint64_t root,
                                                   bool animationOnly = false)
{
    std::unordered_map<uint64_t, std::vector<uint64_t>> forward;
    for (const auto &edge : inventory.links)
        if (!animationOnly || edge.kind != "package GUID reference")
            forward[edge.from].push_back(edge.to);
    std::vector<uint64_t> pending{root}, missing;
    std::unordered_set<uint64_t> seen;
    while (!pending.empty())
    {
        const auto guid = pending.back();
        pending.pop_back();
        if (!seen.insert(guid).second)
            continue;
        for (auto target : forward[guid])
            if (!inventory.names.contains(target))
                missing.push_back(target);
            else
                pending.push_back(target);
    }
    std::sort(missing.begin(), missing.end());
    missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
    return missing;
}
inline PreviewInventory CollectPreviewInventory(std::span<const Package> packages)
{
    PreviewInventory result;
    for (const auto &package : packages)
        if (package.format == "rpak")
            for (const auto &asset : package.assets)
            {
                result.names[asset.guid] = asset.name;
                if (asset.type == "mdl_")
                    result.models.push_back({asset.guid, asset.name, LowerPreview(asset.name)});
                if (asset.type == "arig")
                    result.rigs.push_back({asset.guid, asset.name, LowerPreview(asset.name)});
                for (auto dependency : asset.dependencies)
                    if (dependency)
                        result.links.push_back({asset.guid, dependency, "package GUID reference"});
            }
    auto sort = [](auto &list) {
        std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
    };
    sort(result.models);
    sort(result.rigs);
    static std::atomic<uint64_t> generations{0};
    result.generation = ++generations;
    return result;
}
struct PreviewBuilderSelection
{
    uint64_t model = 0, rig = 0, hands = 0; // rig 0 = automatic: the rig the model links to
    bool first_person = false;
};
// Rigs a model declares through its package links (what "Automatic" resolves to).
inline std::vector<uint64_t> LinkedPreviewRigs(const PreviewInventory &inventory, uint64_t model)
{
    std::unordered_set<uint64_t> rigs;
    for (const auto &rig : inventory.rigs)
        rigs.insert(rig.guid);
    std::vector<uint64_t> result;
    for (const auto &edge : inventory.links)
        if (edge.from == model && rigs.contains(edge.to))
            result.push_back(edge.to);
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
// State of the animation preview creator. It draws inline in the ReSearch Sequences tab
// (sequences_builder_section); nothing here opens a window.
struct PreviewBuilder
{
    bool open = false;      // Entry points set this; the shell turns it into a reveal of the inline section.
    bool reveal = false;    // One-shot: the Sequences tab expands its "Preview creator" section, then clears it.
    bool requested = false; // Asked for this session: the info panel offers the section even with no model active.
    bool addHands = false, ptpovOnly = true, pilotHandsOnly = true;
    int tab = 0; // 0 loaded RPAKs, 1 loose files
    PreviewBuilderSelection selection;
    char modelSearch[128]{}, rigSearch[128]{}, handsSearch[128]{};
    // Link walks cover every package link; recompute only when their inputs change.
    std::vector<uint64_t> missing, linkedRigs;
    uint64_t missingRoot = 0, missingGeneration = 0, linkedModel = 0, linkedGeneration = 0;
    std::string looseModel, looseRig, looseAnimations, looseRoot, looseHands, looseOutput, status;
    rsr::map::Task<LooseRelated> related;
    rsr::map::Task<std::string> check;
    // Model, rig (automatic from model links) and hands choices for loaded RPAKs. Returns true when any changed.
    bool DrawLoadedChoices(const PreviewInventory &inventory)
    {
        bool changed = false;
        if (PreviewChoiceCombo("Model", selection.model, inventory.models, modelSearch, sizeof(modelSearch),
                               "Choose model", &ptpovOnly, "ptpov_"))
        {
            selection.rig = 0;
            status.clear();
            changed = true;
        }
        if (selection.model != linkedModel || inventory.generation != linkedGeneration || !inventory.generation)
        {
            linkedRigs = LinkedPreviewRigs(inventory, selection.model);
            linkedModel = selection.model;
            linkedGeneration = inventory.generation;
        }
        std::string automatic = "Automatic (model links)";
        if (linkedRigs.size() == 1)
            if (auto name = inventory.names.find(linkedRigs.front()); name != inventory.names.end())
                automatic = "Automatic: " + name->second;
        changed |= PreviewChoiceCombo("Rig", selection.rig, inventory.rigs, rigSearch, sizeof(rigSearch),
                                      automatic.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Automatic follows the model's declared rig links. A chosen rig uses its own linked "
                              "sequences.");
        changed |= ImGui::Checkbox("Add hands", &addHands);
        if (addHands)
            changed |= PreviewHandsCombo("Hands model", selection.hands, inventory, handsSearch, sizeof(handsSearch),
                                         &pilotHandsOnly);
        else
            selection.hands = 0;
        const auto root = selection.rig ? selection.rig : selection.model;
        if (root != missingRoot || inventory.generation != missingGeneration || !inventory.generation)
        {
            missing = root ? MissingPreviewClosure(inventory, root) : std::vector<uint64_t>{};
            missingRoot = root;
            missingGeneration = inventory.generation;
        }
        return changed;
    }
    bool CanCreate() const
    {
        return selection.model && (!addHands || selection.hands);
    }
};
}
