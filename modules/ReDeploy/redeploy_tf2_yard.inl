/* Drawing of the TF|2 content offer in the yard: 2 containers in the bay, the TF|2 ticket, the list of source files, the
   steps and the note beside the history. Included by redeploy_yard.inl inside namespace redeploy::yard. The words of each
   state are the data file's offerViews.<state>; {name} parts come from the worker's answers. */

/* Row of the data file's offerViews that fits the offer now. */
std::string offer_view(const Offer &o)
{
    switch (o.step)
    {
    case Step::Checking: return "checking";
    case Step::Porting: return "porting";
    case Step::Placing: return "placing";
    case Step::Done: return "done";
    case Step::Failed: return "failed";
    default: break;
    }
    bool offer = false, blocked = false, missing = false, error = false;
    for (const auto &n : o.needs)
    {
        const auto state = check_state(n);
        offer |= state == "offer";
        blocked |= state == "blocked";
        missing |= state == "no_source";
        error |= !n.error.empty();
    }
    return offer ? "offer" : error ? "error" : missing ? "noSource" : blocked ? "blocked" : "complete";
}
/* "1 model" or "12 models" from the data file's offerCounts. */
std::string counted(const char *what, int n)
{
    const V *e = entry("offerCounts", what);
    return e ? fmt(text_of(member(*e, n == 1 ? "one" : "many")), {{"n", std::to_string(n)}}) : std::to_string(n);
}
int content_number(const Ui &u, const Need &n)
{
    if (const V *m = local_mod(u, n))
        return int(num(member(*m, "order"))) + 1;
    int next = int(count(mods(u)));
    for (const auto &c : plan_crates(u))
        next = std::max(next, c.number);
    return next + 1;
}
/* 0-based step the worker is in; the number of steps when all are through. */
int offer_step(const Offer &o)
{
    const V *steps = pm("offerSteps");
    const int n = steps && steps->IsArray() ? int(steps->Size()) : 0;
    if (o.step == Step::Done)
        return n;
    if (o.step != Step::Porting && o.step != Step::Placing)
        return -1;
    const std::string now = o.step == Step::Placing ? "install" : o.phase;
    for (int i = 0; i < n; ++i)
        if (text_of(member((*steps)[i], "key")) == now)
            return i;
    return 0; // the worker is starting
}
std::string offer_fill(const Ui &u, std::string t)
{
    if (t.find('{') == std::string::npos)
        return t;
    const auto &o = u.offer;
    const auto &c = o.tally;
    std::string error = o.error;
    for (const auto &n : o.needs)
        if (error.empty())
            error = n.error;
    const V *steps = pm("offerSteps");
    const int step = offer_step(o), all = steps && steps->IsArray() ? int(steps->Size()) : 0;
    const std::string phase = steps && step >= 0 && step < all ? text_of(member((*steps)[step], "now")) : std::string();
    const Need &n = o.needs[std::min(o.at, o.needs.size() - 1)];
    const std::pair<const char *, std::string> vars[] = {
        {"source", tf2_label(u)},
        {"mods", counted("mods", int(o.needs.size()))},
        {"assets", counted("assets", c.needed)},
        {"made", std::to_string(c.made)},
        {"missing", counted("assets", c.missing)},
        {"can", std::to_string(c.can)},
        {"files", counted("files", c.can + c.cannot)},
        {"models", counted("models", c.models)},
        {"materials", counted("materials", c.materials)},
        {"step", std::to_string(std::clamp(step + 1, 1, std::max(1, all)))},
        {"steps", std::to_string(all)},
        {"phase", phase},
        {"container", std::to_string(content_number(u, n))},
        {"error", error}};
    for (const auto &[key, value] : vars)
        t = fmt(std::move(t), {{key, value}});
    return t;
}
std::string offer_text(const Ui &u, const char *key)
{
    const V *view = entry("offerViews", offer_view(u.offer));
    return view ? offer_fill(u, text_of(member(*view, key))) : std::string();
}

