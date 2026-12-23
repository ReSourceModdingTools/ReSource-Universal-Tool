/*
MIT License

(c) Copyright 2023 Sandwhiched & r-ex

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the “Software”), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/
// Token categories adapted from r-ex/vscode-squirrel-re (Respawn Squirrel 1.2.0).
#pragma once
#include <imgui.h>
#include <string_view>
#include <vector>
#include <cctype>
namespace RsxTextSyntax
{
enum class ScriptToken
{
    Text,
    Comment,
    String,
    Number,
    Flow,
    Type,
    Function,
    Identifier,
    TypeName
};
struct ScriptSpan
{
    size_t begin, end;
    ScriptToken token;
};

inline bool ScriptWord(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

inline bool ScriptKeyword(std::string_view word, std::string_view words)
{
    while (!words.empty())
    {
        const auto space = words.find(' ');
        if (words.substr(0, space) == word)
            return true;
        if (space == std::string_view::npos)
            break;
        words.remove_prefix(space + 1);
    }
    return false;
}

inline std::vector<ScriptSpan> LexScriptLine(std::string_view line, bool &comment, bool &verbatim)
{
    std::vector<ScriptSpan> spans;
    bool typeName = false;
    for (size_t i = 0; i < line.size();)
    {
        const size_t start = i;
        const char c = line[i];
        auto token = ScriptToken::Text;
        if (comment || line.substr(i).starts_with("/*"))
        {
            const auto end = line.find("*/", i + (comment ? 0 : 2));
            comment = end == std::string_view::npos;
            i = comment ? line.size() : end + 2;
            token = ScriptToken::Comment;
        }
        else if (line.substr(i).starts_with("//") || c == '#')
        {
            i = line.size();
            token = ScriptToken::Comment;
        }
        else if (verbatim || line.substr(i).starts_with("@\"") || c == '"' || c == '\'')
        {
            const bool raw = verbatim || c == '@';
            const char delimiter = raw ? '"' : c;
            i += verbatim ? 0 : raw ? 2 : 1;
            verbatim = raw;
            while (i < line.size())
            {
                const char next = line[i++];
                if (raw && next == '"' && i < line.size() && line[i] == '"')
                    ++i;
                else if (!raw && next == '\\' && i < line.size())
                    ++i;
                else if (next == delimiter)
                {
                    verbatim = false;
                    break;
                }
            }
            token = ScriptToken::String;
        }
        else if (std::isdigit(static_cast<unsigned char>(c)) ||
                 (c == '.' && i + 1 < line.size() && std::isdigit(static_cast<unsigned char>(line[i + 1]))))
        {
            if (line.substr(i).starts_with("0x") || line.substr(i).starts_with("0X"))
            {
                i += 2;
                while (i < line.size() && std::isxdigit(static_cast<unsigned char>(line[i])))
                    ++i;
            }
            else
            {
                bool dot = c == '.';
                for (++i; i < line.size(); ++i)
                {
                    if (std::isdigit(static_cast<unsigned char>(line[i])))
                        continue;
                    if (line[i] != '.' || dot)
                        break;
                    dot = true;
                }
                if (i < line.size() && (line[i] == 'e' || line[i] == 'E'))
                {
                    size_t exponent = i + 1;
                    if (exponent < line.size() && (line[exponent] == '+' || line[exponent] == '-'))
                        ++exponent;
                    if (exponent < line.size() && std::isdigit(static_cast<unsigned char>(line[exponent])))
                    {
                        i = exponent + 1;
                        while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i])))
                            ++i;
                    }
                }
            }
            token = ScriptToken::Number;
        }
        else if (ScriptWord(c))
        {
            for (++i; i < line.size() && ScriptWord(line[i]); ++i)
            {
            }
            const auto word = line.substr(start, i - start);
            if (typeName)
                token = ScriptToken::TypeName;
            else if (ScriptKeyword(word, "try catch throw if else while do switch case break for foreach return "
                                         "yield continue resume default untyped unreachable globalize_all_functions "
                                         "expect thread wait waitthread delete clone"))
                token = ScriptToken::Flow;
            else if (ScriptKeyword(word, "class enum struct typedef extends function constructor local global static "
                                         "const void ornull var functionref int string float vector table array "
                                         "entity bool asset base this true false null __LINE__ __FILE__"))
                token = ScriptToken::Type;
            else if (!ScriptKeyword(word, "in not instanceof typeof"))
            {
                const auto next = line.find_first_not_of(" \t", i);
                token = next != std::string_view::npos && line[next] == '(' ? ScriptToken::Function
                                                                            : ScriptToken::Identifier;
            }
            typeName = ScriptKeyword(word, "class enum struct extends");
        }
        else
            ++i;

        if (!spans.empty() && spans.back().token == token)
            spans.back().end = i;
        else
            spans.push_back({start, i, token});
    }
    return spans;
}

