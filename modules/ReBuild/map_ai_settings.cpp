#include "modules/ReBuild/map_ai_settings.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/scratch.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;
[[noreturn]] void fail(const std::string &why)
{
    throw std::runtime_error(why);
}
std::string low(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; });
    return out;
}
std::string shown(const fs::path &p)
{
    const auto u = p.generic_u8string();
    return {u.begin(), u.end()};
}
struct Rule
{
    std::vector<std::string> search, select;
    std::string folder, index, import_key, class_key, base_key, prefix, archive;
    // Settings keys whose value names a record of another file in the settings folder.
    struct Records
    {
        std::string key, file, name_key;
    };
    std::vector<Records> records;
};
const Rule &rule()
{
    static const Rule r = [] {
        using rb_profile::member;
        const auto *ai = member(rb_profile_json("rebuild/npc-game-data.json"), "aisettings");
        Rule out;
        if (!ai)
            return out;
        const auto text = [&](const char *k) { return std::string(rb_profile::text(*ai, k)); };
        out.search = rb_profile::strings(member(ai, "search"));
        out.select = rb_profile::strings(member(ai, "select_keys"));
        out.folder = text("folder");
        out.index = text("index");
        out.import_key = text("import_key");
        out.class_key = text("class_key");
        out.base_key = text("base_key");
        out.prefix = text("override_prefix");
        out.archive = text("archive_folder");
        if (const auto *records = member(ai, "record_keys"); records && records->IsObject())
            for (const auto &m : records->GetObject())
                out.records.push_back({m.name.GetString(), std::string(rb_profile::text(m.value, "file")),
                                       std::string(rb_profile::text(m.value, "name_key"))});
        return out;
    }();
    return r;
}
// KeyValues tokens with their place in the text, so an edit can leave everything else alone.
struct Token
{
    enum Kind
    {
        End,
        Open,
        Close,
        Text,
        Condition
    } kind{End};
    std::string text;
    std::size_t begin{}, end{};
};
struct Lexer
{
    std::string_view s;
    std::size_t i{};
    Token next()
    {
        for (; i < s.size(); ++i)
        {
            if (s.substr(i, 2) == "//")
            {
                i = std::min(s.find('\n', i), s.size());
                if (i == s.size())
                    break;
            }
            else if (static_cast<unsigned char>(s[i]) > ' ' && s.substr(i, 3) != "\xef\xbb\xbf")
                break;
            else if (s[i] == '\xef')
                i += 2;
        }
        Token t;
        t.begin = t.end = i;
        if (i >= s.size())
            return t;
        const char c = s[i];
        if (c == '{' || c == '}')
        {
            t.kind = c == '{' ? Token::Open : Token::Close;
            ++i;
        }
        else if (c == '[')
        {
            t.kind = Token::Condition;
            const auto e = s.find(']', i);
            i = e == s.npos ? s.size() : e + 1;
        }
        else if (c == '"')
        {
            t.kind = Token::Text;
            for (++i; i < s.size() && s[i] != '"'; ++i)
                t.text += s[i] == '\\' && i + 1 < s.size() ? s[++i] : s[i];
            i = std::min(i + 1, s.size());
        }
        else
        {
            t.kind = Token::Text;
            while (i < s.size() && static_cast<unsigned char>(s[i]) > ' ' && s[i] != '{' && s[i] != '}' &&
                   s[i] != '"' && s[i] != '[')
                t.text += s[i++];
        }
        t.end = i;
        return t;
    }
    Token peek() const
    {
        auto copy = *this;
        return copy.next();
    }
    void skip_block() // after its opening brace
    {
        for (std::size_t depth = 1; depth;)
        {
            const auto t = next();
            if (t.kind == Token::End)
                fail("a block is not closed");
            depth += t.kind == Token::Open ? 1 : 0;
            depth -= t.kind == Token::Close ? 1 : 0;
        }
    }
};
struct Row
{
    std::string key;
    Token value;
    bool block{}, conditional{};
};
struct Settings
{
    std::vector<std::string> bases; // files the base directive includes
    std::vector<Row> rows;          // of the first block, in order
    std::size_t open{};             // just after its opening brace
    bool found{};
};
Settings parse(std::string_view text)
{
    Settings out;
    Lexer lex{text};
    // Reads the value after a key: an optional condition, a value or a block, an optional condition on the same line.
    const auto value_of = [&](Row &row) {
        auto t = lex.next();
        if (t.kind == Token::Condition)
            row.conditional = true, t = lex.next();
        row.block = t.kind == Token::Open;
        if (!row.block && t.kind != Token::Text)
            fail("the key " + row.key + " has no value");
        row.value = t;
        if (!row.block)
            if (const auto tag = lex.peek(); tag.kind == Token::Condition &&
                                             text.substr(t.end, tag.begin - t.end).find('\n') == text.npos)
                row.conditional = true, lex.next();
    };
    for (auto t = lex.next(); t.kind != Token::End; t = lex.next())
    {
        if (t.kind != Token::Text)
            fail("it is not a KeyValues file");
        Row top;
        top.key = t.text;
        value_of(top);
        if (!top.block)
        {
            if (low(top.key) == low(rule().base_key))
                out.bases.push_back(top.value.text);
            continue;
        }
        if (out.found)
        {
            lex.skip_block();
            continue;
        }
        out.found = true;
        out.open = top.value.end;
        for (t = lex.next(); t.kind != Token::Close; t = lex.next())
        {
            if (t.kind != Token::Text)
                fail("its settings block is damaged");
            Row row;
            row.key = t.text;
            value_of(row);
            if (row.block)
                lex.skip_block();
            out.rows.push_back(std::move(row));
        }
    }
    return out;
}
bool read_text(const fs::path &file, std::string &out)
{
    std::ifstream f(file, std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return !f.bad();
}
bool plain_token(std::string_view s)
{
    return !s.empty() && std::none_of(s.begin(), s.end(), [](char c) {
        return static_cast<unsigned char>(c) <= ' ' || std::string_view("\"\\{}[]").find(c) != std::string_view::npos;
    });
}
bool plain_value(std::string_view s)
{
    return !s.empty() && std::none_of(s.begin(), s.end(), [](char c) {
        return static_cast<unsigned char>(c) < ' ' || c == '"' || c == '\\';
    });
}
// The names of a file's top-level RSON records: the value after each `<name_key>:`.
std::set<std::string> record_names(std::string_view text, std::string_view name_key)
{
    std::set<std::string> out;
    const auto wanted = low(name_key) + ':';
    Lexer lex{text};
    for (auto t = lex.next(); t.kind != Token::End; t = lex.next())
        if (t.kind == Token::Text && low(t.text) == wanted)
            if (const auto value = lex.peek(); value.kind == Token::Text)
                out.insert(low(value.text));
    return out;
}
} // namespace