// ---------------------------------------------------------------- bay
/* Left edge of the 2 containers in the bay, or less than its left edge when they do not fit beside the text. */
float offer_pair(ImVec2 a, ImVec2 b, float cw)
{
    const float s = sc(), pair = cw * 2 + 32 * s, side = px("offerSideLeast"), w = b.x - a.x;
    if ((w - pair) * .5f >= side)
        return a.x + (w - pair) * .5f;
    return w - pair - 16 * s >= side ? b.x - 16 * s - pair : a.x - 1;
}
void ghost_crate(ImVec2 a, float w, const Crate &c)
{
    const float s = sc(), h = px("containerHeight"), line = 3 * s;
    const ImVec2 b{a.x + w, a.y + h};
    const ImU32 ink = col("ghostLine");
    for (float x = a.x; x < b.x; x += 16 * s)
        fill({x, a.y}, {std::min(x + 8 * s, b.x), b.y}, ui::with_alpha(ink, .07f));
    for (float x = a.x; x < b.x; x += 14 * s)
        for (const float y : {a.y, b.y - line})
            fill({x, y}, {std::min(x + 9 * s, b.x), y + line}, ink);
    for (float y = a.y; y < b.y; y += 14 * s)
        for (const float x : {a.x, b.x - line})
            fill({x, y}, {x + line, std::min(y + 9 * s, b.y)}, ink);
    const auto stencil = type(Face::Stencil, 40), semi = type(Face::Semi, 16);
    const auto n = slot_number(c.number);
    text(stencil, at(a, 14, 14), 40 * s, ink, n);
    const float room = b.x - 14 * s - (a.x + 32 * s + width(stencil, n));
    const float pillW = std::min(width(semi, c.pill.label) + 18 * s, room);
    if (!c.pill.label.empty() && pillW > 0)
    {
        const ImVec2 p{b.x - 14 * s - pillW, a.y + 21 * s};
        fill(p, {p.x + pillW, p.y + 26 * s}, tone_part(c.pill.tone, "pillFill"));
        text_within(semi, at(p, 9, 0), 26 * s, p.x + pillW - 4 * s, tone_part(c.pill.tone, "pillText"), c.pill.label);
    }
    text_within(type(Face::Semi, 18), at(a, 16, 64), 23 * s, b.x - 14 * s, ink, c.title);
    flow(type(Face::Mono, 16), at(a, 16, 88), 21 * s, w - 30 * s, ink, c.sub, 2);
}
/* The mod's own container. */
Crate need_crate(const Ui &u, const Need &n)
{
    Crate c;
    bool known = false;
    if (u.install.open)
        for (const auto &x : plan_crates(u))
            if (x.sub == n.folder)
            {
                c = x;
                known = true;
            }
    if (const V *m = known ? nullptr : find_mod(u, n.folder))
    {
        c = crate_of(u, *m);
        known = true;
    }
    if (!known) // installed a moment ago, before the next scan
    {
        c.number = std::max(1, content_number(u, n) - 1);
        c.state = text_of(pm(u.offer.enable ? "installEnabledState" : "installDisabledState"));
        c.title = n.title;
        c.sub = n.folder;
    }
    if (const auto pill = offer_text(u, "modPill"); !pill.empty())
        c.pill = {pill, text_of(member(*entry("offerViews", offer_view(u.offer)), "modTone"))};
    return c;
}
/* The offer of the first mod; its container is ready once it is in the game. */
void offer_crates(const Ui &u, float x, float y, float cw)
{
    const float s = sc();
    const auto &o = u.offer;
    const Need &n = o.needs[std::min(o.at, o.needs.size() - 1)];
    draw_crate({x, y}, cw, need_crate(u, n), false);
    const ImVec2 m{x + cw + 16 * s, y + px("containerHeight") * .5f};
    fill({m.x - 12 * s, m.y - 3 * s}, {m.x + 12 * s, m.y + 3 * s}, col("ghostLine"));
    fill({m.x - 3 * s, m.y - 12 * s}, {m.x + 3 * s, m.y + 12 * s}, col("ghostLine"));
    Crate c;
    c.number = content_number(u, n);
    const ImVec2 p{x + cw + 32 * s, y};
    if (n.placed)
    {
        c.look = "localContent";
        c.state = text_of(pm(o.enable ? "installEnabledState" : "installDisabledState"));
        c.title = n.id + tf2_text(u, "local_id_suffix");
        c.sub = n.local;
        c.pill = {txt("localOnly"), "local"};
        return draw_crate(p, cw, c, false);
    }
    c.title = fmt(txt("contentTitle"), {{"source", tf2_label(u)}});
    c.sub = offer_text(u, "content");
    c.pill = {offer_text(u, "contentPill"), "local"};
    ghost_crate(p, cw, c);
}
void offer_bay(Ui &u, State &s_, ImVec2 a, ImVec2 b, float cw)
{
    const float s = sc();
    auto &in = u.install;
    brackets(a, b, col("gold"), 43);
    enum class Act
    {
        None,
        Port,
        Decline,
        Choose,
        Close,
        Back,
        Retry
    };
    struct Btn
    {
        const char *id;
        std::string label;
        bool strong, enabled;
        Act act;
    };
    const auto view = offer_view(u.offer);
    const bool planned = in.open && in.hasPlan && in.error.empty() && !in.job.valid() && !in.again && !u.installing;
    const auto label = [&](const char *key) { return offer_fill(u, txt(key)); };
    std::vector<Btn> list;
    if (view == "offer")
        list.push_back({"##offer-port", label("offerPort"), true, !in.open || planned, Act::Port});
    if (view == "noSource" || view == "blocked" || view == "error")
        list.push_back({"##offer-choose", label("offerChoose"), true, true, Act::Choose});
    if (view == "failed")
        list.push_back({"##offer-retry", label("offerRetry"), true, !in.job.valid() && !in.again, Act::Retry});
    if (in.open && view != "porting" && view != "placing" && view != "done")
        list.push_back({"##offer-decline", label("offerDecline"), false, planned && !locked(u), Act::Decline});
    if (view == "porting")
        list.push_back({"##offer-back", label("cancel"), false, true, Act::Back});
    else
        list.push_back({"##offer-close", label(in.open || view == "checking" || view == "placing" ? "cancel" : "offerClose"), false,
                        !u.installing && !u.offer.placing, Act::Close});

    Act act = Act::None;
    /* Buttons in as many rows as the width asks for; returns the height. */
    auto buttons = [&](float x0, float y, float w, bool draw) {
        float x = x0, top = y;
        for (const auto &one : list)
        {
            const float bw = yard_button_width(one.label, one.strong);
            if (x > x0 && x + bw > x0 + w)
            {
                x = x0;
                top += 50 * s;
            }
            if (draw && yard_button(one.id, one.label, {x, top}, one.strong, one.enabled, false, col("tf2")))
                act = one.act;
            x += bw + 12 * s;
        }
        return top + 44 * s - y;
    };
    const float pair = offer_pair(a, b, cw), pairEnd = pair + cw * 2 + 32 * s, h = b.y - a.y;
    const bool drawn = pair >= a.x, three = drawn && b.x - pairEnd > 17 * s;
    const float left = a.x + 28 * s, textW = std::max(1.f, (drawn ? pair : b.x) - 24 * s - left);
    const auto title = type(Face::Saira, 26), body = type(Face::Body, 16);
    const ImU32 ink = col("floorInk");
    std::string first = offer_text(u, "body"), second = offer_text(u, "more"), note = offer_text(u, "note");
    if (offer_waits_for_game(u) || (u.running == Running::Yes && view == "offer"))
        note = txt("planGameRunning");
    if (!in.queue.empty())
        second += (second.empty() ? "" : " ") +
                  fmt(txt(in.queue.size() == 1 ? "planQueueOne" : "planQueueMany"), {{"n", std::to_string(in.queue.size())}}) + ".";
    const auto lines = [&](const std::string &t) { return t.empty() ? 0 : int(wrap(body, t, textW, true).size()); };
    const float actionsH = three ? 0 : buttons(left, 0, textW, false) + 8 * s;
    const int fits = std::max(1, int((h - 20 * s - 34 * s - actionsH) / (22 * s)));
    const int one = std::min(lines(first), fits), two = std::min(lines(second), fits - one);
    float y = a.y + std::max(8 * s, (h - 34 * s - 22 * s * float(one + two) - actionsH) * .5f);
    const ImVec2 top{left, y};
    y += flow(title, {left, y}, 32 * s, textW, ink, offer_text(u, "head"), 1) + 2 * s;
    if (one)
        y += flow(body, {left, y}, 22 * s, textW, ink, first, one, true);
    if (two > 0)
        y += flow(body, {left, y}, 22 * s, textW, ink, second, two, true);
    if (one + two < lines(first) + lines(second) && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(top, {left + textW, y}))
        ImGui::SetTooltip("%s\n%s", first.c_str(), second.c_str());
    if (drawn)
        offer_crates(u, pair, a.y, cw);
    if (three)
    {
        const float x = pairEnd + 26 * s, w = std::max(1.f, b.x - 16 * s - x), bh = buttons(x, 0, w, false);
        const int rows = note.empty() ? 0 : std::clamp(int(wrap(body, note, w).size()), 1, std::max(1, int((h - bh - 14 * s) / (22 * s))));
        const float by = a.y + std::max(4 * s, (h - bh - 6 * s - 22 * s * float(rows)) * .5f);
        buttons(x, by, w, true);
        if (rows)
            flow(body, {x, by + bh + 6 * s}, 22 * s, w, ink, note, rows);
    }
    else
        buttons(left, y + 8 * s, textW, true);
    switch (act) // last: these change the offer that was drawn
    {
    case Act::Port: offer_port(u, s_); break;
    case Act::Decline: offer_decline(u, s_); break;
    case Act::Choose:
        if (auto folder = pick(true); !folder.empty())
            set_tf2_root(u, s_, folder);
        break;
    case Act::Close: next_install(u, s_); break;
    case Act::Back: offer_back(u); break;
    case Act::Retry: offer_retry(u, s_); break;
    default: break;
    }
}

