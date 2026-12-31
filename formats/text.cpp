#include "foundation/text.hpp"
#include <algorithm>
#include <array>

namespace rsr
{
namespace
{
bool digit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}
bool alpha(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c >= 128;
}
bool identifier(wchar_t c)
{
    return alpha(c) || digit(c);
}
bool space(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}
bool hex(wchar_t c)
{
    return digit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}
template <std::size_t N> bool contains(const std::array<std::wstring_view, N> &values, std::wstring_view word)
{
    return std::find(values.begin(), values.end(), word) != values.end();
}
}
std::vector<TextSpan> highlight_text(std::wstring_view text, TextSyntax syntax)
{
    constexpr std::array<std::wstring_view, 44> keywords = {
        L"if",         L"else",           L"for",         L"foreach",    L"while",    L"do",
        L"switch",     L"case",           L"default",     L"break",      L"continue", L"return",
        L"yield",      L"function",       L"global",      L"local",      L"const",    L"static",
        L"class",      L"extends",        L"constructor", L"try",        L"catch",    L"throw",
        L"new",        L"delete",         L"in",          L"instanceof", L"typeof",   L"clone",
        L"resume",     L"this",           L"base",        L"thread",     L"wait",     L"waitframe",
        L"waitthread", L"waitthreadsolo", L"end",         L"struct",     L"enum",     L"typedef",
        L"untyped",    L"expect"};
    constexpr std::array<std::wstring_view, 13> types = {L"void",   L"bool",   L"int",        L"float", L"string",
                                                         L"vector", L"entity", L"asset",      L"var",   L"table",
                                                         L"array",  L"handle", L"functionref"};
    constexpr std::array<std::wstring_view, 3> literals = {L"true", L"false", L"null"};
    std::vector<TextSpan> output;
    std::size_t at = 0;
    bool line_start = true; // nothing but spaces and braces stood on this line so far
    const auto quoted_end = [&](std::size_t p) {
        for (++p; p < text.size() && text[p] != L'"' && text[p] != L'\n'; ++p)
            if (text[p] == L'\\' && p + 1 < text.size() && text[p + 1] != L'\n')
                ++p;
        return p < text.size() && text[p] == L'"' ? p + 1 : p;
    };
    const auto comment_at = [&](std::size_t p) {
        return text[p] == L'/' && p + 1 < text.size() && (text[p + 1] == L'/' || text[p + 1] == L'*');
    };
    while (at < text.size())
    {
        const auto begin = at;
        auto kind = TextKind::string;
        bool emit = true;
        if (syntax == TextSyntax::keyvalues && !comment_at(at))
        {
            const auto c = text[at];
            if (space(c) || c == L'{' || c == L'}')
            {
                line_start = c == L'\n' || (line_start && space(c)) || !space(c);
                ++at;
                continue;
            }
            if (line_start && c != L'#')
            {
                line_start = false;
                if (c == L'"')
                    at = quoted_end(at);
                else
                    while (at < text.size() && !space(text[at]) && text[at] != L'{' && text[at] != L'}' &&
                           text[at] != L'"' && !comment_at(at))
                        ++at;
                // A name with a value is a setting; a name alone opens a block.
                auto look = at;
                while (look < text.size() && (text[look] == L' ' || text[look] == L'\t'))
                    ++look;
                const bool block = look >= text.size() || text[look] == L'\r' || text[look] == L'\n' ||
                                   text[look] == L'{' || comment_at(look);
                output.push_back({begin, at, block ? TextKind::type : TextKind::property});
                continue;
            }
            if (c != L'"' && c != L'#' && !digit(c) && !(c == L'.' && at + 1 < text.size() && digit(text[at + 1])))
            {
                while (at < text.size() && !space(text[at]) && text[at] != L'{' && text[at] != L'}' &&
                       text[at] != L'"' && !comment_at(at))
                    ++at;
                continue; // an unquoted value keeps the plain text colour
            }
        }
        if (text[at] == L'/' && at + 1 < text.size() && text[at + 1] == L'/')
        {
            kind = TextKind::comment;
            at += 2;
            while (at < text.size() && text[at] != L'\n' && text[at] != L'\r')
                ++at;
        }
        else if (text[at] == L'/' && at + 1 < text.size() && text[at + 1] == L'*')
        {
            kind = TextKind::comment;
            at += 2;
            while (at < text.size() && !(text[at] == L'*' && at + 1 < text.size() && text[at + 1] == L'/'))
                ++at;
            if (at < text.size())
                at += 2;
        }
        else if (text[at] == L'#')
        {
            kind = TextKind::directive;
            ++at;
            while (at < text.size() && text[at] != L'\r' && text[at] != L'\n')
                ++at;
        }
        else if (text[at] == L'"' || text[at] == L'\'' ||
                 (text[at] == L'@' && at + 1 < text.size() && text[at + 1] == L'"'))
        {
            const bool verbatim = text[at] == L'@';
            if (verbatim)
                ++at;
            const auto quote = text[at++];
            bool closed = false;
            while (at < text.size())
            {
                if (!verbatim && text[at] == L'\\')
                {
                    at += std::min<std::size_t>(2, text.size() - at);
                    continue;
                }
                if (text[at++] == quote)
                {
                    if (verbatim && at < text.size() && text[at] == quote)
                    {
                        ++at;
                        continue;
                    }
                    closed = true;
                    break;
                }
            }
            auto look = at;
            while (look < text.size() && space(text[look]))
                ++look;
            if (closed && quote == L'"' && look < text.size() && text[look] == L':')
                kind = TextKind::property;
        }
        else if (digit(text[at]) || (text[at] == L'.' && at + 1 < text.size() && digit(text[at + 1])))
        {
            kind = TextKind::number;
            if (text[at] == L'0' && at + 1 < text.size() && (text[at + 1] == L'x' || text[at + 1] == L'X'))
            {
                at += 2;
                while (at < text.size() && (hex(text[at]) || text[at] == L'_'))
                    ++at;
            }
            else if (text[at] == L'0' && at + 1 < text.size() && (text[at + 1] == L'b' || text[at + 1] == L'B'))
            {
                at += 2;
                while (at < text.size() && (text[at] == L'0' || text[at] == L'1' || text[at] == L'_'))
                    ++at;
            }
            else
            {
                while (at < text.size() && (digit(text[at]) || text[at] == L'_'))
                    ++at;
                if (at < text.size() && text[at] == L'.')
                {
                    ++at;
                    while (at < text.size() && (digit(text[at]) || text[at] == L'_'))
                        ++at;
                }
                if (at < text.size() && (text[at] == L'e' || text[at] == L'E'))
                {
                    auto end = at + 1;
                    if (end < text.size() && (text[end] == L'+' || text[end] == L'-'))
                        ++end;
                    const auto digits = end;
                    while (end < text.size() && digit(text[end]))
                        ++end;
                    if (end > digits)
                        at = end;
                }
                if (at < text.size() && (text[at] == L'f' || text[at] == L'F'))
                    ++at;
            }
        }
        else if (alpha(text[at]))
        {
            ++at;
            while (at < text.size() && identifier(text[at]))
                ++at;
            const auto word = text.substr(begin, at - begin);
            if (contains(keywords, word))
                kind = TextKind::keyword;
            else if (contains(types, word))
                kind = TextKind::type;
            else if (contains(literals, word))
                kind = TextKind::literal;
            else
            {
                auto look = at;
                while (look < text.size() && space(text[look]))
                    ++look;
                if (look < text.size() && text[look] == L'(')
                    kind = TextKind::function;
                else if (look < text.size() && text[look] == L':' &&
                         !(look + 1 < text.size() && text[look + 1] == L':')) // `::` is scope, not a key
                    kind = TextKind::property;
                else
                    emit = false;
            }
        }
        else
        {
            ++at;
            emit = false;
        }
        if (emit)
            output.push_back({begin, at, kind});
    }
    return output;
}
}
