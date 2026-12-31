#pragma once
#include <string_view>
#include <vector>
#include <cstddef>

namespace rsr
{
enum class TextKind
{
    string,
    comment,
    keyword,
    type,
    number,
    function,
    property,
    literal,
    directive
};
// How unquoted words are read: script code, or KeyValues, where the first word of a line names a value or a block.
enum class TextSyntax
{
    script,
    keyvalues
};
struct TextSpan
{
    std::size_t begin = 0, end = 0;
    TextKind kind = TextKind::string;
};
// Offsets use wchar_t units, matching Windows RichEdit UTF-16 positions.
// A lexical preview utility, not a source compiler or JSON validator.
std::vector<TextSpan> highlight_text(std::wstring_view text, TextSyntax syntax = TextSyntax::script);
void test_text();
}
