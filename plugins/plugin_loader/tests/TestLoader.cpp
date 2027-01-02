#include "../PluginLoaderCore.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace fs = std::filesystem;

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Check(argc == 2, "Expected test DLL path");
        const auto suite = fs::absolute(argv[1]).parent_path() / std::to_wstring(GetCurrentProcessId());
        Check(fs::create_directory(suite), "Expected a fresh test directory");
        const auto trace = suite / "trace.txt";
        Check(SetEnvironmentVariableW(L"RESOURCE_PLUGIN_LOADER_TEST_LOG", trace.c_str()) != 0, "Cannot set test log");
        for (const auto* name : {L"Alpha.dll", L"Beta.dll", L"Reject.dll", L"Skip.dll", L"Inside.dll", L"Twice.dll"})
            fs::copy_file(argv[1], suite / name);
        fs::create_directory(suite / "sdk");
        fs::copy_file(argv[1], suite / "sdk" / "Twice.dll");
        std::ofstream(suite / "Broken.dll") << "Invalid DLL data";
        PluginLoader empty;
        empty.Load(suite, "test-sdk.dll");
        Check(!fs::exists(trace) && !empty.Warnings().empty(), "Missing config must not load anything");
        Check(empty.Unload(), "Empty unload");

        std::ofstream(suite / "plugins.txt", std::ios::binary)
            << "\xef\xbb\xbf# Selected plugins\r\n  Beta.dll \r\nReject.dll\nALPHA.DLL\nInside.dll\nTwice.dll\n"
            << "beta.dll\n# Skip.dll\nBroken.dll\nAbsent.dll\n../Skip.dll\n";
        PluginLoader loader;
        loader.Load(suite, "test-sdk.dll", suite / "sdk");
        const auto status = [&](const fs::path& name)
        {
            const auto& detected = loader.Detected();
            const auto item = std::find_if(detected.begin(), detected.end(),
                [&](const auto& plugin) { return plugin.filename == name; });
            Check(item != detected.end(), "Expected a status for each fixture");
            return item->status;
        };
        using Status = PluginLoader::Status;
        Check(status(L"Beta.dll") == Status::Loaded && status(L"Alpha.dll") == Status::Loaded, "Two enabled plugins");
        Check(status(L"Reject.dll") == Status::Rejected && status(L"Skip.dll") == Status::Disabled, "Rejected and disabled");
        Check(status(L"Broken.dll") == Status::LoadFailed && status(L"Absent.dll") == Status::Missing, "Broken and missing");
        Check(status(L"Inside.dll") == Status::InPack, "A plugin that a loaded pack has inside is not loaded again");
        Check(status(L"Twice.dll") == Status::BySdk, "A plugin that the SDK has in its own folder is not loaded again");
        Check(loader.Warnings().size() == 2, "Duplicate and directory escape ignored");
        Check(loader.Unload(), "Reverse unload");
        std::ifstream recorded(trace);
        const std::string events{std::istreambuf_iterator<char>(recorded), {}};
        Check(events == "load Beta.dll\nload Reject.dll\nload Alpha.dll\nunload Alpha.dll\nunload Beta.dll\n",
            "Each selected DLL must receive its OnLoad exactly once and unload in reverse");
        Check(!GetModuleHandleW(L"Alpha.dll") && !GetModuleHandleW(L"Beta.dll"), "Modules were released");
        std::cout << "PASS ordered multi-plugin load, status, config validation, and reverse unload.\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
