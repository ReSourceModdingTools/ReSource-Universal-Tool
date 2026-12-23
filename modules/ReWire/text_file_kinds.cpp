#include "modules/ReWire/text_file_kinds.hpp"
#include "foundation/runtime_settings.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <tuple>

namespace rsr::textkind
{
namespace
{
using J = rapidjson::Value;
std::string lower(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return out;
}
const J *member(const J &o, const char *key)
{
    if (!o.IsObject())
        return nullptr;
    const auto it = o.FindMember(key);
    return it == o.MemberEnd() ? nullptr : &it->value;
}
std::string text_of(const J &o, const char *key)
{
    const auto *v = member(o, key);
    return v && v->IsString() ? std::string(v->GetString(), v->GetStringLength()) : std::string();
}
bool flag_of(const J &o, const char *key)
{
    const auto *v = member(o, key);
    return v && v->IsBool() && v->GetBool();
}
std::vector<std::string> list_of(const J &o, const char *key, bool fold)
{
    std::vector<std::string> out;
    if (const auto *v = member(o, key); v && v->IsArray())
        for (const auto &e : v->GetArray())
            if (e.IsString() && e.GetStringLength())
                out.push_back(fold ? lower({e.GetString(), e.GetStringLength()})
                                   : std::string(e.GetString(), e.GetStringLength()));
    return out;
}
bool blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}
std::string first_token(std::string_view s, const Language &language)
{
    std::size_t i = 0;
    for (;;)
    {
        while (i < s.size() && blank(s[i]))
            ++i;
        const auto rest = s.substr(i);
        const auto starts = [&](const std::string &mark) { return rest.starts_with(mark); };
        if (std::ranges::any_of(language.line_comments, starts))
        {
            i = s.find('\n', i);
            if (i == std::string_view::npos)
                return {};
            continue;
        }
        const auto block = std::ranges::find_if(language.block_comments, [&](const auto &b) { return starts(b.first); });
        if (block == language.block_comments.end())
            break;
        i = s.find(block->second, i + block->first.size());
        if (i == std::string_view::npos)
            return {};
        i += block->second.size();
    }
    if (i >= s.size())
        return {};
    for (const auto &q : language.quotes)
        if (s.substr(i).starts_with(q))
        {
            const auto end = s.find(q, i + q.size());
            return end == std::string_view::npos ? std::string()
                                                 : lower(s.substr(i + q.size(), end - i - q.size()));
        }
    const auto from = i;
    const auto stops = [&](char c) {
        return blank(c) || c == '"' || std::ranges::any_of(language.pairs, [&](auto p) { return c == p.first || c == p.second; });
    };
    while (i < s.size() && !stops(s[i]))
        ++i;
    return lower(s.substr(from, i - from));
}
// One folder boundary is already fixed at the start of both views.
bool glob(std::string_view p, std::string_view s)
{
    while (!p.empty())
    {
        if (p[0] == '*')
        {
            const bool cross = p.starts_with("**");
            p.remove_prefix(cross ? 2 : 1);
            if (cross && p.starts_with('/') && glob(p.substr(1), s)) // ** also stands for no folder at all
                return true;
            for (std::size_t i = 0;; ++i)
            {
                if (glob(p, s.substr(i)))
                    return true;
                if (i == s.size() || (!cross && s[i] == '/'))
                    return false;
            }
        }
        if (s.empty() || p[0] != s[0])
            return false;
        p.remove_prefix(1);
        s.remove_prefix(1);
    }
    return s.empty();
}
std::size_t literal(std::string_view pattern)
{
    return pattern.size() - std::size_t(std::ranges::count(pattern, '*'));
}
void put(std::string &out, char32_t c)
{
    if (c < 0x80)
        out += char(c);
    else if (c < 0x800)
    {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
    else
    {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}
std::optional<Problem> check_reading(const Language &language, std::string_view s, bool escapes, bool blocks)
{
    struct Open
    {
        char close;
        std::size_t offset, line;
    };
    std::vector<Open> stack;
    std::size_t line = 1;
    const auto advance = [&](std::size_t from, std::size_t to) {
        line += std::size_t(std::count(s.begin() + std::ptrdiff_t(from), s.begin() + std::ptrdiff_t(to), '\n'));
    };
    for (std::size_t i = 0; i < s.size();)
    {
        const auto rest = s.substr(i);
        const auto starts = [&](const std::string &mark) { return rest.starts_with(mark); };
        if (std::ranges::any_of(language.line_comments, starts))
        {
            i = std::min(s.find('\n', i), s.size());
            continue;
        }
        if (blocks)
        {
            const auto b = std::ranges::find_if(language.block_comments, [&](const auto &x) { return starts(x.first); });
            if (b != language.block_comments.end())
            {
                const auto end = s.find(b->second, i + b->first.size());
                if (end == std::string_view::npos)
                    return Problem{i, line, "This comment is never closed"};
                advance(i, end);
                i = end + b->second.size();
                continue;
            }
        }
        if (const auto q = std::ranges::find_if(language.quotes, starts); q != language.quotes.end())
        {
            std::size_t at = i + q->size();
            while (at < s.size() && !s.substr(at).starts_with(*q))
                at += escapes && s[at] == '\\' && at + 1 < s.size() ? 2 : 1;
            if (at >= s.size())
                return Problem{i, line, "This quote is never closed"};
            advance(i, at);
            i = at + q->size();
            continue;
        }
        const char c = s[i];
        for (const auto &[open, close] : language.pairs)
        {
            if (c == open)
                stack.push_back({close, i, line});
            else if (c == close)
            {
                if (stack.empty())
                    return Problem{i, line, std::string("This ") + c + " closes nothing"};
                if (stack.back().close != c)
                    return Problem{i, line,
                                   std::string("Expected ") + stack.back().close + " for line " +
                                       std::to_string(stack.back().line) + " but found " + c};
                stack.pop_back();
            }
        }
        line += c == '\n';
        ++i;
    }
    if (!stack.empty())
        return Problem{stack.back().offset, stack.back().line,
                       std::string("Missing ") + stack.back().close + " for this bracket"};
    return {};
}
}

Profile parse_profile(std::string_view json)
{
    Profile p;
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError() || !d.IsObject())
    {
        p.error = d.HasParseError() ? std::string("The file kind list is not valid JSON: ") +
                                          rapidjson::GetParseError_En(d.GetParseError())
                                    : "The file kind list is not a JSON object";
        return p;
    }
    if (const auto *v = member(d, "probe_bytes"); v && v->IsUint())
        p.probe_bytes = v->GetUint();
    if (const auto *v = member(d, "languages"); v && v->IsArray())
        for (const auto &o : v->GetArray())
        {
            Language l;
            l.id = text_of(o, "id");
            l.line_comments = list_of(o, "line_comments", false);
            l.quotes = list_of(o, "quotes", false);
            l.structured = flag_of(o, "structured");
            l.compiled = flag_of(o, "compiled");
            l.block_optional = flag_of(o, "block_comments_optional");
            const auto escapes = text_of(o, "escapes");
            l.escapes = escapes == "either" ? Escapes::Either : escapes == "always" ? Escapes::Always : Escapes::Never;
            if (const auto *b = member(o, "block_comments"); b && b->IsArray())
                for (const auto &e : b->GetArray())
                    if (e.IsArray() && e.Size() == 2 && e[0].IsString() && e[1].IsString() && e[0].GetStringLength() &&
                        e[1].GetStringLength())
                        l.block_comments.emplace_back(e[0].GetString(), e[1].GetString());
            for (const auto &pair : list_of(o, "pairs", false))
                if (pair.size() == 2)
                    l.pairs.emplace_back(pair[0], pair[1]);
            p.languages.push_back(std::move(l));
        }
    const auto fail = [&](std::string why) {
        p.error = std::move(why);
        return p;
    };
    if (const auto *v = member(d, "kinds"); v && v->IsArray())
        for (const auto &o : v->GetArray())
        {
            Kind k;
            k.id = text_of(o, "id");
            k.label = text_of(o, "label");
            k.editor = text_of(o, "editor");
            k.compile = flag_of(o, "compile");
            k.binary = flag_of(o, "binary");
            const auto id = text_of(o, "language");
            const auto l = std::ranges::find(p.languages, id, &Language::id);
            if (k.id.empty() || k.label.empty() || l == p.languages.end())
                return fail("File kind \"" + k.id + "\" needs an id, a label and a listed language");
            k.language = std::size_t(l - p.languages.begin());
            if (std::ranges::find(p.kinds, k.id, &Kind::id) != p.kinds.end())
                return fail("File kind \"" + k.id + "\" is listed twice");
            if (const auto *m = member(o, "match"); m && m->IsArray())
                for (const auto &r : m->GetArray())
                {
                    Rule rule{list_of(r, "extensions", true), list_of(r, "paths", true), list_of(r, "first_token", true)};
                    if (rule.extensions.empty() && rule.paths.empty() && rule.first_tokens.empty())
                        return fail("File kind \"" + k.id + "\" has a rule without a criterion");
                    k.rules.push_back(std::move(rule));
                }
            p.kinds.push_back(std::move(k));
        }
    const auto *fallback = member(d, "fallback");
    const auto find = [&](const char *key) {
        const auto id = fallback ? text_of(*fallback, key) : std::string();
        return std::size_t(std::ranges::find(p.kinds, id, &Kind::id) - p.kinds.begin());
    };
    p.text = find("text");
    p.binary = find("binary");
    if (p.kinds.empty() || p.text == p.kinds.size() || p.binary == p.kinds.size() || !p.probe_bytes)
        return fail("The file kind list needs kinds, both fallback kinds and probe_bytes");
    return p;
}
const Profile &profile()
{
    static const Profile loaded = [] {
        const auto path = profile_path("textdata/file-kinds.json");
        std::ifstream in(path, std::ios::binary);
        if (path.empty() || !in)
        {
            Profile p;
            p.error = "The file kind list textdata/file-kinds.json is missing from this installation";
            return p;
        }
        return parse_profile(std::string(std::istreambuf_iterator<char>(in), {}));
    }();
    return loaded;
}
bool path_matches(std::string_view pattern, std::string_view path)
{
    for (std::size_t at = 0;;)
    {
        if (glob(pattern, path.substr(at)))
            return true;
        at = path.find('/', at);
        if (at == std::string_view::npos)
            return false;
        ++at;
    }
}
std::string read_head(const std::filesystem::path &path, std::size_t bytes)
{
    std::ifstream in(path, std::ios::binary);
    std::string out(bytes, '\0');
    in.read(out.data(), std::streamsize(bytes));
    out.resize(std::size_t(std::max<std::streamsize>(in.gcount(), 0)));
    return out;
}
std::size_t classify(const Profile &p, const std::filesystem::path &path, const Head &head)
{
    const auto wide = path.generic_u8string();
    const auto name = lower({reinterpret_cast<const char *>(wide.data()), wide.size()});
    const auto slash = name.rfind('/');
    const auto file = std::string_view(name).substr(slash == std::string::npos ? 0 : slash + 1);

    std::string raw, text;
    bool have = false, binary = false;
    const auto probe = [&] {
        if (have)
            return;
        have = true;
        raw = head ? head() : std::string();
        if (has_utf16_mark(raw))
        {
            raw.resize(raw.size() & ~std::size_t(1)); // the read window may cut a code unit
            if (auto wide_text = decode_utf16(raw))
                text = std::move(wide_text->text);
            else
                binary = true;
            return;
        }
        binary = raw.find('\0') != std::string::npos;
        text = raw.starts_with("\xEF\xBB\xBF") ? raw.substr(3) : raw;
    };
    using Score = std::tuple<std::size_t, std::size_t, bool>; // path text, extension text, first word
    std::optional<Score> best;
    std::size_t winner = p.text;
    for (std::size_t k = 0; k < p.kinds.size(); ++k)
        for (const auto &rule : p.kinds[k].rules)
        {
            Score score{0, 0, !rule.first_tokens.empty()};
            bool path_ok = rule.paths.empty(), extension_ok = rule.extensions.empty();
            for (const auto &pattern : rule.paths)
                if (literal(pattern) >= std::get<0>(score) && path_matches(pattern, name))
                {
                    path_ok = true;
                    std::get<0>(score) = literal(pattern);
                }
            for (const auto &extension : rule.extensions)
                if (extension.size() >= std::get<1>(score) && file.ends_with(extension))
                {
                    extension_ok = true;
                    std::get<1>(score) = extension.size();
                }
            if (!path_ok || !extension_ok || (best && score <= *best))
                continue;
            if (!rule.first_tokens.empty())
            {
                probe();
                if (binary || std::ranges::find(rule.first_tokens, first_token(text, p.languages[p.kinds[k].language])) ==
                                  rule.first_tokens.end())
                    continue;
            }
            best = score;
            winner = k;
        }
    if (!best)
    {
        probe();
        return binary ? p.binary : p.text;
    }
    return winner;
}
std::size_t classify(const Profile &p, const std::filesystem::path &path)
{
    return classify(p, path, [&] { return read_head(path, p.probe_bytes); });
}

bool has_utf16_mark(std::string_view raw)
{
    return raw.starts_with("\xFF\xFE") || raw.starts_with("\xFE\xFF");
}
std::optional<Utf16> decode_utf16(std::string_view raw)
{
    if (!has_utf16_mark(raw) || raw.size() % 2)
        return {};
    Utf16 out;
    out.big_endian = raw[0] == '\xFE';
    out.text.reserve(raw.size());
    const auto unit = [&](std::size_t i) {
        const auto a = static_cast<unsigned char>(raw[i]), b = static_cast<unsigned char>(raw[i + 1]);
        return char32_t(out.big_endian ? a << 8 | b : b << 8 | a);
    };
    for (std::size_t i = 2; i < raw.size(); i += 2)
    {
        auto c = unit(i);
        if (!c)
            return {};
        if (c >= 0xD800 && c < 0xDC00 && i + 2 < raw.size())
            if (const auto next = unit(i + 2); next >= 0xDC00 && next < 0xE000)
            {
                c = 0x10000 + ((c - 0xD800) << 10) + (next - 0xDC00);
                i += 2;
            }
        put(out.text, c);
    }
    return out;
}
std::string encode_utf16(std::string_view s, bool big_endian)
{
    std::string out;
    out.reserve(s.size() * 2 + 2);
    const auto unit = [&](char32_t c) {
        const char high = char(c >> 8 & 0xFF), low = char(c & 0xFF);
        out += big_endian ? high : low;
        out += big_endian ? low : high;
    };
    unit(0xFEFF);
    for (std::size_t i = 0; i < s.size();)
    {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        char32_t value = n == 1 ? c : c & (0x7Fu >> n);
        for (std::size_t k = 1; k < n && i + k < s.size(); ++k)
            value = value << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
        i += n;
        if (value >= 0x10000)
        {
            unit(0xD800 + ((value - 0x10000) >> 10));
            unit(0xDC00 + ((value - 0x10000) & 0x3FF));
        }
        else
            unit(value);
    }
    return out;
}

std::optional<Problem> check_structure(const Language &language, std::string_view text)
{
    if (!language.structured)
        return {};
    std::optional<Problem> furthest;
    for (const bool escapes : {false, true})
    {
        if ((language.escapes == Escapes::Never && escapes) || (language.escapes == Escapes::Always && !escapes))
            continue;
        for (const bool blocks : {true, false})
        {
            if (!blocks && !(language.block_optional && !language.block_comments.empty()))
                continue;
            auto problem = check_reading(language, text, escapes, blocks);
            if (!problem)
                return {};
            if (!furthest || problem->offset > furthest->offset)
                furthest = std::move(problem);
        }
    }
    return furthest;
}
}
