// Original source entity inspection using the existing project codec.
#include "modules/ReBuild/map_entity_inspection_cli.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include <string_view>
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <iostream>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace rsr::map
{
namespace
{
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *why)
{
    if (!good)
        throw Error(std::string(why));
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(std::string(why));
}
struct Handle
{
    HANDLE value{INVALID_HANDLE_VALUE};
    ~Handle()
    {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};
Bytes read_source(const std::filesystem::path &path)
{
    Handle h;
    h.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    need(h.value != INVALID_HANDLE_VALUE, "Cannot open entity inspection source");
    BY_HANDLE_FILE_INFORMATION info{};
    need(GetFileInformationByHandle(h.value, &info) &&
             !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)),
         "Entity source is not a regular non-reparse file");
    auto size = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    need(size <= map_project_max_bytes, "Entity project exceeds shared project budget");
    Bytes bytes(std::size_t(size), 0);
    for (std::size_t p = 0; p < bytes.size();)
    {
        DWORD got{}, request = DWORD(std::min<std::size_t>(bytes.size() - p, 1024 * 1024));
        need(ReadFile(h.value, bytes.data() + p, request, &got, nullptr) && got == request,
             "Entity source truncated/changed");
        p += got;
    }
    std::uint8_t extra;
    DWORD got{};
    need(ReadFile(h.value, &extra, 1, &got, nullptr) && got == 0, "Entity source grew during read");
    return bytes;
}
void publish(const std::filesystem::path &path, std::string_view text)
{
    Handle h;
    h.value = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(h.value != INVALID_HANDLE_VALUE, "Entity inspection output exists/cannot be created");
    for (std::size_t p = 0; p < text.size();)
    {
        DWORD wrote{}, request = DWORD(std::min<std::size_t>(text.size() - p, 1024 * 1024));
        need(WriteFile(h.value, text.data() + p, request, &wrote, nullptr) && wrote == request,
             "Entity inspection write failed; partial output retained");
        p += wrote;
    }
    need(FlushFileBuffers(h.value), "Cannot flush entity inspection report");
}
}
bool inspect_map_source_entities(const Document &document, std::string &report, std::string &error)
{
    error.clear();
    try
    {
        std::map<std::string, std::size_t> classes, keys;
        std::size_t rows = 0, static_props = 0, property_bytes = 0;
        std::set<ObjectId> identities;
        std::ostringstream out;
        out << "{\"schema\":\"resource-map-source-entity-inventory-v1\",\"engine_ready\":false,\"converted\":false,"
               "\"entities\":[";
        for (std::size_t ordinal = 0; ordinal < document.entities.size(); ++ordinal)
        {
            const auto &entity = document.entities[ordinal];
            need(entity.id && identities.insert(entity.id).second, "Duplicate/invalid entity identity");
            if (entity.property("_resource_import_partition") == "sprp13")
            {
                ++static_props;
                continue;
            }
            if (rows++)
                out << ',';
            const auto classname = entity.property("classname");
            ++classes[classname];
            out << "{\"entity\":" << entity.id << ",\"document_ordinal\":" << ordinal
                << ",\"brushes\":" << entity.brushes.size() << ",\"properties\":[";
            bool comma = false;
            for (const auto &[key, value] : entity.properties)
            {
                need(key.size() + value.size() <= map_memory_budget(0) - std::min(property_bytes, map_memory_budget(0)),
                     "Entity inspection strings exceed available memory");
                property_bytes += key.size() + value.size();
                ++keys[key];
                if (comma)
                    out << ',';
                comma = true;
                out << '[' << json_string(key) << ',' << json_string(value) << ']';
            }
            out << "]}";
        }
        out << "],\"entity_count\":" << rows << ",\"excluded_sprp_entities\":" << static_props << ",\"classes\":[";
        bool comma = false;
        for (const auto &[name, count] : classes)
        {
            if (comma)
                out << ',';
            comma = true;
            out << "{\"classname\":" << json_string(name) << ",\"entities\":" << count << '}';
        }
        out << "],\"key_counts\":[";
        comma = false;
        for (const auto &[name, count] : keys)
        {
            if (comma)
                out << ',';
            comma = true;
            out << "{\"key\":" << json_string(name) << ",\"occurrences\":" << count << '}';
        }
        out << "],\"scope\":\"Original semantic KV inventory only; source classes, models, scripts and gameplay are "
               "not automatically compatible\"}\n";
        auto next = out.str();
        report = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_entity_inspection_cli(const std::vector<std::string> &args)
{
    need(args.size() == 3, "Usage: map-inspect-entities RECOVERY.rmap FRESH_REPORT.json");
    const auto input = std::filesystem::canonical(path_utf8(args[1]));
    auto output = std::filesystem::absolute(path_utf8(args[2])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Entity report must have a fresh filename");
    const auto parent = std::filesystem::canonical(output.parent_path());
    output = parent / output.filename();
    need(std::filesystem::is_directory(parent) && !std::filesystem::exists(output),
         "Entity report exists or parent is not a directory");
    const auto bytes = read_source(input);
    Document document;
    std::string error;
    const bool parsed =
        parse_project(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), document, error);
    need(parsed, error);
    std::string body;
    const bool inspected = inspect_map_source_entities(document, body, error);
    need(inspected, error);
    publish(output, body);
    std::cout << "{\"schema\":\"resource-map-source-entity-inventory-v1\",\"report\":" << json_string(path_text(output))
              << ",\"project_sha256\":" << json_string(sha256_hex(bytes)) << ",\"engine_ready\":false}\n";
    return 0;
}
}
