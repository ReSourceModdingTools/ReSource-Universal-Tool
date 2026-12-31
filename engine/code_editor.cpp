#include "engine/code_editor.hpp"
#include "engine/ui_kit.hpp"
#include "foundation/text.hpp"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace rsr
{
namespace
{
std::wstring wide_code(std::string_view s)
{
    if (s.empty())
        return {};
    auto n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}
void code_cache(CodeCache &c, std::string_view text, TextSyntax syntax)
{
    if (c.source == text && c.syntax == syntax && !c.lines.empty())
        return;
    c.source = text;
    c.syntax = syntax;
    c.lines = {0};
    for (std::size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n')
            c.lines.push_back(i + 1);
    c.spans.clear();
    try
    {
        auto w = wide_code(text);
        std::vector<std::size_t> map;
        map.reserve(w.size() + 1);
        for (std::size_t i = 0; i < text.size();)
        {
            auto ch = static_cast<unsigned char>(text[i]);
            auto n = ch < 128 ? 1u : ch < 224 ? 2u : ch < 240 ? 3u : 4u;
            map.push_back(i);
            if (n == 4)
                map.push_back(i);
            i += n;
        }
        map.push_back(text.size());
        for (const auto &t : highlight_text(w, syntax))
        {
            ImU32 rgb = IM_COL32(184, 193, 217, 255);
            switch (t.kind)
            {
            case TextKind::comment:
                rgb = IM_COL32(119, 137, 150, 255);
                break;
            case TextKind::keyword:
                rgb = IM_COL32(198, 146, 230, 255);
                break;
            case TextKind::type:
                rgb = IM_COL32(97, 193, 218, 255);
                break;
            case TextKind::number:
            case TextKind::literal:
                rgb = IM_COL32(230, 186, 122, 255);
                break;
            case TextKind::function:
            case TextKind::property:
                rgb = IM_COL32(132, 185, 246, 255);
                break;
            default:
                rgb = IM_COL32(160, 198, 155, 255);
                break;
            }
            if (t.end < map.size())
                c.spans.push_back({map[t.begin], map[t.end], rgb});
        }
    }
    catch (...)
    {
    }
}
int code_navigation(ImGuiInputTextCallbackData *data)
{
    auto &e = *static_cast<CodeEditor *>(data->UserData);
    auto &a = e.assisting;
    if (a.move) // the arrow keys belong to the open list, so the cursor stays
        data->CursorPos = data->SelectionStart = data->SelectionEnd =
            int(std::min<std::size_t>(e.cursor, data->BufTextLen));
    if (a.apply >= 0)
    {
        if (a.apply < int(a.items.size()) && a.first <= a.last && a.last <= std::size_t(data->BufTextLen))
        {
            const auto &insert = a.items[a.apply].insert;
            data->DeleteChars(int(a.first), int(a.last - a.first));
            data->InsertChars(int(a.first), insert.c_str());
            data->CursorPos = data->SelectionStart = data->SelectionEnd = int(a.first + insert.size());
            a.applied = true;
        }
        a.apply = -1;
        a.open = false;
    }
    if (e.goto_offset != SIZE_MAX)
    {
        data->CursorPos = int(std::min<std::size_t>(e.goto_offset, data->BufTextLen));
        data->SelectionStart = data->CursorPos;
        data->SelectionEnd = int(std::min<std::size_t>(e.goto_offset + e.goto_length, data->BufTextLen));
        e.goto_offset = SIZE_MAX;
    }
    e.cursor = std::size_t(data->CursorPos);
    e.selection_first = std::size_t(std::min(data->SelectionStart, data->SelectionEnd));
    e.selection_last = std::size_t(std::max(data->SelectionStart, data->SelectionEnd));
    return 0;
}
// Keys of the open list. They are locked for this frame, so the text field does not see them.
void assist_keys(CodeAssistState &a)
{
    const auto owner = ImGui::GetID("##assist-keys");
    const auto pressed = [&](ImGuiKey key) {
        ImGui::SetKeyOwner(key, owner, ImGuiInputFlags_LockThisFrame);
        return ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, owner);
    };
    const int count = int(a.items.size());
    if (pressed(ImGuiKey_DownArrow))
        a.move = 1;
    if (pressed(ImGuiKey_UpArrow))
        a.move = -1;
    if (a.move)
    {
        a.selected = (a.selected + a.move + count) % count;
        a.moved = a.scroll = true;
    }
    // Enter stays a line break until a row was chosen with the arrows.
    if (pressed(ImGuiKey_Tab) || (a.moved && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))))
        a.apply = a.selected;
    if (pressed(ImGuiKey_Escape))
        a.open = false;
}
void assist_list(CodeEditor &e, ImVec2 cursor, float lineheight)
{
    auto &a = e.assisting;
    const auto &style = ImGui::GetStyle();
    const auto *view = ImGui::GetWindowViewport();
    const ImVec2 low = view->WorkPos, high = view->WorkPos + view->WorkSize;
    const float gap = style.ItemSpacing.x * 2;
    // As tall as the rows need, up to half of the larger space below or above the line.
    const float below = high.y - cursor.y - lineheight, above = cursor.y - low.y;
    const float want = lineheight * float(a.items.size()) + style.WindowPadding.y * 2;
    const bool under = want <= below || below >= above;
    const float height = std::min(want, (under ? below : above) * .5f);
    const float width = (high.x - low.x) * .5f;
    const float x = std::max(low.x, std::min(cursor.x, high.x - width));
    ImGui::SetNextWindowPos({x, under ? cursor.y + lineheight : cursor.y - height});
    ImGui::SetNextWindowSize({width, height});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    if (ImGui::Begin("##code-assist", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_Tooltip))
    {
        if (a.scroll)
        {
            const float top = lineheight * float(a.selected), seen = ImGui::GetScrollY(),
                        room = ImGui::GetWindowHeight() - style.WindowPadding.y * 2;
            if (top < seen)
                ImGui::SetScrollY(top);
            else if (top + lineheight > seen + room)
                ImGui::SetScrollY(top + lineheight - room);
            a.scroll = false;
        }
        auto *draw = ImGui::GetWindowDrawList();
        ImGuiListClipper clip;
        clip.Begin(int(a.items.size()), lineheight);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &item = a.items[std::size_t(i)];
                const auto at = ImGui::GetCursorScreenPos();
                const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), lineheight};
                ImGui::Dummy(size); // never takes the keyboard from the text
                const bool hot = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, at + size);
                if (i == a.selected || hot)
                    draw->AddRectFilled(at, at + size,
                                        ImGui::GetColorU32(i == a.selected ? ImGuiCol_Header : ImGuiCol_HeaderHovered));
                if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    a.apply = i;
                rsr::ui::text_fit(draw, at, at.x + size.x, item.color ? item.color : ImGui::GetColorU32(ImGuiCol_Text),
                                  item.label.c_str());
                const auto detail = e.assist->detail(item);
                rsr::ui::text_fit(draw, {at.x + ImGui::CalcTextSize(item.label.c_str()).x + gap, at.y}, at.x + size.x,
                                  ImGui::GetColorU32(ImGuiCol_TextDisabled), detail.c_str());
            }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}
}

