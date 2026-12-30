#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "foundation/publish_rename.hpp"
#include "formats/native_package_revision.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/scratch.hpp"
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#include <rapidjson/document.h>
#include <algorithm>
#include <charconv>
#include <iostream>
#include <set>

namespace rsr::map
{
namespace
{
using J = rapidjson::Value;
using U = std::uint64_t;
void need(bool x, const char *message) // no string is built unless the check fails
{
    if (!x)
        throw Error(message);
}
std::string text(const J &v, const char *k)
{
    if (!v.IsObject() || !v.HasMember(k) || !v[k].IsString())
        throw Error(std::string("Missing revision string: ") + k);
    return {v[k].GetString(), v[k].GetStringLength()};
}
U guid(const std::string &s)
{
    auto v = std::string_view(s);
    if (v.starts_with("0x"))
        v.remove_prefix(2);
    need(v.size() == 16, "Revision GUID needs 16 hex digits");
    U n{};
    auto r = std::from_chars(v.data(), v.data() + v.size(), n, 16);
    need(r.ec == std::errc{} && r.ptr == v.data() + v.size() && n, "Invalid revision GUID");
    return n;
}
// Regular files only, reached without reparse points; size is bounded by read_file's allocation.
Bytes read(const fs::path &p)
{
    for (auto q = fs::absolute(p).lexically_normal(); !q.empty(); q = q.parent_path())
    {
        auto a = GetFileAttributesW(q.c_str());
        need(a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT),
             "Revision input contains missing/reparse path");
        if (q == q.parent_path())
            break;
    }
    need(fs::is_regular_file(p), "Revision input is not a regular file");
    return read_file(p);
}
rapidjson::Document json(std::span<const std::uint8_t> b)
{
    rapidjson::Document d;
    d.Parse(reinterpret_cast<const char *>(b.data()), b.size());
    need(!d.HasParseError() && d.IsObject(), "Invalid revision JSON");
    return d;
}
}
int run_native_package_revision_cli(std::span<const std::string> args)
{
    try
    {
        need(args.size() == 3, "native-package-revise REQUEST.json FRESH_OUTPUT_DIRECTORY");
        auto request_path = path_utf8(args[1]);
        auto request = json(read(request_path));
        need(text(request, "schema") == "resource-native-package-revision-request-v1",
             "Unknown native revision request");
        auto base_path = path_utf8(text(request, "base_isolation_receipt"));
        auto base_bytes = read(base_path);
        need(sha256_hex(base_bytes) == text(request, "base_isolation_sha256"), "Revision base receipt hash differs");
        auto doc = json(base_bytes);
        // Files: the package plus its optional mandatory/optional STARPAK companions.
        need(doc.HasMember("files") && doc["files"].IsArray() && doc["files"].Size() >= 1 && doc["files"].Size() <= 3 &&
                 doc.HasMember("identities") && doc["identities"].IsArray(),
             "Revision base receipt needs 1..3 files and an identity array");
        MapAssetIsolationResult base;
        base.receipt_json.assign(base_bytes.begin(), base_bytes.end());
        std::vector<fs::path> paths;
        for (const auto &row : doc["files"].GetArray())
        {
            auto leaf = text(row, "path");
            auto rel = checked_relative(leaf);
            need(rel.filename() == rel, "Revision base file must be a basename");
            auto file = base_path.parent_path() / rel;
            auto bytes = read(file);
            need(row.HasMember("bytes") && row["bytes"].IsUint64() && row["bytes"].GetUint64() == bytes.size() &&
                     sha256_hex(bytes) == text(row, "sha256"),
                 "Revision base payload identity differs");
            if (base.files.empty())
                paths.push_back(file);
            base.files.push_back({leaf, std::move(bytes)});
        }
        for (const auto &row : doc["identities"].GetArray())
            base.identities.push_back({0, guid(text(row, "source_guid")), guid(text(row, "private_guid")),
                                       text(row, "type"), text(row, "source_name"), text(row, "private_name")});
        need(request.HasMember("providers") && request["providers"].IsArray() && request["providers"].Size() >= 1,
             "Revision requires at least one explicit provider");
        std::vector<std::string> hashes;
        for (const auto &row : request["providers"].GetArray())
        {
            auto path = path_utf8(text(row, "path"));
            auto bytes = read(path);
            auto hash = sha256_hex(bytes);
            need(hash == text(row, "sha256"), "Revision provider hash differs");
            paths.push_back(path);
            hashes.push_back(hash);
        }
        auto packages = load_particle_provider_packages(paths);
        need(packages.size() == paths.size(), "Revision provider snapshot count differs");
        for (std::size_t i = 1; i < packages.size(); ++i)
        {
            need(packages[i].storage && sha256_hex(*packages[i].storage) == hashes[i - 1],
                 "Revision requires the exact pinned normalized provider snapshot");
            need(sha256_hex(read(paths[i])) == hashes[i - 1],
                 "Revision provider changed during loading");
        }
        need(request.HasMember("replacements") && request["replacements"].IsArray(),
             "Revision replacement rows are absent");
        std::vector<NativePackageReplacement> rows;
        for (const auto &row : request["replacements"].GetArray())
        {
            need(row.HasMember("provider_index") && row["provider_index"].IsUint() &&
                     row["provider_index"].GetUint() < hashes.size(),
                 "Revision provider index is invalid");
            rows.push_back({guid(text(row, "existing_guid")), 1 + row["provider_index"].GetUint(),
                            guid(text(row, "provider_guid"))});
        }
        MapAssetIsolationOptions options;
        options.map_name = text(doc, "map");
        options.created = package_time_after(package_time(base.files.at(0).bytes));
        options.read_stream = [&](std::size_t i, const Asset &a, U count, bool optional) {
            need(i < packages.size(), "Revision stream owner is invalid");
            return read_asset_stream(packages[i], a, count, optional);
        };
        options.read_stream_into = [&](std::size_t i, const Asset &a, std::span<std::uint8_t> out, bool optional) {
            need(i < packages.size(), "Revision stream owner is invalid");
            read_asset_stream_into(packages[i], a, out, optional);
        };
        options.game_streams = game_streams_for({});
        MapAssetIsolationResult revised;
        std::string error;
        if (!revise_native_package(packages, base, rows, options, revised, error))
            throw Error(error);
        auto output = fs::absolute(path_utf8(args[2])).lexically_normal();
        need(!fs::exists(output) && fs::is_directory(output.parent_path()),
             "Revision output must be fresh beneath an existing parent");
        auto parent = fs::canonical(output.parent_path());
        for (auto q = parent; !q.empty(); q = q.parent_path())
        {
            auto a = GetFileAttributesW(q.c_str());
            need(a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT),
                 "Revision output parent contains a reparse point");
            if (q == q.parent_path())
                break;
        }
        output = parent / output.filename();
        auto stage = parent / path_utf8(".resource-native-revision-" + std::to_string(GetCurrentProcessId()) + "-" +
                                        std::to_string(GetTickCount64()));
        need(fs::create_directory(stage), "Cannot reserve fresh revision staging directory");
        own_scratch(stage);
        auto write = [&](std::string_view leaf, std::span<const std::uint8_t> bytes) {
            auto route = checked_relative(leaf);
            need(route.filename() == route, "Revision output leaf is unsafe");
            auto file = stage / route;
            HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            need(h != INVALID_HANDLE_VALUE, "Cannot create revision stage file");
            try
            {
                for (std::size_t at = 0; at < bytes.size();)
                {
                    auto count = DWORD(std::min<std::size_t>(bytes.size() - at, 1024 * 1024));
                    DWORD n{};
                    need(WriteFile(h, bytes.data() + at, count, &n, nullptr) && n == count,
                         "Revision staging write failed");
                    at += n;
                }
                need(FlushFileBuffers(h), "Revision staging flush failed");
                CloseHandle(h);
                h = INVALID_HANDLE_VALUE;
            }
            catch (...)
            {
                if (h != INVALID_HANDLE_VALUE)
                    CloseHandle(h);
                throw;
            }
            // The file is read back and compared byte for byte with what was meant to be written. That is the check
            // two SHA256 passes made, without hashing either side.
            const auto disk = read(file);
            need(disk.size() == bytes.size() && std::equal(disk.begin(), disk.end(), bytes.begin()),
                 "Revision disk readback differs");
        };
        for (const auto &file : revised.files)
            write(file.path, file.bytes);
        write("asset-isolation.json",
              {reinterpret_cast<const std::uint8_t *>(revised.receipt_json.data()), revised.receipt_json.size()});
        auto receipt =
            json({reinterpret_cast<const std::uint8_t *>(revised.receipt_json.data()), revised.receipt_json.size()});
        std::error_code moved;
        publish_rename(stage, output, moved);
        need(!moved,
             "Revision publication failed; owned stage retained");
        std::cout
            << "{\"schema\":\"resource-native-package-revision-result-v1\",\"published\":true,"
               "\"engine_ready\":false,\"assets\":"
            << revised.identities.size() << ",\"replacements\":" << rows.size()
            << ",\"output\":" << json_string(path_text(output))
            << ",\"base_isolation_sha256\":" << json_string(text(request, "base_isolation_sha256")) << "}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Native package revision: " << e.what() << '\n';
        return 2;
    }
}
}
