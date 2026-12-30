/* RePlug module: native plugins of a game (approved layout brand/module_layouts/replug_d and its _refused, _running
   and _noloader states). A plugin is a cartridge in a rack that the plugin loader powers, in load order.
   Every value comes from the worker (`plugins list`, `history`, `install`, `remove`, `rollback`, `voices`; universal_replug.py);
   the worker makes every check again before it changes a file and journals each change. Sizes are the mockup's CSS
   pixels at UI scale 1. The rack, the cartridges and the side panel are painted objects with fixed colours; the header
   and status bar use the theme. */
namespace replug
{
using skit::member;
using skit::parse_object;
using skit::ready;
using skit::Run;
using skit::run;
using skit::text_of;

enum class Running
{
    Unknown,
    No,
    Yes
};
struct Plugin
{
    std::string name, path, state, owner, problem;
    bool replaced = false, leavesList = false, removable = false;
    std::string label, about; // from the plugin.json of a plugin that comes with RUT
};
struct Bundled // a plugin that comes with RUT
{
    std::string label, about;
    std::vector<std::string> files; // empty: a source template RUT builds when it needs it
    bool installed = false, notBuilt = false;
    std::vector<std::string> sources; // the DLLs an install takes, prerequisites first; empty: not offered
    // Voice lines ported from Titanfall 2 for a plugin that speaks; hasSource: that game was found.
    bool hasVoices = false, voicesInstalled = false, hasSource = false;
};
struct Game
{
    std::string label, root, folder, listing, historyFolder;
    bool hasLoader = false, loaderInstalled = false, loadsOne = false;
    std::string loader, loaderPath, loaderOwner, loaderState, port;
    std::vector<Plugin> plugins;
    std::vector<Bundled> bundled;
    std::vector<std::string> programs, warnings;
};
struct Change
{
    std::string id, title, when, status;
    bool canRollBack = false;
};
struct Notice // shown on the caution plate
{
    std::string title, text, refused; // refused: the DLL that did not go in
};
struct Ui
{
    Game game;
    std::vector<Change> changes;
    Notice notice;
    bool hasList = false, started = false, restored = false, again = false, installing = false, reveal = false;
    std::string listError, historyError, runError;
    std::future<Run> listJob, historyJob, changeJob;
    std::future<bool> runJob;
    std::string changeText;
    std::string folder;   // override; empty: the game folder of Settings
    std::string selected; // plugin name
    Running running = Running::Unknown;
    double nextRunCheck = 0;
};
Ui &view()
{
    static Ui u;
    return u;
}

// ---------------------------------------------------------------- worker data
bool flag(const V &v, const char *key)
{
    const V *x = member(v, key);
    return x && x->IsBool() && x->GetBool();
}
std::string field(const V &v, const char *key)
{
    const V *x = member(v, key);
    return x && x->IsString() ? x->GetString() : "";
}
std::string shown_path(std::string p)
{
    std::replace(p.begin(), p.end(), '/', '\\');
    return p;
}
std::vector<std::string> strings(const V &v, const char *key)
{
    std::vector<std::string> out;
    if (const V *a = member(v, key); a && a->IsArray())
        for (const auto &x : a->GetArray())
            out.push_back(text_of(&x));
    return out;
}
/* The worker's result in d, or what to show when there is none. */
bool result(const Run &r, J &d, Notice &n)
{
    if (!r.error.empty())
        n.text = r.error;
    else if (!parse_object(d, r.out))
        n.text = "The worker returned no result (exit " + std::to_string(r.code) + ").";
    else if (flag(d, "ok"))
        return true;
    else if (const V *e = member(d, "errors"); e && e->IsArray() && e->Size())
    {
        const V &first = (*e)[0];
        n.title = field(first, "title");
        n.text = field(first, "reason");
        n.refused = field(first, "plugin");
        if (n.title.empty())
            n.text = field(first, "message");
        else
            n.text += " Nothing was changed."; // refusals come before the first write
    }
    else
        n.text = "The worker reported a failure without a reason.";
    return false;
}
Game read_game(const V &d)
{
    Game g;
    g.label = field(d, "game");
    g.root = field(d, "root");
    g.folder = field(d, "folder");
    g.listing = field(d, "listing");
    g.historyFolder = field(d, "history_folder");
    g.programs = strings(d, "programs");
    g.warnings = strings(d, "warnings");
    if (const V *l = member(d, "loader"); l && l->IsObject())
    {
        g.hasLoader = true;
        g.loader = field(*l, "name");
        g.loaderPath = shown_path(field(*l, "path"));
        g.loaderOwner = field(*l, "owner");
        g.loaderState = field(*l, "state");
        g.port = shown_path(field(*l, "folder"));
        g.loaderInstalled = flag(*l, "installed");
        g.loadsOne = flag(*l, "loads_one");
    }
    if (const V *rows = member(d, "plugins"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
            g.plugins.push_back({field(row, "name"), shown_path(field(row, "path")), field(row, "state"),
                                 field(row, "owner"), field(row, "remove_problem"), flag(row, "replaced_file"),
                                 flag(row, "leaves_list"), flag(row, "removable"),
                                 field(row, "label"), field(row, "about")});
    if (const V *rows = member(d, "bundled"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
        {
            Bundled b{field(row, "label"), field(row, "about"), strings(row, "files"), flag(row, "installed"),
                      flag(row, "not_built"), strings(row, "sources")};
            if (const V *v = member(row, "voices"); v && v->IsObject())
            {
                b.hasVoices = true;
                b.voicesInstalled = flag(*v, "installed");
                b.hasSource = flag(*v, "source");
            }
            g.bundled.push_back(std::move(b));
        }
    return g;
}
std::vector<Change> read_changes(const V &d)
{
    std::vector<Change> out;
    const V *rows = member(d, "transactions");
    if (!rows || !rows->IsArray())
        return out;
    for (const auto &row : rows->GetArray())
    {
        Change c;
        const auto action = field(row, "action");
        c.id = field(row, "id");
        c.title = (action == "install"    ? "Install "
                   : action == "remove"   ? "Remove "
                   : action == "rollback" ? "Roll back "
                                          : action + " ") +
                  field(row, "target");
        const auto created = field(row, "created"); // ISO yyyy-mm-ddThh:mm:ss
        const auto t = created.find('T');
        c.when = t == std::string::npos ? created : created.substr(0, t) + " " + created.substr(t + 1, 5);
        c.canRollBack = flag(row, "can_rollback");
        if (!field(row, "rolled_back_by").empty())
            c.status = "Rolled back";
        else if (field(row, "state") == "aborted")
            c.status = "Not applied";
        else if (field(row, "state") == "pending")
            c.status = "Not finished";
        out.push_back(std::move(c));
    }
    return out;
}
std::string folder_in_use(const Ui &u, const State &s)
{
    return u.folder.empty() ? skit::game_root(s) : u.folder;
}
std::future<Run> start(const Ui &u, const State &s, std::vector<std::string> a)
{
    a.insert(a.begin(), "plugins");
    a.insert(a.end(), {"--game", folder_in_use(u, s)});
    return std::async(std::launch::async, [python = s.python, a = std::move(a)] { return run(python, a); });
}
void read_plugins(Ui &u, State &s)
{
    if (folder_in_use(u, s).empty())
        return;
    if (u.listJob.valid() || u.historyJob.valid())
    {
        u.again = true; // the running read may be of another folder or an older state
        return;
    }
    u.listJob = start(u, s, {"list"});
    u.historyJob = start(u, s, {"history"});
}
bool busy(const Ui &u)
{
    return u.changeJob.valid();
}
bool locked(const Ui &u)
{
    return busy(u) || u.running == Running::Yes;
}
void change(Ui &u, State &s, std::vector<std::string> a, std::string label)
{
    if (locked(u))
        return;
    u.installing = a[0] == "install";
    u.notice = {};
    u.changeText = std::move(label);
    u.changeJob = start(u, s, std::move(a));
}
void install(Ui &u, State &s)
{
    auto files = PackingOriginal::pick(false, false, true, L"*.dll");
    if (files.empty())
        return;
    const auto label = files.size() == 1 ? "Installing " + path_text(fs::u8path(files[0]).filename(), false)
                                         : "Installing " + std::to_string(files.size()) + " plugins";
    files.insert(files.begin(), "install");
    change(u, s, std::move(files), label);
}
void open_folder(Ui &u, State &s, const std::string &folder)
{
    u.folder = folder;
    u.hasList = false;
    u.listError.clear();
    u.notice = {};
    u.changes.clear();
    u.running = Running::Unknown;
    u.runJob = {}; // of the previous folder; takes milliseconds
    read_plugins(u, s);
}
void set_folder(Ui &u, State &s, const std::string &folder)
{
    s.values["replug/game"] = folder;
    open_folder(u, s, folder);
}
void browse(Ui &u, State &s)
{
    if (auto folder = pick(true); !folder.empty())
        set_folder(u, s, folder);
}
void refresh(Ui &u, State &s)
{
    u.notice = {};
    read_plugins(u, s);
}
const Plugin *selected(const Ui &u, int *index = nullptr)
{
    for (size_t i = 0; i < u.game.plugins.size(); ++i)
        if (u.game.plugins[i].name == u.selected)
        {
            if (index)
                *index = int(i);
            return &u.game.plugins[i];
        }
    return nullptr;
}
void poll(Ui &u, State &s)
{
    if (ready(u.changeJob))
    {
        J d;
        Notice n;
        if (result(u.changeJob.get(), d, n))
        {
            RSR_TUT_EVENT("replug.changed");
            if (const V *rows = member(d, "installed"); rows && rows->IsArray() && rows->Size())
            {
                u.selected = field((*rows)[0], "name");
                u.reveal = true;
            }
            // Voices that did not go in (or out) are said on the plate; the plugin change itself went through.
            if (const V *rows = member(d, "voices"); rows && rows->IsArray())
                for (const auto &row : rows->GetArray())
                {
                    const auto status = field(row, "status");
                    if (status != "no-source" && status != "kept" && status != "failed")
                        continue;
                    u.notice.title = status == "failed" ? "Voices failed" : "No voices added";
                    if (!u.notice.text.empty())
                        u.notice.text += " ";
                    u.notice.text += field(row, "plugin") + ": " + field(row, "detail");
                }
        }
        else
        {
            if (n.title.empty())
                n.title = u.installing ? "Installation failed" : "Change failed";
            if (!u.installing)
                n.refused.clear();
            u.notice = std::move(n);
        }
        u.changeText.clear();
        read_plugins(u, s);
    }
    if (u.again && (!u.listJob.valid() || ready(u.listJob)) && (!u.historyJob.valid() || ready(u.historyJob)))
    {
        u.again = false;
        u.listJob = {};
        u.historyJob = {};
        read_plugins(u, s);
    }
    if (!u.again && ready(u.listJob))
    {
        J d;
        Notice n;
        u.hasList = result(u.listJob.get(), d, n);
        u.listError = n.text;
        if (u.hasList)
        {
            u.game = read_game(d);
            const V *state = member(d, "running");
            u.running = !state || !state->IsBool() ? Running::Unknown : state->GetBool() ? Running::Yes : Running::No;
            u.runError = field(d, "running_error");
            if (!selected(u))
                u.selected = u.game.plugins.empty() ? "" : u.game.plugins[0].name;
        }
    }
    if (!u.again && ready(u.historyJob))
    {
        J d;
        Notice n;
        u.changes.clear();
        if (result(u.historyJob.get(), d, n))
            u.changes = read_changes(d);
        u.historyError = n.text;
    }
    /* The game can start or close at any time; the worker checks again before each change. */
    if (ready(u.runJob))
        u.running = u.runJob.get() ? Running::Yes : Running::No;
    if (u.hasList && u.running != Running::Unknown && !u.runJob.valid() && ImGui::GetTime() >= u.nextRunCheck)
    {
        u.nextRunCheck = ImGui::GetTime() + 2;
        u.runJob = std::async(std::launch::async, [programs = u.game.programs] {
            for (const auto &p : programs)
                if (!game::running_games(fs::u8path(p)).empty())
                    return true;
            return false;
        });
    }
}

// ---------------------------------------------------------------- drawing
using plate::rgb;
using plate::kOrange;
using plate::kGold;
using plate::kInk;
using plate::kInkDim;
using plate::kGreen;
using plate::kRed;
using plate::kWhite;
using plate::kBone;
using plate::kSideText;
using plate::kSideDim;
using plate::kBay;
using plate::sc;
using plate::dl;
using plate::at;
using plate::Face;
using plate::font_of;
using plate::em_height;
using plate::Type;
using plate::type;
using plate::width;
using plate::text;
using plate::text_within;
using plate::wrap;
using plate::Points;
using plate::plate_shape;
using plate::fill;
using plate::Stop;
using plate::gradient;
using plate::bone;
using plate::shadow;
using plate::stripes;
using plate::area;
using plate::Look;
using plate::button_width;
using plate::button;
using plate::kPrimary;
using plate::kDanger;
using plate::kPlain;
using plate::slot_number;
using plate::name_lines;
using plate::caution;

/* Gold contacts, 10 wide every 16, along x or y. */
void pins(ImVec2 a, ImVec2 b, ImU32 c, bool vertical = false)
{
    const float s = sc(), end = vertical ? b.y : b.x;
    for (float p = vertical ? a.y : a.x; p < end; p += 16 * s)
        vertical ? fill({a.x, p}, {b.x, std::min(end, p + 10 * s)}, c) : fill({p, a.y}, {std::min(end, p + 10 * s), b.y}, c);
}
struct Paint
{
    unsigned fill, deep, light; // block, and the two ends of the ticket band
    ImU32 text;
};
Paint paint_of(const std::string &owner)
{
    if (owner == "rut")
        return {0xff7a1a, 0xd85f0d, 0xff8426, rgb(0x1f1206)};
    if (owner == "installer")
        return {0x3f6487, 0x33526f, 0x4a759d, kWhite};
    return {0x6c7073, 0x585b5e, 0x7c8184, kWhite};
}
std::string owner_text(const std::string &owner, bool full = false)
{
    return owner == "rut" ? (full ? "Installed by RUT" : "RUT") : owner == "installer" ? "Plugin installer" : "Other";
}
constexpr float kCart = 244, kSlot = 260, kRow = 308, kGap = 10, kLeft = 64, kEdge = 24;

/* A plugin cartridge: painted block with its slot number, name, owner, state and contacts. */
void cartridge(ImVec2 p, float w, const std::string &name, const std::string &owner, int number, const std::string &state,
               bool chosen, bool hovered)
{
    const float s = sc();
    const bool refused = state == "refused", changed = state == "changed";
    const ImVec2 end{p.x + w, p.y + kCart * s};
    const auto shape = plate_shape(p, end, 20 * s);
    const ImVec2 pinA{p.x + 20 * s, end.y}, pinB{refused ? p.x + 68 * s : end.x - 20 * s, end.y + 16 * s};
    if (chosen || hovered)
    {
        const ImU32 c = chosen ? kWhite : rgb(0xffffff, 110);
        const float o = 3 * s;
        for (const ImVec2 m : {ImVec2{-o, 0}, ImVec2{o, 0}, ImVec2{-o, -o}, ImVec2{o, -o}})
            fill(plate_shape({p.x + m.x, p.y + m.y}, {end.x + m.x, end.y + m.y}, 20 * s), c);
        if (chosen)
            fill({pinA.x - o, pinA.y}, {pinB.x, pinB.y}, c);
    }
    else
        shadow(p, end, 20 * s);
    bone(shape, p, end);
    const auto paint = paint_of(owner);
    const float b = 64 * s, cut = 20 * s;
    fill({p, {end.x - cut, p.y}, {end.x, p.y + cut}, {end.x, p.y + b - cut}, {end.x - cut, p.y + b}, {p.x, p.y + b}},
         refused ? kRed : rgb(paint.fill));
    text(type(Face::Stencil, 40), at(p, 12, 12), 40 * s, refused ? kWhite : paint.text, slot_number(number));

    const auto nameType = type(Face::Semi, 18);
    const auto lines = wrap(nameType, name, w - 24 * s, true);
    name_lines(lines, nameType, at(p, 12, 74), end.x - 12 * s, 3, kInk);
    for (float y = lines.size() > 2 ? 149.f : 125.f; y < 165; y += 12)
    {
        fill(at(p, 12, y), {end.x - 12 * s, p.y + (y + 4) * s}, IM_COL32(0, 0, 0, 31));
        fill(at(p, 12, y + 4), {end.x - 12 * s, p.y + (y + 6) * s}, IM_COL32(255, 255, 255, 128));
    }
    const auto fine = type(Face::Body, 16);
    text_within(fine, at(p, 12, 173), 21 * s, end.x - 12 * s, kInkDim, refused ? "Not installed" : owner_text(owner));
    fill(at(p, 12, 200), {end.x - 12 * s, p.y + 202 * s}, IM_COL32(0, 0, 0, 34));
    const ImVec2 sw = at(p, 12, 215.5f), swEnd = at(p, 30, 223.5f);
    fill(sw, swEnd, refused ? kRed : changed ? kInk : kGreen);
    if (changed)
        stripes(sw, swEnd, 4, 8, rgb(0xffb000), true);
    text(fine, at(p, 38, 209), 21 * s, refused ? rgb(0x9c2417) : changed ? rgb(0x8a3d00) : rgb(0x1f5b3a),
         refused ? "Refused" : changed ? "Changed" : "Installed");
    pins(pinA, pinB, kGold);
}
void empty_bay(ImVec2 p, float w, int number)
{
    const float s = sc(), d = 14 * s;
    const ImVec2 end{p.x + w, p.y + kCart * s};
    fill(plate_shape(p, end, 20 * s), kBay);
    const int first = dl()->VtxBuffer.Size; // recess shadow along the top edge
    fill({p, {end.x - 20 * s, p.y}, {end.x - 6 * s, p.y + d}, {p.x, p.y + d}}, IM_COL32(0, 0, 0, 119));
    for (int v = first; v < dl()->VtxBuffer.Size; ++v)
    {
        auto &vertex = dl()->VtxBuffer[v];
        const float f = std::clamp(1 - (vertex.pos.y - p.y) / d, 0.f, 1.f);
        vertex.col = IM_COL32(0, 0, 0, int(float((vertex.col >> IM_COL32_A_SHIFT) & 255) * f));
    }
    if (number > 0)
        text(type(Face::Stencil, 40), at(p, 12, 12), 40 * s, rgb(0x8b9297), slot_number(number));
}
void missing_plugin(ImVec2 p, float w, const Plugin &plugin, int number, bool chosen, bool hovered)
{
    const float s = sc(), right = p.x + w - 12 * s;
    if (chosen || hovered)
        fill(plate_shape(at(p, -3, -3), {p.x + w + 3 * s, p.y + (kCart + (chosen ? 3 : 0)) * s}, 21 * s),
             chosen ? kWhite : rgb(0xffffff, 110));
    empty_bay(p, w, number);
    stripes(at(p, 0, 62), {p.x + w, p.y + 76 * s}, 10, 20, kRed, true);
    const auto nameType = type(Face::Semi, 18);
    name_lines(wrap(nameType, plugin.name, w - 24 * s, true), nameType, at(p, 12, 88), right, 4, rgb(0xe2e4e6));
    const auto fine = type(Face::Body, 16);
    text_within(fine, at(p, 12, 186), 21 * s, right, rgb(0xb9bfc4), owner_text(plugin.owner));
    text(fine, at(p, 12, 211), 21 * s, rgb(0xff9d8f), "File missing");
}
bool install_bay(const char *id, ImVec2 p, float w, float h, int number, bool enabled)
{
    const float s = sc();
    const bool hit = area(id, p, {p.x + w, p.y + h}, enabled);
    const bool hovered = enabled && ImGui::IsItemHovered();
    if (number > 0)
        empty_bay(p, w, number);
    else
        fill(plate_shape(p, {p.x + w, p.y + h}, 20 * s), kBay);
    const ImU32 c = ui::with_alpha(hovered ? rgb(0xffcfab) : rgb(0xffb27a), enabled ? 1.f : .4f);
    const auto label = type(Face::Semi, 19);
    const auto lines = wrap(label, "Install plugin DLL", w - 24 * s);
    const float line = 25 * s, top = number > 0 ? 52 * s : 0, bottom = number > 0 ? 12 * s : 0;
    float y = p.y + top + (h - top - bottom - 58 * s - line * float(lines.size())) * .5f;
    const float x = std::round(p.x + w * .5f);
    fill({x - 2 * s, y + 8 * s}, {x + 2 * s, y + 40 * s}, c);
    fill({x - 16 * s, y + 22 * s}, {x + 16 * s, y + 26 * s}, c);
    y += 58 * s;
    for (const auto &l : lines)
    {
        text(label, {x - width(label, l) * .5f, y}, line, c, l);
        y += line;
    }
    return hit;
}
/* Blank plate over a slot that has no power. */
void cover(ImVec2 p, float w)
{
    const float s = sc();
    const ImVec2 end{p.x + w, p.y + kCart * s};
    gradient(plate_shape(p, end, 20 * s), p, end, 170, {{0, 0xaab0b3}, {1, 0x868d91}});
    for (const ImVec2 c : {at(p, 24, 24), at(p, 24, kCart - 24), ImVec2{end.x - 24 * s, end.y - 24 * s}})
        dl()->AddCircleFilled(c, 7.5f * s, rgb(0x4c5357));
    for (const float y : {92.f, 118.f, 144.f})
        fill(at(p, 48, y), {end.x - 48 * s, p.y + (y + 8) * s}, rgb(0x5b6266));
}
/* Turns what was drawn since vertex first by degrees about c and moves it. */
void tilt(int first, ImVec2 c, float degrees, float moveY)
{
    const float r = degrees * IM_PI / 180, cs = std::cos(r), sn = std::sin(r);
    for (int v = first; v < dl()->VtxBuffer.Size; ++v)
    {
        auto &p = dl()->VtxBuffer[v].pos;
        const float x = p.x - c.x, y = p.y - c.y;
        p = {c.x + x * cs - y * sn, c.y + x * sn + y * cs + moveY};
    }
}

/* Heading and what decides the load order; the listing's path is set in the mono face. */
float order_info(const Game &g, ImVec2 p, float w, bool draw)
{
    const float s = sc();
    const auto n = g.plugins.size();
    std::string title = n == 0 ? "No plugins yet" : std::to_string(n) + (n == 1 ? " plugin" : " plugins");
    const auto file = fs::u8path(g.listing.empty() ? g.folder : g.listing);
    const auto shown = path_text(file.parent_path().filename() / file.filename(), false);
    std::string before, after;
    if (!g.listing.empty())
    {
        if (n)
            title += " in load order";
        before = "Slot 1 loads first. The order comes from";
        after = "and new plugins go to the end.";
    }
    else
    {
        before = "The game loads every plugin DLL in";
        after = "";
    }
    const auto body = type(Face::Body, 19), mono = type(Face::Mono, 19);
    if (draw)
        text_within(type(Face::Saira, 26), {p.x + 8 * s, p.y + 12 * s}, 32 * s, p.x + w, kWhite, title);
    float x = 8 * s, y = 44 * s;
    const float space = width(body, " ");
    auto put = [&](const Type &t, const std::string &word) {
        const float ww = width(t, word);
        if (x > 8 * s && x + ww > w)
        {
            x = 8 * s;
            y += 27 * s;
        }
        if (draw)
            text(t, {p.x + x, p.y + y}, 27 * s, rgb(0xeef0f1), word);
        x += ww + space;
    };
    auto words = [&](const std::string &line) {
        std::istringstream in(line);
        for (std::string word; in >> word;)
            put(body, word);
    };
    words(before);
    for (const auto &part : wrap(mono, shown_path(shown), w - 8 * s, true))
        put(mono, part);
    words(after);
    return y + 27 * s;
}

void rack(Ui &u, State &s_, ImVec2 size)
{
    const float s = sc();
    const auto &g = u.game;
    ImGui::BeginChild("##replug-rack", size, 0, ImGuiWindowFlags_NoBackground);
    const ImVec2 wp = ImGui::GetWindowPos(), we{wp.x + size.x, wp.y + size.y};
    gradient(plate_shape(wp, we, 0), wp, we, 160, {{0, 0x737a7e}, {.38f, 0x5d6469}, {1, 0x464c51}});
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float W = ImGui::GetContentRegionAvail().x;
    /* While the loader is missing, a port for 1 DLL takes a plugin itself; without that limit the game loads them all. */
    const bool direct = g.hasLoader && !g.loaderInstalled && g.loadsOne, powered = !direct;
    const bool port = g.loaderInstalled || direct;
    const bool blocked = locked(u);

    // info area: beside the loader, or below it when there is no room
    const float topY = o.y + kEdge * s;
    const float sideX = port ? 638.f * s : kLeft * s;
    const bool below = port && W - sideX - kEdge * s < 320 * s;
    const ImVec2 infoAt{o.x + (below ? kLeft * s : sideX), below ? topY + 168 * s : topY};
    const float infoW = std::max(200 * s, o.x + W - kEdge * s - infoAt.x);
    auto info = [&](bool draw) {
        if (u.running == Running::Yes)
            return caution(infoAt, infoW, kGold, "Game running",
                           "The rack is locked. Close the game to install, remove or roll back plugins.", draw);
        if (!u.notice.title.empty())
            return caution(infoAt, infoW, kOrange, u.notice.title, u.notice.text, draw);
        if (!g.warnings.empty())
        {
            std::string all;
            for (const auto &w : g.warnings)
                all += (all.empty() ? "" : " ") + w;
            return caution(infoAt, infoW, kOrange, "Check the plugin folder", all, draw);
        }
        if (direct)
            return caution(infoAt, infoW, kOrange, g.loader + " is not installed",
                           "The SDK loads only 1 DLL. Install " + g.loader + " in the port first; it loads any number.", draw);
        return order_info(g, infoAt, infoW, draw);
    };
    const float infoH = info(false);
    const float topH = below ? 168 * s + infoH : std::max(128 * s, infoH);
    const float rowsY = topY + topH + 32 * s;

    // slots
    const float inner = std::max(1.f, W - (kLeft + kEdge) * s), least = 170 * s, gap = kGap * s;
    const int columns = std::max(1, int((inner + gap) / (least + gap)));
    const float slotW = (inner - gap * float(columns - 1)) / float(columns);
    const int first = direct ? 1 : 0, count = std::max(0, int(g.plugins.size()) - first);
    int slots = count + (powered ? 1 : 0);
    int rows = (slots + columns - 1) / columns;
    if (direct) // covers close what the window shows of the rack
        rows = std::max({rows, 1, int((we.y - wp.y - (rowsY - o.y) - 39 * s) / (kRow * s))});
    auto slot_at = [&](int i) {
        return ImVec2{std::round(o.x + kLeft * s + float(i % columns) * (slotW + gap)),
                      std::round(rowsY + float(i / columns) * kRow * s)};
    };
    auto rail_bottom = [&](int row) { return std::round(rowsY + (float(row) * kRow + 276) * s); };

    // bus from the loader to every rail
    if (powered)
    {
        const float x = o.x + 28 * s, x2 = o.x + 56 * s, turn = 28 * s;
        Points line;
        if (port)
            line = {{o.x + 240 * s, topY + 124 * s}, {o.x + 240 * s, topY + 142 * s}, {o.x + 44 * s, topY + 142 * s}, {x, topY + 158 * s}};
        else
            line = {{x, o.y}};
        const float last = rail_bottom(rows - 1) - 2 * s;
        line.insert(line.end(), {{x, last - turn}, {x2, last}});
        dl()->AddPolyline(line.data(), int(line.size()), kOrange, 0, 4 * s);
        for (int r = 0; r + 1 < rows; ++r)
            dl()->AddLine({x, rail_bottom(r) - 2 * s - turn}, {x2, rail_bottom(r) - 2 * s}, kOrange, 4 * s);
    }

    // port and loader
    if (port)
    {
        const ImVec2 socket{o.x + kLeft * s, topY};
        fill(plate_shape(socket, at(socket, 104, 128), 0, 20 * s), rgb(0x2b2f33));
        text(type(Face::Saira, 19), at(socket, 14, 14), 22 * s, kWhite, "SDK port");
        const auto fine = type(Face::Body, 16);
        text(fine, at(socket, 14, 42), 20 * s, rgb(0xc3c8cd), g.loadsOne ? "Takes" : "Takes any");
        text(fine, at(socket, 14, 62), 20 * s, rgb(0xc3c8cd), g.loadsOne ? "1 DLL" : "DLL");
        const ImVec2 a = at(socket, 120, 0), b = at(a, 430, 128);
        const Plugin *only = direct && !g.plugins.empty() ? &g.plugins[0] : nullptr;
        if (direct && !only)
        {
            if (install_bay("##port", a, b.x - a.x, b.y - a.y, 0, !blocked))
                install(u, s_);
        }
        else
        {
            const bool hit = area("##loader", a, b);
            RSR_TUT_TARGET("replug.loader");
            const bool chosen = only && only->name == u.selected;
            if (hit && only)
                u.selected = only->name;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s\n%s", (only ? only->path : g.loaderPath).c_str(),
                                  owner_text(only ? only->owner : g.loaderOwner, true).c_str());
            shadow(a, b, 20 * s);
            if (chosen && g.plugins.size() > 1)
                fill(plate_shape(at(a, -3, -3), at(b, 3, 3), 21 * s), kWhite);
            bone(plate_shape(a, b, 20 * s), a, b);
            const auto paint = only ? paint_of(only->owner) : Paint{0xff7a1a, 0, 0, rgb(0x1f1206)};
            fill({a, at(a, 104, 0), at(a, 72, 128), at(a, 0, 128)}, rgb(paint.fill));
            if (only)
            {
                const auto t = type(Face::Stencil, 40);
                text(t, {a.x + 41 * s - width(t, "1") * .5f, a.y + 44 * s}, 40 * s, paint.text, "1");
            }
            else
            {
                const ImVec2 q = at(a, 15, 38);
                const ImVec2 bolt[] = {at(q, 30, 2), at(q, 8, 30), at(q, 24, 30), at(q, 20, 50), at(q, 44, 20), at(q, 28, 20)};
                dl()->AddConcavePolyFilled(bolt, int(std::size(bolt)), rgb(0x1f1206));
            }
            pins(at(socket, 104, 24), at(socket, 120, 104), kGold, true);
            const auto n = std::to_string(g.plugins.size());
            const std::string line1 = only ? "Takes the only SDK port" : "Powers the rack";
            const std::string line2 = only ? (only->state == "changed" ? "Changed after it was installed" : owner_text(only->owner, true))
                                      : g.plugins.empty() ? "No plugins to load yet"
                                                          : "Loads the " + n + (g.plugins.size() == 1 ? " plugin below" : " plugins below");
            const float right = b.x - 14 * s;
            text_within(type(Face::Semi, 19), at(a, 110, 18), 26 * s, right, kInk, only ? only->name : g.loader);
            text_within(fine, at(a, 110, 44), 26 * s, right, kInkDim, line1);
            text_within(fine, at(a, 110, 70), 26 * s, right, kInkDim, line2);
        }
    }
    info(true);
    if (u.running != Running::Yes && !u.notice.title.empty())
    {
        if (area("##dismiss", infoAt, {infoAt.x + infoW, infoAt.y + infoH}))
            u.notice = {};
        tip("Click to dismiss");
    }

    // rows
    if (int index = 0; u.reveal && selected(u, &index))
    {
        const int row = std::max(0, index - first) / columns;
        ImGui::SetScrollFromPosY(rail_bottom(row) - kSlot * .5f * s - wp.y, .5f);
        u.reveal = false;
    }
    for (int r = 0; r < rows; ++r)
    {
        const float bottom = rail_bottom(r), top = bottom - 26 * s;
        if (bottom + 12 * s < wp.y || top - kSlot * s > we.y)
            continue;
        dl()->AddRectFilledMultiColor({o.x + 56 * s, top}, {o.x + W, bottom - 4 * s}, rgb(0x24282b), rgb(0x24282b), rgb(0x363b3f), rgb(0x363b3f));
        fill({o.x + 56 * s, bottom - 4 * s}, {o.x + W, bottom}, powered ? kOrange : rgb(0x7d8488));
        for (int i = r * columns; i < (r + 1) * columns; ++i)
        {
            const ImVec2 p = slot_at(i);
            ImGui::PushID(i);
            if (i < count)
            {
                const auto &plugin = g.plugins[size_t(first + i)];
                const int number = first + i + 1;
                if (area("##slot", p, {p.x + slotW, p.y + kSlot * s}))
                    u.selected = plugin.name;
                RSR_TUT_CONTROL_N("replug.plugin.", plugin.name);
                const bool chosen = plugin.name == u.selected, hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(420 * s);
                    if (!plugin.label.empty())
                        ImGui::TextUnformatted(plugin.label.c_str());
                    if (!plugin.about.empty())
                        ImGui::TextUnformatted(plugin.about.c_str());
                    ImGui::TextUnformatted(plugin.path.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                if (plugin.state == "missing")
                    missing_plugin(p, slotW, plugin, number, chosen, hovered);
                else
                    cartridge(p, slotW, plugin.name, plugin.owner, number, plugin.state, chosen, hovered);
                if (chosen)
                {
                    const float x = p.x + slotW * .5f, y = p.y + 274 * s;
                    dl()->AddTriangleFilled({x, y}, {x + 12 * s, y + 12 * s}, {x - 12 * s, y + 12 * s}, kWhite);
                }
            }
            else if (powered && i == count)
            {
                if (!u.notice.refused.empty())
                {
                    const bool out = area("##refused", p, {p.x + slotW, p.y + kSlot * s});
                    tip("Click to take it out");
                    const int v = dl()->VtxBuffer.Size;
                    cartridge(p, slotW, u.notice.refused, "", first + i + 1, "refused", false, false);
                    tilt(v, {p.x + slotW * .5f, p.y + kCart * .5f * s}, -3, -14 * s);
                    if (out)
                        u.notice = {};
                }
                else if (install_bay("##install", p, slotW, kCart * s, first + i + 1, !blocked))
                    install(u, s_);
            }
            else if (direct)
                cover(p, slotW);
            ImGui::PopID();
        }
    }

    // legend
    const float footY = rail_bottom(rows - 1) + 18 * s;
    const auto fine = type(Face::Body, 16);
    float x = o.x + kLeft * s;
    if (direct)
        text_within(fine, {x, footY}, 21 * s, o.x + W - kEdge * s, rgb(0xeef0f1),
                    "The rack has no power without " + g.loader + ". Only the DLL in the SDK port loads.");
    else
        for (const auto &[c, label] : {std::pair{0xff7a1au, "Installed by RUT"}, std::pair{0x3f6487u, "Owned by the ReSource plugin installer"},
                                       std::pair{0x8f9497u, "Other"}})
        {
            const ImVec2 a{x, footY + 4.5f * s}, b{x + 20 * s, footY + 16.5f * s};
            fill({a.x - s, a.y - s}, {b.x + s, b.y + s}, kBone);
            fill(a, b, rgb(c));
            text(fine, {b.x + 8 * s, footY}, 21 * s, rgb(0xeef0f1), label);
            x = b.x + (8 + 24) * s + width(fine, label);
        }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({W, footY + (21 + 18) * s - o.y});
    RSR_TUT_TARGET_WINDOW("replug.rack");
    ImGui::EndChild();
}

// ---------------------------------------------------------------- side panel
float label(const std::string &s_, float y, float x, float right, const std::string &tail = "")
{
    const float s = sc();
    fill({x, y + 9 * s}, {x + 10 * s, y + 19 * s}, kOrange);
    const auto t = type(Face::Saira, 19);
    text(t, {x + 20 * s, y}, 28 * s, kWhite, s_);
    if (!tail.empty())
    {
        const auto mono = type(Face::Mono, 16);
        const float from = std::max(x + 32 * s + width(t, s_), right - width(mono, tail));
        text_within(mono, {from, y}, 28 * s, right + 1, kSideDim, tail);
    }
    return y + 40 * s;
}
/* What a removal takes out or puts back. Returns the card's height; edge 0 is an empty dashed place. */
float removal_card(ImVec2 p, float w, float h, const char *title, const std::string &body, ImU32 edge, bool draw)
{
    const float s = sc(), line = 24 * s, padX = (edge ? 26 : 14) * s;
    const auto fine = type(Face::Body, 16);
    const auto lines = wrap(fine, body, w - padX - 12 * s, true);
    const float need = std::max(92 * s, 20 * s + line * float(lines.size() + (title ? 1 : 0)));
    if (!draw)
        return need;
    const ImVec2 end{p.x + w, p.y + h};
    float y = p.y + 12 * s;
    if (edge)
    {
        shadow(p, end, 20 * s);
        bone(plate_shape(p, end, 20 * s), p, end);
        fill(p, {p.x + 12 * s, end.y}, edge);
        text(type(Face::Semi, 19), {p.x + padX, y}, line, kInk, title);
        y += line;
    }
    else
    {
        const float dash = 6 * s, t = 2 * s;
        for (float x = p.x; x < end.x; x += dash * 2)
        {
            fill({x, p.y}, {std::min(end.x, x + dash), p.y + t}, rgb(0x7d848c));
            fill({x, end.y - t}, {std::min(end.x, x + dash), end.y}, rgb(0x7d848c));
        }
        for (float v = p.y; v < end.y; v += dash * 2)
        {
            fill({p.x, v}, {p.x + t, std::min(end.y, v + dash)}, rgb(0x7d848c));
            fill({end.x - t, v}, {end.x, std::min(end.y, v + dash)}, rgb(0x7d848c));
        }
    }
    for (const auto &l : lines)
    {
        text(fine, {p.x + padX, y}, line, edge ? kInk : rgb(0xc9cdd3), l);
        y += line;
    }
    return need;
}
float paragraph(const Type &t, const std::string &words, float x, float y, float w, float line, ImU32 color)
{
    for (const auto &l : wrap(t, words, w))
    {
        text(t, {x, y}, line, color, l);
        y += line;
    }
    return y;
}
/* What each plugin that comes with RUT is for, installed or not, and Install where its DLL is there. Returns the y
   below it. */
float bundled_list(Ui &u, State &s_, float x, float y, float right)
{
    const Game &g = u.game;
    if (g.bundled.empty())
        return y;
    const float s = sc(), w = right - x;
    const auto semi = type(Face::Semi, 19), body = type(Face::Body, 19), fine = type(Face::Body, 16), mono = type(Face::Mono, 16);
    const auto saved = s_.values.find("replug/bundled");
    const bool shown = saved == s_.values.end() || saved->second != "hidden";
    const char *const action = shown ? "Hide" : "Show";
    const float top = y;
    y = label("Plugins that come with RUT", y, x, right);
    if (button("##bundled", action, {right - button_width(action, false), top - 4 * s}, kPlain, true))
        s_.values["replug/bundled"] = shown ? "hidden" : "shown";
    RSR_TUT_CONTROL("replug.bundled");
    if (shown)
        for (const auto &p : g.bundled)
        {
            const std::string state = p.files.empty() ? "Template"
                                      : p.installed   ? "Installed"
                                      : p.notBuilt    ? "Not built"
                                                      : "Not installed";
            const bool offered = !p.installed && !p.sources.empty();
            const float tail = offered ? button_width("Install", false) : width(fine, state);
            if (!offered)
                text(fine, {right - tail, y}, 26 * s, p.installed ? kWhite : kSideDim, state);
            else if (button(("##install-" + p.label).c_str(), "Install", {right - tail, y - 4 * s}, kPlain, !locked(u)))
            {
                std::vector<std::string> a{"install"};
                a.insert(a.end(), p.sources.begin(), p.sources.end());
                change(u, s_, std::move(a), "Installing " + p.label);
            }
            y = paragraph(semi, p.label, x, y, w - tail - 12 * s, 26 * s, kWhite);
            for (const auto &file : p.files)
            {
                text_within(mono, {x, y}, 22 * s, right - tail - 12 * s, kSideDim, file);
                y += 22 * s;
            }
            y = paragraph(body, p.about, x, y, w, 24 * s, kSideText);
            if (p.installed && p.hasVoices)
            {
                const char *const voices = p.voicesInstalled ? "Voices installed"
                                           : p.hasSource     ? "Voices not installed"
                                                             : "Titanfall 2 was not found, so there are no voices";
                y = paragraph(body, voices, x, y + 6 * s, w, 24 * s, p.voicesInstalled ? kWhite : kSideDim);
                if (!p.voicesInstalled && !p.files.empty())
                {
                    const char *const add = p.hasSource ? "Add voices" : "Choose Titanfall 2 folder";
                    if (button(("##voices-" + p.label).c_str(), add, {x, y + 6 * s}, kPlain, !locked(u)))
                    {
                        std::vector<std::string> a{"voices", p.files[0]};
                        const auto folder = p.hasSource ? std::string() : pick(true);
                        if (!folder.empty())
                            a.insert(a.end(), {"--source", folder});
                        if (p.hasSource || !folder.empty())
                            change(u, s_, std::move(a), "Adding voices for " + p.label);
                    }
                    y += 44 * s;
                }
            }
            y += 18 * s;
        }
    return y + 8 * s;
}
void side(Ui &u, State &s_, ImVec2 size)
{
    const float s = sc();
    const auto &g = u.game;
    ImGui::BeginChild("##replug-side", size, 0, ImGuiWindowFlags_NoBackground);
    const ImVec2 wp = ImGui::GetWindowPos();
    fill(wp, {wp.x + size.x, wp.y + size.y}, rgb(0x2a2d33));
    fill(wp, {wp.x + std::max(1.f, std::floor(s)), wp.y + size.y}, rgb(0x16181c));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float x = o.x + 24 * s, right = o.x + ImGui::GetContentRegionAvail().x - 24 * s, w = right - x;
    const auto fine = type(Face::Body, 16), body = type(Face::Body, 19), mono = type(Face::Mono, 16);
    const bool blocked = locked(u);
    float y = o.y + 24 * s;
    int index = 0;
    if (const Plugin *p = selected(u, &index))
    {
        // ticket
        const auto paint = paint_of(p->owner);
        const auto number = type(Face::Stencil, 76), name = type(Face::Semi, 22);
        const auto digits = std::to_string(index + 1);
        const float nameX = x + 38 * s + width(number, digits);
        const auto lines = wrap(name, p->name, right - 20 * s - nameX, true);
        const float band = std::max(108 * s, 34 * s + 28 * s * float(lines.size()));
        const ImVec2 a{x, y}, b{right, y + 44 * s + band};
        shadow(a, b, 24 * s);
        const float split = y + 44 * s;
        gradient(plate_shape({x, split}, b, 0, 16 * s), {x, split}, b, 100, {{0, paint.deep}, {1, paint.light}});
        fill(plate_shape(a, {right, split}, 24 * s), kBone);
        const auto head = type(Face::Saira, 19);
        text(head, {x + 20 * s, y}, 44 * s, kInk, "Selected plugin");
        const auto owner = owner_text(p->owner, true);
        text(head, {right - 40 * s - width(head, owner), y}, 44 * s, kInk, owner);
        text(number, {x + 20 * s, split + (band - 76 * s) * .5f}, 76 * s, kBone, digits);
        const float lineY = split + (band - 28 * s * float(lines.size())) * .5f;
        for (size_t i = 0; i < lines.size(); ++i)
            text(name, {nameX, lineY + 28 * s * float(i)}, 28 * s, p->owner == "rut" ? rgb(0x1c1006) : kWhite, lines[i]);
        const float ruleY = b.y - 6 * s;
        fill({{x + 10 * s, ruleY}, {x + w * .74f, ruleY}, {x + w * .74f, b.y}, {x + 16 * s, b.y}}, kGold);
        fill({x + w * .75f, ruleY}, {x + w * .76f, b.y}, kGold);
        fill({x + w * .77f, ruleY}, b, kGold);
        RSR_TUT_TARGET_RECT("replug.ticket", a, b);
        y = b.y + 18 * s;

        if (!p->about.empty())
        {
            y = paragraph(type(Face::Semi, 19), p->label, x, y, w, 26 * s, kWhite);
            y = paragraph(body, p->about, x, y, w, 26 * s, kSideText) + 12 * s;
        }
        for (const auto &l : wrap(mono, p->path, w, true))
        {
            text(mono, {x, y}, 22 * s, rgb(0xd3d7dd), l);
            y += 22 * s;
        }
        y += 18 * s;

        // removal
        const float removalY = y;
        y = label("When you remove it", y, x, right);
        if (p->removable)
        {
            const auto list = path_text(fs::u8path(g.listing).filename(), false);
            const bool gone = p->state == "missing";
            const std::string out = gone ? (p->leavesList ? "Its line in " + list : "RUT's record of it")
                                    : p->leavesList ? "This DLL and its line in " + list
                                                    : "This DLL";
            const std::string in = p->replaced ? "The earlier DLL it replaced, kept by RUT" : "Nothing goes back in. It replaced no file.";
            const float half = (w - 40 * s) * .5f;
            const char *inTitle = p->replaced ? "Goes back in" : nullptr;
            const ImU32 inEdge = p->replaced ? kGreen : 0;
            const ImVec2 left{x, y}, second{right - half, y};
            const float h = std::max(removal_card(left, half, 0, "Comes out", out, kOrange, false),
                                     removal_card(second, half, 0, inTitle, in, inEdge, false));
            removal_card(left, half, h, "Comes out", out, kOrange, true);
            removal_card(second, half, h, inTitle, in, inEdge, true);
            const ImVec2 q{x + half + 6 * s, y + h * .5f - 14 * s};
            const float k = 28.f / 24;
            dl()->AddLine(at(q, 4 * k, 12 * k), at(q, 20 * k, 12 * k), kWhite, 2.1f * s);
            const ImVec2 tipPoints[] = {at(q, 13 * k, 5 * k), at(q, 20 * k, 12 * k), at(q, 13 * k, 19 * k)};
            dl()->AddPolyline(tipPoints, 3, kWhite, 0, 2.1f * s);
            y += h + 16 * s;
        }
        else
        {
            for (const auto &l : wrap(body, p->problem, w))
            {
                text(body, {x, y}, 26 * s, rgb(0xc9cdd3), l);
                y += 26 * s;
            }
            y += 12 * s;
        }
        RSR_TUT_TARGET_RECT("replug.removal", ImVec2(x, removalY), ImVec2(right, y));
        if (button("##remove", "Remove plugin", {x, y}, kDanger, p->removable && !blocked))
            change(u, s_, {"remove", p->name}, "Removing " + p->name);
        RSR_TUT_TARGET("replug.remove");
        const float noteX = x + button_width("Remove plugin", true) + 12 * s;
        text_within(fine, {noteX, y}, 36 * s, right, kSideDim, "Restart the game after a change");
        y += (36 + 26) * s;
    }

    y = bundled_list(u, s_, x, y, right);

    // history
    const float historyY = y;
    y = label("History", y, x, right, shown_path(g.historyFolder));
    if (!u.historyError.empty() || u.changes.empty())
        for (const auto &l : wrap(fine, u.historyError.empty() ? "RUT made no plugin changes in this game yet." : u.historyError, w))
        {
            text(fine, {x, y}, 22 * s, u.historyError.empty() ? kSideDim : rgb(0xff9d8f), l);
            y += 22 * s;
        }
    const float back = button_width("Roll back", false);
    for (size_t i = 0; i < u.changes.size(); ++i)
    {
        const auto &c = u.changes[i];
        const float tail = c.canRollBack ? back : c.status.empty() ? 0 : width(body, c.status);
        const auto lines = wrap(body, c.title, w - tail - 12 * s, true);
        const float h = 18 * s + 24 * s * float(lines.size()) + 19 * s;
        if (y + h > wp.y && y < wp.y + size.y)
        {
            float ty = y + 9 * s;
            for (const auto &l : lines)
            {
                text(body, {x, ty}, 24 * s, c.canRollBack ? kSideText : kSideDim, l);
                ty += 24 * s;
            }
            text(mono, {x, ty}, 19 * s, kSideDim, c.when);
            if (c.canRollBack)
            {
                ImGui::PushID(int(i));
                if (button("##rollback", "Roll back", {right - back, y + (h - 36 * s) * .5f}, kPlain, !blocked))
                    change(u, s_, {"rollback", "--transaction", c.id}, "Rolling back: " + c.title);
                RSR_TUT_TARGET("replug.rollback");
                ImGui::PopID();
            }
            else if (!c.status.empty())
                text(body, {right - tail, y}, h, kSideDim, c.status);
            if (i + 1 < u.changes.size())
                fill({x, y + h - std::max(1.f, std::floor(s))}, {right, y + h}, rgb(0x3c4047));
        }
        y += h;
    }
    RSR_TUT_TARGET_RECT("replug.history", ImVec2(x, historyY), ImVec2(right, y));
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({1, y + 24 * s - o.y});
    ImGui::EndChild();
}

// ---------------------------------------------------------------- plugin projects
#include "replug_scaffold.inl"

// ---------------------------------------------------------------- header, status bar, page
void header(Ui &u, State &s_)
{
    const float s = sc(), h = 56 * s, gap = 12 * s, W = ImGui::GetContentRegionAvail().x;
    const auto &t = ui::tok();
    const Look plain{t.hover, ui::with_alpha(t.text, .22f), t.text, false};
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const auto body = type(Face::Body, 19), semi = type(Face::Semi, 19), fine = type(Face::Body, 16), mono = type(Face::Mono, 16);
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill({o.x, o.y + h - std::max(1.f, std::floor(s))}, {o.x + W, o.y + h}, t.line);
    const float by = o.y + 10 * s;

    // right side
    float right = o.x + W - 20 * s - button_width("Install plugin DLL", true);
    const float installX = right;
    if (button("##install-dll", "Install plugin DLL", {installX, by}, kPrimary, u.hasList && !locked(u)))
        install(u, s_);
    RSR_TUT_TARGET("replug.install");
    right -= gap + button_width("Refresh", false);
    if (button("##refresh", "Refresh", {right, by}, plain, !busy(u) && !u.listJob.valid()))
        refresh(u, s_);
    RSR_TUT_CONTROL("replug.refresh");
    right -= gap + button_width("New plugin", false);
    if (button("##new-plugin", "New plugin", {right, by}, plain, true))
    {
        if (auto &f = scaffold(); f.open)
            f.open = false;
        else
            scaffold_open(f, u, s_);
    }
    RSR_TUT_CONTROL("replug.new_plugin");
    if (u.hasList)
    {
        const std::string state = u.running == Running::Yes ? "Game running" : u.running == Running::No ? "Game closed" : "Game state unknown";
        right -= 20 * s + width(body, state);
        text(body, {right, o.y}, h, t.text, state);
        dl()->AddCircleFilled({right - 13 * s, o.y + h * .5f}, 5 * s, u.running == Running::No ? rgb(0x4fc383) : kGold);
        right -= 18 * s;
        if (!u.runError.empty() && u.running == Running::Unknown)
        {
            area("##game-state", {right, o.y}, {right + 18 * s + width(body, state), o.y + h});
            tip(u.runError.c_str());
        }
    }
    right -= gap;

    // left side
    float x = o.x + 20 * s;
    text(semi, {x, o.y}, h, t.text, "RePlug");
    x += width(semi, "RePlug") + gap;
    fill({x, o.y + 16 * s}, {x + std::max(1.f, std::floor(s)), o.y + 40 * s}, t.line);
    x += gap + s;
    text(fine, {x, o.y}, h, t.dim, "Game folder");
    x += width(fine, "Game folder") + gap;
    const float browseW = button_width("Browse", false);
    const float labelW = u.hasList ? width(fine, u.game.label) + 20 * s : 0;
    const float box = std::clamp(right - x - gap - browseW - labelW, 120 * s, 600 * s);
    const std::string folder = u.hasList ? u.game.root : folder_in_use(u, s_);
    const ImVec2 a{x, o.y + 9 * s}, b{x + box, o.y + 47 * s};
    area("##folder", a, b);
    RSR_TUT_TARGET("replug.game");
    if (!folder.empty())
        tip(folder.c_str());
    fill(a, b, t.bg, 5 * s);
    dl()->AddRect(a, b, t.line, 5 * s);
    ui::draw_icon(dl(), ui::Icon::Folder, {a.x + 22 * s, o.y + h * .5f}, 20 * s, t.dim);
    text_within(mono, {a.x + 42 * s, a.y}, 38 * s, b.x - 12 * s, t.dim, folder.empty() ? "No game folder set" : redeploy::folder_text(folder));
    x = b.x + gap;
    if (button("##browse", "Browse", {x, by}, plain, !busy(u)))
        browse(u, s_);
    RSR_TUT_TARGET("replug.browse");
    x += browseW + 20 * s;
    if (u.hasList && right > x)
        text_within(fine, {x, o.y}, h, right, t.dim, u.game.label);
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({W, h});
}
void status_bar(const Ui &u)
{
    const float s = sc(), h = 32 * s, W = ImGui::GetContentRegionAvail().x;
    const auto &t = ui::tok();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill(o, {o.x + W, o.y + std::max(1.f, std::floor(s))}, t.line);
    const bool reading = u.listJob.valid(), failed = !u.listError.empty(), run = u.running == Running::Yes;
    dl()->AddCircleFilled({o.x + 23 * s, o.y + h * .5f}, 5 * s,
                          busy(u) || reading ? t.accent : failed ? t.err : run ? kGold : rgb(0x4fc383));
    text_within(type(Face::Body, 16), {o.x + 38 * s, o.y}, h, o.x + W - 18 * s, t.dim,
                busy(u)   ? u.changeText
                : reading ? "Reading the plugins"
                : failed  ? "The plugins could not be read"
                : run     ? "Changes are blocked while the game runs"
                          : "Ready");
    ImGui::Dummy({W, h});
    RSR_TUT_TARGET("replug.status");
}

/* Tutorials (app/tutorials/tut_replug.cpp): what they wait on and what they may ask for. The practice game folder is used
   without being stored as the user's choice; the folder in use before comes back when the tutorial ends. Plugins are only
   removed or rolled back by the user's own click. */
struct TutorialFolder
{
    bool pending = false; // applied once no worker job reads the other folder any more
    std::string folder;
};
TutorialFolder &tutorial_folder()
{
    static TutorialFolder f;
    return f;
}
void tutorial_hooks(Ui &u, State &s)
{
    auto &f = tutorial_folder();
    if (const char *example = RSR_TUT_REQUEST("replug.load_example"))
    {
        ui::tutorial::on_exit([&u, folder = u.folder, chosen = u.selected] {
            auto &back = tutorial_folder();
            if (!back.pending && !ui::tutorial::in_workspace(fs::u8path(u.folder)))
                return; // the user chose a folder of their own meanwhile
            u.selected = chosen;
            back = {true, folder};
        });
        f = {true, path_text(ui::tutorial::example(example), false)};
    }
    if (f.pending && !u.listJob.valid() && !u.historyJob.valid() && !busy(u))
    {
        f.pending = false;
        u.started = true;
        open_folder(u, s, f.folder);
    }
    const bool open = !f.pending && u.hasList && !u.again && ui::tutorial::in_workspace(fs::u8path(u.game.root));
    if (const char *name = RSR_TUT_REQUEST("replug.select"))
    {
        u.selected = name;
        u.reveal = true;
    }
    RSR_TUT_STATE("replug.example_open", open);
    RSR_TUT_STATE("replug.idle", !f.pending && !u.listJob.valid() && !u.historyJob.valid() && !busy(u));
    RSR_TUT_STATE("replug.compass_out",
                  open && std::none_of(u.game.plugins.begin(), u.game.plugins.end(),
                                       [](const Plugin &p) { return p.name == "Practice_Compass.dll"; }));
    RSR_TUT_STATE("replug.can_roll_back", open && std::any_of(u.changes.begin(), u.changes.end(),
                                                              [](const Change &c) { return c.canRollBack; }));
}
void draw(State &s)
{
    auto &u = view();
    if (!u.restored)
    {
        u.restored = true;
        if (auto it = s.values.find("replug/game"); it != s.values.end())
            u.folder = it->second;
    }
    if (!u.started && !folder_in_use(u, s).empty())
    {
        u.started = true;
        read_plugins(u, s);
    }
    poll(u, s);
    auto &project = scaffold();
    scaffold_poll(project);
    tutorial_hooks(u, s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::BeginChild("replug-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_F5, false) && !busy(u))
        refresh(u, s);
    header(u, s);
    const ImVec2 room{ImGui::GetContentRegionAvail().x, std::max(1.f, ImGui::GetContentRegionAvail().y - 32 * sc())};
    const float sideW = std::min(520 * sc(), room.x * .4f);
    if (u.hasList)
    {
        rack(u, s, {room.x - sideW, room.y});
        ImGui::SameLine(0, 0);
        if (project.open)
            scaffold_pane(project, u, s, {sideW, room.y});
        else
            side(u, s, {sideW, room.y});
    }
    else
    {
        ImGui::BeginChild("##replug-empty", {project.open ? room.x - sideW : room.x, room.y}, 0, ImGuiWindowFlags_NoBackground);
        if (u.listJob.valid())
        {
            ImGui::SetCursorPos({24 * sc(), 24 * sc()});
            ImGui::TextUnformatted("Reading the plugins");
        }
        else
        {
            const char *const buttons[] = {"Browse", "Refresh"};
            const int b = ui::empty_state("replug-empty", ui::module_info(ui::Module::RePlug).icon, "Choose a game folder",
                                          u.listError.empty() ? "RePlug installs, removes and rolls back the plugin DLLs of a game."
                                                              : u.listError.c_str(),
                                          buttons, 2);
            if (b == 0)
                browse(u, s);
            if (b == 1)
                refresh(u, s);
        }
        ImGui::EndChild();
        if (project.open)
        {
            ImGui::SameLine(0, 0);
            scaffold_pane(project, u, s, {sideW, room.y});
        }
    }
    status_bar(u);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
bool loading()
{
    auto &u = view();
    return u.listJob.valid() || u.historyJob.valid() || u.changeJob.valid() || scaffold().job.valid();
}
/* --ui-capture only: shows the game folder named by RUT_REPLUG_CAPTURE_GAME (else the configured one) through the real
   worker. It reads; nothing is installed. */
void capture_sample(State &s)
{
    auto &u = view();
    u.restored = u.started = true;
    std::array<wchar_t, 32768> input{};
    if (const auto n = GetEnvironmentVariableW(L"RUT_REPLUG_CAPTURE_GAME", input.data(), DWORD(input.size())); n && n < input.size())
        u.folder = path_text(fs::path(input.data()), false);
    read_plugins(u, s);
    if (u.listJob.valid())
        u.listJob.wait();
    if (u.historyJob.valid())
        u.historyJob.wait();
    poll(u, s);
}
} // namespace replug
