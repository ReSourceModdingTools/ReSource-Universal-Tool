// The part of the GUI driver that lives in the driven shell. A thread takes 1 step at a time from the ui-drive process,
// finds the widget on the frame that was really drawn and works it with window messages: the same window procedure, the
// same ImGui back end and the same modules as for a person.
#include "engine/ui_drive_internal.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_thumbnails.hpp"
#include "foundation/crash_trace.hpp"
#include "foundation/stack_sample.hpp"
#include "foundation/ui_tutorial.hpp"
#include "foundation/universal.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <windowsx.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>

namespace rsr::ui_drive
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// ============================================================================================ what was drawn
struct Item
{
    ImGuiID id = 0; // 0: a marked region without an ImGui item
    ImRect rect, clip;
    ImGuiID window = 0, root = 0;
    std::string label, hint, text, value;
    std::vector<std::string> ids; // tutorial targets
    ImGuiItemStatusFlags status = 0;
    bool disabled = false, has_value = false, is_window = false, is_text_box = false, is_scrollbar = false;
    std::optional<bool> on;
};
struct Text
{
    ImRect rect;
    ImGuiID window = 0, root = 0;
    std::string text;
    int item = -1;
    ImVec2 first;           // middle of its first letter
    bool goes_on = false;   // the same line goes on after a normal space, but over another widget
    bool cut_x = false, cut_y = false; // letters that the clip rectangle takes away, whole or in part
};
struct Pane
{
    ImGuiID id = 0, root = 0, parent = 0;
    std::string name;
    ImRect rect, inner;
    ImVec2 scroll, scroll_max;
    bool popup = false, child = false, takes_mouse = true;
    bool waits = false; // an open menu or box takes the mouse first
    bool pans = false;  // it scrolls sideways, so what lies past its edge can be reached
    ImRect splitter;    // of a docked window: the strip that sets its width
    int widens = 0;     // the way to drag that strip for more width, 0 without one
};
struct Screen
{
    int frame = 0;
    ImVec2 size;
    std::vector<Item> items;
    std::vector<Text> texts;
    std::vector<Pane> panes; // back to front
    std::map<std::string, bool> states;
    ImGuiID hovered = 0, hovered_pane = 0, active = 0;
    bool hovered_disabled = false, takes_text = false;
    std::string typed; // of the field that has the caret
    int popups = 0, module = -1;

    const Pane *pane(ImGuiID id) const
    {
        for (const auto &p : panes)
            if (p.id == id)
                return &p;
        return nullptr;
    }
    const Pane *top_at(ImVec2 at) const
    {
        for (auto p = panes.rbegin(); p != panes.rend(); ++p)
            if (p->takes_mouse && p->rect.Contains(at))
                return &*p;
        return nullptr;
    }
    std::string pane_name(ImGuiID id) const
    {
        const auto *p = pane(id);
        if (!p)
            return "nothing";
        const auto *r = pane(p->root);
        const std::string name = (r ? r : p)->name;
        return name.substr(0, name.find("##") ? name.find("##") : std::string::npos);
    }
};
std::vector<Item> recording; // of the frame being built
std::unordered_map<ImGuiID, int> recorded;
std::map<std::string, bool> states;
std::map<std::string, int, std::less<>> marked;
int last_item = -1;

