#pragma once
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Script API reference: the functions, methods, classes and constants scripts can use. Names come from the game
// table, the SDK table, *.script_api.json files of plugins and the workspace's own scripts. A name none of them
// lists is unknown, never an error.
namespace rsr::script_api
{
enum Side : unsigned
{
    side_server = 1, // same bits as rewire::Context
    side_client = 2,
    side_ui = 4,
    side_all = 7
};
struct Param
{
    std::string type, name, value; // value: default, when the signature states one
};
struct Entry
{
    std::string name, kind, owner, parent, returns, help, value, origin;
    std::vector<Param> params;
    std::array<std::string, 3> stub; // what the empty native does, per side
    std::filesystem::path path;      // origin script or plugin
    std::size_t line = 0;            // one based, origin script
    unsigned sides = 0;
    bool variadic = false;
    bool types_only = false; // the game holds the types, not the parameter names
    bool absent = false;     // the SDK of the chosen game does not register it
};
std::string side_text(unsigned sides);
struct Signature
{
    std::string text;
    std::vector<std::pair<std::size_t, std::size_t>> params; // byte ranges in text
};
Signature signature(const Entry &entry);
std::string call_text(const Entry &entry); // what "Insert call" writes
std::string stub_text(const Entry &entry); // empty when the function works

// Appends the entries of a table. Returns the reason when the table is refused; nothing is added then.
std::string read_table(std::string_view json, std::string_view origin, const std::filesystem::path &path,
                       std::vector<Entry> &out);
// Global functions a script declares.
void read_script(std::string_view text, const std::filesystem::path &path, std::vector<Entry> &out);

class Catalog
{
  public:
    std::vector<Entry> entries;
    std::vector<std::string> problems; // refused tables
    bool game = false;                 // the game table is present
    void index();                      // after entries changed
    std::vector<std::size_t> named(std::string_view name) const; // exact, ignoring case
    // Names that start with the text come first, then names that contain it, then help text.
    std::vector<std::size_t> search(std::string_view text, unsigned sides) const;
    std::vector<std::size_t> starting(std::string_view prefix, bool members) const;

  private:
    std::vector<std::string> folded_, help_; // lower case
    std::vector<std::size_t> order_;         // by folded name
};
std::vector<std::filesystem::path> table_paths(); // game and SDK tables that are present
std::filesystem::path game_table_folder();         // where the table builder writes
// The tables, the *.script_api.json files among files, and the global functions of the scripts among them.
// game: the chosen game folder; what its SDK does not have is marked absent. Empty: every name of the SDK table counts.
Catalog build(const std::vector<std::filesystem::path> &files, const std::filesystem::path &game = {});
// Every text in the DLLs of a game folder that can be a name. An SDK registers its functions, ConVars and commands by
// name, so a name that is not among them does not exist in that game. The plugins RUT installs by itself where a game
// lacks something count too. Empty without DLLs.
std::set<std::string, std::less<>> dll_names(const std::filesystem::path &game);

struct Word
{
    std::size_t first = 0, last = 0, line = 0; // line is zero based
    bool member = false;                       // follows a dot
    bool call = false;                         // an opening parenthesis follows
    bool defined = false;                      // follows the word function
};
std::vector<Word> words(std::string_view text); // outside comments, strings and directives
struct Piece
{
    enum Kind : unsigned char
    {
        Name,
        String, // with its quotes
        Number,
        Mark // one character
    } kind = Mark;
    std::size_t first = 0, last = 0, line = 0; // line is zero based
};
std::vector<Piece> pieces(std::string_view text); // everything but comments and directives
std::optional<Word> word_at(std::string_view text, std::size_t offset);
struct Call
{
    Word function;
    std::size_t argument = 0; // zero based
};
std::optional<Call> call_at(std::string_view text, std::size_t cursor); // innermost open call

// Condition text such as SERVER || CLIENT of a script list (.rson), per script path in lower case.
struct ScriptCondition
{
    std::string script, condition;
};
std::vector<ScriptCondition> script_conditions(std::string_view rson);

struct SideHint
{
    std::size_t first = 0, last = 0, line = 0;
    std::string message;
};
// realm_state: per side, per line: 1 compiled, 0 not, -1 depends on another symbol. file_sides: the VMs that load
// the file, 0 when unknown. Only natives with known sides are judged, and only what is certain.
std::vector<SideHint> side_hints(std::string_view text, const std::array<std::vector<signed char>, 3> &realm_state,
                                 unsigned file_sides, const Catalog &catalog);
}
