#pragma once
#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// Compile checking with the game's own rewire VMs.
namespace rsr::rewire
{

enum Context : unsigned
{
    context_server = 1,
    context_client = 2,
    context_ui = 4
};

struct Diagnostic
{
    std::string vm;              // "SERVER", "CLIENT" or "UI"
    std::filesystem::path path;  // file the error is in; workspace path when the file came from the workspace
    int line = 0, column = 0;    // 1-based, 0 when unknown
    std::string message, source; // compiler message and offending source line
};

struct ContextResult
{
    std::string vm;
    bool ran = false, passed = false;
    std::string note; // why it did not run
};

struct CompileRequest
{
    std::filesystem::path game;      // game install folder
    std::filesystem::path workspace; // folder whose scripts override the game's
    unsigned contexts = context_server | context_client | context_ui;
};

struct CompileResult
{
    std::vector<ContextResult> contexts;
    std::vector<Diagnostic> diagnostics;
    std::string failure; // set when the compile host itself could not run
};

// Blocking. Runs on a worker thread. progress receives short status text for the UI.
CompileResult compile(const CompileRequest &request, const std::atomic_bool &cancel,
                      const std::function<void(const std::string &)> &progress);

// The lines of a script without comments and string bodies, and per realm VM (SERVER, CLIENT, UI) and line whether
// that VM compiles it: 1 yes, 0 no, -1 when a condition names a symbol that is not a realm.
struct RealmRows
{
    struct Issue
    {
        int line = 0; // one based
        std::string message;
        bool open = false; // an #if that is never closed, reported last
    };
    std::vector<std::string> rows;
    std::array<std::vector<signed char>, 3> state;
    std::vector<bool> directive;
    std::vector<Issue> issues; // unbalanced #if/#endif
};
RealmRows realm_rows(const std::string &text);
int realm_condition(const std::string &expression, const std::string &realm); // the same 3 answers

// Game-free structure check of one script for every realm VM (SERVER, CLIENT, UI): reports what the game's
// compiler refuses before running anything, a global declaration after the realm's first function and
// unbalanced #if/#endif. Runs without the game, so builds and self-tests can call it; compile() stays the full check.
std::vector<Diagnostic> check_structure(const std::string &text, const std::filesystem::path &path);

struct ScriptFile
{
    std::filesystem::path path;
    std::string text;
    unsigned contexts = 0; // the sides that load it, 0 when unknown: then each one may
};

// Members that scripts read from an enum that does not have them, over all scripts a game loads together. The vm of
// an error names every side it is on. Only enums that the files declare are looked at.
std::vector<Diagnostic> check_enums(const std::vector<ScriptFile> &files);

}