ImGuiID root_of(const ImGuiWindow *w)
{
    return w && w->RootWindowDockTree ? w->RootWindowDockTree->ID : w ? w->ID : 0;
}
Item &region(const char *id, const ImRect &rect)
{
    const ImGuiWindow *w = GImGui->CurrentWindow;
    if (const auto it = marked.find(std::string_view(id)); it != marked.end() && !recording[it->second].id)
        return recording[it->second];
    Item item;
    item.rect = rect;
    item.clip = w->ClipRect;
    item.window = w->ID;
    item.root = root_of(w);
    item.disabled = (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    item.ids.emplace_back(id);
    recording.push_back(std::move(item));
    marked[id] = int(recording.size()) - 1;
    return recording.back();
}
void on_item(const char *id)
{
    const auto &last = GImGui->LastItemData;
    const auto it = last.ID ? recorded.find(last.ID) : recorded.end();
    if (it == recorded.end())
    {
        region(id, last.Rect);
        return;
    }
    auto &ids = recording[it->second].ids;
    if (std::find(ids.begin(), ids.end(), id) == ids.end())
        ids.emplace_back(id);
    marked[id] = it->second;
}
void on_rect(const char *id, const ImVec2 &min, const ImVec2 &max)
{
    region(id, ImRect(min, max));
}
void on_value(const char *id, ui::tutorial::IdKind kind, const void *value)
{
    if (!marked.contains(id))
        on_item(id);
    auto &item = recording[marked[id]];
    item.has_value = true;
    using enum ui::tutorial::IdKind;
    switch (kind)
    {
    case Bool:
        item.on = *static_cast<const bool *>(value);
        item.value = *item.on ? "on" : "off";
        break;
    case Int:
        item.value = std::to_string(*static_cast<const int *>(value));
        break;
    case Float: {
        char number[64];
        std::snprintf(number, sizeof number, "%g", double(*static_cast<const float *>(value)));
        item.value = number;
        break;
    }
    default:
        item.value = static_cast<const char *>(value);
        break;
    }
}
void on_state(const char *id, bool value)
{
    states[id] = value;
}
const ui::tutorial::Observer observer{on_item, on_rect, on_value, on_state};

// ---- the text a person reads: the letters of the drawn frame, put together again to lines
struct Letters
{
    struct Known
    {
        ImRect uv;
        const ImFontGlyph *glyph;
        float size, space;
    };
    static constexpr int kCell = 16;
    std::unordered_map<unsigned, std::vector<Known>> cells;
    int width = 1, height = 1;

    explicit Letters(ImFontAtlas &atlas)
    {
        if (atlas.TexData)
        {
            width = std::max(1, atlas.TexData->Width);
            height = std::max(1, atlas.TexData->Height);
        }
        if (!atlas.Builder)
            return;
        for (int b = 0; b < atlas.Builder->BakedPool.Size; ++b)
        {
            const ImFontBaked &font = atlas.Builder->BakedPool[b];
            if (font.WantDestroy)
                continue;
            float space = font.Size * .27f;
            for (const auto &g : font.Glyphs)
                if (g.Codepoint == ' ' && g.AdvanceX > 0)
                    space = g.AdvanceX;
            for (const auto &g : font.Glyphs)
            {
                if (!g.Visible || g.U1 <= g.U0)
                    continue;
                const Known k{{g.U0, g.V0, g.U1, g.V1}, &g, font.Size, space};
                for (int y = int(g.V0 * height) / kCell; y <= int(g.V1 * height) / kCell; ++y)
                    for (int x = int(g.U0 * width) / kCell; x <= int(g.U1 * width) / kCell; ++x)
                        cells[unsigned(y) << 16 | unsigned(x)].push_back(k);
            }
        }
    }
    const Known *find(ImVec2 uv) const
    {
        const auto it = cells.find(unsigned(int(uv.y * height) / kCell) << 16 | unsigned(int(uv.x * width) / kCell));
        if (it != cells.end())
            for (const auto &k : it->second)
                if (k.uv.Contains(uv))
                    return &k;
        return nullptr;
    }
};
void append(std::string &out, unsigned c)
{
    char bytes[5];
    out.append(bytes, std::size_t(ImTextCharToUtf8(bytes, c)));
}
std::string trimmed(std::string_view s)
{
    std::string out;
    bool gap = false;
    for (const char c : s)
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            gap = !out.empty();
        else
        {
            if (gap)
                out += ' ';
            gap = false;
            out += c;
        }
    return out;
}
// The smallest widget that shows this point of its window; -1: none. A line in a text box is a text of its own.
int widget_at(const Screen &screen, ImGuiID root, ImVec2 at)
{
    int found = -1;
    float best = FLT_MAX;
    for (std::size_t i = 0; i < screen.items.size(); ++i)
    {
        const auto &item = screen.items[i];
        if (item.is_window || item.is_text_box || !item.id || item.root != root || !item.rect.Contains(at) || !item.clip.Contains(at))
            continue;
        if (const float area = item.rect.GetArea(); area < best)
            best = area, found = int(i);
    }
    return found;
}
void read_texts(Screen &screen)
{
    ImGuiContext &g = *GImGui;
    ImDrawData *data = ImGui::GetDrawData();
    if (!data)
        return;
    const Letters letters(*g.IO.Fonts);
    // By list and not by _OwnerName: that points to freed memory once a window with "###" in its name was renamed.
    std::unordered_map<const ImDrawList *, const ImGuiWindow *> owners;
    for (const auto *w : g.Windows)
        owners[w->DrawList] = w;
    for (const ImDrawList *list : data->CmdLists)
    {
        const auto owner = owners.find(list);
        const ImGuiWindow *window = owner == owners.end() ? nullptr : owner->second;
        Text run;
        float pen = 0, line = 0, em = 0;
        ImVec2 last;
        const auto finish = [&] {
            run.text = trimmed(run.text);
            const ImVec2 at = run.rect.GetCenter();
            if (!run.text.empty())
            {
                const Pane *top = screen.top_at(at);
                // Drawn under another window: nobody reads it.
                if (!window || !top || top->root == run.root)
                    screen.texts.push_back(run);
            }
            run = {};
            run.window = window ? window->ID : 0;
            run.root = root_of(window);
        };
        finish();
        for (const ImDrawCmd &cmd : list->CmdBuffer)
        {
            if (cmd.UserCallback || cmd.TexRef._TexData != g.IO.Fonts->TexRef._TexData)
                continue;
            const ImRect clip(cmd.ClipRect);
            for (unsigned i = 0; i + 5 < cmd.ElemCount;)
            {
                const auto *index = list->IdxBuffer.Data + cmd.IdxOffset + i;
                const auto *v = list->VtxBuffer.Data + cmd.VtxOffset;
                const ImDrawVert &a = v[index[0]], &c = v[index[2]];
                // A letter is 2 triangles over 4 corners: 0 1 2, 0 2 3.
                const bool quad = index[3] == index[0] && index[4] == index[2] && index[1] == index[0] + 1 &&
                                  index[5] == index[0] + 3;
                const Letters::Known *known =
                    quad && c.uv.x > a.uv.x && c.uv.y > a.uv.y && c.pos.x > a.pos.x && c.pos.y > a.pos.y
                        ? letters.find((a.uv + c.uv) * .5f)
                        : nullptr;
                i += quad ? 6 : 3;
                if (!known || !(a.col & IM_COL32_A_MASK))
                    continue;
                const auto &glyph = *known->glyph;
                const float scale = (c.pos.x - a.pos.x) / std::max(1e-6f, c.uv.x - a.uv.x) * (glyph.U1 - glyph.U0) /
                                    std::max(1e-3f, glyph.X1 - glyph.X0);
                // The clipped side of a letter is moved together with its texture position; undo it.
                const float per_v = (c.pos.y - a.pos.y) / std::max(1e-6f, c.uv.y - a.uv.y);
                const float top = a.pos.y - (a.uv.y - glyph.V0) * per_v - glyph.Y0 * scale;
                const float per_u = (c.pos.x - a.pos.x) / std::max(1e-6f, c.uv.x - a.uv.x);
                const float left = a.pos.x - (a.uv.x - glyph.U0) * per_u - glyph.X0 * scale;
                const float size = known->size * scale, gap = left - pen;
                if (!clip.Contains((a.pos + c.pos) * .5f))
                {
                    // The next letter of this line is past the edge.
                    if (!run.text.empty() && std::abs(top - line) <= size * .2f && gap > -size * .35f &&
                        gap <= known->space * scale * 1.2f && (a.pos.x + c.pos.x) * .5f >= clip.Max.x)
                        run.cut_x = true;
                    continue;
                }
                if (!run.text.empty() && (std::abs(top - line) > size * .2f || std::abs(size - em) > size * .1f ||
                                          gap < -size * .35f || gap > size * 1.2f))
                    finish();
                const bool word = !run.text.empty() && gap > known->space * scale * .6f;
                const ImVec2 middle = (a.pos + c.pos) * .5f;
                // The names of 2 widgets side by side, such as those of a menu bar, are 2 texts.
                if (word && widget_at(screen, run.root, middle) != widget_at(screen, run.root, last))
                {
                    run.goes_on = std::abs(gap - known->space * scale) <= 1.f;
                    finish();
                }
                last = middle;
                if (run.text.empty())
                {
                    run.rect = ImRect(a.pos, c.pos);
                    run.first = middle;
                    line = top;
                    em = size;
                }
                else if (word)
                    run.text += ' ';
                append(run.text, glyph.Codepoint);
                // The graphics card cuts at the clip rectangle; Dear ImGui cuts the letter itself.
                const auto hidden = [](float from, float to, float low, float high) {
                    return std::max(low - from, 0.f) + std::max(to - high, 0.f);
                };
                const float wide = (c.pos.x - a.pos.x) / std::max(c.uv.x - a.uv.x, 1e-6f),
                            tall = (c.pos.y - a.pos.y) / std::max(c.uv.y - a.uv.y, 1e-6f);
                if (glyph.Codepoint == 0x2026)
                    run.cut_x = false; // shortened on purpose: only the ellipsis itself has to be whole
                run.cut_x |= hidden(a.pos.x, c.pos.x, clip.Min.x, clip.Max.x) +
                                 hidden(glyph.U0, glyph.U1, a.uv.x, c.uv.x) * wide > 1.5f;
                run.cut_y |= hidden(a.pos.y, c.pos.y, clip.Min.y, clip.Max.y) +
                                 hidden(glyph.V0, glyph.V1, a.uv.y, c.uv.y) * tall > 1.5f;
                run.rect.Add(ImRect(a.pos, c.pos));
                pen = left + glyph.AdvanceX * scale;
            }
        }
        finish();
    }
}
Screen look_now()
{
    ImGuiContext &g = *GImGui;
    Screen s;
    s.frame = g.FrameCount;
    s.size = g.IO.DisplaySize;
    s.items = recording;
    s.states = states;
    s.hovered = g.HoveredId;
    s.hovered_disabled = g.HoveredIdIsDisabled;
    s.hovered_pane = g.HoveredWindow ? g.HoveredWindow->ID : 0;
    s.active = g.ActiveId;
    s.takes_text = g.IO.WantTextInput;
    if (auto *state = ImGui::GetInputTextState(g.ActiveId))
        s.typed.assign(state->TextA.Data ? state->TextA.Data : "", std::size_t(state->TextLen));
    s.popups = g.OpenPopupStack.Size;
    s.module = universal_current_module();
    std::set<ImGuiID> windows, scrollbars;
    for (auto *w : g.Windows)
    {
        windows.insert(w->ID);
        windows.insert(w->ChildId);
        if (!w->Active || w->Hidden)
            continue;
        for (const auto axis : {ImGuiAxis_X, ImGuiAxis_Y})
            scrollbars.insert(ImGui::GetWindowScrollbarID(w, axis));
        Pane p;
        p.id = w->ID;
        p.root = root_of(w);
        p.parent = (w->Flags & ImGuiWindowFlags_ChildWindow) && w->ParentWindow ? w->ParentWindow->ID : 0;
        p.name = w->Name;
        p.rect = w->OuterRectClipped;
        p.inner = w->InnerClipRect;
        p.scroll = w->Scroll;
        p.scroll_max = w->ScrollMax;
        p.popup = w->Flags & ImGuiWindowFlags_Popup;
        p.child = w->Flags & ImGuiWindowFlags_ChildWindow;
        p.takes_mouse = !(w->Flags & ImGuiWindowFlags_NoMouseInputs);
        p.waits = !ImGui::IsWindowContentHoverable(w);
        p.pans = w->Flags & (ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar);
        const auto *node = w->DockNode;
        while (node && node->ParentNode && node->ParentNode->SplitAxis != ImGuiAxis_X)
            node = node->ParentNode;
        if (const auto *split = node ? node->ParentNode : nullptr)
        {
            const auto *left = split->ChildNodes[0], *right = split->ChildNodes[1];
            p.splitter = {left->Pos.x + left->Size.x, node->Pos.y, right->Pos.x, node->Pos.y + node->Size.y};
            p.widens = node == left ? 1 : -1;
        }
        s.panes.push_back(std::move(p));
    }
    for (auto &i : s.items)
    {
        // A field of several lines shares its id with the window that scrolls its text.
        const bool own_window = i.id && windows.contains(i.id);
        i.is_text_box = own_window && (i.status & ImGuiItemStatusFlags_Inputable);
        i.is_window = own_window && !i.is_text_box;
        i.is_scrollbar = i.id && scrollbars.contains(i.id);
    }
    read_texts(s);
    // A text belongs to the smallest widget around it.
    for (auto &t : s.texts)
    {
        t.item = widget_at(s, t.root, t.rect.GetCenter());
        if (t.item >= 0)
        {
            auto &text = s.items[std::size_t(t.item)].text;
            text += (text.empty() ? "" : " ") + t.text;
        }
    }
    return s;
}
std::string kind_of(const Item &i)
{
    if (i.is_window)
        return "window";
    if (i.is_scrollbar)
        return "scrollbar";
    if (i.on || (i.status & ImGuiItemStatusFlags_Checkable))
        return "tick";
    if (i.status & ImGuiItemStatusFlags_Inputable)
        return "field";
    if (i.status & ImGuiItemStatusFlags_Openable)
        return "list";
    for (const auto &id : i.ids)
        if (id.starts_with("kit."))
            return id.substr(4, id.find('.', 4) - 4);
    return i.id ? "widget" : "region";
}
std::optional<bool> state_of(const Item &i)
{
    if (i.on)
        return i.on;
    if (i.status & ImGuiItemStatusFlags_Checkable)
        return (i.status & ImGuiItemStatusFlags_Checked) != 0;
    return {};
}
std::string bare(const std::string &label)
{
    return trimmed(std::string_view(label).substr(0, label.find("##")));
}
std::string name_of(const Item &i)
{
    if (auto b = bare(i.label); !b.empty())
        return b;
    if (!i.text.empty())
        return i.text;
    if (!i.hint.empty())
        return i.hint;
    return !i.ids.empty() ? i.ids.front() : i.label;
}
ImRect visible_part(const Item &i, const Screen &s)
{
    ImRect r = i.rect;
    r.ClipWith(i.clip);
    r.ClipWith({{0, 0}, s.size});
    return r;
}
bool drawn(const Item &i, const Screen &s)
{
    const ImRect r = visible_part(i, s);
    return r.Max.x > r.Min.x && r.Max.y > r.Min.y;
}

// ============================================================================================ the shell's side
std::atomic<bool> running{false};
HWND shell = nullptr;
IDropTarget *drop_target = nullptr;
std::function<void(const fs::path &)> take_picture;
struct Call
{
    std::function<void()> work;
    std::exception_ptr error;
    bool done = false, dropped = false;
};
std::mutex lock;
std::condition_variable moved;
std::vector<std::shared_ptr<Call>> calls;
unsigned long long frames_drawn = 0;
std::string clipboard; // of this program; the user's is never touched
Clock::time_point deadline;

double left()
{
    return std::chrono::duration<double>(deadline - Clock::now()).count();
}
[[noreturn]] void blocked()
{
    seam::Pending p;
    if (seam::pending(&p))
        throw Fail("a dialog is open and waits for an answer: " + p.text);
    throw Fail("the window did not answer: RUT's interface thread was busy for the whole time of the step");
}
bool dialog_blocks()
{
    seam::Pending p;
    return seam::pending(&p) && p.ui_thread;
}
// Runs f between 2 frames, on the thread of the window. When a dialog or a busy window ends the wait, f may still run
// later: it must own everything it uses.
void on_ui(std::function<void()> f)
{
    const auto call = std::make_shared<Call>();
    call->work = std::move(f);
    std::unique_lock hold(lock);
    calls.push_back(call);
    PostMessageW(shell, WM_NULL, 0, 0);
    // A step whose time is over still gets the answer of a window that works.
    const auto end = std::max(deadline, Clock::now() + 5s);
    while (!call->done)
    {
        if (Clock::now() > end || dialog_blocks())
        {
            // A call that opened the dialog itself is still running and ends with it.
            call->dropped = true;
            hold.unlock();
            blocked();
        }
        moved.wait_for(hold, 10ms);
    }
    if (call->error)
        std::rethrow_exception(call->error);
}
// Waits until n frames are drawn. False: the window opened a dialog and draws no more.
bool frames(int n)
{
    std::unique_lock hold(lock);
    const auto until = frames_drawn + n;
    const auto end = std::max(deadline, Clock::now() + 5s);
    while (frames_drawn < until)
    {
        if (dialog_blocks())
            return false;
        if (Clock::now() > end)
        {
            hold.unlock();
            blocked();
        }
        moved.wait_for(hold, 10ms);
    }
    return true;
}
Screen look()
{
    const auto s = std::make_shared<Screen>();
    on_ui([s] { *s = look_now(); });
    return std::move(*s);
}

// ============================================================================================ pointer and keyboard
Clock::time_point last_press{};
int buttons = 0; // MK_* held
HWND under(POINT screen)
{
    if (HWND held = GetCapture())
        return held;
    HWND at = shell;
    for (;;)
    {
        POINT p = screen;
        ScreenToClient(at, &p);
        HWND next = ChildWindowFromPointEx(at, p, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!next || next == at)
            return at;
        at = next;
    }
}
bool own(HWND w)
{
    DWORD process = 0;
    GetWindowThreadProcessId(w, &process);
    return process == GetCurrentProcessId();
}
void send(HWND to, UINT message, WPARAM w, LPARAM l)
{
    MSG m{to, message, w, l, GetTickCount(), seam::pointer()};
    TranslateMessage(&m);
    DispatchMessageW(&m);
}
// UI thread. message 0 moves only.
void pointer_message(ImVec2 at, UINT message = 0, WPARAM extra = 0)
{
    POINT screen{LONG(std::floor(at.x)), LONG(std::floor(at.y))};
    ClientToScreen(shell, &screen);
    seam::pointer(screen);
    const HWND to = under(screen);
    if (!own(to))
        throw Fail("another program's window lies there (the embedded ReBuild editor): use \"in\": \"editor\"");
    POINT p = screen;
    ScreenToClient(to, &p);
    const WPARAM held = WPARAM(buttons | (seam::key(VK_CONTROL) ? MK_CONTROL : 0) | (seam::key(VK_SHIFT) ? MK_SHIFT : 0));
    if (!message)
        send(to, WM_MOUSEMOVE, held, MAKELPARAM(p.x, p.y));
    else if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
        send(to, message, held | extra, MAKELPARAM(screen.x, screen.y));
    else
        send(to, message, held, MAKELPARAM(p.x, p.y));
}
void move_to(ImVec2 at)
{
    on_ui([at] { pointer_message(at); });
}
struct Button
{
    UINT down, up, twice;
    int held;
};
Button button_named(const std::string &name)
{
    if (name.empty() || name == "left")
        return {WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, MK_LBUTTON};
    if (name == "right")
        return {WM_RBUTTONDOWN, WM_RBUTTONUP, WM_RBUTTONDBLCLK, MK_RBUTTON};
    if (name == "middle")
        return {WM_MBUTTONDOWN, WM_MBUTTONUP, WM_MBUTTONDBLCLK, MK_MBUTTON};
    throw Fail("no mouse button is called '" + name + "': left, right or middle");
}
void press(ImVec2 at, const Button &b, bool second = false)
{
    // 2 single clicks of 2 steps are not a double click.
    if (!second)
        std::this_thread::sleep_until(last_press + std::chrono::milliseconds(GetDoubleClickTime() + 50));
    last_press = Clock::now();
    on_ui([=] {
        buttons |= b.held;
        const HWND to = [&] {
            POINT p{LONG(at.x), LONG(at.y)};
            ClientToScreen(shell, &p);
            return under(p);
        }();
        const bool twice = second && (GetClassLongPtrW(to, GCL_STYLE) & CS_DBLCLKS);
        pointer_message(at, twice ? b.twice : b.down);
    });
}
void release(ImVec2 at, const Button &b)
{
    on_ui([=] {
        buttons &= ~b.held;
        pointer_message(at, b.up);
    });
}
void click_at(ImVec2 at, const Button &b, int times)
{
    for (int i = 0; i < times; ++i)
    {
        press(at, b, i > 0);
        if (!frames(1))
            return;
        release(at, b);
        if (!frames(1))
            return;
    }
    frames(2);
}
HWND key_target()
{
    const HWND focus = GetFocus();
    return focus && own(focus) && (focus == shell || IsChild(shell, focus)) ? focus : shell;
}
void key_message(int vk, bool down)
{
    seam::key(vk, down);
    seam::apply_keyboard();
    const bool alt = seam::key(VK_MENU) || vk == VK_MENU;
    const UINT scan = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC_EX);
    LPARAM l = 1 | LPARAM(scan & 0xff) << 16;
    static constexpr int extended[]{VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_HOME, VK_END,
                                    VK_PRIOR, VK_NEXT, VK_INSERT, VK_DELETE, VK_LWIN, VK_APPS};
    if ((scan & 0xff00) || std::find(std::begin(extended), std::end(extended), vk) != std::end(extended))
        l |= 1 << 24;
    if (alt)
        l |= 1 << 29;
    if (!down)
        l |= LPARAM(3) << 30;
    send(key_target(), alt ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP), WPARAM(vk), l);
}
int key_named(const std::string &name)
{
    static const std::map<std::string, int> names{
        {"enter", VK_RETURN}, {"return", VK_RETURN}, {"escape", VK_ESCAPE}, {"esc", VK_ESCAPE},  {"tab", VK_TAB},
        {"space", VK_SPACE},  {"backspace", VK_BACK}, {"delete", VK_DELETE}, {"del", VK_DELETE}, {"insert", VK_INSERT},
        {"home", VK_HOME},    {"end", VK_END},       {"pageup", VK_PRIOR},  {"pagedown", VK_NEXT}, {"up", VK_UP},
        {"down", VK_DOWN},    {"left", VK_LEFT},     {"right", VK_RIGHT},   {"ctrl", VK_CONTROL}, {"control", VK_CONTROL},
        {"shift", VK_SHIFT},  {"alt", VK_MENU},      {"menu", VK_APPS}};
    std::string low = name;
    std::transform(low.begin(), low.end(), low.begin(), [](char c) { return char(tolower(static_cast<unsigned char>(c))); });
    if (const auto it = names.find(low); it != names.end())
        return it->second;
    if (low.size() > 1 && low[0] == 'f' && std::all_of(low.begin() + 1, low.end(), [](char c) { return c >= '0' && c <= '9'; }))
        if (const int n = std::atoi(low.c_str() + 1); n >= 1 && n <= 24)
            return VK_F1 + n - 1;
    if (const auto w = wide(low); w.size() == 1)
        if (const SHORT vk = VkKeyScanW(w[0]); vk != -1)
            return vk & 0xff;
    throw Fail("no key is called '" + name + "'");
}
void keys(const std::string &chord)
{
    std::vector<int> all;
    for (std::size_t at = 0; at <= chord.size();)
    {
        auto end = chord.find('+', at + 1); // "Ctrl++" ends with the plus key
        if (end == std::string::npos)
            end = chord.size();
        all.push_back(key_named(chord.substr(at, end - at)));
        at = end + 1;
    }
    for (const int vk : all)
    {
        on_ui([=] { key_message(vk, true); });
        if (!frames(1))
            break;
    }
    for (auto vk = all.rbegin(); vk != all.rend(); ++vk)
    {
        if (dialog_blocks())
        {
            seam::key(*vk, false); // let go while the dialog has the keyboard
            continue;
        }
        on_ui([v = *vk] { key_message(v, false); });
    }
    frames(2);
}
void type_text(const std::string &text)
{
    for (const wchar_t c : wide(text))
    {
        if (c == L'\r')
            continue;
        if (c == L'\n' || c == L'\t')
        {
            keys(c == L'\n' ? "Enter" : "Tab");
            continue;
        }
        on_ui([c] { send(key_target(), WM_CHAR, c, 1); });
        if (dialog_blocks())
            return;
    }
    // ImGui may spread the input over several frames.
    for (bool waiting = true; waiting;)
    {
        if (!frames(1))
            return;
        const auto queued = std::make_shared<bool>();
        on_ui([queued] { *queued = GImGui->InputEventsQueue.Size > 0; });
        waiting = *queued;
    }
    frames(1);
}