// ---------------------------------------------------------------- ticket
void offer_ticket(Ui &u, State &s_, ImVec2 p, float w)
{
    const float s = sc();
    auto &in = u.install;
    const auto &o = u.offer;
    std::string folder;
    for (const auto &n : o.needs)
        if (folder.empty() && n.check.IsObject())
            folder = text_of(member(n.check, "source_root"));
    const auto view = offer_view(o);
    const bool looking = view == "checking", none = !looking && folder.empty();
    Crate c;
    c.look = none ? "sourceMissing" : "source";
    float y = p.y + ticket(p, w, offer_fill(u, txt("sourceTicket")),
                           txt(looking ? "sourceLooking" : none ? "sourceNotFound" : view == "porting" || view == "placing" ? "sourceInUse" : "sourceFound"),
                           c, none ? "?" : tf2_label(u)) +
              12 * s;
    const auto label16 = type(Face::Body, 16), body = type(Face::Body, 18);
    if (!folder.empty())
        y += wide_field({p.x, y}, w, txt("sourceFolder"), folder, ui::tok().text, true);
    else if (none)
        y += flow(body, {p.x, y}, 24 * s, w, col("small"), offer_fill(u, txt("sourceSearched"))) + 6 * s;
    if (!looking)
    {
        const float half = (w - 20 * s) * .5f;
        const std::pair<const char *, int> counts[] = {{"sourceModels", o.tally.models}, {"sourceMaterials", o.tally.materials}};
        for (int i = 0; i < 2; ++i)
        {
            const float x = p.x + (half + 20 * s) * float(i);
            const auto value = std::to_string(counts[i].second);
            text(label16, {x, y}, 31 * s, col("small"), txt(counts[i].first));
            text(body, {x + half - width(body, value), y}, 31 * s, ui::tok().text, value);
        }
        y += 31 * s;
    }
    y += 8 * s;
    const bool free = o.step == Step::Checking || o.step == Step::Ready;
    const auto change = offer_fill(u, txt(none ? "offerChoose" : "sourceChange"));
    bool choose = button("##source-choose", change, {p.x, y}, quiet(), free), automatic = false;
    const float x = p.x + button_width(change, false) + 12 * s;
    if (u.tf2Root.empty())
        fit(label16, {x, y}, 36 * s, p.x + w, col("small"), none || looking ? std::string() : txt("sourceAutomatic"));
    else
    {
        const auto label = txt("sourceUseAutomatic");
        const bool beside = x + button_width(label, false) <= p.x + w;
        if (!beside)
            y += 44 * s;
        automatic = button("##source-auto", label, {beside ? x : p.x, y}, quiet(), free);
    }
    y += 48 * s;
    if (in.open)
    {
        bool changed = check("##offer-replace", txt("planReplace"), in.replace, {p.x, y}, 32 * s, !u.installing);
        y += 36 * s;
        changed |= check("##offer-enable", txt("planEnable"), in.enable, {p.x, y}, 32 * s, !u.installing);
        y += 36 * s;
        if (changed)
            start_plan(u, s_);
    }
    advance(p, w, y - p.y + 16 * s);
    if (choose)
    {
        if (auto picked = pick(true); !picked.empty())
            set_tf2_root(u, s_, picked);
    }
    else if (automatic)
        set_tf2_root(u, s_, {});
}

