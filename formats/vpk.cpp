#include "foundation/load_progress.hpp"
// Independent format implementation. Respawn field facts: ReSource
// tf2-flatline-port.md (2026-11-16), lines 16 and 63. No decoder code reused.
#include "foundation/core.hpp"
#include "foundation/material_path.hpp"
#include "formats/file_stat_cache.hpp"
#include "foundation/load_trace.hpp"
#include "formats/lzham.hpp"
#include "formats/parallel_open.hpp"
#include "formats/tf2_model_preview.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>

namespace rsr
{
// VPK chunk/preload fields allow any 64-bit size; the only real ceiling for an in-memory
// member export is the physical memory available to hold it.
std::uint64_t vpk_maximum_member_bytes()
{
    return available_physical_memory();
}
namespace
{
// Slicing-by-8 CRC32 (IEEE); every exported member is checked with it.
std::uint32_t crc(std::span<const std::uint8_t> b)
{
    static const auto table = [] {
        std::array<std::array<std::uint32_t, 256>, 8> result{};
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            auto v = i;
            for (int bit = 0; bit < 8; ++bit)
                v = (v >> 1) ^ (0xedb88320u & (0u - (v & 1)));
            result[0][i] = v;
        }
        for (std::size_t slice = 1; slice < 8; ++slice)
            for (std::size_t i = 0; i < 256; ++i)
                result[slice][i] = (result[slice - 1][i] >> 8) ^ result[0][result[slice - 1][i] & 255];
        return result;
    }();
    std::uint32_t v = ~0u;
    const std::uint8_t *data = b.data();
    std::size_t left = b.size();
    for (; left >= 8; data += 8, left -= 8)
    {
        std::uint32_t low, high; // little-endian host
        std::memcpy(&low, data, 4);
        std::memcpy(&high, data + 4, 4);
        low ^= v;
        v = table[7][low & 255] ^ table[6][(low >> 8) & 255] ^ table[5][(low >> 16) & 255] ^
            table[4][low >> 24] ^ table[3][high & 255] ^ table[2][(high >> 8) & 255] ^
            table[1][(high >> 16) & 255] ^ table[0][high >> 24];
    }
    for (; left; ++data, --left)
        v = table[0][(v ^ *data) & 255] ^ (v >> 8);
    return ~v;
}
struct Cursor
{
    View v;
    std::uint64_t p = 0;
    std::uint16_t u16()
    {
        auto n = v.u16(p);
        p += 2;
        return n;
    }
    std::uint32_t u32()
    {
        auto n = v.u32(p);
        p += 4;
        return n;
    }
    std::uint64_t u64()
    {
        auto n = v.u64(p);
        p += 8;
        return n;
    }
    std::string str()
    {
        auto s = v.cstring(p);
        p += s.size() + 1;
        return s;
    }
};
std::vector<std::string> vmt_tokens(const Bytes &bytes)
{
    std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    std::vector<std::string> tokens;
    std::size_t at = 0;
    while (at < text.size())
    {
        auto c = text[at];
        if (std::isspace(static_cast<unsigned char>(c)))
        {
            ++at;
            continue;
        }
        if (c == '/' && at + 1 < text.size() && text[at + 1] == '/')
        {
            while (at < text.size() && text[at] != '\n')
                ++at;
            continue;
        }
        if (c == '/' && at + 1 < text.size() && text[at + 1] == '*')
        {
            at += 2;
            auto end = text.find("*/", at);
            if (end == std::string_view::npos)
                throw Error("Unterminated VMT block comment");
            at = end + 2;
            continue;
        }
        if (c == '{' || c == '}')
        {
            tokens.emplace_back(1, c);
            ++at;
            continue;
        }
        std::string value;
        if (c == '"')
        {
            ++at;
            bool closed = false;
            while (at < text.size())
            {
                c = text[at++];
                if (c == '\\' && at < text.size() && text[at] == '"')
                {
                    value += '"';
                    ++at;
                    continue;
                }
                if (c == '"')
                {
                    closed = true;
                    break;
                }
                value += c;
            }
            if (!closed)
                throw Error("Unterminated VMT quoted token");
        }
        else
        {
            while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && text[at] != '{' &&
                   text[at] != '}')
                value += text[at++];
        }
        if (value.find('\0') != std::string::npos)
            throw Error("Binary VMT token");
        tokens.push_back(std::move(value));
    }
    return tokens;
}
void vmt_references(Asset &a, const Bytes &bytes)
{
    auto tokens = vmt_tokens(bytes);
    if (tokens.size() < 3 || tokens[1] != "{" || tokens.back() != "}")
        throw Error("VMT is not a complete shader block");
    int depth = 0;
    std::vector<std::string> references;
    static const std::set<std::string> texture_keys = {"$basetexture",
                                                "$basetexture2",
                                                "$texture2",
                                                "$ramptexture",
                                                "$opacitymap",
                                                "$bumpmap",
                                                "$bumpmap2",
                                                "$normalmap",
                                                "$detail",
                                                "$envmap",
                                                "$envmapmask",
                                                "$selfillummask",
                                                "$phongexponenttexture",
                                                "$lightwarptexture",
                                                "$blendmodulatetexture",
                                                "$dudvmap",
                                                "$flowmap"};
    // Consume actual key/value pairs, never reinterpret a value (including a
    // proxy's "$basetexture" result variable) as the following key.
    for (std::size_t i = 0; i < tokens.size();)
    {
        if (tokens[i] == "{")
        {
            ++depth;
            ++i;
            continue;
        }
        if (tokens[i] == "}")
        {
            if (--depth < 0)
                throw Error("Unbalanced VMT braces");
            ++i;
            continue;
        }
        auto key = lower(tokens[i++]);
        if (i == tokens.size())
            throw Error("VMT key has no value");
        if (tokens[i] == "{")
        {
            ++depth;
            ++i;
            continue;
        }
        if (tokens[i] == "}")
            throw Error("VMT key has closing brace as value");
        auto ref = tokens[i++];
        bool include = key == "include";
        if (!include && !texture_keys.contains(key))
            continue;
        if (ref.empty())
            continue;
        if (ref.front() == '$' || ref.front() == '_' || lower(ref) == "env_cubemap")
            continue;
        ref = material_path(ref, include ? ".vmt" : ".vtf");
        checked_relative(ref);
        if (std::find(references.begin(), references.end(), ref) == references.end())
            references.push_back(std::move(ref));
    }
    if (depth != 0)
        throw Error("Unbalanced VMT braces");
    a.dependency_names = std::move(references);
}
fs::path part_path(const Package &p, std::uint16_t index)
{
    auto name = path_text(p.path.filename());
    constexpr std::string_view suffix = "_dir.vpk";
    if (name.size() < suffix.size() || lower(name.substr(name.size() - suffix.size())) != suffix)
        throw Error("VPK archive parts require a directory filename ending _dir.vpk");
    name.resize(name.size() - suffix.size());
    std::ostringstream number;
    number << '_' << std::setw(3) << std::setfill('0') << index << ".vpk";
    std::vector<std::string> candidates{name + number.str()};
    // Locale prefixes precede client/server in retail Respawn directory names.
    if (p.format == package_format::respawn_vpk)
    {
        auto client = name.find("client_");
        auto server = name.find("server_");
        auto at = client == std::string::npos ? server : client;
        if (at != std::string::npos && at > 0)
            candidates.push_back(name.substr(at) + number.str());
    }
    fs::path result;
    for (const auto &c : candidates)
    {
        auto full = p.path.parent_path() / path_utf8(c);
        if (fs::is_regular_file(full))
        {
            if (!result.empty() && !fs::equivalent(result, full))
                throw Error("Ambiguous VPK archive part: " + c);
            result = full;
        }
    }
    if (result.empty())
        throw Error("Missing VPK archive part: " + candidates.back());
    return result;
}
// Resolves each distinct archive part once per member (part lookup probes the filesystem).
std::map<std::uint16_t, fs::path> member_parts(const Package &p, const Asset &a)
{
    std::map<std::uint16_t, fs::path> parts;
    for (const auto &c : a.chunks)
        if (c.archive != 0x7fff && !parts.contains(c.archive))
            parts.emplace(c.archive, cached_companion_path(p.path.native() + L'\0' + std::to_wstring(c.archive),
                                                           [&] { return part_path(p, c.archive); }));
    return parts;
}
Bytes chunk_bytes(const Package &p, const Chunk &c, const std::map<std::uint16_t, fs::path> &parts)
{
    if (c.stored > vpk_maximum_member_bytes())
        throw Error("VPK chunk exceeds available memory");
    if (c.archive == 0x7fff)
    {
        if (c.offset > std::numeric_limits<std::uint64_t>::max() - p.embedded_offset)
            throw Error("VPK embedded offset overflow");
        auto s = p.view().slice(p.embedded_offset + c.offset, c.stored).bytes;
        return Bytes(s.begin(), s.end());
    }
    const auto &path = parts.at(c.archive);
    const auto size = cached_file_stat(path).size;
    if (c.offset > size || c.stored > size - c.offset)
        throw Error("VPK archive chunk range exceeds " + path_text(path));
    if (c.offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
        throw Error("VPK archive seek exceeds stream limit");
    return read_companion_range(path, c.offset, c.stored);
}
}