// ============================================================================================ finding a widget
struct Target
{
    Item item;   // item.id 0: a text or a region
    ImVec2 point;
};
bool contains_text(const std::string &all, const std::string &part)
{
    return trimmed(all).find(trimmed(part)) != std::string::npos;
}
std::string brief(const Item &i, const Screen &s)
{
    char at[96];
    const auto r = i.rect;
    std::snprintf(at, sizeof at, " at %.0f,%.0f %.0fx%.0f", r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight());
    return kind_of(i) + " '" + name_of(i) + "'" + (i.ids.empty() ? "" : " (" + i.ids.front() + ")") + at + " in '" +
           s.pane_name(i.window) + "'";
}
std::string spec_name(const Value &spec)
{
    return spec.IsString() ? "'" + text_of(spec) + "'" : json_line(spec);
}
// Every widget the words fit on, best way of naming first: target id, label, drawn text, tooltip, caption beside or
// above it, and at last any text on the screen itself.
std::vector<Item> matches(const Value &spec, const Screen &s, bool only_visible)
{
    const auto usable = [&](const Item &i) { return !i.is_window && (!only_visible || drawn(i, s)); };
    const std::string any = spec.IsString() ? text_of(spec) : text_at(spec, "name");
    const std::string id = text_at(spec, "id"), label = text_at(spec, "label"), part = text_at(spec, "contains"),
                      words = text_at(spec, "text"), kind = text_at(spec, "kind"), caption = text_at(spec, "caption"),
                      hint = text_at(spec, "tip");
    std::optional<ImRect> within;
    std::optional<ImGuiID> within_root;
    if (const auto *w = member(spec, "within"))
    {
        const auto outer = matches(*w, s, true);
        if (!outer.empty())
            within = outer.front().rect;
        else
        {
            for (const auto &p : s.panes)
                if (w->IsString() && p.name.find(text_of(*w)) != std::string::npos)
                {
                    within = p.rect;
                    within_root = p.root;
                    break;
                }
            if (!within)
                return {};
        }
    }
    const auto fits = [&](const Item &i) {
        return usable(i) && (kind.empty() || kind_of(i) == kind) &&
               (!within || (within->Contains(i.rect.GetCenter()) && (!within_root || *within_root == i.root)));
    };
    std::vector<Item> out;
    const auto gather = [&](auto &&test) {
        if (out.empty())
            for (const auto &i : s.items)
                if (fits(i) && test(i))
                    out.push_back(i);
    };
    const auto as_text = [&](const std::string &wanted, bool partly, bool on_widget = false) {
        if (!out.empty())
            return;
        for (const auto &t : s.texts)
        {
            if (partly ? !contains_text(t.text, wanted) : t.text != trimmed(wanted))
                continue;
            if (on_widget && t.item < 0)
                continue;
            Item i;
            i.rect = t.rect;
            i.clip = t.rect;
            i.window = t.window;
            i.root = t.root;
            i.text = t.text;
            if (t.item >= 0)
                i.disabled = s.items[std::size_t(t.item)].disabled;
            if (fits(i))
                out.push_back(std::move(i));
        }
    };
    const auto beside = [&](const std::string &wanted) {
        if (!out.empty())
            return;
        for (const auto &t : s.texts)
        {
            if (t.text != trimmed(wanted) && t.text != trimmed(wanted) + ":")
                continue;
            const Item *best = nullptr;
            float nearest = FLT_MAX;
            for (const auto &i : s.items)
            {
                if (!i.id || i.is_scrollbar || !fits(i) || i.root != t.root || i.rect.Contains(t.rect.GetCenter()))
                    continue;
                const ImVec2 c = t.rect.GetCenter();
                const float line = t.rect.GetHeight();
                const bool right = i.rect.Min.y <= c.y && i.rect.Max.y >= c.y && i.rect.Min.x >= t.rect.Max.x - 1;
                const bool below = i.rect.Min.y >= t.rect.Max.y - 1 && i.rect.Min.y - t.rect.Max.y < line * 1.5f &&
                                   i.rect.Min.x <= t.rect.Min.x + line && i.rect.Max.x > t.rect.Min.x;
                const bool before = i.rect.Min.y <= c.y && i.rect.Max.y >= c.y && i.rect.Max.x <= t.rect.Min.x + 1 &&
                                    t.rect.Min.x - i.rect.Max.x < line * 1.5f && state_of(i); // tick, then its words
                if (!right && !below && !before)
                    continue;
                const float away = before ? 0.f : right ? i.rect.Min.x - t.rect.Max.x : i.rect.Min.y - t.rect.Max.y;
                if (away < nearest)
                    nearest = away, best = &i;
            }
            if (best)
                out.push_back(*best);
        }
    };
    const auto has_id = [](const Item &i, const std::string &wanted) {
        return std::find(i.ids.begin(), i.ids.end(), wanted) != i.ids.end();
    };
    if (!id.empty())
        gather([&](const Item &i) { return has_id(i, id) || i.label == id; });
    else if (!label.empty())
        gather([&](const Item &i) { return i.id && (i.label == label || bare(i.label) == trimmed(label)); });
    else if (!hint.empty())
        gather([&](const Item &i) { return i.hint == hint || (!i.hint.empty() && contains_text(i.hint, hint)); });
    else if (!caption.empty())
        beside(caption);
    else if (!words.empty())
        as_text(words, false);
    else if (!part.empty())
    {
        gather([&](const Item &i) {
            return i.id && (contains_text(i.label, part) || contains_text(i.text, part) || contains_text(i.value, part));
        });
        as_text(part, true);
    }
    else if (!any.empty())
    {
        const std::string wanted = trimmed(any);
        gather([&](const Item &i) { return has_id(i, any) || i.label == any; });
        gather([&](const Item &i) { return i.id && bare(i.label) == wanted; });
        gather([&](const Item &i) { return i.id && i.text == wanted; });
        gather([&](const Item &i) { return i.hint == any; });
        as_text(any, false, true); // 1 line of several on a widget
        beside(any);
        as_text(any, false);
    }
    else if (!kind.empty() || within)
        gather([&](const Item &i) { return i.id != 0; });
    else
        throw Fail("this names no widget: " + json_line(spec));
    // The same control reported twice (a marked region and its item) is 1 control.
    std::vector<Item> single;
    for (auto &i : out)
        if (std::none_of(single.begin(), single.end(), [&](const Item &o) {
                return (o.id && o.id == i.id) || (std::abs(o.rect.Min.x - i.rect.Min.x) < 1 &&
                                                  std::abs(o.rect.Min.y - i.rect.Min.y) < 1 &&
                                                  std::abs(o.rect.Max.x - i.rect.Max.x) < 1 &&
                                                  std::abs(o.rect.Max.y - i.rect.Max.y) < 1);
            }))
            single.push_back(std::move(i));
    return single;
}
// 1 widget, or none; more than 1 without "nth" is a mistake of the script.
std::optional<Item> single_match(const Value &spec, const Screen &s, bool only_visible)
{
    auto all = matches(spec, s, only_visible);
    if (const int nth = int(number_at(spec, "nth", 0)); nth)
    {
        const int i = nth > 0 ? nth - 1 : int(all.size()) + nth;
        return i >= 0 && i < int(all.size()) ? std::optional(all[std::size_t(i)]) : std::nullopt;
    }
    if (all.size() > 1)
    {
        std::string text = std::to_string(all.size()) + " widgets are called " + spec_name(spec) + "; add \"nth\", \"within\" or \"id\":";
        for (const auto &i : all)
            text += "\n  " + brief(i, s);
        throw Fail(text);
    }
    return all.empty() ? std::nullopt : std::optional(all.front());
}
// A point where the wheel turns this pane and no other.
std::optional<ImVec2> wheel_point(const Screen &s, const Pane &p)
{
    ImRect r = p.inner;
    r.ClipWith(p.rect);
    // Between the widgets first: a number field takes the wheel for itself.
    std::optional<ImVec2> on_widget;
    for (const float y : {.5f, .2f, .8f, .05f, .95f})
        for (const float x : {.5f, .2f, .8f, .02f, .98f})
        {
            const ImVec2 at{r.Min.x + r.GetWidth() * x, r.Min.y + r.GetHeight() * y};
            if (const auto *top = s.top_at(at); !top || top->id != p.id)
                continue;
            if (std::none_of(s.items.begin(), s.items.end(),
                             [&](const Item &i) { return i.id && !i.is_window && i.window == p.id && i.rect.Contains(at); }))
                return at;
            if (!on_widget)
                on_widget = at;
        }
    return on_widget;
}
// Turns the wheel over a pane. False: it is at its end.
bool wheel(const Screen &s, const Pane &p, ImVec2 at, float notches_x, float notches_y)
{
    on_ui([=] {
        pointer_message(at);
        if (notches_y != 0)
            pointer_message(at, WM_MOUSEWHEEL, WPARAM(MAKEWPARAM(0, short(notches_y * WHEEL_DELTA))));
        if (notches_x != 0)
            pointer_message(at, WM_MOUSEHWHEEL, WPARAM(MAKEWPARAM(0, short(-notches_x * WHEEL_DELTA))));
    });
    frames(3);
    const auto after = look();
    const auto *now = after.pane(p.id);
    const auto *before = s.pane(p.id);
    return now && before && (now->scroll.x != before->scroll.x || now->scroll.y != before->scroll.y);
}
// Turns the wheel until the widget is in view. False: it cannot be.
bool bring_into_view(const Item &item, const Screen &s)
{
    const ImVec2 c = item.rect.GetCenter();
    for (const Pane *p = s.pane(item.window); p; p = p->parent ? s.pane(p->parent) : nullptr)
    {
        const float up = p->inner.Min.y - item.rect.Min.y, down = item.rect.Max.y - p->inner.Max.y;
        const bool high = up > 0 && (c.y < p->inner.Min.y || item.rect.GetHeight() <= p->inner.GetHeight());
        const bool low = down > 0 && (c.y > p->inner.Max.y || item.rect.GetHeight() <= p->inner.GetHeight());
        const bool lefts = c.x < p->inner.Min.x, rights = c.x > p->inner.Max.x;
        const float y = high && p->scroll.y > 0 ? 1.f : low && p->scroll.y < p->scroll_max.y ? -1.f : 0.f;
        const float x = lefts && p->scroll.x > 0 ? 1.f : rights && p->scroll.x < p->scroll_max.x ? -1.f : 0.f;
        if (x == 0 && y == 0)
            continue;
        if (const auto at = wheel_point(s, *p); at && wheel(s, *p, *at, x, y))
            return true;
    }
    return false;
}
// Lists draw only the rows in view, so a row further down is not known before the wheel gets there. Turns every pane that
// scrolls through once, like somebody who looks for it.
std::optional<Item> search(const Value &spec)
{
    const auto start = look();
    std::vector<Pane> panes;
    for (const auto &p : start.panes)
        if (p.scroll_max.y > 0 && p.takes_mouse && wheel_point(start, p))
            panes.push_back(p);
    std::stable_sort(panes.begin(), panes.end(),
                     [](const Pane &a, const Pane &b) { return a.rect.GetArea() > b.rect.GetArea(); });
    for (const auto &p : panes)
    {
        float turned = 0;
        for (const float way : {1.f, -1.f})
            for (;;)
            {
                const auto s = look();
                if (auto found = single_match(spec, s, true))
                    return found;
                const auto *now = s.pane(p.id);
                const auto at = now ? wheel_point(s, *now) : std::nullopt;
                if (left() <= 0 || !at || !wheel(s, *now, *at, 0, way))
                    break;
                turned += way;
            }
        // Not in this one: back to where it was.
        for (; turned < 0; ++turned)
        {
            const auto s = look();
            const auto *now = s.pane(p.id);
            const auto at = now ? wheel_point(s, *now) : std::nullopt;
            if (!at || now->scroll.y <= p.scroll.y || !wheel(s, *now, *at, 0, 1))
                break;
        }
    }
    return {};
}
ImVec2 offset_point(const Value &spec, const ImRect &r)
{
    if (const auto *at = member(spec, "at"); at && at->IsArray() && at->Size() == 2 && (*at)[0].IsNumber() && (*at)[1].IsNumber())
        return {r.Min.x + r.GetWidth() * (*at)[0].GetFloat(), r.Min.y + r.GetHeight() * (*at)[1].GetFloat()};
    return r.GetCenter();
}
bool is_point(const Value &v)
{
    return v.IsArray() && v.Size() == 2 && v[0].IsNumber() && v[1].IsNumber();
}
// Moves the pointer onto a widget and makes sure it is the widget that gets the click.
Target point_at(const Value &spec, bool must_work = true)
{
    if (is_point(spec))
    {
        const ImVec2 at{spec[0].GetFloat(), spec[1].GetFloat()};
        const auto s = look();
        if (at.x < 0 || at.y < 0 || at.x >= s.size.x || at.y >= s.size.y)
            throw Fail("the point is outside the window");
        move_to(at);
        frames(2);
        return {{}, at};
    }
    std::string reason;
    bool searched = false;
    for (;;)
    {
        const auto s = look();
        auto found = single_match(spec, s, true);
        if (!found)
            found = single_match(spec, s, false);
        if (!found && !searched && bool_at(spec, "scroll", true))
        {
            searched = true;
            found = search(spec);
            if (found)
                continue;
        }
        if (!found)
            reason = "no widget on the screen is called " + spec_name(spec);
        else if (found->disabled && must_work)
            reason = "disabled: " + brief(*found, s) + " cannot be used now" +
                     (found->hint.empty() ? "" : "; its tip says: " + found->hint);
        else
        {
            const ImRect seen = visible_part(*found, s);
            const ImVec2 wanted = offset_point(spec, found->rect);
            const bool in_view = seen.Contains(wanted) && seen.GetWidth() > 0 && seen.GetHeight() > 0;
            if (!in_view)
            {
                const bool wheel = bool_at(spec, "scroll", true);
                if (wheel && bring_into_view(*found, s))
                    continue;
                reason = "off screen: " + brief(*found, s) + " is not in view" +
                         (wheel ? " and the wheel does not bring it there" : "");
            }
            else
            {
                std::vector<ImVec2> points{wanted};
                if (!member(spec, "at"))
                    for (const float y : {.5f, .25f, .75f})
                        for (const float x : {.5f, .25f, .75f, .1f, .9f})
                            points.push_back({seen.Min.x + seen.GetWidth() * x, seen.Min.y + seen.GetHeight() * y});
                bool moved_away = false;
                for (const auto &at : points)
                {
                    move_to(at);
                    if (!frames(2))
                        blocked();
                    const auto now = look();
                    // Opening panes and lists move for a moment; the click waits until the widget rests.
                    const auto again = single_match(spec, now, true);
                    if (!again || std::abs(again->rect.Min.x - found->rect.Min.x) > .5f ||
                        std::abs(again->rect.Min.y - found->rect.Min.y) > .5f)
                    {
                        moved_away = true;
                        break;
                    }
                    const auto *pane = now.pane(now.hovered_pane);
                    if (!pane || pane->root != found->root)
                    {
                        reason = "covered: " + brief(*found, now) + " lies under '" + now.pane_name(now.hovered_pane) + "'";
                        continue;
                    }
                    if (!now.hovered && pane->waits)
                    {
                        reason = "covered: " + brief(*found, now) + " waits until the open menu or box is closed";
                        break;
                    }
                    if (now.hovered && now.hovered != found->id)
                    {
                        const auto other = std::find_if(now.items.begin(), now.items.end(),
                                                        [&](const Item &i) { return i.id == now.hovered; });
                        // A text or a region is worked through the widget it lies on.
                        const bool part = !found->id && other != now.items.end();
                        if (!part)
                        {
                            reason = "covered: " + brief(*found, now) + " lies under " +
                                     (other == now.items.end() ? std::string("another widget") : brief(*other, now));
                            continue;
                        }
                        if (now.hovered_disabled && must_work)
                        {
                            reason = "disabled: " + brief(*other, now) + " cannot be used now";
                            continue;
                        }
                    }
                    return {*again, at};
                }
                if (moved_away && left() > 0)
                    continue;
            }
        }
        if (left() <= 0)
            throw Fail(reason.empty() ? spec_name(spec) + " did not come to rest" : reason);
        std::this_thread::sleep_for(50ms);
    }
}

