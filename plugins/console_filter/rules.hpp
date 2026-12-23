// The rules of the user: which console lines to hide and which of those to keep. Knows nothing of the game.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rules
{
struct Rule
{
    bool keep = false; // a keep rule wins over every hide rule
    bool on = true;
    std::string text;                // as the user wrote it
    std::vector<std::string> pieces; // lower case, what stands between the * of the text
    std::shared_ptr<std::atomic<std::uint64_t>> count = std::make_shared<std::atomic<std::uint64_t>>(0);
};

using Rules = std::vector<Rule>;

// A line is hidden when a hide rule matches it and no keep rule does. Adds to the count of the rule that decided.
bool hides(const Rules& rules, std::string_view line);

// The text a user typed, without the spaces and the pair of quotes around it.
std::string_view typed_text(std::string_view text);

// The rules file. Comments, order and every line that did not change stay as they are.
class File
{
public:
    // False when the file is there but cannot be read. A file that does not exist has no rules.
    bool load(const std::filesystem::path& path, std::string& error);
    bool save(std::string& error) const;

    Rules rules() const;
    // Lines that are not a rule, by line number.
    const std::vector<std::size_t>& problems() const { return m_problems; }
    const std::filesystem::path& path() const { return m_path; }
    bool same_text(const File& other) const { return m_path == other.m_path && text() == other.text(); }
    // Rules that did not change keep counting where they were.
    void take_counts(const File& other);

    // Both return the rule, or null when there is no rule with this number. Numbers start at 1.
    const Rule* toggle(std::size_t number);
    bool remove(std::size_t number);
    // Turns the rule on when the file already has it.
    const Rule* add(bool keep, std::string_view text);

private:
    struct Line
    {
        std::string text; // with its line ending
        bool is_rule = false;
        Rule rule;
    };

    std::string text() const;
    Line* find(std::size_t number);

    std::filesystem::path m_path;
    std::vector<Line> m_lines;
    std::vector<std::size_t> m_problems;
};
} // namespace rules