// ---------------------------------------------------------------- list of source files
void offer_sheet(Ui &u)
{
    auto &o = u.offer;
    const auto view = offer_view(o);
    if (view == "checking")
        return empty_line(offer_text(u, "head"));
    const auto &c = o.tally;
    tiles(o.step == Step::Done ? "offerDoneCards" : "offerCards", [&](const std::string &key) {
        return double(key == "present"   ? c.present
                      : key == "can"     ? c.can
                      : key == "bare"    ? c.bare
                      : key == "cannot"  ? c.cannot
                      : key == "made"    ? c.made
                      : key == "missing" ? c.missing
                                         : 0);
    });
    const auto cols = columns("offerColumnList");
    if (o.rows.empty() || !table_begin("##redeploy-offer", cols))
        return;
    const float rh = px("noteRowHeight");
    ImGuiListClipper clip;
    clip.Begin(int(o.rows.size()), rh);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
        {
            const auto &row = o.rows[r];
            table_row(rh);
            for (size_t i = 0; i < cols.size(); ++i)
            {
                ImGui::TableSetColumnIndex(int(i));
                if (cols[i].key == "result")
                    cell(cols[i], row.label, ink_of(row.tone), rh, false, true);
                else if (cols[i].key == "path")
                    cell(cols[i], row.path, ink_of("neutral"), rh, true);
                else
                    cell(cols[i], row.note, ink_of("neutral"), rh);
            }
        }
    ImGui::EndTable();
}