void AiSettingsRequests::collect(const Entity &entity)
{
    const auto &r = rule();
    if (r.prefix.empty())
        return;
    const auto prefix = low(r.prefix);
    std::string profile, npc;
    for (const auto &[name, value] : entity.properties)
    {
        if (value.empty() || !low(name).starts_with(prefix))
            continue;
        if (profile.empty())
        {
            for (const auto &key : r.select)
                if (profile = entity.property(key); !profile.empty())
                    break;
            if (profile.empty())
                profile = entity.property("classname");
            npc = entity.property("targetname");
            npc = npc.empty() ? "an NPC with the settings " + profile : "the NPC " + npc;
        }
        const auto key = name.substr(prefix.size());
        if (!plain_token(key) || !plain_value(value))
            fail("The NPC settings key " + name + " of " + npc + " has a name or value the settings file cannot hold.");
        auto &wanted = profiles_[low(profile)];
        wanted.name = profile;
        const auto [at, added] = wanted.keys.emplace(low(key), Value{key, value, npc});
        if (!added && at->second.value != value)
            fail("The game has 1 set of settings per NPC type. " + npc + " sets " + key + " to " + value + ", but " +
                 at->second.npc + " sets it to " + at->second.value + " for " + profile +
                 ". Use the same value, or give 1 of them another settings type.");
    }
}

std::string edit_ai_settings(std::string_view text, const std::vector<std::pair<std::string, std::string>> &values)
{
    const auto parsed = parse(text);
    if (!parsed.found)
        fail("it has no settings block");
    struct Edit
    {
        std::size_t begin, end;
        std::string text;
    };
    std::vector<Edit> edits;
    const std::string line = text.find("\r\n") != text.npos ? "\r\n" : "\n";
    std::string added;
    for (const auto &[key, value] : values)
    {
        if (!plain_token(key) || !plain_value(value))
            fail("the key " + key + " has a name or value the settings file cannot hold");
        const auto quoted = '"' + value + '"';
        bool always = false; // set by a row without a condition
        for (const auto &row : parsed.rows)
        {
            if (low(row.key) != low(key))
                continue;
            if (row.block)
                fail("the key " + key + " is a block, not a value");
            always |= !row.conditional;
            if (row.value.text != value)
                edits.push_back({row.value.begin, row.value.end, quoted});
        }
        if (!always)
            added += line + '\t' + key + "\t\t" + quoted;
    }
    if (!added.empty())
        edits.push_back({parsed.open, parsed.open, added});
    std::sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.begin > b.begin; });
    std::string out(text);
    for (const auto &e : edits)
        out.replace(e.begin, e.end - e.begin, e.text);
    return out;
}

