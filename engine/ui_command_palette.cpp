// App-wide command palette and command registry (ui3 S1 + ui1 WP4). See engine/ui_command_palette.hpp.
// Rules: no heap allocation per frame while open and idle (results rebuild only on keystrokes and registry
// changes), clipped rows, no separators in UI text.
#include "engine/ui_command_palette.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/ui_tutorial.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <vector>
#include <windows.h>
#include "engine/alpha/preview_frame_rate.hpp"
#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cfloat>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace rsr::ui::palette
{
namespace
{
// Recent commands: one entry per distinct command id (most recent first),
// so the list is bounded by the registered commands.
struct Item
{
    Entry e;
    std::string fold_label, fold_hay; // lowercase label; lowercase label + group + keywords + kind
    std::string shortcut;             // refreshed on open (rebinds while closed)
    bool from_actions = false;
};
struct Hit
{
    int item = -1;
    int asset = -1;
    int score = 0;
    std::vector<std::pair<std::size_t, std::size_t>> marks;
    bool current = false;
    Kind kind = Kind::Command;
};
struct Row
{
    int hit = -1;
    Kind header = Kind::Count;
    float y = 0, h = 0;
};
struct Palette
{
    std::vector<Item> items;
    std::unordered_map<std::string, int> index;
    std::size_t action_count = 0;
    bool builtins = false;
    std::vector<std::string> contexts_known, contexts_seen;
    std::string context_live;
    int context_frame = -10;
    void (*module_opener)(Module) = nullptr;
    AssetSource entities{};
    int entity_frame = -1;
    std::uint64_t entity_revision = 0;
    void (*inspect)(void *, std::size_t) = nullptr;
    bool searching_entities = false, index_entities = false;
    AssetSource assets{};
    const void *asset_revision = nullptr;
    std::size_t asset_count = SIZE_MAX;
    std::vector<std::string> asset_names, asset_fold, asset_types;
    /* asset and entity hits form a virtual list: the scan stops once the visible rows are filled
       and resumes as the list scrolls */
    std::size_t asset_scan = 0;
    bool asset_more = false;
    std::string asset_query;
    int asset_page = 1;
    float list_cap_h = 0;
    ImVec2 list_min{}, list_max{};
    std::vector<std::string> recent, pin_list;
    std::string state_file;
    bool state_loaded = false, state_file_set = false;
    bool open = false, focus_input = false, scroll_to_sel = false, dirty = true;
    int open_frame = -10;
    char query[256]{};
    char last_query[256]{};
    int filter = -1; /* -1 all, else Kind */
    std::vector<Hit> hits;
    std::vector<Row> rows;
    float content_h = 0;
    int sel = -1;
    bool dock_requested = false;
    int dock_frame = -1;
    ImGuiContext *dock_context = nullptr;
    ImVec2 dock_pos{}, dock_size{};
    int frame_done = -1;
    ImGuiContext *frame_context = nullptr;
    char value_buf[96]{};
    char notice[96]{};
    double notice_until = 0;
    double last_search_ms = 0, items_ms = 0;
};
Palette &P()
{
    static Palette p;
    return p;
}

void fold_into(std::string &out, std::string_view text)
{
    for (unsigned char c : text)
        out.push_back(char(c < 128 ? std::tolower(c) : c));
}
std::string folded(std::string_view text)
{
    std::string s;
    s.reserve(text.size());
    fold_into(s, text);
    return s;
}
void reindex(Item &it)
{
    it.fold_label = folded(it.e.label);
    it.fold_hay = it.fold_label;
    it.fold_hay.push_back(' ');
    fold_into(it.fold_hay, it.e.group);
    it.fold_hay.push_back(' ');
    fold_into(it.fold_hay, it.e.keywords);
    it.fold_hay.push_back(' ');
    fold_into(it.fold_hay, kind_name(it.e.kind));
}
void add_item(Entry e, bool from_actions)
{
    auto &p = P();
    Item it;
    it.e = std::move(e);
    it.from_actions = from_actions;
    reindex(it);
    if (!it.e.context.empty() &&
        std::find(p.contexts_known.begin(), p.contexts_known.end(), it.e.context) == p.contexts_known.end())
        p.contexts_known.push_back(it.e.context);
    if (auto f = p.index.find(it.e.id); f != p.index.end())
    {
        if (from_actions && !p.items[std::size_t(f->second)].from_actions)
            return; /* a module's own entry beats the generic action entry */
        p.items[std::size_t(f->second)] = std::move(it);
    }
    else
    {
        p.index.emplace(it.e.id, int(p.items.size()));
        p.items.push_back(std::move(it));
    }
    p.dirty = true;
}
void rebuild_index_map()
{
    auto &p = P();
    p.index.clear();
    for (std::size_t i = 0; i < p.items.size(); ++i)
        p.index.emplace(p.items[i].e.id, int(i));
    p.dirty = true;
}

/* ---------- built-in sources ---------- */
std::string group_of_action(const keys::Action &a)
{
    if (a.module != "ReBuild")
        return a.module;
    auto first = a.id.find('.');
    auto second = a.id.find('.', first + 1);
    if (first == std::string::npos || second == std::string::npos)
        return "ReBuild";
    auto seg = a.id.substr(first + 1, second - first - 1);
    if (seg == "baked")
        return "Baked preview";
    if (!seg.empty())
        seg[0] = char(std::toupper(static_cast<unsigned char>(seg[0])));
    return seg;
}
bool command_like(const keys::Action &a)
{
    if (a.flags & (keys::Reserved | keys::Hold))
        return false;
    if (a.id == "app.command_palette" || a.id.rfind("rv.", 0) == 0)
        return false;
    for (const char *s : {"rebuild.click", "rebuild.drag", "rebuild.gizmo", "rebuild.brush", "rebuild.fly",
                          "rebuild.camera", "camera"})
        if (a.scope == s)
            return false;
    return a.label.find("(hold)") == std::string::npos;
}
void sync_actions()
{
    auto &p = P();
    const auto &list = keys::actions();
    if (list.size() == p.action_count)
        return;
    p.action_count = list.size();
    for (const auto &a : list)
    {
        if (!command_like(a))
            continue;
        Entry e;
        e.id = a.id;
        e.label = a.label;
        e.group = group_of_action(a);
        e.action = a.id;
        e.keywords = a.module + " " + a.id;
        e.kind = a.id.find(".tool.") != std::string::npos ? Kind::Tool : Kind::Command;
        if (a.module != "App")
        {
            const auto dot = a.id.find('.');
            e.context = a.id.substr(0, dot);
            if (e.context == "preview")
                e.context = "research";
        } /* listed always until that module calls set_context */
        e.icon = e.kind == Kind::Tool ? Icon::Target : Icon::None;
        add_item(std::move(e), true);
    }
}
void ensure_builtins()
{
    auto &p = P();
    if (p.builtins)
        return;
    p.builtins = true;
    for (int i = 0; i < kModuleCount; ++i)
    {
        if (!module_listed(Module(i)))
            continue;
        const auto &info = module_info(Module(i));
        Entry e;
        e.id = std::string("module.") + info.name;
        e.label = info.name;
        e.group = info.group ? info.group : "";
        e.keywords = std::string("open module ") + (info.description ? info.description : "");
        e.kind = Kind::Module;
        e.icon = info.icon;
        e.run = [i] {
            if (P().module_opener)
                P().module_opener(Module(i));
        };
        e.enabled = [] {
            return P().module_opener != nullptr;
        };
        add_item(std::move(e), false);
    }
    {
        Entry e;
        e.id = "app.keyboard_shortcuts";
        e.label = "Keyboard shortcuts";
        e.group = "Preferences";
        e.keywords = "keybindings hotkeys rebind keys";
        e.kind = Kind::Panel;
        e.icon = Icon::Settings;
        e.run = [] {
            if (P().module_opener)
                P().module_opener(Module::Settings);
        };
        add_item(std::move(e), false);
    }
    {
        Entry e;
        e.id = "settings.preview.vsync";
        e.label = "VSync";
        e.group = "Preview display";
        e.keywords = "vertical sync tearing frame rate";
        e.kind = Kind::Setting;
        e.icon = Icon::Sliders;
        e.keep_open = true;
        e.run = [] {
            auto &o = PreviewFrameRate::Settings();
            o.vsync = !o.vsync;
            ImGui::MarkIniSettingsDirty();
        };
        e.value = [](char *t, int n) {
            std::snprintf(t, std::size_t(n), "%s", PreviewFrameRate::Settings().vsync ? "On" : "Off");
        };
        add_item(std::move(e), false);
    }
    {
        Entry e;
        e.id = "settings.preview.limit_fps";
        e.label = "Limit animation preview FPS";
        e.group = "Preview display";
        e.keywords = "frame rate cap";
        e.kind = Kind::Setting;
        e.icon = Icon::Sliders;
        e.keep_open = true;
        e.run = [] {
            auto &o = PreviewFrameRate::Settings();
            o.limit = !o.limit;
            ImGui::MarkIniSettingsDirty();
        };
        e.enabled = [] {
            return !PreviewFrameRate::Settings().vsync;
        };
        e.value = [](char *t, int n) {
            const auto &o = PreviewFrameRate::Settings();
            if (o.limit)
                std::snprintf(t, std::size_t(n), "%d FPS", o.FPS());
            else
                std::snprintf(t, std::size_t(n), "Off");
        };
        add_item(std::move(e), false);
    }
}

/* ---------- persistence of recent and pins ---------- */
std::string default_state_file()
{
    const auto &f = keys::user_file();
    if (f.empty())
        return {};
    return (f.parent_path() / "command_palette.txt").string();
}
void load_state()
{
    auto &p = P();
    if (p.state_loaded)
        return;
    p.state_loaded = true;
    if (!p.state_file_set)
        p.state_file = default_state_file();
    if (p.state_file.empty())
        return;
    std::ifstream in(std::filesystem::u8path(p.state_file));
    std::string line;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.rfind("recent ", 0) == 0)
        {
            auto id = keys::current_action_id(line.substr(7));
            if (std::find(p.recent.begin(), p.recent.end(), id) == p.recent.end())
                p.recent.push_back(std::move(id));
        }
        else if (line.rfind("pin ", 0) == 0)
        {
            auto id = keys::current_action_id(line.substr(4));
            if (std::find(p.pin_list.begin(), p.pin_list.end(), id) == p.pin_list.end())
                p.pin_list.push_back(std::move(id));
        }
    }
}
void save_state()
{
    auto &p = P();
    if (p.state_file.empty())
        return;
    std::error_code ec;
    const auto path = std::filesystem::u8path(p.state_file);
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (auto &r : p.recent)
        out << "recent " << r << "\n";
    for (auto &r : p.pin_list)
        out << "pin " << r << "\n";
}
void push_recent(const std::string &id)
{
    auto &p = P();
    auto it = std::find(p.recent.begin(), p.recent.end(), id);
    if (it != p.recent.end())
        p.recent.erase(it);
    p.recent.insert(p.recent.begin(), id);
    save_state();
}