std::vector<std::string> vmt_dependencies(const Bytes &vmt)
{
    Asset asset;
    vmt_references(asset, vmt);
    return std::move(asset.dependency_names);
}
Package open_vpk(const fs::path &path)
{
    const auto trace_begin = std::chrono::steady_clock::now();
    const CompanionReadScope archive_reads; // the VMT scan reads many members of few archive parts
    Package p;
    p.path = fs::absolute(path);
    p.storage = make_storage(read_file(path));
    auto v = p.view();
    v.require(0, 12);
    if (v.u32(0) != 0x55aa1234)
        throw Error("Invalid VPK signature");
    const auto version = v.u32(4);
    std::uint64_t header = 0, embedded_size = 0;
    if (version == 1)
    {
        p.format = package_format::valve_vpk;
        p.version = 1;
        header = 12;
    }
    else if (version == 2)
    {
        p.format = package_format::valve_vpk;
        p.version = 2;
        header = 28;
        v.require(0, header);
        embedded_size = v.u32(12);
        std::uint64_t trailing = embedded_size;
        for (auto at : {16, 20, 24})
            trailing += v.u32(at);
        v.require(header + v.u32(8), trailing);
    }
    else if (version == 0x00030002)
    {
        p.format = package_format::respawn_vpk;
        p.version = version;
        header = 16;
        v.require(0, header);
        v.require(header + v.u32(8), v.u32(12));
        p.warnings.push_back("Respawn compressed chunks use the original dictionary20 LZHAM decoder. "
                             "Unsupported stream modes, checksum failures and allocation bounds fail "
                             "explicitly at export.");
    }
    else
        throw Error("Unsupported VPK version: " + hex64(version));
    auto tree_size = v.u32(8);
    v.require(header, tree_size);
    p.embedded_offset = header + tree_size;
    Cursor tree{v.slice(header, tree_size)};
    std::set<std::string> names;
    for (;;)
    {
        auto ext = tree.str();
        if (ext.empty())
            break;
        for (;;)
        {
            auto directory = tree.str();
            if (directory.empty())
                break;
            for (;;)
            {
                auto base = tree.str();
                if (base.empty())
                    break;
                if ((p.assets.size() & 255) == 0)
                    report_load_progress(LoadStage::assets, tree.p, tree_size);
                Asset a;
                a.index = p.assets.size();
                a.type = ext == " " ? "" : ext;
                a.name = (directory == " " ? "" : directory + "/") + base + (ext == " " ? "" : "." + ext);
                checked_relative(a.name);
                if (!names.insert(lower(a.name)).second)
                    throw Error("Duplicate VPK member path: " + a.name);
                const auto record = tree.p;
                a.crc = tree.u32();
                const auto preload = tree.u16();
                auto archive = tree.u16();
                if (p.format == package_format::respawn_vpk)
                {
                    do
                    {
                        tree.u32();
                        tree.u16(); // Load and texture flags, not codec selectors.
                        Chunk c;
                        c.archive = archive;
                        c.offset = tree.u64();
                        c.stored = tree.u64();
                        c.expanded = tree.u64();
                        if (c.stored == 0 && c.expanded != 0)
                            throw Error("Empty stored Respawn chunk has nonempty decoded length");
                        a.chunks.push_back(c);
                        archive = tree.u16();
                    } while (archive != 0xffff);
                }
                else
                {
                    Chunk c;
                    c.archive = archive;
                    c.offset = tree.u32();
                    c.stored = c.expanded = tree.u32();
                    if (tree.u16() != 0xffff)
                        throw Error("Invalid Valve VPK entry terminator");
                    a.chunks.push_back(c);
                }
                a.header = {header + record, tree.p - record};
                tree.v.require(tree.p, preload);
                a.preload = {header + tree.p, preload};
                tree.p += preload;
                a.native_export = true;
                std::uint64_t total = preload;
                for (const auto &c : a.chunks)
                {
                    if (c.expanded > std::numeric_limits<std::uint64_t>::max() - total)
                        throw Error("VPK member decoded length overflow");
                    total += c.expanded;
                    if (c.stored != c.expanded && p.format != package_format::respawn_vpk)
                    {
                        a.native_export = false;
                        a.blocker = "Compressed VPK chunk is outside the Respawn LZHAM dictionary20 route (stored=" +
                                    std::to_string(c.stored) + ", decoded=" + std::to_string(c.expanded) + ").";
                    }
                    if (c.archive == 0x7fff)
                    {
                        auto available =
                            p.version == 2 ? embedded_size : static_cast<std::uint64_t>(v.size()) - p.embedded_offset;
                        if (c.offset > available || c.stored > available - c.offset)
                            throw Error("VPK embedded chunk exceeds data section");
                    }
                }
                p.assets.push_back(std::move(a));
            }
        }
    }
    // Native dedicated empty map VPKs use the historical 2-byte zero tree.
    // Admit only that exact Respawn 2.3 / 18-byte profile; never arbitrary padding.
    const bool native_empty = version == 0x00030002 && tree_size == 2 && p.assets.empty() && v.size() == 18 &&
                              v.u32(12) == 0 && tree.v.u8(0) == 0 && tree.v.u8(1) == 0;
    if (tree.p != tree_size && !native_empty)
        throw Error("VPK tree has unconsumed bytes after final terminator");
    // Only package-present companions are asserted. Runtime material/animation
    // references inside the MDL are not decoded by this archive reader.
    std::map<std::string, std::string> paths;
    for (const auto &a : p.assets)
        paths.emplace(lower(a.name), a.name);
    std::size_t inspected = 0;
    std::vector<Asset *> materials;
    for (auto &a : p.assets)
    {
        if ((inspected++ & 127) == 0)
            report_load_progress(LoadStage::references, inspected, p.assets.size());
        auto name = lower(a.name);
        if (name.ends_with(".mdl"))
        {
            auto stem = name.substr(0, name.size() - 4);
            const auto beside = [&](std::string_view suffix) {
                if (auto it = paths.find(stem + std::string(suffix)); it != paths.end())
                    a.dependency_names.push_back(it->second);
            };
            for (auto suffix : {".vvd", ".vvc", ".phy", ".ani"})
                beside(suffix);
            for (auto suffix : kStripFileSuffixes)
                beside(suffix);
        }
        if (name.ends_with(".vmt") && a.native_export)
            materials.push_back(&a);
    }
    // VMTs are independent: each task writes only its own asset and warning slot. Batches keep progress
    // reporting on this thread (the callback is thread-local).
    std::vector<std::string> failures(materials.size());
    const auto expanded_size = [](const Asset &a) {
        std::uint64_t size = a.preload.size;
        for (const auto &c : a.chunks)
            size += c.expanded;
        return size;
    };
    constexpr std::size_t batch = 256;
    for (std::size_t first = 0; first < materials.size(); first += batch)
    {
        report_load_progress(LoadStage::references, first, materials.size());
        parallel_for_budgeted(
            std::min(batch, materials.size() - first),
            [&](std::size_t i) { return expanded_size(*materials[first + i]); }, parallel_package_budget,
            [&](std::size_t i) {
                auto &a = *materials[first + i];
                try
                {
                    auto result = export_vpk(p, a, false);
                    vmt_references(a, result.files.at(0).bytes);
                }
                catch (const Error &e)
                {
                    failures[first + i] = "VMT reference scan unavailable for " + a.name + ": " + e.what();
                }
            });
    }
    for (auto &failure : failures)
        if (!failure.empty())
            p.warnings.push_back(std::move(failure));
    p.warnings.push_back("VPK dependencies cover present MDL companion files and recognized literal "
                         "texture/include keys in readable VMTs. MDL material/animation references, dynamic VMT "
                         "proxies and unrecognized texture keys are not resolved.");
    rsr::load_trace("vpk: " + path_text(p.path.filename()) + " opened, " + std::to_string(p.assets.size()) +
                    " members, " + std::to_string(materials.size()) + " VMTs scanned in " +
                    std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - trace_begin)
                                       .count()) +
                    " ms");
    return p;
}

