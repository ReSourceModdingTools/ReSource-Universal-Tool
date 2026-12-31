// The start page: the ways in, the hero effect playing, and the reel of what the module does.
// Every picture, name and number comes from the effects of the loaded packages or of the installed game.
// Included inside EfctEditorWorkspace after universal_efct_sheets.inl.

void open_card(const State &st, int card);
constexpr float kWayHeight = 62;
void start_ways(const State &st, ImVec2 a, float w)
{
    const float u = sc();
    struct Way
    {
        const char *id, *title, *detail;
        kit::Icon icon;
    };
    static constexpr Way ways[] = {{"new", "New effect", "Blank, or from a template", kit::Icon::ReIgnite},
                                   {"loaded", "Open from loaded packages", "Every effect ReSearch has open", kit::Icon::Cube},
                                   {"rpak", "Open RPak", "Pick an effect from any Season 3 package", kit::Icon::Folder},
                                   {"json", "Open JSON", "Carry on with a saved effect", kit::Icon::File}};
    for (int i = 0; i < 4; ++i)
    {
        const auto &way = ways[i];
        const ImVec2 p{a.x, a.y + float(i) * kWayHeight * u}, q{p.x + w, p.y + (kWayHeight - 2) * u};
        const bool hit = area(way.id, p, q);
        RSR_TUT_TARGET_N("reignite.start.", way.id);
        const bool over = hovered();
        if (!i || over)
            fill(p, q, i ? kRowHover : over ? kHover : kAccent, 5 * u);
        kit::draw_icon(dl(), way.icon, {p.x + 28 * u, (p.y + q.y) * .5f}, 22 * u, i ? kText : kOnAccent);
        text_within(semi(19), {p.x + 56 * u, p.y + 6 * u}, 26 * u, q.x - 12 * u, i ? kText : kOnAccent, way.title);
        text_within(body(16), {p.x + 56 * u, p.y + 31 * u}, 22 * u, q.x - 12 * u, i ? kDim : kOnAccentDim, way.detail);
        if (hit)
            switch (i)
            {
            case 0:
                ui().openNewPopup = true;
                break;
            case 1:
                open_loaded(st);
                break;
            case 2:
                open_rpak_dialog();
                break;
            default:
                open_json();
            }
    }
}
// The hero effect burns from left to the edge; a click opens it.
void start_stage(const State &st, ID3D11Device *device, ImVec2 a, ImVec2 b, float left)
{
    const float u = sc();
    auto &q = studio();
    fill(a, b, kStage);
    const Shown *hero = q.showcase && !q.showcase->shown.empty() ? &q.showcase->shown.front() : nullptr;
    const float w = b.x - left, h = b.y - a.y;
    if (w > 1 && h > 1)
        q.stage = {w, h};
    RSR_TUT_TARGET_RECT("reignite.stage", ImVec2(left, a.y), b);
    const auto fade = [&] {
        if (left > a.x)
            dl()->AddRectFilledMultiColor({left, a.y}, {left + 120 * u, b.y}, kStage, rgb(0x0a0b0e, 0), rgb(0x0a0b0e, 0), kStage);
    };
    // Before the hero plays: its picture from the last time, or the first one made of the effects it is chosen from.
    const auto meanwhile = [&] { return draw_picture(still(q.showcase || q.kept ? kHeroKey : q.first), {left, a.y}, b); };
    if (!hero && w > 1 && h > 1 && meanwhile())
    {
        fade();
        if (q.kept)
        {
            text_right(semi(19), b.x - 28 * u, b.y - 72 * u, 26 * u, kText, q.kept->hero);
            text_right(body(16), b.x - 28 * u, b.y - 46 * u, 22 * u, kDim, counted(q.kept->elements, "element", "elements"));
        }
        return;
    }
    if (!hero || w <= 1 || h <= 1)
    {
        const bool busy = q.worker.valid() || q.recall.valid() || q.audition || ui().loader.valid();
        const std::string line = busy ? "Lighting an effect from your packages." : "Open a package to see its effects burn here.";
        text_right(body(16), b.x - 28 * u, b.y - 44 * u, 24 * u, kDim, line);
        return;
    }
    const bool hit = area("hero", {left, a.y}, b);
    const bool over = hovered();
    auto *d = dl();
    d->PushClipRect(a, b, true);
    if (auto *view = hero_canvas(device, unsigned(w), unsigned(h)))
        d->AddImage((ImTextureID)(uintptr_t)view, {left, a.y}, b);
    else
        meanwhile();
    fade();
    const std::string about = counted(hero->def.elements.size(), "element", "elements") + ", click to open";
    text_right(semi(19), b.x - 28 * u, b.y - 72 * u, 26 * u, over ? kHot : kText, hero->def.name);
    text_right(body(16), b.x - 28 * u, b.y - 46 * u, 22 * u, kDim, about);
    d->PopClipRect();
    if (hit)
        open_card(st, -1);
}
// The 6 pictures of the reel. Each draws in its own black box.
void reel_picture(int card, ImVec2 a, ImVec2 b)
{
    const float u = sc();
    auto &q = studio();
    const float w = b.x - a.x;
    auto quiet = [&](kit::Icon icon) { kit::draw_icon(dl(), icon, centre(a, b), 48 * u, kLine); };
    const Shown *hero = q.showcase && !q.showcase->shown.empty() ? &q.showcase->shown.front() : nullptr;
    // The hero burns above, so the pictures start after it when there are enough others.
    const std::size_t shown = q.showcase ? q.showcase->shown.size() : q.kept ? q.kept->chosen.size() : 0;
    const std::size_t skip = shown > kGalleryPictures ? 1 : 0;
    // Until the first choice is made: the effects it is made from, as they are drawn.
    const auto gallery = [&](std::size_t i) { return still(shown ? shown_key(i + skip) : try_key(i)); };
    const float third = (w - 4 * u) / 3;
    if (card == 0)
    {
        bool any = false;
        for (std::size_t i = 0; i < 3; ++i)
        {
            const ImVec2 p{a.x + float(i) * (third + 2 * u), a.y};
            any |= draw_picture(gallery(i), p, {p.x + third, b.y});
        }
        if (!any)
            quiet(kit::Icon::Grid);
    }
    else if (card == 1)
    {
        if (!draw_picture(gallery(3), a, b))
            quiet(kit::Icon::List);
    }
    else if (card == 2)
    {
        if (!hero && !q.kept)
            return quiet(kit::Icon::Play);
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 p{a.x + float(i) * (third + 2 * u), a.y};
            draw_picture(still(kFireKeys[i]), p, {p.x + third, b.y});
            text(body(16), {p.x + 8 * u, b.y - 26 * u}, 22 * u, kText, format("%.2f", hero ? fire_time(hero->peak, i) : q.kept->fire[std::size_t(i)]) + " s");
        }
    }
    else if (card == 3)
    {
        if (!hero && !q.kept)
            return quiet(kit::Icon::Link);
        const auto part = [&](std::size_t k, double time, const auto &draw) {
            const ImVec2 p{a.x + float(k) * (third + 2 * u), a.y};
            draw(p, ImVec2{p.x + third, b.y});
            text(body(16), {p.x + 8 * u, b.y - 26 * u}, 22 * u, kText, seconds(time) + " s");
        };
        if (!hero)
        {
            for (std::size_t k = 0; k < q.kept->parts.size(); ++k)
                part(k, q.kept->parts[k].time,
                     [&](ImVec2 p, ImVec2 to) { draw_picture(still(part_key(k)), p, to, q.kept->parts[k].tint); });
            return;
        }
        const auto times = light_times(hero->def);
        const auto pick = chain_parts(hero->def);
        for (std::size_t k = 0; k < pick.size(); ++k)
        {
            const auto &el = hero->def.elements[pick[k]];
            const auto tint = element_tint(el);
            part(k, times[pick[k]], [&](ImVec2 p, ImVec2 to) {
                if (!q.kept || !draw_picture(still(part_key(k)), p, to, tint))
                    element_picture(q.showcase->packages, el, tint, p, to);
            });
        }
    }
    else if (card == 4)
    {
        if (!draw_picture(still(kGridKey), a, b))
            quiet(kit::Icon::Sun);
    }
    else if (!draw_picture(gallery(4), a, b) && !draw_picture(still(kFireKeys[1]), a, b))
        quiet(kit::Icon::Upload);
}
// Shows the subject of a start page card on the open effect; -1 is the effect itself.
void show_card(const State &st, int card)
{
    auto &s = ui();
    const auto *d = current();
    if (!d)
        return;
    set_preset(card == 2 ? 2 : 0);
    if (card == 1)
        open_add_operator(s.sel.doc, d->def.elements.empty() ? -1 : 0, -1);
    else if (card == 2)
        s.playing = s.loop = true;
    else if (card == 3)
    {
        const auto &elements = d->def.elements;
        const auto parent = std::find_if(elements.begin(), elements.end(), [](const EfctElement &el) { return !el.children.empty(); });
        if (parent != elements.end())
            s.sel = {s.sel.doc, int(parent - elements.begin()), -1, -1, 0};
        s.lastSel = s.sel;
        s.propTab = PropElement;
    }
    else if (card == 4)
        s.dock = "Look";
    else if (card == 5)
        save_into_rpak(st);
}
// A card opens what it names: card 0 the effects of its package, the others their subject on the effect that burns on
// this page. With no package to take one from, the subject opens on the new effect.
void open_card(const State &st, int card)
{
    auto &s = ui();
    auto &q = studio();
    if (s.loader.valid() || (q.kept && !q.showcase))
    {
        kit::notify(kit::NotifyKind::Info, "Packages are still loading", "Try again in a moment.");
        return;
    }
    const auto set = active_packages(st);
    rebuild_assets(set);
    const Shown *hero = q.showcase && !q.showcase->shown.empty() ? &q.showcase->shown.front() : nullptr;
    const bool loaded = !s.efctAssets.empty();
    if (card == 0)
    {
        if (loaded || !q.showcase || q.showcase->file.empty())
            open_loaded(st);
        else
            start_load({q.showcase->file}, s.packages); // the list opens when it is read
        return;
    }
    if (!hero)
    {
        s.startCard = card;
        s.openNewPopup = true;
        return;
    }
    const auto package = hero->package;
    adopt_document({hero->def}, false, package, 0, true, package);
    s.status = "Opened " + hero->def.name;
    if (!loaded)
    {
        s.loadBehind = true;
        start_load({package}, s.packages);
    }
    show_card(st, card);
}
void start_page(const State &st, ID3D11Device *device)
{
    const float u = sc();
    const ImVec2 view = ImGui::GetWindowSize();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = view.x;
    const auto *sc_ = schema();
    std::size_t operators = 0;
    if (sc_)
        for (int g = 0; g < kGroups; ++g)
            operators += sc_->in_group(g).size();
    struct Card
    {
        std::string title, text;
    };
    const Card cards[] = {{"Any game effect", "Open it, change it, add it to your own"},
                          {operators ? grouped(operators) + " operators" : "Operators", "Every one the game has, with search"},
                          {"Fire it live", "Loop it, scrub it, slow it down"},
                          {"Chain it", "Children go off when you say"},
                          {"Set the scene", "Light, bloom, or on a weapon"},
                          {"Put it in the game", "Save into a package, with a backup"}};
    constexpr int kCards = int(std::size(cards));
    const float side = 32 * u, gap = 20 * u, most = w - 2 * side;
    int columns = kCards;
    while (columns > 1 && (most - gap * float(columns - 1)) / float(columns) < 210 * u)
        columns = (columns + 1) / 2;
    const float cw = (most - gap * float(columns - 1)) / float(columns);
    std::size_t lines = 1;
    for (const auto &card : cards)
        lines = std::max(lines, wrap(body(16), card.text, cw).size());
    const float pictureH = 128 * u, cardH = pictureH + 38 * u + float(lines) * 22 * u;
    const int rows = (kCards + columns - 1) / columns;
    const float reelH = 28 * u + float(rows) * (cardH + 20 * u);
    // The words and the 4 ways in.
    const bool narrow = w < 980 * u; // the effect burns below them
    const float waysW = narrow ? most : 500 * u;
    const auto about = wrap(body(), "Build and edit particle effects for Season 3.", waysW);
    const float wordsH = 2 * 46 * u + 12 * u + float(about.size()) * 26 * u + 20 * u, blockH = wordsH + 4 * kWayHeight * u;
    const float fireH = narrow ? 380 * u : 0;
    const float heroH = std::max(blockH + 56 * u + fireH, view.y - reelH);
    start_stage(st, device, {o.x, o.y + (narrow ? heroH - fireH : 0)}, {o.x + w, o.y + heroH},
                narrow ? o.x : o.x + std::max(side + waysW + 24 * u, w * .36f));
    if (narrow)
        fill(o, {o.x + w, o.y + heroH - fireH}, kStage);
    const float x = o.x + (narrow ? side : 2 * side);
    float y = narrow ? o.y + 28 * u : o.y + (heroH - blockH) * .5f;
    text(saira(40), {x, y}, 46 * u, kWhite, "Light it. Watch it.");
    text(saira(40), {x, y + 46 * u}, 46 * u, kWhite, "Take it apart.");
    y += 104 * u;
    for (const auto &line : about)
    {
        text(body(), {x, y}, 26 * u, kDim, line);
        y += 26 * u;
    }
    start_ways(st, {x, y + 20 * u}, waysW);
    // The fuse, burnt up to the spark, and what the module does.
    const float top = o.y + heroH, bottom = std::max(top + reelH, o.y + view.y);
    fill({o.x, top}, {o.x + w, bottom}, kPanel);
    for (int i = 0; i < kCards; ++i)
    {
        const ImVec2 a{o.x + side + float(i % columns) * (cw + gap), top + 28 * u + float(i / columns) * (cardH + 20 * u)},
            b{a.x + cw, a.y + cardH};
        ImGui::PushID(i);
        const bool hit = area("card", a, b);
        const bool over = hovered();
        ImGui::PopID();
        const ImVec2 pb{b.x, a.y + pictureH};
        fill(a, pb, kStage, 4 * u);
        dl()->PushClipRect(a, pb, true);
        reel_picture(i, a, pb);
        RSR_TUT_TARGET_RECT_N("reignite.reel.", std::to_string(i), a, pb);
        dl()->PopClipRect();
        if (over)
            dl()->AddRect(a, pb, kAccent, 4 * u, 0, 2 * u);
        text_within(semi(19), {a.x, pb.y + 8 * u}, 28 * u, b.x, over ? kHot : kText, cards[i].title);
        float line = pb.y + 36 * u;
        for (const auto &part : wrap(body(16), cards[i].text, cw))
        {
            text(body(16), {a.x, line}, 22 * u, kDim, part);
            line += 22 * u;
        }
        if (hit)
            open_card(st, i);
    }
    const float burnt = o.x + w * .3f;
    cord({o.x, top - 5 * u}, {burnt, top + 5 * u}, true);
    cord({burnt, top - 5 * u}, {o.x + w, top + 5 * u});
    spark({burnt, top});
    ImGui::SetCursorScreenPos({o.x, bottom - 1});
    ImGui::Dummy({1, 1});
}