// ============================================================================================ reports
Value rect_json(const ImRect &r, Json &d)
{
    Value v(rapidjson::kArrayType);
    for (const float f : {r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight()})
        v.PushBack(int(std::lround(f)), d.GetAllocator());
    return v;
}
Value item_json(const Item &i, const Screen &s, Json &d)
{
    Value o(rapidjson::kObjectType);
    put(o, "name", name_of(i), d);
    put(o, "kind", kind_of(i), d);
    if (!i.ids.empty())
    {
        Value ids(rapidjson::kArrayType);
        for (const auto &id : i.ids)
            ids.PushBack(json_text(id, d), d.GetAllocator());
        put(o, "ids", std::move(ids), d);
    }
    if (!i.label.empty() && i.label != name_of(i))
        put(o, "label", i.label, d);
    if (!i.text.empty() && i.text != name_of(i))
        put(o, "text", i.text, d);
    if (!i.hint.empty() && i.hint != name_of(i))
        put(o, "tip", i.hint, d);
    if (i.has_value)
        put(o, "value", i.value, d);
    if (const auto on = state_of(i))
        put(o, "on", Value(*on), d);
    if (i.status & ImGuiItemStatusFlags_Openable)
        put(o, "open", Value((i.status & ImGuiItemStatusFlags_Opened) != 0), d);
    put(o, "enabled", Value(!i.disabled), d);
    if (!drawn(i, s))
        put(o, "in_view", Value(false), d);
    put(o, "rect", rect_json(i.rect, d), d);
    put(o, "window", s.pane_name(i.window), d);
    return o;
}
// Every line on the screen; the parts of 1 line in reading order.
Value lines_json(const Screen &s, Json &d)
{
    Value out(rapidjson::kArrayType);
    std::map<ImGuiID, std::map<int, std::vector<const Text *>>> rows;
    for (const auto &t : s.texts)
        rows[t.window][int(t.rect.GetCenter().y / 4)].push_back(&t);
    for (auto &[window, lines] : rows)
        for (auto &[y, parts] : lines)
        {
            std::stable_sort(parts.begin(), parts.end(),
                             [](const Text *a, const Text *b) { return a->rect.Min.x < b->rect.Min.x; });
            std::string line;
            for (const auto *p : parts)
                line += (line.empty() ? "" : "   ") + p->text;
            out.PushBack(json_text(line, d), d.GetAllocator());
        }
    return out;
}
void screen_json(Value &out, const Screen &s, Json &d, bool widgets)
{
    put(out, "module", s.module < 0 ? "" : universal_module_key(s.module), d);
    put(out, "text", lines_json(s, d), d);
    if (widgets)
    {
        Value list(rapidjson::kArrayType);
        for (const auto &i : s.items)
            if (!i.is_window)
                list.PushBack(item_json(i, s, d), d.GetAllocator());
        put(out, "widgets", std::move(list), d);
    }
}
// The widgets in the window of a widget, and in the windows inside it, that go past its left or right edge.
std::vector<Item> past_edge(const Item &around, const Screen &s)
{
    std::vector<Item> out;
    for (const auto &i : s.items)
    {
        if (!i.id || i.is_window || i.is_scrollbar)
            continue;
        const auto *own = s.pane(i.window), *p = own;
        while (p && p->id != around.window)
            p = s.pane(p->parent);
        if (p && !own->pans && (i.rect.Min.x < own->inner.Min.x - 1.5f || i.rect.Max.x > own->inner.Max.x + 1.5f))
            out.push_back(i);
    }
    return out;
}
bool on_screen(const Screen &s, const std::string &wanted)
{
    for (const auto &t : s.texts)
        if (contains_text(t.text, wanted))
            return true;
    for (const auto &i : s.items)
        if (!i.is_window && drawn(i, s) && (contains_text(bare(i.label), wanted) || contains_text(i.text, wanted)))
            return true;
    // Wrapped over several lines
    std::map<ImGuiID, std::string> all;
    for (const auto &t : s.texts)
        all[t.window] += (all[t.window].empty() ? "" : " ") + t.text;
    for (const auto &[window, text] : all)
        if (contains_text(text, wanted))
            return true;
    return false;
}