bool code_editor(CodeEditor &e, ImFont *mono, std::string &text, bool editable)
{
    const auto gutter = 48.f;
    auto size = ImGui::GetContentRegionAvail();
    size.x = std::max(60.f, size.x - gutter);
    size.y = std::max(70.f, size.y);
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(origin + ImVec2(gutter, 0));
    ImGui::PushFont(mono);
    const auto id = ImGui::GetID("##source");
    const auto lineheight = ImGui::GetTextLineHeight();
    auto &a = e.assisting;
    const float strip = e.assist ? lineheight + ImGui::GetStyle().FramePadding.y * 2 : 0;
    size.y = std::max(70.f, size.y - strip);
    code_cache(e.cache, text, e.syntax);
    if (e.reload)
    {
        a.open = false;
        a.signature_at = a.hover_at = SIZE_MAX;
        if (auto *state = ImGui::GetInputTextState(id))
            state->ReloadUserBufAndKeepSelection();
        e.reload = false;
    }
    a.move = 0;
    a.applied = false;
    const bool listing = e.assist && editable && a.open && !a.items.empty() && ImGui::GetActiveID() == id;
    if (listing)
        assist_keys(a);
    if ((e.goto_offset != SIZE_MAX && e.focus) || (a.apply >= 0 && ImGui::GetActiveID() != id))
        ImGui::SetKeyboardFocusHere();
    // The coloured text goes into this window's draw list, and ImGui draws a child window after its parent. The input's
    // own background would cover the text whenever nothing was drawn in this window before, so it is drawn here.
    ImGui::GetWindowDrawList()->AddRectFilled(origin + ImVec2(gutter, 0), origin + ImVec2(gutter, 0) + size,
                                              ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
    // Escape would revert everything typed since the field was focused; keep the edits and only leave the field.
    std::string kept;
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (escape)
        kept = text;
    bool changed = ImGui::InputTextMultiline("##source", &text, size,
                                             ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackAlways |
                                                 (editable ? 0 : ImGuiInputTextFlags_ReadOnly),
                                             code_navigation, &e);
    ImGui::PopStyleColor(2);
    if (escape && text != kept)
    {
        text = std::move(kept);
        changed = false;
    }
    code_cache(e.cache, text, e.syntax);
    if (e.assist)
    {
        if (changed && editable && !a.applied)
        {
            a.items = e.assist->complete(text, e.cursor, a.first);
            a.last = e.cursor;
            a.open = !a.items.empty();
            a.selected = 0;
            a.moved = false;
            a.scroll = true;
        }
        else if (a.apply < 0 && e.cursor != a.last)
            a.open = false;
        if (changed || a.signature_at != e.cursor)
        {
            a.mark_first = a.mark_last = 0;
            a.signature = e.assist->signature(text, e.cursor, a.mark_first, a.mark_last);
            a.signature_at = e.cursor;
            a.hover_at = SIZE_MAX;
        }
    }
    const auto &cache = e.cache;
    auto *input = ImGui::GetInputTextState(id);
    ImVec2 scroll{};
    if (input)
        scroll = input->Scroll;
    else
        for (auto *w : ImGui::GetCurrentContext()->Windows)
            if (w->ChildId == id)
            {
                scroll = w->Scroll;
                break;
            }
    const auto base = origin + ImVec2(gutter, 0) + ImGui::GetStyle().FramePadding - scroll;
    const auto first = std::size_t(std::max(0.f, scroll.y / lineheight));
    const auto last = std::min(cache.lines.size(), first + std::size_t(size.y / lineheight) + 3);
    auto *draw = ImGui::GetWindowDrawList();
    auto line_of = [&](std::size_t at) {
        return std::size_t(std::upper_bound(cache.lines.begin(), cache.lines.end(), at) - cache.lines.begin() - 1);
    };
    auto width_to = [&](std::size_t begin, std::size_t at) {
        return ImGui::CalcTextSize(text.data() + begin, text.data() + at).x;
    };
    draw->PushClipRect(origin, origin + ImVec2(gutter - 5, size.y), true);
    for (auto line = first; line < last; ++line)
    {
        auto number = std::to_string(line + 1);
        auto width = ImGui::CalcTextSize(number.c_str()).x;
        ImU32 colour = IM_COL32(109, 119, 145, 255);
        for (const auto &m : e.line_marks)
            if (m.line == line)
            {
                colour = m.color;
                draw->AddRectFilled({origin.x + 1, base.y + lineheight * float(line)},
                                    {origin.x + 4, base.y + lineheight * float(line + 1)}, m.color);
            }
        draw->AddText({origin.x + gutter - 12 - width, base.y + lineheight * float(line)}, colour, number.c_str());
    }
    draw->PopClipRect();
    draw->PushClipRect(origin + ImVec2(gutter + ImGui::GetStyle().FramePadding.x, 0),
                       origin + ImVec2(gutter + size.x - 14, size.y - 10), true);
    for (const auto &m : e.line_marks)
        if (m.line >= first && m.line < last)
            draw->AddRectFilled({origin.x + gutter, base.y + lineheight * float(m.line)},
                                {origin.x + gutter + size.x, base.y + lineheight * float(m.line + 1)},
                                (m.color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 36));
    for (const auto &m : e.marks)
    {
        if (m.last <= m.first || m.first >= text.size())
            continue;
        const auto end = std::min(m.last, text.size());
        for (auto line = std::max(first, line_of(m.first)); line < last && cache.lines[line] < end; ++line)
        {
            const auto begin = cache.lines[line],
                       stop = line + 1 < cache.lines.size() ? cache.lines[line + 1] - 1 : text.size();
            const auto x = std::max(begin, m.first), y = std::min(stop, end);
            if (y < x)
                continue;
            draw->AddRectFilled({base.x + width_to(begin, x), base.y + lineheight * float(line)},
                                {base.x + width_to(begin, y) + (y == stop && end > stop ? 4.f : 0.f),
                                 base.y + lineheight * float(line + 1)},
                                m.fill);
        }
    }
    for (auto line = first; line < last; ++line)
    {
        auto begin = cache.lines[line], end = line + 1 < cache.lines.size() ? cache.lines[line + 1] - 1 : text.size();
        if (end > begin && text[end - 1] == '\r')
            --end;
        auto cursor = begin;
        auto it = std::lower_bound(cache.spans.begin(), cache.spans.end(), begin,
                                   [](const CodeSpan &s, std::size_t x) { return s.last <= x; });
        // segments are emitted left to right, so the pen advances instead of re-measuring from the line start
        std::size_t pen_at = begin;
        float pen = 0;
        auto emit = [&](std::size_t x, std::size_t y, ImU32 col) {
            if (y <= x)
                return;
            pen += width_to(pen_at, x);
            const float width = width_to(x, y);
            draw->AddText({base.x + pen, base.y + float(line) * lineheight}, col, text.data() + x, text.data() + y);
            pen += width;
            pen_at = y;
        };
        for (; it != cache.spans.end() && it->first < end; ++it)
        {
            // overlapping spans never redraw text already drawn
            auto x = std::max({begin, it->first, cursor}), y = std::min(end, it->last);
            emit(cursor, x, ImGui::GetColorU32(ImGuiCol_Text));
            emit(x, y, it->color);
            cursor = std::max(cursor, y);
        }
        emit(cursor, end, ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (input && ImGui::IsItemActive() && std::fmod(input->CursorAnim, 1.2f) < .8f)
    {
        auto at = std::min<std::size_t>(std::max(0, input->GetCursorPos()), text.size());
        auto line = line_of(at);
        auto x = base.x + width_to(cache.lines[line], at);
        auto y = base.y + float(line) * lineheight;
        draw->AddLine({x, y}, {x, y + lineheight}, IM_COL32(220, 228, 244, 255));
    }
    draw->PopClipRect();
    if (e.assist)
    {
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
        if (!a.signature.empty())
        {
            const auto &s = a.signature;
            const auto last_mark = std::min(a.mark_last, s.size()), first_mark = std::min(a.mark_first, last_mark);
            const auto wide = [&](std::size_t n) { return ImGui::CalcTextSize(s.data(), s.data() + n).x; };
            const ImVec2 low = origin + ImVec2(gutter + ImGui::GetStyle().FramePadding.x, size.y),
                         high = origin + ImVec2(gutter + size.x, size.y + strip);
            // A long signature moves left just enough to show the current argument.
            const float shift = std::min(0.f, high.x - low.x - wide(last_mark));
            const float y = low.y + ImGui::GetStyle().FramePadding.y;
            const auto dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            draw->PushClipRect(low, high, true);
            draw->AddText({low.x + shift, y}, dim, s.data(), s.data() + first_mark);
            draw->AddText({low.x + shift + wide(first_mark), y}, ImGui::GetColorU32(ImGuiCol_Text), s.data() + first_mark,
                          s.data() + last_mark);
            draw->AddText({low.x + shift + wide(last_mark), y}, dim, s.data() + last_mark, s.data() + s.size());
            draw->PopClipRect();
        }
        if (listing && a.open)
        {
            const auto at = std::min(a.first, text.size());
            const auto line = line_of(at);
            assist_list(e, {base.x + width_to(cache.lines[line], at), base.y + float(line) * lineheight}, lineheight);
        }
        else if (const auto mouse = ImGui::GetMousePos(); hovered && mouse.x >= base.x && mouse.y >= base.y)
        {
            const auto line = std::size_t((mouse.y - base.y) / lineheight);
            std::size_t found = SIZE_MAX;
            if (line < cache.lines.size())
            {
                const auto stop = line + 1 < cache.lines.size() ? cache.lines[line + 1] - 1 : text.size();
                float pen = base.x;
                for (auto at = cache.lines[line]; at < stop && found == SIZE_MAX;)
                {
                    auto next = at + 1;
                    while (next < stop && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80)
                        ++next;
                    pen += width_to(at, next);
                    if (mouse.x < pen)
                        found = at;
                    at = next;
                }
            }
            if (found != a.hover_at)
            {
                a.hover_at = found;
                a.hover = found == SIZE_MAX ? std::string() : e.assist->hover(text, found);
            }
            if (found != SIZE_MAX && !a.hover.empty())
            {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetWindowViewport()->WorkSize.x * .5f);
                ImGui::TextUnformatted(a.hover.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
    }
    ImGui::PopFont();
    return changed;
}
}
