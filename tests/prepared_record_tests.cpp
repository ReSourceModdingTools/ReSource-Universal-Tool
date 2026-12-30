// Finished conversions: when a converted row still counts as finished.
#include "foundation/core.hpp"
#include "foundation/prepared_record.hpp"
#include <windows.h>
#include <fstream>
#include <iostream>
#include <string>
namespace rsr
{
void test_prepared_record()
{
    namespace pr = prepared_record;
    int line = 0;
    auto check = [&](bool value) {
        ++line;
        if (!value)
            throw Error("Prepared record test failed at check " + std::to_string(line));
    };
    const auto dir = fs::temp_directory_path() / ("rsr_prepared_record_" + std::to_string(GetCurrentProcessId()));
    struct Clean
    {
        fs::path dir;
        ~Clean()
        {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } clean{dir};
    fs::create_directories(dir / "out");
    auto write = [](const fs::path &path, std::string_view text) { std::ofstream(path, std::ios::binary) << text; };
    const auto source = dir / L"Gun \u00e9.mdl", side = dir / L"gun \u00e9.dx11.vtx", option = dir / "rig.rrig";
    write(source, "model"), write(side, "strips"), write(option, "rig"), write(dir / "gunner.mdl", "other");
    const auto made = pr::make(source, "a=1", {option});
    check(made.inputs.size() == 3); // the source, its side file, the option's file; not a file of another name
    check(pr::holds(made, "a=1", dir / "out"));
    check(!pr::holds(made, "a=2", dir / "out") && !pr::holds(made, "a=1", dir / "gone") &&
          !pr::holds(made, "a=1", {}) && !pr::holds({}, "", dir / "out"));

    // Through a saved list and back.
    rapidjson::Document doc(rapidjson::kObjectType);
    pr::save(made, doc, doc.GetAllocator(), [](const fs::path &path) { return path_text(path, false); });
    auto back = pr::load(doc, path_utf8);
    check(back.options == made.options && back.inputs == made.inputs && pr::holds(back, "a=1", dir / "out"));
    doc["inputs"][0]["size"].SetString("5");
    check(!pr::holds(pr::load(doc, path_utf8), "a=1", dir / "out"));
    check(!pr::holds(pr::load(rapidjson::Value(rapidjson::kObjectType), path_utf8), "", dir / "out")); // an old list

    write(side, "longer strips");
    check(!pr::holds(made, "a=1", dir / "out"));
    write(side, "strips");
    fs::last_write_time(side, fs::file_time_type(fs::file_time_type::duration(made.inputs[1].time)));
    check(pr::holds(made, "a=1", dir / "out"));
    fs::remove(option);
    check(!pr::holds(made, "a=1", dir / "out"));
}
}
#ifdef RSR_PREPARED_RECORD_TEST_MAIN
int main()
{
    try
    {
        rsr::test_prepared_record();
        std::cout << "Prepared record tests PASS\n";
    }
    catch (const std::exception &e)
    {
        std::cout << "FAIL " << e.what() << "\n";
        return 1;
    }
}
#endif
