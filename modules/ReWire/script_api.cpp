#include "modules/ReWire/script_api.hpp"
#include "foundation/runtime_settings.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <set>
#include <stdexcept>

namespace rsr::script_api
{
namespace
{
namespace fs = std::filesystem;
using J = rapidjson::Value;
constexpr std::pair<const char *, unsigned> kSides[] = {{"server", side_server}, {"client", side_client}, {"ui", side_ui}};
constexpr const char *kSideNames[] = {"SERVER", "CLIENT", "UI"};

std::string lower(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return out;
}
std::string text_of(const J &o, const char *key)
{
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString(), it->value.GetStringLength())
                                                       : std::string();
}
bool word_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c & 0x80);
}
bool digit(char c)
{
    return c >= '0' && c <= '9';
}
bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}
enum class Token
{
    Word,
    Text, // comment, string or directive: [first, last)
    Mark, // one character
};
// Calls visit(kind, first, last, line) in order until it returns false. White space is not reported.
template <class F> void lex(std::string_view s, F visit)
{
    std::size_t line = 0;
    bool line_start = true;
    for (std::size_t i = 0; i < s.size();)
    {
        const char c = s[i];
        if (space(c))
        {
            if (c == '\n')
            {
                ++line;
                line_start = true;
            }
            ++i;
            continue;
        }
        const auto first = i, at = line;
        auto kind = Token::Mark;
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
        {
            i = std::min(s.find('\n', i), s.size());
            kind = Token::Text;
        }
        else if (c == '#' && line_start)
        {
            // A directive line ends at a comment, which is lexed on its own.
            while (i < s.size() && s[i] != '\n' && !(s[i] == '/' && i + 1 < s.size() && (s[i + 1] == '/' || s[i + 1] == '*')))
                ++i;
            kind = Token::Text;
        }
        else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*')
        {
            const auto end = s.find("*/", i + 2);
            i = end == std::string_view::npos ? s.size() : end + 2;
            kind = Token::Text;
        }
        else if (c == '"' || c == '\'')
        {
            const bool verbatim = c == '"' && i && s[i - 1] == '@';
            for (++i; i < s.size() && s[i] != c; ++i)
                if (s[i] == '\\' && !verbatim && i + 1 < s.size())
                    ++i;
            i = std::min(i + 1, s.size());
            kind = Token::Text;
        }
        else if (word_start(c))
        {
            while (i < s.size() && (word_start(s[i]) || digit(s[i])))
                ++i;
            kind = Token::Word;
        }
        else if (digit(c))
        {
            while (i < s.size() && (word_start(s[i]) || digit(s[i]) || s[i] == '.'))
                ++i;
        }
        else
            ++i;
        line_start = false;
        if (kind == Token::Text)
            line += std::size_t(std::count(s.begin() + std::ptrdiff_t(first), s.begin() + std::ptrdiff_t(i), '\n'));
        if (!visit(kind, first, i, at))
            return;
    }
}
std::string read_file(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("it cannot be opened");
    return std::string(std::istreambuf_iterator<char>(in), {});
}
std::string name_text(const fs::path &path)
{
    const auto s = path.u8string();
    return {reinterpret_cast<const char *>(s.data()), s.size()};
}
std::string trim(std::string_view s)
{
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    std::string out;
    for (const char c : s) // a declaration may span lines
        if (!space(c))
            out += c;
        else if (out.empty() || out.back() != ' ')
            out += ' ';
    return out;
}
std::vector<fs::path> folder_tables(const fs::path &folder)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (lower(name_text(it->path().extension())) == ".json")
            out.push_back(it->path());
    std::ranges::sort(out);
    return out;
}
}

