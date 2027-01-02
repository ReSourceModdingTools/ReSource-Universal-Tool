// Original pre-producer adapter of our authored Asset Porting Tool dedup rules.
// Keeps all producer aliases/ownership; no GUID/name rewriting or source edits.
#include "formats/export_dedup.hpp"
#include "formats/rpak_chain.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <tuple>
namespace rsr
{
namespace
{
struct Handle
{
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle()
    {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};
struct Digest
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    Digest()
    {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            throw Error("Export dedup SHA256 initialization failed");
        if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0)
        {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            algorithm = nullptr;
            throw Error("Export dedup SHA256 initialization failed");
        }
    }
    ~Digest()
    {
        if (hash)
            BCryptDestroyHash(hash);
        if (algorithm)
            BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    void add(std::span<const std::uint8_t> bytes)
    {
        for (std::size_t at = 0; at < bytes.size();)
        {
            const auto size = static_cast<ULONG>(std::min<std::size_t>(bytes.size() - at, 1024 * 1024));
            if (BCryptHashData(hash, const_cast<PUCHAR>(bytes.data() + at), size, 0) < 0)
                throw Error("Export dedup SHA256 update failed");
            at += size;
        }
    }
    void text(std::string_view text)
    {
        const auto length = std::uint64_t(text.size());
        add(std::span(reinterpret_cast<const std::uint8_t *>(&length), sizeof(length)));
        add(std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
    }
    void integer(std::uint64_t n) { add(std::span(reinterpret_cast<const std::uint8_t *>(&n), sizeof(n))); }
    std::string finish()
    {
        std::array<std::uint8_t, 32> value{};
        if (BCryptFinishHash(hash, value.data(), static_cast<ULONG>(value.size()), 0) < 0)
            throw Error("Export dedup SHA256 finish failed");
        constexpr char hex[] = "0123456789abcdef";
        std::string out;
        for (auto byte : value)
        {
            out += hex[byte >> 4];
            out += hex[byte & 15];
        }
        return out;
    }
};
ExportSourceIdentity identity(const fs::path &input, HANDLE handle = INVALID_HANDLE_VALUE)
{
    ExportSourceIdentity result;
    result.path = fs::absolute(input).lexically_normal();
    if (handle == INVALID_HANDLE_VALUE && !fs::exists(result.path))
        return result;
    Handle opened;
    if (handle == INVALID_HANDLE_VALUE)
    {
        opened.value = CreateFileW(result.path.c_str(), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        handle = opened.value;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (handle == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        throw Error("Cannot verify export input identity: " + path_text(result.path));
    result.exists = true;
    result.bytes = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    result.write_time = (std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
    result.file_index = (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    result.volume = info.dwVolumeSerialNumber;
    return result;
}
bool same_identity(const ExportSourceIdentity &a, const ExportSourceIdentity &b)
{
    return a.exists == b.exists && (!a.exists || (a.bytes == b.bytes && a.write_time == b.write_time &&
                                                  a.volume == b.volume && a.file_index == b.file_index));
}
std::string physical_key(const ExportSourceIdentity &source)
{
    return source.exists && source.file_index ? std::to_string(source.volume) + ":" + std::to_string(source.file_index)
                                              : (source.exists ? "path:" : "missing:") + lower(path_text(source.path));
}
struct Cache
{
    ExportDedupPlan &plan;
    std::map<std::string, ExportSourceIdentity> files;
    std::set<std::string> observed_paths;
    std::map<const ByteStorage *, std::string> images;
    std::map<std::size_t, std::string> packages;
    explicit Cache(ExportDedupPlan &p) : plan(p) {}
    ExportSourceIdentity file(const fs::path &path)
    {
        auto before = identity(path);
        auto key = physical_key(before);
        if (auto old = files.find(key); old != files.end())
        {
            if (!same_identity(before, old->second))
                throw Error("Source changed while deduplication was planned: " + path_text(path));
            auto result = old->second;
            result.path = before.path;
            if (observed_paths.insert(lower(path_text(result.path))).second)
                plan.sources.push_back(result);
            return result;
        }
        if (before.exists)
        {
            Handle input;
            input.value = CreateFileW(before.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (input.value == INVALID_HANDLE_VALUE)
                throw Error("Cannot lock a duplicate export input for hashing: " + path_text(path));
            if (!same_identity(before, identity(path, input.value)))
                throw Error("Export input changed before hashing");
            Digest digest;
            std::vector<std::uint8_t> buffer(1024 * 1024);
            std::uint64_t bytes = 0;
            for (;;)
            {
                DWORD read = 0;
                if (!ReadFile(input.value, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
                    throw Error("Cannot hash export source: " + path_text(path));
                if (!read)
                    break;
                digest.add(std::span(buffer.data(), read));
                bytes += read;
            }
            if (bytes != before.bytes || !same_identity(before, identity(path, input.value)))
                throw Error("Export input changed during hashing");
            before.sha256 = digest.finish();
            ++plan.file_hashes;
            plan.bytes_hashed += bytes;
        }
        files.emplace(key, before);
        if (observed_paths.insert(lower(path_text(before.path))).second)
            plan.sources.push_back(before);
        return before;
    }
    std::string image(const StoragePtr &bytes)
    {
        if (!bytes)
            throw Error("Duplicate export package has no immutable logical image");
        if (auto known = images.find(bytes.get()); known != images.end())
            return known->second;
        auto value = sha256_hex(*bytes);
        images.emplace(bytes.get(), value);
        ++plan.logical_hashes;
        plan.bytes_hashed += bytes->size();
        return value;
    }
    std::string package(std::span<const Package> all, std::size_t index)
    {
        if (auto old = packages.find(index); old != packages.end())
            return old->second;
        const auto &p = all[index];
        const auto source = file(p.path);
        if (!source.exists)
            throw Error("Duplicate export source package is missing: " + path_text(p.path));
        Digest digest;
        digest.text(p.format);
        digest.integer(p.version);
        digest.text(source.sha256);
        digest.text(image(p.storage));
        digest.text(sha256_hex(p.source_header));
        // Named references are producer inputs too; keep exact loaded metadata rather
        // than assuming two paths/GUID strings imply the same dependency resolution.
        for (const auto &a : p.assets)
        {
            digest.integer(a.index);
            digest.integer(a.guid);
            digest.text(a.type);
            digest.integer(a.version);
            digest.text(a.name);
            digest.integer(a.header.offset);
            digest.integer(a.header.size);
            digest.integer(a.data.offset);
            digest.integer(a.data.size);
            digest.integer(a.streaming_offset);
            digest.integer(a.optional_streaming_offset);
            digest.integer(a.native_export);
            digest.text(a.blocker);
            for (auto dep : a.dependencies)
                digest.integer(dep);
            digest.integer(UINT64_MAX);
            for (const auto &dep : a.dependency_names)
                digest.text(dep);
            digest.integer(UINT64_MAX);
        }
        if (p.storage_encoding.find("patch-chain") != std::string::npos)
        {
            auto chain = reconstruct_rpak_chain(p.path);
            if (chain.normalized_sha256 != image(p.storage))
                throw Error("Loaded patch-chain logical image no longer matches its source chain");
            for (const auto &input : chain.inputs)
            {
                auto chain_source = file(input.path);
                if (chain_source.sha256 != input.sha256)
                    throw Error("Patch chain changed during duplicate-input proof");
                digest.text(chain_source.sha256);
                digest.integer(chain_source.bytes);
            }
        }
        auto value = digest.finish();
        packages.emplace(index, value);
        return value;
    }
    std::string streams(const Package &p, const Asset &a)
    {
        Digest digest;
        auto append = [&](std::uint64_t handle, const std::vector<std::string> &names, bool optional) {
            digest.integer(handle);
            digest.integer(optional);
            if (handle == UINT64_MAX)
                return;
            const auto index = handle & 4095;
            if (index >= names.size())
                throw Error("Duplicate export asset has an invalid stream handle");
            auto name = names[static_cast<std::size_t>(index)];
            std::replace(name.begin(), name.end(), '\\', '/');
            digest.text(name);
            const auto source = file(streaming_companion(p.path, name));
            digest.integer(source.exists);
            if (source.exists)
            {
                digest.integer(source.bytes);
                digest.text(source.sha256);
            }
        };
        append(a.streaming_offset, p.streaming_paths, false);
        append(a.optional_streaming_offset, p.optional_streaming_paths, true);
        return digest.finish();
    }
};
}
namespace
{
// 1 asset that several packages hold differently is exported once: from the newest patch of a package before its older
// parts, and otherwise from the package that was selected first.
std::vector<std::size_t> export_order(std::span<const Package> packages, std::span<const ExportDedupInput> inputs)
{
    std::vector<fs::path> paths;
    for (const auto &package : packages)
        paths.push_back(package.path);
    const auto names = package_families(paths);
    std::map<std::wstring, std::size_t> families;
    std::vector<std::tuple<std::size_t, long, std::size_t>> order;
    for (std::size_t i = 0; i < inputs.size(); ++i)
    {
        if (inputs[i].package >= packages.size())
            throw Error("Export dedup input index is out of range");
        unsigned long patch = 0;
        (void)package_family_name(paths[inputs[i].package], &patch);
        const auto family = families.try_emplace(names[inputs[i].package], i).first->second;
        order.emplace_back(family, -long(patch), i);
    }
    std::sort(order.begin(), order.end());
    std::vector<std::size_t> result;
    for (const auto &entry : order)
        result.push_back(std::get<2>(entry));
    return result;
}
}
ExportDedupPlan plan_export_dedup(std::span<const Package> packages, std::span<const ExportDedupInput> inputs)
{
    ExportDedupPlan plan;
    plan.producer_for_input.resize(inputs.size());
    Cache cache(plan);
    std::map<std::uint64_t, std::size_t> identities;
    std::map<std::pair<std::uint64_t, std::string>, std::size_t> canonical;
    for (const auto i : export_order(packages, inputs))
    {
        const auto &request = inputs[i];
        if (request.asset >= packages[request.package].assets.size())
            throw Error("Export dedup input index is out of range");
        const auto &p = packages[request.package];
        const auto &asset = p.assets[request.asset];
        auto unique = [&] {
            plan.producer_for_input[i] = plan.groups.size();
            plan.groups.push_back({i, {i}});
        };
        auto leave = [&](std::size_t kept, std::string reason) {
            plan.producer_for_input[i] = plan.producer_for_input[kept];
            plan.conflicts.push_back({kept, i, std::move(reason)});
        };
        if (p.format != "rpak" || !asset.guid)
        {
            unique();
            continue;
        }
        auto [identity, first] = identities.emplace(asset.guid, i);
        if (!first)
        {
            const auto &old = inputs[identity->second];
            const auto &previous = packages[old.package].assets[old.asset];
            if (previous.type != asset.type || previous.version != asset.version)
            {
                leave(identity->second, "it has type " + asset.type + " version " + std::to_string(asset.version) +
                                            " here, and " + previous.type + " version " +
                                            std::to_string(previous.version) + " there");
                continue;
            }
        }
        const auto key = std::pair(asset.guid, request.options_identity);
        auto [found, inserted] = canonical.emplace(key, i);
        if (inserted)
        {
            unique();
            continue;
        }
        const auto prior = found->second;
        const auto &previous = inputs[prior];
        try
        {
            const auto &oldPackage = packages[previous.package];
            const auto &oldAsset = oldPackage.assets[previous.asset];
            if (previous.package == request.package)
            {
                if (p.storage_encoding.find("patch-chain") != std::string::npos)
                    cache.package(packages, request.package);
                else if (!cache.file(p.path).exists)
                    throw Error("Duplicate export source package is missing");
            }
            else if (cache.package(packages, previous.package) != cache.package(packages, request.package))
                throw Error("Exact native source-container/logical-input equivalence was not established "
                            "for this duplicate GUID");
            if (oldAsset.index != asset.index || (oldAsset.name != asset.name && !oldAsset.part && !asset.part) || // parts share the file
                oldAsset.header.offset != asset.header.offset || oldAsset.header.size != asset.header.size ||
                oldAsset.data.offset != asset.data.offset || oldAsset.data.size != asset.data.size ||
                oldAsset.streaming_offset != asset.streaming_offset ||
                oldAsset.optional_streaming_offset != asset.optional_streaming_offset)
                throw Error("Duplicate GUID has different native descriptor or output identity");
            if (cache.streams(oldPackage, oldAsset) != cache.streams(p, asset))
                throw Error("Duplicate GUID has different mandatory/optional stream input bytes or availability");
            const auto group = plan.producer_for_input[prior];
            plan.producer_for_input[i] = group;
            plan.groups[group].input_indices.push_back(i);
            ++plan.aliases;
        }
        catch (const std::exception &error)
        {
            leave(prior, error.what());
        }
    }
    verify_export_dedup_sources(plan);
    return plan;
}
void verify_export_dedup_sources(const ExportDedupPlan &plan)
{
    for (const auto &source : plan.sources)
        if (!same_identity(source, identity(source.path)))
            throw Error("A deduplicated source/stream changed before export publication: " + path_text(source.path));
}
}