// VMT KeyValues uses the existing text renderer/palette, with its own token rules.
enum class PreviewSyntax
{
    Squirrel,
    Material
};
inline std::vector<ScriptSpan> LexMaterialLine(std::string_view line, bool &comment, bool &key)
{
    std::vector<ScriptSpan> spans;
    for (size_t i = 0; i < line.size();)
    {
        const size_t start = i;
        auto token = ScriptToken::Text;
        if (comment || line.substr(i).starts_with("/*"))
        {
            const auto end = line.find("*/", i + (comment ? 0 : 2));
            comment = end == std::string_view::npos;
            i = comment ? line.size() : end + 2;
            token = ScriptToken::Comment;
        }
        else if (line.substr(i).starts_with("//"))
        {
            i = line.size();
            token = ScriptToken::Comment;
        }
        else if (std::isspace(static_cast<unsigned char>(line[i])))
            ++i;
        else if (line[i] == '{' || line[i] == '}')
        {
            ++i;
            key = true;
            token = ScriptToken::Flow;
        }
        else if (line[i] == '[')
        {
            const auto end = line.find(']', i + 1);
            i = end == std::string_view::npos ? line.size() : end + 1;
            token = ScriptToken::Flow;
        }
        else
        {
            const bool quoted = line[i] == '"';
            if (quoted)
            {
                ++i;
                while (i < line.size())
                {
                    const char c = line[i++];
                    if (c == '\\' && i < line.size() && (line[i] == '"' || line[i] == '\\'))
                        ++i;
                    else if (c == '"')
                        break;
                }
            }
            else
            {
                while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i])) && line[i] != '{' &&
                       line[i] != '}' && line[i] != '[' && !line.substr(i).starts_with("//") &&
                       !line.substr(i).starts_with("/*"))
                    ++i;
            }
            auto word = line.substr(start, i - start);
            if (quoted)
            {
                word.remove_prefix(1);
                if (word.ends_with('"'))
                    word.remove_suffix(1);
            }
            if (word.starts_with('#'))
            {
                token = ScriptToken::Flow;
                key = false;
            }
            else if (key)
            {
                token =
                    word.starts_with('$') || word.starts_with('%') ? ScriptToken::Identifier : ScriptToken::TypeName;
                key = false;
            }
            else
            {
                const bool numeric = !word.empty() && word.find_first_of("0123456789") != std::string_view::npos &&
                                     word.find_first_not_of("0123456789.+-eE") == std::string_view::npos;
                token = numeric ? ScriptToken::Number : ScriptToken::String;
                key = true;
            }
        }
        if (!spans.empty() && spans.back().token == token)
            spans.back().end = i;
        else
            spans.push_back({start, i, token});
    }
    return spans;
}

inline ImU32 ScriptTokenColor(ScriptToken token)
{
    constexpr ImU32 colors[] = {
        IM_COL32(212, 212, 212, 255), IM_COL32(106, 153, 85, 255),  IM_COL32(206, 145, 120, 255),
        IM_COL32(181, 206, 168, 255), IM_COL32(197, 134, 192, 255), IM_COL32(86, 156, 214, 255),
        IM_COL32(220, 220, 170, 255), IM_COL32(156, 220, 254, 255), IM_COL32(78, 201, 176, 255)};
    return colors[static_cast<size_t>(token)];
}
}
