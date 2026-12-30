// The start page: the ways in, the hero effect playing, and the reel of what the module does.
// Every picture, name and number comes from the effects of the loaded packages or of the installed game.
// Included inside EfctEditorWorkspace after universal_efct_sheets.inl.

// Element names without what they only repeat: leading words of the effect's own name, then words every name starts with.
std::vector<std::string> short_names(const EfctDefinition &def)
{
    using Words = std::vector<std::string>;
    const auto split = [](const std::string &name) {
        Words out(1);
        for (const char c : name)
            if (c == '_')
                out.emplace_back();
            else
                out.back() += c;
        return out;
    };
    const auto own = split(def.name);
    std::vector<Words> names;
    for (const auto &el : def.elements)
    {
        auto words = split(el.name);
        if (el.name != def.name)
            while (words.size() > 1 && std::find(own.begin(), own.end(), words.front()) != own.end())
                words.erase(words.begin());
        names.push_back(std::move(words));
    }
    for (;;)
    {
        const Words *first = nullptr;
        bool shared = true;
        for (std::size_t i = 0; i < names.size() && shared; ++i)
            if (def.elements[i].name != def.name)
            {
                first = first ? first : &names[i];
                shared = names[i].size() > 1 && names[i].front() == first->front();
            }
        if (!first || !shared || names.size() < 3)
            break;
        for (std::size_t i = 0; i < names.size(); ++i)
            if (def.elements[i].name != def.name)
                names[i].erase(names[i].begin());
    }
    std::vector<std::string> out;
    for (const auto &words : names)
    {
        std::string name;
        for (const auto &word : words)
            name += (name.empty() ? "" : "_") + word;
        out.push_back(std::move(name));
    }
    return out;
}
// Elements of the hero with a sprite, one for each different sprite, in the order they light.
std::vector<std::size_t> hero_parts(const EfctDefinition &def)
{
    std::vector<std::size_t> out;
    std::set<std::string> seen;
    const auto times = light_times(def);
    for (std::size_t i = 0; i < def.elements.size(); ++i)
        if (!def.elements[i].material.empty() && !def.elements[i].groups[2].empty() && seen.insert(def.elements[i].material).second)
            out.push_back(i);
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) { return times[a] < times[b]; });
    return out;
}
void start_ways(const State &st, ImVec2 o, float h)
{
    const float u = sc(), w = 516 * u;
    const ImVec2 a{o.x + 32 * u, o.y + 32 * u}, b{a.x + w, a.y + h};
    shadow(a, b, 16 * u);
    const auto shape = tag_shape(a, b, 16 * u, 20 * u);
    bone(shape, a, b);
    fill(tag_shape(a, {b.x, a.y + 40 * u}, 16 * u), kInk);
    const float strip = (w - 48 * u - 5 * 8 * u) / 6;
    for (int i = 0; i < 6; ++i)
    {
        const float x = a.x + 24 * u + float(i) * (strip + 8 * u), y = a.y + 14 * u, s = 6 * u;
        fill(Points{{x + s, y}, {x + strip + s, y}, {x + strip - s, y + 12 * u}, {x - s, y + 12 * u}}, kGroupColors[displayGroups[i]]);
    }
    struct Way
    {
        const char *id, *title, *detail;
        kit::Icon icon;
        const char *target;
    };
    static constexpr Way ways[] = {
        {"new", "New effect", "Blank, or from a template", kit::Icon::ReIgnite, "New effect"},
        {"loaded", "Open from loaded packages", "Every effect ReSearch has open", kit::Icon::Cube, "Open loaded"},
        {"rpak", "Open RPak", "Pick an effect from any Season 3 package", kit::Icon::Folder, "Open RPak"},
        {"json", "Open JSON", "Carry on with a saved effect", kit::Icon::File, "Open JSON"}};
    const float each = (h - 40 * u) / 408; // 120 and 3 times 96
    float y = a.y + 40 * u;
    for (int i = 0; i < 4; ++i)
    {
        const auto &way = ways[i];
        const float rowH = (i ? 96 : 120) * each;
        const ImVec2 p{a.x, y}, q{b.x, y + rowH};
        const bool hit = area(way.id, p, q);
        RSR_TUT_TARGET_N("reignite.start.", way.id);
        const bool over = hovered();
        if (!i)
            fill(p, q, over ? kHover : kAccent);
        else
        {
            if (over)
                fill(p, {q.x, i == 3 ? q.y - 20 * u : q.y}, rgb(0x1d1e20, 24));
            fill(p, {q.x, p.y + 2 * u}, kInk);
        }
        const ImVec2 c{p.x + 43 * u, (p.y + q.y) * .5f};
        if (!i) // a starburst, the mark of the module
            for (int k = 0; k < 8; ++k)
            {
                const float t = float(k) * IM_PI / 4, x = std::cos(t), z = std::sin(t);
                dl()->AddLine({c.x + x * 5 * u, c.y + z * 5 * u}, {c.x + x * 13 * u, c.y + z * 13 * u}, kOnAccent, 2.5f * u);
            }
        else
            kit::draw_icon(dl(), way.icon, c, 30 * u, kInk);
        const float titleH = (i ? 30 : 36) * u, top = c.y - (titleH + 22 * u) * .5f;
        text_within(saira(i ? 23.f : 30.f), {p.x + 80 * u, top}, titleH, q.x - 12 * u, i ? kInk : kOnAccent, way.title);
        text_within(body(17), {p.x + 80 * u, top + titleH}, 22 * u, q.x - 12 * u, i ? kInkDim : kOnAccentDim, way.detail);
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
        y += rowH;
    }
}
void start_stage(const State &st, ID3D11Device *device, ImVec2 a, ImVec2 b)
{
    const float u = sc();
    auto &q = studio();
    fill(a, b, kStage);
    auto *d = dl();
    const ImVec2 in{a.x + 3 * u, a.y + 3 * u}, out{b.x - 3 * u, b.y - 3 * u};
    d->PushClipRect(in, out, true);
    const float w = out.x - in.x, h = out.y - in.y;
    const Shown *hero = q.showcase && !q.showcase->shown.empty() ? &q.showcase->shown.front() : nullptr;
    if (hero && w > 1 && h > 1)
    {
        // The effect burns right of the words: its scene is the right part of the stage when there is room for both.
        const float left = std::max(0.f, std::min(w * .36f, w - 720 * u));
        const float cw = w - left;
        if (auto *view = hero_canvas(device, unsigned(cw), unsigned(h)))
            d->AddImage((ImTextureID)(uintptr_t)view, {in.x + left, in.y}, out);
        if (left > 0)
            d->AddRectFilledMultiColor({in.x + left, in.y}, {in.x + left + 120 * u, out.y}, kStage, rgb(0x0a0b0e, 0),
                                       rgb(0x0a0b0e, 0), kStage);
    }
    const ImVec2 logo{in.x + 24 * u, in.y + 18 * u};
    kit::draw_module_icon(d, kit::Module::ReIgnite, {logo.x + 44 * u, logo.y + 44 * u}, 88 * u, kWhite);
    text(saira(42), {logo.x + 106 * u, logo.y}, 46 * u, kWhite, "Light it. Watch it.");
    text(saira(42), {logo.x + 106 * u, logo.y + 46 * u}, 46 * u, kWhite, "Take it apart.");
    float y = logo.y + 106 * u;
    for (const auto &line :
         wrap(body(20), "Build and edit particle effects for Apex Season 3 and see every change burn in the live preview.",
              std::min(500 * u, w - 48 * u)))
    {
        text(body(20), {logo.x, y}, 28 * u, kText, line);
        y += 28 * u;
    }
    if (hero)
    {
        const auto parts = hero_parts(hero->def);
        const auto names = short_names(hero->def);
        const std::size_t parents = std::count_if(hero->def.elements.begin(), hero->def.elements.end(),
                                                  [](const EfctElement &el) { return !el.children.empty() && el.groups[2].empty(); });
        const std::size_t elements = hero->def.elements.size() - parents;
        const std::string lines[] = {hero->def.name,
                                     counted(elements, "element", "elements") +
                                         (parents == 1 ? " and their parent" : parents ? " and " + grouped(parents) + " parents" : ""),
                                     "About " + grouped(hero->peak.particles) + " particles at " + format("%.2f", hero->peak.time) + " s"};
        float nameW = width(saira(19), lines[0]);
        for (int i = 1; i < 3; ++i)
            nameW = std::max(nameW, width(body(16), lines[i]));
        const ImVec2 nb{out.x - 16 * u, out.y - 16 * u}, na{nb.x - nameW - 28 * u, nb.y - 80 * u};
        const float shellTop = out.y - 16 * u - 147 * u;
        if (shellTop > y + 8 * u)
            for (std::size_t k = 0; k < parts.size(); ++k)
            {
                const auto &el = hero->def.elements[parts[k]];
                const ImVec2 p{in.x + 24 * u + float(k) * 118 * u, shellTop}, r{p.x + 108 * u, p.y + 147 * u};
                if (r.x > std::min(na.x - 12 * u, in.x + w * .5f))
                    break;
                bone(tag_shape(p, r, 10 * u), p, r);
                fill(tag_shape(p, {r.x, p.y + 12 * u}, 10 * u), kAccent);
                element_picture(q.showcase->packages, el, element_tint(el), {p.x + 6 * u, p.y + 12 * u}, {r.x - 6 * u, p.y + 96 * u});
                text_within(saira(17), {p.x + 8 * u, p.y + 98 * u}, 24 * u, r.x - 6 * u, kInk, names[parts[k]]);
                text_within(body(16), {p.x + 8 * u, p.y + 122 * u}, 19 * u, r.x - 6 * u, kInkDim,
                            grouped(std::size_t(el.maximum_particles)) + " max");
            }
        fill(na, nb, rgb(0x1b1c20, 235));
        text_right(saira(19), nb.x - 14 * u, na.y + 8 * u, 24 * u, kWhite, lines[0]);
        text_right(body(16), nb.x - 14 * u, na.y + 32 * u, 20 * u, kText, lines[1]);
        text_right(body(16), nb.x - 14 * u, na.y + 52 * u, 20 * u, kText, lines[2]);
    }
    else
    {
        const bool busy = q.worker.valid() || q.audition || ui().loader.valid();
        text(body(17), {in.x + 24 * u, out.y - 40 * u}, 24 * u, kDim,
             busy ? "Lighting an effect from your packages." : "Open a package to see its effects burn here.");
    }
    d->PopClipRect();
    d->AddRect(a, b, kBorder, 0, 0, 3 * u);
    (void)st;
}
// The six pictures of the reel. Each draws in its own black box.
void reel_picture(int card, ImVec2 a, ImVec2 b)
{
    const float u = sc();
    auto &q = studio();
    const float w = b.x - a.x, h = b.y - a.y;
    auto quiet = [&](kit::Icon icon) { kit::draw_icon(dl(), icon, centre(a, b), 48 * u, kLine); };
    const Shown *hero = q.showcase && !q.showcase->shown.empty() ? &q.showcase->shown.front() : nullptr;
    if (card == 0)
    {
        const float cw = (w - 4 * u) / 3, ch = (h - 2 * u) / 2;
        bool any = false;
        for (std::size_t i = 0; i < kGalleryPictures; ++i)
        {
            const ImVec2 p{a.x + float(i % 3) * (cw + 2 * u), a.y + float(i / 3) * (ch + 2 * u)};
            // The hero burns above, so the gallery starts after it when there are enough others.
            const std::size_t skip = q.showcase && q.showcase->shown.size() > kGalleryPictures ? 1 : 0;
            any |= draw_picture(still(shown_key(i + skip)), p, {p.x + cw, p.y + ch});
        }
        for (int i = 1; i < 3; ++i)
            fill({a.x + float(i) * (cw + 2 * u) - 2 * u, a.y}, {a.x + float(i) * (cw + 2 * u), b.y}, rgb(0x24272b));
        fill({a.x, a.y + ch}, {b.x, a.y + ch + 2 * u}, rgb(0x24272b));
        if (!any)
            quiet(kit::Icon::Grid);
    }
    else if (card == 1)
    {
        const auto *sc_ = schema();
        if (!sc_)
            return quiet(kit::Icon::List);
        std::size_t most = 1;
        for (int g : displayGroups)
            most = std::max(most, sc_->in_group(g).size());
        const float line = (h - 14 * u) / 6;
        const float full = std::max(10 * u, w - 141 * u - 44 * u);
        for (int i = 0; i < 6; ++i)
        {
            const int g = displayGroups[i];
            const auto n = sc_->in_group(g).size();
            const ImVec2 p{a.x + 8 * u, a.y + 7 * u + float(i) * line}, r{p.x + 125 * u, p.y + line - 3 * u};
            const ImU32 c = kGroupColors[g];
            fill(p, r, c);
            text_within(semi(14), {p.x + 7 * u, p.y}, r.y - p.y, r.x, kInk, ee::kGroupNames[g]);
            const float bar = full * float(n) / float(most);
            fill({r.x + 3 * u, p.y}, {r.x + 3 * u + bar, r.y}, ui::with_alpha(c, .5f));
            text(saira(17), {r.x + 10 * u + bar, p.y}, r.y - p.y, kWhite, grouped(n));
        }
    }
    else if (card == 2)
    {
        if (!hero)
            return quiet(kit::Icon::Play);
        const float cw = (w - 4 * u) / 3;
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 p{a.x + float(i) * (cw + 2 * u), a.y};
            draw_picture(still(kFireKeys[i]), p, {p.x + cw, b.y - 14 * u});
        }
        fill({a.x, b.y - 30 * u}, b, rgb(0xd9dcdf));
        const float step = w / 24;
        for (int k = 0; k <= 24; ++k)
        {
            const float x = a.x + float(k) * step;
            fill({x, b.y - (k % 4 == 0 ? 16 : 8) * u}, {x + 1.5f * u, b.y}, kInk);
        }
        for (int i = 0; i < 3; ++i)
        {
            const auto label = format("%.2f", fire_time(hero->peak, i));
            const float tw = width(saira(17), label) + 14 * u, x = a.x + float(i) * (cw + 2 * u) + (cw - tw) * .5f;
            fill({x, b.y - 28 * u}, {x + tw, b.y - 6 * u}, kAccent);
            text(saira(17), {x + 7 * u, b.y - 28 * u}, 22 * u, kOnAccent, label);
        }
    }
    else if (card == 3)
    {
        if (!hero)
            return quiet(kit::Icon::Link);
        const auto times = light_times(hero->def);
        auto parts = hero_parts(hero->def);
        std::erase_if(parts, [&](std::size_t i) { return times[i] < 0; });
        // Different moments say more than 3 sprites that light together.
        std::vector<std::size_t> pick;
        for (const bool fresh : {true, false})
            for (const auto i : parts)
            {
                const bool have = std::find(pick.begin(), pick.end(), i) != pick.end();
                const bool same = std::any_of(pick.begin(), pick.end(), [&](std::size_t k) { return times[k] == times[i]; });
                if (pick.size() < 3 && !have && (!fresh || !same))
                    pick.push_back(i);
            }
        std::sort(pick.begin(), pick.end(), [&](std::size_t x, std::size_t y) { return times[x] < times[y]; });
        cord({a.x + 8 * u, a.y + 14 * u}, {b.x - 8 * u, a.y + 26 * u});
        const float gap = 11 * u, cw = (w - 20 * u - 2 * gap) / 3;
        for (std::size_t k = 0; k < pick.size(); ++k)
        {
            const ImVec2 p{a.x + 10 * u + float(k) * (cw + gap), a.y + 40 * u}, r{p.x + cw, b.y - 10 * u};
            cord({(p.x + r.x) * .5f - 6 * u, a.y + 20 * u}, {(p.x + r.x) * .5f + 6 * u, p.y});
            fill(p, r, kAccent);
            const auto &el = hero->def.elements[pick[k]];
            element_picture(q.showcase->packages, el, element_tint(el), {p.x + 4 * u, p.y + 4 * u}, {r.x - 4 * u, r.y - 26 * u});
            const auto label = seconds(times[pick[k]]) + " s";
            text(saira(17), {(p.x + r.x - width(saira(17), label)) * .5f, r.y - 26 * u}, 26 * u, kOnAccent, label);
        }
    }
    else if (card == 4)
    {
        if (!draw_picture(still(kGridKey), a, b))
            quiet(kit::Icon::Sun);
        // The preview's own starting light, on the ranges of the Scene panel.
        const SceneLighting light;
        const std::pair<const char *, float> rows[] = {
            {"Key light", light.key_intensity / 4}, {"Bloom", light.bloom_strength / 1.5f}, {"Exposure", (light.exposure - .25f) / 2.75f}};
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 p{a.x + 8 * u, a.y + (62 + 27 * float(i)) * u}, r{p.x + 130 * u, p.y + 24 * u};
            fill(p, r, rgb(0xe6e1d3));
            text(semi(14), {p.x + 8 * u, p.y}, 24 * u, kInk, rows[i].first);
            const float x = r.x - 54 * u, y = p.y + 12 * u, k = x + 46 * u * std::clamp(rows[i].second, 0.f, 1.f);
            fill({x, y - 1.5f * u}, {x + 46 * u, y + 1.5f * u}, kInk);
            fill({k - 3 * u, y - 7 * u}, {k + 3 * u, y + 7 * u}, kAccent);
        }
    }
    else
    {
        const float s = std::min(w / 282, h / 148);
        const ImVec2 o{a.x + (w - 282 * s) * .5f, a.y + (h - 148 * s) * .5f};
        auto p = [&](float x, float y) { return ImVec2{o.x + x * s, o.y + y * s}; };
        fill(p(10, 22), p(114, 126), kAccent);
        fill(p(16, 28), p(108, 94), kStage);
        if (!draw_picture(still(kFireKeys[1]), p(16, 28), p(108, 94)))
            kit::draw_icon(dl(), kit::Icon::Bolt, p(62, 61), 34 * s, kDim);
        auto t = saira(18);
        text(t, {p(62, 0).x - width(t, "Effect") * .5f, p(0, 95).y}, 30 * s, kOnAccent, "Effect");
        fill(p(122, 66), p(139, 82), kHot);
        fill(Points{p(138, 52), p(160, 74), p(138, 96)}, kHot);
        fill(Points{p(168, 46), p(220, 22), p(272, 46), p(272, 104), p(220, 128), p(168, 104)}, rgb(0xbdb8aa));
        fill(Points{p(168, 46), p(220, 22), p(272, 46), p(220, 70)}, rgb(0xf1ede1));
        fill(Points{p(168, 46), p(220, 70), p(220, 128), p(168, 104)}, rgb(0xdcd7c9));
        fill(Points{p(190, 36), p(200, 31), p(252, 55), p(242, 60)}, kAccent);
        fill(Points{p(242, 60), p(252, 55), p(252, 71), p(242, 76)}, kAccent);
        // The word lies on the left face, which falls 24 for every 52 across.
        const auto face = saira(17);
        const ImVec2 at = p(174, 74);
        const int first = dl()->VtxBuffer.Size;
        text(face, at, 24 * s, kInk, "RPAK");
        for (int i = first; i < dl()->VtxBuffer.Size; ++i)
            dl()->VtxBuffer[i].pos.y += (dl()->VtxBuffer[i].pos.x - at.x) * (24.f / 52);
    }
}
// Shows the subject of a start page card on the open effect.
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
        s.dock = "Lighting";
    else if (card == 5)
        save_into_rpak(st);
}
// A card opens what it names: card 0 the effects of its package, the others their subject on the effect that burns on
// this page. With no package to take one from, the subject opens on the new effect.
void open_card(const State &st, int card)
{
    auto &s = ui();
    auto &q = studio();
    if (s.loader.valid())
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
    s.sourcePackage = package;
    adopt_document({hero->def}, false, package, 0);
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
    auto &q = studio();
    const auto *sc_ = schema();
    std::size_t operators = 0;
    if (sc_)
        for (int g = 0; g < kGroups; ++g)
            operators += sc_->in_group(g).size();
    struct Card
    {
        std::string title, text;
    };
    const Card cards[] = {
        {"Open any game effect",
         q.showcase && q.showcase->effects
             ? counted(q.showcase->effects, "effect", "effects") + " in " + q.showcase->package + ", ready to open, change or add to your own."
             : "Every effect in a package, ready to open, change or add to your own."},
        {operators ? grouped(operators) + " operators" : "Operators",
         "Every one the game has, in " + std::to_string(kGroups) + " groups, searchable, with named fields."},
        {"Fire it live", "Loop it, scrub it, or slow it to 0.05x. The same seed repeats the same burst."},
        {"Chain it", "Link elements to a parent and set when each one goes off."},
        {"Set the scene", "Lights, reflections, bloom and exposure, or hold it on a weapon."},
        {"Put it in the game", "Save into a package as a copy or in place, with a backup."}};
    constexpr int kCards = int(std::size(cards));
    int columns = kCards;
    while (columns > 1 && (w - 16 * u * float(columns + 1)) / float(columns) < 210 * u)
        columns = (columns + 1) / 2;
    const float cw = (w - 16 * u * float(columns + 1)) / float(columns);
    std::size_t lines = 1;
    for (const auto &card : cards)
        lines = std::max(lines, wrap(body(18), card.text, cw - 32 * u).size());
    const float cardH = (42 + 8 + 148 + 8 + 12) * u + float(lines) * 24 * u;
    const int rows = (kCards + columns - 1) / columns;
    const float reelH = 40 * u + float(rows) * (cardH + 16 * u) + float(rows - 1) * 26 * u;
    const bool narrow = w < 1100 * u; // the stage goes below the box
    const float heroH = narrow ? 1000 * u : std::max(516 * u, view.y - reelH);
    // Hero.
    steel(o, {o.x + w, o.y + heroH});
    const float boxH = narrow ? 448 * u : std::min(heroH - 68 * u, 560 * u);
    start_ways(st, o, boxH);
    const ImVec2 stageA = narrow ? ImVec2{o.x + 16 * u, o.y + 516 * u} : ImVec2{o.x + 640 * u, o.y + 16 * u};
    start_stage(st, device, stageA, {o.x + w - 16 * u, o.y + heroH - 16 * u});
    // Reel.
    const float top = o.y + heroH;
    const ImVec2 ra{o.x, top}, rb{o.x + w, std::max(top + reelH, o.y + view.y)};
    gradient(plate_shape(ra, rb, 0), ra, rb, 180, {{0, 0x2d3136}, {1, 0x1f2226}});
    fill(ra, {rb.x, ra.y + 3 * u}, rgb(0x24272b));
    const float line = top + 21 * u;
    for (int i = 0; i < kCards; ++i)
    {
        const int r = i / columns;
        const ImVec2 a{o.x + 16 * u + float(i % columns) * (cw + 16 * u), top + 43 * u + float(r) * (cardH + 42 * u)}, b{a.x + cw, a.y + cardH};
        const float mid = (a.x + b.x) * .5f;
        cord({mid - 6 * u, r ? a.y - 42 * u : line}, {mid + 6 * u, a.y + 1});
        ImGui::PushID(i);
        const bool hit = area("card", a, b);
        const bool over = hovered();
        ImGui::PopID();
        bone(tag_shape(a, b, 14 * u), a, b);
        fill(tag_shape(a, {b.x, a.y + 42 * u}, 14 * u), over ? kHover : kAccent);
        text_within(saira(21), {a.x + 18 * u, a.y}, 42 * u, b.x - 10 * u, kOnAccent,
                    !i && width(saira(21), cards[i].title) > cw - 28 * u ? "Any game effect" : cards[i].title);
        const ImVec2 pa{a.x + 8 * u, a.y + 42 * u}, pb{b.x - 8 * u, pa.y + 148 * u};
        fill(pa, pb, kStage);
        dl()->PushClipRect(pa, pb, true);
        reel_picture(i, pa, pb);
        dl()->PopClipRect();
        float y = pb.y + 8 * u;
        for (const auto &textLine : wrap(body(18), cards[i].text, cw - 32 * u))
        {
            text(body(18), {a.x + 16 * u, y}, 24 * u, rgb(0x34363a), textLine);
            y += 24 * u;
        }
        if (hit)
            open_card(st, i);
    }
    cord({o.x, line - 6 * u}, {o.x + w, line + 6 * u});
    if (!narrow)
    {
        const float x = o.x + 592 * u, y = o.y + 32 * u + 40 * u + 60 * u * (boxH - 40 * u) / (408 * u);
        cord({o.x + 548 * u, y - 6 * u}, {x + 6 * u, y + 6 * u});
        cord({x - 6 * u, y - 6 * u}, {x + 6 * u, line});
        spark({x, line});
    }
    ImGui::SetCursorScreenPos({o.x, std::max(top + reelH, o.y + view.y) - 1});
    ImGui::Dummy({1, 1});
}