// Texts that leave their widget, are cut off without an ellipsis, or are drawn over each other. Where a person can scroll
// or type, a cut text is normal.
// `moved` are canvases whose content is dragged about: it is cut at their edges like the content of a pane that scrolls.
std::vector<std::string> misfits(const Screen &s, const std::vector<Item> &moved)
{
    std::vector<std::string> out;
    const auto scrolls = [&](ImGuiID id, ImGuiAxis axis) {
        for (const auto *p = s.pane(id); p; p = s.pane(p->parent))
            if (p->scroll_max[axis] > 0)
                return true;
        return false;
    };
    const auto typed = [&](const Text &t) {
        for (const auto &i : s.items)
            if ((i.is_text_box && (i.id == t.window || (i.root == t.root && i.rect.Contains(t.first)))) ||
                ((i.status & ImGuiItemStatusFlags_Inputable) && i.root == t.root && i.rect.Contains(t.first)))
                return true;
        return false;
    };
    const auto place = [&](const Text &t) {
        return " in " + s.pane_name(t.window) + " at " + std::to_string(int(t.rect.Min.x)) + ", " +
               std::to_string(int(t.rect.Min.y));
    };
    for (const auto &t : s.texts)
    {
        if (typed(t) || std::any_of(moved.begin(), moved.end(), [&](const Item &i) {
                return i.root == t.root && i.rect.Contains(t.first);
            }))
            continue;
        // A panel laid over a widget has a window of its own.
        if (const int w = widget_at(s, t.root, t.first); w >= 0 && s.items[std::size_t(w)].window == t.window)
        {
            const Item &i = s.items[std::size_t(w)];
            const float right = t.rect.Max.x - i.rect.Max.x, below = t.rect.Max.y - i.rect.Max.y;
            const bool lost = t.goes_on && !scrolls(t.window, ImGuiAxis_X) && !scrolls(t.window, ImGuiAxis_Y);
            if (right > 2 || below > 2 || lost)
                out.push_back("'" + t.text + "' runs out of " + (bare(i.label).empty() ? kind_of(i) + " " + i.label : bare(i.label)) +
                              (lost ? "" : " by " + std::to_string(int(std::max(right, below))) + " px") + place(t));
        }
        if ((t.cut_x && !scrolls(t.window, ImGuiAxis_X)) || (t.cut_y && !scrolls(t.window, ImGuiAxis_Y)))
            out.push_back("'" + t.text + "' is cut off" + place(t));
    }
    for (std::size_t i = 0; i < s.texts.size(); ++i)
        for (std::size_t j = i + 1; j < s.texts.size(); ++j)
        {
            const Text &a = s.texts[i], &b = s.texts[j];
            ImRect both = a.rect;
            if (a.window != b.window || a.text == b.text || !both.Overlaps(b.rect))
                continue;
            // A match drawn again in another colour, on its own letters.
            ImRect whole = a.rect;
            whole.Expand(1.5f);
            if (whole.Contains(b.rect) && std::abs(a.rect.Min.y - b.rect.Min.y) < 1.5f && contains_text(a.text, b.text))
                continue;
            both.ClipWith(b.rect);
            if (both.GetWidth() > 3 && both.GetHeight() > .35f * std::min(a.rect.GetHeight(), b.rect.GetHeight()))
                out.push_back("'" + a.text + "' and '" + b.text + "' are drawn over each other" + place(b));
        }
    return out;
}

// ============================================================================================ conditions
// Empty: every condition of the object holds. Otherwise what is missing.
std::string unmet(const Value &c, const Screen &s, Json &json)
{
    const auto each = [](const Value &v, auto &&f) -> std::string {
        if (!v.IsArray())
            return f(v);
        for (const auto &e : v.GetArray())
            if (auto why = f(e); !why.empty())
                return why;
        return {};
    };
    std::string why;
    int known = 0;
    const auto test = [&](const char *key, auto &&f) {
        if (const auto *v = member(c, key))
        {
            ++known;
            if (why.empty())
                why = each(*v, f);
        }
    };
    const auto find = [&](const Value &spec, bool visible = true) { return single_match(spec, s, visible); };
    test("text", [&](const Value &v) {
        return on_screen(s, text_of(v)) ? std::string() : "the screen does not say '" + text_of(v) + "'";
    });
    test("no_text", [&](const Value &v) {
        return !on_screen(s, text_of(v)) ? std::string() : "the screen says '" + text_of(v) + "'";
    });
    test("text_fits", [&](const Value &v) {
        std::string all;
        const auto *moved = v.IsObject() ? member(v, "but_in") : nullptr;
        for (const auto &one : misfits(s, moved ? matches(*moved, s, true) : std::vector<Item>{}))
            all += (all.empty() ? "" : "\n") + one;
        return all;
    });
    test("widget", [&](const Value &v) {
        return !matches(v, s, true).empty() ? std::string() : "no widget on the screen is called " + spec_name(v);
    });
    test("gone", [&](const Value &v) {
        const auto all = matches(v, s, true);
        return all.empty() ? std::string() : "still there: " + brief(all.front(), s);
    });
    const auto works = [&](const Value &v, bool wanted) {
        const auto i = find(v);
        if (!i)
            return "no widget on the screen is called " + spec_name(v);
        return i->disabled != wanted ? std::string() : brief(*i, s) + (wanted ? " is disabled" : " is enabled");
    };
    test("enabled", [&](const Value &v) { return works(v, true); });
    test("disabled", [&](const Value &v) { return works(v, false); });
    const auto ticked = [&](const Value &v, bool wanted) {
        const auto i = find(v);
        if (!i)
            return "no widget on the screen is called " + spec_name(v);
        const auto on = state_of(*i);
        if (!on)
            return brief(*i, s) + " does not tell whether it is on";
        return *on == wanted ? std::string() : brief(*i, s) + (*on ? " is on" : " is off");
    };
    test("on", [&](const Value &v) { return ticked(v, true); });
    test("off", [&](const Value &v) { return ticked(v, false); });
    test("value", [&](const Value &v) {
        const auto *of = member(v, "of");
        if (!of)
            throw Fail("\"value\" needs \"of\"");
        const auto i = find(*of);
        if (!i)
            return "no widget on the screen is called " + spec_name(*of);
        const std::string now = i->has_value ? i->value : i->text;
        const auto is = text_at(v, "is"), part = text_at(v, "contains");
        put(json, "value", now, json);
        const bool same = member(v, "is") ? trimmed(now) == trimmed(is) : contains_text(now, part);
        return same ? std::string() : brief(*i, s) + " holds '" + now + "'";
    });
    test("count", [&](const Value &v) {
        const auto *of = member(v, "of");
        if (!of)
            throw Fail("\"count\" needs \"of\"");
        const auto n = matches(*of, s, true).size();
        const bool fits = (!member(v, "is") || double(n) == number_at(v, "is", 0)) &&
                          double(n) >= number_at(v, "at_least", 0) && double(n) <= number_at(v, "at_most", double(n));
        return fits ? std::string() : std::to_string(n) + " widgets fit " + spec_name(*of);
    });
    test("inside", [&](const Value &v) {
        const auto around = find(v);
        if (!around)
            return "no widget on the screen is called " + spec_name(v);
        std::string cut;
        for (const auto &i : past_edge(*around, s))
            cut += (cut.empty() ? "" : "\n") + brief(i, s) + " goes past the edge of its window";
        return cut;
    });
    // The pixels themselves: a picture that is black or missing leaves only the ground behind it.
    test("pictured", [&](const Value &v) {
        const auto i = find(v);
        if (!i)
            return "no widget on the screen is called " + spec_name(v);
        const char *work = std::getenv("RUT_WORKSPACE");
        const fs::path file = (work && *work ? fs::path(wide(work)) : fs::temp_directory_path()) / "pictured.png";
        on_ui([file] { take_picture(file); });
        ui::ThumbSource source;
        source.file = file;
        const auto image = ui::decode_texture_mip(source, 0);
        std::error_code ec;
        fs::remove(file, ec);
        const auto edge = [](float at, unsigned most) { return unsigned(std::clamp(at, 0.f, float(most))); };
        const unsigned x0 = edge(i->rect.Min.x, image.width), x1 = edge(i->rect.Max.x, image.width),
                       y0 = edge(i->rect.Min.y, image.height), y1 = edge(i->rect.Max.y, image.height);
        std::map<std::array<std::uint8_t, 3>, std::size_t> colours;
        std::size_t all = 0, off = 0;
        const auto pixel = [&](unsigned x, unsigned y) { return image.rgba.data() + (std::size_t(y) * image.width + x) * 4; };
        for (unsigned y = y0; y < y1; ++y)
            for (unsigned x = x0; x < x1; ++x, ++all)
                ++colours[{pixel(x, y)[0], pixel(x, y)[1], pixel(x, y)[2]}];
        if (!all)
            return brief(*i, s) + " has no size";
        const auto ground =
            std::max_element(colours.begin(), colours.end(), [](auto &a, auto &b) { return a.second < b.second; })->first;
        for (const auto &[colour, n] : colours)
            for (std::size_t c = 0; c < 3; ++c)
                if (std::abs(int(colour[c]) - ground[c]) > 16)
                {
                    off += n;
                    break;
                }
        const double share = double(off) / double(all), least = number_at(v, "at_least", .05);
        return share >= least ? std::string()
                              : brief(*i, s) + " shows no picture: " + std::to_string(int(share * 1000) / 10.) +
                                    " % of it differs from its ground";
    });
    test("module", [&](const Value &v) {
        const std::string now = s.module < 0 ? "" : universal_module_key(s.module);
        return now == text_of(v) || (s.module >= 0 && s.module < ui::kModuleCount &&
                                     text_of(v) == ui::module_info(ui::Module(s.module)).name)
                   ? std::string()
                   : "the open module is " + now;
    });
    test("state", [&](const Value &v) {
        for (const auto &m : v.GetObject())
        {
            const auto it = s.states.find(m.name.GetString());
            if (it == s.states.end())
                return std::string("no module reports the state ") + m.name.GetString();
            if (it->second != m.value.GetBool())
                return std::string(m.name.GetString()) + (it->second ? " is true" : " is false");
        }
        return std::string();
    });
    test("typing", [&](const Value &v) {
        return s.takes_text == v.GetBool() ? std::string() : s.takes_text ? "a field has the caret" : "no field has the caret";
    });
    test("clipboard", [&](const Value &v) {
        const std::lock_guard hold(lock);
        return contains_text(clipboard, text_of(v)) ? std::string() : "the clipboard holds '" + clipboard + "'";
    });
    if (!known)
        throw Fail("no known condition in " + json_line(c));
    return why;
}
void wait_until(const Value &c, Json &json)
{
    // A dialog is asked for on its own: the window may stand still behind it.
    if (const auto *d = member(c, "dialog"))
    {
        for (;;)
        {
            seam::Pending p;
            const bool open = seam::pending(&p);
            const bool wanted = d->IsBool() ? open == d->GetBool()
                                            : open && p.text.find(text_of(*d)) != std::string::npos;
            if (wanted)
                return;
            if (left() <= 0)
                throw Fail(open ? "the open dialog is " + p.text : std::string("no dialog is open"));
            std::this_thread::sleep_for(20ms);
        }
    }
    for (;;)
    {
        const auto s = look();
        const auto why = unmet(c, s, json);
        if (why.empty())
            return;
        if (left() <= 0)
            throw Fail(why);
        std::this_thread::sleep_for(50ms);
    }
}

