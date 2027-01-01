// Offline tests of the part of RPAK-Only Maps that does not need the game.
// rpak_only_maps_tests <mod folder> <files folder>
// rpak_only_maps_tests <game executable>
// <mod folder> holds resource_requirements.json and, somewhere inside, the packages it names, made by RUT
// (wrap-pak) from <files folder>. Every file of <files folder> the requirements list must come back byte for byte.
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <windows.h>
#include "foundation/engine_files.hpp"
#include "foundation/plugin_mods.hpp"
#include "plugins/rpak_only_maps/rpak_only_maps_core.hpp"

namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::cout << (ok ? "PASS " : "FAIL ") << what << '\n';
    failures += !ok;
}
}

// Mods are found wherever they are, and say in their own data what a plugin does for them.
void mods_by_their_data()
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("rut-mods-" + std::to_string(GetCurrentProcessId()));
    const auto write = [&](const char *name, const std::string &value) {
        fs::create_directories((root / name).parent_path());
        std::ofstream(root / name, std::ios::binary) << value;
    };
    std::vector<std::string> problems;
    const auto note = [&](const std::string &text) { problems.push_back(text); };
    write("one/mod.vdf", "");
    write("one/kept/mod.vdf", "");
    write("group/deeper/two/mod.vdf", "");
    write("no mod/readme.txt", "");
    write("mods.vdf", "");
    const auto found = modfiles::modFolders(root, note);
    check(found == std::vector<fs::path>{root / "group/deeper/two", root / "one"} && problems.empty(),
          "mods at any depth, without the copies inside a mod");
    const std::string format = "{\"format\":\"resource-mod-requirements-v1\"";
    write("one/resource_requirements.json", format + ",\"ordnanceWeapons\":[\"Mp_A\",\"mp_b\"]}");
    write("group/deeper/two/resource_requirements.json", format + ",\"ordnanceWeapons\":[\"mp_b\",\"mp_c\"]}");
    check(mod_packages::readWords(found, "ordnanceWeapons", note) == std::set<std::string>{"mp_a", "mp_b", "mp_c"} &&
              problems.empty(),
          "the lists of all mods together");
    check(mod_packages::readWords(found, "other", note).empty() && problems.empty(), "a list no mod has");
    write("one/resource_requirements.json", format + ",\"ordnanceWeapons\":1}");
    check(mod_packages::readWords(found, "ordnanceWeapons", note).size() == 2 && problems.size() == 1,
          "a broken list costs only its own mod and is said");
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

