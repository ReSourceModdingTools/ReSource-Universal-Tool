#include "foundation/map_parallel.hpp"
#include "modules/ReWire/rewire.hpp"
#include "modules/ReWire/text_file_kinds.hpp"
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <numeric>
#include <stdexcept>

namespace rsr::rewire
{
namespace fs = std::filesystem;
namespace
{
std::string name_of(const fs::path &path)
{
    auto s = path.filename().u8string();
    return {s.begin(), s.end()};
}

// Decodes one code point. Returns the byte length, or 0 for a malformed sequence.
std::size_t decode(std::string_view s, std::size_t at, char32_t &out)
{
    const auto lead = static_cast<unsigned char>(s[at]);
    if (lead < 0x80)
    {
        out = lead;
        return 1;
    }
    const std::size_t n = lead >= 0xC2 && lead < 0xE0   ? 2
                          : lead >= 0xE0 && lead < 0xF0 ? 3
                          : lead >= 0xF0 && lead < 0xF5 ? 4
                                                        : 0;
    if (!n || at + n > s.size())
        return 0;
    char32_t value = lead & (0x7F >> n);
    for (std::size_t i = 1; i < n; ++i)
    {
        const auto c = static_cast<unsigned char>(s[at + i]);
        if ((c & 0xC0) != 0x80)
            return 0;
        value = (value << 6) | (c & 0x3F);
    }
    if ((n == 3 && (value < 0x800 || (value >= 0xD800 && value < 0xE000))) ||
        (n == 4 && (value < 0x10000 || value > 0x10FFFF)))
        return 0;
    out = value;
    return n;
}
bool valid_utf8(std::string_view s)
{
    char32_t c;
    for (std::size_t i = 0; i < s.size();)
    {
        const auto n = decode(s, i, c);
        if (!n)
            return false;
        i += n;
    }
    return true;
}

struct Points
{
    std::vector<char32_t> value;
    std::vector<std::size_t> offset;
};
Points points(std::string_view s)
{
    Points p;
    p.value.reserve(s.size());
    p.offset.reserve(s.size() + 1);
    for (std::size_t i = 0; i < s.size();)
    {
        char32_t c;
        auto n = decode(s, i, c);
        if (!n)
        {
            c = static_cast<unsigned char>(s[i]);
            n = 1;
        }
        p.value.push_back(c);
        p.offset.push_back(i);
        i += n;
    }
    p.offset.push_back(s.size());
    return p;
}
char32_t fold(char32_t c)
{
    if (c < 0x80)
        return c >= 'A' && c <= 'Z' ? c + 32 : c;
    return c < 0x10000 ? char32_t(std::towlower(wint_t(c))) : c;
}
bool word(char32_t c)
{
    if (c < 0x80)
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    return c >= 0x10000 || std::iswalnum(wint_t(c));
}
}

bool is_script(const fs::path &path)
{
    auto ext = path.extension().wstring();
    for (auto &c : ext)
        c = wchar_t(std::towlower(c));
    return ext == L".nut" || ext == L".gnut" || ext == L".rson";
}

std::vector<fs::path> scan(const fs::path &folder, bool all_files, const std::atomic_bool *cancel)
{
    std::vector<fs::path> files;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec))
    {
        if (cancel && *cancel)
            break;
        std::error_code one;
        if (it->is_directory(one))
        {
            const auto name = it->path().filename().wstring();
            if (!name.empty() && name[0] == L'.')
                it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(one) && (all_files || is_script(it->path())))
            files.push_back(it->path());
    }
    std::sort(files.begin(), files.end(),
              [](const fs::path &a, const fs::path &b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return files;
}

Document load(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        throw std::runtime_error("Cannot open " + name_of(path));
    // One sized read instead of a per-character stream iterator (workspace search loads every script).
    const auto size = in.tellg();
    if (size < 0)
        throw std::runtime_error("Cannot read " + name_of(path));
    std::string raw(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!raw.empty() && !in.read(raw.data(), static_cast<std::streamsize>(raw.size())))
        throw std::runtime_error("Cannot read " + name_of(path));
    Document d;
    if (textkind::has_utf16_mark(raw)) // localization files; edited as UTF-8 and written back as they were
    {
        auto wide = textkind::decode_utf16(raw);
        if (!wide)
            throw std::runtime_error(name_of(path) + " is not a text file");
        raw = std::move(wide->text);
        d.utf16 = true;
        d.big_endian = wide->big_endian;
    }
    if (raw.find('\0') != std::string::npos)
        throw std::runtime_error(name_of(path) + " is not a text file");
    d.path = path;
    std::error_code ec;
    d.written = fs::last_write_time(path, ec);
    if (!d.utf16 && raw.starts_with("\xEF\xBB\xBF"))
    {
        d.bom = true;
        raw.erase(0, 3);
    }
    if (!d.utf16 && !valid_utf8(raw))
    {
        // Single byte text: every byte maps to the code point of the same value, and back on save.
        std::string wide;
        wide.reserve(raw.size() * 2);
        for (unsigned char c : raw)
        {
            if (c < 0x80)
                wide += char(c);
            else
            {
                wide += char(0xC0 | (c >> 6));
                wide += char(0x80 | (c & 0x3F));
            }
        }
        raw = std::move(wide);
        d.single_byte = true;
    }
    std::size_t lf = 0, crlf = 0;
    for (std::size_t i = 0; i < raw.size(); ++i)
        if (raw[i] == '\n')
        {
            ++lf;
            if (i && raw[i - 1] == '\r')
                ++crlf;
        }
    if (lf && lf == crlf)
    {
        std::size_t out = 0;
        for (std::size_t i = 0; i < raw.size(); ++i)
        {
            if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n')
                continue;
            raw[out++] = raw[i];
        }
        raw.resize(out);
        d.crlf = true;
    }
    d.text = std::move(raw);
    d.saved = d.text;
    return d;
}

void save(Document &d)
{
    std::string out;
    out.reserve(d.text.size() + d.text.size() / 16 + 3);
    if (d.bom)
        out = "\xEF\xBB\xBF";
    for (std::size_t i = 0; i < d.text.size();)
    {
        char c = d.text[i];
        if (c == '\n' && d.crlf)
        {
            if (!i || d.text[i - 1] != '\r')
                out += '\r';
            out += '\n';
            ++i;
            continue;
        }
        if (d.single_byte)
        {
            char32_t value;
            const auto n = decode(d.text, i, value);
            if (!n || value > 0xFF)
                throw std::runtime_error(name_of(d.path) +
                                         " cannot store 1 of the characters you typed. Use plain letters, or save "
                                         "the file as UTF-8 in another editor");
            out += char(static_cast<unsigned char>(value));
            i += n;
            continue;
        }
        out += c;
        ++i;
    }
    if (d.utf16)
        out = textkind::encode_utf16(out, d.big_endian);
    auto temporary = d.path;
    temporary += L".rut-save";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(out.data(), std::streamsize(out.size()));
        file.flush();
        if (!file)
        {
            std::error_code ec;
            file.close();
            fs::remove(temporary, ec);
            throw std::runtime_error("Cannot write " + name_of(d.path));
        }
    }
    if (!MoveFileExW(temporary.c_str(), d.path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        std::error_code ec;
        fs::remove(temporary, ec);
        throw std::runtime_error("Cannot replace " + name_of(d.path) + ". It may be read only, or open in "
                                                                     "another program");
    }
    std::error_code ec;
    d.written = fs::last_write_time(d.path, ec);
    d.saved = d.text;
}

std::vector<Match> find_all(std::string_view text, std::string_view query, const FindOptions &options,
                            const std::atomic_bool *cancel)
{
    std::vector<Match> found;
    if (query.empty() || text.empty())
        return found;
    auto q = points(query).value;
    if (options.match_case && (!options.close || options.differences <= 0 || q.size() <= 1) &&
        valid_utf8(query) && valid_utf8(text))
    {
        // Exact case-sensitive search on valid UTF-8 needs no code-point tables: UTF-8 is self-synchronizing,
        // so byte matches of a valid query start and end on code-point boundaries.
        const auto at = [&](std::size_t i) {
            char32_t c = U'?';
            decode(text, i, c);
            return c;
        };
        const auto before = [&](std::size_t i) {
            auto start = i - 1;
            while (start && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80)
                --start;
            return at(start);
        };
        const auto whole = [&](std::size_t a, std::size_t b) {
            return !options.whole_word || (!(a && word(before(a)) && word(at(a))) &&
                                           !(b < text.size() && word(before(b)) && word(at(b))));
        };
        for (auto i = text.find(query); i != std::string_view::npos;)
        {
            if (cancel && *cancel)
                break;
            if (whole(i, i + query.size()))
            {
                found.push_back({i, i + query.size(), 0});
                i = text.find(query, i + query.size());
            }
            else
            {
                // Step one whole code point, matching the code-point scan below.
                char32_t c;
                const auto n = decode(text, i, c);
                i = text.find(query, i + (n ? n : 1));
            }
        }
        return found;
    }
    auto t = points(text);
    if (!options.match_case)
    {
        for (auto &c : t.value)
            c = fold(c);
        for (auto &c : q)
            c = fold(c);
    }
    const auto n = t.value.size(), m = q.size();
    auto whole = [&](std::size_t a, std::size_t b) {
        if (!options.whole_word)
            return true;
        const auto original = [&](std::size_t i) {
            char32_t c = 0;
            if (!decode(text, t.offset[i], c))
                c = U'?';
            return c;
        };
        return !(a && word(original(a)) && word(original(a - 1))) &&
               !(b < n && word(original(b - 1)) && word(original(b)));
    };
    // A query of m characters with m differences would match anything.
    const int allowed = options.close ? std::clamp(options.differences, 0, int(m) - 1) : 0;
    if (!allowed)
    {
        for (std::size_t i = 0; i + m <= n;)
        {
            if ((i & 0xFFFF) == 0 && cancel && *cancel)
                break;
            if (std::equal(q.begin(), q.end(), t.value.begin() + i) && whole(i, i + m))
            {
                found.push_back({t.offset[i], t.offset[i + m], 0});
                i += m;
            }
            else
                ++i;
        }
        return found;
    }
    // Sellers approximate substring search: cost[i] is the fewest edits turning the first i query
    // characters into a substring ending here, and from[i] is where that substring starts.
    struct Candidate
    {
        std::size_t begin, end;
        int cost;
    };
    std::vector<Candidate> candidates;
    std::vector<int> cost(m + 1);
    std::vector<std::size_t> from(m + 1, 0);
    auto reset = [&](std::size_t at) {
        for (std::size_t i = 0; i <= m; ++i)
        {
            cost[i] = int(i);
            from[i] = at;
        }
    };
    reset(0);
    const bool single_line = query.find('\n') == std::string_view::npos;
    for (std::size_t j = 0; j < n; ++j)
    {
        if ((j & 0xFFFF) == 0 && cancel && *cancel)
            return found;
        if (single_line && (t.value[j] == '\n' || t.value[j] == '\r'))
        {
            reset(j + 1);
            continue;
        }
        int diagonal = cost[0];
        std::size_t diagonal_from = from[0];
        from[0] = j + 1;
        for (std::size_t i = 1; i <= m; ++i)
        {
            const int left = cost[i];
            const auto left_from = from[i];
            int best = diagonal + (q[i - 1] == t.value[j] ? 0 : 1);
            auto start = diagonal_from;
            if (left + 1 < best)
            {
                best = left + 1;
                start = left_from;
            }
            if (cost[i - 1] + 1 < best)
            {
                best = cost[i - 1] + 1;
                start = from[i - 1];
            }
            cost[i] = best;
            from[i] = start;
            diagonal = left;
            diagonal_from = left_from;
        }
        if (cost[m] <= allowed && from[m] <= j && whole(from[m], j + 1))
            candidates.push_back({from[m], j + 1, cost[m]});
    }
    // Keep the closest of the overlapping candidates.
    auto distance = [&](const Candidate &c) {
        const auto length = c.end - c.begin;
        return length > m ? length - m : m - length;
    };
    std::sort(candidates.begin(), candidates.end(), [&](const Candidate &a, const Candidate &b) {
        if (a.cost != b.cost)
            return a.cost < b.cost;
        if (distance(a) != distance(b))
            return distance(a) < distance(b);
        return a.begin < b.begin;
    });
    std::map<std::size_t, Candidate> kept;
    for (const auto &c : candidates)
    {
        auto after = kept.lower_bound(c.begin);
        if (after != kept.end() && after->second.begin < c.end)
            continue;
        if (after != kept.begin() && std::prev(after)->second.end > c.begin)
            continue;
        kept.emplace(c.begin, c);
    }
    found.reserve(kept.size());
    for (const auto &[at, c] : kept)
        found.push_back({t.offset[c.begin], t.offset[c.end], c.cost});
    return found;
}

std::string replace_matches(std::string_view text, const std::vector<Match> &matches, std::string_view replacement)
{
    std::string out;
    out.reserve(text.size());
    std::size_t at = 0;
    for (const auto &m : matches)
    {
        if (m.begin < at || m.end > text.size() || m.end < m.begin)
            continue;
        out.append(text.substr(at, m.begin - at));
        out.append(replacement);
        at = m.end;
    }
    out.append(text.substr(at));
    return out;
}

std::vector<FileMatch> search_files(const std::vector<fs::path> &files, const std::map<fs::path, std::string> &open,
                                    std::string_view query, const FindOptions &options, const std::atomic_bool *cancel,
                                    std::atomic_size_t *done)
{
    // Files are independent: load and search them in parallel, each into its own slot, then concatenate in
    // input order so the result is identical to a serial pass.
    std::vector<std::vector<FileMatch>> per_file(files.size());
    map::ParallelOptions shared;
    shared.memory_budget_bytes = map::map_parallel_max_memory; // a script is small beside what the search holds
    shared.bytes_per_worker = 1;
    map::map_parallel_for(files.size(), shared, [&](std::size_t index) {
        if (cancel && *cancel)
            return;
        const auto &path = files[index];
        auto &results = per_file[index];
        std::string loaded;
        const std::string *text = nullptr;
        if (auto it = open.find(path); it != open.end())
            text = &it->second;
        else
        {
            try
            {
                loaded = load(path).text;
                text = &loaded;
            }
            catch (const std::exception &)
            {
            }
        } // binary or unreadable
        if (text)
        {
            std::size_t line = 1, begin = 0;
            for (const auto &m : find_all(*text, query, options, cancel))
            {
                for (auto next = text->find('\n', begin); next != std::string::npos && next < m.begin;
                     next = text->find('\n', begin))
                {
                    begin = next + 1;
                    ++line;
                }
                auto end = text->find('\n', begin);
                if (end == std::string::npos)
                    end = text->size();
                if (end > begin && (*text)[end - 1] == '\r')
                    --end;
                FileMatch r{path, m, line, 1, text->substr(begin, end - begin), m.begin - begin};
                for (std::size_t i = begin; i < m.begin; ++i)
                    if ((static_cast<unsigned char>((*text)[i]) & 0xC0) != 0x80)
                        ++r.column;
                results.push_back(std::move(r));
            }
        }
        if (done)
            ++*done;
    });
    std::size_t total = 0;
    for (const auto &part : per_file)
        total += part.size();
    std::vector<FileMatch> results;
    results.reserve(total);
    for (auto &part : per_file)
        std::move(part.begin(), part.end(), std::back_inserter(results));
    return results;
}
}
