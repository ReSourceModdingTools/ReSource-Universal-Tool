/*
MIT License

(c) Copyright 2023 Sandwhiched & r-ex

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the “Software”), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#pragma once
#include <imgui.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>
#include <cfloat>
namespace rsr::alpha_search
{
// Original text-line facade; authored search functions below are reused.
struct ScriptPreviewLine
{
    std::string text;
};
struct ScriptMatch
{
    size_t line, column;
};
struct ScriptSearch
{
    char query[256]{};
    std::vector<ScriptMatch> matches;
    size_t selected = 0;
    bool jump = false;
};

inline void FindScriptMatches(const std::vector<ScriptPreviewLine> &lines, ScriptSearch &search)
{
    search.matches.clear();
    search.selected = 0;
    search.jump = true;
    std::string needle(search.query);
    if (needle.empty())
        return;
    const auto lower = [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    };
    std::transform(needle.begin(), needle.end(), needle.begin(), lower);
    for (size_t row = 0; row < lines.size(); ++row)
    {
        auto text = lines[row].text;
        std::transform(text.begin(), text.end(), text.begin(), lower);
        size_t column = 0;
        while ((column = text.find(needle, column)) != std::string::npos)
        {
            search.matches.push_back({row, column});
            column += needle.size();
        }
    }
}

inline void DrawScriptSearch(const std::vector<ScriptPreviewLine> &lines, ScriptSearch &search,
                             const char *hint = "Search current VScript (case-insensitive)")
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool enter = ImGui::InputTextWithHint("##VScriptSearch", hint, search.query, sizeof(search.query),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemEdited())
        FindScriptMatches(lines, search);
    ImGui::BeginDisabled(search.matches.empty());
    const bool previous = ImGui::Button("Previous##ScriptMatch");
    ImGui::SameLine();
    const bool next = ImGui::Button("Next##ScriptMatch") || enter;
    if (!search.matches.empty() && (previous || next))
    {
        const size_t count = search.matches.size();
        search.selected = previous ? (search.selected + count - 1) % count : (search.selected + 1) % count;
        search.jump = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (search.query[0])
        ImGui::Text("%zu / %zu matches", search.matches.empty() ? 0 : search.selected + 1, search.matches.size());
    else
        ImGui::TextDisabled("Enter a word to find");
}

}
