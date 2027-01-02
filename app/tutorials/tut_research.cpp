// ReSearch tutorials, first part: the example packages, the lessons that open them, and finding assets.
// Contract: research/tutorials/API.md. Example sources: app/tutorials/examples/research/source. The packages themselves are
// built at run time by the same tools RePackage, ReMDL and ReIgnite use. The research.* requests and states are in
// research_tutorial, engine/imgui_gui_research.cpp.
#include "../universal_internal.hpp"
#include "formats/audio.hpp"
#include "formats/efct_edit.hpp"
#include "foundation/ui_tutorial.hpp"
#include "foundation/map_parallel.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iterator>
#include <mutex>

#define PACK "research/tutorial_pack.rpak"
#define MODELS "research/tutorial_models.rpak"
#define EFFECTS "research/tutorial_effects.rpak"
#define TONE "research/tutorial_tone.wav"
#define ARCHIVE "research/tutorial_client_dir.vpk"

namespace
{
namespace fs = std::filesystem;
using rsr::ui::tutorial::Step;
using rsr::ui::tutorial::Tutorial;

// ------------------------------------------------------------------------------------------------ built example files
struct BuildFolder
{
    fs::path path;
    BuildFolder()
    {
        static std::atomic<unsigned> serial{0};
        const auto wanted = fs::temp_directory_path() /
                            ("rut-research-tutorial-" + std::to_string(GetCurrentProcessId()) + "-" +
                             std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
        if (!fs::create_directory(wanted))
            throw std::runtime_error("Could not make a temporary folder for the example package.");
        path = wanted;
    }
    BuildFolder(const BuildFolder &) = delete;
    BuildFolder &operator=(const BuildFolder &) = delete;
    ~BuildFolder()
    {
        std::error_code ec;
        if (!path.empty())
            fs::remove_all(path, ec);
    }
};
fs::path source()
{
    return rsr::universal_internal::root() / "app/tutorials/examples/research/source";
}
std::string read_file(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("The example file is missing: " + rsr::path_text(file, false));
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void write_file(const fs::path &out, const std::string &bytes)
{
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), std::streamsize(bytes.size()));
    file.close();
    if (!file)
        throw std::runtime_error("Could not write " + rsr::path_text(out, false));
}
// ReSearch keeps the files it shows open, so an example that is still there after the folder was refreshed is in use
// and already has the right content.
template <class Make> bool make_file(const fs::path &out, std::string &error, Make &&make)
{
    std::error_code ec;
    if (fs::is_regular_file(out, ec))
        return true;
    try
    {
        make();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
void run_studio(std::vector<std::string> args, const char *recipe, const fs::path &out)
{
    namespace ui = rsr::universal_internal;
    fs::create_directories(out);
    args.push_back("--out");
    args.push_back(rsr::path_text(out, false));
    args.push_back(rsr::path_text(source() / "models" / recipe, false));
    std::string report;
    if (ui::process(args, ui::state().python, &report, nullptr) != 0)
        throw std::runtime_error(report.empty() ? "ReMDL could not build the example model." : report);
}
void run_packer(const fs::path &manifest, const fs::path &out)
{
    const auto exe = rsr::universal_internal::effective_pack_tool(rsr::universal_internal::state());
    if (exe.empty())
        throw std::runtime_error("RePackage.exe is missing, so the example package cannot be made.");
    const auto program = rsr::path_utf8(exe);
    std::wstring command =
        L"\"" + program.wstring() + L"\" \"" + manifest.wstring() + L"\" --output \"" + out.wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        manifest.parent_path().c_str(), &si, &pi))
        throw std::runtime_error("RePackage.exe could not start.");
    CloseHandle(pi.hThread);
    {
        const rsr::map::PermitPause pause; // the core belongs to the program now
        WaitForSingleObject(pi.hProcess, INFINITE);
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (code)
        throw std::runtime_error("RePackage could not build the example package.");
}
// Each package is built once per run of RUT and kept in memory, so restarting a tutorial does not wait again.
bool make_pack(const fs::path &out, std::string &error)
{
    return make_file(out, error, [&] {
        static std::mutex mutex;
        static std::string built;
        std::scoped_lock lock(mutex);
        if (built.empty())
        {
            BuildFolder folder;
            fs::copy(source() / "assets", folder.path / "assets", fs::copy_options::recursive);
            fs::copy_file(source() / "tutorial_pack.json", folder.path / "tutorial_pack.json");
            run_packer(folder.path / "tutorial_pack.json", folder.path / "out");
            built = read_file(folder.path / "out" / "tutorial_pack.rpak");
        }
        write_file(out, built);
    });
}
bool make_models(const fs::path &out, std::string &error, bool stream)
{
    return make_file(out, error, [&] {
        static std::mutex mutex;
        static std::string package, streamed;
        std::scoped_lock lock(mutex);
        if (package.empty() || streamed.empty())
        {
            BuildFolder folder;
            const auto crate = folder.path / "crate", arm = folder.path / "arm", move = folder.path / "move";
            run_studio({"studio", "compile", "--target", "apex-s3", "--outputs", "rmdl", "--bvh", "render"},
                       "crate.qc", crate);
            run_studio({"studio", "compile", "--target", "apex-s3", "--outputs", "rmdl"}, "arm.qc", arm);
            run_studio({"studio", "compile-animation"}, "arm.qc", move);
            const auto assets = folder.path / "assets";
            auto place = [&](const fs::path &from, const char *extension, const fs::path &to) {
                fs::create_directories((assets / to).parent_path());
                for (const auto &entry : fs::recursive_directory_iterator(from))
                    if (entry.is_regular_file() && entry.path().extension() == extension)
                    {
                        fs::copy_file(entry.path(), assets / to);
                        return;
                    }
                throw std::runtime_error(std::string("ReMDL made no ") + extension + " file for the example model.");
            };
            for (const char *extension : {".rmdl", ".vg", ".phy"})
                place(crate, extension, std::string("mdl/tutorial/crate") + extension);
            for (const char *extension : {".rmdl", ".vg"})
                place(arm, extension, std::string("mdl/tutorial/arm") + extension);
            place(move, ".rrig", "animrig/tutorial/arm.rrig");
            place(move, ".rseq", "animseq/tutorial/arm_idle.rseq");
            fs::copy_file(source() / "tutorial_models.json", folder.path / "tutorial_models.json");
            const auto result = folder.path / "out";
            run_packer(folder.path / "tutorial_models.json", result);
            auto made = read_file(result / "tutorial_models.rpak");
            streamed = read_file(result / "tutorial_models.starpak");
            package = std::move(made);
        }
        write_file(out, stream ? streamed : package);
    });
}
bool make_models_rpak(const fs::path &out, std::string &error)
{
    return make_models(out, error, false);
}
bool make_models_starpak(const fs::path &out, std::string &error)
{
    return make_models(out, error, true);
}
bool make_effects(const fs::path &out, std::string &error)
{
    return make_file(out, error, [&] {
        rsr::efct_edit::save_rpak(rsr::efct_edit::from_pack_json(read_file(source() / "tutorial_effect.json")), out);
    });
}
// A soft 3 note chime.
bool make_tone(const fs::path &out, std::string &error)
{
    return make_file(out, error, [&] {
        rsr::AudioClip clip;
        clip.sample_rate = 48000;
        clip.channels = 1;
        const float notes[] = {523.25f, 659.25f, 783.99f};
        const float seconds = 2, rate = 48000;
        for (int i = 0; i < int(seconds * rate); ++i)
        {
            const float t = float(i) / rate;
            float v = 0;
            for (int n = 0; n < int(std::size(notes)); ++n)
                if (const float at = t - float(n) * .25f; at > 0)
                    v += .22f * std::sin(6.2831853f * notes[n] * at) * std::exp(-at * 3) * std::min(1.f, at * 200);
            v *= std::min(1.f, (seconds - t) * 20);
            clip.samples.push_back(std::int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767)));
        }
        const auto bytes = rsr::encode_wav(clip);
        write_file(out, {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
    });
}
bool make_archive(const fs::path &out, std::string &error)
{
    return make_file(out, error, [&] { write_file(out, read_file(source() / out.filename())); });
}
RSR_TUTORIAL_EXAMPLE(PACK, make_pack);
RSR_TUTORIAL_EXAMPLE(MODELS, make_models_rpak);
RSR_TUTORIAL_EXAMPLE("research/tutorial_models.starpak", make_models_starpak);
RSR_TUTORIAL_EXAMPLE(EFFECTS, make_effects);
RSR_TUTORIAL_EXAMPLE(TONE, make_tone);
RSR_TUTORIAL_EXAMPLE(ARCHIVE, make_archive);
RSR_TUTORIAL_EXAMPLE("research/tutorial_client_000.vpk", make_archive);

// ------------------------------------------------------------------------------------------------------------ lessons
RSR_TUTORIAL_LESSON("research.open.pack", "Open the example package")
{
    t.step("Open the example package",
           "This part uses a small package made for the tutorial. It is added to the list, and your own packages stay "
           "open.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(PACK)
        .on_state("research.open.pack")
        .request("research.open", PACK);
}
RSR_TUTORIAL_LESSON("research.open.models", "Open the example models")
{
    t.step("Open the example models",
           "This part uses a package with 2 small models: a crate that stands still and an arm that moves.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(MODELS)
        .on_state("research.open.models")
        .request("research.open", MODELS);
}
RSR_TUTORIAL_LESSON("research.open.effects", "Open the example effect")
{
    t.step("Open the example effect", "This part uses a package with 1 particle effect, a small fountain.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(EFFECTS)
        .on_state("research.open.effects")
        .request("research.open", EFFECTS);
}
RSR_TUTORIAL_LESSON("research.open.sound", "Open the example sound")
{
    t.step("Open the example sound", "This part uses a short chime made for the tutorial.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(TONE)
        .on_state("research.open.sound")
        .request("research.open", TONE);
}
RSR_TUTORIAL_LESSON("research.open.vpk", "Open the example VPK")
{
    t.step("Open the example VPK",
           "A VPK is an older kind of package. This one holds a material file and a texture for a crate.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(ARCHIVE)
        .on_state("research.open.vpk")
        .request("research.open", ARCHIVE);
}

void begin(Tutorial &t)
{
    t.examples("research");
    t.unsaved("research.unsaved");
}
Step pack_step(Tutorial &t, const char *title, const char *body)
{
    return t.step(title, body).need("research.open.pack", "This step uses the example package.");
}

// ================================================================================================= 1. start here
RSR_TUTORIAL("research.start", "research", "Start here: find, view and export an asset",
             "Open a package, find an asset, look at it and save it as normal files.")
{
    begin(t);

    t.step("What ReSearch is for",
           "ReSearch lets you look inside game packages. You can view textures, models and materials, listen to "
           "sounds, read text, and save any of it as files for other programs.");

    t.step("What a package is",
           "A game keeps thousands of files packed together in large files called packages. Their names end in .rpak "
           "or .vpk. Each item inside is an asset, for example 1 texture or 1 model.");

    t.step("Open a package",
           "The plus opens packages. Here you open a small one made for this tutorial, so you do not need a game. "
           "Opening a package never changes it.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(PACK)
        .on_state("research.open.pack")
        .request("research.open", PACK);

    pack_step(t, "The asset list",
              "Every asset in your open packages has a row here. Some rows show a long code that starts with 0x. The "
              "package stores no name for those assets, only that number, which is called a GUID.")
        .target("research.panel.list")
        .missing("The list is the panel on the left of ReSearch.");

    pack_step(t, "Search", "Type part of a name to narrow the list. Here you look for a metal plate.")
        .target("kit.search.##retriever-filter")
        .focus("research.panel.list")
        .action("Type plate.")
        .missing("The box says \"Filter by name or GUID\" and is above the list.")
        .open("research.table", "off")
        .on_state("research.searched")
        .type("kit.search.##retriever-filter", "plate");

    pack_step(t, "Select the plate", "Click an asset to select it and show it in the middle.")
        .target("research.asset.d742a896921af8ef")
        .focus("research.panel.preview")
        .action("Click the plate row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "matl:material/tutorial/plate.rpak")
        .on_state("research.selected.material")
        .press("research.asset.d742a896921af8ef");

    pack_step(t, "The preview",
              "The middle shows the selected asset. This one is a material, which describes how a surface looks and "
              "usually combines several textures. Other assets are shown as a picture, a 3D model, a table, text or a "
              "sound.")
        .target("research.panel.preview")
        .missing("The preview is the large area in the middle of ReSearch.")
        .open("research.select", "matl:material/tutorial/plate.rpak");

    pack_step(t, "The info panel",
              "The right side shows information about the selected asset and has buttons for working with it.")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.")
        .open("research.select", "matl:material/tutorial/plate.rpak")
        .open("research.info_tab", "asset");

    pack_step(t, "Export it",
              "Export saves the asset as normal files. RUT asks for a folder first. For this tutorial, the folder "
              "window opens in the practice folder, so your own files are not touched. Choose that folder.")
        .target("kit.header.primary")
        .focus("research.panel.preview")
        .action("Click Export, then confirm the folder.")
        .missing("Export is at the right end of the bar at the top of ReSearch.")
        .open("research.select", "matl:material/tutorial/plate.rpak")
        .open("research.export_folder", "first_export")
        .on_state("research.exported");

    pack_step(t, "What was saved",
              "The files are in the folder you chose. Beside that folder is a report that ends in .export-report.json. "
              "It lists what was saved and anything that went wrong.")
        .target("research.panel.info")
        .missing("The info panel is on the right of ReSearch.");

    pack_step(t, "Clear the search", "Empty the box to see every asset again.")
        .target("kit.search.##retriever-filter")
        .focus("research.panel.list")
        .action("Clear the search box, or click Do it for me.")
        .missing("The box is above the list on the left.")
        .open("research.table", "off")
        .on_edit("kit.search.##retriever-filter")
        .request("research.clear_filters");

    t.step("Where to go next",
           "You now know the main workflow. The other ReSearch tutorials cover packages, filters, each kind of preview "
           "and export in more detail. When you leave a tutorial, the example packages close by themselves.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// =================================================================================================== 2. packages
RSR_TUTORIAL("research.packages", "research", "Open and close packages",
             "Which files ReSearch opens, how to add more, view only 1 and close them.")
{
    begin(t);

    t.step("Files you can open",
           "ReSearch opens .rpak and .vpk packages, .mbnk sound banks and .wav sounds. You choose files, not a folder. "
           "In the file window, hold Ctrl to choose several at once.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .missing("The plus icon is beside PACKAGES in the panel on the left.");

    t.step("RPAK and VPK",
           "An RPAK holds assets in the form the game uses, such as models and textures. A VPK is more like a zip "
           "file, with file names and folders inside. A VPK is split into parts. Always open the part that ends in "
           "_dir.vpk.");

    pack_step(t, "The package list", "Each open package has a row under PACKAGES.")
        .target("research.package.tutorial_pack.rpak")
        .focus("research.panel.list")
        .missing("Package rows are at the top of the panel on the left.");

    t.step("Add a second package",
           "Opening another package adds it to the list. A package that is already open is not opened twice.")
        .target("research.open_packages")
        .focus("research.panel.list")
        .action("Click Do it for me, or click the plus and pick the file below.")
        .missing("The plus icon is beside PACKAGES in the panel on the left.")
        .path(ARCHIVE)
        .on_state("research.open.vpk")
        .request("research.open", ARCHIVE);

    t.step("Drag and drop",
           "You can also drag packages from a Windows folder and drop them anywhere in this window. This does the same "
           "as the plus.")
        .target("research.drop")
        .focus("research.panel.list")
        .missing("You can drop files anywhere in ReSearch.");

    pack_step(t, "View only 1 package", "With many packages open, the list gets long. Click a package row to "
                                               "show only its assets.")
        .target("research.package.tutorial_pack.rpak")
        .focus("research.panel.list")
        .action("Click the row tutorial_pack.rpak.")
        .missing("Package rows are at the top of the panel on the left.")
        .on_state("research.package_filtered")
        .press("research.package.tutorial_pack.rpak");

    pack_step(t, "Show everything again", "Click the same row again, or click All packages.")
        .target("research.package.tutorial_pack.rpak")
        .focus("research.panel.list")
        .action("Click the row tutorial_pack.rpak again.")
        .missing("Package rows are at the top of the panel on the left.")
        .on_click()
        .request("research.clear_filters");

    pack_step(t, "The right-click menu",
              "Right-click a package row for more choices. \"Show only this package\" does the same as a click. "
              "\"Package details\" shows facts about the package. \"Unload\" closes it, and \"Unload all\" closes "
              "every package.")
        .target("research.package.tutorial_pack.rpak")
        .focus("research.panel.list")
        .action("Right-click the row and look at the menu, then click Next.")
        .missing("Package rows are at the top of the panel on the left.");

    t.step("Unload is safe",
           "Unload only closes the package in ReSearch and frees memory. The file on your disk stays. If a package has "
           "unsaved changes, save them before you unload it.")
        .target("research.panel.list")
        .missing("The list is the panel on the left of ReSearch.");

    t.step("With a game installed",
           "A game keeps its packages in its own folders. In Apex Season 3, the RPAK files are in paks, Win64, and the "
           "VPK files are in vpk. Large textures and models also need the .starpak files, so open the RPAK where it is "
           "and do not move it.");

    t.step("Where to go next", "Next, try the tutorial about search, types and selection to find things in large "
                               "packages.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ==================================================================================================== 3. filters
RSR_TUTORIAL("research.find", "research", "Find assets: search, types and selection",
             "Search by name or number, show only some types, and select many assets at once.")
{
    begin(t);

    pack_step(t, "Search by name",
              "The search covers asset names and package file names. Upper and lower case do not matter.")
        .target("kit.search.##retriever-filter")
        .focus("research.panel.list")
        .action("Type plate.")
        .missing("The box says \"Filter by name or GUID\" and is above the list.")
        .open("research.table", "off")
        .on_state("research.searched")
        .type("kit.search.##retriever-filter", "plate");

    pack_step(t, "Search by GUID",
              "You can find assets without a name by their GUID. This is the GUID of a texture in the example package.")
        .target("kit.search.##retriever-filter")
        .focus("research.panel.list")
        .action("Replace the text with 5dbcb7fd.")
        .missing("The box is above the list on the left.")
        .open("research.table", "off")
        .on_edit("kit.search.##retriever-filter")
        .type("kit.search.##retriever-filter", "5dbcb7fd");

    pack_step(t, "How many are shown",
              "This line shows how many assets are in the list now and how many are open in total.")
        .target("research.count")
        .focus("research.panel.list")
        .missing("The line is at the bottom of the list on the left.")
        .open("research.table", "off");

    pack_step(t, "Show only textures",
              "Each of these small buttons shows 1 kind of asset. Only kinds found in your open packages appear.")
        .target("research.chip.Textures")
        .focus("research.panel.list")
        .action("Click Textures.")
        .missing("The buttons are above the list on the left.")
        .open("research.table", "off")
        .on_state("research.types_hidden")
        .press("research.chip.Textures");

    pack_step(t, "Show all kinds", "All turns off the kind filter. It does not clear the search box.")
        .target("research.chip_all")
        .focus("research.panel.list")
        .action("Click All.")
        .missing("All is the first small button above the list.")
        .open("research.table", "off")
        .on_state("research.types_all")
        .press("research.chip_all");

    pack_step(t, "Every type",
              "The \"...\" button lists every type with its own check box. You can also use \"Show all\" and \"Hide "
              "all\", show the full path of each asset, and change the size of the thumbnails.")
        .target("research.chip_more")
        .focus("research.types_popup")
        .action("Click \"...\".")
        .missing("The \"...\" button is the last small button above the list.")
        .open("research.table", "off")
        .on_click()
        .press("research.chip_more");

    pack_step(t, "Clear the filters", "If an asset seems to be missing, the usual reason is a search text or a hidden "
                                      "type.")
        .target("kit.search.##retriever-filter")
        .focus("research.panel.list")
        .action("Clear the search box, or click Do it for me.")
        .missing("The box is above the list on the left.")
        .open("research.table", "off")
        .on_edit()
        .request("research.clear_filters");

    pack_step(t, "Select the crate texture", "A normal click selects 1 asset and clears the previous selection.")
        .target("research.asset.5dbcb7fd68b6c0a6")
        .focus("research.panel.preview")
        .action("Click the marked row.")
        .missing("The row is in the list on the left. Clear the search box if you cannot see it.")
        .open("research.table", "off")
        .open("research.show", "txtr:texture/tutorial/crate_col.rpak")
        .on_state("research.selected.texture")
        .press("research.asset.5dbcb7fd68b6c0a6");

    pack_step(t, "Select more",
              "Hold Ctrl and click to add or remove 1 asset. Hold Shift and click to select everything in between. "
              "Ctrl+A selects every asset shown in the list.")
        .target("research.panel.list")
        .action("Hold Ctrl and click another row.")
        .missing("The list is the panel on the left of ReSearch.")
        .open("research.table", "off")
        .on_state("research.multi");

    pack_step(t, "Be careful with double-clicks",
              "Double-clicking a row starts an export. RUT asks for a folder first, so you can still cancel.")
        .target("research.panel.list")
        .missing("The list is the panel on the left of ReSearch.");

    t.step("Where to go next", "The next tutorial covers the details table, which can sort assets.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}

// ================================================================================================ 4. details table
RSR_TUTORIAL("research.table", "research", "The details table",
             "View assets in a wide table, sort them, and work with groups of packages.")
{
    begin(t);

    pack_step(t, "Open the table",
              "The list is good for browsing. The table is better for comparing, because it shows the facts about each "
              "asset in columns.")
        .target("kit.icon_button.as-table")
        .focus("research.panel.list")
        .action("Click the table icon, called Details table.")
        .missing("The icon is at the bottom of the list on the left.")
        .on_state("research.table_view")
        .request("research.table", "on");

    pack_step(t, "Rows and columns",
              "Each row is 1 asset. Click a column title to sort by it, and click again to reverse the order. "
              "Right-click a title to show more columns: Version, GUID and Package.")
        .target("research.panel.preview")
        .focus("research.panel.list")
        .missing("The table takes the place of the thumbnail list.")
        .open("research.table", "on")
        .sharp();

    pack_step(t, "Search in the table", "This box works like the search in the list. Both share the same text.")
        .target("research.table_search")
        .action("Type plate.")
        .missing("The box says \"Search assets, GUIDs or packages...\" and is above the table.")
        .open("research.table", "on")
        .on_state("research.searched")
        .type("research.table_search", "plate");

    pack_step(t, "Table options",
              "Options has \"Show full paths\", \"Show RUI package copies\" and \"Hide silent events\". RUI is the "
              "game's format for menus and on-screen displays. The last option hides sound events that make no sound.")
        .target("research.table_options")
        .focus("research.table_options_popup")
        .action("Click Options.")
        .missing("Options is above the table.")
        .open("research.table", "on")
        .on_click()
        .press("research.table_options");

    pack_step(t, "Choose types", "This menu shows and hides types. It also tells you how many of them are shown now.")
        .target("research.table_types")
        .missing("The menu starts with \"Asset types\" and is above the table.")
        .open("research.table", "on");

    pack_step(t, "Choose packages", "This menu limits the search to 1 package or includes all of them.")
        .target("research.table_packages")
        .missing("The menu starts with \"Search packages\" and is above the table.")
        .open("research.table", "on");

    pack_step(t, "Package groups",
              "Open packages are grouped as \"Loaded RPAKs\", \"Loaded VPKs\" and \"Other sources\". Open a group to "
              "see its files. Each file has an Unload button, which closes the package but keeps the file on disk.")
        .target("research.table_group.rpak")
        .action("Click the group to open or close it.")
        .missing("The groups are near the table.")
        .open("research.table", "on")
        .on_click()
        .press("research.table_group.rpak");

    pack_step(t, "Back to the list", "\"Thumbnail rows\" brings back the list with thumbnails.")
        .target("research.thumbnail_rows")
        .action("Click \"Thumbnail rows\".")
        .missing("The button is above the table.")
        .on_state("research.rows_view")
        .press("research.thumbnail_rows");

    t.step("Where to go next", "Next, take a closer look at each kind of asset. Textures are a good place to start.")
        .target("shell.menu.tutorials")
        .missing("The Tutorials menu is at the top of the window.");
}
} // namespace
