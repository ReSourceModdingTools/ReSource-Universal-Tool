bool is_native_rui_project(const V &project)
{
    return project.IsObject() && project.HasMember("native_version") && project["native_version"].IsInt() &&
           (project["native_version"].GetInt() == 39 || project["native_version"].GetInt() == 30) &&
           project.HasMember("sections") && project["sections"].IsObject();
}

// 1 copy of a RUI in the widget list: which RUI, and the package it is read from.
struct RuiWidgetRow
{
    std::string name, guid, package, file, game, search;
};
RuiWidgetRow rui_widget_row(std::string name, std::string guid, std::string package, unsigned version = 0)
{
    RuiWidgetRow row{std::move(name), std::move(guid), std::move(package)};
    row.file = path_text(path_utf8(row.package).filename(), false);
    // The RUI version of each game, as in is_native_rui_project.
    row.game = version == 30 ? "TF|2" : version == 39 ? "Apex" : version ? "RUI v" + std::to_string(version) : "";
    row.search = lower(row.name + "   " + row.guid + "   " + row.file + "   " + row.game);
    return row;
}
// Every RUI of the installed games, 1 row for each package that holds it. Not for the UI thread.
std::vector<RuiWidgetRow> installed_rui_widgets(const AssetLocator &installed)
{
    std::vector<RuiWidgetRow> rows;
    for (const auto &name : installed.names_of_type("ui"))
        for (auto &asset : installed.find_name(name).candidates)
            if (asset.type == "ui")
                rows.push_back(rui_widget_row(std::move(asset.name), hex64(asset.guid),
                                              path_text(asset.source.package, false), asset.version));
    return rows;
}

std::ifstream open_rui_section(const std::string &path, const V &entry)
{
    const auto relative = path_utf8(str(entry, "file"));
    const auto folder = fs::canonical(path_utf8(path).parent_path());
    if (relative.empty() || relative.filename() != relative)
        throw Error("Invalid section file name");
    const auto section = fs::canonical(folder / relative);
    if (section.parent_path() != folder || !fs::is_regular_file(section))
        throw Error("Section file is outside the project folder");
    std::ifstream input(section, std::ios::binary);
    if (!input)
        throw Error("Cannot open section file");
    return input;
}

#include "universal_rui_preview_model.inl"
#include "universal_rui_preview_transforms.inl"
#include "universal_rui_preview_resources.inl"
#include "universal_rui_preview_composite.inl"
#include "universal_rui_preview_fonts.inl"
#include "universal_rui_preview_render.inl"

using NativeRuiPreview = native_rui_preview::Preview;
using RuiPreviewAction = native_rui_preview::PreviewAction;
using RuiPreviewInputs = native_rui_preview::PreviewInputs;

fs::path rui_decompile_folder();
#include "universal_rui_preview_live.inl"
#include "universal_rui_preview_tree.inl"
#include "universal_rui_editor_fields.inl"

// Panels left and right of a canvas, sized by the shared panes. Until a divider is dragged the canvas gets the width its
// picture needs at full height and the panels share the rest.
struct RuiSidePanels
{
    float left = 0.f, right = 0.f;

    // `layout` names the stored widths.
    void fit(const std::string &layout, ImVec2 room, float canvasHeight, float aspect)
    {
        leftId = layout + ".left";
        rightId = layout + ".right";
        const float gap = ImGui::GetStyle().ItemSpacing.x, least = rsr::ui::pane_form_least();
        if (!held || room.x != space.x || room.y != space.y)
        {
            const float spare = room.x - gap * 2.f - aspect * canvasHeight;
            autoLeft = std::clamp(spare * .4f, least, std::max(least, room.x * .24f));
            autoRight = std::clamp(spare * .6f, least, std::max(least, room.x * .32f));
        }
        const auto sizes =
            rsr::ui::pane_fit(room, {leftId.c_str(), autoLeft, least}, {rightId.c_str(), autoRight, least}, least, gap);
        left = sizes.first;
        right = sizes.second;
        space = room;
        held = false;
    }
    // Call inside each panel: its automatic width does not change under the pointer.
    void hold()
    {
        held |= ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByPopup |
                                       ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }
    void divider(bool leftSide, float height)
    {
        rsr::ui::pane_bar((leftSide ? leftId : rightId).c_str(),
                          leftSide ? rsr::ui::PaneSide::Left : rsr::ui::PaneSide::Right, height,
                          ImGui::GetStyle().ItemSpacing.x);
    }

  private:
    std::string leftId, rightId;
    float autoLeft = 0.f, autoRight = 0.f;
    ImVec2 space{};
    bool held = false;
};

