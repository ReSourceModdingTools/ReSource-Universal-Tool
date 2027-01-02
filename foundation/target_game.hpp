#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>
// The game that is built for. Which games there are is data (foundation/profiles/target-games.json); the scripts read the
// same file and the same settings (foundation/scripts/target_games.py).
//
// Settings: "game" is the id of the chosen one, "games" the folder of each, "dependencies.gamePaks" the folder in use.
// What counts, first to last: the thread's own (Pin), the process's own while it builds (Hold), the environment
// variable RUT_BUILD_GAME (a folder or an id; RUT gives it to every job it starts), the settings.
namespace rsr::target_games
{
struct Target
{
    std::string id, label, profile; // profile: id in game-profiles.json
    std::vector<std::string> aliases, files, text;
    std::string discovery; // JSON object as in game-profiles.json, or empty
};
const std::vector<Target> &all();
const Target *find(std::string_view name); // by id, label or alias
// The game a folder holds, read from its own files; null when it is none of these. Answers of the last second are kept.
const Target *recognise(const std::filesystem::path &folder);
struct Choice
{
    const Target *game = nullptr; // null: a folder that is none of these games, or nothing chosen
    std::filesystem::path folder; // empty: not installed
    bool operator==(const Choice &) const = default;
};
// From what the settings say. A folder that holds another of the games than `id` counts as that game: never is a folder
// used under the name of another game.
Choice choose(std::string_view id, const std::string &folder_in_use);
Choice saved();   // from the settings file as it is now
Choice current(); // what counts here
// The folder alone, for code that asks often. Nothing is read but the settings, after they changed.
std::filesystem::path folder();
std::map<std::string, std::string> saved_folders();
// What RUT_BUILD_GAME has to be for a program that shall keep the game that counts here; empty when there is none.
std::wstring token();
// The environment for a program started from here, which keeps the game even when another one is chosen meanwhile.
std::wstring child_environment();
// This thread works for a game that was fixed earlier (a job of the queue).
class Pin
{
  public:
    explicit Pin(std::wstring token);
    ~Pin();
    Pin(const Pin &) = delete;
    Pin &operator=(const Pin &) = delete;

  private:
    std::wstring before_;
};
// The whole process keeps its game until release(): a build reads the game's files on many threads.
void hold(const void *owner);
void release(const void *owner);
bool held();
// The game whose folder a file lies in, and that folder; empty when it lies in none.
Choice holding(const std::filesystem::path &file);
// The same file of the chosen game for one that lies in another game's folder, also when it is not there; any other path
// as it is.
std::filesystem::path here(const std::filesystem::path &file);
// Projects and maps remember their game: "game" in their JSON file, for one from before that the game its "providers" lie
// in. mark() writes it and turns to the packages of the chosen game; the count of those it does not have.
const Target *made_for(const std::filesystem::path &document);
std::size_t mark(const std::filesystem::path &document, const Target &game);
// Writes the game into the log of the running job; say() once to the console, for a command that reads its files.
void tell();
void say();
}
namespace rsr
{
void test_target_game();
}