// ---------------------------------------------------------------- steps and note
void heading(Pen &pen, const std::string &t)
{
    const float s = sc();
    fill({pen.p.x, pen.p.y + 9 * s}, {pen.p.x + 10 * s, pen.p.y + 19 * s}, col("primaryFill"));
    const float used = flow(type(Face::Saira, 19), {pen.p.x + 20 * s, pen.p.y}, 28 * s, pen.w - 20 * s, plate::kWhite, t);
    pen.p.y += used + 10 * s;
}
void offer_steps(const Ui &u, Pen &pen)
{
    const float s = sc();
    const auto &o = u.offer;
    const V *steps = pm("offerSteps");
    if (!steps || !steps->IsArray())
        return;
    const int now = offer_step(o);
    heading(pen, txt(now >= 0 ? "stepsRunning" : "stepsTitle"));
    const auto name = type(Face::Body, 18), fine = type(Face::Body, 16), digit = type(Face::Semi, 16);
    for (int i = 0; i < int(steps->Size()); ++i)
    {
        const V &one = (*steps)[i];
        const bool finished = now > i, running = now == i && o.step != Step::Done;
        fill(pen.p, at(pen.p, 24, 24), col(finished ? "primaryFill" : "tf2"));
        const auto n = std::to_string(i + 1);
        text(digit, {pen.p.x + 12 * s - width(digit, n) * .5f, pen.p.y}, 24 * s, col(finished ? "primaryText" : "tf2Ink"), n);
        std::string sub = offer_fill(u, text_of(member(one, "note")));
        if (now >= 0)
            sub = txt(finished ? "stepFinished" : running ? "stepRunning" : "stepWaiting");
        if (running && o.step == Step::Porting && o.total > 0)
            sub = fmt(txt("stepCount"), {{"done", std::to_string(o.done)}, {"total", std::to_string(o.total)}});
        const float x = pen.p.x + 42 * s, w = std::max(1.f, pen.w - 42 * s);
        float y = pen.p.y;
        y += flow(name, {x, y}, 24 * s, w, ui::tok().text, offer_fill(u, text_of(member(one, "label"))));
        y += flow(fine, {x, y}, 22 * s, w, col("small"), sub);
        pen.p.y = y + 10 * s;
    }
    pen.p.y += 10 * s;
}
void offer_steps_pane(const Ui &u, ImVec2 size)
{
    ImGui::BeginChild("##redeploy-steps", size, 0, ImGuiWindowFlags_NoBackground);
    const float s = sc(), pad = 20 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    Pen pen{{o.x + pad, o.y + 18 * s}, std::max(80 * s, size.x - pad * 2)};
    offer_steps(u, pen);
    advance(o, 1, pen.p.y - o.y);
    ImGui::EndChild();
}
void offer_side(Ui &u, State &s_, ImVec2 size, bool withSteps)
{
    ImGui::BeginChild("##redeploy-offer-side", size, 0, ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_WINDOW("redeploy.history");
    const float s = sc(), pad = 20 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos(), win = ImGui::GetWindowPos();
    fill(win, {win.x + hair(), win.y + size.y}, col("rule"));
    Pen pen{{o.x + pad, o.y + 18 * s}, std::max(80 * s, size.x - pad * 2)};
    if (withSteps)
        offer_steps(u, pen);
    if (const auto note = offer_text(u, u.install.open || u.offer.step == Step::Done ? "aside" : "asideInstalled"); !note.empty())
    {
        heading(pen, offer_text(u, "asideTitle"));
        const auto t = type(Face::Body, 17);
        const float inner = pen.w - 40 * s, h = 24 * s * float(wrap(t, note, inner).size()) + 20 * s;
        const ImVec2 b{pen.p.x + pen.w, pen.p.y + h};
        plate::bone(box(pen.p, b), pen.p, b);
        fill(pen.p, {pen.p.x + 6 * s, b.y}, col("gold"));
        flow(t, at(pen.p, 20, 10), 24 * s, inner, plate::kInk, note);
        pen.p.y = b.y + 18 * s;
    }
    heading(pen, label_of_tab("sideTabs", "history"));
    history(u, s_, pen);
    ImGui::EndChild();
}