void draw_rui_native_components(J &project, const std::string &path, NativeRuiPreview &preview,
                                const std::function<void(RuiPreviewAction)> &change, bool &selectImages,
                                const std::function<void(float, float)> &controls,
                                const native_rui_preview::CanvasOverlay &overlay, bool &dirty, bool &selectPreview,
                                const std::function<void()> &previewToolbar)
{
    auto &alloc = project.GetAllocator();
    auto member = [](const V &node, const char *key) -> const V * {
        return node.IsObject() && node.HasMember(key) ? &node[key] : nullptr;
    };
    auto valueText = [&](const V &node, const char *key) {
        const auto *value = member(node, key);
        if (!value)
            return std::string("-");
        return value->IsString() ? std::string(value->GetString()) : json(*value);
    };
    auto table = [&](const char *id, const V *rows,
                     std::initializer_list<std::pair<const char *, const char *>> columns) {
        if (!rows || !rows->IsArray() || rows->Empty())
        {
            ImGui::TextDisabled("No records in this project.");
            return;
        }
        if (!ImGui::BeginTable(id, int(columns.size()),
                               ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable))
            return;
        for (auto [label, key] : columns)
            ImGui::TableSetupColumn(label);
        ImGui::TableHeadersRow();
        for (const auto &row : rows->GetArray())
        {
            ImGui::TableNextRow();
            for (auto [label, key] : columns)
            {
                ImGui::TableNextColumn();
                auto value = valueText(row, key);
                ImGui::TextUnformatted(value.c_str());
            }
        }
        ImGui::EndTable();
    };

    auto layout = member(project, "layout");
    auto counts = member(project, "counts");
    static int section = 0;
    if (selectPreview)
    {
        section = 0;
        selectPreview = false;
    }
    if (selectImages)
    {
        section = 1;
        selectImages = false;
    }
    static constexpr const char *sections[] = {"Canvas and placement", "Image layers", "Arguments", "Styles",
                                               "Render jobs",          "Transforms",   "Mappings",  "Relocations",
                                               "Raw sections"};
    for (int i = 0; i < int(std::size(sections)); ++i) if (ruiTutorialSection == sections[i]) section = i;
    ruiTutorialSection.clear();
    ruiShownSection = sections[section];
    const ImVec2 start = ImGui::GetCursorPos(), space = ImGui::GetContentRegionAvail();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    static RuiSidePanels sides;
    sides.fit("nativerui.edit", space, space.y, preview.framedAspect > 0.f ? preview.framedAspect : space.x / std::max(1.f, space.y));
    const float outlineWidth = sides.left, sectionWidth = sides.right;
    const float previewWidth = std::max(1.f, space.x - outlineWidth - sectionWidth - gap * 2.f);
    // Outliner: widget identity and the native sections.
    static float outlineContent = 0.f; // height the outline needs, measured each frame
    const float outlineLeast = ImGui::GetFrameHeight() * 3.f;
    const float outlineHeight = rsr::ui::pane_edge(
        "nativerui.edit.outline", rsr::ui::PaneSide::Top, ImGui::GetCursorScreenPos(), {outlineWidth, space.y},
        outlineContent > 0.f ? outlineContent : space.y * .5f, outlineLeast,
        space.y - ImGui::GetFrameHeight() * 6.f - ImGui::GetStyle().ItemSpacing.y, ImGui::GetStyle().ItemSpacing.y);
    const float s = rui_look::sc();
    const ImVec2 shell = ImGui::GetCursorScreenPos();
    rui_look::ground({outlineWidth, space.y}, true);
    std::optional<rui_look::Panel> look(std::in_place, true);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * s, 14 * s});
    ImGui::BeginChild("native-outline", {outlineWidth, outlineHeight}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("nativerui.outline");
    const auto widgetName = str(project, "name");
    {
        // Identity of the open widget on an ink plate.
        const auto title = rui_look::type(rui_look::Face::Saira, 20), mono = rui_look::type(rui_look::Face::Mono, 14),
                   fine = rui_look::type(rui_look::Face::Body, 16);
        struct Line
        {
            std::string words, help;
            bool code;
        };
        std::vector<Line> lines{{str(project, "guid"), {}, true}};
        if (!path.empty())
            lines.push_back({path_text(path_utf8(path).filename()), path, true});
        if (layout && layout->IsObject())
            lines.push_back({valueText(*layout, "width") + " x " + valueText(*layout, "height"), {}, false});
        if (counts && counts->IsObject())
            lines.push_back({valueText(*counts, "styles") + " styles, " + valueText(*counts, "jobs") + " jobs",
                             valueText(*counts, "instance_bytes") + " instance bytes", false});
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, lineHeight = 21 * s;
        const ImVec2 b{a.x + w, a.y + 44 * s + lineHeight * float(lines.size())};
        rui_look::fill(a, b, rui_look::kInk);
        const auto name = widgetName.empty() ? std::string("Native RUI") : widgetName;
        rui_look::text_within(title, {a.x + 12 * s, a.y + 6 * s}, 28 * s, b.x - 8 * s, rui_look::kWhite, name);
        float y = a.y + 36 * s;
        for (const auto &line : lines)
        {
            ImGui::SetCursorScreenPos({a.x, y});
            ImGui::Dummy({w, lineHeight});
            if (!line.help.empty())
                tip(line.help.c_str());
            rui_look::text_within(line.code ? mono : fine, {a.x + 12 * s, y}, lineHeight, b.x - 8 * s,
                                  rui_look::rgb(0xc3c8d0), line.words);
            y += lineHeight;
        }
        rui_look::advance(a, {w, b.y - a.y});
    }
    const auto amount = [&](const V *rows) { return rows && rows->IsArray() ? int(rows->Size()) : -1; };
    const auto *jobStream = member(project, "render_jobs");
    const int amounts[] = {-1,
                           -1,
                           amount(member(project, "argument_descriptors")),
                           amount(layout ? member(*layout, "style_words") : nullptr),
                           amount(jobStream ? member(*jobStream, "jobs") : nullptr),
                           amount(member(project, "transform_records")),
                           amount(member(project, "mapping_records")),
                           amount(member(project, "relocations")),
                           -1};
    static_assert(std::size(amounts) == std::size(sections));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * s, 6 * s});
    for (int i = 0; i < int(std::size(sections)); ++i)
    {
        const bool chosen = section == i;
        const auto row = rui_look::row((std::string("##") + sections[i]).c_str(), 42, 10, chosen);
        if (row.pressed)
            section = i;
        RSR_TUT_CONTROL_N("nativerui.part.", sections[i]);
        const ImU32 ink = chosen ? rui_look::kCyanInk : rui_look::kInk;
        float right = row.b.x - 14 * s;
        if (amounts[i] >= 0)
        {
            const auto number = rui_look::type(rui_look::Face::Saira, 18);
            const auto words = std::to_string(amounts[i]);
            right -= rui_look::width(number, words);
            rui_look::text(number, {right, row.a.y}, row.b.y - row.a.y, ink, words);
            right -= 8 * s;
        }
        rui_look::text_within(rui_look::type(rui_look::Face::Semi, 18), {row.a.x + 14 * s, row.a.y}, row.b.y - row.a.y,
                              right, ink, sections[i]);
        rui_look::advance(row.a, {row.b.x - row.a.x, row.b.y - row.a.y});
    }
    ImGui::PopStyleVar();
    outlineContent = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y;
    sides.hold();
    ImGui::EndChild();
    const float optionsTop = ImGui::GetCursorPosY();
    // Section panel is drawn before the preview because placement feeds the preview projection.
    ImGui::SetCursorPos({start.x + space.x - sectionWidth, start.y});
    rui_look::ground({sectionWidth, space.y}, false);
    look.reset();
    look.emplace(false);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20 * s, 14 * s});
    ImGui::BeginChild("native-section", {sectionWidth, space.y}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("nativerui.part_panel");
    {
        // Band naming the open part.
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const ImVec2 b{a.x + w, a.y + 60 * s};
        rui_look::fill(a, b, rui_look::kCyan);
        rui_look::text_within(rui_look::type(rui_look::Face::Saira, 20), {a.x + 14 * s, a.y + 6 * s}, 28 * s,
                              b.x - 8 * s, rui_look::kCyanInk, sections[section]);
        rui_look::text_within(rui_look::type(rui_look::Face::Body, 16), {a.x + 14 * s, a.y + 33 * s}, 20 * s,
                              b.x - 8 * s, rui_look::kCyanInk, widgetName.empty() ? "Native RUI" : widgetName);
        rui_look::advance(a, {w, b.y - a.y});
        ImGui::Spacing();
    }
    std::optional<native_rui_preview::Projection> worldProjection;
    std::optional<native_rui_preview::InlinePreview> inlinePreview;
    float imageWidth = 1920.f, imageHeight = 1080.f;
    if (section == 0)
    {
        if (layout && layout->IsObject() && layout->HasMember("width") && layout->HasMember("height") &&
            (*layout)["width"].IsNumber() && (*layout)["height"].IsNumber())
        {
            float canvas[]{(*layout)["width"].GetFloat(), (*layout)["height"].GetFloat()};
            ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x -
                                                      ImGui::CalcTextSize("Resolution").x -
                                                      ImGui::GetStyle().ItemInnerSpacing.x));
            if (ImGui::InputFloat2("Resolution", canvas, "%.6g") &&
                std::all_of(std::begin(canvas), std::end(canvas),
                            [](float value) { return std::isfinite(value) && value >= .001f && value < 1e6f; }))
            {
                project["layout"]["width"].SetFloat(canvas[0]);
                project["layout"]["height"].SetFloat(canvas[1]);
                dirty = true;
            }
            RSR_TUT_TARGET("nativerui.resolution");
        }
        ImGui::Spacing();
        const auto placement = rui_placement_controls(project, dirty);
        const bool world = placement.mode == "plane" || placement.mode == "sphere";
        const native_rui_preview::Projection projection{
            placement.origin,    placement.right,        placement.down,       placement.mode == "sphere",
            placement.planeClip, placement.depthPreview, placement.horizontal, placement.vertical,
            placement.radius,    placement.depthCut};
        const native_rui_preview::InlinePreview inlineContext{placement.textBefore, placement.textAfter};
        if (world)
        {
            if (rui_button("Capture native world pass"))
                change({native_rui_preview::PreviewAction::Kind::WorldFrame});
            RSR_TUT_TARGET("nativerui.world_pass");
            if (preview.nativeWorldFrame)
            {
                const auto &atlas = *preview.nativeWorldFrame->atlas;
                const float w = std::clamp(ImGui::GetContentRegionAvail().x, 1.f, 800.f);
                const float aspect = float(atlas.width) / std::max(1u, atlas.height);
                ImGui::TextDisabled("Native world pass output");
                if (preview.nativeWorldState)
                {
                    const auto &state = *preview.nativeWorldState;
                    constexpr const char *comparisons[] = {"Unknown",   "Never",         "Less",
                                                           "Equal",     "Less equal",    "Greater",
                                                           "Not equal", "Greater equal", "Always"};
                    const auto comparison = state.depthFunction < std::size(comparisons)
                                                ? comparisons[state.depthFunction]
                                                : comparisons[0];
                    ImGui::Text("Depth %s   Compare %s   Write %s   Clip %s", state.depthEnabled ? "on" : "off",
                                comparison, state.depthWrite ? "on" : "off", state.depthClip ? "on" : "off");
                    ImGui::Text("Depth surface %u   Stencil %s (ref %u)   Scissor %s", state.depthFormat,
                                state.stencilEnabled ? "on" : "off", state.stencilRef,
                                state.scissorEnabled ? "on" : "off");
                }
                ImGui::Image(reinterpret_cast<ImTextureID>(atlas.view.Get()), {w, w / aspect});
            }
            else if (preview.requestedWorldFrame && !preview.loading)
            {
                ImGui::TextDisabled("World pass unavailable");
            }
        }
        else if (placement.mode == "nested")
            ImGui::TextDisabled("Local widget content before parent transforms");
        else if (placement.mode == "embedded")
            ImGui::TextDisabled("Content inserted at the text substitution");
        if (world)
            worldProjection = projection;
        if (placement.mode == "embedded")
            inlinePreview = inlineContext;
        const auto *jobs = jobStream ? member(*jobStream, "jobs") : nullptr;
        if (jobs && jobs->IsArray() && !jobs->Empty())
        {
            rui_look::heading("Render jobs");
            const auto number = rui_look::type(rui_look::Face::Saira, 17), body = rui_look::type(rui_look::Face::Body, 17),
                       mono = rui_look::type(rui_look::Face::Mono, 15);
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * s, 4 * s});
            ImGuiListClipper clip;
            clip.Begin(int(jobs->Size()), 34 * s);
            while (clip.Step())
                for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
                {
                    const auto &job = (*jobs)[n];
                    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + 30 * s};
                    ImGui::PushID(n);
                    if (rui_look::area("job", a, b))
                    {
                        section = 4; // its words are in the Render jobs part
                        ruiTutorialSection.clear();
                    }
                    ImGui::PopID();
                    tip("Open the Render jobs part.");
                    rui_look::fill(a, b, ImGui::IsItemHovered() ? rui_look::kToolHover : rui_look::kField);
                    const auto *type = member(job, "type");
                    const unsigned code = type && type->IsUint() ? type->GetUint() : ~0u;
                    const ImU32 color = code == 0   ? rui_look::kGold
                                        : code == 1 ? rui_look::kOrange
                                                    : rui_look::kCyanDark;
                    const ImVec2 mark{a.x + 44 * s, b.y};
                    rui_look::fill(a, mark, color);
                    const auto index = valueText(job, "index");
                    rui_look::text(number, {a.x + (44 * s - rui_look::width(number, index)) * .5f, a.y}, b.y - a.y,
                                   code <= 1 ? rui_look::kInk : rui_look::kWhite, index);
                    const auto offset = "at " + valueText(job, "offset");
                    const float x = b.x - 10 * s - rui_look::width(mono, offset);
                    rui_look::text_within(body, {mark.x + 10 * s, a.y}, b.y - a.y, x - 8 * s, rui_look::kSideText,
                                          valueText(job, "family"));
                    rui_look::text(mono, {x, a.y}, b.y - a.y, rui_look::kSideDim, offset);
                    rui_look::advance(a, {w, b.y - a.y});
                }
            ImGui::PopStyleVar();
        }
    }
    if (section == 1)
    {
        const auto dimension = [&](const char *key, float fallback) {
            const auto *value = layout ? member(*layout, key) : nullptr;
            const float size = value && value->IsNumber() ? value->GetFloat() : fallback;
            return std::isfinite(size) && size >= 1.f ? size : fallback;
        };
        const float width = dimension("width", 1920.f), height = dimension("height", 1080.f);
        controls(width, height);
        imageWidth = width;
        imageHeight = height;
    }
    if (section == 2)
    {
        const auto *slots = member(project, "argument_descriptors");
        if (slots && slots->IsArray())
        {
            for (const auto &row : slots->GetArray())
            {
                if (!row.IsObject() || !row.HasMember("slot") || !row["slot"].IsUint() || !row.HasMember("offset") ||
                    !row["offset"].IsUint())
                    continue;
                ImGui::PushID(static_cast<int>(row["slot"].GetUint()));
                const auto key = std::to_string(row["offset"].GetUint());
                const auto name = str(row, "name");
                const auto label = (name.empty() ? "Slot " + valueText(row, "slot") : name) + "   " +
                                   valueText(row, "type") + "   byte " + key + "   " + valueText(row, "hash");
                const auto *authored = member(row, "default");
                if (!name.empty()) rui_tutorial_open(name);
                if (ImGui::TreeNode(label.c_str()))
                {
                    RSR_TUT_CONTROL_N("nativerui.argument.", name);
                    if (authored)
                    {
                        const auto *edits = member(project, "default_edits");
                        auto value =
                            member(row, "kind") && row["kind"].IsInt() && row["kind"].GetInt() == 12
                                ? (member(project, "image_defaults") ? member(project["image_defaults"], key.c_str())
                                                                     : nullptr)
                                : nullptr;
                        if (!value)
                            value = edits ? member(*edits, key.c_str()) : nullptr;
                        J input;
                        input.CopyFrom(value ? *value : *authored, input.GetAllocator());
                        ImGui::SetNextItemWidth(310);
                        if (rui_field_control("Default", input, input.GetAllocator()))
                        {
                            if (project.HasMember("image_defaults") && project["image_defaults"].IsObject())
                                project["image_defaults"].RemoveMember(key.c_str());
                            rui_member(rui_object(project, "default_edits", alloc), key.c_str(), alloc)
                                .CopyFrom(input, alloc);
                            dirty = true;
                        }
                        RSR_TUT_TARGET("nativerui.argument_default");
                        if (value)
                        {
                            ImGui::SameLine();
                            if (rui_button("Restore stock default"))
                            {
                                for (const auto *group : {"default_edits", "image_defaults"})
                                    if (project.HasMember(group) && project[group].IsObject())
                                        project[group].RemoveMember(key.c_str());
                                dirty = true;
                            }
                            RSR_TUT_CONTROL("nativerui.argument_restore");
                        }
                    }
                    else
                        ImGui::TextDisabled("No editable value in the authored defaults block.");
                    ImGui::TreePop();
                }
                else RSR_TUT_CONTROL_N("nativerui.argument.", name);
                ImGui::PopID();
            }
        }
        else
        {
            table("arguments", member(project, "arguments"),
                  {{"Slot", "slot"},
                   {"Type", "type"},
                   {"Value offset", "offset"},
                   {"Short hash", "hash"},
                   {"Default", "default"}});
        }
        const bool clustersOpen = ImGui::CollapsingHeader("Argument clusters");
        RSR_TUT_CONTROL("nativerui.clusters");
        if (clustersOpen)
            table("clusters", member(project, "argument_clusters"),
                  {{"Cluster", "index"},
                   {"First slot", "first"},
                   {"Count", "count"},
                   {"Hash multiplier", "multiplier"},
                   {"Hash addend", "addend"},
                   {"Default bytes", "defaults_bytes"},
                   {"Instance bytes", "instance_bytes"}});
    }
    if (section == 3)
    {
        auto *styles = layout && layout->IsObject() && layout->HasMember("style_words")
                           ? &project["layout"]["style_words"]
                           : nullptr;
        if (styles && styles->IsArray())
        {
            const auto *native = member(project, "native_version");
            const bool retail = native && native->IsUint() && native->GetUint() == 30;
            if (!styles->Empty() && (*styles)[0].IsArray())
                ImGui::TextDisabled("Each style contains %u unsigned 16-bit words.", (*styles)[0].Size());
            for (unsigned index = 0; index < styles->Size(); ++index)
            {
                auto label = "Style " + std::to_string(index);
                rui_tutorial_open(label);
                if (ImGui::TreeNode(label.c_str()))
                {
                    RSR_TUT_CONTROL_N("nativerui.style.", label);
                    auto &row = (*styles)[index];
                    if (row.IsArray())
                    {
                        ImGui::Text("Type %s", row.Empty() ? "-" : json(row[0]).c_str());
                        std::vector<const char *> labels(row.Size());
                        const auto name = [&](unsigned word, const char *text) {
                            if (word < labels.size())
                                labels[word] = text;
                        };
                        name(1, "Red data offset");
                        name(2, "Green data offset");
                        name(3, "Blue data offset");
                        name(4, "Alpha data offset");
                        const bool text = !row.Empty() && row[0].IsUint() && row[0].GetUint() == 0;
                        // The TF|2 text shader reads neither blend nor premultiply.
                        if (!retail || !text)
                        {
                            name(retail ? 13 : 17, "Blend data offset");
                            name(retail ? 14 : 18, "Premultiply data offset");
                        }
                        if (!retail)
                        {
                            name(13, "Tint red data offset");
                            name(14, "Tint green data offset");
                            name(15, "Tint blue data offset");
                            name(16, "Tint alpha data offset");
                            name(19, "Hue data offset");
                            name(20, "Saturation data offset");
                            name(21, "Brightness data offset");
                        }
                        if (text)
                        {
                            name(retail ? 15 : 22, retail ? "Font face ID" : "Font face data offset");
                            name(retail ? 20 : 27, "Text height data offset");
                        }
                        dirty |= rui_u16_words(row, 1, labels.data(), row.Size());
                    }
                    ImGui::TreePop();
                }
                else RSR_TUT_CONTROL_N("nativerui.style.", label);
            }
        }
        else
            ImGui::TextDisabled("Decompile the asset first");
    }
    if (section == 4)
    {
        auto stream = member(project, "render_jobs");
        const auto *rows = stream ? member(*stream, "jobs") : nullptr;
        auto *records = layout && layout->IsObject() && layout->HasMember("job_records")
                            ? &project["layout"]["job_records"]
                            : nullptr;
        table("jobs", rows,
              {{"Index", "index"},
               {"Byte offset", "offset"},
               {"Family", "family"},
               {"Type code", "type"},
               {"Bytes", "size"}});
        const auto *defaults = counts ? member(*counts, "defaults_bytes") : nullptr;
        const unsigned defaultsBytes = defaults && defaults->IsUint() ? defaults->GetUint() : 0;
        if (records && records->IsArray())
        {
            for (unsigned i = 0; i < records->Size(); ++i)
            {
                const auto *row = rows && rows->IsArray() && i < rows->Size() ? &(*rows)[i] : nullptr;
                auto show = "Job " + std::to_string(i) + (row ? "   " + valueText(*row, "family") : "");
                rui_tutorial_open("job " + std::to_string(i));
                if (ImGui::TreeNode(show.c_str()))
                {
                    RSR_TUT_CONTROL_N("nativerui.job.", std::to_string(i));
                    const auto layer = std::find_if(preview.layers.begin(), preview.layers.end(),
                                                    [i](const auto &candidate) { return candidate.index == i; });
                    if (layer != preview.layers.end() && rui_button("Preview job"))
                    {
                        preview.selectedJob = static_cast<int>(layer - preview.layers.begin());
                        selectPreview = true;
                    }
                    if (layer != preview.layers.end()) RSR_TUT_TARGET("nativerui.job_preview");
                    J scratch;
                    auto words = rui_decode_job_words((*records)[i], scratch.GetAllocator());
                    // The words of a job by the same tables the preview draws from.
                    const auto *native = member(project, "native_version");
                    native_rui_preview::Layout shape;
                    shape.retail = native && native->IsUint() && native->GetUint() == 30;
                    std::vector<const char *> labels(words.Size());
                    if (!words.Empty())
                    {
                        const auto type = words[0].GetUint();
                        const auto name = [&](unsigned byte, std::initializer_list<const char *> texts) {
                            for (const auto *text : texts)
                            {
                                if (byte && byte / 2 < labels.size())
                                    labels[byte / 2] = text;
                                byte += byte ? 2 : 0;
                            }
                        };
                        const bool known = type < (shape.retail ? native_rui_preview::retailJobFormats.size()
                                                                : native_rui_preview::jobFormats.size());
                        name(2, {"Transform frame"});
                        if (known && !shape.retail)
                            name(4, {"Clip frame"});
                        if (known && type == 0)
                        {
                            const auto &text = native_rui_preview::text_format(shape);
                            name(native_rui_preview::job_format(shape, type).styleOffset,
                                 {"Styles 1 and 2", "Styles 3 and 4"});
                            name(text.text, {"Text data offset"});
                            name(text.fit, {"Fit width data offset"});
                            name(text.fitHeight, {"Fit height data offset"});
                            name(text.wrap, {"Wrap width data offset"});
                            name(text.align, {"Alignment data offset"});
                            name(text.gap, {"Line gap data offset"});
                        }
                        else if (known && type == 5)
                        {
                            name(6, {"Nested widget data offset"});
                            name(native_rui_preview::job_format(shape, type).styleOffset, {"Style"});
                        }
                        else if (known)
                        {
                            const auto at = native_rui_preview::image_words(shape, type);
                            name(at.image, {type == 3   ? "Movie slot data offset"
                                            : type == 4 ? "Render-target slot data offset"
                                                        : "Image data offset"});
                            name(at.mask, {"Mask data offset"});
                            name(at.range, {"Left data offset", "Top data offset", "Right data offset",
                                            "Bottom data offset"});
                            name(at.region, {"Image left data offset", "Image top data offset",
                                             "Image right data offset", "Image bottom data offset"});
                            name(at.pivot, {"Pivot x data offset", "Pivot y data offset"});
                            name(at.rotation, {"Rotation data offset"});
                            name(at.translate, {"Move x data offset", "Move y data offset"});
                            name(at.scale, {"Scale x data offset", "Scale y data offset"});
                            name(at.canvasMask, {"Mask space data offset"});
                            name(at.flags, {"Flags"});
                            name(native_rui_preview::job_format(shape, type).styleOffset, {"Style"});
                        }
                        if (rui_u16_words(words, 1, labels.data(), words.Size()))
                        {
                            (*records)[i].SetString(rui_encode_job_words(words).c_str(), alloc);
                            dirty = true;
                        }
                        if (!shape.retail && (type == 3 || type == 4) && words.Size() > 3)
                        {
                            const auto offset = words[3].GetUint();
                            const auto key = std::to_string(offset);
                            if (offset + 4 <= defaultsBytes)
                            {
                                const auto *edits = member(project, "render_target_edits");
                                const auto *saved = edits ? member(*edits, key.c_str()) : nullptr;
                                const auto *stock = row ? member(*row, "target_default") : nullptr;
                                const bool hasEdit = saved != nullptr;
                                const int target = saved && saved->IsUint() ? static_cast<int>(saved->GetUint())
                                                   : stock && stock->IsUint() && stock->GetUint() < 10
                                                       ? static_cast<int>(stock->GetUint())
                                                       : -1;
                                const auto title =
                                    target < 0 ? std::string("Engine or callback default") : std::to_string(target);
                                ImGui::SetNextItemWidth(240.f);
                                if (ImGui::BeginCombo("Native render-target slot", title.c_str()))
                                {
                                    for (unsigned index = 0; index < 10; ++index)
                                    {
                                        const auto label = std::to_string(index);
                                        if (ImGui::Selectable(label.c_str(), target == static_cast<int>(index)))
                                        {
                                            rui_member(rui_object(project, "render_target_edits", alloc), key.c_str(),
                                                       alloc)
                                                .SetUint(index);
                                            dirty = true;
                                        }
                                    }
                                    ImGui::EndCombo();
                                }
                                RSR_TUT_TARGET("nativerui.job.target_slot");
                                if (hasEdit && rui_button("Restore target default"))
                                {
                                    project["render_target_edits"].RemoveMember(key.c_str());
                                    dirty = true;
                                }
                                if (hasEdit) RSR_TUT_CONTROL("nativerui.job.target_restore");
                            }
                            else
                                ImGui::TextDisabled("Set by the game");
                        }
                    }
                    ImGui::TreePop();
                }
                else RSR_TUT_CONTROL_N("nativerui.job.", std::to_string(i));
            }
        }
    }
    if (section == 5)
    {
        rui_transform_authoring(project, dirty);
        const auto *transforms = member(project, "transform_records");
        // An authored transform program replaces the decoded record list.
        if (!project.HasMember("transform_program"))
        {
            if (transforms && transforms->IsArray())
            {
                for (const auto &row : transforms->GetArray())
                {
                    const auto key = valueText(row, "offset");
                    const auto name = valueText(row, "name") + "   byte " + key;
                    if (ImGui::TreeNode(name.c_str()))
                    {
                        const auto *words = member(row, "words");
                        if (words && words->IsArray() && !words->Empty())
                        {
                            J input;
                            const auto *edits = member(project, "transform_edits");
                            const auto *saved = edits ? member(*edits, key.c_str()) : nullptr;
                            input.CopyFrom(saved ? *saved : *words, input.GetAllocator());
                            if (rui_u16_words(input, 0))
                            {
                                rui_member(rui_object(project, "transform_edits", alloc), key.c_str(), alloc)
                                    .CopyFrom(input, alloc);
                                dirty = true;
                            }
                        }
                        else
                            ImGui::TextDisabled("No operands for this opcode.");
                        ImGui::TreePop();
                    }
                }
            }
            else
                ImGui::TextDisabled("Decompile the package first");
            if (project.HasMember("transform_opaque_offset"))
                ImGui::TextDisabled("Original opaque tail starts at byte %s.",
                                    valueText(project, "transform_opaque_offset").c_str());
        }
    }
    if (section == 6)
    {
        const auto *mappings = member(project, "mapping_records");
        table("mapping-rows", mappings,
              {{"Byte offset", "offset"},
               {"Data count", "count"},
               {"Word A", "word_a"},
               {"Word B", "word_b"},
               {"Target page", "target_page"},
               {"Target offset", "target_offset"}});
        if (mappings && mappings->IsArray())
        {
            for (const auto &mapping : mappings->GetArray())
            {
                const auto *keys = member(mapping, "keys");
                if (!keys || !keys->IsArray())
                    continue;
                const auto key = valueText(mapping, "offset");
                const auto label = str(mapping, "interpolation") + " curve   byte " + key;
                rui_tutorial_open("stock curve");
                if (ImGui::TreeNode(label.c_str()))
                {
                    RSR_TUT_CONTROL_N("nativerui.mapping.stock.", key);
                    if (std::erase(ruiTutorialRows, "stock key")) ruiTutorialRows.push_back("key");
                    J draft;
                    const auto *edits = member(project, "mapping_edits");
                    const auto *saved = edits ? member(*edits, key.c_str()) : nullptr;
                    draft.CopyFrom(saved ? *saved : *keys, draft.GetAllocator());
                    if (rui_curve_keys(draft, str(mapping, "interpolation") == "Hermite", draft.GetAllocator()))
                    {
                        rui_member(rui_object(project, "mapping_edits", alloc), key.c_str(), alloc)
                            .CopyFrom(draft, alloc);
                        dirty = true;
                    }
                    ImGui::TreePop();
                }
                else RSR_TUT_CONTROL_N("nativerui.mapping.stock.", key);
            }
        }
        {
            const unsigned stockCurves = mappings && mappings->IsArray() ? mappings->Size() : 0;
            bool linear = rui_button("Add linear curve");
            RSR_TUT_CONTROL("nativerui.mapping.linear");
            ImGui::SameLine();
            bool cubic = rui_button("Add Hermite curve");
            RSR_TUT_CONTROL("nativerui.mapping.hermite");
            if (linear || cubic)
            {
                auto &curves = rui_member(project, "new_mapping_curves", alloc);
                if (!curves.IsArray())
                    curves.SetArray();
                if (curves.Size() < 256)
                {
                    J curve;
                    curve.Parse(
                        cubic ? R"({"channels":1,"interpolation":"Hermite","keys":[)"
                                R"({"time":0.0,"values":[0.0],"tangents":[0.0]},)"
                                R"({"time":1.0,"values":[1.0],"tangents":[0.0]}]})"
                              : R"({"channels":1,"interpolation":"Linear","keys":[)"
                                R"({"time":0.0,"values":[0.0]},{"time":1.0,"values":[1.0]}]})");
                    curves.PushBack(V(curve, alloc), alloc);
                    dirty = true;
                }
            }
            if (project.HasMember("new_mapping_curves") && project["new_mapping_curves"].IsArray())
            {
                auto &curves = project["new_mapping_curves"];
                int remove = -1;
                for (unsigned i = 0; i < curves.Size(); ++i)
                {
                    auto &curve = curves[i];
                    ImGui::PushID(static_cast<int>(i));
                    const auto title = str(curve, "interpolation") + " curve " + std::to_string(stockCurves + i);
                    rui_tutorial_open("new curve"); if (str(curve, "interpolation") == "Hermite") rui_tutorial_open("new Hermite");
                    if (curve.IsObject() && curve.HasMember("keys") && ImGui::TreeNode(title.c_str()))
                    {
                        if (std::erase(ruiTutorialRows, "new key") || (str(curve, "interpolation") == "Hermite" && std::erase(ruiTutorialRows, "hermite key"))) ruiTutorialRows.push_back("key");
                        int channels =
                            curve.HasMember("channels") && curve["channels"].IsInt() ? curve["channels"].GetInt() : 1;
                        ImGui::SetNextItemWidth(140.f);
                        if (ImGui::InputInt("Channels", &channels))
                        {
                            channels = std::clamp(channels, 1, 64);
                            curve["channels"].SetInt(channels);
                            for (auto &key : curve["keys"].GetArray())
                            {
                                for (const auto *field : {"values", "tangents"})
                                {
                                    if (!key.HasMember(field) || !key[field].IsArray())
                                        continue;
                                    auto &values = key[field];
                                    while (values.Size() > static_cast<unsigned>(channels))
                                        values.PopBack();
                                    while (values.Size() < static_cast<unsigned>(channels))
                                        values.PushBack(0.f, alloc);
                                }
                            }
                            dirty = true;
                        }
                        RSR_TUT_TARGET("nativerui.curve.channels");
                        dirty |= rui_curve_keys(curve["keys"], str(curve, "interpolation") == "Hermite", alloc);
                        if (rui_button("Remove curve"))
                            remove = static_cast<int>(i);
                        RSR_TUT_TARGET("nativerui.curve.remove");
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                if (remove >= 0)
                {
                    curves.Erase(curves.Begin() + remove);
                    dirty = true;
                }
            }
        }
    }
    if (section == 7)
    {
        table("pointers", member(project, "relocations"),
              {{"Source page", "source_page"},
               {"Source offset", "source_offset"},
               {"Target page", "target_page"},
               {"Target offset", "target_offset"}});
    }
    if (section == 8)
    {
        const auto &sections = project["sections"];
        static std::string lastPath, selected, bytes;
        if (lastPath != path)
        {
            lastPath = path;
            selected.clear();
            bytes.clear();
        }
        for (auto it = sections.MemberBegin(); it != sections.MemberEnd(); ++it)
        {
            const std::string name = it->name.GetString();
            const auto label = name + " (" + valueText(it->value, "size") + " bytes)";
            if (ImGui::Selectable(label.c_str(), selected == name))
            {
                selected = name;
                try
                {
                    auto input = open_rui_section(path, it->value);
                    static constexpr unsigned limit = 4096;
                    unsigned char data[limit];
                    input.read(reinterpret_cast<char *>(data), limit);
                    const auto size = unsigned(input.gcount());
                    bytes.clear();
                    constexpr char hexDigits[] = "0123456789ABCDEF";
                    for (unsigned i = 0; i < size; ++i)
                    {
                        bytes += hexDigits[data[i] >> 4];
                        bytes += hexDigits[data[i] & 15];
                        bytes += (i % 16 == 15) ? '\n' : ' ';
                    }
                    if (size == limit && input.peek() != EOF)
                        bytes += "\nShowing the first 4096 bytes.";
                }
                catch (const std::exception &error)
                {
                    bytes = error.what();
                }
            }
            RSR_TUT_CONTROL_N("nativerui.raw.", name);
        }
        if (!bytes.empty())
        {
            ImGui::Separator();
            ImGui::TextUnformatted(bytes.c_str());
        }
    }
    sides.hold();
    ImGui::EndChild();
    // Single shared preview; image-layer editing overlays it.
    ImGui::SetCursorPos({start.x + outlineWidth + gap, start.y});
    look.reset();
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        rui_look::fill(at, {at.x + previewWidth, at.y + space.y}, rui_look::kDeep);
    }
    ImGui::BeginChild("native-preview", {previewWidth, space.y}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("nativerui.preview");
    if (section == 1)
    {
        native_rui_preview::draw(preview, overlay);
        if (!native_rui_preview::preview_ready(preview))
        {
            const auto available = ImGui::GetContentRegionAvail();
            const auto scale = std::max(1.f, std::min(available.x, available.y * imageWidth / imageHeight)) / imageWidth;
            const auto low = ImGui::GetCursorScreenPos();
            const ImVec2 extent{imageWidth * scale, imageHeight * scale};
            const ImVec2 origin{low.x + std::max(0.f, available.x - extent.x) * .5f,
                                low.y + std::max(0.f, available.y - extent.y) * .5f},
                end{origin.x + extent.x, origin.y + extent.y};
            ImGui::SetCursorScreenPos(origin);
            ImGui::InvisibleButton("Image editing canvas", extent);
            auto *painter = ImGui::GetWindowDrawList();
            painter->PushClipRect(origin, end, true);
            painter->AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_WindowBg));
            painter->AddRect(origin, end, ImGui::GetColorU32(ImGuiCol_Border));
            overlay(*painter, origin, end, ImGui::IsItemHovered());
            painter->PopClipRect();
        }
    }
    else if (section == 0)
        native_rui_preview::draw(preview, {}, worldProjection ? &*worldProjection : nullptr,
                                 inlinePreview ? &*inlinePreview : nullptr);
    else
        native_rui_preview::draw(preview);
    ImGui::EndChild();
    ImGui::SetCursorPos({start.x + outlineWidth, start.y});
    sides.divider(true, space.y);
    ImGui::SetCursorPos({start.x + space.x - sectionWidth - gap, start.y});
    sides.divider(false, space.y);
    // Preview options come last, because an option can replace the preview.
    ImGui::SetCursorPos({start.x, optionsTop});
    rui_look::fill({shell.x + 16 * s, ImGui::GetCursorScreenPos().y},
                   {shell.x + outlineWidth - 16 * s, ImGui::GetCursorScreenPos().y + s}, rui_look::kFrame);
    look.emplace(true);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * s, 12 * s});
    ImGui::BeginChild("native-options", {outlineWidth, std::max(ImGui::GetFrameHeight() * 6.f, start.y + space.y - optionsTop)},
                      ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("nativerui.options");
    if (previewToolbar)
        previewToolbar();
    sides.hold();
    native_rui_preview::draw_options(preview, change,
                                     section != 1 && !(section == 0 && (worldProjection || inlinePreview)));
    ImGui::EndChild();
}