std::vector<AiSettingsFile> build_ai_settings(const AiSettingsRequests &requests, const std::vector<fs::path> &installs)
{
    std::vector<AiSettingsFile> out;
    if (requests.profiles().empty())
        return out;
    const auto &r = rule();
    if (r.archive.empty() || r.index.empty() || r.import_key.empty())
        fail("foundation/profiles/rebuild/npc-game-data.json does not say where NPC settings live.");
    fs::path folder;
    std::string index;
    for (const auto &game : installs)
    {
        for (const auto &sub : r.search)
        {
            const auto at = (sub.empty() ? game : game / fs::path(sub)) / fs::path(r.folder);
            std::error_code ec;
            if (!game.empty() && fs::is_regular_file(at / r.index, ec) && read_text(at / r.index, index))
            {
                folder = at;
                break;
            }
        }
        if (!folder.empty())
            break;
    }
    if (folder.empty())
        fail("An NPC changes its settings, but no game folder with NPC settings (" + r.folder + "/" + r.index +
             ") was found. Set the game folder in Settings.");
    struct Known
    {
        std::string file, name, text;
        Settings settings;
        std::string damage;
    };
    std::map<std::string, Known> known; // by lower-case profile name
    for (const auto &row : parse(index).rows)
    {
        if (row.block || low(row.key) != low(r.import_key))
            continue;
        const auto relative = checked_relative(row.value.text);
        Known k;
        k.file = shown(relative);
        k.name = shown(relative.stem());
        if (!read_text(folder / relative, k.text))
            continue;
        try
        {
            k.settings = parse(k.text);
        }
        catch (const std::exception &e)
        {
            k.damage = e.what();
        }
        known.emplace(low(k.name), std::move(k));
    }
    const auto defines = [](const Known &k, const std::string &key) {
        return std::any_of(k.settings.rows.begin(), k.settings.rows.end(),
                           [&](const Row &row) { return low(row.key) == key; });
    };
    for (const auto &[id, profile] : requests.profiles())
    {
        const auto found = known.find(id);
        if (found == known.end())
            fail("The game has no NPC settings named " + profile.name + " in " + shown(folder / r.index) + ".");
        const auto &k = found->second;
        std::vector<std::pair<std::string, std::string>> values;
        std::string list, unused;
        std::set<std::string> heirs;
        for (const auto &[key, value] : profile.keys)
        {
            values.emplace_back(value.key, value.value);
            list += (list.empty() ? "" : ", ") + value.key + " " + value.value;
            if (std::none_of(known.begin(), known.end(), [&](const auto &x) { return defines(x.second, key); }))
                unused += (unused.empty() ? "" : ", ") + value.key;
            // Settings that take this key from the changed file, through BaseClass or an include.
            std::set<std::string> from{id};
            for (bool grew = true; grew;)
            {
                grew = false;
                for (const auto &[other, x] : known)
                {
                    if (from.contains(other) || defines(x, key))
                        continue;
                    bool inherits = std::any_of(x.settings.bases.begin(), x.settings.bases.end(), [&](const auto &b) {
                        return from.contains(low(shown(fs::path(b).stem())));
                    });
                    for (const auto &row : x.settings.rows)
                        inherits |= !row.block && low(row.key) == low(r.class_key) && from.contains(low(row.value.text));
                    if (inherits)
                    {
                        from.insert(other);
                        heirs.insert(x.name);
                        grew = true;
                    }
                }
            }
        }
        AiSettingsFile file;
        file.route = r.archive + '/' + k.file;
        file.origin = folder / fs::path(k.file);
        try
        {
            if (!k.damage.empty())
                fail(k.damage);
            const auto text = edit_ai_settings(k.text, values);
            file.bytes.assign(text.begin(), text.end());
        }
        catch (const std::exception &e)
        {
            fail("The NPC settings " + shown(file.origin) + " cannot be changed: " + e.what() + ".");
        }
        file.note = "NPC settings " + k.name + " on this map: " + list + ". This applies to every " + k.name;
        for (const auto &name : heirs)
            file.note += ", " + name;
        file.note += " on the map.";
        if (!unused.empty())
            file.note += " No NPC settings of the game use " + unused + "; check the spelling.";
        for (const auto &records : r.records)
        {
            const auto asked = profile.keys.find(low(records.key));
            std::string list_text;
            if (asked == profile.keys.end())
                continue;
            if (!read_text(folder / fs::path(records.file), list_text))
                file.note += " Warning: " + records.file + " was not found, so " + asked->second.key + " " +
                             asked->second.value + " of " + asked->second.npc + " could not be checked.";
            else if (!record_names(list_text, records.name_key).contains(low(asked->second.value)))
                file.note += " Warning: " + asked->second.npc + " asks for " + asked->second.key + " " +
                             asked->second.value + ", but " + records.file + " has no record with that name.";
        }
        out.push_back(std::move(file));
    }
    return out;
}