std::string side_text(unsigned sides)
{
    if ((sides & side_all) == side_all)
        return "All VMs";
    std::string out;
    for (std::size_t i = 0; i < std::size(kSides); ++i)
        if (sides & kSides[i].second)
            out += (out.empty() ? "" : ", ") + std::string(kSideNames[i]);
    return out.empty() ? "Unknown VM" : out;
}
Signature signature(const Entry &e)
{
    Signature s;
    if (e.kind == "class")
    {
        s.text = "class " + e.name + (e.parent.empty() ? "" : " : " + e.parent);
        return s;
    }
    if (e.kind == "constant")
    {
        s.text = e.name + (e.value.empty() ? "" : " = " + e.value);
        return s;
    }
    s.text = (e.returns.empty() ? "" : e.returns + " ") + (e.owner.empty() ? "" : e.owner + ".") + e.name + "(";
    for (const auto &p : e.params)
    {
        s.text += s.params.empty() ? " " : ", ";
        const auto first = s.text.size();
        s.text += p.type;
        if (!p.name.empty())
            s.text += (p.type.empty() ? "" : " ") + p.name;
        if (!p.value.empty())
            s.text += " = " + p.value;
        s.params.emplace_back(first, s.text.size());
    }
    if (e.variadic)
    {
        s.text += s.params.empty() ? " " : ", ";
        s.params.emplace_back(s.text.size(), s.text.size() + 3);
        s.text += "...";
    }
    s.text += s.params.empty() ? ")" : " )";
    return s;
}
std::string call_text(const Entry &e)
{
    if (e.kind != "function" && e.kind != "method")
        return e.name;
    std::string out = e.name + "(";
    bool any = false;
    for (const auto &p : e.params)
    {
        if (!p.value.empty()) // the default applies
            break;
        out += (any ? ", " : " ") + (p.name.empty() ? p.type : p.name);
        any = true;
    }
    return out + (any ? " )" : ")");
}
std::string stub_text(const Entry &e)
{
    std::string out;
    unsigned covered = 0;
    for (std::size_t i = 0; i < e.stub.size(); ++i)
        if (!e.stub[i].empty() && !(covered & kSides[i].second))
        {
            unsigned same = 0;
            for (std::size_t k = i; k < e.stub.size(); ++k)
                if (e.stub[k] == e.stub[i])
                    same |= kSides[k].second;
            covered |= same;
            out += (out.empty() ? "" : ". ") + (same == e.sides ? std::string("This function ") : side_text(same) + ": ") +
                   e.stub[i];
        }
    return out.empty() ? out : out + " in this build of the game";
}

std::string read_table(std::string_view json, std::string_view origin, const fs::path &path, std::vector<Entry> &out)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError())
        return std::string("it is not valid JSON: ") + rapidjson::GetParseError_En(d.GetParseError());
    if (!d.IsObject() || text_of(d, "format") != "resource-script-api-v1")
        return "it is not a script API table";
    const auto list = d.FindMember("entries");
    if (list == d.MemberEnd() || !list->value.IsArray())
        return "it has no entries";
    const auto own = text_of(d, "origin");
    std::vector<Entry> rows;
    rows.reserve(list->value.Size());
    for (const auto &o : list->value.GetArray())
    {
        if (!o.IsObject())
            return "an entry is not an object";
        Entry e;
        e.name = text_of(o, "name");
        e.kind = text_of(o, "kind");
        e.owner = text_of(o, "class");
        e.parent = text_of(o, "parent");
        e.returns = text_of(o, "returns");
        e.help = text_of(o, "help");
        e.value = text_of(o, "value");
        e.origin = origin.empty() ? own : std::string(origin);
        e.types_only = text_of(o, "signature_source") == "types";
        e.path = path;
        if (e.name.empty() || e.kind.empty())
            return "an entry has no name or kind";
        if (const auto it = o.FindMember("variadic"); it != o.MemberEnd())
            e.variadic = it->value.IsBool() && it->value.GetBool();
        if (const auto it = o.FindMember("sides"); it != o.MemberEnd() && it->value.IsArray())
            for (const auto &v : it->value.GetArray())
                for (const auto &[name, bit] : kSides)
                    if (v.IsString() && std::string_view(v.GetString(), v.GetStringLength()) == name)
                        e.sides |= bit;
        if (const auto it = o.FindMember("params"); it != o.MemberEnd() && it->value.IsArray())
            for (const auto &v : it->value.GetArray())
                if (v.IsObject())
                    e.params.push_back({text_of(v, "type"), text_of(v, "name"), text_of(v, "default")});
        if (const auto it = o.FindMember("stub"); it != o.MemberEnd() && it->value.IsObject())
            for (std::size_t i = 0; i < std::size(kSides); ++i)
                e.stub[i] = text_of(it->value, kSides[i].first);
        rows.push_back(std::move(e));
    }
    out.insert(out.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
    return {};
}

