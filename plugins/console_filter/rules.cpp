#include "rules.hpp"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace
{
constexpr char kSpace[] = " \t\r\n";
constexpr char kBom[] = "\xEF\xBB\xBF";
constexpr char kIntro[] =
    "# Console lines to hide. 1 rule per line:\n"
    "#   hide <text>   hides every line that contains the text\n"
    "#   keep <text>   shows a line even when a hide rule matches it\n"
    "#   off hide <text> or off keep <text>   a rule that is turned off\n"
    "# Upper and lower case are the same. * stands for any text.\n"
    "# The text is compared with the line as the console shows it, without the time at its start.\n"
    "# After an edit by hand run console_filter_reload in the console.\n";

std::string_view trim(std::string_view text)
{
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == text.npos)
        return {};
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

// Only ASCII letters, so UTF-8 text stays whole.
std::string lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return out;
}

std::vector<std::string> split(std::string_view text)
{
    std::vector<std::string> out;
    for (std::size_t at = 0; at <= text.size();)
    {
        const std::size_t end = (std::min)(text.find('*', at), text.size());
        if (end > at)
            out.push_back(lower(text.substr(at, end - at)));
        at = end + 1;
    }
    return out;
}

bool matches(const rules::Rule& rule, std::string_view lowered)
{
    std::size_t at = 0;
    for (const std::string& piece : rule.pieces)
    {
        at = lowered.find(piece, at);
        if (at == lowered.npos)
            return false;
        at += piece.size();
    }
    return true;
}

rules::Rule make_rule(bool keep, bool on, std::string_view text)
{
    rules::Rule out;
    out.keep = keep;
    out.on = on;
    out.text = text;
    out.pieces = split(text);
    return out;
}

// Takes the first word off the text.
std::string_view take_word(std::string_view& text)
{
    const std::size_t end = (std::min)(text.find_first_of(kSpace), text.size());
    const std::string_view word = text.substr(0, end);
    text = trim(text.substr(end));
    return word;
}

bool parse(std::string_view text, rules::Rule& rule)
{
    std::string_view rest = trim(text);
    std::string word = lower(take_word(rest));
    const bool on = word != "off";
    if (!on)
        word = lower(take_word(rest));
    const std::string_view wanted = rules::typed_text(rest);
    if ((word != "hide" && word != "keep") || wanted.empty())
        return false;
    rule = make_rule(word == "keep", on, wanted);
    return true;
}

std::string written(const rules::Rule& rule)
{
    // Quotes only where reading the line back would otherwise lose something.
    const bool quote = rules::typed_text(rule.text) != rule.text;
    std::string out = rule.on ? "" : "off ";
    out += rule.keep ? "keep " : "hide ";
    return out + (quote ? '"' + rule.text + '"' : rule.text);
}

std::string_view ending(std::string_view line)
{
    const std::size_t last = line.find_last_not_of("\r\n");
    return last == line.npos ? line : line.substr(last + 1);
}
} // namespace

namespace rules
{
bool hides(const Rules& rules, std::string_view line)
{
    if (std::none_of(rules.begin(), rules.end(), [](const Rule& r) { return r.on && !r.keep; }))
        return false;
    const std::string lowered = lower(line);
    const auto first = [&](bool keep) {
        return std::find_if(rules.begin(), rules.end(),
                            [&](const Rule& r) { return r.on && r.keep == keep && matches(r, lowered); });
    };
    const auto hide = first(false);
    if (hide == rules.end())
        return false;
    const auto keep = first(true);
    (keep == rules.end() ? hide : keep)->count->fetch_add(1, std::memory_order_relaxed);
    return keep == rules.end();
}

std::string_view typed_text(std::string_view text)
{
    text = trim(text);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
        text = text.substr(1, text.size() - 2);
    return text;
}

bool File::load(const std::filesystem::path& path, std::string& error)
{
    m_path = path;
    m_lines.clear();
    m_problems.clear();
    std::error_code code;
    if (!std::filesystem::exists(path, code) && !code)
        return true;
    std::ifstream stream(path, std::ios::binary);
    const std::string all{std::istreambuf_iterator<char>(stream), {}};
    if (!stream.is_open() || stream.bad())
    {
        error = "the file could not be read";
        return false;
    }
    for (std::size_t at = 0; at < all.size();)
    {
        const std::size_t end = (std::min)(all.find('\n', at), all.size() - 1) + 1;
        Line line;
        line.text = all.substr(at, end - at);
        at = end;
        std::string_view content = line.text;
        if (m_lines.empty() && content.starts_with(kBom))
            content.remove_prefix(sizeof(kBom) - 1);
        content = trim(content);
        if (!content.empty() && content.front() != '#')
        {
            line.is_rule = parse(content, line.rule);
            if (!line.is_rule)
                m_problems.push_back(m_lines.size() + 1);
        }
        m_lines.push_back(std::move(line));
    }
    return true;
}

bool File::save(std::string& error) const
{
    std::error_code code;
    std::filesystem::create_directories(m_path.parent_path(), code);
    // Written beside the file first, so a failure never leaves half a file.
    std::filesystem::path fresh = m_path;
    fresh += L".new";
    const std::string all = text();
    std::ofstream stream(fresh, std::ios::binary | std::ios::trunc);
    stream.write(all.data(), static_cast<std::streamsize>(all.size()));
    stream.close();
    if (stream && MoveFileExW(fresh.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    error = "Windows error " + std::to_string(GetLastError());
    std::filesystem::remove(fresh, code);
    return false;
}

Rules File::rules() const
{
    Rules out;
    for (const Line& line : m_lines)
        if (line.is_rule)
            out.push_back(line.rule);
    return out;
}

void File::take_counts(const File& other)
{
    for (Line& line : m_lines)
        for (const Line& old : other.m_lines)
            if (line.is_rule && old.is_rule && line.rule.keep == old.rule.keep && line.rule.text == old.rule.text)
                line.rule.count = old.rule.count;
}

const Rule* File::toggle(std::size_t number)
{
    Line* const line = find(number);
    if (!line)
        return nullptr;
    line->rule.on = !line->rule.on;
    line->text = written(line->rule) + std::string(ending(line->text));
    return &line->rule;
}

bool File::remove(std::size_t number)
{
    Line* const line = find(number);
    if (!line)
        return false;
    m_lines.erase(m_lines.begin() + (line - m_lines.data()));
    return true;
}

const Rule* File::add(bool keep, std::string_view text)
{
    for (std::size_t i = 0, number = 0; i < m_lines.size(); ++i)
    {
        const Line& line = m_lines[i];
        number += line.is_rule;
        if (line.is_rule && line.rule.keep == keep && line.rule.text == text)
            return line.rule.on ? &line.rule : toggle(number);
    }
    if (m_lines.empty())
        m_lines.push_back({kIntro});
    std::string& last = m_lines.back().text;
    if (ending(last).empty())
        last += '\n';
    Line line;
    line.is_rule = true;
    line.rule = make_rule(keep, true, text);
    line.text = written(line.rule) + std::string(ending(last));
    m_lines.push_back(std::move(line));
    return &m_lines.back().rule;
}

std::string File::text() const
{
    std::string out;
    for (const Line& line : m_lines)
        out += line.text;
    return out;
}

File::Line* File::find(std::size_t number)
{
    for (Line& line : m_lines)
        if (line.is_rule && --number == 0)
            return &line;
    return nullptr;
}
} // namespace rules
