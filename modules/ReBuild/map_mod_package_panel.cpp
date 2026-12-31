// Asynchronous native map-mod assembly. No external launcher. The Build tool panel draws it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include "modules/ReBuild/map_mod_package_panel.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/map_compile_panel.hpp"
#include "foundation/core.hpp"
#include "imgui.h"
#include <atomic>
#include <optional>
#include <thread>
namespace rsr
{
namespace
{
struct Completion
{
    map::MapModPackageResult result;
    std::string error;
    bool success{};
};
struct State
{
    MapModPackageSettings settings;
    std::filesystem::path candidate;
    std::string map_name, error;
    std::thread worker;
    std::atomic_bool finished{false}, cancel{false};
    Completion pending;
    std::optional<Completion> last;
    ~State()
    {
        cancel = true;
        if (worker.joinable())
            worker.join();
    }
};
State &state()
{
    static State s;
    return s;
}
void poll(State &s)
{
    if (s.worker.joinable() && s.finished.load(std::memory_order_acquire))
    {
        s.worker.join();
        s.last = std::move(s.pending);
        s.finished = false;
    }
}
}
std::vector<std::filesystem::path> map_choose_paths(bool folder, bool multiple, const wchar_t *title,
                                                    const wchar_t *filter_name, const wchar_t *filter)
{
    IFileOpenDialog *raw{};
    if (FAILED(rsr::dialogs::create_open(&raw)))
        throw Error("Cannot open the file picker");
    struct Release
    {
        IFileOpenDialog *p;
        ~Release() { p->Release(); }
    } release{raw};
    DWORD flags = FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST) |
                  (multiple ? FOS_ALLOWMULTISELECT : 0);
    if (FAILED(raw->SetOptions(flags)) || FAILED(raw->SetTitle(title)))
        throw Error("Cannot open the file picker");
    if (!folder && filter)
    {
        COMDLG_FILTERSPEC spec{filter_name ? filter_name : filter, filter};
        raw->SetFileTypes(1, &spec);
    }
    auto status = raw->Show(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw));
    if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    if (FAILED(status))
        throw Error("The file picker closed with an error. Try again");
    IShellItemArray *items{};
    if (FAILED(raw->GetResults(&items)))
        throw Error("Windows did not say which files were chosen. Try again");
    struct ReleaseItems
    {
        IShellItemArray *p;
        ~ReleaseItems() { p->Release(); }
    } release_items{items};
    DWORD count{};
    if (FAILED(items->GetCount(&count)))
        throw Error("Windows did not say which files were chosen. Try again");
    std::vector<std::filesystem::path> output;
    for (DWORD i = 0; i < count; ++i)
    {
        IShellItem *item{};
        if (FAILED(items->GetItemAt(i, &item)))
            throw Error("Windows did not say which files were chosen. Try again");
        PWSTR path{};
        auto result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
        item->Release();
        if (FAILED(result))
            throw Error("This item is not a file or folder on a drive. Choose another one");
        output.emplace_back(path);
        CoTaskMemFree(path);
    }
    return output;
}
MapModPackageSettings &map_mod_package_settings()
{
    return state().settings;
}
void set_map_mod_package_candidate(const std::filesystem::path &path, std::string_view map_name)
{
    auto &s = state();
    poll(s);
    if (s.worker.joinable())
        return;
    s.candidate = path;
    s.map_name = std::string(map_name);
}
std::string map_mod_rpak_problem(const std::filesystem::path &mods_parent)
{
    try
    {
        return map::plugin_problem(
            "This choice", map::RpakOnlyMapsPlugin::file,
            map::map_mod_file_plugin(mods_parent, map_live_game_folder(map_live_test_settings())));
    }
    catch (const std::exception &e)
    {
        return std::string(map::RpakOnlyMapsPlugin::label) +
               " cannot be used because the plugins of the game could not be checked: " + e.what();
    }
}
bool start_map_mod_package()
{
    auto &s = state();
    poll(s);
    if (s.worker.joinable())
        return false;
    s.error.clear();
    s.last.reset();
    if (s.candidate.empty())
    {
        s.error = "Build the map first";
        return false;
    }
    map::MapModPackageOptions options;
    options.archive_map = s.settings.archive_map;
    options.file_store = s.settings.file_store;
    options.candidate_directory = s.candidate;
    options.destination_parent = s.candidate.parent_path();
    options.game_folder = map_live_game_folder(map_live_test_settings());
    options.mod_folder = s.map_name + "_mod";
    options.map_name = s.map_name;
    options.map_version = s.settings.version;
    options.mod_name = s.settings.name;
    options.mod_author = s.settings.author;
    options.mod_description = s.settings.description;
    options.particle_residency_contract = s.settings.contract;
    options.curated_assets = s.settings.packages;
    s.cancel = false;
    s.pending = {};
    options.cancel = &s.cancel;
    s.worker = std::thread([&s, options = std::move(options)]() {
        Completion done;
        rsr::job_log::Job log("rebuild", "package " + options.map_name, options.cancel);
        rsr::job_log::Item packing("mod", options.mod_folder);
        try
        {
            done.success = map::package_map_mod(options, done.result, done.error);
        }
        catch (const std::exception &e)
        {
            done.error = e.what();
        }
        if (!done.success)
        {
            packing.fail(done.error);
            log.fail(done.error);
        }
        else
            for (const auto &warning : done.result.warnings)
                rsr::job_log::warn(warning);
        s.pending = std::move(done);
        s.finished.store(true, std::memory_order_release);
    });
    return true;
}
MapModPackageStatus map_mod_package_status()
{
    auto &s = state();
    poll(s);
    MapModPackageStatus status;
    status.busy = s.worker.joinable();
    status.error = s.error;
    if (s.last)
    {
        const auto &c = *s.last;
        status.has_result = true;
        status.succeeded = c.success;
        if (!c.error.empty())
            status.error = c.error;
        status.output = c.result.output_directory;
        status.log = c.result.warnings;
        if (!c.result.backup_directory.empty())
            status.log.push_back("The mod that was there before is kept in: " + path_text(c.result.backup_directory, false));
        if (!c.result.retained_staging.empty())
            status.log.push_back("Files kept from the failed mod: " + path_text(c.result.retained_staging, false));
    }
    return status;
}
void cancel_map_mod_package()
{
    state().cancel = true;
}
bool map_mod_package_running()
{
    auto &s = state();
    poll(s);
    return s.worker.joinable();
}
void shutdown_map_mod_package_panel()
{
    auto &s = state();
    s.cancel = true;
    if (s.worker.joinable())
        s.worker.join();
    if (s.finished.load())
    {
        s.last = std::move(s.pending);
        s.finished = false;
    }
}
}
