// Original recovery lifecycle and last-good-data regression tests.
#include "modules/ReBuild/map_recovery.hpp"
#include "formats/map_project_io.hpp"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>
#include <stdexcept>
#include <thread>
namespace rsr::map
{
namespace
{
void require(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void require(bool passed, const std::string &text)
{
    if (!passed)
        require(false, text.c_str());
}
std::string read(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
void write(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    require(bool(file.write(text.data(), std::streamsize(text.size()))), "Cannot write owned recovery fixture");
}
struct Fixture
{
    std::filesystem::path directory;
    Fixture()
    {
        static std::atomic_uint64_t serial{};
        directory = default_map_recovery_directory().parent_path() /
                    (L"recovery-self-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                     std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
        require(std::filesystem::create_directory(directory), "Recovery fixture directory already exists");
    }
    ~Fixture()
    {
        const auto attributes = GetFileAttributesW(directory.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            std::error_code ec;
            std::filesystem::remove_all(directory, ec);
        }
    }
};
void completed(MapRecoveryService &service, std::uint64_t expected, bool expect_saved = true)
{
    std::string message;
    bool saved = false;
    std::uint64_t revision{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!service.poll(message, &saved, &revision))
    {
        require(std::chrono::steady_clock::now() < deadline, "Recovery worker failed to finish within10 seconds");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(saved == expect_saved && revision == expected && !message.empty() && !service.busy(),
            "Recovery completion lost success/revision/message or busy state");
}
}
void test_map_recovery()
{
    Fixture fixture;
    std::string error;
    Editor editor;
    auto id = editor.add_terrain(make_flat_terrain_grid(2, 2, 16, "terrain/recovery"), error);
    require(id != 0, error.c_str());
    const auto authored = fixture.directory / L"authored.rmap";
    write(authored, "source-content-must-stay-unchanged");
    const auto source_before = read(authored);
    const auto directory = fixture.directory / L"snapshots";
    MapRecoveryService service(directory);
    require(service.schedule(editor.document(), authored, 1, error), error);
    require(service.busy() && !service.schedule(editor.document(), authored, 2, error),
            "Recovery accepted overlapping writes");
    completed(service, 1);
    std::vector<RecoveryEntry> entries;
    require(list_map_recovery(directory, entries, error) && entries.size() == 1, error);
    require(entries[0].revision == 1 && entries[0].file.filename().string().size() == 66 &&
                entries[0].source.find("authored.rmap") != std::string::npos,
            "Recovery filename/header did not retain the selected source/revision");
    Document restored;
    require(load_map_recovery(directory, entries[0], restored, error), error);
    std::string expected, actual;
    require(serialize_project(editor.document(), expected, error) && serialize_project(restored, actual, error) &&
                actual == expected,
            "Recovery did not preserve the complete project");
    for (std::uint64_t revision = 2; revision <= 5; ++revision)
    {
        require(service.schedule(editor.document(), authored, revision, error), error);
        completed(service, revision);
    }
    require(list_map_recovery(directory, entries, error) && entries.size() == 3,
            "Recovery did not retain exactly three rolling slots");
    std::set<std::uint64_t> revisions;
    for (const auto &entry : entries)
        revisions.insert(entry.revision);
    require(revisions == std::set<std::uint64_t>{3, 4, 5},
            "Recovery rolling slots retained stale or missing revisions");
    auto stale = *std::find_if(entries.begin(), entries.end(), [](const auto &entry) { return entry.revision == 5; });
    for (std::uint64_t revision = 6; revision <= 8; ++revision)
    {
        require(service.schedule(editor.document(), authored, revision, error), error);
        completed(service, revision);
    }
    const auto retained = restored;
    require(!load_map_recovery(directory, stale, restored, error) && error.find("changed") != std::string::npos,
            "Recovery accepted a slot changed since selection");
    require(list_map_recovery(directory, entries, error) && entries.size() == 3, error);
    auto latest = *std::find_if(entries.begin(), entries.end(), [](const auto &entry) { return entry.revision == 8; });
    auto bytes = read(latest.file);
    require(!bytes.empty(), "Recovery fixture missing payload");
    bytes.back() = bytes.back() == 'x' ? 'y' : 'x';
    write(latest.file, bytes);
    require(!load_map_recovery(directory, latest, restored, error) && error.find("hash") != std::string::npos,
            "Recovery accepted a tampered payload");
    require(serialize_project(restored, actual, error) && serialize_project(retained, expected, error) &&
                actual == expected,
            "Failed recovery changed output");
    auto outside = latest;
    outside.file = fixture.directory / latest.file.filename();
    require(!load_map_recovery(directory, outside, restored, error), "Recovery accepted a path outside its directory");
    write(directory / L"unrelated.recovery", "unmanaged-user-file");
    write(directory / L"auto-0000000000000000-0000000000000000-0000000000000000-0.recovery", "incomplete-header");
    require(list_map_recovery(directory, entries, error) && entries.size() == 3,
            "Recovery offered a malformed header or unmanaged filename");
    require(read(directory / L"unrelated.recovery") == "unmanaged-user-file", "Recovery modified an unmanaged file");
    const auto unavailable = fixture.directory / L"not-a-directory";
    write(unavailable, "keep");
    MapRecoveryService failing(unavailable);
    require(failing.schedule(editor.document(), authored, 10, error), error);
    completed(failing, 10, false);
    require(read(unavailable) == "keep", "Failed recovery overwrote a conflicting file");
    require(read(authored) == source_before, "Recovery changed the authored source map");
}
}