// ============================================================================================ files dropped on the window
class DroppedFiles final : public IDataObject
{
  public:
    explicit DroppedFiles(std::vector<std::wstring> files) : paths(std::move(files)) {}
    IFACEMETHODIMP QueryInterface(REFIID id, void **out) override
    {
        if (id != IID_IUnknown && id != IID_IDataObject)
            return *out = nullptr, E_NOINTERFACE;
        return *out = static_cast<IDataObject *>(this), AddRef(), S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        const auto n = InterlockedDecrement(&refs);
        if (!n)
            delete this;
        return ULONG(n);
    }
    IFACEMETHODIMP QueryGetData(FORMATETC *f) override
    {
        return f->cfFormat == CF_HDROP && (f->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetData(FORMATETC *f, STGMEDIUM *m) override
    {
        if (QueryGetData(f) != S_OK)
            return DV_E_FORMATETC;
        std::wstring list;
        for (const auto &p : paths)
            list += p + L'\0';
        list += L'\0';
        const HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPFILES) + list.size() * sizeof(wchar_t));
        if (!memory)
            return E_OUTOFMEMORY;
        auto *head = static_cast<DROPFILES *>(GlobalLock(memory));
        head->pFiles = sizeof(DROPFILES);
        head->fWide = TRUE;
        std::memcpy(head + 1, list.data(), list.size() * sizeof(wchar_t));
        GlobalUnlock(memory);
        *m = {};
        m->tymed = TYMED_HGLOBAL;
        m->hGlobal = memory;
        return S_OK;
    }
    IFACEMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC **) override { return E_NOTIMPL; }
    IFACEMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

  private:
    volatile LONG refs = 0;
    std::vector<std::wstring> paths;
};
void drop_files(const Value &v)
{
    std::vector<std::wstring> paths;
    const auto add = [&](const Value &p) {
        const fs::path path = full_path(wide(text_of(p)));
        std::error_code ec;
        if (!fs::exists(path, ec))
            throw Fail("the file to drop does not exist: " + text_of(p));
        paths.push_back(path.wstring());
    };
    const Value *files = v.IsObject() ? member(v, "files") : &v;
    if (!files)
        throw Fail("\"drop\" needs \"files\"");
    if (files->IsArray())
        for (const auto &p : files->GetArray())
            add(p);
    else
        add(*files);
    if (!drop_target)
        throw Fail("the window takes no dropped files");
    ImVec2 at = look().size * .5f;
    if (const auto *on = member(v, "on"))
        at = point_at(*on, false).point;
    POINT screen{LONG(at.x), LONG(at.y)};
    ClientToScreen(shell, &screen);
    seam::pointer(screen);
    const POINTL pt{screen.x, screen.y};
    const Microsoft::WRL::ComPtr<IDataObject> data(new DroppedFiles(std::move(paths)));
    const auto effect = std::make_shared<DWORD>(DROPEFFECT_COPY);
    on_ui([=] { drop_target->DragEnter(data.Get(), MK_LBUTTON, pt, effect.get()); });
    // Hover for a moment, so the zone under the pointer can answer.
    for (int i = 0; i < 3 && *effect != DROPEFFECT_NONE; ++i)
    {
        frames(1);
        on_ui([=] {
            *effect = DROPEFFECT_COPY;
            drop_target->DragOver(MK_LBUTTON, pt, effect.get());
        });
    }
    const bool taken = *effect != DROPEFFECT_NONE;
    on_ui([=] {
        *effect = DROPEFFECT_COPY;
        if (taken)
            drop_target->Drop(data.Get(), 0, pt, effect.get());
        else
            drop_target->DragLeave();
    });
    if (!taken)
        throw Fail("the window refused the files");
    frames(2);
}