void read_script(std::string_view s, const fs::path &path, std::vector<Entry> &out)
{
    struct T
    {
        std::size_t first, last, line;
        bool word;
    };
    std::vector<T> t;
    lex(s, [&](Token kind, std::size_t first, std::size_t last, std::size_t line) {
        // Text inside a parameter default matters only for the byte range, so it stays a token.
        if (kind != Token::Text || s[first] == '"' || s[first] == '\'')
            t.push_back({first, last, line, kind == Token::Word});
        return true;
    });
    const auto text = [&](std::size_t i) { return i < t.size() ? s.substr(t[i].first, t[i].last - t[i].first) : ""; };
    std::set<std::string, std::less<>> global;
    for (std::size_t i = 0; i + 2 < t.size(); ++i)
        if (text(i) == "global" && text(i + 1) == "function" && t[i + 2].word)
            global.emplace(text(i + 2));
    int depth = 0;
    for (std::size_t i = 0; i < t.size(); ++i)
    {
        const auto word = text(i);
        depth += (word == "{") - (word == "}");
        if (depth || word != "function" || (i && text(i - 1) == "global") || i + 2 >= t.size() || !t[i + 1].word ||
            text(i + 2) != "(")
            continue;
        const auto found = global.find(text(i + 1));
        if (found == global.end())
            continue;
        Entry e;
        e.name = *found;
        e.kind = "function";
        e.origin = "script";
        e.path = path;
        e.line = t[i + 1].line + 1;
        // The return type is what precedes the word function on its line.
        auto from = i;
        while (from && t[from - 1].line == t[i].line && text(from - 1) != "}" && text(from - 1) != ";")
            --from;
        if (from < i)
            e.returns = trim(s.substr(t[from].first, t[i].first - t[from].first));
        int nested = 0;
        std::size_t begin = i + 3, k = i + 3;
        const auto add = [&](std::size_t end) {
            if (end <= begin)
                return;
            if (text(begin) == "." || text(begin) == "...")
            {
                e.variadic = true;
                return;
            }
            Param p;
            std::size_t equals = begin;
            while (equals < end && text(equals) != "=")
                ++equals;
            if (equals + 1 < end)
                p.value = trim(s.substr(t[equals + 1].first, t[end - 1].last - t[equals + 1].first));
            p.name = text(equals - 1);
            if (equals - 1 > begin)
                p.type = trim(s.substr(t[begin].first, t[equals - 2].last - t[begin].first));
            e.params.push_back(std::move(p));
        };
        for (; k < t.size(); ++k)
        {
            const auto c = text(k);
            if (!nested && (c == ")" || c == ","))
            {
                add(k);
                begin = k + 1;
                if (c == ")")
                    break;
            }
            else
                nested += (c == "(" || c == "<" || c == "[" || c == "{") - (c == ")" || c == ">" || c == "]" || c == "}");
        }
        if (k < t.size())
        {
            i = k;
            out.push_back(std::move(e));
        }
    }
}

