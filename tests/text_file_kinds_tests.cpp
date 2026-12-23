#include "modules/ReWire/text_file_kinds.hpp"
#include <stdexcept>

namespace rsr
{
namespace
{
void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("Text file kinds selftest: " + reason);
}
}
void test_text_file_kinds()
{
    using namespace textkind;
    const auto &p = profile();
    check(bool(p), p.error);
    const auto kind = [&](const char *path, const std::string &head) {
        return p.kinds[classify(p, path, [&] { return head; })].id;
    };
    using namespace std::string_literals;
    check(kind("C:/x/scripts/vscripts/a.NUT", "") == "script", "extension without case");
    check(kind("C:/x/Scripts/Weapons/a.txt", "#base \"b.txt\"") == "weapon", "path decides");
    check(kind("C:/x/scripts/weapons/sub/a.txt", "x") == "text", "* stays inside one folder");
    check(kind("C:/x/loose.txt", "// note\n/* more */ WeaponData\n{") == "weapon", "first word decides");
    check(kind("C:/x/loose.txt", "hello") == "text", "plain text fallback");
    check(kind("C:/x/loose.bin", "a\0b"s) == "binary", "binary fallback");
    check(kind("C:/x/resource/localization/a/b/c_french.txt", "") == "localization", "** crosses folders");
    check(kind("C:/x/resource/localization/c_french.txt", "") == "localization", "** matches no folder");
    check(kind("C:/x/any.txt", encode_utf16("\"lang\"\n{", false)) == "localization", "UTF-16 first word");
    check(kind("C:/x/a.cfg", "") == "cfg" && kind("C:/x/a.kv", "Other {}") == "keyvalues", "other extensions");

    for (const bool big : {false, true})
    {
        auto raw = encode_utf16("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\n", big);
        const auto back = decode_utf16(raw);
        check(back && back->big_endian == big && encode_utf16(back->text, big) == raw, "UTF-16 round trip");
        raw += big ? "\xD8\x01"s : "\x01\xD8"s; // a high half without its low half
        const auto lone = decode_utf16(raw);
        check(lone && encode_utf16(lone->text, big) == raw, "lone half survives");
        check(!decode_utf16(raw + "x") && !decode_utf16(raw + "\0\0"s), "not UTF-16 text");
    }

    const auto language = [&](const char *id) -> const Language & {
        for (const auto &l : p.languages)
            if (l.id == id)
                return l;
        throw std::runtime_error("Text file kinds selftest: missing language");
    };
    const auto &kv = language("keyvalues");
    check(!check_structure(kv, "a { b \"c }\" // }\n }"), "balanced");
    check(!check_structure(kv, "a \"c:\\\" b \"d\""), "backslash before a quote as text");
    check(!check_structure(kv, "a \"c \\\" d\""), "backslash before a quote as escape");
    const auto open = check_structure(kv, "a\n{\n b {\n }\n");
    check(open && open->line == 2, "missing close names the line that opened it");
    const auto extra = check_structure(kv, "a { }\n}\n");
    check(extra && extra->line == 2, "extra close");
    check(!check_structure(language("rson"), "a: [ 1 2 ]\nb: { c: [] }"), "rson pairs");
    check(check_structure(language("rson"), "a: [ }").has_value(), "crossed pairs");
    check(!check_structure(language("plain"), "}{"), "plain text has no structure");
    check(!parse_profile("{}") && !parse_profile("nope"), "refused profiles");
}
}
