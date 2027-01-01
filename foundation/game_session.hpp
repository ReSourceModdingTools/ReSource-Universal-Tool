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
    std::string python;      // runs the worker that starts and follows the game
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
// One thing that is told about a game while it runs.
struct Notice
{
    enum class Kind
    {
        Started,
        Loading,
        Playable,
        Problem, // a script error, or a side that has no scripts
        Other,
        Ended
    };
    Kind kind = Kind::Other;
    std::string text;       // 1 line
    std::string detail;     // all of it, with the calls that led to an error
    unsigned long id = 0;   // Started: the process
    bool passed = false;    // Ended: no crash and no script error
};
// The worker that starts a game and follows it to its end (runtime-diagnostics start --follow). It lives as long as the
// game does, also without RUT, and then puts the settings files of the game back.
class Follower
{
  public:
    Follower() = default;
    Follower(const Follower &) = delete;
    Follower &operator=(const Follower &) = delete;
    ~Follower();
    bool start(const Launch &launch, std::string &error);
    std::vector<Notice> read(); // what is new
    bool running() const;
    void close(); // lets go of it

  private:
    void *worker = nullptr;
    std::filesystem::path file;
    std::streamoff offset = 0;
    std::string partial;
};
// Starts the game with the follower and waits until the level can be played, the game ends, or `stop` is set. report
// gets every notice. `message` holds the outcome, `process` the game while it runs; the follower tells what comes later.
bool launch_map(const Launch &launch, const std::atomic<bool> &stop,
                const std::function<void(Stage, const Notice &)> &report, Process &process, Follower &follower,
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
