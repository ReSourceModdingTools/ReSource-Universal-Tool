#include "foundation/text.hpp"
#include "foundation/core.hpp"

namespace rsr
{
namespace
{
void need(bool condition, const char *text)
{
    if (!condition)
        throw Error(std::string("Text lexer: ") + text);
}
void exact(std::wstring_view source, const std::vector<std::pair<std::wstring_view, TextKind>> &expected,
           TextSyntax syntax = TextSyntax::script)
{
    const auto spans = highlight_text(source, syntax);
    need(spans.size() == expected.size(), "span count");
    std::size_t end = 0;
    for (std::size_t i = 0; i < spans.size(); ++i)
    {
        const auto &span = spans[i];
        need(span.begin >= end && span.end > span.begin && span.end <= source.size(),
             "bounded ordered non-overlapping spans");
        need(source.substr(span.begin, span.end - span.begin) == expected[i].first && span.kind == expected[i].second,
             "token text and category");
        end = span.end;
    }
}
}
void test_text()
{
    exact(L"#base \"a.txt\"\nWeaponData\n{\n\t// Info\n\tfire_mode offhand\n\tregen 1.5\n\t\"name\" \"#X\"\n\tMods { a { \"b\" \"*2\" } }\n}",
          {{L"#base \"a.txt\"", TextKind::directive},
           {L"WeaponData", TextKind::type},
           {L"// Info", TextKind::comment},
           {L"fire_mode", TextKind::property},
           {L"regen", TextKind::property},
           {L"1.5", TextKind::number},
           {L"\"name\"", TextKind::property},
           {L"\"#X\"", TextKind::string},
           {L"Mods", TextKind::type},
           {L"a", TextKind::type},
           {L"\"b\"", TextKind::property},
           {L"\"*2\"", TextKind::string}},
          TextSyntax::keyvalues);
    using K = TextKind;
    exact(L"global function Test( int count = 12 ) { return true }", {{L"global", K::keyword},
                                                                      {L"function", K::keyword},
                                                                      {L"Test", K::function},
                                                                      {L"int", K::type},
                                                                      {L"12", K::number},
                                                                      {L"return", K::keyword},
                                                                      {L"true", K::literal}});
    exact(L"// return false\n/* function f() */ \"if\\\" //\"",
          {{L"// return false", K::comment}, {L"/* function f() */", K::comment}, {L"\"if\\\" //\"", K::string}});
    exact(L"{ \"path\" : \"models/a.mdl\", \"count\": -1.25e+2, \"enabled\": false }",
          {{L"\"path\"", K::property},
           {L"\"models/a.mdl\"", K::string},
           {L"\"count\"", K::property},
           {L"1.25e+2", K::number},
           {L"\"enabled\"", K::property},
           {L"false", K::literal}});
    exact(L"0xFF 0b10 .5f 12e-3 1+2", {{L"0xFF", K::number},
                                       {L"0b10", K::number},
                                       {L".5f", K::number},
                                       {L"12e-3", K::number},
                                       {L"1", K::number},
                                       {L"2", K::number}});
    exact(L"@\"a\"\"b\" 'text' #if SERVER\r\nnull",
          {{L"@\"a\"\"b\"", K::string}, {L"'text'", K::string}, {L"#if SERVER", K::directive}, {L"null", K::literal}});
    exact(L"/* unterminated", {{L"/* unterminated", K::comment}});
    exact(L"\"unterminated\\", {{L"\"unterminated\\", K::string}});
    exact(L"ordinary_identifier variable", {});
    exact(L"", {});
    const std::wstring sample = L"global function a(){ /* comment */ return \"text\\\"x\" + 1.23e-4 }";
    for (std::size_t n = 0; n <= sample.size(); ++n)
    {
        const auto spans = highlight_text(std::wstring_view(sample).substr(0, n));
        for (const auto &s : spans)
            need(s.begin < s.end && s.end <= n, "every truncated prefix remains bounded");
    }
}
}