void test_map_ai_settings()
{
    const auto need = [](bool good, const char *why) {
        if (!good)
            fail(std::string("AI settings: ") + why);
    };
    const auto refused = [](auto &&work) {
        try
        {
            work();
        }
        catch (const std::exception &)
        {
            return true;
        }
        return false;
    };
    const std::string stock = "#base \"base.txt\"\r\nnpc_a // {\r\n{\r\n\tkeep\t#TITLE // note }\r\n\tFlag 0 [$mp]\r\n\t\"Flag\" "
                              "\"2\" [$sp]\r\n\tspeed\t5.0\r\n\tnested { speed 1 }\r\n}\r\n";
    need(edit_ai_settings(stock, {{"SPEED", "5.0"}}) == stock, "an equal value changed the file");
    need(edit_ai_settings(stock, {{"speed", "7"}}) ==
             std::string(stock).replace(stock.find("5.0"), 3, "\"7\""),
         "a value edit touched other text");
    auto expected = stock;
    expected.replace(expected.find("\"2\""), 3, "\"1\"");
    expected.replace(expected.find("0 [$mp]"), 1, "\"1\"");
    expected.insert(expected.find("{\r\n\tkeep") + 1, "\r\n\tflag\t\t\"1\"");
    need(edit_ai_settings(stock, {{"flag", "1"}}) == expected, "conditional rows were not all set");
    need(refused([&] { edit_ai_settings(stock, {{"nested", "1"}}); }), "a block was replaced by a value");
    need(refused([&] { edit_ai_settings("npc_a { a 1", {{"a", "2"}}); }), "a damaged file was accepted");

    const auto &r = rule();
    need(!r.prefix.empty() && !r.archive.empty() && !r.select.empty(), "npc-game-data.json lacks the override keys");
    const auto npc = [&](const std::string &profile, const std::string &value) {
        Entity e;
        e.properties = {{"classname", "npc_a"}, {r.prefix + "Flag", value}};
        if (!profile.empty())
            e.properties.emplace_back(r.select.front(), profile);
        return e;
    };
    AiSettingsRequests requests;
    requests.collect(npc("", "1"));
    requests.collect(npc("npc_a", "1"));
    requests.collect(npc("npc_c", "0"));
    need(requests.profiles().size() == 2, "the class did not name the profile");
    need(refused([&] { requests.collect(npc("npc_a", "0")); }), "a conflicting value was accepted");

    // A game with 3 profiles: npc_b inherits through BaseClass, npc_c sets the key itself.
    const auto game = new_scratch_folder("resource-ai-settings");
    struct Remove
    {
        const fs::path &path;
        ~Remove()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } remove{game};
    const auto folder = game / fs::path(r.search.back()) / fs::path(r.folder);
    fs::create_directories(folder);
    const auto write = [&](const std::string &name, const std::string &text) {
        std::ofstream(folder / name, std::ios::binary | std::ios::trunc) << text;
    };
    std::string listing = "classes\n{\n";
    for (const char *name : {"npc_a.txt", "npc_b.txt", "npc_c.txt"})
        listing += '\t' + r.import_key + ' ' + name + '\n';
    write(r.index, listing + "}\n");
    write("npc_a.txt", "npc_a\n{\n\tspeed 5\n}\n");
    write("npc_b.txt", "npc_b\n{\n\t" + r.class_key + " npc_a\n}\n");
    write("npc_c.txt", "npc_c\n{\n\tflag 1\n}\n");
    const auto files = build_ai_settings(requests, {fs::path(), game / "absent", game});
    need(files.size() == 2 && files[0].route == r.archive + "/npc_a.txt", "wrong files were built");
    need(std::string(files[0].bytes.begin(), files[0].bytes.end()) == "npc_a\n{\n\tFlag\t\t\"1\"\n\tspeed 5\n}\n",
         "a missing key was not added to the profile block");
    need(std::string(files[1].bytes.begin(), files[1].bytes.end()) == "npc_c\n{\n\tflag \"0\"\n}\n",
         "an existing key was not replaced");
    need(files[0].note.find("npc_b") != std::string::npos && files[0].note.find("npc_c") == std::string::npos,
         "the note does not name the settings that inherit the change");
    AiSettingsRequests unknown;
    unknown.collect(npc("npc_missing", "1"));
    need(refused([&] { build_ai_settings(unknown, {game}); }), "an unknown profile was accepted");
}
}
