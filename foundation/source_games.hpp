#pragma once
#include <string>
#include <vector>
// The games RUT takes assets from (Titanfall, Titanfall 2 and any later one) and the folders their files are read from.
// Every page shares these: a folder chosen on one page counts on all of them and for the command line, which reads the
// same setting ("sourceGames" of universal-settings.json, read by foundation/scripts/source_folders.py).
// Which games there are, how a folder is recognised and every message about it come from the worker ("tf2port sources").
// Everything here belongs to the UI thread and never waits, apart from the folder dialog of choose().
namespace rsr::source_games
{
struct Folder
{
    std::string path, problem; // problem: why its files are not used now; empty when they are
    bool chosen = false;       // by the user; false: RUT found the installed game here
    std::vector<std::string> kinds; // "installed", "packed", "unpacked"
};
struct Game
{
    std::string id, label, expected; // expected: what can be chosen for it, as a sentence
    std::vector<Folder> folders;     // the first one counts most
};
// Once a frame, by the shell: takes answers, and reads the list after someone asked for it.
void poll();
// What is known now. Asking for it starts the first reading.
const std::vector<Game> &list();
const Game *find(const std::string &id);
bool read();                // the list was read at least once, or reading it failed
bool busy();                // the list is being read or a folder checked
const std::string &error(); // why the list could not be read
unsigned revision();        // another number after each change of the list
// Asks for a folder and checks it. A folder that holds the game is saved behind the ones chosen before.
void choose(const std::string &id);
bool checking(const std::string &id);
void cancel();                                // the running check; nothing is changed
const std::string &problem(const std::string &id); // why the last folder was refused; empty after one was taken
void remove(const std::string &id, const std::string &folder);
void raise(const std::string &id, const std::string &folder); // 1 place up among the chosen ones
std::string kinds(const Folder &folder); // "Installed", "Packed, unpacked"; empty when it holds nothing
const Folder *used(const Game *game);    // the folder that counts most of those that can be used
}
