#include "formats/workflow_bridge.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <set>
#include <sstream>
namespace rsr
{
namespace
{
std::wstring quote(const std::wstring &value)
{
    std::wstring out = L"\"";
    unsigned slashes = 0;
    for (auto c : value)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        if (c == L'\"')
        {
            out.append(slashes * 2 + 1, L'\\');
            out += c;
        }
        else
        {
            out.append(slashes, L'\\');
            out += c;
        }
        slashes = 0;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
}
fs::path write_porting_request(const fs::path &destination, std::span<const Package> packages,
                               std::span<const PortingSelection> selection, const fs::path &reader)
{
    if (selection.empty())
        throw Error("Choose assets before sending to the porting tool");
    const auto executable = fs::absolute(reader);
    if (!fs::is_regular_file(executable))
        throw Error("Asset reader executable is missing");
    std::set<std::size_t> sources;
    std::set<std::pair<std::size_t, std::size_t>> unique;
    for (auto s : selection)
    {
        if (s.package >= packages.size() || s.asset >= packages[s.package].assets.size())
            throw Error("Invalid selected asset index");
        auto &p = packages[s.package];
        if (lower(p.format).find("vpk") == std::string::npos && lower(p.format) != "rpak")
            throw Error("Only RPAK and VPK selections can be sent for porting");
        if (!fs::is_regular_file(p.path))
            throw Error("Selected source package is missing");
        sources.insert(s.package);
        unique.emplace(s.package, s.asset);
    }
    std::ostringstream out;
    out << "{\"schema\":\"resource-port-selection-v1\",\"source_reader\":\"resource-retriever\","
           "\"dependencies\":{\"rsx\":"
        << json_string(path_text(executable)) << "},\"packages\":[";
    bool comma = false;
    for (auto i : sources)
    {
        if (comma)
            out << ',';
        comma = true;
        out << json_string(path_text(fs::absolute(packages[i].path)));
    }
    out << "],\"assets\":[";
    comma = false;
    for (auto [pi, ai] : unique)
    {
        auto &p = packages[pi];
        auto &a = p.assets[ai];
        const bool vpk = lower(p.format).find("vpk") != std::string::npos;
        if (comma)
            out << ',';
        comma = true;
        out << "{\"guid\":" << (vpk ? "null" : json_string("0x" + hex64(a.guid))) << ",\"name\":" << json_string(a.name)
            << ",\"type\":" << json_string(a.type) << ",\"version\":" << a.version
            << ",\"container_type\":" << json_string(vpk ? "VPK" : "RPAK")
            << ",\"container_path\":" << json_string(path_text(fs::absolute(p.path)));
        if (vpk)
            out << ",\"crc32\":" << a.crc;
        out << '}';
    }
    out << "]}\n";
    auto data = out.str();
    if (data.size() > MAXDWORD)
        throw Error("Porting request exceeds the single-write size of WriteFile");
    auto path = fs::absolute(destination);
    auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw Error("Cannot create fresh porting request");
    DWORD wrote = 0;
    bool ok = WriteFile(handle, data.data(), static_cast<DWORD>(data.size()), &wrote, nullptr) && wrote == data.size();
    CloseHandle(handle);
    if (!ok)
    {
        DeleteFileW(path.c_str());
        throw Error("Cannot write complete porting request");
    }
    return path;
}
void launch_porting_tool(const fs::path &executable, const fs::path &request)
{
    auto exe = fs::absolute(executable), manifest = fs::absolute(request);
    if (!fs::is_regular_file(exe) || !fs::is_regular_file(manifest))
        throw Error("Porting executable or selection request is missing");
    auto command = quote(exe.wstring()) + L" --rsx-request " + quote(manifest.wstring());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, exe.parent_path().c_str(),
                        &startup, &process))
        throw Error("Cannot start selected Asset Porting Tool");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}
}
