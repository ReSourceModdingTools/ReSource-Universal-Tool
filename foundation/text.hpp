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
struct TextSpan
{
    std::size_t begin = 0, end = 0;
    TextKind kind = TextKind::string;
};
// Offsets use wchar_t units, matching Windows RichEdit UTF-16 positions.
// A lexical preview utility, not a source compiler or JSON validator.
std::vector<TextSpan> highlight_text(std::wstring_view text);
void test_text();
}
