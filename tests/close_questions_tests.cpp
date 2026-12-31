#include "foundation/close_questions.hpp"
#include "foundation/core.hpp"
#include <array>
#include <string>

namespace rsr
{
/* 3 modules with unsaved work or not, and what the user answers. */
void test_close_questions()
{
    const auto check = [](bool ok, const char *why) {
        if (!ok)
            throw Error("Close questions selftest: " + std::string(why));
    };
    CloseQuestions closing;
    std::array<bool, 3> unsaved{true, false, true};
    std::array<int, 3> asked{};
    int shown = 0, cancel = -1;
    const auto pass = [&] {
        return closing.pass(
            unsaved.size(),
            [&](std::size_t i) {
                if (!unsaved[i])
                    return true;
                ++shown;
                ++asked[i];
                return int(i) != cancel;
            },
            [&] { return shown; });
    };
    check(pass() && asked == std::array{1, 0, 1}, "every module with unsaved work is asked");
    check(pass() && asked == std::array{1, 0, 1}, "an answered module is not asked again in the same closing");
    unsaved[1] = true;
    check(pass() && asked == std::array{1, 1, 1}, "work that started during the closing is asked about");
    closing.end();
    check(pass() && asked == std::array{2, 2, 2}, "a new closing asks again");
    closing.end();
    cancel = 1;
    check(!pass() && asked == std::array{3, 3, 2}, "Cancel stops the closing at once");
    cancel = -1;
    check(pass() && asked == std::array{4, 4, 3}, "the closing after Cancel asks every module again");
    closing.end();

    /* Module 1 saves with a job. */
    auto save = CloseAnswer::Waiting;
    const auto closeSaving = [&] {
        return closing.pass(
            unsaved.size(),
            [&](std::size_t i) {
                if (!unsaved[i])
                    return true;
                ++shown;
                ++asked[i];
                return i != 1 || closing.later([&] { return save; });
            },
            [&] { return shown; });
    };
    asked = {};
    check(!closeSaving() && closing.waiting() && asked == std::array{1, 1, 0}, "a save that runs as a job holds the closing");
    check(!closing.settled() && !closeSaving() && asked == std::array{1, 1, 0}, "closing again during the save asks nothing");
    save = CloseAnswer::Done;
    unsaved[1] = false;
    check(closing.settled() && !closing.settled(), "the finished save lets the closing go on once");
    check(closeSaving() && asked == std::array{1, 1, 1}, "then only the modules after it are asked");
    closing.end();
    unsaved[1] = true;
    save = CloseAnswer::Stopped;
    asked = {};
    check(!closeSaving() && !closing.settled() && !closing.waiting(), "a failed save keeps RUT open");
    save = CloseAnswer::Waiting;
    check(!closeSaving() && asked == std::array{2, 2, 0}, "the closing after a failed save asks every module again");
    save = CloseAnswer::Done;
    unsaved[1] = false;
    check(closeSaving() && asked == std::array{2, 2, 1}, "closing by hand after the save asks nobody twice");
}
}