void Catalog::index()
{
    folded_.clear();
    help_.clear();
    order_.resize(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        folded_.push_back(lower(entries[i].name));
        help_.push_back(lower(entries[i].help + "\n" + entries[i].owner));
        order_[i] = i;
    }
    std::ranges::stable_sort(order_, [&](std::size_t a, std::size_t b) { return folded_[a] < folded_[b]; });
}
std::vector<std::size_t> Catalog::named(std::string_view name) const
{
    const auto key = lower(name);
    auto it = std::ranges::lower_bound(order_, key, {}, [&](std::size_t i) -> const std::string & { return folded_[i]; });
    std::vector<std::size_t> out;
    for (; it != order_.end() && folded_[*it] == key; ++it)
        out.push_back(*it);
    return out;
}
std::vector<std::size_t> Catalog::starting(std::string_view prefix, bool members) const
{
    const auto key = lower(prefix);
    auto it = std::ranges::lower_bound(order_, key, {}, [&](std::size_t i) -> const std::string & { return folded_[i]; });
    std::vector<std::size_t> out;
    for (; it != order_.end() && folded_[*it].starts_with(key); ++it)
        if (!entries[*it].absent && (entries[*it].kind == "method") == members && entries[*it].kind != "class")
            out.push_back(*it);
    return out;
}
std::vector<std::size_t> Catalog::search(std::string_view text, unsigned sides) const
{
    const auto key = lower(trim(text));
    std::vector<std::size_t> rank[3];
    for (const auto i : order_)
    {
        if (entries[i].absent || (entries[i].sides && !(entries[i].sides & sides)))
            continue;
        const auto at = folded_[i].find(key);
        if (at == 0)
            rank[0].push_back(i);
        else if (at != std::string::npos)
            rank[1].push_back(i);
        else if (help_[i].find(key) != std::string::npos)
            rank[2].push_back(i);
    }
    rank[0].insert(rank[0].end(), rank[1].begin(), rank[1].end());
    rank[0].insert(rank[0].end(), rank[2].begin(), rank[2].end());
    return std::move(rank[0]);
}

fs::path game_table_folder()
{
    return workspace_root() / "game-tables" / "script_api";
}
std::vector<fs::path> table_paths()
{
    std::vector<fs::path> out;
    if (const auto shipped = profile_path("script_api"); !shipped.empty())
        out = folder_tables(shipped);
    for (auto &p : folder_tables(game_table_folder()))
        out.push_back(std::move(p));
    return out;
}
// The plugins RUT installs by itself with a mod where a game lacks something: those of a mod.json with "neededWhen"
// (universal_bundled_mods.py). What they add counts as present, also before the first install.
static std::set<fs::path> needed_plugin_folders()
{
    std::set<fs::path> out;
    const auto root = install_root();
    for (const auto *kind : {"plugins", "mods"})
    {
        std::error_code ec;
        for (fs::directory_iterator it(root / kind, ec), end; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path() / "mod.json";
            std::error_code none;
            if (!fs::is_regular_file(path, none))
                continue;
            rapidjson::Document d;
            try
            {
                const auto text = read_file(path);
                d.Parse(text.data(), text.size());
            }
            catch (const std::exception &)
            {
                continue; // the list of mods reports it
            }
            if (d.HasParseError() || !d.IsObject() || !d.HasMember("neededWhen"))
                continue;
            if (const auto list = d.FindMember("plugins"); list != d.MemberEnd() && list->value.IsArray())
                for (const auto &name : list->value.GetArray())
                    if (name.IsString())
                        out.insert(root / "plugins" / fs::path(std::u8string(name.GetString(), name.GetString() + name.GetStringLength())));
        }
    }
    return out;
}
std::set<std::string, std::less<>> dll_names(const fs::path &game)
{
    using Names = std::set<std::string, std::less<>>;
    struct Known
    {
        std::uintmax_t size = 0;
        fs::file_time_type time;
        Names names;
    };
    static std::mutex lock;
    static std::map<fs::path, Known> cache;
    std::lock_guard guard(lock);
    Names out;
    const auto add = [&](const fs::directory_entry &file) {
        std::error_code ec;
        if (!file.is_regular_file(ec) || lower(name_text(file.path().extension())) != ".dll")
            return;
        const auto size = file.file_size(ec);
        const auto time = file.last_write_time(ec);
        auto &known = cache[file.path()];
        if (known.names.empty() || known.size != size || known.time != time)
        {
            known = {size, time, {}};
            try
            {
                const auto data = read_file(file.path());
                std::size_t first = 0;
                for (std::size_t i = 0; i < data.size(); ++i)
                {
                    const char c = data[i];
                    if ((!(c & 0x80) && word_start(c)) || digit(c) || c == '+' || c == '-' || c == '.')
                        continue;
                    if (!c && i - first > 1)
                        known.names.emplace(data, first, i - first);
                    first = i + 1;
                }
            }
            catch (const std::exception &)
            {
                return; // a DLL that cannot be read says nothing
            }
        }
        out.insert(known.names.begin(), known.names.end());
    };
    std::error_code ec;
    for (fs::directory_iterator it(game, ec), end; !ec && it != end; it.increment(ec))
        add(*it);
    for (fs::recursive_directory_iterator it(game / "bin", ec), end; !ec && it != end; it.increment(ec))
        add(*it);
    for (const auto &folder : needed_plugin_folders())
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            add(*it);
    return out;
}
Catalog build(const std::vector<fs::path> &files, const fs::path &game)
{
    Catalog c;
    const auto table = [&](const fs::path &path, std::string_view origin) {
        std::string why;
        try
        {
            why = read_table(read_file(path), origin, path, c.entries);
        }
        catch (const std::exception &e)
        {
            why = e.what();
        }
        if (!why.empty())
            c.problems.push_back(name_text(path.filename()) + " was not used: " + why);
    };
    for (const auto &path : table_paths())
        table(path, {});
    if (!game.empty())
        if (const auto names = dll_names(game);
            std::ranges::any_of(c.entries, [&](const Entry &e) { return e.origin == "sdk" && names.contains(e.name); }))
            for (auto &e : c.entries)
                e.absent = e.origin == "sdk" && !names.contains(e.name);
    c.game = std::ranges::any_of(c.entries, [](const Entry &e) { return e.origin == "game"; });
    for (const auto &path : files)
    {
        const auto name = lower(name_text(path.filename()));
        if (name.ends_with(".script_api.json"))
            table(path, "plugin");
        else if (name.ends_with(".nut") || name.ends_with(".gnut"))
            try
            {
                read_script(read_file(path), path, c.entries);
            }
            catch (const std::exception &e)
            {
                c.problems.push_back(name_text(path.filename()) + " was not read: " + e.what());
            }
    }
    c.index();
    return c;
}