/* ---------- search ---------- */
/* Module-owned entries (context set) are browsed only inside their module;
   elsewhere they appear only in search, ranked lower. */
bool context_listed(const Item &it, bool searching = false)
{
    auto &p = P();
    if (it.e.context.empty() || searching)
        return true;
    return p.context_live == it.e.context && ImGui::GetFrameCount() - p.context_frame <= 2;
}
bool context_live(const Item &it)
{
    auto &p = P();
    return !it.e.context.empty() && p.context_live == it.e.context && ImGui::GetFrameCount() - p.context_frame <= 2;
}
struct Tokens
{
    std::vector<std::string_view> t;
    int n = 0;
}; /* every word of the query counts; built once per query */
Tokens tokenize(std::string_view q)
{
    Tokens out;
    std::size_t at = 0;
    while (at < q.size())
    {
        while (at < q.size() && q[at] == ' ')
            ++at;
        auto end = q.find(' ', at);
        if (end == q.npos)
            end = q.size();
        if (end > at)
        {
            out.t.push_back(q.substr(at, end - at));
            ++out.n;
        }
        at = end;
    }
    return out;
}
bool word_start(std::string_view s, std::size_t pos)
{
    return pos == 0 || s[pos - 1] == ' ' || s[pos - 1] == '_' || s[pos - 1] == '.' || s[pos - 1] == '/' ||
           s[pos - 1] == '-' || s[pos - 1] == ':';
}
/* Score of one item against the folded query tokens; -1 when a token does not match. */
int score_text(std::string_view label, std::string_view hay, const Tokens &q, Hit &hit)
{
    int score = 0;
    for (int k = 0; k < q.n; ++k)
    {
        const auto tok = q.t[std::size_t(k)];
        auto pos = label.find(tok);
        int s = -1;
        if (pos != std::string_view::npos)
        {
            s = pos == 0 ? 120 : word_start(label, pos) ? 95 : 60;
            if (!word_start(label, pos))
                for (auto next = label.find(tok, pos + 1); next != std::string_view::npos;
                     next = label.find(tok, next + 1))
                    if (word_start(label, next))
                    {
                        pos = next;
                        s = 95;
                        break;
                    }
            hit.marks.emplace_back(pos, pos + tok.size());
        }
        else if (hay.find(tok) != std::string_view::npos)
            s = 30;
        else
        { /* fuzzy subsequence over the label: "tgr" finds "toggle grid" */
            /* each letter continues the previous match or starts a word ("shgr" finds "show grid"),
               so stray letters do not match */
            std::size_t at = 0;
            int jumps = 0;
            bool ok = true;
            bool first = true;
            for (char c : tok)
            {
                std::size_t f = std::string_view::npos;
                if (!first && at < label.size() && label[at] == c)
                    f = at;
                else
                    for (auto pos2 = label.find(c, at); pos2 != std::string_view::npos; pos2 = label.find(c, pos2 + 1))
                        if (word_start(label, pos2))
                        {
                            f = pos2;
                            ++jumps;
                            break;
                        }
                if (f == std::string_view::npos)
                {
                    ok = false;
                    break;
                }
                hit.marks.emplace_back(f, f + 1);
                at = f + 1;
                first = false;
            }
            if (ok)
                s = std::max(5, 28 - jumps * 3);
        }
        if (s < 0)
            return -1;
        score += s;
    }
    std::sort(hit.marks.begin(), hit.marks.end());
    return std::max(0, score - int(label.size() / 8));
}
// Extend the index only as far as the first page of matches needs.
// A bare @ should not format every entity in a large map.
void prepare_index(const AssetSource &a)
{
    auto &p = P();
    if (p.index_entities == p.searching_entities && a.revision == p.asset_revision && a.count == p.asset_count)
        return;
    p.index_entities = p.searching_entities;
    p.asset_revision = a.revision;
    p.asset_count = a.count;
    p.asset_names.clear();
    p.asset_fold.clear();
    p.asset_types.clear();
}
void search_index(const AssetSource &source, const Tokens &tokens, bool resume)
{
    auto &p = P();
    prepare_index(source);
    if (!resume)
        p.asset_scan = 0;
    p.asset_more = false;
    if (!source.name)
        return;
    const auto batch = p.hits.size();
    int found = 0;
    std::size_t i = std::min(p.asset_scan, p.asset_names.size());
    for (; i < source.count && found < p.asset_page; ++i)
    {
        if (i == p.asset_names.size())
        {
            p.asset_names.push_back(source.name(source.user, i));
            p.asset_fold.push_back(folded(p.asset_names.back()));
            if (!p.searching_entities)
                p.asset_types.push_back(source.type ? source.type(source.user, i) : std::string());
        }
        const auto &f = p.asset_fold[i];
        if (!std::all_of(tokens.t.begin(), tokens.t.begin() + tokens.n,
                         [&](auto token) { return f.find(token) != f.npos; }))
            continue;
        Hit h;
        h.asset = int(i);
        h.kind = Kind::Asset;
        const auto slash = p.searching_entities ? std::string::npos : f.find_last_of("/\\");
        const auto start = slash == f.npos ? 0 : slash + 1;
        for (int k = 0; k < tokens.n; ++k)
        {
            const auto token = tokens.t[std::size_t(k)];
            const auto at = f.find(token, start);
            if (k == 0)
                h.score = at == f.npos ? 20 : at == start ? 90 : 60;
            if (at != f.npos)
                h.marks.emplace_back(at - start, at - start + token.size());
        }
        std::sort(h.marks.begin(), h.marks.end());
        ++found;
        p.hits.push_back(std::move(h));
    }
    p.asset_scan = i;
    p.asset_more = i < source.count;
    /* earlier pages keep their rows; each new page is ranked within itself */
    std::stable_sort(p.hits.begin() + std::ptrdiff_t(batch), p.hits.end(),
                     [](const Hit &a, const Hit &b) { return a.score > b.score; });
}
int kind_rank(Kind k)
{
    switch (k)
    {
    case Kind::Recent:
        return 7;
    case Kind::Tool:
        return 1;
    case Kind::Command:
        return 2;
    case Kind::Panel:
        return 3;
    case Kind::Setting:
        return 4;
    case Kind::Module:
        return 5;
    case Kind::Asset:
        return 6;
    default:
        return 7;
    }
}
/* rows with group headers and y offsets for manual clipping */
void layout_rows()
{
    auto &p = P();
    const auto &m = met();
    const float header_h = 27 * m.scale, row_h = 32 * m.scale;
    p.rows.clear();
    float y = 0;
    Kind current = Kind::Count;
    for (int i = 0; i < int(p.hits.size()); ++i)
    {
        if (p.hits[std::size_t(i)].kind != current)
        {
            current = p.hits[std::size_t(i)].kind;
            p.rows.push_back({-1, current, y, header_h});
            y += header_h;
        }
        p.rows.push_back({i, Kind::Count, y, row_h});
        y += row_h;
    }
    p.content_h = std::max(y, 44 * m.scale);
}
/* next page of the asset or entity list once the view nears its end; selection and scroll stay */
void extend_assets()
{
    auto &p = P();
    if (!p.asset_more)
        return;
    const auto tokens = tokenize(p.asset_query);
    search_index(p.searching_entities ? p.entities : p.assets, tokens, true);
    layout_rows();
}
void search()
{
    auto &p = P();
    const auto start = std::chrono::steady_clock::now();
    sync_actions();
    char fq[256];
    std::size_t n = 0;
    for (const char *c = p.query; *c && n + 1 < sizeof fq; ++c)
        fq[n++] = char(std::tolower(static_cast<unsigned char>(*c)));
    fq[n] = 0;
    std::string_view q(fq, n);
    int filter = p.filter;
    p.searching_entities = q.starts_with('@') && p.entity_frame == ImGui::GetFrameCount();
    if (!q.empty() && q[0] == '>')
    {
        filter = int(Kind::Command);
        q.remove_prefix(1);
    }
    else if (!q.empty() && q[0] == '@')
    {
        filter = int(Kind::Asset);
        q.remove_prefix(1);
    }
    const auto tokens = tokenize(q);
    p.hits.clear();
    auto allowed = [&](Kind k) {
        return filter < 0 || Kind(filter) == k;
    };
    if (tokens.n == 0 && filter < 0)
        for (auto &id : p.recent)
            if (auto f = p.index.find(id); f != p.index.end() && context_listed(p.items[std::size_t(f->second)]))
            {
                Hit h;
                h.item = f->second;
                h.kind = Kind::Recent;
                h.score = 1000;
                p.hits.push_back(std::move(h));
            }
    for (std::size_t i = 0; i < p.items.size(); ++i)
    {
        const auto &it = p.items[i];
        if (!allowed(it.e.kind) || !context_listed(it, tokens.n > 0))
            continue;
        Hit h;
        h.item = int(i);
        h.kind = it.e.kind;
        if (tokens.n)
        {
            h.score = score_text(it.fold_label, it.fold_hay, tokens, h);
            if (h.score < 0)
                continue;
        }
        h.current = context_live(it) && it.e.kind == Kind::Tool && (!it.e.current_mode || it.e.current_mode());
        if (context_live(it))
            h.score += 40;
        else if (!it.e.context.empty())
            h.score -= 30;
        if (std::find(p.recent.begin(), p.recent.end(), it.e.id) != p.recent.end())
            h.score += 15;
        p.hits.push_back(std::move(h));
    }
    p.items_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const auto &m = met();
    const float row_h = 32 * m.scale;
    p.asset_page = std::max(1, int(std::ceil(p.list_cap_h / row_h))) + 1;
    p.asset_query.assign(q);
    p.asset_more = false;
    if (p.searching_entities)
        search_index(p.entities, tokens, false);
    else if (tokens.n && allowed(Kind::Asset) && (filter == int(Kind::Asset) || tokens.t[0].size() >= 3))
        search_index(p.assets, tokens, false);
    std::stable_sort(p.hits.begin(), p.hits.end(), [](const Hit &a, const Hit &b) {
        if (a.kind != b.kind)
            return kind_rank(a.kind) < kind_rank(b.kind);
        if (a.current != b.current)
            return a.current;
        return a.score > b.score;
    });
    layout_rows();
    p.sel = -1;
    // Keep the visual group order while Enter targets the strongest search match.
    int best = 0;
    for (int i = 0; i < int(p.rows.size()); ++i)
    {
        const int hit = p.rows[std::size_t(i)].hit;
        if (hit < 0)
            continue;
        const auto &h = p.hits[std::size_t(hit)];
        if (p.sel < 0 || (tokens.n && h.score > best))
        {
            p.sel = i;
            best = h.score;
        }
    }
    p.scroll_to_sel = true;
    std::memcpy(p.last_query, p.query, sizeof p.query);
    p.dirty = false;
    p.last_search_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/* ---------- running ---------- */
bool item_enabled(const Item &it)
{
    return !it.e.enabled || it.e.enabled();
}
void run_item(int index, bool keep)
{
    auto &p = P();
    auto &it = p.items[std::size_t(index)];
    if (!item_enabled(it))
        return;
    const std::string id = it.e.id;
    push_recent(id);
    auto fn = it.e.run;
    const auto action = it.e.action;
    if (!(keep || it.e.keep_open))
        close();
    if (fn)
        fn();
    else if (!action.empty())
        keys::trigger(action);
    if (P().open)
    {
        P().dirty = true;
    }
}
void run_hit(int row, bool keep, bool panel = false)
{
    auto &p = P();
    if (row < 0 || row >= int(p.rows.size()) || p.rows[std::size_t(row)].hit < 0)
        return;
    const auto &h = p.hits[std::size_t(p.rows[std::size_t(row)].hit)];
    if (h.asset >= 0)
    {
        const auto &source = p.searching_entities ? p.entities : p.assets;
        const auto opener = panel && p.searching_entities ? p.inspect : source.open;
        close();
        if (opener && std::size_t(h.asset) < source.count)
            opener(source.user, std::size_t(h.asset));
        return;
    }
    if (panel)
    {
        const auto &it = p.items[std::size_t(h.item)];
        if (!item_enabled(it))
            return;
        if (it.e.open_panel)
        {
            auto fn = it.e.open_panel;
            push_recent(it.e.id);
            close();
            fn();
            return;
        }
        if (it.e.kind != Kind::Panel && it.e.kind != Kind::Module)
        {
            std::snprintf(p.notice, sizeof p.notice, "No linked panel for %s", it.e.label.c_str());
            p.notice_until = ImGui::GetTime() + 2;
            return;
        }
    }
    run_item(h.item, keep);
}
void toggle_pin(int row)
{
    auto &p = P();
    if (row < 0 || row >= int(p.rows.size()) || p.rows[std::size_t(row)].hit < 0)
        return;
    const auto &h = p.hits[std::size_t(p.rows[std::size_t(row)].hit)];
    if (h.item < 0)
        return;
    const auto &id = p.items[std::size_t(h.item)].e.id;
    auto it = std::find(p.pin_list.begin(), p.pin_list.end(), id);
    const bool pinned = it == p.pin_list.end();
    if (pinned)
        p.pin_list.push_back(id);
    else
        p.pin_list.erase(it);
    save_state();
    std::snprintf(p.notice, sizeof p.notice, "%s %s",
                  pinned ? "Pinned to the header:" : "Unpinned:", p.items[std::size_t(h.item)].e.label.c_str());
    p.notice_until = ImGui::GetTime() + 2.5;
}

/* ---------- drawing ---------- */
Icon kind_icon(Kind k)
{
    switch (k)
    {
    case Kind::Tool:
        return Icon::Target;
    case Kind::Command:
        return Icon::Play;
    case Kind::Panel:
        return Icon::Layers;
    case Kind::Setting:
        return Icon::Sliders;
    case Kind::Module:
        return Icon::Grid;
    case Kind::Asset:
        return Icon::File;
    case Kind::Recent:
        return Icon::Clock;
    default:
        return Icon::None;
    }
}
Icon asset_icon(std::string_view type)
{
    if (type.find("txtr") != type.npos || type.find("vtf") != type.npos || type.find("tex") != type.npos)
        return Icon::Texture;
    if (type.find("matl") != type.npos || type.find("vmt") != type.npos || type.find("mat") != type.npos)
        return Icon::Material;
    if (type.find("mdl") != type.npos || type.find("rmdl") != type.npos)
        return Icon::Cube;
    if (type.find("seq") != type.npos || type.find("arig") != type.npos || type.find("aseq") != type.npos)
        return Icon::Sequence;
    if (type.find("efct") != type.npos || type.find("pcf") != type.npos)
        return Icon::ReIgnite;
    if (type.find("ui") != type.npos)
        return Icon::ReInterface;
    if (type.find("wav") != type.npos || type.find("asrc") != type.npos)
        return Icon::Wave;
    return Icon::File;
}
const char *header_text(Kind k)
{
    switch (k)
    {
    case Kind::Recent:
        return "RECENT";
    case Kind::Tool:
        return "TOOLS (CURRENT MODE FIRST)";
    case Kind::Command:
        return "COMMANDS";
    case Kind::Panel:
        return "PANELS";
    case Kind::Setting:
        return "SETTINGS";
    case Kind::Module:
        return "MODULES";
    case Kind::Asset:
        return P().searching_entities ? "ENTITIES" : "ASSETS";
    default:
        return "";
    }
}
void text_at(ImDrawList *d, ImVec2 pos, ImU32 col, const char *b, const char *e = nullptr)
{
    d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, col, b, e);
}
float text_w(const char *b, const char *e = nullptr)
{
    return ImGui::CalcTextSize(b, e).x;
}
/* Key cap drawn right-aligned ending at right; returns its left edge. */
float cap_at(ImDrawList *d, float right, float cy, const char *key)
{
    const auto &t = tok();
    const auto &m = met();
    push_font_mono();
    const float w = text_w(key) + m.space_s, h = ImGui::GetFontSize() + 4 * m.scale;
    d->AddRectFilled({right - w, cy - h * .5f}, {right, cy + h * .5f}, t.raised, m.radius_s * .75f);
    text_at(d, {right - w + m.space_xs, cy - ImGui::GetFontSize() * .5f}, t.dim, key);
    pop_font();
    return right - w;
}
void draw_row(ImDrawList *d, const Row &r, int row_index, ImVec2 origin, float width)
{
    auto &p = P();
    const auto &t = tok();
    const auto &m = met();
    const ImVec2 a(origin.x, origin.y + r.y), b(origin.x + width, origin.y + r.y + r.h);
    if (r.hit < 0)
    {
        push_font_small();
        text_at(d, {a.x + 14 * m.scale, b.y - ImGui::GetFontSize() - m.space_xs}, t.faint, header_text(r.header));
        pop_font();
        return;
    }
    const auto &h = p.hits[std::size_t(r.hit)];
    ImGui::SetCursorScreenPos(a);
    ImGui::PushID(row_index);
    ImGui::InvisibleButton("##row", {width, r.h});
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    ImGui::PopID();
    if (hovered && (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0))
        p.sel = row_index;
    const bool selected = p.sel == row_index;
    if (selected)
        d->AddRectFilled(a, b, t.accent_soft);
    const float cy = (a.y + b.y) * .5f;
    const float fs = ImGui::GetFontSize();
    const char *label;
    const char *label_end = nullptr;
    const char *group = "";
    Icon icon;
    ImU32 icon_col = t.dim;
    bool enabled = true;
    const char *shortcut = "";
    const Item *item = nullptr;
    if (h.asset >= 0)
    {
        const auto &name = p.asset_names[std::size_t(h.asset)];
        const auto slash = p.searching_entities ? std::string::npos : name.find_last_of("/\\");
        label = name.c_str() + (slash == std::string::npos ? 0 : slash + 1);
        label_end = name.c_str() + name.size();
        group = p.searching_entities ? "Entity" : p.asset_types[std::size_t(h.asset)].c_str();
        icon = p.searching_entities ? Icon::Cube : asset_icon(p.asset_types[std::size_t(h.asset)]);
    }
    else
    {
        item = &p.items[std::size_t(h.item)];
        label = item->e.label.c_str();
        group = kind_name(item->e.kind);
        icon = item->e.icon != Icon::None ? item->e.icon : kind_icon(item->e.kind);
        enabled = item_enabled(*item);
        shortcut = item->shortcut.c_str();
    }
    int owner = kModuleCount;
    if (item && item->e.kind == Kind::Module)
        for (int i = 0; i < kModuleCount; ++i)
            if (item->e.label == module_info(Module(i)).name)
            {
                owner = i;
                icon_col = module_info(Module(i)).color;
                break;
            }
    if (owner < kModuleCount)
        draw_module_icon(d, Module(owner), {a.x + 22 * m.scale, cy}, 20 * m.scale, icon_col);
    else
        draw_icon(d, icon, {a.x + 22 * m.scale, cy}, 16 * m.scale, selected ? t.accent : icon_col);
    const float tx = a.x + 40 * m.scale, ty = cy - fs * .5f;
    const ImU32 col = enabled ? t.text : t.faint;
    /* right side first: key cap, value, group */
    float right = b.x - 14 * m.scale;
    if (*shortcut)
    {
        right = cap_at(d, right, cy, shortcut) - 20 * m.scale;
    }
    if (item && item->e.value)
    {
        item->e.value(p.value_buf, int(sizeof p.value_buf));
        const float w = text_w(p.value_buf);
        right -= w;
        text_at(d, {right, ty}, enabled ? t.accent : t.faint, p.value_buf);
        right -= m.space_s;
    }
    if (*group)
    {
        push_font_small();
        const float w = text_w(group);
        const float gx = right - w;
        if (gx > tx + 80 * m.scale)
        {
            text_at(d, {gx, cy - ImGui::GetFontSize() * .5f}, t.faint, group);
            right = gx - m.space_s;
        }
        pop_font();
    }
    /* Draw all matching spans, including fuzzy initials and overlapping tokens. */
    d->PushClipRect({tx, a.y}, {std::max(tx, right), b.y}, true);
    const char *end = label_end ? label_end : label + std::strlen(label);
    float x = tx;
    const char *cursor = label;
    auto segment = [&](const char *until, ImU32 color) {
        if (until <= cursor)
            return;
        text_at(d, {x, ty}, color, cursor, until);
        x += text_w(cursor, until);
        cursor = until;
    };
    for (auto [first, last] : h.marks)
    {
        if (last > std::size_t(end - label))
            continue;
        segment(label + first, col);
        segment(label + last, enabled ? t.accent : t.faint);
    }
    segment(end, col);
    d->PopClipRect();
    if (clicked)
    {
        p.sel = row_index;
        run_hit(row_index, false, ImGui::GetIO().KeyCtrl);
    }
}
void move_sel(int delta)
{
    auto &p = P();
    if (p.rows.empty())
        return;
    int i = p.sel;
    const int n = int(p.rows.size());
    for (int step = 0; step < std::abs(delta); ++step)
    {
        int j = i;
        do
        {
            j += delta > 0 ? 1 : -1;
        } while (j >= 0 && j < n && p.rows[std::size_t(j)].hit < 0);
        if (j < 0 || j >= n)
            break;
        i = j;
    }
    if (i != p.sel)
    {
        p.sel = i;
        p.scroll_to_sel = true;
    }
}
void draw()
{
    auto &p = P();
    const auto &t = tok();
    const auto &m = met();
    auto &io = ImGui::GetIO();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    if (p.searching_entities != (p.query[0] == '@' && p.entity_frame == ImGui::GetFrameCount()) || p.dirty ||
        std::strcmp(p.query, p.last_query) != 0)
        search();
    /* keys inside the palette */
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        close();
        return;
    }
    for (auto &c : keys::bindings("app.command_palette"))
        if (c.key >= ImGuiKey_F1 && c.key <= ImGuiKey_F24 && !c.mods && ImGui::IsKeyPressed(ImGuiKey(c.key), false) &&
            ImGui::GetFrameCount() != p.open_frame)
        {
            close();
            return;
        }
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true))
        move_sel(1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true))
        move_sel(-1);
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true))
        move_sel(8);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true))
        move_sel(-8);
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false))
    { /* cycle the kind filter */
        static constexpr int order[] = {-1,
                                        int(Kind::Command),
                                        int(Kind::Tool),
                                        int(Kind::Panel),
                                        int(Kind::Setting),
                                        int(Kind::Module),
                                        int(Kind::Asset)};
        constexpr int count = int(std::size(order));
        int i = 0;
        for (int k = 0; k < count; ++k)
            if (order[k] == p.filter)
                i = k;
        p.filter = order[(i + (io.KeyShift ? count - 1 : 1)) % count];
        p.dirty = true;
        p.focus_input = true;
    }
    bool enter =
        ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false); /* the query field owns Enter while active; see below */
    const auto submit = [&] {
        if (!enter)
            return;
        if (io.KeyAlt)
            toggle_pin(p.sel);
        else
            run_hit(p.sel, io.KeyShift, io.KeyCtrl);
    };
    const bool dock =
        wants_dock() && p.dock_frame == ImGui::GetFrameCount() && p.dock_context == ImGui::GetCurrentContext();
    ImGui::SetNextWindowPos(dock ? p.dock_pos : vp->Pos);
    ImGui::SetNextWindowSize(dock ? p.dock_size : vp->Size);
    ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    const bool visible =
        ImGui::Begin("##rut_command_palette", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoDocking |
                         ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    if (!visible)
    {
        ImGui::End();
        return;
    }
    auto *d = ImGui::GetWindowDrawList();
    if (!dock)
        d->AddRectFilled(vp->Pos, {vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y}, IM_COL32(0, 0, 0, 136));
    const float w = dock ? p.dock_size.x : std::min(620 * m.scale, std::max(1.f, vp->Size.x - 16 * m.scale)),
                input_h = 44 * m.scale, footer_h = 32 * m.scale;
    const float inset = std::min(90 * m.scale, vp->Size.y * .1f);
    p.list_cap_h = dock
                       ? std::max(1.f, p.dock_size.y - input_h - footer_h - 2)
                       : std::min(396 * m.scale, std::max(1.f, vp->Size.y - inset - input_h - footer_h - 10 * m.scale));
    const float list_h = dock ? p.list_cap_h : std::min(p.content_h, p.list_cap_h);
    const ImVec2 box = dock ? p.dock_pos : ImVec2(vp->Pos.x + (vp->Size.x - w) * .5f, vp->Pos.y + inset);
    const ImVec2 box_end(box.x + w, box.y + input_h + list_h + footer_h + 2);
    d->AddRectFilled(box, box_end, t.popup, 10 * m.scale);
    d->AddRect(box, box_end, IM_COL32(51, 54, 61, 255), 10 * m.scale);
    RSR_TUT_TARGET_RECT("shell.palette", box, box_end);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImRect(box, box_end).Contains(io.MousePos) &&
        ImGui::GetFrameCount() != p.open_frame && !tutorial::pointer_on_pane())
    {
        ImGui::End();
        close();
        return;
    }
    /* input row: magnifier, text field without frame, filter chip, Esc cap */
    draw_icon(d, Icon::Search, {box.x + 23 * m.scale, box.y + input_h * .5f}, 18 * m.scale, t.text);
    float right = box_end.x - 14 * m.scale;
    right = cap_at(d, right, box.y + input_h * .5f, "Esc") - m.space_s;
    if (p.filter >= 0 && p.query[0] != '>' && p.query[0] != '@')
    {
        push_font_small();
        const char *fname = kind_name(Kind(p.filter));
        const float cw = text_w(fname) + m.space_m;
        const float ch = m.chip_h;
        d->AddRectFilled({right - cw, box.y + (input_h - ch) * .5f}, {right, box.y + (input_h + ch) * .5f},
                         t.accent_soft, ch * .5f);
        text_at(d, {right - cw + m.space_s * .75f, box.y + input_h * .5f - ImGui::GetFontSize() * .5f}, t.text, fname);
        pop_font();
        right -= cw + m.space_s;
    }
    const float field_x = box.x + 42 * m.scale - ImGui::GetStyle().FramePadding.x;
    ImGui::SetCursorScreenPos({field_x, box.y + (input_h - ImGui::GetFrameHeight()) * .5f});
    ImGui::SetNextItemWidth(std::max(40.f, right - field_x));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    if (p.focus_input)
    {
        ImGui::SetKeyboardFocusHere();
        p.focus_input = false;
    }
    if (ImGui::InputTextWithHint("##palette_query", "Search commands, tools, settings", p.query, sizeof p.query,
                                 ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue))
        enter = true;
    if (RSR_TUT_TEXT("shell.palette.query", p.query, sizeof p.query))
        p.dirty = true;
    if (!ImGui::IsItemActive() && !ImGui::IsItemActivated())
        p.focus_input = true;
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    d->AddLine({box.x, box.y + input_h}, {box_end.x, box.y + input_h}, t.line);
    if (p.dirty || std::strcmp(p.query, p.last_query) != 0)
        search();
    /* results, manually clipped */
    ImGui::SetCursorScreenPos({box.x, box.y + input_h + 1});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    if (ImGui::BeginChild("##palette_results", {w, list_h}, 0, ImGuiWindowFlags_NoNav))
    {
        auto *rd = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float scroll = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
        const float rows_w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        ImGui::Dummy({1, p.content_h});
        if (p.scroll_to_sel && p.sel >= 0)
        {
            const auto &r = p.rows[std::size_t(p.sel)];
            float top = r.y;
            if (p.sel > 0 && p.rows[std::size_t(p.sel - 1)].hit < 0)
                top = p.rows[std::size_t(p.sel - 1)].y;
            if (top < scroll)
                ImGui::SetScrollY(top);
            else if (r.y + r.h > scroll + view)
                ImGui::SetScrollY(r.y + r.h - view);
            p.scroll_to_sel = false;
        }
        if (p.rows.empty())
        {
            ImGui::SetScrollY(0);
            push_font_small();
            text_at(rd, {origin.x + m.space_l, origin.y + m.space_m}, t.dim,
                    p.query[0] ? "Nothing matches. Try fewer letters." : "Nothing registered yet.");
            pop_font();
        }
        auto first =
            std::upper_bound(p.rows.begin(), p.rows.end(), scroll, [](float s, const Row &r) { return s < r.y + r.h; });
        // A clicked row may close the palette or change the registry; stop on stale rows instead of indexing them.
        for (auto it = first; it != p.rows.end() && it->y < scroll + view && p.open && !p.dirty; ++it)
            draw_row(rd, *it, int(it - p.rows.begin()), origin, rows_w);
        p.list_min = ImGui::GetWindowPos();
        p.list_max = {p.list_min.x + ImGui::GetWindowWidth(), p.list_min.y + view};
        if (p.asset_more && scroll + view >= p.content_h - 32 * m.scale)
            extend_assets(); /* the last row is coming into view */
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!p.open)
    {
        ImGui::End();
        return;
    }
    /* footer: key hints or a short notice */
    const float fy = box_end.y - footer_h;
    d->AddLine({box.x, fy}, {box_end.x, fy}, t.line);
    push_font_small();
    float x = box.x + 14 * m.scale;
    const float cy = fy + footer_h * .5f;
    if (io.KeyAlt || io.KeyShift)
    {
        text_at(d, {x, cy - ImGui::GetFontSize() * .5f}, t.dim,
                "Alt Enter to pin, Shift Enter to keep open, Tab to filter");
    }
    else if (ImGui::GetTime() < p.notice_until)
    {
        text_at(d, {x, cy - ImGui::GetFontSize() * .5f}, t.dim, p.notice);
    }
    else
    {
        struct Hint
        {
            const char *key;
            const char *verb;
        };
        const Hint hints[] = {{"Enter", "run"},
                              {"Ctrl Enter", "open in panel"},
                              {">", "commands only"},
                              {"@", p.entity_frame == ImGui::GetFrameCount() ? "entities" : "assets"}};
        for (const auto &h : hints)
        {
            push_font_mono();
            const float kw = text_w(h.key) + m.space_s;
            pop_font();
            cap_at(d, x + kw, cy, h.key);
            x += kw + m.space_xs;
            text_at(d, {x, cy - ImGui::GetFontSize() * .5f}, t.faint, h.verb);
            x += text_w(h.verb) + 16 * m.scale;
        }
    }
    pop_font();
    ImGui::End();
    submit();
}
} // namespace

