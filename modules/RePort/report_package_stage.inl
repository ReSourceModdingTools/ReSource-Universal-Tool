// Inside porting_ui: the picture of the selected asset with the gate, or the empty queue.
if (view.items.empty() && !view.inspecting && !view.logDock)
{
    const ImVec2 a = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail(), b{a.x + size.x, a.y + size.y};
    stage::Gate gate{a, b, a.x + size.x * report_view::number("stage", "blocked_position"),
                     report_view::number("stage", "blocked_width") * m.scale};
    ImGui::GetWindowDrawList()->PushClipRect(a, b, true);
    stage::gate_ground(gate);
    stage::gate_edges(gate);
    ImGui::GetWindowDrawList()->PopClipRect();
    const float width = std::min(620 * m.scale, size.x - 2 * m.space_l);
    ImGui::SetCursorScreenPos({a.x + (size.x - width) * .5f, a.y + std::max(m.space_l, (size.y - 330 * m.scale) * .4f)});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, stage::kInkPlate);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24 * m.scale, 20 * m.scale});
    ImGui::BeginChild("report-empty", {width, 0}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
    ImGui::PopStyleVar();
    if (!view.inspectError.empty())
    {
        stage::heading("The files could not be checked", {}, 26);
        ImGui::TextWrapped("%s", view.inspectError.c_str());
        ImGui::Dummy({0, m.space_s});
        if (ui::primary_button("Check again"))
            runCommand(PortReinspect);
        ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Open log"))
            runCommand(PortToggleLog);
        ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Clear queue"))
            runCommand(PortClear);
    }
    else
    {
        stage::heading("Port assets to Apex Season 3", {}, 26);
        ImGui::TextWrapped("Add TF|2 models, materials, textures or a whole folder. RePort checks every asset before you press "
                           "Port.");
        ImGui::Dummy({0, m.space_s});
        const bool inlineButtons = ImGui::GetContentRegionAvail().x >=
                                   ImGui::CalcTextSize("Add filesAdd folderAssets saved by ReSearch").x + 6 * m.space_l + 2 * m.space_s;
        if (ui::primary_button("Add files"))
            runCommand(PortAddFiles);
        if (inlineButtons)
            ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Add folder"))
            runCommand(PortAddFolder);
        if (inlineButtons)
            ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Assets saved by ReSearch"))
            runCommand(PortReSearch);
    }
    ImGui::Dummy({0, m.space_s});
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = 130 * m.scale;
        if (stage::drop_area("report-drop", "Drop files or folders here", p, {p.x + ImGui::GetContentRegionAvail().x, p.y + h}) &&
            !active)
            runCommand(PortAddFiles);
        RSR_TUT_TARGET("report.drop_empty");
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
else
{
    const float room = ImGui::GetContentRegionAvail().y;
    // The log takes the larger part of the page while it is open.
    const float benchH = stage::bench_height(room, view.logDock ? .625f : .4f);
    ImGui::BeginChild("report-preview", {0, room - benchH}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 a = ImGui::GetWindowPos(), all = ImGui::GetWindowSize();
    const float strip = 52 * m.scale;
    const ImVec2 b{a.x + all.x, a.y + all.y - strip};
    auto *draw = ImGui::GetWindowDrawList();
    const auto model = focus ? port_model_source(*focus) : stage::ModelSource();
    const ui::ThumbKey imageKey = !focus ? 0 : focus->thumb ? focus->thumb : focus->textureThumb;
    const bool blocked = focus && !porting && focus->attention();
    const std::string targetSign = target == "apex-s3" ? "Apex Season 3" : target;
    const auto blockedSign = [&](float right, float top) {
        if (!blocked)
            return;
        const std::string why = !focus->missing.empty() ? port_count(focus->missing.size(), "file") + " missing"
                                : focus->unsupported    ? "RUT cannot convert this"
                                                        : focus->statusLabel;
        stage::sign({right - stage::sign_size("Left out", why).x, top}, "Left out", why, stage::kRed);
    };
    const auto signs = [&](int shown) {
        const float y = b.y - 58 * m.scale - 16 * m.scale;
        if (shown != stage::ShowTarget)
        {
            const std::string version = view.facts && !view.facts->format.empty() ? view.facts->format
                                        : !focus->source.empty()                  ? focus->source
                                                                                  : "Version not known";
            // The game a file version belongs to is page data.
            auto game = report_view::words({"versions", version.c_str()});
            if (focus->research)
                game = "ReSearch export";
            stage::sign({a.x + 16 * m.scale, y}, game.empty() ? "Source" : game, version, stage::kOrange);
        }
        if (shown != stage::ShowSource && !blocked)
        {
            const std::string version = focus->target.empty() ? (target == "apex-s3" ? "RPAK v8" : target) : focus->target;
            const std::string detail = focus->converted ? version + ", converted" : version;
            stage::sign({b.x - 16 * m.scale - stage::sign_size(targetSign, detail).x, y}, targetSign, detail, stage::kMint);
        }
    };
    std::vector<stage::Figure> figures;
    view.facts = nullptr;
    if (view.inspecting || !focus)
    {
        stage::Gate gate{a, b, a.x + all.x * report_view::number("stage", "split_position"),
                         report_view::number("stage", "split_width") * m.scale};
        draw->PushClipRect(a, b, true);
        stage::gate_ground(gate);
        stage::gate_edges(gate);
        draw->PopClipRect();
        const auto body = plate::type(plate::Face::Body, 19);
        const std::string line = view.inspecting ? view.summary : "Select an asset";
        const float w = std::min(plate::width(body, line), all.x - 80 * m.scale), x = (a.x + b.x - w) * .5f,
                    y = (a.y + b.y - 48 * m.scale) * .5f;
        plate::fill({x - 20 * m.scale, y}, {x + w + 20 * m.scale, y + 48 * m.scale}, stage::kInkPlate, 4 * m.scale);
        plate::text_within(body, {x, y}, 48 * m.scale, x + w + 2, stage::kText, line);
    }
    else if (!model.empty())
    {
        stage::Crossing crossing;
        crossing.source = model;
        if (const auto made = view.run.outputs.find(focus->path); made != view.run.outputs.end() && !made->second.empty())
            crossing.target.path = made->second.front();
        crossing.shown = view.shown;
        crossing.style = view.style;
        crossing.blocked = blocked;
        crossing.wide = report_view::number("stage", porting ? "port_width" : blocked ? "blocked_width" : "split_width");
        crossing.position = report_view::number("stage", blocked ? "blocked_position" : "split_position");
        if (porting)
        {
            // The gate crosses the model as the port advances; it stays inside the picture at both ends.
            crossing.shown = stage::ShowSplit;
            const float edge = (crossing.wide * m.scale * .5f + (b.y - a.y) * .25f) / std::max(1.f, all.x);
            crossing.position = std::clamp(view.run.progress, std::min(.5f, edge), std::max(.5f, 1 - edge));
        }
        const auto shownModel = stage::crossing("asset", crossing, view.camera, a, b);
        view.facts = shownModel.facts;
        view.settling |= shownModel.pending || shownModel.image.pending;
        if (shownModel.facts)
            figures = stage::figures_of(*shownModel.facts);
        const std::vector<std::string> sides{"Source", "Split", "Season 3"}, styles{"Textured", "Wireframe", "Bones"};
        const ImVec2 tools{a.x + 16 * m.scale, a.y + 16 * m.scale};
        if (!porting)
            stage::choice("shown", &view.shown, sides, tools);
        const float frameW = stage::small_button_width("Frame"), styleW = stage::choice_width(styles),
                    styleX = b.x - 16 * m.scale - frameW - 6 * m.scale - styleW,
                    sidesEnd = tools.x + (porting ? 0 : stage::choice_width(sides) + 8 * m.scale);
        // A narrow page puts the second bar below the first.
        const float styleY = styleX < sidesEnd ? tools.y + 48 * m.scale : tools.y;
        stage::choice("style", &view.style, styles, {std::max(tools.x, styleX), styleY});
        if (stage::small_button("frame", "Frame", {b.x - 16 * m.scale - frameW, styleY}, {b.x - 16 * m.scale, styleY + 40 * m.scale}))
            view.camera.view = {};
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Reset the view. Drag to turn, scroll to zoom");
        blockedSign(b.x - 16 * m.scale, styleY + 52 * m.scale);
        signs(crossing.shown);
        if (porting)
        {
            const float h = b.y - a.y, x = a.x + all.x * crossing.position - h * .25f, half = 60 * m.scale;
            stage::percent_plate({std::clamp(x, a.x + half, std::max(a.x + half, b.x - half)), b.y - 40 * m.scale},
                                 view.run.progress);
        }
    }
    else
    {
        if (imageKey)
        {
            plate::fill(a, b, stage::kGround);
            if (view.inspectorFor != imageKey)
            {
                view.inspectorFor = imageKey;
                view.inspectorName = focus->thumb ? focus->title : path_text(path_utf8(focus->texture).filename());
                view.inspector = {};
                view.inspector.key = imageKey;
                view.inspector.source.file = path_utf8(focus->thumb ? focus->path : focus->texture);
                view.inspector.source.label = focus->thumb ? focus->path : focus->texture;
                view.inspector.name = view.inspectorName.c_str();
            }
            ImGui::SetCursorScreenPos({a.x + 12 * m.scale, a.y + 8 * m.scale});
            ui::InspectorOptions options;
            options.show_info = b.y - a.y > 360 * m.scale;
            ui::texture_inspector("report-inspector", view.inspector,
                                  {b.x - a.x - 24 * m.scale, b.y - a.y - 12 * m.scale}, options);
        }
        else
        {
            stage::Gate gate{a, b,
                             a.x + all.x * report_view::number("stage", blocked ? "blocked_position" : "split_position"),
                             report_view::number("stage", blocked ? "blocked_width" : "split_width") * m.scale};
            draw->PushClipRect(a, b, true);
            stage::gate_ground(gate);
            const float size = std::min(180 * m.scale, (b.y - a.y) * .4f);
            ui::draw_icon(draw, focus->icon, {(a.x + gate.x) * .5f - gate.wide * .5f, (a.y + b.y) * .46f}, size, stage::kInk);
            stage::gate_edges(gate, blocked);
            draw->PopClipRect();
            blockedSign(b.x - 16 * m.scale, a.y + 16 * m.scale);
            signs(stage::ShowSplit);
        }
        if (porting)
            stage::percent_plate({(a.x + b.x) * .5f, b.y - 16 * m.scale}, view.run.progress);
    }
    if (figures.empty() && focus)
        for (const auto &[value, label] : {std::pair<const std::string &, const char *>{focus->subtitle, "Type"},
                                           {focus->fileSize, "Size"},
                                           {focus->source, "Source"},
                                           {focus->target, "Target"},
                                           {focus->action, "Conversion"}})
            if (!value.empty())
                figures.push_back({value, label});
    plate::fill({a.x, b.y}, {b.x, b.y + strip}, stage::kInkPlate);
    if (!figures.empty())
        stage::figures({a.x, b.y}, {b.x, b.y + strip}, figures);
    RSR_TUT_TARGET_WINDOW("report.panel.preview");
    ImGui::EndChild();
#include "report_package_bench.inl"
}