std::vector<Word> words(std::string_view s)
{
    std::vector<Word> out;
    bool dot = false, function = false, last_word = false;
    lex(s, [&](Token kind, std::size_t first, std::size_t last, std::size_t line) {
        if (kind == Token::Text && s[first] != '"' && s[first] != '\'') // comments and directives separate nothing
            return true;
        if (kind == Token::Word)
        {
            out.push_back({first, last, line, dot, false, function});
            function = s.substr(first, last - first) == "function";
        }
        else
        {
            if (last_word && s[first] == '(' && !out.empty())
                out.back().call = true;
            function = false;
        }
        last_word = kind == Token::Word;
        dot = kind == Token::Mark && s[first] == '.' && last == first + 1;
        return true;
    });
    return out;
}
std::vector<Piece> pieces(std::string_view s)
{
    std::vector<Piece> out;
    lex(s, [&](Token kind, std::size_t first, std::size_t last, std::size_t line) {
        const bool quoted = s[first] == '"' || s[first] == '\'';
        if (kind != Token::Text || quoted)
            out.push_back({kind == Token::Word    ? Piece::Name
                           : kind == Token::Text  ? Piece::String
                           : digit(s[first])      ? Piece::Number
                                                  : Piece::Mark,
                           first, last, line});
        return true;
    });
    return out;
}
std::optional<Word> word_at(std::string_view s, std::size_t offset)
{
    for (const auto &w : words(s))
        if (offset >= w.first && offset < w.last)
            return w;
        else if (w.first > offset)
            break;
    return {};
}
std::optional<Call> call_at(std::string_view s, std::size_t cursor)
{
    struct Open
    {
        char mark;
        std::optional<Word> word;
        std::size_t commas = 0;
    };
    std::vector<Open> open;
    std::optional<Word> last_word;
    bool dot = false;
    lex(s, [&](Token kind, std::size_t first, std::size_t last, std::size_t line) {
        if (first >= cursor)
            return false;
        if (kind == Token::Word)
            last_word = Word{first, last, line, dot, true, false};
        else if (kind == Token::Mark)
        {
            const char c = s[first];
            if (c == '(' || c == '[' || c == '{')
                open.push_back({c, c == '(' ? last_word : std::nullopt});
            else if ((c == ')' || c == ']' || c == '}') && !open.empty())
                open.pop_back();
            else if (c == ',' && !open.empty())
                ++open.back().commas;
        }
        if (kind != Token::Word && !(kind == Token::Text && s[first] != '"' && s[first] != '\''))
            last_word.reset();
        dot = kind == Token::Mark && s[first] == '.' && last == first + 1;
        return true;
    });
    // An array index or a grouping parenthesis inside an argument still belongs to the call around it.
    for (auto it = open.rbegin(); it != open.rend() && it->mark != '{'; ++it)
        if (it->word)
            return Call{*it->word, it->commas};
    return {};
}