// ============================================================================================ steps
bool grab_text_field(const Value &spec)
{
    const auto t = point_at(spec);
    click_at(t.point, button_named(""), 1);
    if (dialog_blocks())
        blocked();
    if (look().takes_text)
        return true;
    // Sliders and number boxes take typed numbers after Ctrl+click, as for a person.
    on_ui([] { key_message(VK_CONTROL, true); });
    frames(1);
    click_at(t.point, button_named(""), 1);
    on_ui([] { key_message(VK_CONTROL, false); });
    frames(1);
    return look().takes_text;
}
void type_step(const Value &v, Json &json)
{
    const std::string text = v.IsString() ? text_of(v) : text_at(v, "text");
    const auto *into = member(v, "into");
    if (into && !grab_text_field(*into))
        throw Fail(spec_name(*into) + " takes no text");
    if (!into && !look().takes_text)
        throw Fail("no field has the caret");
    const bool replace = bool_at(v, "replace", into != nullptr);
    if (replace)
    {
        keys("Ctrl+A");
        keys("Delete");
    }
    type_text(text);
    if (dialog_blocks())
        return;
    const auto s = look();
    if (s.takes_text)
    {
        put(json, "field", s.typed, json);
        if (replace && s.typed != text && text.find('\n') == std::string::npos)
            throw Fail("the field holds '" + s.typed + "' after typing '" + text + "'");
    }
    else if (text.find('\n') == std::string::npos) // Enter may end the typing, a letter may not
        throw Fail("the field lost the caret while '" + text + "' was typed");
    if (bool_at(v, "enter", false))
        keys("Enter");
}
void tick_step(const Value &spec, bool wanted)
{
    const auto t = point_at(spec);
    const auto before = state_of(t.item);
    if (!before)
        throw Fail(brief(t.item, look()) + " does not tell whether it is on; use \"click\"");
    if (*before == wanted)
        return;
    click_at(t.point, button_named(""), 1);
    for (;;)
    {
        const auto now = single_match(spec, look(), true);
        if (!now || state_of(*now) == wanted)
            return;
        if (left() <= 0)
            throw Fail("the click did not change " + spec_name(spec));
        std::this_thread::sleep_for(50ms);
    }
}
void choose_step(const Value &v)
{
    const auto *in = member(v, "in"), *value = member(v, "value");
    if (!in || !value)
        throw Fail("\"choose\" needs \"in\" (the list) and \"value\" (the entry)");
    const int before = look().popups;
    const auto t = point_at(*in);
    click_at(t.point, button_named(""), 1);
    std::string popup;
    for (;;)
    {
        const auto s = look();
        if (s.popups > before)
        {
            for (auto p = s.panes.rbegin(); p != s.panes.rend() && popup.empty(); ++p)
                if (p->popup)
                    popup = p->name;
            if (!popup.empty())
                break;
        }
        if (left() <= 0)
            throw Fail("no list opened under " + spec_name(*in));
        std::this_thread::sleep_for(30ms);
    }
    Json entry;
    if (value->IsString())
        entry.SetObject().AddMember("name", json_text(text_of(*value), entry), entry.GetAllocator());
    else
        entry.CopyFrom(*value, entry.GetAllocator());
    if (!entry.HasMember("within"))
        put(entry, "within", popup, entry);
    const auto e = point_at(entry);
    click_at(e.point, button_named(""), 1);
}
void drag_step(const Value &v)
{
    const auto *from = member(v, "from");
    if (!from)
        throw Fail("\"drag\" needs \"from\"");
    const auto b = button_named(text_at(v, "button"));
    const auto a = point_at(*from);
    ImVec2 end = a.point;
    if (const auto *by = member(v, "by"); by && is_point(*by))
        end = a.point + ImVec2((*by)[0].GetFloat(), (*by)[1].GetFloat());
    else if (const auto *to = member(v, "to"))
    {
        // Where the other widget is now; what lies over it is no matter before the button is down.
        if (is_point(*to))
            end = {(*to)[0].GetFloat(), (*to)[1].GetFloat()};
        else
        {
            const auto s = look();
            const auto other = single_match(*to, s, true);
            if (!other)
                throw Fail("no widget on the screen is called " + spec_name(*to));
            end = offset_point(*to, other->rect);
        }
        move_to(a.point);
        frames(2);
    }
    else
        throw Fail("\"drag\" needs \"to\" or \"by\"");
    press(a.point, b);
    frames(2);
    const int parts = std::max(4, int(std::hypot(end.x - a.point.x, end.y - a.point.y) / 24));
    for (int i = 1; i <= parts; ++i)
    {
        const float k = float(i) / float(parts);
        move_to(a.point + (end - a.point) * k);
        if (!frames(1))
            break;
    }
    frames(2);
    release(end, b);
    frames(2);
}
// Drags the edge of a docked window until the window is that wide.
void widen_step(const Value &v)
{
    const auto *of = member(v, "panel");
    const float wanted = float(number_at(v, "to", 0));
    if (!of || wanted <= 0)
        throw Fail("\"widen\" needs \"panel\" and \"to\", the width");
    const auto pane_now = [&] {
        const auto s = look();
        const auto i = single_match(*of, s, true);
        const auto *p = i ? s.pane(i->window) : nullptr;
        while (p && !p->widens)
            p = s.pane(p->parent);
        if (!p)
            throw Fail(spec_name(*of) + (i ? " is in no docked window with an edge to drag" : " is not on the screen"));
        return *p;
    };
    const auto before = pane_now();
    const float now = before.rect.GetWidth();
    if (std::abs(now - wanted) < 2)
        return;
    const ImVec2 from = before.splitter.GetCenter(), to{from.x + (wanted - now) * float(before.widens), from.y};
    const auto b = button_named("");
    move_to(from);
    frames(4); // the edge takes the mouse after a moment
    press(from, b);
    frames(2);
    for (int i = 1; i <= 8; ++i)
    {
        move_to(from + (to - from) * (float(i) / 8));
        if (!frames(1))
            break;
    }
    frames(2);
    release(to, b);
    frames(3);
    if (const float after = pane_now().rect.GetWidth(); std::abs(after - wanted) > 4)
        throw Fail(spec_name(*of) + " stayed " + std::to_string(int(after)) + " wide");
}
void wheel_step(const Value &v)
{
    const auto *on = member(v, "on");
    const auto s = look();
    ImVec2 at = s.size * .5f;
    if (on)
        at = point_at(*on, false).point;
    const float down = float(number_at(v, "down", 0) - number_at(v, "up", 0));
    const float right = float(number_at(v, "right", 0) - number_at(v, "left", 0));
    if (down == 0 && right == 0)
        throw Fail("\"wheel\" needs \"up\", \"down\", \"left\" or \"right\" in notches");
    const int steps = int(std::ceil(std::max(std::abs(down), std::abs(right))));
    for (int i = 0; i < steps; ++i)
    {
        on_ui([=] {
            pointer_message(at);
            if (down != 0)
                pointer_message(at, WM_MOUSEWHEEL, WPARAM(MAKEWPARAM(0, short(-down / steps * WHEEL_DELTA))));
            if (right != 0)
                pointer_message(at, WM_MOUSEHWHEEL, WPARAM(MAKEWPARAM(0, short(right / steps * WHEEL_DELTA))));
        });
        frames(2);
    }
}
void module_step(const Value &v)
{
    const std::string name = text_of(v);
    for (int i = 0; i <= ui::kModuleCount; ++i)
    {
        const bool home = i == ui::kModuleCount;
        if (name != universal_module_key(i) && (home ? name != "Home" : name != ui::module_info(ui::Module(i)).name))
            continue;
        if (!home && !ui::module_listed(ui::Module(i)))
            throw Fail(name + " is in no module list");
        on_ui([i] { universal_show_module(i); });
        for (;;)
        {
            if (!frames(2))
                blocked();
            const int now = look().module;
            // While ReBuild is up the shell itself shows no module.
            if (now == i || now == universal_module_host(i) || (now < 0 && left() <= 0))
                return;
            if (left() <= 0)
                throw Fail("RUT shows " + std::string(universal_module_key(now)) + " instead of " + name);
        }
    }
    std::string all;
    for (int i = 0; i < ui::kModuleCount; ++i)
        if (ui::module_listed(ui::Module(i)))
            all += std::string(all.empty() ? "" : ", ") + ui::module_info(ui::Module(i)).name;
    throw Fail("no module is called '" + name + "': " + all);
}
void tell_threads(Value &to, Json &json);
void tell_file_calls(Value &to, Json &json);
void do_step(const Value &step, Json &json)
{
    const auto has = [&](const char *key) { return member(step, key); };
    const auto button = [&] { return button_named(text_at(step, "button")); };
    const auto held = [&](bool down) {
        if (const auto *h = has("holding"))
        {
            const auto one = [&](const Value &k) {
                const int vk = key_named(text_of(k));
                if (dialog_blocks())
                    seam::key(vk, down);
                else
                    on_ui([=] { key_message(vk, down); });
            };
            if (h->IsArray())
                for (const auto &k : h->GetArray())
                    one(k);
            else
                one(*h);
        }
    };
    const auto click = [&](const Value &spec, const Button &b, int times) {
        const auto t = point_at(spec);
        held(true);
        click_at(t.point, b, times);
        held(false);
        if (!is_point(spec) && !dialog_blocks())
            put(json, "clicked", brief(t.item, look()), json);
    };
    if (const auto *v = has("click"))
        click(*v, button(), int(number_at(step, "times", 1)));
    else if (const auto *double_click = has("double_click"))
        click(*double_click, button(), 2);
    else if (const auto *right_click = has("right_click"))
        click(*right_click, button_named("right"), 1);
    else if (const auto *hover = has("hover"))
    {
        point_at(*hover, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(int(number_at(step, "for", .8) * 1000)));
        frames(2);
    }
    else if (const auto *widen = has("widen"))
        widen_step(*widen);
    else if (const auto *drag = has("drag"))
    {
        held(true);
        drag_step(*drag);
        held(false);
    }
    else if (const auto *wheels = has("wheel"))
        wheel_step(*wheels);
    else if (const auto *show = has("scroll_to"))
        point_at(*show, false);
    else if (const auto *type = has("type"))
        type_step(*type, json);
    else if (const auto *key = has("keys"))
    {
        if (key->IsArray())
            for (const auto &k : key->GetArray())
                keys(text_of(k));
        else
            keys(text_of(*key));
    }
    else if (const auto *tick = has("tick"))
        tick_step(*tick, true);
    else if (const auto *untick = has("untick"))
        tick_step(*untick, false);
    else if (const auto *choose = has("choose"))
        choose_step(*choose);
    else if (const auto *drop = has("drop"))
        drop_files(*drop);
    else if (const auto *module = has("module"))
        module_step(*module);
    else if (const auto *answer = has("answer"))
    {
        while (!seam::pending())
        {
            if (left() <= 0)
                throw Fail("no dialog is open");
            std::this_thread::sleep_for(20ms);
        }
        seam::answer(*answer, json);
        frames(2);
    }
    else if (const auto *clip = has("clipboard"))
    {
        const std::lock_guard hold(lock);
        clipboard = text_of(*clip);
    }
    else if (const auto *wait = has("wait"))
        wait_until(*wait, json);
    else if (const auto *expect = has("expect"))
        wait_until(*expect, json);
    else if (const auto *size = has("size"))
    {
        if (!is_point(*size))
            throw Fail("\"size\" is [width, height]");
        const int w = (*size)[0].GetInt(), h = (*size)[1].GetInt();
        on_ui([=] {
            RECT r{0, 0, w, h};
            AdjustWindowRectExForDpi(&r, DWORD(GetWindowLongW(shell, GWL_STYLE)), FALSE,
                                     DWORD(GetWindowLongW(shell, GWL_EXSTYLE)), GetDpiForWindow(shell));
            SetWindowPos(shell, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        });
        frames(3);
        const auto now = look().size;
        put(json, "size", rect_json({{0, 0}, now}, json), json);
    }
    else if (const auto *scale = has("text_scale"))
    {
        if (!scale->IsNumber() || scale->GetDouble() <= 0)
            throw Fail("\"text_scale\" is a number, 1 is the normal size");
        on_ui([by = float(scale->GetDouble())] {
            static const float normal = ImGui::GetStyle().FontSizeBase;
            ImGui::GetStyle().FontSizeBase = normal * by;
            ui::apply_style_metrics(ImGui::GetStyle());
        });
        frames(3);
    }
    else if (has("list"))
    {
        const auto s = look();
        const auto &spec = *has("list");
        if (spec.IsObject() && spec.MemberCount())
        {
            Value list(rapidjson::kArrayType);
            for (const auto &i : matches(spec, s, false))
                list.PushBack(item_json(i, s, json), json.GetAllocator());
            put(json, "widgets", std::move(list), json);
        }
        else
            screen_json(json, s, json, true);
    }
    else if (has("dialogs"))
    {
        Value v2, o;
        seam::describe(v2, json);
        seam::opened(o, json);
        put(json, "dialogs", std::move(v2), json);
        put(json, "opened", std::move(o), json);
    }
    else if (has("file_calls"))
        tell_file_calls(json, json);
    else if (has("threads"))
        tell_threads(json, json);
    else if (const auto *picture = has("picture"))
    {
        const fs::path path = wide(text_of(*picture));
        on_ui([path] { take_picture(path); });
    }
    else if (has("close"))
        PostMessageW(shell, WM_CLOSE, 0, 0);
    else if (has("ready"))
        frames(3);
    else
        throw Fail("no known action in this step: " + json_line(step));
}

// ============================================================================================ what holds the window
// While no frame comes the stack of the window's thread is taken again and again. A step says how long the window stood
// still and in which functions, so a slow page names its cause.
constexpr auto kStall = 250ms, kLook = 20ms;
struct Stall
{
    double ms = 0;
    unsigned samples = 0;
    std::map<DWORD64, unsigned> functions; // samples with this function in the stack
    std::vector<DWORD64> last;             // the stack of the last sample
};
std::mutex stall_lock; // also: 1 user of dbghelp at a time
std::vector<Stall> stalls;
HANDLE shell_thread = nullptr;

// Where the window thread was seen waiting for a file or folder, by RUT's own functions, since the last file_calls step.
std::map<std::vector<DWORD64>, unsigned> file_waits; // stall_lock held
std::atomic<bool> watch_files{false};
bool waits_for_file(const std::vector<DWORD64> &pcs)
{
    // The system call is the innermost function; its name tells what it waits for.
    static std::map<DWORD64, bool> known;
    if (pcs.empty())
        return false;
    const auto [it, fresh] = known.try_emplace(pcs.front(), false);
    if (fresh)
    {
        const auto name = stack_sample::place(pcs.front()).name;
        for (const auto *part : {"File", "Directory", "Section"})
            it->second |= (name.starts_with("Zw") || name.starts_with("Nt")) && name.find(part) != std::string::npos;
    }
    return it->second;
}
void watch_window()
{
    std::vector<DWORD64> pcs;
    std::map<DWORD64, unsigned> seen;
    auto since = Clock::now();
    unsigned long long frame = 0;
    unsigned samples = 0;
    const auto end = [&] {
        const auto length = Clock::now() - since;
        if (samples && length >= kStall)
        {
            const std::lock_guard hold(stall_lock);
            stack_sample::load_names();
            Stall s;
            s.ms = std::chrono::duration<double, std::milli>(length).count();
            s.samples = samples;
            std::map<DWORD64, unsigned> by_function;
            for (const auto &[pc, n] : seen)
                by_function[stack_sample::place(pc).function] += n;
            s.functions = std::move(by_function);
            s.last = pcs;
            stalls.push_back(std::move(s));
        }
        seen.clear();
        samples = 0;
        since = Clock::now();
    };
    for (;;)
    {
        std::this_thread::sleep_for(watch_files ? std::chrono::milliseconds(1) : kLook);
        if (watch_files)
        {
            stack_sample::take(shell_thread, pcs);
            const std::lock_guard hold(stall_lock);
            if (waits_for_file(pcs))
                ++file_waits[pcs];
        }
        unsigned long long now;
        {
            const std::lock_guard hold(lock);
            now = frames_drawn;
        }
        // A window that waits for a person's answer or is minimised does not stand still.
        if (now != frame || dialog_blocks() || IsIconic(shell))
        {
            end();
            frame = now;
            continue;
        }
        if (Clock::now() - since < 3 * kLook)
            continue;
        stack_sample::take(shell_thread, pcs);
        ++samples;
        for (std::size_t i = 0; i < pcs.size(); ++i)
            if (std::find(pcs.begin(), pcs.begin() + std::ptrdiff_t(i), pcs[i]) == pcs.begin() + std::ptrdiff_t(i))
                ++seen[pcs[i]];
    }
}
std::string shown_place(DWORD64 pc)
{
    const auto p = stack_sample::place(pc);
    return p.ours ? p.name : p.module + ": " + p.name;
}
void tell_stalls(Value &to, Json &json)
{
    const std::lock_guard hold(stall_lock);
    if (stalls.empty())
        return;
    Value list(rapidjson::kArrayType);
    for (const auto &s : stalls)
    {
        Value row(rapidjson::kObjectType), stack(rapidjson::kArrayType), held(rapidjson::kArrayType);
        put(row, "ms", Value(std::int64_t(s.ms)), json);
        std::vector<std::pair<unsigned, DWORD64>> most;
        for (const auto &[f, n] : s.functions)
            most.push_back({n, f});
        std::sort(most.rbegin(), most.rend());
        for (const auto &[n, f] : most)
            if (n * 10 >= s.samples) // functions with a tenth of the time or more
                held.PushBack(json_text(std::to_string(n * 100 / s.samples) + "% " + shown_place(f), json),
                              json.GetAllocator());
        for (const auto pc : s.last)
            stack.PushBack(json_text(shown_place(pc), json), json.GetAllocator());
        put(row, "held_by", std::move(held), json);
        put(row, "last_stack", std::move(stack), json);
        list.PushBack(row, json.GetAllocator());
    }
    put(to, "stalls", std::move(list), json);
    stalls.clear();
}
// Every thread of RUT, counted by the code it runs.
void tell_file_calls(Value &to, Json &json)
{
    const std::lock_guard hold(stall_lock);
    if (!watch_files)
        stack_sample::load_names();
    watch_files = true;
    std::map<std::string, unsigned> by_code;
    for (const auto &[pcs, n] : file_waits)
    {
        std::string ours;
        int named = 0;
        for (const auto pc : pcs)
            if (const auto p = stack_sample::place(pc); p.ours && !p.name.starts_with("std::") &&
                                                        !p.name.starts_with("__std") && named++ < 5)
                ours += (ours.empty() ? "" : " < ") + p.name;
        by_code[ours] += n;
    }
    file_waits.clear();
    Value by(rapidjson::kObjectType);
    for (const auto &[what, n] : by_code)
        by.AddMember(Value(what.c_str(), json.GetAllocator()), Value(n), json.GetAllocator());
    put(to, "file_calls_ms", std::move(by), json);
}
void tell_threads(Value &to, Json &json)
{
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (all == INVALID_HANDLE_VALUE)
        throw Fail("the threads can't be listed");
    std::map<std::string, int> groups;
    int count = 0;
    THREADENTRY32 t{sizeof t};
    const std::lock_guard hold(stall_lock);
    stack_sample::load_names();
    std::vector<DWORD64> pcs;
    for (BOOL more = Thread32First(all, &t); more; more = Thread32Next(all, &t))
    {
        if (t.th32OwnerProcessID != GetCurrentProcessId())
            continue;
        ++count;
        if (t.th32ThreadID == GetCurrentThreadId())
            continue;
        const HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                                    t.th32ThreadID);
        if (!h)
            continue;
        stack_sample::take(h, pcs);
        CloseHandle(h);
        std::string ours, other;
        int named = 0;
        for (const auto pc : pcs)
        {
            const auto p = stack_sample::place(pc);
            if (p.ours && named++ < 4)
                ours += (ours.empty() ? "" : " < ") + p.name;
            else if (!p.ours && p.module != "ntdll.dll" && p.module != "KERNEL32.DLL" && p.module != "KERNELBASE.dll")
                other = p.module;
        }
        ++groups[!ours.empty() ? ours : !other.empty() ? other : "Windows"];
    }
    CloseHandle(all);
    Value by(rapidjson::kObjectType);
    for (const auto &[what, n] : groups)
        by.AddMember(Value(what.c_str(), json.GetAllocator()), Value(n), json.GetAllocator()); // put() keeps only the pointer
    put(to, "threads", Value(count), json);
    put(to, "threads_by_code", std::move(by), json);
}

