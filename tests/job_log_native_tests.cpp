// Small jobs for tests/job_log_tests.py, which reads what they leave in the logs folder of RUT_WORKSPACE.
#include "foundation/job_log.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/core.hpp"
#include "foundation/replace_file.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr
{
namespace
{
namespace jl = job_log;
void rest(double seconds)
{
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}
void toil(double seconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    for (volatile unsigned n = 0; std::chrono::steady_clock::now() < end; n = n + 1)
        ;
}
}
int run_job_log_case(const std::string &name)
{
    if (name == "items")
        jl::run("atlas", "build demo", {}, [] {
            jl::step("Read images", 3);
            for (const char *image : {"a.png", "b.png", "c.png"})
                try
                {
                    jl::item("texture", image, [&] {
                        if (*image == 'b')
                            throw std::runtime_error("bad header in b.png\nsecond line");
                    });
                }
                catch (const std::exception &)
                {
                }
        });
    else if (name == "fail")
        try
        {
            jl::run("rewire", "check", {}, [] {
                jl::step("Compile", 1);
                jl::item("scripts", "SERVER", [] { throw std::runtime_error("no level"); });
            });
        }
        catch (const std::exception &)
        {
            return 3;
        }
    else if (name == "loop")
        jl::run("rebuild", "bake", {}, [] {
            jl::Item stage("stage", "Bake", false, false);
            map::map_parallel_for(64, {}, [](std::size_t) { toil(1.0); });
        });
    else if (name == "still")
        jl::run("audio", "read", {}, [] { jl::item("bank", "x.mbnk", [] { rest(8); }, false); });
    else if (name == "wait")
    {
        std::shared_ptr<const jl::Pulse> pulse;
        std::atomic_bool ready{false}, over{false};
        std::thread shared([&] {
            jl::run("research", "index", {}, [&] {
                pulse = jl::pulse();
                ready = true;
                for (std::size_t i = 0; i < 16; ++i)
                {
                    jl::step("read the packages", 20, i);
                    toil(.5);
                }
            });
            over = true;
        });
        jl::run("rebuild", "build", {}, [&] {
            const jl::Item stage("stage", "Names", false, false);
            while (!ready)
                rest(.02);
            while (!over)
            {
                jl::waits_for(pulse);
                rest(.02);
            }
        });
        shared.join();
    }
    else if (name == "join")
        jl::run("rebuild", "build", {}, [] {
            auto task = std::async(std::launch::async, jl::carried([] {
                const jl::Item side("task", "NavMesh", false, false);
                toil(8);
                return 1;
            }));
            const jl::Item stage("stage", "NavMesh", false, false);
            jl::result_of(task);
        });
    else if (name == "together")
        jl::run("research", "open", {}, [] {
            jl::step("Open packages", 3);
            const jl::Item a("package", "a", true), b("package", "b", true), c("package", "c", true);
        });
    else if (name == "closed")
    {
        std::thread([] { jl::run("research", "index", {}, [] { jl::item("package", "a.rpak", [] { rest(60); }); }); }).detach();
        rest(1);
    }
    else if (name == "cause")
        jl::run("rebuild", "build", {}, [] {
            try
            {
                jl::item("navmesh", "small", [] { throw std::runtime_error("stopped"); });
            }
            catch (const std::exception &)
            {
            }
            jl::item("stage", "Bake", [] { throw std::runtime_error("no light"); });
        });
    else if (name == "slow")
        jl::run("audio", "read", {}, [] {
            jl::item("bank", "quick", [] {});
            jl::item("bank", "large", [] { toil(8); });
        });
    else if (name == "cancel")
    {
        std::atomic_bool stop{false};
        jl::run("rebuild", "bake", &stop, [&] {
            jl::Item stage("stage", "Bake", false, false);
            stop = true;
        });
    }
    else if (name == "two") // at the same time, each with its own thread
    {
        std::vector<std::thread> both;
        for (const char *title : {"first", "second"})
            both.emplace_back([title] {
                jl::run("research", title, {}, [&] { jl::item("package", title, [] { rest(.2); }, false); });
            });
        for (auto &t : both)
            t.join();
    }
    else if (name == "quick")
        jl::run("audio", "play", {}, [] { jl::step("Play"); });
    else if (name == "nested")
        jl::run("rebuild", "outer", {}, [] {
            jl::item("map", "m", [] { jl::run("atlas", "inner", {}, [] { jl::info("said inside"); }); }, false);
            jl::info("--token abc123 password=hunter2 https://user:pw@host/x");
        });
    else if (name == "beat") // work that writes no line itself
        jl::run("rebuild", "bake", {}, [] {
            jl::step("Light", 2);
            map::map_parallel_for(std::size_t(map::map_available_cpus()) * 7, {}, [](std::size_t i) { rest(i ? .9 : 2.); });
            jl::item("bank", "large", [] { toil(7); });
        });
    else if (name == "times")
        jl::run("rebuild", "times", {}, [] {
            jl::step("Read");
            for (const char *texture : {"a", "b", "c", "slow"})
                jl::item("texture", texture, [&] { rest(*texture == 's' ? .4 : .05); });
            jl::step("Write");
            map::map_parallel_for(20, {}, [](std::size_t i) { rest(i == 6 ? .3 : .02); });
            jl::Timed part("hash", "x.rpak");
            STARTUPINFOW start{sizeof start};
            PROCESS_INFORMATION process{};
            wchar_t command[] = L"cmd.exe /c exit 0";
            if (!CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
                throw std::runtime_error("cmd.exe did not start");
            jl::Program program(process.dwProcessId, "cmd.exe --quiet \"C:\\some folder\\level.bsp\" more");
            WaitForSingleObject(process.hProcess, INFINITE);
            program.ended(0);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        });
    else if (name == "trace") // planted wastes, for the report of where the time went
        jl::run("rebuild", "planted", {}, [] {
            const auto file = std::filesystem::temp_directory_path() / ("rut-trace-" + std::to_string(GetCurrentProcessId()) + ".bin");
            jl::step("files");
            replace_file(file, Bytes(8 << 20, 7));
            for (int n = 0; n < 3; ++n)
                sha256_hex(read_file(file)); // READS
            std::error_code ec;
            std::filesystem::remove(file, ec);
            jl::step("alone");
            toil(1.5);
            jl::step("loop");
            map::map_parallel_for(8, {}, [](std::size_t i) { toil(i ? .2 : 1.2); });
            jl::step("wait");
            {
                jl::Waited waited("memory", "memory for a model"); // WAITS
                waited.held_by("another job");
                waited.facts(1e9, 2e10, 1e8, 5);
                rest(.7);
            }
            auto task = std::async(std::launch::async, jl::carried([] { rest(.4); }));
            jl::result_of(task);
            jl::step("programs");
            for (int n = 0; n < 2; ++n)
            {
                STARTUPINFOW start{sizeof start};
                PROCESS_INFORMATION process{};
                wchar_t command[] = L"cmd.exe /c ping -n 2 127.0.0.1 >nul";
                if (!CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
                    throw std::runtime_error("cmd.exe did not start");
                jl::Program program(process.dwProcessId, "cmd.exe /c ping"); // RUNS
                WaitForSingleObject(process.hProcess, INFINITE);
                program.ended(0);
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
            }
        });
    else if (name == "trace-cost") // what 1 item costs, for a comparison with RUT_JOB_TRACE=0
        jl::run("rebuild", "small items", {}, [] {
            jl::step("items");
            const auto began = std::chrono::steady_clock::now();
            for (int n = 0; n < 200000; ++n)
                jl::item("thing", "small", [] {}, false);
            const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - began;
            jl::info("1 item costs " + std::to_string(took.count() / 200000) + " us");
        });
    else if (name == "threads") // helpers keep the place of the job; without a job nothing is written
    {
        std::thread(jl::carried([] { jl::info("nobody hears this"); })).join();
        jl::run("rebuild", "threads", {}, [] {
            jl::Item stage("stage", "Pack", false, false);
            std::jthread(jl::carried([] { jl::item("task", "helper", [] {}, false); })).join();
        });
    }
    else
        return 2;
    return 0;
}
}
