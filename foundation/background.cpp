#include "foundation/background.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace rsr::background
{
namespace
{
using Clock = std::chrono::steady_clock;
struct Answer
{
    std::any value;
    Clock::time_point asked;
    bool asking = false;
    unsigned version = 0; // set() makes the answer that is on its way out of date
};
struct Shared
{
    std::mutex mu;
    std::condition_variable changed;
    std::unordered_map<std::string, Answer> answers;
    unsigned jobs = 0;
};
Shared &shared()
{
    static auto *s = new Shared; // a pool thread can outlive the statics
    return *s;
}
bool start(std::function<void()> job)
{
    auto work = std::make_unique<std::function<void()>>(std::move(job));
    const auto run = [](PTP_CALLBACK_INSTANCE instance, void *context) {
        CallbackMayRunLong(instance); // a slow disk must not keep the other callbacks waiting
        const std::unique_ptr<std::function<void()>> work(static_cast<std::function<void()> *>(context));
        (*work)();
    };
    if (!TrySubmitThreadpoolCallback(run, work.get(), nullptr))
        return false;
    (void)work.release();
    return true;
}
}
void post(std::function<void()> job)
{
    auto &s = shared();
    {
        const std::lock_guard lock(s.mu);
        ++s.jobs;
    }
    const auto run = [&s, job = std::move(job)] {
        job();
        const std::lock_guard lock(s.mu);
        --s.jobs;
        s.changed.notify_all();
    };
    if (!start(run))
        run();
}
void finish()
{
    auto &s = shared();
    std::unique_lock lock(s.mu);
    s.changed.wait(lock, [&] { return !s.jobs; });
}
std::any known(const std::string &key, std::function<std::any()> ask)
{
    using namespace std::chrono_literals;
    auto &s = shared();
    std::unique_lock lock(s.mu);
    auto &a = s.answers[key]; // stays in place when others are added
    const auto now = Clock::now();
    if (!a.asking && (!a.value.has_value() || now - a.asked > 1s))
    {
        a.asking = true;
        a.asked = now;
        const auto look = [&s, &a, version = a.version, ask = std::move(ask)] {
            std::any value;
            try
            {
                value = ask();
            }
            catch (const std::exception &)
            {
                // No answer: the caller keeps showing what it knew.
            }
            const std::lock_guard hold(s.mu);
            a.asking = false;
            if (value.has_value() && version == a.version)
                a.value = std::move(value);
            s.changed.notify_all();
        };
        const bool first = !a.value.has_value();
        lock.unlock();
        if (!start(look))
            look();
        lock.lock();
        if (first)
            s.changed.wait_for(lock, 50ms, [&] { return !a.asking; });
    }
    return a.value;
}
void set(const std::string &key, std::any value)
{
    auto &s = shared();
    const std::lock_guard lock(s.mu);
    auto &a = s.answers[key];
    a.value = std::move(value);
    a.asked = Clock::now();
    ++a.version;
}
bool file_seen(const std::filesystem::path &file)
{
    const auto name = file.u8string();
    return !file.empty() && fact("file " + std::string(name.begin(), name.end()), false, [file] {
        std::error_code ec;
        return std::filesystem::is_regular_file(file, ec);
    });
}
}
