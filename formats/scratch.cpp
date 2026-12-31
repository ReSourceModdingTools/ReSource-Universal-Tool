#include "formats/scratch.hpp"
#include "foundation/runtime_settings.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <charconv>
#include <chrono>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// 1 text file per process, <process id>-<process start>.txt, with a line "<creation time> <path>" per scratch path.
// Times are Windows file times. foundation/scripts/rut_scratch.py writes the same files.
namespace rsr
{
namespace
{
using U = std::uint64_t;
U file_time(const FILETIME &time)
{
    return U(time.dwHighDateTime) << 32 | time.dwLowDateTime;
}
// Opts absolute paths into long path support.
fs::path long_path(const fs::path &path)
{
    auto full = fs::absolute(path).lexically_normal();
    full.make_preferred();
    const auto &value = full.native();
    if (value.starts_with(L"\\\\?\\"))
        return full;
    if (value.starts_with(L"\\\\"))
        return fs::path(L"\\\\?\\UNC\\" + value.substr(2));
    return fs::path(L"\\\\?\\" + value);
}
// 0: there is no such path.
U created_at(const fs::path &path)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return GetFileAttributesExW(long_path(path).c_str(), GetFileExInfoStandard, &data) ? file_time(data.ftCreationTime)
                                                                                        : 0;
}
U process_start(HANDLE process)
{
    FILETIME start{}, end{}, kernel{}, user{};
    return GetProcessTimes(process, &start, &end, &kernel, &user) ? file_time(start) : 0;
}
// Anything that cannot be told for certain counts as running.
bool process_runs(DWORD id, U start)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id);
    if (!process)
        return GetLastError() != ERROR_INVALID_PARAMETER;
    const U found = process_start(process);
    const bool ended = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    CloseHandle(process);
    return !ended && (!found || found == start);
}
// Whether the process that made a path at this time still runs; the id may belong to a later process by now.
bool maker_runs(DWORD id, U created)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id);
    if (!process)
        return GetLastError() != ERROR_INVALID_PARAMETER;
    const U start = process_start(process);
    const bool ended = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    CloseHandle(process);
    return !ended && start <= created;
}
template <class T> bool number(std::string_view text, T &value)
{
    const auto [end, problem] = std::from_chars(text.data(), text.data() + text.size(), value);
    return problem == std::errc{} && end == text.data() + text.size();
}
fs::path journal_folder()
{
    return workspace_root() / "scratch";
}
// True when nothing recorded in the file is left.
bool remove_recorded(const fs::path &record)
{
    std::ifstream in(record, std::ios::binary);
    if (!in)
        return false;
    bool clean = true;
    for (std::string line; std::getline(in, line);)
    {
        const auto space = line.find(' ');
        U created{};
        if (space == line.npos || !number(std::string_view(line).substr(0, space), created) || !created)
            continue; // a line cut off by the crash
        const auto path = path_utf8(line.substr(space + 1));
        if (!path.is_absolute() || created_at(path) != created)
            continue;
        std::error_code ec;
        fs::remove_all(long_path(path), ec);
        clean &= !created_at(path);
    }
    return clean;
}
void sweep(const fs::path &journal)
{
    std::error_code ec;
    std::vector<fs::path> records;
    for (fs::directory_iterator item(journal, ec), end; !ec && item != end; item.increment(ec))
        records.push_back(item->path());
    for (const auto &record : records)
    {
        const auto name = path_text(record.stem());
        const auto dash = name.find('-');
        DWORD id{};
        U start{};
        if (record.extension() != L".txt" || dash == name.npos || !number(std::string_view(name).substr(0, dash), id) ||
            !number(std::string_view(name).substr(dash + 1), start) || process_runs(id, start))
            continue;
        if (remove_recorded(record))
            fs::remove(record, ec);
    }
}
// Folders of versions that named their owner instead of recording it: rut-<what>-<process id>-<ticks>-<serial>.
void sweep_named(const fs::path &folder)
{
    std::error_code ec;
    std::vector<fs::path> left;
    for (fs::directory_iterator item(folder, ec), end; !ec && item != end; item.increment(ec))
    {
        const auto name = path_text(item->path().filename());
        if (!name.starts_with("rut-"))
            continue;
        U part[3]{}; // serial, ticks, process id
        std::string_view rest = name;
        bool named = true;
        for (auto &value : part)
        {
            const auto dash = rest.rfind('-');
            named = named && dash != rest.npos && number(rest.substr(dash + 1), value);
            if (!named)
                break;
            rest = rest.substr(0, dash);
        }
        const U created = named && rest.size() > 4 && part[2] <= MAXDWORD ? created_at(item->path()) : 0;
        std::error_code kind;
        if (created && item->is_directory(kind) && !item->is_symlink(kind) && !maker_runs(DWORD(part[2]), created))
            left.push_back(item->path());
    }
    for (const auto &path : left)
        fs::remove_all(long_path(path), ec);
}
void write_record(const fs::path &journal, DWORD id, U start, const fs::path &created)
{
    const U time = created_at(created);
    if (!time)
        return;
    fs::create_directories(journal);
    std::ofstream out(journal / (std::to_string(id) + "-" + std::to_string(start) + ".txt"),
                      std::ios::binary | std::ios::app);
    out << time << ' ' << path_text(fs::absolute(created).lexically_normal()) << '\n';
}
}
void own_scratch(const fs::path &created) noexcept
{
    // Scratch that cannot be recorded is still removed by its owner in every case but a crash.
    try
    {
        static std::mutex mutex;
        static bool swept = false;
        std::lock_guard lock(mutex);
        if (!std::exchange(swept, true))
            sweep(journal_folder());
        write_record(journal_folder(), GetCurrentProcessId(), process_start(GetCurrentProcess()), created);
    }
    catch (...)
    {
    }
}
fs::path new_scratch_folder(std::string_view name)
{
    const auto base = fs::temp_directory_path() / path_utf8(std::string(name) + "-" + std::to_string(GetCurrentProcessId()));
    // Creating the folder is what claims it: one that is already there belongs to another run.
    for (U serial = 0;; ++serial)
    {
        auto folder = base;
        folder += "-" + std::to_string(serial);
        std::error_code ec;
        if (fs::create_directory(folder, ec))
        {
            own_scratch(folder);
            return folder;
        }
        if (ec)
            throw Error("Cannot create the scratch folder " + path_text(folder) + ": " + ec.message());
    }
}
void sweep_scratch() noexcept
{
    try
    {
        sweep(journal_folder());
        sweep_named(fs::temp_directory_path());
    }
    catch (...)
    {
    }
}
void test_scratch()
{
    const auto need = [](bool ok, const char *what) {
        if (!ok)
            throw Error(std::string("Scratch cleanup: ") + what);
    };
    const auto root = fs::temp_directory_path() /
                      ("rut-scratch-test-" + std::to_string(GetCurrentProcessId()) + "-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Remove
    {
        fs::path path;
        ~Remove()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } remove{root};
    const auto journal = root / "journal";
    const auto folder = [&](const char *name) {
        fs::create_directories(root / name / "inner");
        std::ofstream(root / name / "inner" / "file") << name;
        return root / name;
    };
    const auto start = process_start(GetCurrentProcess());
    const auto id = GetCurrentProcessId();
    const auto left = folder("left"), running = folder("running"), replaced = folder("replaced"),
               other = folder("other");
    // The same process id with another start time: that process has ended.
    write_record(journal, id, start - 1, left);
    write_record(journal, id, start, running);
    {
        std::ofstream out(journal / (std::to_string(id) + "-" + std::to_string(start - 2) + ".txt"), std::ios::binary);
        out << created_at(replaced) + 1 << ' ' << path_text(replaced) << "\n123";
    }
    sweep(journal);
    need(!fs::exists(left), "an ended run's folder was kept");
    need(fs::exists(running / "inner" / "file"), "a running process lost its folder");
    need(fs::exists(replaced / "inner" / "file"), "a folder RUT did not create was removed");
    need(fs::exists(other / "inner" / "file"), "a folder that was not recorded was removed");
    need(std::distance(fs::directory_iterator(journal), fs::directory_iterator{}) == 1, "finished records were kept");

    const auto pid = std::to_string(id);
    const auto named = folder(("rut-old-" + pid + "-12-0").c_str()), unnamed = folder(("other-" + pid + "-12-0").c_str()),
               short_name = folder(("rut-old-" + pid + "-0").c_str());
    sweep_named(root);
    need(fs::exists(named / "inner" / "file"), "a running process lost the folder with its id");
    // Made before this process started: an earlier one had the id.
    const HANDLE handle = CreateFileW(named.c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const U before = start - 1;
    const FILETIME old{DWORD(before), DWORD(before >> 32)};
    const bool aged = handle != INVALID_HANDLE_VALUE && SetFileTime(handle, &old, nullptr, nullptr);
    if (handle != INVALID_HANDLE_VALUE)
        CloseHandle(handle);
    need(aged, "the test could not age a folder");
    sweep_named(root);
    need(!fs::exists(named), "the folder of an ended process was kept");
    need(fs::exists(unnamed) && fs::exists(short_name), "a folder with another name was removed");

    const auto first = new_scratch_folder("rut-scratch-test-folder");
    const Remove remove_first{first};
    std::ofstream(first / "file") << "first";
    const auto second = new_scratch_folder("rut-scratch-test-folder");
    const Remove remove_second{second};
    need(first != second && fs::is_empty(second), "2 scratch folders of 1 name are shared");
    need(fs::exists(first / "file"), "a new scratch folder replaced the files of another");
}
}
