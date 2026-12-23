#pragma once
// Starting the game on a map and following it: used by ReBuild's Test in game and by the RUI live game data.
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rsr::game
{
// Value of a top level "key" "value" pair in a VDF file.
std::string vdf_value(const std::filesystem::path &file, const std::string &key);

struct InstalledMap
{
    std::string name;
    std::string mod; // folder of the mod that adds it; empty for the game's own maps
};
// Every map the install can load, sorted by name: the game's map VPKs and those of the mods that are turned on.
std::vector<InstalledMap> installed_maps(const std::filesystem::path &game, const std::filesystem::path &mods,
                                         std::string &error);

// {map} is replaced by the map, any +map value too; +map is added if missing.
std::string map_arguments(const std::string &configured, const std::string &map);

enum class Stage
{
    Checking,
    Starting,
    Loading
};
struct Launch
{
    std::filesystem::path root;
    std::string executable, arguments, map;
    bool background = false; // open the window without taking focus
};
// What starting the game takes, for callers that create the process themselves (a debugger).
struct LaunchSpec
{
    std::filesystem::path executable, directory; // directory is the working directory
    std::string arguments;                       // UTF-8, without the executable
};
// Resolves and checks the launch without starting anything. An empty map leaves the arguments as configured.
bool resolve_launch(const Launch &launch, LaunchSpec &out, std::string &error);
// A process handle that closes itself.
struct Process
{
    void *handle = nullptr;
    unsigned long id = 0;
    Process() = default;
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;
    ~Process();
    bool running() const;
    void close();
};
struct RunningGame
{
    unsigned long id = 0;
    std::filesystem::path executable; // empty when Windows does not let RUT read it
};
// Every running process with this program's file name, from any install.
std::vector<RunningGame> running_games(const std::filesystem::path &executable);
// The running copy of exactly this program, if there is one.
bool find_running(const std::filesystem::path &executable, Process &out);
// The level the running game's log names last; empty when none was loaded.
std::string running_map(const std::filesystem::path &root);
// Starts the game and follows its log (<game>/platform/logs/<session>/message.log) until the level is loaded, the game
// reports an error or closes, or `stop` is set. `message` holds the outcome, `process` the game while it runs.
bool launch_map(const Launch &launch, const std::atomic<bool> &stop,
                const std::function<void(Stage, const std::string &)> &report, Process &process,
                std::string &message);

// Map and start options of the live game data, in universal-settings.json; the shipped defaults are in
// foundation/profiles/universal-settings-defaults.json.
struct LiveSettings
{
    std::string map, arguments;
};
LiveSettings load_live_settings();
void save_live_settings(const LiveSettings &settings);

// A game that runs beside RUT. Work happens on its own thread; status() is cheap every frame.
class Session
{
  public:
    enum class State
    {
        Idle,
        Working, // checking, starting, loading
        Running,
        Failed
    };
    struct Step
    {
        std::string name, detail;
        double seconds = 0;
        bool active = false, failed = false;
    };
    struct Status
    {
        State state = State::Idle;
        bool ours = false;    // RUT started this game, so RUT may close it
        bool closing = false; // it was asked to close
        unsigned long pid = 0;
        std::filesystem::path executable;
        std::string map, message;
        std::vector<Step> steps;
    };
    Session();
    ~Session();
    void start(Launch launch); // attaches when the game already runs
    void cancel();             // stops waiting, and closes the game when RUT started it
    void close_game();         // asks a game RUT started to close; a second call ends it
    void forget();             // leaves the game running and lets go of it
    Status status();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
