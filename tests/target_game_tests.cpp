#include "foundation/target_game.hpp"
#include "foundation/core.hpp"
#include <windows.h>
#include <chrono>
#include <fstream>
#include <thread>

namespace rsr
{
/* Made-up games, 1 folder for each entry of the data, and what counts when several things name a game. */
void test_target_game()
{
    namespace fs = std::filesystem;
    const auto check = [](bool ok, const std::string &why) {
        if (!ok)
            throw Error("Target game selftest: " + why);
    };
    const auto &games = target_games::all();
    check(games.size() >= 2, "the data names fewer than 2 games");
    const auto root = fs::temp_directory_path() / ("rut-target-game-" + std::to_string(GetCurrentProcessId()));
    struct Gone
    {
        fs::path at;
        ~Gone()
        {
            std::error_code ec;
            fs::remove_all(at, ec);
        }
    } gone{root};
    const auto put = [&](const fs::path &file, const std::string &text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << "before" << text << "after";
    };
    for (const auto &game : games)
    {
        check(target_games::find(game.id) == &game && target_games::find(game.label) == &game, game.id + " is not found by name");
        for (const auto &alias : game.aliases)
            check(target_games::find(alias) == &game, alias + " is not found");
        for (const auto &file : game.files)
            for (const auto &text : game.text)
            {
                const auto folder = root / (game.id + std::to_string(&file - game.files.data()) + std::to_string(&text - game.text.data()));
                put(folder / path_utf8(file), text);
                check(target_games::recognise(folder) == &game, game.id + " is not recognised by " + text + " in " + file);
            }
    }
    const auto &a = games[0], &b = games[1];
    const auto fa = root / (a.id + "00"), fb = root / (b.id + "00");
    const auto text = [](const fs::path &p) { return path_text(p, false); };
    check(!target_games::find("no such game") && !target_games::find(""), "an unknown name is a game");
    check(!target_games::recognise(root), "a folder without a game is a game");
    put(root / "both" / path_utf8(a.files[0]), a.text[0] + b.text[0]);
    check(!target_games::recognise(root / "both"), "signs of 2 games in 1 file are a game");

    check(target_games::choose(a.id, text(fa)) == target_games::Choice{&a, fa}, "the chosen game");
    check(target_games::choose(a.id, text(fb)).game == &b, "a folder of another game goes under the chosen name");
    check(target_games::choose("", text(fb)).game == &b, "settings without a choice");
    check(target_games::choose(a.id, "") == target_games::Choice{&a, {}}, "a chosen game that is not installed");
    check(!target_games::choose(a.id, text(root / "both")).game, "an unknown folder goes under the chosen name");

    std::wstring old(GetEnvironmentVariableW(L"RUT_BUILD_GAME", nullptr, 0), L'\0');
    if (!old.empty())
        old.resize(GetEnvironmentVariableW(L"RUT_BUILD_GAME", old.data(), DWORD(old.size())));
    struct Back
    {
        const std::wstring &old;
        ~Back() { SetEnvironmentVariableW(L"RUT_BUILD_GAME", old.empty() ? nullptr : old.c_str()); }
    } back{old};
    SetEnvironmentVariableW(L"RUT_BUILD_GAME", fa.c_str());
    check(target_games::current() == target_games::Choice{&a, fa} && target_games::folder() == fa, "the variable does not count");
    {
        const target_games::Pin pin(fb.wstring());
        check(target_games::current().game == &b && target_games::folder() == fb, "the job does not keep its game");
        check(target_games::child_environment().find(L"RUT_BUILD_GAME=" + fb.wstring() + L'\0') != std::wstring::npos,
              "a program does not get the game of its job");
        const target_games::Target *other = nullptr;
        std::thread([&] { other = target_games::current().game; }).join();
        check(other == &a, "a job changes the game of others");
    }
    check(target_games::current().game == &a, "the job's game stays after the job");
    const int owner = 0, second = 0;
    target_games::hold(&owner);
    target_games::hold(&second);
    SetEnvironmentVariableW(L"RUT_BUILD_GAME", fb.c_str());
    check(target_games::current().game == &a, "a build loses its game");
    target_games::release(&owner);
    check(target_games::held() && target_games::current().game == &a, "the 2nd build loses its game");
    target_games::release(&second);
    check(!target_games::held() && target_games::current().game == &b, "the choice does not come back after a build");

    // What a map remembers, and the packages of the game that is chosen now (fb).
    const auto map_file = root / "map.json";
    put(fa / "paks/one.rpak", "x");
    put(fa / "paks/two.rpak", "x");
    put(fb / "paks/one.rpak", "x");
    // A document is read whole, so it is written as it is, without the other bytes that a game file has around its sign.
    std::ofstream(map_file, std::ios::binary) << ("{\"schema\":\"s\",\"providers\":[\"" + path_text(fa / "paks/one.rpak") + "\",\"" +
                      path_text(fa / "paks/two.rpak") + "\",\"" + path_text(root / "own.rpak") + "\"]}");
    check(target_games::holding(fa / "paks/one.rpak") == target_games::Choice{&a, fa}, "the game a file lies in");
    check(target_games::here(fa / "paks/one.rpak") == fb / "paks/one.rpak" && target_games::here(root / "own.rpak") == root / "own.rpak",
          "the same file of the chosen game");
    check(target_games::made_for(map_file) == &a, "the game of a map from before");
    check(target_games::mark(map_file, b) == 1 && target_games::made_for(map_file) == &b, "a map changed to another game");
    std::ifstream changed(map_file, std::ios::binary);
    const std::string now{std::istreambuf_iterator<char>(changed), {}};
    changed.close();
    check(now.find(path_text(fa)) == std::string::npos && now.find("own.rpak") != std::string::npos && now.find("schema") != std::string::npos,
          "a changed map still names the other game, or lost something");

    // The same folder holds another game after an update.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    put(fa / path_utf8(a.files[0]), b.text[0] + " ");
    check(target_games::recognise(fa) == &b, "a changed file is not read again");
}
}