ExportResult export_vpk(const Package &p, const Asset &a, bool raw)
{
    checked_relative(a.name);
    if (!raw && !a.native_export)
        throw Error(a.name + ": " + a.blocker);
    const auto max_output = vpk_maximum_member_bytes();
    if (a.preload.size > max_output)
        throw Error("VPK preload exceeds available memory");
    ExportResult out;
    Bytes bytes;
    auto pre = p.view().slice(a.preload.offset, a.preload.size).bytes;
    const auto parts = member_parts(p, a);
    if (raw)
    {
        auto prefix = "raw/" + a.name;
        std::uint64_t total = a.preload.size;
        for (const auto &c : a.chunks)
        {
            if (c.stored > max_output - total)
                throw Error("VPK raw export exceeds available memory");
            total += c.stored;
        }
        out.files.push_back({prefix + ".preload.bin", Bytes(pre.begin(), pre.end())});
        std::string meta = "{\"name\":" + json_string(a.name) + ",\"crc32\":" + std::to_string(a.crc) +
                           ",\"decoded\":false,\"chunks\":[";
        for (std::size_t i = 0; i < a.chunks.size(); ++i)
        {
            auto &c = a.chunks[i];
            if (i)
                meta += ",";
            meta += "{\"archive\":" + std::to_string(c.archive) + ",\"offset\":" + std::to_string(c.offset) +
                    ",\"stored\":" + std::to_string(c.stored) + ",\"expanded\":" + std::to_string(c.expanded) + "}";
            out.files.push_back({prefix + ".chunk" + std::to_string(i) + ".stored.bin", chunk_bytes(p, c, parts)});
        }
        meta += "]}";
        out.files.push_back({prefix + ".json", Bytes(meta.begin(), meta.end())});
        out.warnings.push_back(
            "Raw export contains stored chunk bytes and metadata; no decompression or decoded CRC validation performed.");
    }
    else
    {
        std::uint64_t expected = a.preload.size;
        for (const auto &c : a.chunks)
        {
            if (c.expanded > max_output - expected)
                throw Error("VPK export exceeds available memory");
            expected += c.expanded;
        }
        // Chunks are independent LZHAM streams: read and decode them concurrently, each straight into its
        // fixed slot of the output, so the result is identical to sequential decoding.
        bytes.resize(static_cast<std::size_t>(expected));
        std::copy(pre.begin(), pre.end(), bytes.begin());
        std::vector<std::uint64_t> slot(a.chunks.size());
        for (std::size_t i = 0, at = a.preload.size; i < a.chunks.size(); at += a.chunks[i++].expanded)
            slot[i] = at;
        parallel_for_budgeted(
            a.chunks.size(), [&](std::size_t i) { return a.chunks[i].stored + a.chunks[i].expanded; },
            parallel_package_budget, [&](std::size_t i) {
                const auto &c = a.chunks[i];
                auto b = chunk_bytes(p, c, parts);
                if (c.stored != c.expanded)
                {
                    if (p.format != package_format::respawn_vpk)
                        throw Error("Compressed chunk outside admitted Respawn VPK route");
                    b = decode_lzham(b, c.expanded);
                }
                if (b.size() != c.expanded)
                    throw Error("VPK chunk decoded length mismatch");
                std::copy(b.begin(), b.end(), bytes.begin() + static_cast<std::ptrdiff_t>(slot[i]));
            });
        if (crc(bytes) != a.crc)
            throw Error("VPK member CRC32 mismatch: " + a.name);
        out.files.push_back({a.name, std::move(bytes)});
    }
    return out;
}
}
