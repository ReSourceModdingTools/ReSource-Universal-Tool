/* ReDeploy's page: the bar, the mods and the plugins of 1 game, and the column that shows what needs a decision, the
   selection, the checks and the history, or the list to add from. Part of redeploy_ui.inl; the parts it is built from
   are in redeploy_yard.inl. */
namespace yard
{
// ---------------------------------------------------------------- menus
void open_in_explorer(const std::string &folder)
{
    ShellExecuteW(nullptr, L"open", fs::u8path(folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
/* A button of the bar and the menu under it. True while the menu is open; end it with menu_end. */
bool menu_begin(const char *id, const std::string &label, ImVec2 p, const Look &look)
{
    const float s = sc();
    const auto popup = std::string(id) + "-menu";
    if (button(id, label, p, look))
        ImGui::OpenPopup(popup.c_str());
    RSR_TUT_CONTROL_N("redeploy.menu.", id + 2); // without the ##
    ImGui::SetNextWindowPos({p.x, p.y + 40 * s});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * s, 10 * s});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {12 * s, 8 * s});
    if (ImGui::BeginPopup(popup.c_str()))
        return true;
    ImGui::PopStyleVar(2);
    return false;
}
void menu_end()
{
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
}
void backups_item(const char *label, const std::string &folder)
{
    std::error_code ec;
    if (ImGui::MenuItem(txt(label).c_str(), nullptr, false, !folder.empty() && fs::is_directory(fs::u8path(folder), ec)))
        open_in_explorer(folder);
}
/* Whether the next changes keep a backup, and the compression of the backups that older versions left as they were. */
void backup_items(Ui &u, State &s_)
{
    if (ImGui::MenuItem(txt("menuKeepBackups").c_str(), nullptr, s_.keepBackups))
    {
        s_.keepBackups = !s_.keepBackups;
        try
        {
            settings(s_);
        }
        catch (const std::exception &e)
        {
            s_.keepBackups = !s_.keepBackups;
            u.notice = fmt(txt("settingNotSaved"), {{"error", e.what()}});
        }
    }
    tip(txt("menuKeepBackupsTip").c_str());
    bool loose[2]{}; // of mods, of plugins
    for (const auto &e : events(u))
        loose[e.plugin] |= e.backup.loose;
    if (ImGui::MenuItem(txt("menuCompress").c_str(), nullptr, false, (loose[0] || loose[1]) && !locked(u)))
    {
        // Each history is its own, so both can run at once.
        if (loose[0])
            start_cmd(u, s_, {"redeploy", "compress-backups"}, txt("compressing"));
        if (loose[1])
            replug::change(replug::view(), s_, {"compress-backups"}, txt("compressing"));
    }
}
void header(Ui &u, State &s_)
{
    const float s = sc(), h = px("headerHeight"), gap = 12 * s, W = ImGui::GetContentRegionAvail().x;
    const auto &t = ui::tok();
    const Look plain{t.hover, ui::with_alpha(t.text, .22f), t.text, false}, bare{0, t.hover, t.text, false};
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const auto semi = type(Face::Semi, 19), mono = type(Face::Mono, 16);
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill({o.x, o.y + h - hair()}, {o.x + W, o.y + h}, t.line);
    const float by = o.y + (h - 36 * s) * .5f;
    auto &p = replug::view();

    float x = o.x + 20 * s;
    text(semi, {x, o.y}, h, t.text, txt("title"));
    x += width(semi, txt("title")) + gap;
    if (menu_begin("##file", txt("menuFile"), {x, by}, bare))
    {
        if (ImGui::MenuItem(txt("menuGame").c_str(), nullptr, false, !busy(u)))
            browse_game(u, s_);
        if (ImGui::MenuItem(txt("rescan").c_str(), "F5", false, !u.scanJob.valid() && !busy(u)))
            start_scan(u, s_);
        RSR_TUT_CONTROL("redeploy.rescan");
        menu_end();
    }
    x += button_width(txt("menuFile"), false) + 4 * s;
    if (menu_begin("##more", txt("menuMore"), {x, by}, bare))
    {
        if (const V *filters = pm("filters"); filters && filters->IsArray())
            for (int i = 0; i < int(filters->Size()); ++i)
            {
                const auto label = text_of(member((*filters)[i], "label"));
                if (ImGui::MenuItem(fmt(txt("menuFilter"), {{"filter", lower(label)}}).c_str(), nullptr, u.filter == i, u.hasScan))
                {
                    u.filter = i;
                    u.plugins = false;
                    u.list.held.clear();
                }
                RSR_TUT_CONTROL_N("redeploy.filter.", label);
            }
        ImGui::Separator();
        const V *tabs = pm("detailTabs");
        for (int i = 0; tabs && tabs->IsArray() && i < int(tabs->Size()); ++i)
            if (text_of(member((*tabs)[i], "key")) == "all" &&
                ImGui::MenuItem(text_of(member((*tabs)[i], "label")).c_str(), nullptr, u.sheet && u.tab == i, u.hasScan))
            {
                u.sheet = true;
                u.plugins = false;
                u.tab = i;
            }
        if (ImGui::MenuItem(label_of_tab("sideTabs", "cost").c_str(), nullptr, u.cost, u.hasScan))
        {
            u.cost = !u.cost;
            u.bundled = replug::scaffold().open = false;
            if (u.cost)
                u.goTo = "cost";
        }
        ImGui::Separator();
        if (ImGui::MenuItem(txt("menuPlugin").c_str(), nullptr, replug::scaffold().open, p.hasList))
            replug::scaffold_open(replug::scaffold(), p, s_);
        ImGui::Separator();
        backup_items(u, s_);
        backups_item("menuModBackups", u.hasHist ? text_of(member(u.hist, "backups")) : std::string());
        backups_item("menuPluginBackups", p.game.historyFolder);
        menu_end();
    }
    x += button_width(txt("menuMore"), false) + 2 * gap;

    const auto add = txt(u.bundled ? "addClose" : "add"), validate = txt("verify"), browse = txt("browse");
    float right = o.x + W - 20 * s - button_width(add, true);
    if (button("##add", add, {right, by}, primary(), u.hasScan || p.hasList))
    {
        u.bundled = !u.bundled;
        replug::scaffold().open = false;
    }
    RSR_TUT_CONTROL("redeploy.add");
    right -= gap + button_width(validate, false);
    if (button("##validate", validate, {right, by}, plain, !u.scanJob.valid() && !busy(u)))
    {
        start_scan(u, s_, true);
        u.goTo = "validate";
        u.bundled = replug::scaffold().open = false;
    }
    RSR_TUT_CONTROL("redeploy.verify");
    tip(txt("verifyTip").c_str());
    right -= 2 * gap;

    const std::string full = u.hasScan ? text_of(member(u.scan, "game")) : p.hasList ? p.game.root : game_arg(u, s_);
    const float browseW = button_width(browse, false);
    const float field = std::max(76 * s, std::min(px("gameFieldWidth"), right - x - gap - browseW));
    const ImVec2 a{x, o.y + (h - 38 * s) * .5f}, b{x + field, a.y + 38 * s};
    area("##game", a, b);
    RSR_TUT_TARGET("redeploy.game");
    RSR_TUT_TARGET("replug.game");
    if (!full.empty())
        tip(full.c_str());
    fill(a, b, t.bg, 5 * s);
    dl()->AddRect(a, b, t.line, 5 * s);
    ui::draw_icon(dl(), ui::Icon::Folder, {a.x + 22 * s, o.y + h * .5f}, 20 * s, t.dim);
    text_within(mono, {a.x + 42 * s, a.y}, 38 * s, b.x - 12 * s, t.dim, full.empty() ? txt("gameFolderUnset") : collapse_vars(full));
    if (button("##browse", browse, {b.x + gap, by}, plain, !busy(u)))
        browse_game(u, s_);
    RSR_TUT_TARGET("redeploy.browse");
    RSR_TUT_TARGET("replug.browse");
    tip(txt("browseTip").c_str());
    advance(o, W, h);
}

// ---------------------------------------------------------------- plugins
enum class Loader
{
    Unused, // the game takes none, or starts the plugins itself
    On,
    Missing
};
Loader loader_of(const replug::Ui &p)
{
    if (!p.hasList || !p.game.hasLoader)
        return Loader::Unused;
    return p.game.loaderInstalled ? Loader::On : p.game.loadsOne ? Loader::Missing : Loader::Unused;
}
/* The plugin that comes with RUT and brings this file, or null. */
const replug::Bundled *bundled_with(const replug::Ui &p, const std::string &file)
{
    for (const auto &b : p.game.bundled)
        if (std::any_of(b.files.begin(), b.files.end(), [&](const std::string &f) { return lower(f) == lower(file); }))
            return &b;
    return nullptr;
}
bool installable(const replug::Bundled *b)
{
    return b && !b->sources.empty();
}
void install_bundled(State &s_, const replug::Bundled &b)
{
    std::vector<std::string> a{"install"};
    a.insert(a.end(), b.sources.begin(), b.sources.end());
    replug::change(replug::view(), s_, std::move(a), fmt(txt("bundledInstalling"), {{"mod", b.label}}));
}
/* Installs the loader, or lets the user pick its file when none comes with RUT. */
void install_loader(State &s_)
{
    auto &p = replug::view();
    if (const auto *b = bundled_with(p, p.game.loader); installable(b))
        install_bundled(s_, *b);
    else
        replug::install(p, s_);
}
std::string plugin_title(const replug::Plugin &x)
{
    return x.label.empty() ? path_text(fs::u8path(x.name).stem(), false) : x.label;
}
/* What is wrong with an installed plugin, empty when nothing is. */
std::string plugin_trouble(const replug::Plugin &x)
{
    return x.state == "installed" ? std::string() : label_of("pluginStates", x.state);
}
bool lacks_voices(const replug::Bundled *b)
{
    return b && b->installed && b->hasVoices && !b->voicesInstalled;
}
/* A cable with its plug, in the socket or lying before it. */
void plug_art(ImVec2 a, ImVec2 b, bool joined)
{
    const float s = sc(), mid = (a.y + b.y) * .5f, apart = joined ? 0 : 26 * s;
    const ImU32 dark = col("tf2Ink"), light = col("paperTop");
    gradient(box(a, b), a, b, 165, {{0, raw(replug::rgb(0xff8426))}, {1, raw(replug::rgb(0xd85f0d))}});
    const float face = a.x + (b.x - a.x) * .56f;
    const float body = face - apart;
    fill({a.x, mid - 4 * s}, {body - 34 * s, mid + 4 * s}, dark);
    for (const float y : {-10.f, 10.f})
    {
        fill({face + 6 * s, mid + (y - 5) * s}, {face + 24 * s, mid + (y + 5) * s}, dark);
        fill({body, mid + (y - 3) * s}, {body + 16 * s, mid + (y + 3) * s}, light);
    }
    fill({{body - 34 * s, mid - 14 * s}, {body - 24 * s, mid - 24 * s}, {body, mid - 24 * s}, {body, mid + 24 * s}, {body - 24 * s, mid + 24 * s}, {body - 34 * s, mid + 14 * s}}, dark);
    fill({face, mid - 28 * s}, {face + 6 * s, mid + 28 * s}, light);
    dl()->AddRect({face, mid - 28 * s}, {face + 44 * s, mid + 28 * s}, light, 0, 0, 3 * s);
    fill({face + 44 * s, mid - 4 * s}, {b.x, mid + 4 * s}, light);
}
float loader_card(State &s_, ImVec2 a, float w, Loader state)
{
    const float s = sc(), h = px("loaderHeight"), art = std::min(180 * s, w * .3f);
    const bool on = state == Loader::On;
    const ImVec2 b{a.x + w, a.y + h};
    shadow(a, b, 18 * s);
    plate::bone(plate_shape(a, b, 18 * s), a, b);
    plug_art(a, {a.x + art, b.y}, on);
    const auto name = type(Face::Saira, 23), body = type(Face::Body, 16), word = type(Face::Semi, 19);
    float right = b.x - 24 * s;
    if (on)
    {
        const auto label = txt("loaderWorking");
        right -= width(word, label);
        text(word, {right, a.y}, h, tone_part("ok", "ink"), label);
        dl()->AddCircleFilled({right - 14 * s, a.y + h * .5f}, 5 * s, tone_part("ok", "ink"));
        right -= 30 * s;
    }
    else
    {
        const auto label = txt("bundledInstall");
        right -= yard_button_width(label, true);
        if (yard_button("##loader", label, {right, a.y + (h - 44 * s) * .5f}, true, !locked(view())))
            install_loader(s_);
        right -= 14 * s;
    }
    const float x = a.x + art + 20 * s;
    text_within(name, {x, a.y + h * .5f - 28 * s}, 30 * s, right, plate::kInk, txt(on ? "loaderName" : "loaderMissing"));
    fit(body, {x, a.y + h * .5f + 4 * s}, 22 * s, right, col("plateDim"), txt(on ? "loaderAbout" : "loaderNeeded"));
    RSR_TUT_TARGET_RECT("replug.loader", a, b);
    return h;
}
void plugin_card(Ui &u, const replug::Plugin &x, ImVec2 a, ImVec2 b, bool powered)
{
    auto &p = replug::view();
    const float s = sc(), pad = 14 * s, inner = b.x - a.x - 2 * pad;
    const auto paintIt = replug::paint_of(x.owner);
    ImGui::PushID(x.name.c_str());
    if (area("##plugin", a, b))
    {
        p.selected = x.name;
        u.bundled = replug::scaffold().open = false;
    }
    RSR_TUT_CONTROL_N("replug.plugin.", x.name);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", x.name.c_str());
    ImGui::PopID();
    const auto shape = plate_shape(a, b, 18 * s);
    shadow(a, b, 18 * s);
    plate::bone(shape, a, b);
    fill(plate_shape(a, {b.x, a.y + 30 * s}, 18 * s), replug::rgb(paintIt.fill));
    text_within(type(Face::Semi, 16), {a.x + pad, a.y}, 30 * s, b.x - 24 * s, paintIt.text, replug::owner_text(x.owner));
    float y = a.y + 38 * s;
    y += flow(type(Face::Saira, 19), {a.x + pad, y}, 24 * s, inner, plate::kInk, plugin_title(x), 2, true) + 4 * s;
    const float foot = b.y - 26 * s;
    std::string trouble = plugin_trouble(x);
    if (trouble.empty() && lacks_voices(bundled_with(p, x.name)))
        trouble = txt("voicesMissing");
    const float line = 20 * s, end = foot - (trouble.empty() ? 0 : line);
    if (const int most = int((end - y) / line); most > 0)
        flow(type(Face::Body, 16), {a.x + pad, y}, line, inner, col("plateDim"), x.about, most);
    if (!trouble.empty())
        fit(type(Face::Semi, 16), {a.x + pad, end - 2 * s}, line, b.x - pad, col("plateReason"), trouble);
    replug::pins({a.x + pad, b.y - 16 * s}, {b.x - pad, b.y - 4 * s}, col("gold"));
    if (!powered)
        fill(shape, replug::rgb(0x474d52, 150));
    if (p.selected == x.name)
        dl()->AddPolyline(shape.data(), int(shape.size()), plate::kWhite, ImDrawFlags_Closed, 3 * s);
}
void rack(Ui &u, State &s_, ImVec2 size)
{
    auto &p = replug::view();
    const float s = sc(), pad = px("deckPadX"), head = 48 * s, gap = px("containerGap");
    ImGui::BeginChild("##redeploy-plugins", size, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("replug.rack");
    const ImVec2 o = ImGui::GetWindowPos(), end{o.x + size.x, o.y + size.y};
    gradient(box(o, end), o, end, 165, {{0, raw(replug::rgb(0x5c6367))}, {1, raw(replug::rgb(0x474d52))}});
    const auto fine = type(Face::Body, 16);
    const auto state = loader_of(p);
    const auto note = txt(state == Loader::Missing ? "pluginsOff" : "pluginsNote");
    fit(fine, {o.x + pad, o.y}, head, end.x - pad + 1, col("beamNote"), note);

    ImGui::SetCursorScreenPos({o.x, o.y + head});
    ImGui::BeginChild("##redeploy-plugin-list", {size.x, std::max(1.f, size.y - head)}, 0, ImGuiWindowFlags_NoBackground);
    const ImVec2 q = ImGui::GetCursorScreenPos();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x - 2 * pad), x0 = q.x + pad;
    float y = q.y + 4 * s;
    if (!p.hasList)
        y += flow(type(Face::Body, 18), {x0, y}, 26 * s, w, plate::kWhite, p.listError.empty() ? txt("scanning") : p.listError);
    else
    {
        if (state != Loader::Unused)
            y += loader_card(s_, {x0, y}, w, state) + 18 * s;
        for (const auto &warning : p.game.warnings)
            y += flow(fine, {x0, y}, 22 * s, w, plate::kWhite, warning) + 8 * s;
        const int cols = std::max(1, int((w + gap) / (px("pluginWidth") + gap)));
        const float cw = std::floor((w - gap * float(cols - 1)) / float(cols)), ch = px("pluginHeight");
        if (p.game.plugins.empty())
            y += flow(type(Face::Body, 18), {x0, y}, 26 * s, w, plate::kWhite, txt("pluginsNone"));
        int i = 0;
        for (const auto &x : p.game.plugins)
        {
            const ImVec2 a{x0 + float(i % cols) * (cw + gap), y + float(i / cols) * (ch + gap)};
            if (p.reveal && p.selected == x.name)
            {
                p.reveal = false;
                ImGui::SetScrollFromPosY(a.y - ImGui::GetWindowPos().y, .3f);
            }
            plugin_card(u, x, a, {a.x + cw, a.y + ch}, state != Loader::Missing);
            ++i;
        }
        y += float((i + cols - 1) / cols) * (ch + gap);
    }
    advance(q, 1, y - q.y + 12 * s);
    ImGui::EndChild();
    ImGui::EndChild();
}

// ---------------------------------------------------------------- conflicts to decide
const char *kSettled = "redeploy/settled";
void settle(Ui &u, State &s_)
{
    const auto it = s_.values.find(kSettled);
    const std::string settled = it == s_.values.end() ? std::string() : it->second;
    if (u.choicesRev == u.scanRev && u.choicesFor == settled)
        return;
    u.choicesRev = u.scanRev;
    u.choicesFor = settled;
    u.choices.clear();
    const V *list = u.hasScan ? member(u.scan, "conflicts") : nullptr;
    if (!list || !list->IsArray())
        return;
    const auto root = text_of(member(u.scan, "game"));
    for (const auto &c : list->GetArray())
    {
        Choice one;
        one.how = text_of(member(c, "decide"));
        const V *mods = member(c, "mods");
        if (one.how.empty() || flag(c, "settled") || !mods || !mods->IsArray())
            continue;
        const bool copies = one.how == "remove";
        if (!copies)
            one.winner = text_of(member(c, "winner"));
        for (const auto &m : mods->GetArray())
        {
            const auto folder = text_of(&m);
            const V *mod = find_mod(u, folder);
            if (folder != one.winner && mod && (copies || text_of(member(*mod, "load_state")) == "enabled"))
                one.others.push_back(folder);
        }
        std::sort(one.others.begin(), one.others.end());
        if (copies ? one.others.size() < 2 : one.winner.empty() || one.others.empty())
            continue;
        one.key = root + ">" + one.how + ">" + one.winner; // no folder name holds these signs
        for (const auto &m : one.others)
            one.key += "|" + m;
        if (("<" + settled + "<").find("<" + one.key + "<") != std::string::npos)
            continue;
        auto same = std::find_if(u.choices.begin(), u.choices.end(), [&](const Choice &x) { return x.key == one.key; });
        if (same == u.choices.end())
            same = u.choices.insert(u.choices.end(), std::move(one));
        same->files.insert(text_of(member(c, "key")));
    }
}
void choice_part(Ui &u, State &s_, Pen &pen)
{
    if (u.choices.empty())
        return;
    const float s = sc();
    size_t at = 0; // the one of the selected mod first
    for (size_t i = u.choices.size(); i-- > 0;)
        if (const auto &x = u.choices[i]; x.winner == u.selected || std::find(x.others.begin(), x.others.end(), u.selected) != x.others.end())
            at = i;
    const Choice c = u.choices[at];
    const ImVec2 start = pen.p;
    const size_t n = u.choices.size();
    heading(pen, n == 1 ? txt("decideOne") : fmt(txt("decideMany"), {{"n", std::to_string(n)}}));
    auto names = c.others;
    if (!c.winner.empty())
        names.insert(names.begin(), c.winner);
    std::map<std::string, int> titles;
    auto title = [&](const std::string &folder) {
        const V *mod = find_mod(u, folder);
        return mod ? mod_title(*mod) : folder;
    };
    for (const auto &x : names)
        ++titles[title(x)];
    auto shown = [&](const std::string &folder) { return titles[title(folder)] > 1 ? folder : title(folder); };
    std::string first, last = shown(names.back());
    for (size_t i = 0; i + 1 < names.size(); ++i)
        first += (i ? ", " : "") + shown(names[i]);
    const auto body = type(Face::Body, 18);
    const bool copies = c.how == "remove";
    const auto what = c.files.size() == 1 ? path_text(fs::u8path(*c.files.begin()).filename(), false)
                                          : fmt(txt("fileMany"), {{"n", std::to_string(c.files.size())}});
    pen.line(body, 25 * s, ui::tok().text,
             fmt(txt(copies ? "decideCopies" : names.size() == 2 ? "decideBoth" : "decideAll"), {{"a", first}, {"b", last}, {"what", what}}));
    pen.p.y += 10 * s;
    for (size_t i = 0; i < names.size(); ++i)
    {
        const bool now = !copies && i == 0;
        const auto label = copies ? fmt(txt("decideRemove"), {{"mod", shown(names[i])}}) : now ? fmt(txt("decideNow"), {{"mod", shown(names[i])}}) : shown(names[i]);
        if (wide_button(("##decide" + std::to_string(i)).c_str(), label, pen.p, pen.w, now ? primary() : quiet(), now || !locked(u)))
        {
            if (now)
            {
                auto &kept = s_.values[kSettled];
                kept += (kept.empty() ? "" : "<") + c.key;
            }
            else if (copies)
                start_cmd(u, s_, {"redeploy", "remove", "--mod", names[i]},
                          fmt(txt("running"), {{"action", label_of("historyActions", "uninstall")}, {"target", shown(names[i])}}));
            else
            {
                std::vector<std::string> a{"redeploy", "prefer", "--mod", names[i]};
                for (const auto &over : names)
                    if (over != names[i])
                        a.insert(a.end(), {"--over", over});
                start_cmd(u, s_, std::move(a), fmt(txt("running"), {{"action", label_of("historyActions", "prefer")}, {"target", shown(names[i])}}));
            }
        }
        pen.p.y += 44 * s;
    }
    if (c.how == "file")
        pen.line(type(Face::Body, 16), 21 * s, col("small"), txt("decideFileNote"));
    pen.p.y += 4 * s;
    if (button("##decide-files", txt("decideShow"), pen.p, quiet()))
    {
        u.sheet = true;
        u.plugins = false;
        if (const V *tabs = pm("detailTabs"); tabs && tabs->IsArray())
            for (int i = 0; i < int(tabs->Size()); ++i)
                if (text_of(member((*tabs)[i], "key")) == "all")
                    u.tab = i;
    }
    pen.p.y += 36 * s;
    RSR_TUT_TARGET_RECT("redeploy.decide", start, ImVec2(start.x + pen.w, pen.p.y));
    pen.rule(16, 16);
}

// ---------------------------------------------------------------- what needs attention
size_t skipped_mods(const Ui &u)
{
    size_t n = 0;
    if (const V *all = mods(u))
        for (const auto &m : all->GetArray())
            n += action_of(text_of(member(m, "load_state"))).empty();
    return n;
}
size_t troubled_plugins(const replug::Ui &p)
{
    size_t n = 0;
    for (const auto &x : p.game.plugins)
        n += !plugin_trouble(x).empty();
    return n;
}
/* Installed plugins stay off because nothing starts them. */
bool loader_needed(const replug::Ui &p)
{
    return loader_of(p) == Loader::Missing && !p.game.plugins.empty();
}

// ---------------------------------------------------------------- the right column
void loader_part(Ui &u, State &s_, Pen &pen)
{
    const auto &p = replug::view();
    if (!loader_needed(p))
        return;
    const float s = sc();
    heading(pen, txt("fixOne"));
    pen.line(type(Face::Body, 18), 25 * s, ui::tok().text,
             fmt(txt(p.game.plugins.size() == 1 ? "fixLoaderOne" : "fixLoader"), {{"n", std::to_string(p.game.plugins.size())}}));
    pen.p.y += 10 * s;
    if (wide_button("##fix-loader", txt("fixLoaderInstall"), pen.p, pen.w, primary(), !locked(u)))
        install_loader(s_);
    pen.p.y += 44 * s;
    pen.line(type(Face::Body, 16), 21 * s, col("small"), txt("fixLoaderNote"));
    pen.rule(16, 16);
}
/* What the plugin keeps in its settings file, each changed where it is shown. */
void plugin_settings(State &s_, const replug::Plugin &x, Pen &pen)
{
    auto &p = replug::view();
    const float s = sc();
    const auto fine = type(Face::Body, 16), body = type(Face::Body, 18);
    const bool enabled = !locked(p);
    if (p.settingPlugin != x.name)
    {
        p.settingPlugin = x.name;
        p.typed.clear();
    }
    text(type(Face::Semi, 18), pen.p, 28 * s, ui::tok().text, txt("pluginSettings"));
    pen.p.y += 32 * s;
    if (x.settings.empty())
    {
        pen.line(fine, 21 * s, col("small"), txt("pluginSettingsLater"));
        pen.p.y += 10 * s;
        return;
    }
    auto set = [&](const replug::Setting &v, int value) {
        value = std::max(value, v.low);
        if (v.bounded)
            value = std::min(value, v.high);
        p.typed.erase(v.key);
        if (value != v.value)
            replug::change(p, s_, {"settings", x.name, v.key + "=" + std::to_string(value)},
                           fmt(txt("pluginSettingsSaving"), {{"plugin", plugin_title(x)}}));
    };
    for (const auto &v : x.settings)
    {
        ImGui::PushID(v.key.c_str());
        const float h = 32 * s;
        if (v.choices.empty() && v.bounded && v.low == 0 && v.high == 1)
        {
            bool on = v.value != 0;
            if (check("##on", v.label, on, pen.p, h, enabled))
                set(v, v.value ? 0 : 1);
        }
        else
        {
            const float w = v.choices.empty() ? 96 * s : pen.w * .56f;
            fit(fine, pen.p, h, pen.p.x + pen.w - w - 10 * s, col("small"), v.label);
            ImGui::SetCursorScreenPos({pen.p.x + pen.w - w, pen.p.y});
            ImGui::PushFont(body.font, body.size);
            ImGui::SetNextItemWidth(w);
            ImGui::BeginDisabled(!enabled);
            if (v.choices.empty())
            {
                const auto typed = p.typed.find(v.key);
                int value = typed == p.typed.end() ? v.value : typed->second;
                if (ImGui::InputInt("##number", &value, 0))
                    p.typed[v.key] = value;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    set(v, value);
            }
            else if (ImGui::BeginCombo("##choice", size_t(v.value) < v.choices.size() ? v.choices[size_t(v.value)].c_str() : ""))
            {
                for (int i = 0; i < int(v.choices.size()); ++i)
                    if (ImGui::Selectable(v.choices[size_t(i)].c_str(), i == v.value))
                        set(v, i);
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::PopFont();
        }
        pen.p.y += h + 6 * s;
        ImGui::PopID();
    }
    pen.line(fine, 21 * s, col("small"), txt("pluginSettingsNote"));
    pen.p.y += 10 * s;
}
void plugin_ticket(Ui &u, State &s_, const replug::Plugin &x, Pen &pen)
{
    auto &p = replug::view();
    const float s = sc();
    const ImVec2 start = pen.p, b{pen.p.x + pen.w, pen.p.y + 40 * s};
    const auto paintIt = replug::paint_of(x.owner);
    const auto saira = type(Face::Saira, 19), name = type(Face::Semi, 21), body = type(Face::Body, 18), fine = type(Face::Body, 16);
    const auto title = plugin_title(x);
    const float titleH = 26 * s * float(wrap(name, title, pen.w - 36 * s, true).size()) + 24 * s;
    shadow(pen.p, {b.x, b.y + titleH}, 20 * s);
    plate::bone(plate_shape(pen.p, b, 20 * s), pen.p, b);
    text_within(saira, at(pen.p, 16, 0), 40 * s, b.x - 30 * s, plate::kInk, txt("ticketPlugin"));
    const ImVec2 m{pen.p.x, b.y}, e{b.x, b.y + titleH};
    gradient(plate_shape(m, e, 0, 12 * s), m, e, 100, {{0, paintIt.deep}, {1, paintIt.light}});
    flow(name, {m.x + 18 * s, m.y + 12 * s}, 26 * s, pen.w - 36 * s, paintIt.text, title, 0, true);
    pen.p.y = e.y + 12 * s;
    if (const auto trouble = plugin_trouble(x); !trouble.empty())
        pen.line(body, 25 * s, col("reason"), trouble);
    if (!x.about.empty())
        pen.line(body, 25 * s, ui::tok().text, x.about);
    pen.p.y += 4 * s;
    pen.p.y += wide_field(pen.p, pen.w, txt("pluginFile"), x.name, ui::tok().text, true);
    pen.p.y += wide_field(pen.p, pen.w, txt("pluginOwner"), replug::owner_text(x.owner), ui::tok().text, false);
    pen.p.y += 10 * s;
    if (const auto *with = bundled_with(p, x.name); lacks_voices(with))
    {
        const auto game = tf2_text(u, "default_source");
        const auto *source = source_games::find(game);
        const bool checking = source_games::checking(game);
        const auto label = with->hasSource ? txt("voicesAdd") : checking ? txt("sourceChecking") : fmt(txt("bundledSource"), {{"source", source ? source->label : tf2_label(u)}});
        pen.line(fine, 21 * s, col("small"), txt("voicesAbout"));
        pen.p.y += 6 * s;
        if (wide_button("##voices", label, pen.p, pen.w, primary(), !locked(u) && (with->hasSource || !checking)))
        {
            if (with->hasSource)
                replug::change(p, s_, {"voices", with->files[0]}, fmt(txt("voicesAdding"), {{"plugin", title}}));
            else
                ask_source(u, game, with->files[0], true);
        }
        pen.p.y += 44 * s;
        if (const auto &problem = source_games::problem(game); !with->hasSource && !problem.empty())
            pen.line(fine, 21 * s, col("reason"), problem);
    }
    if (const auto *with = bundled_with(p, x.name))
    {
        if (x.otherThanBuilt && installable(with))
        {
            pen.line(fine, 21 * s, col("small"), txt("pluginOther"));
            pen.p.y += 6 * s;
            if (wide_button("##update-plugin", txt("pluginUpdate"), pen.p, pen.w, primary(), !locked(u)))
                install_bundled(s_, *with);
            pen.p.y += 44 * s;
        }
        if (with->canBuild)
        {
            if (wide_button("##build-plugin", txt(with->notBuilt ? "pluginBuild" : "pluginBuildAgain"), pen.p, pen.w, quiet(), !locked(u)))
                replug::build(p, s_, x.name, fmt(txt("pluginBuilding"), {{"plugin", title}}));
            pen.p.y += 44 * s;
        }
    }
    if (x.hasSettings)
        plugin_settings(s_, x, pen);
    const float each = (pen.w - 12 * s) * .5f;
    const ImVec2 at = pen.p;
    if (wide_button("##remove-plugin", label_of("historyActions", "uninstall"), at, each, quiet(), x.removable && !locked(u)))
        replug::change(p, s_, {"remove", x.name}, fmt(txt("running"), {{"action", label_of("historyActions", "uninstall")}, {"target", title}}));
    RSR_TUT_TARGET("replug.remove");
    if (wide_button("##plugin-folder", txt("openFolder"), {at.x + each + 12 * s, at.y}, each, quiet(), !p.game.folder.empty()))
        open_in_explorer(p.game.folder);
    pen.p.y += 44 * s;
    if (!x.problem.empty())
        pen.line(fine, 21 * s, col("small"), x.problem);
    else if (x.removable && x.replaced)
        pen.line(fine, 21 * s, col("small"), txt("pluginRestores"));
    RSR_TUT_TARGET_RECT("replug.ticket", start, ImVec2(b.x, pen.p.y));
    RSR_TUT_TARGET_RECT("replug.removal", at, ImVec2(b.x, pen.p.y));
    advance(start, 1, pen.p.y - start.y);
}
/* Installed files that are not what was installed. */
size_t changed_files(const Ui &u)
{
    size_t n = 0;
    if (const V *all = mods(u))
        for (const auto &m : all->GetArray())
            if (const V *own = member(m, "ownership"))
                n += count(member(*own, "modified"));
    for (const auto &x : replug::view().game.plugins)
        n += x.state == "changed" || x.state == "missing";
    return n;
}
void validate_part(Ui &u, Pen &pen)
{
    const float s = sc();
    const ImVec2 start = pen.p;
    const auto body = type(Face::Body, 18);
    auto row = [&](const std::string &tone, const std::string &line) {
        dl()->AddCircleFilled({pen.p.x + 7 * s, pen.p.y + 14 * s}, 5 * s, tone == "ok" ? col("okDot") : tone == "warn" ? col("gold") : col("small"));
        pen.p.y += flow(body, {pen.p.x + 24 * s, pen.p.y}, 28 * s, pen.w - 24 * s, ui::tok().text, line);
    };
    heading(pen, txt("verify"));
    const size_t changed = changed_files(u);
    if (u.scanJob.valid())
        row("dim", txt("scanning"));
    else if (changed)
        row("warn", changed == 1 ? txt("validateChangedOne") : fmt(txt("validateChanged"), {{"n", std::to_string(changed)}}));
    else
        row(u.verify ? "ok" : "dim", txt(u.verify ? "validateFine" : "validateNot"));
    row(u.choices.empty() ? "ok" : "warn", txt(u.choices.empty() ? "validateTogether" : "validateDecide"));
    RSR_TUT_TARGET_RECT("redeploy.validate", start, ImVec2(start.x + pen.w, pen.p.y));
    const V *totals = member(u.scan, "totals"), *resident = totals ? member(*totals, "always_resident_bytes") : nullptr;
    if (resident && resident->IsObject() && resident->MemberCount())
    {
        double most = 0;
        for (const auto &x : resident->GetObj())
            most = std::max(most, num(&x.value));
        pen.p.y += 8 * s;
        if (wide_button("##memory", fmt(txt(u.cost ? "memoryHide" : "memoryShow"), {{"size", total_text(most)}}), pen.p, pen.w, quiet(), true))
            u.cost = !u.cost;
        RSR_TUT_CONTROL("redeploy.side.cost");
        pen.p.y += 48 * s;
    }
    if (u.cost)
    {
        const ImVec2 from = pen.p;
        load_cost(u, pen);
        RSR_TUT_TARGET_RECT("redeploy.cost", from, ImVec2(from.x + pen.w, pen.p.y));
    }
    pen.rule(12, 16);
}
void plugin_notice(State &s_, Pen &pen)
{
    auto &p = replug::view();
    if (p.notice.text.empty() && p.notice.title.empty())
        return;
    const auto title = p.notice.refused.empty() ? p.notice.title : p.notice.title + ": " + p.notice.refused;
    const float h = plate::caution(pen.p, pen.w, col("gold"), title, p.notice.text, true);
    const auto needs = p.notice.needs;
    if (area("##plugin-notice", pen.p, {pen.p.x + pen.w, pen.p.y + h}))
        p.notice = {};
    tip(txt("dismiss").c_str());
    pen.p.y += h + 18 * sc();
    if (const V *choose = needs.empty() ? nullptr : pm("buildFolders", needs.c_str()))
    {
        if (wide_button("##build-folder", text_of(choose), pen.p, pen.w, primary(), !locked(p)))
            if (const auto folder = pick(true); !folder.empty())
            {
                const auto dll = p.building;
                const auto *with = bundled_with(p, dll);
                replug::build(p, s_, dll, fmt(txt("pluginBuilding"), {{"plugin", with ? with->label : dll}}), needs, folder);
            }
        pen.p.y += 54 * sc();
    }
}
void add_list(Ui &u, State &s_, Pen &pen);
void side(Ui &u, State &s_, ImVec2 size)
{
    if (replug::scaffold().open && !u.install.open && !offering(u))
        return replug::scaffold_pane(replug::scaffold(), replug::view(), s_, size);
    ImGui::BeginChild("##redeploy-side", size, 0, ImGuiWindowFlags_NoBackground);
    const float s = sc(), pad = 20 * s;
    const ImVec2 win = ImGui::GetWindowPos();
    fill(win, {win.x + size.x, win.y + size.y}, col("lower"));
    fill(win, {win.x + hair(), win.y + size.y}, col("rule"));
    notices(u);
    const ImVec2 o{win.x, ImGui::GetCursorScreenPos().y};
    Pen pen{{o.x + pad, o.y + 16 * s}, std::max(120 * s, ImGui::GetContentRegionAvail().x - 2 * pad)};
    auto ticketed = [&](auto draw) { // a ticket moves the cursor to its end
        draw();
        pen.p.y = ImGui::GetCursorScreenPos().y;
    };
    plugin_notice(s_, pen);
    if (offering(u))
    {
        ticketed([&] { offer_ticket(u, s_, pen.p, pen.w); });
        offer_aside(u, s_, pen);
    }
    else if (u.install.open)
        ticketed([&] { plan_ticket(u, s_, pen.p, pen.w); });
    else if (u.bundled)
        add_list(u, s_, pen);
    else
    {
        auto section = [&](const char *key) {
            if (u.goTo != key)
                return;
            u.goTo.clear();
            ImGui::SetScrollFromPosY(pen.p.y - win.y, 0);
        };
        loader_part(u, s_, pen);
        choice_part(u, s_, pen);
        const V *mod = u.plugins ? nullptr : find_mod(u, u.selected);
        const auto *plugin = u.plugins ? replug::selected(replug::view()) : nullptr;
        if (plugin)
        {
            plugin_ticket(u, s_, *plugin, pen);
            pen.rule(12, 16);
        }
        else if (mod)
        {
            const ImVec2 from = pen.p;
            ticketed([&] { mod_ticket(u, s_, *mod, pen.p, pen.w); });
            RSR_TUT_TARGET_RECT("redeploy.about", from, ImVec2(from.x + pen.w, pen.p.y));
            pen.rule(0, 16);
        }
        if (u.hasScan)
        {
            section("cost");
            section("validate");
            validate_part(u, pen);
        }
        section("history");
        heading(pen, label_of_tab("sideTabs", "history"));
        history(u, s_, pen);
    }
    advance(o, 1, pen.p.y - o.y + 16 * s);
    ImGui::EndChild();
}

// ---------------------------------------------------------------- Add
/* 1 row: name and kind, what it does, and its button or what stands for it. Returns true when the button is pressed. */
bool add_row(Pen &pen, const std::string &name, const std::string &kind, const std::string &about, ImU32 aboutColor,
             const std::string &label, bool isButton, bool enabled)
{
    const float s = sc();
    const auto semi = type(Face::Semi, 18), fine = type(Face::Body, 16);
    const float rightW = label.empty() ? 0 : isButton ? button_width(label, false) : width(fine, label);
    const float room = std::max(80 * s, pen.w - rightW - 14 * s);
    const ImVec2 p = pen.p;
    float y = p.y + 8 * s;
    y += flow(semi, {p.x, y}, 24 * s, room, ui::tok().text, name, 2, true);
    text(fine, {p.x, y}, 20 * s, col("small"), kind);
    bool hit = false;
    if (isButton)
    {
        hit = button("##act", label, {p.x + pen.w - rightW, p.y + 10 * s}, quiet(), enabled);
        why_off(enabled);
    }
    else if (!label.empty())
        text(fine, {p.x + pen.w - rightW, p.y + 10 * s}, 36 * s, col("small"), label);
    y = std::max(y + 22 * s, p.y + 50 * s);
    if (!about.empty())
        y += flow(fine, {p.x, y}, 21 * s, pen.w, aboutColor, about, 3);
    pen.p.y = y + 10 * s;
    fill({p.x, pen.p.y - hair()}, {p.x + pen.w, pen.p.y}, col("rule"));
    return hit;
}
void add_mod_row(Ui &u, State &s_, const V &mod, Pen &pen)
{
    const float s = sc();
    const auto id = text_of(member(mod, "id"));
    const bool installed = flag(mod, "installed"), available = flag(mod, "available"), stopped = count(member(mod, "missing")) > 0;
    const V *source = installed ? nullptr : bundled_source_missing(mod);
    const auto sourceGame = source ? text_of(member(*source, "game")) : std::string();
    const bool checking = source && source_games::checking(sourceGame);
    const auto sourceName = source ? text_of(member(*source, "label")) : std::string();
    auto about = bundled_body(mod);
    if (const auto also = join(member(mod, "also"), ", "); !installed && !stopped && !also.empty())
        about += (about.empty() ? "" : " ") + fmt(txt("bundledAlso"), {{"mods", also}}) + ".";
    if (!installed && !stopped && flag(mod, "required"))
        about += (about.empty() ? "" : " ") + txt("bundledRequired") + ".";
    const bool act = !installed || flag(mod, "installed_by_rut");
    const auto label = !act ? txt("bundledInstalled") : installed ? txt("bundledRemove") : checking ? txt("sourceChecking") : source ? fmt(txt("bundledSource"), {{"source", sourceName}}) : txt("bundledInstall");
    ImGui::PushID(id.c_str());
    const bool hit = add_row(pen, text_of(member(mod, "label")), txt("kindMod"), about, stopped ? col("reason") : col("small"), label, act,
                             !locked(u) && !checking && (installed || available));
    RSR_TUT_TARGET_N("redeploy.bundled.", id);
    if (source)
        tip(fmt(txt("bundledSourceTip"), {{"source", sourceName}}).c_str());
    ImGui::PopID();
    if (source && !source_games::problem(sourceGame).empty())
        pen.line(type(Face::Body, 16), 21 * s, col("reason"), source_games::problem(sourceGame));
    if (u.bundling == id)
    {
        const auto progress = bundled_progress(u);
        pen.p.y += 6 * s;
        pen.line(type(Face::Body, 16), 22 * s, ui::tok().text, bundled_time(progress));
        bundled_bar(progress, pen.p, {pen.p.x + pen.w, pen.p.y + 8 * s}, col("rule"), col("primaryFill"));
        pen.p.y += 18 * s;
    }
    if (!hit)
        return;
    if (source)
        ask_source(u, sourceGame, id, false); // the install starts by itself once the folder was checked
    else
        start_bundled(u, s_, mod, !installed);
}
/* The games the mods are made from: what was found, and a button to choose a folder. */
void add_source_rows(Pen &pen)
{
    const float s = sc();
    const auto fine = type(Face::Body, 16);
    heading(pen, txt("sourcesTitle"));
    if (!source_games::read() && source_games::list().empty())
        pen.line(fine, 24 * s, col("small"), txt("sourcesReading"));
    if (!source_games::error().empty())
        pen.line(fine, 24 * s, col("reason"), source_games::error());
    for (const auto &game : source_games::list())
    {
        const auto *used = source_games::used(&game);
        const auto *shown = used ? used : game.folders.empty() ? nullptr : &game.folders[0];
        const bool checking = source_games::checking(game.id);
        auto about = shown ? shown->path : game.expected;
        if (shown && !shown->problem.empty())
            about += "\n" + shown->problem;
        if (game.folders.size() > 1)
            about += "\n" + fmt(txt("sourceMore"), {{"n", std::to_string(game.folders.size() - 1)}});
        ImGui::PushID(game.id.c_str());
        const bool hit = add_row(pen, game.label, checking ? txt("sourceChecking") : used ? source_games::kinds(*used) : txt("sourceNotFound"), about,
                                 shown && !used ? col("reason") : col("small"), txt(checking ? "sourceCancel" : "sourceAdd"), true, true);
        RSR_TUT_TARGET_N("redeploy.source.", game.id);
        ImGui::PopID();
        if (const auto &problem = source_games::problem(game.id); !problem.empty())
            pen.line(fine, 21 * s, col("reason"), problem);
        if (hit)
            checking ? source_games::cancel() : source_games::choose(game.id);
    }
}
void add_list(Ui &u, State &s_, Pen &pen)
{
    auto &p = replug::view();
    const float s = sc();
    const auto fine = type(Face::Body, 16);
    const ImU32 faint = col("small");
    heading(pen, txt("addIncluded"));
    const char *kinds[]{"kindAll", "kindMods", "kindPlugins"};
    const float each = (pen.w - 16 * s) / 3;
    for (int i = 0; i < 3; ++i)
        if (wide_button(kinds[i], txt(kinds[i]), {pen.p.x + float(i) * (each + 8 * s), pen.p.y}, each, u.addKind == i ? primary() : quiet(), true))
            u.addKind = i;
    pen.p.y += 46 * s;
    filter_box(u, pen.p, pen.w, "##redeploy-find", u.find, sizeof u.find, txt("bundledFilter"));
    pen.p.y += 46 * s;
    int shown = 0;
    if (u.addKind != 2)
    {
        const V *all = u.hasBundles ? member(u.bundles, "mods") : nullptr;
        if (!u.hasScan)
            pen.line(fine, 24 * s, faint, u.scanJob.valid() ? txt("scanning") : u.scanError);
        else if (!all)
            pen.line(fine, 24 * s, faint, u.bundlesError.empty() ? txt("bundledLoading") : u.bundlesError);
        const V *groups = member(u.bundles, "categories");
        for (rapidjson::SizeType g = 0; all && all->IsArray() && groups && groups->IsArray() && g < groups->Size(); ++g)
        {
            const auto id = text_of(member((*groups)[g], "id"));
            bool named = false;
            for (const auto &mod : all->GetArray())
            {
                if (text_of(member(mod, "category")) != id || !bundled_shown(u, mod))
                    continue;
                if (!std::exchange(named, true))
                {
                    pen.p.y += 8 * s;
                    pen.line(type(Face::Saira, 19), 28 * s, col("beamText"), text_of(member((*groups)[g], "label")));
                }
                add_mod_row(u, s_, mod, pen);
                ++shown;
            }
        }
    }
    if (u.addKind != 1)
    {
        const auto wanted = lower(u.find);
        bool named = false;
        for (const auto &b : p.game.bundled)
        {
            if (b.files.empty() || !p.hasList || (!wanted.empty() && lower(b.label + "\n" + b.about).find(wanted) == std::string::npos))
                continue; // a plugin without files is a template of New plugin
            if (!std::exchange(named, true))
            {
                pen.p.y += 8 * s;
                pen.line(type(Face::Saira, 19), 28 * s, col("beamText"), txt("pluginsTitle"));
            }
            ImGui::PushID(b.label.c_str());
            const bool can = installable(&b);
            const bool build = !can && b.notBuilt && b.canBuild;
            const auto label = b.installed ? txt("bundledInstalled") : can ? txt("bundledInstall") : txt(build ? "pluginBuild" : "pluginNotBuilt");
            if (add_row(pen, b.label, txt("kindPlugin"), b.about, faint, label, !b.installed && (can || build), !locked(u)))
            {
                if (build)
                    replug::build(replug::view(), s_, b.files[0], fmt(txt("pluginBuilding"), {{"plugin", b.label}}));
                else
                    install_bundled(s_, b);
            }
            ImGui::PopID();
            ++shown;
        }
    }
    if (!shown && u.find[0])
        pen.line(fine, 30 * s, faint, txt("bundledNone"));
    pen.p.y += 10 * s;
    if (u.addKind != 2)
    {
        pen.p.y += 6 * s;
        add_source_rows(pen);
        pen.line(fine, 21 * s, faint, txt("addSource"));
    }
    pen.p.y += 16 * s;
    heading(pen, txt("addOther"));
    const float half = (pen.w - 12 * s) * .5f;
    if (wide_button("##add-folder", txt("addFolder"), pen.p, half, quiet(), u.hasScan && !u.installing))
        if (const auto folder = pick(true); !folder.empty())
            queue_install(u, s_, folder);
    RSR_TUT_TARGET("redeploy.install");
    tip(txt("installTip").c_str());
    if (wide_button("##add-plugin", txt("addPlugin"), {pen.p.x + half + 12 * s, pen.p.y}, half, quiet(), p.hasList && !locked(u)))
        for (auto &file : PackingOriginal::pick(false, false, true, (L"*.dll;" + std::wstring(rsr::kArchivePatterns)).c_str()))
            s_.dropped[ReDeployPage].push_back(std::move(file)); // installed like dropped files
    RSR_TUT_TARGET("replug.install");
    pen.p.y += 46 * s;
    pen.line(fine, 21 * s, faint, txt("installHint"));
}
std::string trouble_text(size_t n)
{
    return n == 1 ? txt("statusTroubleOne") : fmt(txt("statusTrouble"), {{"n", std::to_string(n)}});
}

// ---------------------------------------------------------------- status and page
void status_bar(Ui &u, State &s_)
{
    const auto &p = replug::view();
    const float s = sc(), h = px("statusHeight"), W = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##redeploy-status", {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_WINDOW("redeploy.status");
    RSR_TUT_TARGET_WINDOW("replug.status");
    const auto &t = ui::tok();
    const ImVec2 o = ImGui::GetWindowPos();
    const auto fine = type(Face::Body, 16);
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill(o, {o.x + W, o.y + hair()}, t.line);
    settle(u, s_);
    const size_t trouble = skipped_mods(u) + troubled_plugins(p);
    ImU32 dot = col("gold");
    std::string label;
    const auto progress = bundled_progress(u);
    if (!u.bundling.empty() && busy(u))
        bundled_bar(progress, o, {o.x + W, o.y + 3 * s}, t.line, t.accent);
    if (busy(u) || u.scanJob.valid() || u.install.job.valid() || u.offer.task || p.listJob.valid())
    {
        dot = t.accent;
        label = u.cmdJob.valid() ? u.cmdText + (u.bundling.empty() ? "" : ": " + bundled_time(progress) + (progress.line.empty() ? "" : ". " + progress.line))
                : busy(u)               ? p.changeText
                : u.install.job.valid() ? txt("planChecking")
                : u.offer.task          ? offer_text(u, "head")
                                        : txt("scanning");
    }
    else if (!u.scanError.empty() && !p.listError.empty())
    {
        dot = t.err;
        label = txt("failed");
    }
    else if (locked(u))
        label = txt("statusClose");
    else if (const size_t n = u.choices.size())
        label = n == 1 ? txt("decideOne") : fmt(txt("decideMany"), {{"n", std::to_string(n)}});
    else if (loader_needed(p))
        label = txt("loaderMissing");
    else if (!u.scanError.empty() || !p.listError.empty())
        label = txt(u.scanError.empty() ? "statusPlugins" : "failedTitle");
    else if (trouble)
        label = trouble_text(size_t(trouble));
    else
    {
        dot = col("okDot");
        const bool closed = u.running == Running::No || p.running == replug::Running::No;
        label = txt("statusFine") + (closed ? ". " + txt("statusClosed") : "");
    }
    dl()->AddCircleFilled({o.x + 23 * s, o.y + h * .5f}, 5 * s, dot);
    float right = o.x + W - 18 * s;
    if (u.capture)
    {
        const auto sample = txt("sampleData");
        right -= width(fine, sample);
        text(fine, {right, o.y}, h, t.dim, sample);
        right -= 18 * s;
    }
    fit(fine, {o.x + 38 * s, o.y}, h, right, t.text, label);
    ImGui::EndChild();
}
/* The number on a tab counts what needs attention there; without any there is no number. */
void page_tabs(Ui &u, float w)
{
    const auto &p = replug::view();
    const auto modsTitle = txt("modsTitle"), pluginsTitle = txt("pluginsTitle");
    const char *labels[]{modsTitle.c_str(), pluginsTitle.c_str()};
    const size_t counts[]{u.choices.size() + skipped_mods(u), size_t(troubled_plugins(p) + loader_needed(p))};
    int badges[2];
    std::string says[2];
    const char *problems[2];
    for (int i = 0; i < 2; ++i)
    {
        badges[i] = counts[i] ? int(counts[i]) : -1;
        says[i] = trouble_text(counts[i]);
        problems[i] = says[i].c_str();
    }
    int active = u.plugins;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({o.x + px("deckPadX") - ui::met().space_m, o.y}); // the first label stands over the titles
    if (ui::text_tabs("redeploy.page", labels, badges, 2, &active, problems))
        u.plugins = active == 1;
    const float bottom = ImGui::GetCursorScreenPos().y;
    fill({o.x, bottom - hair()}, {o.x + w, bottom}, ui::tok().line);
    ImGui::SetCursorScreenPos({o.x, bottom});
}
/* The containers fill the tab. A plan, an offer or the file sheet opens below them, because it belongs to the bay or
   the container above it. */
void mods_part(Ui &u, State &s_, ImVec2 size)
{
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool below = u.install.open || offering(u) || (u.sheet && u.hasScan);
    const float edge = 4 * sc();
    const float deckH = below ? ui::pane_sides(o, size, {"redeploy.deck", px("deckHeight"), px("deckLeast")}, {}, px("lowerLeast"), edge, true).first
                              : size.y;
    const V *all = mods(u);
    if (!all || (all->Empty() && !u.install.open && !offering(u) && !ui::drag_active()))
    {
        ImGui::BeginChild("##redeploy-empty", {size.x, deckH}, 0, ImGuiWindowFlags_NoBackground);
        empty_yard(u, s_);
        ImGui::EndChild();
    }
    else
        deck(u, s_, {size.x, deckH});
    if (!below)
        return;
    const float top = o.y + deckH;
    fill({o.x, top}, {o.x + size.x, top + edge}, col("deckEdge"));
    fill({o.x, top + edge}, {o.x + size.x, o.y + size.y}, col("lower"));
    ImGui::SetCursorScreenPos({o.x, top + edge});
    waybill(u, {size.x, std::max(1.f, size.y - deckH - edge)});
}
void page(Ui &u, State &s_)
{
    if (px("containerWidth") < 1 || px("containerHeight") < 1)
        return notices(u); // the data file could not be read; the notice says why
    settle(u, s_);
    const ImVec2 size = ImGui::GetContentRegionAvail(), o = ImGui::GetCursorScreenPos();
    const auto columns = ui::pane_sides(o, size, {}, {"redeploy.side", px("sideWidth"), px("sideLeast")}, px("waybillLeast"));
    const float w = std::max(1.f, size.x - columns.second);
    ImGui::BeginChild("##redeploy-part", {w, size.y}, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    page_tabs(u, w);
    const ImVec2 rest{w, std::max(1.f, o.y + size.y - ImGui::GetCursorScreenPos().y)};
    if (u.plugins)
        rack(u, s_, rest);
    else
        mods_part(u, s_, rest);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({o.x + w, o.y});
    side(u, s_, {std::max(1.f, size.x - w), size.y});
}
} // namespace yard