const char *kind_name(Kind kind)
{
    switch (kind)
    {
    case Kind::Recent:
        return "Recent";
    case Kind::Tool:
        return "Tool";
    case Kind::Command:
        return "Command";
    case Kind::Panel:
        return "Panel";
    case Kind::Setting:
        return "Setting";
    case Kind::Module:
        return "Module";
    case Kind::Asset:
        return "Asset";
    default:
        return "";
    }
}
void add(Entry entry)
{
    ensure_builtins();
    add_item(std::move(entry), false);
}
void remove(std::string_view id)
{
    auto &p = P();
    auto f = p.index.find(std::string(id));
    if (f == p.index.end())
        return;
    p.items.erase(p.items.begin() + f->second);
    rebuild_index_map();
}
void remove_prefix(std::string_view prefix)
{
    auto &p = P();
    const auto before = p.items.size();
    p.items.erase(
        std::remove_if(p.items.begin(), p.items.end(), [&](const Item &it) { return it.e.id.rfind(prefix, 0) == 0; }),
        p.items.end());
    if (p.items.size() != before)
        rebuild_index_map();
}
bool run(std::string_view id)
{
    ensure_builtins();
    sync_actions();
    auto &p = P();
    auto f = p.index.find(std::string(id));
    if (f == p.index.end() || !item_enabled(p.items[std::size_t(f->second)]))
        return false;
    run_item(f->second, true);
    return true;
}
void set_context(std::string_view context)
{
    auto &p = P();
    if (p.context_live != context &&
        std::find(p.contexts_seen.begin(), p.contexts_seen.end(), context) == p.contexts_seen.end())
        p.contexts_seen.emplace_back(context);
    if (p.context_live != context)
    {
        p.context_live.assign(context.data(), context.size());
        p.dirty = true;
    }
    const int f = ImGui::GetFrameCount();
    if (p.context_frame < f - 2)
        p.dirty = true;
    p.context_frame = f;
}
void set_module_opener(void (*opener)(Module))
{
    P().module_opener = opener;
}
void set_assets(const AssetSource &source)
{
    auto &p = P();
    const bool changed = source.revision != p.assets.revision || source.count != p.assets.count;
    p.assets = source;
    if (changed && p.open)
        p.dirty = true;
}
void set_entities(const AssetSource &source, std::uint64_t revision, void (*inspect)(void *, std::size_t))
{
    auto &p = P();
    if (p.entities.revision != source.revision || p.entities.count != source.count || revision != p.entity_revision)
    {
        if (p.index_entities)
            p.asset_count = SIZE_MAX;
        if (p.searching_entities)
            p.dirty = true;
    }
    p.entities = source;
    p.entity_revision = revision;
    p.inspect = inspect;
    p.entity_frame = ImGui::GetFrameCount();
}
void open(std::string_view query)
{
    ensure_builtins();
    load_state();
    sync_actions();
    auto &p = P();
    for (auto &it : p.items)
    {
        it.shortcut = it.e.action.empty() ? std::string() : keys::label(it.e.action);
        std::replace(it.shortcut.begin(), it.shortcut.end(), '+', ' ');
    }
    const auto n = std::min(query.size(), sizeof p.query - 1);
    std::memcpy(p.query, query.data(), n);
    p.query[n] = 0;
    p.last_query[0] = 1;
    p.last_query[1] = 0;
    p.dock_requested = false;
    p.open = true;
    p.focus_input = true;
    p.filter = -1;
    p.dirty = true;
    p.open_frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    p.notice_until = 0;
}
void open_docked()
{
    open();
    P().dock_requested = true;
}
bool wants_dock()
{
    return P().open && P().dock_requested;
}
void dock_for_frame(ImVec2 pos, ImVec2 size)
{
    auto &p = P();
    p.dock_frame = ImGui::GetFrameCount();
    p.dock_context = ImGui::GetCurrentContext();
    p.dock_pos = pos;
    p.dock_size = size;
}
void close()
{
    auto &p = P();
    p.open = false;
}
bool is_open()
{
    return P().open;
}
const std::vector<std::string> &pins()
{
    load_state();
    return P().pin_list;
}
void set_state_file(std::string path)
{
    auto &p = P();
    p.state_file = std::move(path);
    p.state_file_set = true;
    p.state_loaded = false;
    p.recent.clear();
    p.pin_list.clear();
}
void frame()
{
    auto &p = P();
    const int f = ImGui::GetFrameCount();
    if (p.frame_done == f && p.frame_context == ImGui::GetCurrentContext())
        return;
    p.frame_done = f;
    p.frame_context = ImGui::GetCurrentContext();
    if (!p.open)
    {
        if (!keys::pressed("app.command_palette"))
            return;
        if (keys::chord_claimed("app.command_palette"))
            return; /* a module used the same key this frame (play or pause...) */
        if (ImGui::IsAnyMouseDown())
            return; /* viewport navigation: fly, orbit, pan, drag */
        open();
        p.open_frame = f;
    }
    draw();
}