std::vector<ScriptCondition> script_conditions(std::string_view text)
{
    std::vector<ScriptCondition> out;
    std::string s(text);
    for (auto at = s.find("/*"); at != std::string::npos; at = s.find("/*", at))
    {
        const auto end = s.find("*/", at + 2);
        s.erase(at, end == std::string::npos ? std::string::npos : end + 2 - at);
    }
    std::string condition;
    bool listing = false;
    for (std::size_t at = 0; at < s.size();)
    {
        const auto end = std::min(s.find('\n', at), s.size());
        auto line = std::string_view(s).substr(at, end - at);
        at = end + 1;
        if (const auto comment = line.find("//"); comment != std::string_view::npos)
            line = line.substr(0, comment);
        auto row = trim(line);
        if (row.empty())
            continue;
        const auto folded = lower(row);
        if (folded.starts_with("when:"))
        {
            condition = trim(std::string_view(row).substr(5));
            std::erase(condition, '"');
            listing = false;
            continue;
        }
        if (folded.starts_with("scripts:"))
        {
            listing = true;
            row = trim(std::string_view(row).substr(8));
        }
        if (!listing)
            continue;
        std::string item;
        const auto flush = [&] {
            if (!item.empty())
                out.push_back({lower(item), condition});
            item.clear();
        };
        for (const char c : row)
            if (c == '[' || c == ']' || c == ',' || c == '"' || space(c))
                flush();
            else
                item += c == '\\' ? '/' : c;
        flush();
        if (row.find(']') != std::string::npos)
            listing = false;
    }
    return out;
}

std::vector<SideHint> side_hints(std::string_view s, const std::array<std::vector<signed char>, 3> &state,
                                 unsigned file_sides, const Catalog &catalog)
{
    std::vector<SideHint> out;
    const auto all = words(s);
    std::set<std::string_view> own; // names this file declares itself
    for (const auto &w : all)
        if (w.defined)
            own.insert(s.substr(w.first, w.last - w.first));
    for (const auto &w : all)
    {
        const auto name = s.substr(w.first, w.last - w.first);
        if (!w.call || w.member || w.defined || own.contains(name))
            continue;
        unsigned sides = 0;
        bool judged = false, open = false, absent = false;
        for (const auto i : catalog.named(name))
        {
            const auto &e = catalog.entries[i];
            if (e.name != name || e.kind == "method")
                continue;
            if (e.absent)
            {
                absent = true;
                continue;
            }
            if (e.kind != "function" || !e.sides || e.origin == "script" || e.origin == "plugin")
                open = true;
            judged = true;
            sides |= e.sides;
        }
        if (absent && !judged)
            out.push_back({w.first, w.last, w.line, std::string(name) + " does not exist in the chosen game"});
        if (!judged || open)
            continue;
        unsigned compiled = 0;
        bool certain = true;
        for (std::size_t i = 0; i < state.size(); ++i)
        {
            const int v = w.line < state[i].size() ? state[i][w.line] : -1;
            certain = certain && v >= 0;
            compiled |= v == 1 ? kSides[i].second : 0;
        }
        if (!certain)
            continue;
        const unsigned missing = compiled & ~sides;
        // Without the script list, a file may be loaded by 1 VM only: judge just a call no VM can make.
        if (file_sides ? !(missing & file_sides) : !missing || (compiled & sides) || compiled == side_all)
            continue;
        const auto where = file_sides ? missing & file_sides : missing;
        out.push_back({w.first, w.last, w.line,
                       std::string(name) + " exists on " + side_text(sides) + ", but this line is compiled for " +
                           side_text(where)});
    }
    return out;
}
}
