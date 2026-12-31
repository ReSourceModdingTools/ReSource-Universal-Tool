#pragma once
#include <any>
#include <filesystem>
#include <functional>
#include <string>

// Disk work for code that draws the window. A busy disk answers even "does this file exist" only after seconds, and the
// window stands still for as long as its own thread waits for that.
namespace rsr::background
{
// Runs the job on a thread of Windows' pool. finish() waits for all of them; call it before the program ends.
void post(std::function<void()> job);
void finish();

std::any known(const std::string &key, std::function<std::any()> ask);
void set(const std::string &key, std::any value);
// The last answer to a question that is asked again and again, such as once per frame. An answer older than 1 second is
// asked for again in the background. The first answer is waited for 50 ms at most; until it is there: `meanwhile`.
template <class T, class Ask> T fact(const std::string &key, T meanwhile, Ask ask)
{
    const auto answer = known(key, [ask = std::move(ask)] { return std::any(T(ask())); });
    const auto *value = std::any_cast<T>(&answer);
    return value ? *value : meanwhile;
}
// Whether a file is there, for a page that shows it. Code that uses the file asks std::filesystem.
bool file_seen(const std::filesystem::path &file);
}
