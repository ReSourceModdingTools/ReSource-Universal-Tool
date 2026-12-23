// Keeps a fixed-row-height list where the user left it while its rows are rescanned, filtered or reordered.
#pragma once
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <vector>

namespace rsr::ui
{
struct ListView
{
    std::string signature;                // filter tab, search text, sort: what the user chose to look at
    std::unordered_set<std::string> held; // rows acted on; they stay listed until the signature changes
    std::vector<std::string> keys;        // rows of the previous frame, in order
    float scroll = 0;
    bool emptied = false; // a frame had no rows, so ImGui clamped the scroll to the top
    bool moved = false; // the signature changed since the rows were last placed

    void show(const std::string &next)
    {
        if (next == signature)
            return;
        signature = next;
        held.clear();
        moved = true;
    }
    // A row that no longer passes the filter because the user acted on it must not vanish from under the mouse.
    bool keep(const std::string &key, bool matches) const { return matches || held.count(key) != 0; }
    void hold(const std::string &key) { held.insert(key); }

    // For callers that rebuild the key list only when their rows change: call on every other frame instead of anchor.
    void stay()
    {
        if (!emptied)
            scroll = ImGui::GetScrollY();
    }

    // Call inside the scrolling child, before its rows; `top` is the height of a header above them, `frozen` unless it scrolls away with the rows. When the rows changed, the row under the mouse (else the
    // topmost row on screen that still exists) keeps its screen position.
    void anchor(std::vector<std::string> next, float rowH, float top = 0, bool frozen = true)
    {
        if (next.empty() || rowH <= 0)
        {
            emptied = true;
            return; // nothing to place (rescan in flight or failed): remember the last real rows
        }
        float at = ImGui::GetScrollY();
        if (emptied && !moved)
            ImGui::SetScrollY(at = scroll);
        emptied = false;
        if (!moved && !keys.empty() && keys != next)
        {
            const int n = int(keys.size());
            const float fixed = frozen ? top : 0, gone = scroll - (top - fixed); // scroll distance into the rows
            const int first = std::clamp(int(gone / rowH), 0, n - 1);
            const int last = std::clamp(int((gone + ImGui::GetWindowHeight() - fixed) / rowH), first, n - 1);
            std::vector<int> order;
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
            {
                const float y = ImGui::GetMousePos().y - ImGui::GetWindowPos().y - fixed;
                const int under = int(std::floor((y + gone) / rowH));
                if (y >= 0 && under >= 0 && under < n)
                    order.push_back(under);
            }
            // At the very top with the mouse elsewhere, the top stays the top.
            if (!order.empty() || scroll > 0)
                for (int i = first; i <= last; ++i)
                    order.push_back(i);
            for (const int i : order)
                if (const auto it = std::find(next.begin(), next.end(), keys[i]); it != next.end())
                {
                    at = std::max(0.f, float(it - next.begin()) * rowH - (float(i) * rowH - scroll));
                    ImGui::SetScrollY(at);
                    break;
                }
        }
        moved = false;
        scroll = at;
        keys = std::move(next);
    }
};
} // namespace rsr::ui