/* ---------- headless self-test ---------- */
namespace
{
struct AllocCount
{
    static inline long long count = 0;
    static void *alloc(size_t n, void *)
    {
        ++count;
        return std::malloc(n);
    }
    static void release(void *q, void *) { std::free(q); }
};
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(std::string("command-palette self-test: ") + why);
}
struct FakeAssets
{
    std::vector<std::string> names, types;
    int opened = -1;
};
Module g_opened = Module::Count;
void fake_backdrop()
{
    const auto &t = tok();
    const auto &m = met();
    auto &io = ImGui::GetIO();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::Begin("fake app", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    auto *d = ImGui::GetWindowDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    d->AddRectFilled({0, 0}, {W, m.header_h}, t.panel);
    d->AddRectFilled({0, m.header_h}, {m.ribbon_w, H}, t.panel);
    d->AddRectFilled({W - 420 * m.scale, m.header_h}, {W, H}, t.panel);
    d->AddRectFilled({m.ribbon_w, H - 200 * m.scale}, {W - 420 * m.scale, H}, t.panel);
    for (int i = 0; i < 24; ++i)
    {
        const float y = m.header_h + float(i) * 30 * m.scale;
        d->AddRectFilled({m.ribbon_w + 1, y}, {W - 420 * m.scale, y + 30 * m.scale},
                         (i & 1) ? IM_COL32(58, 52, 44, 255) : IM_COL32(64, 58, 48, 255));
    }
    ImGui::SetCursorPos({m.space_m, m.space_s});
    ImGui::TextUnformatted("ReBuild");
    for (int i = 0; i < 6; ++i)
    {
        draw_icon(d, Icon(int(Icon::Target) + i), {m.ribbon_w * .5f, m.header_h + m.space_l + float(i) * 40 * m.scale},
                  18 * m.scale, t.dim);
    }
    ImGui::End();
}
}
void self_test(const char *png_path)
{
    ImGuiMemAllocFunc pa = nullptr;
    ImGuiMemFreeFunc pf = nullptr;
    void *pu = nullptr;
    ImGui::GetAllocatorFunctions(&pa, &pf, &pu);
    ImGui::SetAllocatorFunctions(AllocCount::alloc, AllocCount::release, nullptr);
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *c;
        ImGuiContext *p;
        ImGuiMemAllocFunc a;
        ImGuiMemFreeFunc f;
        void *u;
        ~Cleanup()
        {
            ImGui::DestroyContext(c);
            ImGui::SetCurrentContext(p);
            ImGui::SetAllocatorFunctions(a, f, u);
        }
    } cleanup{context, previous, pa, pf, pu};
    ImGui::SetCurrentContext(context);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {1920, 1080};
    io.DeltaTime = 1.f / 60;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    load_fonts();
    auto &style = ImGui::GetStyle();
    studio_palette(style.Colors);
    apply_style_metrics(style);
    set_state_file({});
    io.AddMousePosEvent(-10000, -10000);
    auto &p = P();
    p.open = false;
    /* registry: built-ins plus a ReBuild-like context and a fake asset index */
    set_module_opener([](Module m) { g_opened = m; });
    static bool grid = true;
    {
        Entry e;
        e.id = "rebuild.view.grid";
        e.label = "Show grid";
        e.group = "View";
        e.action = "rebuild.view.grid";
        e.context = "rebuild";
        e.kind = Kind::Setting;
        e.icon = Icon::Grid;
        e.keep_open = true;
        e.run = [] {
            grid = !grid;
        };
        e.value = [](char *t, int n) {
            std::snprintf(t, std::size_t(n), "%s", grid ? "On" : "Off");
        };
        add(std::move(e));
    }
    {
        Entry e;
        e.id = "test.terrain.smooth";
        e.label = "Terrain smooth tool";
        e.group = "Terrain";
        e.context = "rebuild";
        e.kind = Kind::Tool;
        e.icon = Icon::Wave;
        e.run = [] {
        };
        add(std::move(e));
    }
    {
        Entry e;
        e.id = "test.panel.surface";
        e.label = "Surface properties";
        e.group = "Properties";
        e.context = "rebuild";
        e.kind = Kind::Panel;
        e.icon = Icon::Layers;
        e.run = [] {
        };
        add(std::move(e));
    }
    {
        Entry e;
        e.id = "test.setting.shadow";
        e.label = "Shadow quality";
        e.group = "Lighting";
        e.context = "rebuild";
        e.kind = Kind::Setting;
        e.icon = Icon::Sun;
        e.keep_open = true;
        e.run = [] {
        };
        e.value = [](char *t, int n) {
            std::snprintf(t, std::size_t(n), "High");
        };
        add(std::move(e));
    }
    {
        Entry e;
        e.id = "test.cmd.stitch";
        e.label = "Stitch terrain tiles";
        e.group = "Terrain";
        e.context = "rebuild";
        e.kind = Kind::Command;
        e.icon = Icon::Grid;
        e.run = [] {
        };
        add(std::move(e));
    }
    static FakeAssets fa;
    fa.names.clear();
    fa.types.clear();
    for (int i = 0; i < 20000; ++i)
    {
        char b[96];
        std::snprintf(b, sizeof b, "%s/asset_%05d_%s",
                      i % 3 == 0   ? "models/weapons"
                      : i % 3 == 1 ? "materials/world"
                                   : "effects",
                      i, i % 7 == 0 ? "smoke" : "rock");
        fa.names.push_back(b);
        fa.types.push_back(i % 3 == 0 ? "mdl_" : i % 3 == 1 ? "matl" : "efct");
    }
    fa.names.push_back("texture/models/humans/smoke_grenade_albedo");
    fa.types.push_back("txtr");
    AssetSource src;
    src.revision = &fa;
    src.count = fa.names.size();
    src.user = &fa;
    src.name = [](void *u, std::size_t i) {
        return static_cast<FakeAssets *>(u)->names[i];
    };
    src.type = [](void *u, std::size_t i) {
        return static_cast<FakeAssets *>(u)->types[i];
    };
    src.open = [](void *u, std::size_t i) {
        static_cast<FakeAssets *>(u)->opened = int(i);
    };
    const char *ctx = "rebuild";
    auto step = [&](auto &&before) {
        kit_begin_frame();
        ImGui::NewFrame();
        set_assets(src);
        set_context(ctx);
        before();
        fake_backdrop();
        frame();
        ImGui::Render();
        test_honor_textures(ImGui::GetDrawData());
    };
    auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        step([] {});
        io.AddKeyEvent(k, false);
        step([] {});
    };
    for (int i = 0; i < 3; ++i)
        step([] {});
    need(!is_open(), "closed at start");
    need(keys::labels("app.command_palette") == "F3, Ctrl+F", "default keys F3 and Ctrl+F");
    /* Space never opens; Ctrl+F opens; Esc closes; F3 opens and closes */
    key(ImGuiKey_Space);
    need(!is_open(), "Space does not open the palette");
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    key(ImGuiKey_F);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    step([] {});
    need(is_open(), "Ctrl+F opens the palette");
    key(ImGuiKey_Escape);
    need(!is_open(), "Esc closes");
    key(ImGuiKey_F3);
    need(is_open(), "F3 opens the palette");
    key(ImGuiKey_F3);
    need(!is_open(), "F3 closes the palette");
    /* the palette yields to a module that used the key this frame, to typing and to viewport navigation */
    io.AddKeyEvent(ImGuiKey_F3, true);
    step([] { keys::claim_chord(ImGuiKey_F3); });
    io.AddKeyEvent(ImGuiKey_F3, false);
    step([] {});
    need(!is_open(), "palette yields to a claimed key");
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    step([] {});
    io.AddKeyEvent(ImGuiKey_F3, true);
    step([] {});
    io.AddKeyEvent(ImGuiKey_F3, false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    step([] {});
    need(!is_open(), "palette key ignored while flying");
    {
        static char text[32] = "";
        static bool focus = true;
        auto typing = [] {
            ImGui::Begin("typing");
            if (focus)
                ImGui::SetKeyboardFocusHere();
            focus = false;
            ImGui::InputText("##t", text, sizeof text);
            ImGui::End();
        };
        step(typing);
        step(typing);
        step(typing);
        need(io.WantTextInput, "test field has focus");
        io.AddKeyEvent(ImGuiKey_F3, true);
        step(typing);
        io.AddKeyEvent(ImGuiKey_F3, false);
        step(typing);
        need(!is_open(), "palette key ignored while typing");
        io.AddKeyEvent(ImGuiKey_Escape, true);
        step([] {});
        io.AddKeyEvent(ImGuiKey_Escape, false);
        step([] {});
    }
    /* search: registry actions, fuzzy, groups, timing per keystroke */
    open("");
    step([] {});
    need(!p.rows.empty() && p.hits.size() >= 30, "empty query lists the registry");
    const int registered = int(p.items.size());
    auto query = [&](const char *q) {
        close();
        step([] {});
        open(q);
        step([] {});
        step([] {});
    };
    const char *probes[] = {"sm",        "grid", "shgr",   "save map", "undo",      "port",
                            "frame sel", "wire", "@smoke", "> delete", "shortcuts", "vsync"};
    double worst = 0, total = 0;
    int samples = 0;
    double all_worst = 0;
    for (const char *q : probes)
    {
        query(q);
        all_worst = std::max(all_worst, p.last_search_ms);
        if (q[0] != '@')
        {
            worst = std::max(worst, p.items_ms);
            total += p.items_ms;
            ++samples;
        }
    }
    query(">");
    need(!p.hits.empty() &&
             std::all_of(p.hits.begin(), p.hits.end(), [](const Hit &h) { return h.kind == Kind::Command; }),
         "commands only");
    query("shgr");
    need(std::any_of(p.hits.begin(), p.hits.end(), [](const Hit &h) { return h.marks.size() == 4; }),
         "highlight fuzzy initials");
    query("sm");
    {
        bool smooth = false;
        for (auto &h : p.hits)
            if (h.item >= 0 && p.items[std::size_t(h.item)].e.id == "test.terrain.smooth")
                smooth = true;
        need(smooth, "prefix match finds Terrain smooth tool");
    }
    query("shgr");
    {
        bool g = false;
        for (auto &h : p.hits)
            if (h.item >= 0 && p.items[std::size_t(h.item)].e.id == "rebuild.view.grid")
                g = true;
        need(g, "fuzzy shgr finds show grid");
    }
    query("sm");
    {
        bool noise = false;
        for (auto &h : p.hits)
            if (h.item >= 0 && p.items[std::size_t(h.item)].e.label == "Play or pause animation")
                noise = true;
        need(!noise, "stray letters do not match");
        need(!p.hits.empty() && p.hits.front().kind == Kind::Tool, "tools of the current mode first");
    }
    query("rebuild");
    {
        bool mod = false;
        for (auto &h : p.hits)
            if (h.kind == Kind::Module)
                mod = true;
        need(mod, "modules listed");
    }
    query("@smoke");
    need(!p.hits.empty() && p.hits.front().kind == Kind::Asset && int(p.hits.size()) <= p.asset_page && p.asset_more,
         "asset quick-open fills the view, then pages");
    const double asset_ms = p.last_search_ms;
    close();
    step([] {});
    open("@");
    step([&] { set_entities(src, 1, src.open); });
    need(p.searching_entities && p.hits.size() >= std::size_t(p.asset_page) && p.asset_names.size() == p.asset_scan &&
             p.asset_scan < src.count,
         "bare @ indexes only the visible pages");
    {
        const auto before = p.hits.size();
        const auto selected = p.sel;
        io.AddMousePosEvent((p.list_min.x + p.list_max.x) * .5f, (p.list_min.y + p.list_max.y) * .5f);
        for (int i = 0; i < 6; ++i)
        {
            io.AddMouseWheelEvent(0, -10);
            step([&] { set_entities(src, 1, src.open); });
        }
        need(p.hits.size() > before && p.asset_names.size() == p.asset_scan && p.asset_scan < src.count &&
                 p.sel == selected,
             "scrolling pages in more entities, selection kept");
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        step([&] { set_entities(src, 1, src.open); });
    }
    run_hit(p.sel, false, true);
    need(!is_open() && fa.opened == 0, "Ctrl Enter inspects the selected entity");
    fa.opened = -1;
    /* run: a setting toggles in place and keeps the palette open; a module closes it */
    query("show grid");
    need(p.sel >= 0 && p.hits[std::size_t(p.rows[std::size_t(p.sel)].hit)].item >= 0 &&
             p.items[std::size_t(p.hits[std::size_t(p.rows[std::size_t(p.sel)].hit)].item)].e.id ==
                 "rebuild.view.grid",
         "grid selected first");
    key(ImGuiKey_Enter);
    need(!grid && is_open(), "setting toggles in place");
    key(ImGuiKey_Enter);
    need(grid, "setting toggles back");
    query("reengineer");
    key(ImGuiKey_Enter);
    need(!is_open() && g_opened == Module::ReEngineer, "module opens through the shell opener");
    need(!p.recent.empty() && p.recent.front() == "module.ReEngineer", "recent remembers the last run");
    /* an action without a run callback triggers the keybinding action on the next frame */
    open("frame whole");
    step([] {});
    key(ImGuiKey_Enter);
    {
        bool fired = false;
        step([&] { fired = keys::pressed("rebuild.view.frame_all"); });
        need(fired, "palette run triggers the registry action");
    }
    /* context: ReBuild entries hidden when ReBuild is not drawn */
    /* ReBuild browses its tools first; in ReSearch they are not listed and only found by search, ranked lower */
    close();
    step([] {});
    open("");
    for (int i = 0; i < 3; ++i)
        step([] {});
    {
        Kind first = Kind::Count;
        for (auto &h : p.hits)
            if (h.kind != Kind::Recent)
            {
                first = h.kind;
                break;
            }
        need(first == Kind::Tool, "ReBuild lists its tools first");
    }
    ctx = "research";
    close();
    step([] {});
    open("");
    for (int i = 0; i < 3; ++i)
        step([] {});
    {
        bool leaked = false;
        for (auto &h : p.hits)
            if (h.item >= 0 && p.items[std::size_t(h.item)].e.context == "rebuild")
                leaked = true;
        need(!leaked, "ReBuild entries not browsed in ReSearch");
    }
    close();
    step([] {});
    open("move tool");
    for (int i = 0; i < 3; ++i)
        step([] {});
    {
        int at = -1, rank = 0;
        for (auto &h : p.hits)
        {
            if (h.item >= 0 && p.items[std::size_t(h.item)].e.id == "rebuild.tool.move")
                at = rank;
            ++rank;
        }
        need(at >= 0, "ReBuild tool still found by search in ReSearch");
    }
    close();
    step([] {});
    ctx = "rebuild";
    /* pin with Alt+Enter */
    open("vsync");
    step([] {});
    io.AddKeyEvent(ImGuiMod_Alt, true);
    io.AddKeyEvent(ImGuiKey_LeftAlt, true);
    key(ImGuiKey_Enter);
    io.AddKeyEvent(ImGuiKey_LeftAlt, false);
    io.AddKeyEvent(ImGuiMod_Alt, false);
    step([] {});
    need(!pins().empty() && pins().back() == "settings.preview.vsync", "Alt+Enter pins");
    close();
    step([] {});
    /* steady state: palette open, idle, no ImGui allocations; then the mockup query for the PNG */
    open("sm");
    for (int i = 0; i < 6; ++i)
        step([] {});
    AllocCount::count = 0;
    for (int i = 0; i < 4; ++i)
        step([] {});
    const long long steady = AllocCount::count;
    need(steady == 0, "palette allocates in steady state");
    int listed = 0;
    for (auto &h : p.hits)
        if (h.item >= 0)
            ++listed;
    if (png_path && *png_path)
    {
        io.AddMousePosEvent(-10000, -10000);
        step([] {});
        need(test_write_png(ImGui::GetDrawData(), int(io.DisplaySize.x), int(io.DisplaySize.y), png_path),
             "cannot write PNG");
        std::string second(png_path);
        const auto dot = second.rfind('.');
        second.insert(dot == std::string::npos ? second.size() : dot, "_empty");
        close();
        step([] {});
        open("");
        for (int i = 0; i < 3; ++i)
            step([] {});
        need(test_write_png(ImGui::GetDrawData(), int(io.DisplaySize.x), int(io.DisplaySize.y), second.c_str()),
             "cannot write PNG");
        std::string third(png_path);
        third.insert(dot == std::string::npos ? third.size() : dot, "_retriever");
        ctx = "research";
        close();
        step([] {});
        open("");
        for (int i = 0; i < 3; ++i)
            step([] {});
        need(test_write_png(ImGui::GetDrawData(), int(io.DisplaySize.x), int(io.DisplaySize.y), third.c_str()),
             "cannot write PNG");
        ctx = "rebuild";
    }
    std::cout << "{\"passed\":true,\"suite\":\"command-palette\",\"entries\":" << registered
              << ",\"hits_sm\":" << listed << ",\"search_ms_avg\":" << (samples ? total / samples : 0)
              << ",\"search_ms_worst\":" << worst << ",\"search_ms_worst_with_20k_assets\":" << all_worst
              << ",\"asset_search_ms_20k\":" << asset_ms << ",\"steady_allocs\":" << steady << "}\n";
    close();
    set_module_opener(nullptr);
    remove_prefix("test.");
    remove("rebuild.view.grid");
    p.assets = {};
    p.asset_revision = nullptr;
    p.asset_count = SIZE_MAX;
    p.asset_names.clear();
    p.asset_fold.clear();
    p.asset_types.clear();
    p.action_count = 0;
    /* re-sync the generic action entry for rebuild.view.grid next time */
}
}
