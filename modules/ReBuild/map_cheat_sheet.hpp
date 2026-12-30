#pragma once
// The pages of the Cheat Sheet. What to show is in profiles/rebuild/cheat-sheet.json: rows written there, and readers
// that take a list from the shortcut table, the entity classes or the scripts of the installed game. No drawing here.
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::cheat_sheet
{
inline constexpr std::string_view profile = "rebuild/cheat-sheet.json";
struct Row
{
    std::string id; // stable; empty for rows read at run time
    std::vector<std::string> cells;
};
struct Table
{
    std::string id, title;
    std::vector<std::string> columns;
    std::vector<Row> rows;
    std::string missing; // why there are no rows, in words for the user
};
struct Page
{
    std::string id, topic, title;
    std::vector<Table> tables;
    std::size_t rows() const;
};
// The shortcut pages, with the keys bound right now. Cheap enough to call on every frame that shows one.
std::vector<Page> shortcut_pages();
// Every other page, in the order of the data. Reads the game's files: call it away from the frame.
std::vector<Page> reference_pages(const std::filesystem::path &game);
// Whether any cell holds `find`, in any case. An empty `find` matches everything.
bool matches(const Row &row, std::string_view find);
std::size_t matching(const Page &page, std::string_view find);
// All pages as plain text, cells separated by tabs.
std::string text(const std::vector<Page> &pages);
} // namespace rsr::map::cheat_sheet