int main(int argc, char **argv)
{
    using namespace rpak_only_maps;
    mods_by_their_data();
    const std::vector<std::string> roots{"c:/game", "d:/other"};
    const auto one = [&](std::string_view request) { return candidates(request, roots); };
    check(one("maps/MP_X.bsp") == std::vector<std::string>{"maps/mp_x.bsp"}, "relative request is 1 lower-case name");
    check(one("//GAME/maps\\mp_x.bsp") == std::vector<std::string>{"maps/mp_x.bsp"}, "path ID is dropped");
    check(one("C:\\Game\\platform\\scripts\\a.txt") ==
              std::vector<std::string>{"platform/scripts/a.txt", "scripts/a.txt", "a.txt"},
          "absolute request below a root gives every tail, longest first");
    check(one("D:\\other\\vpk\\englishclient_mp_x.bsp.pak000_dir.vpk").front() ==
              "vpk/englishclient_mp_x.bsp.pak000_dir.vpk",
          "second root is used");
    check(isPlaceOf("C:\\Game\\platform\\Maps\\mp_x.bsp", "maps/mp_x.bsp"), "place of a loose map");
    check(!isPlaceOf("C:\\Game\\vpk\\client_mp_x.bsp.pak000_000.vpk", "maps/mp_x.bsp"),
          "the archive of a map is not the map");
    check(!isPlaceOf("C:\\Game\\oldmaps/mp_x.bsp", "maps/mp_x.bsp"), "a place is matched by whole folder names");
    check(!isPlaceOf("", "maps/mp_x.bsp") && !isPlaceOf("maps/mp_x.bsp", ""), "empty place or name");
    check(one("E:\\elsewhere\\a.txt").empty(), "absolute request outside the roots is not served");
    check(one("c:/gamefolder/a.txt").empty(), "a root is matched by whole folder names");
    check(one("").empty(), "empty request");
    check(wildcard("*", "a.vpk") && wildcard("*.vpk", "a.vpk") && wildcard("a?c*", "abcd") &&
              !wildcard("*.vpk", "a.txt") && !wildcard("a", "ab") && wildcard("", "") && !wildcard("*", "a/b"),
          "wildcards");

    if (argc == 2)
    {
        // rpak_only_maps_tests <game executable>: every instruction pattern must occur exactly 1 time in it.
        const modfiles::Code code{fs::path(argv[1])};
        for (const auto *list : {&engine_files::patterns, &patterns})
        for (const auto &pattern : *list)
        {
            const auto found = code.find(pattern.bytes);
            std::cout << (found ? "PASS " : "FAIL ") << pattern.name << " at image+0x" << std::hex
                      << found.value_or(0) << std::dec << '\n';
            failures += !found;
        }
        return failures != 0;
    }
    if (argc != 3)
    {
        std::cout << "SKIP package test: give <mod folder> <files folder>, or <game executable>\n";
        return failures != 0;
    }
    const fs::path mod = argv[1], files = argv[2];
    std::size_t problems = 0;
    const auto store = readStore({mod}, [&](const std::string &text) {
        std::cout << "  log: " << text << '\n';
        problems += text.starts_with("FAIL");
    });
    check(store.mods == 1 && store.paks > 0 && !store.files.empty(), "requirements and packages were read");
    check(problems == 0, "no problem was logged");
    std::size_t compared = 0;
    for (const auto &entry : fs::recursive_directory_iterator(files))
    {
        if (!entry.is_regular_file())
            continue;
        const auto name = modfiles::gameName(modfiles::text(entry.path().lexically_relative(files)));
        std::ifstream in(entry.path(), std::ios::binary);
        const std::vector<char> want{std::istreambuf_iterator<char>(in), {}};
        const auto found = store.find(name);
        const auto opened = found ? found->pak->open(found->guid) : std::nullopt;
        const bool same = opened && opened->size == want.size() && found->pak->sizeOf(found->guid) == want.size() &&
                          (want.empty() || std::memcmp(opened->data, want.data(), want.size()) == 0);
        check(same, name + " comes back from " + (found ? found->pak->name() : std::string("no package")) + ", " +
                        std::to_string(want.size()) + " bytes");
        compared += same;
        // The same file asked for by its place on disk below a root.
        const auto absolute = candidates("C:\\Game\\platform\\" + name, roots);
        check(std::any_of(absolute.begin(), absolute.end(), [&](const std::string &n) { return store.find(n); }),
              name + " is found from an absolute request");
    }
    check(compared > 0, "at least 1 file was compared");
    // Scope comes from the mod's own preload list: argv[1] names "always.rpak" there and not "level.rpak".
    // Its requirements tie "tied.rpak" to "level.rpak".
    for (const auto &[guid, file] : store.files)
        if (file.pak->name() == "always.rpak" || file.pak->name() == "level.rpak")
            check(file.pak->always() == (file.pak->name() == "always.rpak"),
                  file.pak->name() + (file.pak->always() ? " is served always" : " is served while loaded"));
    for (const auto &[guid, file] : store.files)
        if (file.pak->name() == "level.rpak" || file.pak->name() == "tied.rpak")
            check(!file.pak->always() && file.pak->scope() == "level.rpak",
                  file.pak->name() + " is served while " + file.pak->scope() + " is loaded");
    check(!store.find("maps/not_there.bsp"), "a name without a WRAP asset is not served");
    for (const auto &listed : store.names)
    {
        const auto shown = store.list(listed.folder.empty() ? "*" : listed.folder + "/*");
        check(std::find(shown.begin(), shown.end(), listed.shown) != shown.end(),
              "listing of " + listed.folder + "/* shows " + listed.shown);
    }
    check(store.list("no_such_folder/*").empty(), "listing of a folder no package names is empty");
    std::cout << (failures ? "FAILED " : "ALL PASSED ") << failures << " failures\n";
    return failures != 0;
}
