// Inside porting_ui: the start page in place of an empty queue. Words come from report_view.json, pictures from the
// installed source game; without it the page keeps its buttons and cards.
{
    const ImVec2 room = ImGui::GetContentRegionAvail();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::BeginChild("report-start", room, 0);
    ImGui::PopStyleVar();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    auto *draw = ImGui::GetWindowDrawList();
    const float u = m.scale, reelH = 348 * u, W = ImGui::GetContentRegionAvail().x;
    const auto lead = plate::type(plate::Face::Body, 20);
    const auto leadLines = plate::wrap(lead, report_view::words({"start", "text"}), 560 * u);
    // Words above, 4 buttons below. A short window makes the buttons lower, a shorter one scrolls.
    const float wordsH = (32 + 88 + 20 + 16) * u + 28 * u * float(leadLines.size()), waysH = (80 + 3 * 64) * u;
    const float heroH = std::max(room.y - reelH, wordsH + waysH * .7f), fit = std::min(1.f, (heroH - wordsH) / waysH);
    const auto *examples = report_game::picks();
    const auto modelOf = [&](const std::optional<report_game::Pick> &pick) {
        stage::ModelSource source;
        if (pick)
            source.name = pick->name, source.packages = report_game::packages().get().packages;
        return source;
    };
    const auto hero = examples ? modelOf(examples->hero) : stage::ModelSource();
    const auto second = examples ? modelOf(examples->second) : stage::ModelSource();
    const auto rig = examples ? modelOf(examples->rig) : stage::ModelSource();
    const auto *surface = report_game::surface(4);
    const std::string gameName = report_view::words({"game", "label"});
    const auto swatch = [&](std::size_t i) {
        if (!surface || i >= surface->textures.size())
            return ui::ThumbResult{};
        const auto &tex = surface->textures[i];
        return ui::thumbnail(tex.key, [&] {
            ui::ThumbSource source;
            source.dds = tex.dds;
            source.label = tex.name;
            return source;
        });
    };

    // The hero: 1 model on its way through the gate.
    const ImVec2 heroEnd{o.x + W, o.y + heroH};
    stage::Crossing crossing;
    crossing.source = hero;
    crossing.position = report_view::number("stage", "start_position");
    crossing.wide = report_view::number("stage", "start_width");
    crossing.left = std::min(.6f, 620 * u / W);
    const auto shown = stage::crossing("hero", crossing, view.camera, o, heroEnd);
    view.settling = !examples || (examples->hero && !surface) || shown.pending || shown.image.pending;
    if (shown.facts)
    {
        const auto &f = *shown.facts;
        stage::sign({o.x + std::max(640 * u, W * .373f), o.y + 24 * u}, gameName + " " + path_text(path_utf8(f.name).stem(), false),
                    f.format + ", " + stage::grouped(f.triangles) + " triangles", stage::kOrange);
        const std::string made = f.skins > 1 ? "RMDL with its " + std::to_string(f.skins) + " skins" : "RMDL";
        const auto size = stage::sign_size("Apex Season 3", made);
        stage::sign({heroEnd.x - size.x - 24 * u, heroEnd.y - size.y - 20 * u}, "Apex Season 3", made, stage::kMint);
        const char *const turn = "Drag to turn", *const zoom = "Scroll to zoom";
        const auto hint = stage::sign_size(turn, zoom);
        const float hintX = o.x + std::max(640 * u, W * .373f);
        // On a narrow window it stands above the Season 3 sign.
        const bool beside = hintX + hint.x + 16 * u <= heroEnd.x - size.x - 24 * u;
        stage::sign({hintX, heroEnd.y - hint.y - (beside ? 20 * u : size.y + 28 * u)}, turn, zoom, stage::kOrange);
    }
    float y = o.y + 32 * u;
    const float x = o.x + 40 * u, wayW = std::min(480 * u, W - 80 * u);
    plate::fill(plate::plate_shape({x, y}, {x + 72 * u, y + 72 * u}, 0, 12 * u), stage::kInk);
    ui::draw_module_icon(draw, ui::Module::RePort, {x + 36 * u, y + 36 * u}, 60 * u, plate::kWhite);
    plate::text(plate::type(plate::Face::Saira, 44), {x + 88 * u, y}, 72 * u, stage::kInk, report_view::words({"start", "title"}));
    y += 88 * u;
    for (const auto &line : leadLines)
        plate::text(lead, {x, y}, 28 * u, stage::kInk, line), y += 28 * u;
    y += 20 * u;
    const auto way = [&](const char *id, ui::Icon icon, const char *label, const char *detail, bool first) {
        const ImVec2 p{x, y}, q{x + wayW, y + (first ? 80 : 56) * u * fit};
        const bool hit = plate::area(id, p, q);
        const bool hover = ImGui::IsItemHovered(), nav = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
        const ImU32 ink = first ? stage::kTealInk : plate::kWhite;
        const auto shape = plate::plate_shape(p, q, 14 * u);
        plate::shadow(p, q, 14 * u);
        plate::fill(shape, first ? (hover ? stage::kTealBright : stage::kTeal) : hover ? stage::kLine : stage::kInk);
        ui::draw_icon(ImGui::GetWindowDrawList(), icon, {p.x + 35 * u, (p.y + q.y) * .5f}, 26 * u, ink);
        const auto side = plate::type(plate::Face::Body, 16);
        const float sideX = q.x - 22 * u - plate::width(side, detail);
        plate::text_within(plate::type(plate::Face::Saira, first ? 26 : 21), {p.x + 66 * u, p.y}, q.y - p.y, sideX - 8 * u, ink,
                           label);
        plate::text(side, {sideX, p.y}, q.y - p.y, first ? stage::kTealInk : stage::kText, detail);
        if (nav)
            stage::frame(shape, stage::kOrange, 2 * u);
        y = q.y + 8 * u * fit;
        return hit;
    };
    int lane = -1;
    if (way("ways-port", ui::Icon::Plus, "Port assets", "Files or a folder", true))
        ImGui::OpenPopup("start-add");
    if (way("ways-model", ui::Icon::Cube, "Convert a model", "MDL or RMDL", false))
        lane = ModelsPage;
    if (way("ways-shaders", ui::Icon::ReShader, "Convert shaders", "One or a batch", false))
        lane = ReportShadersPage;
    if (way("ways-material", ui::Icon::Material, "Convert a material", "VMT or JSON", false))
        lane = ReportMaterialsPage;
    if (ImGui::BeginPopup("start-add"))
    {
        if (ImGui::MenuItem("Add files..."))
            runCommand(PortAddFiles);
        if (ImGui::MenuItem("Add folder..."))
            runCommand(PortAddFolder);
        if (ImGui::MenuItem("Convert an installed TF|2 map..."))
            runCommand(PortTabMap);
        if (ImGui::MenuItem("Open the empty queue"))
            view.start = false;
        ImGui::EndPopup();
    }

    // The reel: what a port does, 1 card per lane or step.
    const ImVec2 r{o.x, heroEnd.y}, rEnd{o.x + W, heroEnd.y + reelH};
    plate::bone(stage::box(r, rEnd), r, rEnd);
    plate::fill({r.x, r.y - 2 * u}, {rEnd.x, r.y}, stage::kInk);
    for (int i = 0; float(i) * 10.6f * u < W - 24 * u; ++i)
    {
        const float tx = r.x + 12 * u + std::round(float(i) * 10.6f * u), len = (i % 10 ? 10 : 16) * u, w = std::max(1.f, 2 * u);
        plate::fill({tx, r.y + 18 * u}, {tx + w, r.y + 18 * u + len}, stage::kInkDim);
        plate::fill({tx, rEnd.y - 18 * u - len}, {tx + w, rEnd.y - 18 * u}, stage::kInkDim);
    }
    const auto cardPicture = [&](const std::string &art, ImVec2 p, ImVec2 q) {
        const ImVec2 mid{(p.x + q.x) * .5f, (p.y + q.y) * .5f};
        const auto strong = plate::type(plate::Face::Semi, 16);
        const auto icon = [&](ui::Icon i) { ui::draw_icon(ImGui::GetWindowDrawList(), i, mid, 72 * u, plate::kWhite); };
        if (art == "model" || art == "shader")
        {
            stage::Crossing c;
            static stage::Camera still;
            c.fixed = true;
            c.wide = 44;
            c.position = .56f;
            if (art == "model")
            {
                c.source = second;
                const auto v = stage::crossing("card-model", c, still, p, q);
                view.settling |= v.pending || v.image.pending;
                if (second.empty())
                    icon(ui::Icon::Cube);
                return;
            }
            const stage::Gate gate{p, q, p.x + (q.x - p.x) * c.position, c.wide * u};
            stage::gate_ground(gate);
            if (surface && surface->guid)
            {
                MaterialPreviewRequest request;
                request.package_set = report_game::packages().get().packages;
                request.guid = surface->guid;
                const auto image = material_preview_studio("card-shader", request, {}, unsigned(q.x - p.x), unsigned(q.y - p.y),
                                                           studio_render::Textured | studio_render::Wire);
                view.settling |= image.pending;
                const auto all = stage::box(p, q);
                if (image.ready & unsigned(studio_render::Textured))
                    for (const auto side : {stage::Side::Source, stage::Side::Target})
                        stage::picture(image.image(studio_render::Textured), p, q, stage::part(all, gate, side));
                if (image.ready & unsigned(studio_render::Wire))
                    stage::picture(image.image(studio_render::Wire), p, q, stage::part(all, gate, stage::Side::Band), stage::kMint);
            }
            else
                icon(ui::Icon::ReShader);
            stage::gate_edges(gate);
        }
        else if (art == "textures")
        {
            const std::size_t n = surface ? surface->textures.size() : 0;
            stage::steel(p, q);
            for (std::size_t i = 0; i < n; ++i)
            {
                const float w = (q.x - p.x) / float(n);
                if (const auto image = swatch(i); image.ready)
                    stage::cover(image, {p.x + w * float(i), p.y}, {p.x + w * float(i + 1) - (i + 1 < n ? 2 * u : 0), q.y});
            }
            if (!n)
                icon(ui::Icon::Texture);
        }
        else if (art == "rig")
        {
            plate::bone(stage::box(p, q), p, q);
            const auto v = stage::model_view("card-rig", rig, {}, {q.x - p.x, q.y - p.y}, studio_render::Clay);
            view.settling |= v.pending || v.image.pending;
            if (v.model && (v.image.ready & unsigned(studio_render::Clay)))
            {
                stage::picture(v.image.image(studio_render::Clay), p, q, stage::box(p, q));
                stage::draw_bones(*v.model, v.image.projection, p, q);
            }
            if (rig.empty())
                ui::draw_icon(ImGui::GetWindowDrawList(), ui::Icon::Sequence, mid, 72 * u, stage::kInk);
        }
        else if (art == "dependencies")
        {
            // A model, 2 of its textures and the plate a missing file gets.
            plate::fill(p, q, stage::kInk);
            const float w = q.x - p.x, rowH = 38 * u, gap = 6 * u, top = mid.y - (3 * rowH + 2 * gap) * .5f, left = p.x + w * .58f,
                        root = p.x + w * .36f;
            const ImVec2 ra{p.x + 10 * u, mid.y - 28 * u}, rb{root, mid.y + 28 * u};
            plate::bone(stage::box(ra, rb), ra, rb);
            if (const auto image = hero.empty() ? ui::ThumbResult{} : stage::model_thumb(hero, {rb.x - ra.x, rb.y - ra.y}); image.ready)
                stage::cover(image, ra, rb);
            else
                ui::draw_icon(ImGui::GetWindowDrawList(), ui::Icon::Cube, {(ra.x + rb.x) * .5f, mid.y}, 32 * u, stage::kInk);
            for (int i = 0; i < 3; ++i)
            {
                const float ry = top + float(i) * (rowH + gap), my = ry + rowH * .5f, turn = (root + left) * .5f, half = u;
                const ImU32 c = i == 2 ? stage::kRed : stage::kMint;
                plate::fill({turn - half, std::min(my, mid.y) - half}, {turn + half, std::max(my, mid.y) + half}, c);
                plate::fill({turn - half, my - half}, {left, my + half}, c);
                const ImVec2 na{left, ry}, nb{q.x - 10 * u, ry + rowH};
                if (i == 2)
                {
                    plate::fill(na, nb, stage::kRed);
                    plate::text_within(strong, {na.x + 12 * u, ry}, rowH, nb.x, plate::kWhite, "Locate...");
                    continue;
                }
                plate::bone(stage::box(na, nb), na, nb);
                if (const auto image = swatch(std::size_t(i)); image.ready)
                    stage::cover(image, na, {na.x + rowH, nb.y});
                plate::text_within(strong, {na.x + rowH + 10 * u, ry}, rowH, nb.x, stage::kInk, "Found");
            }
            plate::fill({root, mid.y - u}, {(root + left) * .5f, mid.y + u}, stage::kMint);
        }
        else if (art == "checked")
        {
            plate::gradient(stage::box(p, q), p, q, 165, stage::teal_stops());
            const std::string names[] = {hero.name.empty() ? "Model" : path_text(path_utf8(hero.name).stem(), false),
                                         surface && surface->guid ? surface->name : "Material",
                                         surface && !surface->textures.empty() ? surface->textures.front().asset : "Texture"};
            const char *const types[] = {"RMDL", "MATL", "TXTR"};
            const float rowH = 36 * u, gap = 6 * u, top = mid.y - (3 * rowH + 2 * gap) * .5f;
            for (int i = 0; i < 3; ++i)
            {
                const ImVec2 na{p.x + 10 * u, top + float(i) * (rowH + gap)}, nb{q.x - 10 * u, na.y + rowH};
                plate::fill(na, nb, stage::kTeal);
                plate::bone(stage::box(na, {na.x + 62 * u, nb.y}), na, {na.x + 62 * u, nb.y});
                plate::text(strong, {na.x + 10 * u, na.y}, rowH, stage::kInk, types[i]);
                plate::text_within(strong, {na.x + 74 * u, na.y}, rowH, nb.x - 34 * u, stage::kTealInk, names[i]);
                stage::tick({nb.x - 20 * u, (na.y + nb.y) * .5f}, stage::kTealInk);
            }
        }
        else
            stage::steel(p, q);
    };
    if (const V *cards = report_view::find({"start", "cards"}); cards && cards->IsArray() && !cards->Empty())
    {
        const float gap = 12 * u, cw = (W - 24 * u - gap * float(cards->Size() - 1)) / float(cards->Size());
        for (rapidjson::SizeType i = 0; i < cards->Size(); ++i)
        {
            const V &card = (*cards)[i];
            const ImVec2 p{std::round(r.x + 12 * u + float(i) * (cw + gap)), r.y + 42 * u}, q{std::round(p.x + cw), p.y + 264 * u};
            const float picY = p.y + 144 * u, capY = picY + 40 * u;
            ImGui::PushID(int(i));
            const bool hit = plate::area("card", p, q);
            const bool hover = ImGui::IsItemHovered(), nav = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
            plate::fill(p, q, stage::kInk);
            ImGui::GetWindowDrawList()->PushClipRect(p, {q.x, picY}, true);
            cardPicture(str(card, "art"), p, {q.x, picY});
            ImGui::GetWindowDrawList()->PopClipRect();
            plate::fill(plate::plate_shape({p.x, picY}, {q.x, capY}, 14 * u), hover ? stage::kTealBright : stage::kTeal);
            plate::text_within(plate::type(plate::Face::Saira, 21), {p.x + 14 * u, picY}, 40 * u, q.x - 16 * u, stage::kTealInk,
                               str(card, "title"));
            const auto body = plate::type(plate::Face::Body, 17);
            float ty = capY + 7 * u;
            const auto words = report_view::card_text(card, s.catalog);
            for (const auto &line : plate::wrap(body, words, cw - 24 * u))
            {
                if (ty + 23 * u > q.y)
                {
                    if (hover)
                        ImGui::SetTooltip("%s", words.c_str());
                    break;
                }
                plate::text(body, {p.x + 14 * u, ty}, 23 * u, plate::kWhite, line);
                ty += 23 * u;
            }
            if (nav)
                stage::frame(stage::box(p, q), stage::kOrange, 2 * u);
            if (hit)
                for (const auto &l : kReportLanes)
                    if (lower(l.label) == str(card, "page"))
                        lane = l.page;
            ImGui::PopID();
        }
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({1, heroH + reelH});
    ImGui::EndChild();
    if (lane >= 0)
    {
        view.start = false;
        if (lane != PortingPage)
            open_report_lane(s, WorkspacePage(lane));
    }
}