// ============================================================================================ the line to ui-drive
std::string handle(const std::string &line)
{
    Json step;
    step.Parse<rapidjson::kParseValidateEncodingFlag>(line.data(), line.size());
    Json json;
    json.SetObject();
    std::string error;
    if (step.HasParseError() || !step.IsObject())
        error = "the step is no JSON object";
    else
    {
        deadline = Clock::now() + std::chrono::milliseconds(std::int64_t(number_at(step, "timeout", 5) * 1000));
        try
        {
            do_step(step, json);
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
    }
    if (!error.empty())
    {
        put(json, "error", error, json);
        // What a person would see now
        Value screen(rapidjson::kObjectType);
        Value dialogs;
        seam::describe(dialogs, json);
        put(screen, "dialogs", std::move(dialogs), json);
        if (!dialog_blocks())
            try
            {
                deadline = Clock::now();
                screen_json(screen, look(), json, false);
            }
            catch (const std::exception &e)
            {
                put(screen, "error", e.what(), json);
            }
        put(json, "screen", std::move(screen), json);
    }
    tell_stalls(json, json);
    return json_line(json);
}
void serve(std::wstring name)
{
    for (;;)
    {
        const HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            std::this_thread::sleep_for(50ms);
            continue;
        }
        std::string buffer;
        char part[4096];
        DWORD got = 0;
        while (ReadFile(pipe, part, sizeof part, &got, nullptr) && got)
        {
            buffer.append(part, got);
            for (auto end = buffer.find('\n'); end != std::string::npos; end = buffer.find('\n'))
            {
                const std::string reply = handle(buffer.substr(0, end)) + '\n';
                buffer.erase(0, end + 1);
                for (std::size_t sent = 0; sent < reply.size();)
                {
                    DWORD n = 0;
                    if (!WriteFile(pipe, reply.data() + sent, DWORD(reply.size() - sent), &n, nullptr))
                        break;
                    sent += n;
                }
            }
        }
        CloseHandle(pipe);
    }
}
std::wstring variable(const wchar_t *name)
{
    std::wstring value(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    value.resize(value.empty() ? 0 : GetEnvironmentVariableW(name, value.data(), DWORD(value.size())));
    return value;
}
} // namespace

bool active() noexcept
{
    return running.load(std::memory_order_relaxed);
}
void begin()
{
    if (variable(kPipeVariable).empty())
        return;
    seam::install();
    running = true;
}
void attach(HWND__ *window, IDropTarget *drop, std::function<void(const fs::path &)> picture)
{
    if (!active())
        return;
    if (const auto folder = _wgetenv(L"RUT_WORKSPACE"); folder && *folder)
        crash_trace::write_to(fs::path(folder) / "crash.txt");
    shell = window;
    drop_target = drop;
    take_picture = std::move(picture);
    seam::window(window);
    RECT r{};
    GetClientRect(window, &r);
    POINT middle{r.right / 2, r.bottom / 2};
    ClientToScreen(window, &middle);
    seam::pointer(middle);
    SetFocus(window);
    seam::mute();
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
    ui::tutorial::g_observer = &observer;
    auto &platform = ImGui::GetPlatformIO();
    platform.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
        static std::string copy;
        const std::lock_guard hold(lock);
        copy = clipboard;
        return copy.c_str();
    };
    platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
        const std::lock_guard hold(lock);
        clipboard = text ? text : "";
    };
    if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &shell_thread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS))
        std::thread(watch_window).detach();
    const bool editor = !variable(L"RSR_EDITOR_PARENT").empty();
    std::thread(serve, pipe_name(variable(kPipeVariable), editor)).detach();
}
void frame_begin()
{
    if (!active())
        return;
    recording.clear();
    recorded.clear();
    marked.clear();
    states.clear();
    last_item = -1;
}
void frame_end()
{
    if (!active() || !shell)
        return;
    std::vector<std::shared_ptr<Call>> now;
    {
        const std::lock_guard hold(lock);
        ++frames_drawn;
        now.swap(calls);
    }
    moved.notify_all();
    for (const auto &call : now)
    {
        {
            const std::lock_guard hold(lock);
            if (call->dropped)
                continue;
        }
        std::exception_ptr error;
        try
        {
            call->work();
        }
        catch (...)
        {
            error = std::current_exception();
        }
        const std::lock_guard hold(lock);
        call->error = error;
        call->done = true;
    }
    moved.notify_all();
}
void hint(const char *text)
{
    if (last_item >= 0 && text && *text && GImGui->LastItemData.ID &&
        recording[std::size_t(last_item)].id == GImGui->LastItemData.ID)
        recording[std::size_t(last_item)].hint = text;
}
} // namespace rsr::ui_drive

// ---- Dear ImGui tells every widget it lays out, also those out of view (IMGUI_ENABLE_TEST_ENGINE). It asks only while
// ui_drive::attach has switched TestEngineHookItems on.
void ImGuiTestEngineHook_ItemAdd(ImGuiContext *ctx, ImGuiID id, const ImRect &bb, const ImGuiLastItemData *data)
{
    using namespace rsr::ui_drive;
    const ImGuiWindow *w = ctx->CurrentWindow;
    if (!w || w->Hidden || !active())
        return;
    const auto [it, fresh] = recorded.try_emplace(id, int(recording.size()));
    // 2 widgets of a window can share an ID by mistake: both are on screen.
    if (!fresh && !recording[std::size_t(it->second)].rect.Overlaps(data ? data->Rect : bb))
        it->second = int(recording.size());
    if (std::size_t(it->second) == recording.size())
        recording.emplace_back();
    auto &item = recording[std::size_t(it->second)];
    item.id = id;
    item.rect = data ? data->Rect : bb;
    item.clip = w->ClipRect;
    item.window = w->ID;
    item.root = root_of(w);
    item.disabled = ((data ? data->ItemFlags : ctx->CurrentItemFlags) & ImGuiItemFlags_Disabled) != 0;
    last_item = it->second;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext *, ImGuiID id, const char *label, ImGuiItemStatusFlags flags)
{
    using namespace rsr::ui_drive;
    const auto it = recorded.find(id);
    if (it == recorded.end())
        return;
    auto &item = recording[std::size_t(it->second)];
    item.label = label ? label : "";
    item.status = flags;
}
void ImGuiTestEngineHook_Log(ImGuiContext *, const char *, ...)
{
}
const char *ImGuiTestEngine_FindItemDebugLabel(ImGuiContext *, ImGuiID id)
{
    const auto it = rsr::ui_drive::recorded.find(id);
    return it == rsr::ui_drive::recorded.end() ? nullptr
                                                : rsr::ui_drive::recording[std::size_t(it->second)].label.c_str();
}
