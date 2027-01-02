#pragma once
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Console variables and commands: the game table, the SDK's additions and changes on top of it, and the ConVars
// blocks of mods. Also reads and edits cfg text without touching anything but the edited value.
namespace rsr::console
{
enum Reader : unsigned
{
    reader_engine = 1,
    reader_client = 2,
    reader_server = 4,
    reader_all = 7
};
struct Removed
{
    std::string flag, unless; // unless: the launch option that keeps the flag
};
struct Row
{
    std::string name, help, origin; // origin: game, sdk or mod
    bool command = false;
    std::vector<std::string> flags;
    std::optional<std::string> value, min, max; // value: default
    std::string value_note;                     // why there is no default
    unsigned readers = 0;                       // code that reads it, 0 when none was found
    std::size_t objects = 1;                    // equal objects of the game behind this row
    bool by_name_only = false, empty = false, hidden = false;
    std::filesystem::path path; // mod file
    // changes of the SDK
    bool changed = false;
    std::vector<Removed> removed;
    std::vector<std::string> added, notes;
    std::optional<std::string> sdk_value, sdk_min, sdk_max;
};
struct State // a row as the game has it with or without the SDK
{
    std::vector<std::string> flags;
    std::optional<std::string> value, min, max;
    bool has(std::string_view flag) const;
};
struct Options
{
    bool sdk = true, devsdk = false; // devsdk: started with -devsdk
    bool operator==(const Options &) const = default;
};
State state(const Row &row, const Options &options);
std::string reader_text(const Row &row);

struct Filter
{
    std::string text, flag; // flag empty: any
    int kind = 0;           // 0 all, 1 ConVars, 2 commands
    unsigned readers = 0;   // 0 any
    bool changed = false;   // only what the SDK adds or changes
    Options options;
    bool operator==(const Filter &) const = default;
};
class Catalog
{
  public:
    std::vector<Row> rows; // sorted by name
    std::vector<std::string> problems;
    bool game = false;
    std::vector<std::string> flags() const; // every flag in use, sorted
    std::vector<std::size_t> named(std::string_view name) const; // ignores case like the console does
    std::vector<std::size_t> search(const Filter &filter) const;
    std::string add_table(std::string_view json); // reason of a refusal; nothing is added then
    std::string add_mod(std::string_view text, const std::filesystem::path &path);
    void finish(); // merges, applies the SDK changes and sorts; call once after the tables

  private:
    struct Change
    {
        std::string name;
        Row row;
    };
    std::vector<Change> changes_;
    std::vector<std::string> folded_, help_;
};
std::filesystem::path game_table_folder();
// Tables plus every mod.vdf among files. game: the chosen game folder; names its SDK does not register are left out.
Catalog build(const std::vector<std::filesystem::path> &files, const std::filesystem::path &game = {});

// cfg text. All positions are byte offsets, so an edit changes only the bytes it names.
struct Argument
{
    std::size_t first = 0, last = 0; // without the quotes
    bool quoted = false;
};
struct Command
{
    std::size_t first = 0, last = 0, line = 0; // line is zero based
    std::vector<Argument> arguments;           // the first one is the name
};
std::vector<Command> commands(std::string_view text);
struct Edit
{
    std::size_t first = 0, last = 0;
    std::string text;
};
// Changes or adds the value of a command. Fails on text a cfg line cannot hold.
std::optional<Edit> set_value(std::string_view text, const Command &command, std::string_view value);
// A new line with the default, placed after the line that holds offset. The line ending is the text's own.
Edit add_line(std::string_view text, std::size_t offset, const Row &row, const Options &options);

enum class Severity
{
    Note,
    Warning
};
struct Hint
{
    std::size_t first = 0, last = 0, line = 0;
    Severity severity = Severity::Warning;
    std::string message;
};
std::vector<Hint> hints(std::string_view text, const Catalog &catalog, const Options &options);
}
