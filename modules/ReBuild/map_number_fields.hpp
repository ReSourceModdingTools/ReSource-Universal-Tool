#pragma once
// Number boxes, sliders and checkboxes of the map editor. Code in rsr::map and the map editor that calls
// ImGui::DragFloat, ImGui::SliderInt, ImGui::Checkbox and so on gets these versions: same signatures, same IDs and the
// same IsItemDeactivatedAfterEdit contract as ImGui, every other ImGui name is ImGui's own.
// Number boxes take text on a single click (a drag still scrubs) and step with the mouse wheel. Sliders carry a number
// box where the row has room for one. Checkboxes are small and centred on their text line.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <imgui.h>
#include <imgui_internal.h>
#include "engine/ui_kit.hpp"

namespace rsr::map
{
namespace number_fields
{
inline bool whole_type(ImGuiDataType type)
{
    return type != ImGuiDataType_Float && type != ImGuiDataType_Double;
}
inline double read(ImGuiDataType type, const void *p)
{
    switch (type)
    {
    case ImGuiDataType_S8: return *static_cast<const ImS8 *>(p);
    case ImGuiDataType_U8: return *static_cast<const ImU8 *>(p);
    case ImGuiDataType_S16: return *static_cast<const ImS16 *>(p);
    case ImGuiDataType_U16: return *static_cast<const ImU16 *>(p);
    case ImGuiDataType_S32: return *static_cast<const ImS32 *>(p);
    case ImGuiDataType_U32: return *static_cast<const ImU32 *>(p);
    case ImGuiDataType_S64: return double(*static_cast<const ImS64 *>(p));
    case ImGuiDataType_U64: return double(*static_cast<const ImU64 *>(p));
    case ImGuiDataType_Float: return *static_cast<const float *>(p);
    case ImGuiDataType_Double: return *static_cast<const double *>(p);
    default: return 0;
    }
}
// v is a positive step; it is held to what the type can store.
inline void write_step(ImGuiDataType type, void *p, double v)
{
    switch (type)
    {
    case ImGuiDataType_S8: *static_cast<ImS8 *>(p) = ImS8(std::min(v, 127.)); break;
    case ImGuiDataType_U8: *static_cast<ImU8 *>(p) = ImU8(std::min(v, 255.)); break;
    case ImGuiDataType_S16: *static_cast<ImS16 *>(p) = ImS16(std::min(v, 32767.)); break;
    case ImGuiDataType_U16: *static_cast<ImU16 *>(p) = ImU16(std::min(v, 65535.)); break;
    case ImGuiDataType_S32: *static_cast<ImS32 *>(p) = ImS32(std::min(v, 2147483647.)); break;
    case ImGuiDataType_U32: *static_cast<ImU32 *>(p) = ImU32(std::min(v, 4294967295.)); break;
    case ImGuiDataType_S64: *static_cast<ImS64 *>(p) = ImS64(std::min(v, 9e18)); break;
    case ImGuiDataType_U64: *static_cast<ImU64 *>(p) = ImU64(std::min(v, 9e18)); break;
    case ImGuiDataType_Float: *static_cast<float *>(p) = float(v); break;
    case ImGuiDataType_Double: *static_cast<double *>(p) = v; break;
    default: break;
    }
}
// The smallest change the format shows.
inline double precision(ImGuiDataType type, const char *format)
{
    if (whole_type(type))
        return 1;
    const int digits = ImParseFormatPrecision(format ? format : ::ImGui::DataTypeGetInfo(type)->PrintFmt, 3);
    return std::pow(10., -double(digits < 0 ? 3 : digits));
}
// Wheel step of a box whose caller names none: whole steps, or the digit after the leading one of a fraction.
inline double natural_step(ImGuiDataType type, const void *data, const char *format)
{
    const double v = std::abs(read(type, data)), least = precision(type, format);
    if (whole_type(type) || !std::isfinite(v) || v == std::floor(v))
        return std::max(1., least);
    return std::clamp(std::pow(10., std::floor(std::log10(v)) - 1), least, std::max(1., least));
}
inline void outline(const ImRect &r, bool active, bool hovered)
{
    const ImU32 color = active    ? ::ImGui::GetColorU32(ImGuiCol_CheckMark)
                        : hovered ? ::ImGui::GetColorU32(ImGuiCol_TextDisabled)
                                  : ::ImGui::GetColorU32(ImGuiCol_Border);
    ::ImGui::GetWindowDrawList()->AddRect(r.Min, r.Max, color, ::ImGui::GetStyle().FrameRounding);
}
// Steps the value of the last item with the wheel while the mouse rests on it. A pane that is being scrolled past the
// box keeps the wheel, and nothing steps while any field is typed into or dragged. Shift steps 10 times as far. The
// edit is reported like a finished drag, so callers that commit on IsItemDeactivatedAfterEdit do.
inline bool wheel(ImGuiID id, ImGuiDataType type, void *data, double step, const void *low, const void *high)
{
    ImGuiContext &g = *::ImGui::GetCurrentContext();
    if (!id || g.ActiveId || g.WheelingWindow || (g.LastItemData.ItemFlags & ImGuiItemFlags_ReadOnly) ||
        !::ImGui::IsItemHovered())
        return false;
    ::ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, id);
    static ImGuiID owner = 0;
    static float turned = 0; // touch pads send parts of a notch
    if (owner != id)
    {
        owner = id;
        turned = 0;
    }
    if (g.IO.MouseWheel == 0 || g.IO.KeyCtrl || g.DeactivatedItemData.ID)
        return false;
    turned += g.IO.MouseWheel;
    const float notches = std::trunc(turned);
    if (notches == 0)
        return false;
    turned -= notches;
    ImGuiDataTypeStorage before{}, by{};
    const std::size_t bytes = ::ImGui::DataTypeGetInfo(type)->Size;
    std::memcpy(&before, data, bytes);
    write_step(type, &by, step * std::abs(double(notches)) * (g.IO.KeyShift ? 10 : 1));
    ::ImGui::DataTypeApplyOp(type, notches > 0 ? '+' : '-', data, data, &by);
    // As ImGui's drags: equal bounds mean no bounds.
    if (low && high ? ::ImGui::DataTypeCompare(type, low, high) < 0 : (low || high))
        ::ImGui::DataTypeClamp(type, data, low, high);
    if (std::memcmp(&before, data, bytes) == 0)
        return false;
    ::ImGui::MarkItemEdited(id);
    g.DeactivatedItemData.ID = id;
    g.DeactivatedItemData.ElapseFrame = g.FrameCount;
    g.DeactivatedItemData.HasBeenEditedBefore = g.DeactivatedItemData.IsAlive = true;
    g.LastItemData.StatusFlags |= ImGuiItemStatusFlags_HasDeactivated | ImGuiItemStatusFlags_Deactivated;
    return true;
}
inline bool drag(const char *label, ImGuiDataType type, void *data, float speed, const void *low, const void *high,
                 const char *format, ImGuiSliderFlags flags, double step)
{
    if (::ImGui::GetCurrentWindow()->SkipItems)
        return false;
    ImGuiContext &g = *::ImGui::GetCurrentContext();
    const ImGuiID id = ::ImGui::GetID(label);
    const ImVec2 at = ::ImGui::GetCursorScreenPos();
    const ImRect frame{at, {at.x + ::ImGui::CalcItemWidth(), at.y + ::ImGui::GetFrameHeight()}};
    const bool click_types = g.IO.ConfigDragClickToInputText;
    g.IO.ConfigDragClickToInputText = true;
    bool changed = ::ImGui::DragScalar(label, type, data, speed, low, high, format, flags);
    g.IO.ConfigDragClickToInputText = click_types;
    const bool typing = ::ImGui::TempInputIsActive(id), hovered = ::ImGui::IsItemHovered();
    if (::ImGui::IsItemVisible())
        outline(frame, g.ActiveId == id, hovered);
    if (g.ActiveId == id && !typing && ::ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        ::ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (hovered && !(flags & (ImGuiSliderFlags_NoInput | ImGuiSliderFlags_ReadOnly)))
        ::ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (!(flags & ImGuiSliderFlags_ReadOnly))
        changed |= wheel(id, type, data, step, low, high);
    return changed;
}
// The filled track of a slider. text: the value is drawn on it, for rows without a number box.
inline bool track(const char *label, ImGuiDataType type, void *data, const void *low, const void *high,
                  const char *format, ImGuiSliderFlags flags, float width, bool text, double step)
{
    ImGuiContext &g = *::ImGui::GetCurrentContext();
    ImGuiWindow *window = ::ImGui::GetCurrentWindow();
    const auto &style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 at = window->DC.CursorPos;
    const ImRect bb{at, {at.x + width, at.y + ::ImGui::GetFrameHeight()}};
    const bool inputable = !(flags & ImGuiSliderFlags_NoInput);
    ::ImGui::ItemSize(bb, style.FramePadding.y);
    if (!::ImGui::ItemAdd(bb, id, &bb, inputable ? ImGuiItemFlags_Inputable : 0))
        return false;
    const bool hovered = ::ImGui::ItemHoverable(bb, id, g.LastItemData.ItemFlags);
    bool typing = inputable && ::ImGui::TempInputIsActive(id);
    if (!typing)
    {
        const bool clicked = hovered && ::ImGui::IsMouseClicked(0, ImGuiInputFlags_None, id),
                   activate = clicked || g.NavActivateId == id;
        if (clicked)
            ::ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);
        if (activate && inputable)
            typing = (clicked && (g.IO.KeyCtrl || ::ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) ||
                     (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput));
        if (activate)
            std::memcpy(&g.ActiveIdValueOnActivation, data, ::ImGui::DataTypeGetInfo(type)->Size);
        if (activate && !typing)
        {
            ::ImGui::SetActiveID(id, window);
            ::ImGui::SetFocusID(id, window);
            ::ImGui::FocusWindow(window);
            g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
    }
    if (typing)
    {
        const bool clamp = (flags & ImGuiSliderFlags_ClampOnInput) != 0;
        return ::ImGui::TempInputScalar(bb, id, label, type, data, format, clamp ? low : nullptr,
                                        clamp ? high : nullptr);
    }
    ImRect grab;
    bool changed = ::ImGui::SliderBehavior(bb, id, type, data, low, high, format, flags, &grab);
    if (changed)
        ::ImGui::MarkItemEdited(id);
    const bool active = g.ActiveId == id, shown = grab.Max.x > grab.Min.x;
    auto *d = window->DrawList;
    ::ImGui::RenderNavCursor(bb, id);
    // With a number box beside it the track is a slim bar; the whole row height still takes the mouse.
    const float slim = std::max(2.f, std::round(bb.GetHeight() / 5)), middle = std::round(bb.GetCenter().y);
    const ImRect bar = text ? bb : ImRect{{bb.Min.x, middle - slim / 2}, {bb.Max.x, middle + slim / 2}};
    const float rounding = text ? style.FrameRounding : slim / 2, x = grab.GetCenter().x;
    const ImU32 accent = ::ImGui::GetColorU32(active ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab);
    d->AddRectFilled(bar.Min, bar.Max, ::ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);
    if (shown)
    {
        d->PushClipRect(bar.Min, {x, bar.Max.y}, true);
        d->AddRectFilled(bar.Min, bar.Max, text ? rsr::ui::with_alpha(accent, .45f) : accent, rounding);
        d->PopClipRect();
    }
    if (text)
    {
        outline(bb, active, hovered);
        if (shown)
            d->AddRectFilled({x - slim / 4, bb.Min.y + 1}, {x + slim / 4, bb.Max.y - 1}, accent);
        char value[64];
        const char *end = value + ::ImGui::DataTypeFormatString(value, IM_ARRAYSIZE(value), type, data, format);
        ::ImGui::RenderTextClipped(bb.Min, bb.Max, value, end, nullptr, {.5f, .5f});
    }
    else
    {
        d->AddRect(bar.Min, bar.Max, ::ImGui::GetColorU32(ImGuiCol_Border), rounding);
        if (shown)
            d->AddCircleFilled({x, middle}, slim * (hovered || active ? 1.4f : 1.2f),
                               ::ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (!(flags & ImGuiSliderFlags_ReadOnly))
        changed |= wheel(id, type, data, step, low, high);
    return changed;
}
inline bool slider(const char *label, ImGuiDataType type, void *data, const void *low, const void *high,
                   const char *format, ImGuiSliderFlags flags)
{
    if (::ImGui::GetCurrentWindow()->SkipItems)
        return false;
    ImGuiContext &g = *::ImGui::GetCurrentContext();
    if (!format)
        format = ::ImGui::DataTypeGetInfo(type)->PrintFmt;
    const auto &style = g.Style;
    const float width = ::ImGui::CalcItemWidth(), gap = style.ItemInnerSpacing.x;
    float box = 0;
    char shown[64];
    for (const void *v : {low, high, static_cast<const void *>(data)})
    {
        ::ImGui::DataTypeFormatString(shown, IM_ARRAYSIZE(shown), type, v, format);
        box = std::max(box, ::ImGui::CalcTextSize(shown).x);
    }
    box = std::ceil(box + 2 * style.FramePadding.x);
    const double span = std::abs(read(type, high) - read(type, low)), least = precision(type, format);
    double step = std::isfinite(span) && span > 0 ? std::pow(10., std::round(std::log10(span / 100))) : 1;
    if (flags & ImGuiSliderFlags_Logarithmic) // the range spans decades: step by the value's own size
        step = std::pow(10., std::floor(std::log10(std::max(std::abs(read(type, data)), least))) - 1);
    step = std::max(step, least);
    const bool split = !(flags & (ImGuiSliderFlags_NoInput | ImGuiSliderFlags_ReadOnly)) && width - gap >= box * 2;
    const ImGuiID id = ::ImGui::GetID(label);
    ::ImGui::BeginGroup();
    bool changed = track(label, type, data, low, high, format, flags, split ? width - gap - box : width, !split, step);
    if (split)
    {
        ::ImGui::PushID(label);
        ::ImGui::SameLine(0, gap);
        ::ImGui::SetNextItemWidth(box);
        changed |= drag("##number", type, data, float(std::isfinite(span) ? span / 200 : 1), low, high, format, flags,
                        step);
        ::ImGui::PopID();
    }
    if (const char *end = ::ImGui::FindRenderedTextEnd(label); end != label)
    {
        ::ImGui::SameLine(0, gap);
        ::ImGui::TextUnformatted(label, end);
    }
    ::ImGui::EndGroup();
    if (!g.LastItemData.ID) // the row answers to the slider's ID, as ImGui's does
        g.LastItemData.ID = id;
    return changed;
}
inline bool input(const char *label, ImGuiDataType type, void *data, const void *step, const void *fast,
                  const char *format, ImGuiInputTextFlags flags)
{
    if (::ImGui::GetCurrentWindow()->SkipItems)
        return false;
    ImGuiContext &g = *::ImGui::GetCurrentContext();
    const ImGuiID id = ::ImGui::GetID(label);
    const double by = step ? std::abs(read(type, step)) : natural_step(type, data, format);
    bool changed = ::ImGui::InputScalar(label, type, data, step, fast, format, flags);
    const bool active = ::ImGui::IsItemActive();
    if (::ImGui::IsItemVisible() && !step)
    {
        const ImVec2 at = ::ImGui::GetItemRectMin();
        const float text = ::ImGui::CalcTextSize(label, nullptr, true).x;
        const float right = ::ImGui::GetItemRectMax().x - (text > 0 ? text + g.Style.ItemInnerSpacing.x : 0);
        outline({at, {right, at.y + ::ImGui::GetFrameHeight()}}, active, ::ImGui::IsItemHovered());
    }
    if (!(flags & ImGuiInputTextFlags_ReadOnly) && !active)
        changed |= wheel(id, type, data, by, nullptr, nullptr);
    return changed;
}
// Several boxes in 1 row under 1 label, with ImGui's IDs.
template <class Each> bool row(const char *label, ImGuiDataType type, void *data, int components, Each each)
{
    if (::ImGui::GetCurrentWindow()->SkipItems)
        return false;
    const float gap = ::ImGui::GetStyle().ItemInnerSpacing.x;
    bool changed = false;
    ::ImGui::BeginGroup();
    ::ImGui::PushID(label);
    ::ImGui::PushMultiItemsWidths(components, ::ImGui::CalcItemWidth());
    const std::size_t bytes = ::ImGui::DataTypeGetInfo(type)->Size;
    for (int i = 0; i < components; ++i)
    {
        ::ImGui::PushID(i);
        if (i)
            ::ImGui::SameLine(0, gap);
        changed |= each(static_cast<char *>(data) + bytes * std::size_t(i));
        ::ImGui::PopID();
        ::ImGui::PopItemWidth();
    }
    ::ImGui::PopID();
    if (const char *end = ::ImGui::FindRenderedTextEnd(label); end != label)
    {
        ::ImGui::SameLine(0, gap);
        ::ImGui::TextUnformatted(label, end);
    }
    ::ImGui::EndGroup();
    return changed;
}
} // namespace number_fields

namespace ImGui
{
using namespace ::ImGui;

inline bool DragScalar(const char *label, ImGuiDataType type, void *data, float speed = 1, const void *low = nullptr,
                       const void *high = nullptr, const char *format = nullptr, ImGuiSliderFlags flags = 0)
{
    const double step = speed > 0 ? std::max(double(speed), number_fields::precision(type, format))
                                  : number_fields::natural_step(type, data, format);
    return number_fields::drag(label, type, data, speed, low, high, format, flags, step);
}
inline bool DragScalarN(const char *label, ImGuiDataType type, void *data, int components, float speed = 1,
                        const void *low = nullptr, const void *high = nullptr, const char *format = nullptr,
                        ImGuiSliderFlags flags = 0)
{
    return number_fields::row(label, type, data, components, [&](void *v) {
        return DragScalar("", type, v, speed, low, high, format, flags);
    });
}
inline bool DragFloat(const char *label, float *v, float speed = 1, float low = 0, float high = 0,
                      const char *format = "%.3f", ImGuiSliderFlags flags = 0)
{
    return DragScalar(label, ImGuiDataType_Float, v, speed, &low, &high, format, flags);
}
inline bool DragFloat2(const char *label, float v[2], float speed = 1, float low = 0, float high = 0,
                       const char *format = "%.3f", ImGuiSliderFlags flags = 0)
{
    return DragScalarN(label, ImGuiDataType_Float, v, 2, speed, &low, &high, format, flags);
}
inline bool DragFloat3(const char *label, float v[3], float speed = 1, float low = 0, float high = 0,
                       const char *format = "%.3f", ImGuiSliderFlags flags = 0)
{
    return DragScalarN(label, ImGuiDataType_Float, v, 3, speed, &low, &high, format, flags);
}
inline bool DragFloat4(const char *label, float v[4], float speed = 1, float low = 0, float high = 0,
                       const char *format = "%.3f", ImGuiSliderFlags flags = 0)
{
    return DragScalarN(label, ImGuiDataType_Float, v, 4, speed, &low, &high, format, flags);
}
inline bool DragInt(const char *label, int *v, float speed = 1, int low = 0, int high = 0, const char *format = "%d",
                    ImGuiSliderFlags flags = 0)
{
    return DragScalar(label, ImGuiDataType_S32, v, speed, &low, &high, format, flags);
}
inline bool DragInt2(const char *label, int v[2], float speed = 1, int low = 0, int high = 0,
                     const char *format = "%d", ImGuiSliderFlags flags = 0)
{
    return DragScalarN(label, ImGuiDataType_S32, v, 2, speed, &low, &high, format, flags);
}
inline bool DragInt3(const char *label, int v[3], float speed = 1, int low = 0, int high = 0,
                     const char *format = "%d", ImGuiSliderFlags flags = 0)
{
    return DragScalarN(label, ImGuiDataType_S32, v, 3, speed, &low, &high, format, flags);
}
inline bool DragFloatRange2(const char *label, float *least, float *most, float speed = 1, float low = 0,
                            float high = 0, const char *format = "%.3f", const char *format_max = nullptr,
                            ImGuiSliderFlags flags = 0)
{
    if (GetCurrentWindow()->SkipItems)
        return false;
    const bool unbounded = low >= high;
    const float gap = GetStyle().ItemInnerSpacing.x;
    PushID(label);
    BeginGroup();
    PushMultiItemsWidths(2, CalcItemWidth());
    const float a0 = unbounded ? -FLT_MAX : low, a1 = unbounded ? *most : std::min(high, *most);
    bool changed = DragScalar("##min", ImGuiDataType_Float, least, speed, &a0, &a1, format,
                              flags | (a0 == a1 ? int(ImGuiSliderFlags_ReadOnly) : 0));
    PopItemWidth();
    SameLine(0, gap);
    const float b0 = unbounded ? *least : std::max(low, *least), b1 = unbounded ? FLT_MAX : high;
    changed |= DragScalar("##max", ImGuiDataType_Float, most, speed, &b0, &b1, format_max ? format_max : format,
                          flags | (b0 == b1 ? int(ImGuiSliderFlags_ReadOnly) : 0));
    PopItemWidth();
    if (const char *end = FindRenderedTextEnd(label); end != label)
    {
        SameLine(0, gap);
        TextUnformatted(label, end);
    }
    EndGroup();
    PopID();
    return changed;
}
inline bool SliderScalar(const char *label, ImGuiDataType type, void *data, const void *low, const void *high,
                         const char *format = nullptr, ImGuiSliderFlags flags = 0)
{
    return number_fields::slider(label, type, data, low, high, format, flags);
}
inline bool SliderFloat(const char *label, float *v, float low, float high, const char *format = "%.3f",
                        ImGuiSliderFlags flags = 0)
{
    return SliderScalar(label, ImGuiDataType_Float, v, &low, &high, format, flags);
}
inline bool SliderInt(const char *label, int *v, int low, int high, const char *format = "%d",
                      ImGuiSliderFlags flags = 0)
{
    return SliderScalar(label, ImGuiDataType_S32, v, &low, &high, format, flags);
}
inline bool InputScalar(const char *label, ImGuiDataType type, void *data, const void *step = nullptr,
                        const void *fast = nullptr, const char *format = nullptr, ImGuiInputTextFlags flags = 0)
{
    return number_fields::input(label, type, data, step, fast, format, flags);
}
inline bool InputScalarN(const char *label, ImGuiDataType type, void *data, int components,
                         const void *step = nullptr, const void *fast = nullptr, const char *format = nullptr,
                         ImGuiInputTextFlags flags = 0)
{
    return number_fields::row(label, type, data, components, [&](void *v) {
        return InputScalar("", type, v, step, fast, format, flags);
    });
}
inline bool InputFloat(const char *label, float *v, float step = 0, float fast = 0, const char *format = "%.3f",
                       ImGuiInputTextFlags flags = 0)
{
    return InputScalar(label, ImGuiDataType_Float, v, step > 0 ? &step : nullptr, fast > 0 ? &fast : nullptr, format,
                       flags);
}
inline bool InputFloat2(const char *label, float v[2], const char *format = "%.3f", ImGuiInputTextFlags flags = 0)
{
    return InputScalarN(label, ImGuiDataType_Float, v, 2, nullptr, nullptr, format, flags);
}
inline bool InputFloat3(const char *label, float v[3], const char *format = "%.3f", ImGuiInputTextFlags flags = 0)
{
    return InputScalarN(label, ImGuiDataType_Float, v, 3, nullptr, nullptr, format, flags);
}
inline bool InputInt(const char *label, int *v, int step = 1, int fast = 100, ImGuiInputTextFlags flags = 0)
{
    return InputScalar(label, ImGuiDataType_S32, v, step > 0 ? &step : nullptr, fast > 0 ? &fast : nullptr,
                       (flags & ImGuiInputTextFlags_CharsHexadecimal) ? "%08X" : "%d", flags);
}
inline bool InputDouble(const char *label, double *v, double step = 0, double fast = 0, const char *format = "%.6f",
                        ImGuiInputTextFlags flags = 0)
{
    return InputScalar(label, ImGuiDataType_Double, v, step > 0 ? &step : nullptr, fast > 0 ? &fast : nullptr, format,
                       flags);
}
inline bool Checkbox(const char *label, bool *v)
{
    ImGuiWindow *window = GetCurrentWindow();
    if (window->SkipItems)
        return false;
    ImGuiContext &g = *GetCurrentContext();
    const auto &style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 text = CalcTextSize(label, nullptr, true), at = window->DC.CursorPos;
    const float side = std::round(GetFontSize() * .95f), height = GetFrameHeight();
    const ImRect all{at, {at.x + side + (text.x > 0 ? style.ItemInnerSpacing.x + text.x : 0), at.y + height}};
    ItemSize(all, style.FramePadding.y);
    if (!ItemAdd(all, id))
        return false;
    bool hovered = false, held = false;
    const bool pressed = ButtonBehavior(all, id, &hovered, &held);
    if (pressed)
    {
        *v = !*v;
        MarkItemEdited(id);
    }
    const bool mixed = (g.LastItemData.ItemFlags & ImGuiItemFlags_MixedValue) != 0, filled = mixed || *v;
    const ImVec2 a{at.x, std::round(at.y + (height - side) / 2)}, b{a.x + side, a.y + side};
    const float u = side / 16, rounding = 3.5f * u;
    auto *d = window->DrawList;
    RenderNavCursor(all, id);
    d->AddRectFilled(
        a, b, GetColorU32(filled ? ImGuiCol_CheckMark : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), rounding);
    d->AddRect(a, b, GetColorU32(filled ? ImGuiCol_CheckMark : hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled),
               rounding, 0, std::max(1.f, u));
    const ImU32 ink = GetColorU32(rsr::ui::tok().on_accent);
    if (mixed)
        d->AddRectFilled({a.x + 4 * u, a.y + 7 * u}, {a.x + 12 * u, a.y + 9 * u}, ink);
    else if (*v)
    {
        d->PathLineTo({a.x + 3.5f * u, a.y + 8.25f * u});
        d->PathLineTo({a.x + 6.5f * u, a.y + 11.25f * u});
        d->PathLineTo({a.x + 12.5f * u, a.y + 4.75f * u});
        d->PathStroke(ink, 0, 2.4f * u);
    }
    if (text.x > 0)
        RenderText({b.x + style.ItemInnerSpacing.x, at.y + style.FramePadding.y}, label);
    return pressed;
}
template <class Flags> bool CheckboxFlags(const char *label, Flags *flags, std::type_identity_t<Flags> bits)
{
    bool all = (*flags & bits) == bits;
    const bool mixed = !all && (*flags & bits) != 0;
    if (mixed)
        PushItemFlag(ImGuiItemFlags_MixedValue, true);
    const bool pressed = Checkbox(label, &all);
    if (mixed)
        PopItemFlag();
    if (pressed)
        *flags = all ? (*flags | bits) : (*flags & ~bits);
    return pressed;
}
} // namespace ImGui
} // namespace rsr::map
