// JSON preview adapter. RSX palette: Sandwhiched & r-ex (MIT).
// Exact palette/license retained in text_syntax.h; JSON token rules are local.
#pragma once
#include "text_syntax.h"
#include <string>
#include <algorithm>
namespace PackingJson
{
using RsxTextSyntax::ScriptSpan;
using RsxTextSyntax::ScriptToken;
inline std::vector<ScriptSpan> LexLine(std::string_view line)
{
    std::vector<ScriptSpan> spans;
    for (size_t i = 0; i < line.size();)
    {
        size_t begin = i;
        auto token = ScriptToken::Text;
        if (line[i] == '"')
        {
            ++i;
            while (i < line.size())
            {
                char c = line[i++];
                if (c == '\\' && i < line.size())
                    ++i;
                else if (c == '"')
                    break;
            }
            auto next = line.find_first_not_of(" \t\r", i);
            token = next != std::string_view::npos && line[next] == ':' ? ScriptToken::Identifier : ScriptToken::String;
        }
        else if (line[i] == '-' || (line[i] >= '0' && line[i] <= '9'))
        {
            ++i;
            while (i < line.size() && std::string_view("0123456789.eE+-").find(line[i]) != std::string_view::npos)
                ++i;
            token = ScriptToken::Number;
        }
        else if (RsxTextSyntax::ScriptWord(line[i]))
        {
            ++i;
            while (i < line.size() && RsxTextSyntax::ScriptWord(line[i]))
                ++i;
            auto word = line.substr(begin, i - begin);
            if (word == "true" || word == "false" || word == "null")
                token = ScriptToken::Type;
        }
        else
            ++i;
        if (!spans.empty() && spans.back().token == token)
            spans.back().end = i;
        else
            spans.push_back({begin, i, token});
    }
    return spans;
}
struct Preview
{
    struct Line
    {
        size_t begin, end;
        std::vector<ScriptSpan> spans;
    };
    std::string text;
    std::vector<Line> lines;
    float width = 0, fontSize = 0;
    ImFont *font = nullptr;
    void update(std::string_view source)
    {
        if (source == text && !lines.empty())
            return;
        text = source;
        lines.clear();
        size_t begin = 0;
        do
        {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos)
                end = text.size();
            size_t visible = end;
            if (visible > begin && text[visible - 1] == '\r')
                --visible;
            lines.push_back({begin, visible, LexLine(std::string_view(text).substr(begin, visible - begin))});
            if (end == text.size())
                break;
            begin = end + 1;
        } while (true);
        font = nullptr;
    }
    void draw(std::string_view source)
    {
        update(source);
        if (font != ImGui::GetFont() || fontSize != ImGui::GetFontSize())
        {
            font = ImGui::GetFont();
            fontSize = ImGui::GetFontSize();
            width = 0;
            for (auto &line : lines)
                width = std::max(width, ImGui::CalcTextSize(text.data() + line.begin, text.data() + line.end).x);
        }
        const float step = ImGui::GetTextLineHeightWithSpacing();
        ImGuiListClipper clip;
        clip.Begin(int(lines.size()), step);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &line = lines[i];
                auto pos = ImGui::GetCursorScreenPos();
                float x = pos.x;
                for (auto span : line.spans)
                {
                    const char *begin = text.data() + line.begin + span.begin;
                    const char *end = text.data() + line.begin + span.end;
                    ImGui::GetWindowDrawList()->AddText(ImVec2(x, pos.y), RsxTextSyntax::ScriptTokenColor(span.token),
                                                        begin, end);
                    x += ImGui::CalcTextSize(begin, end).x;
                }
                ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));
            }
    }
};
}
