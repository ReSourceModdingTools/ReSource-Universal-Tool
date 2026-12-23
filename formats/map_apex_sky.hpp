#pragma once
#include "foundation/core.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "formats/map_bsp_mesh_flags.hpp"
#include "foundation/map_import_budget.hpp"
#include <array>
#include <cstring>
#include <unordered_map>

namespace rsr::map
{
// The meshes of the world model that the game never draws (the tail past the transparent end of lump 0x7B: sky
// and light-blocker tools), kept so that the viewport can show them and a project keeps them.
// Disk rows are retained verbatim. Each compact vertex has its original relative
// index, the entire profile row in the version 47 layout, then the referenced float3 position and normal.
// The original index buffer can be recovered as relative[indices[i]].
// sky_tool: the mesh is unlit (mesh flag 0x400). Streams captured before the tail rule also hold unlit meshes of
// the drawn ranges, which is why decode accepts them; capture no longer takes them (they are world geometry).
struct ApexSkyMesh
{
    std::uint32_t ordinal{};
    std::array<std::uint8_t, 28> mesh{};
    std::array<std::uint8_t, 12> sort{};
    std::array<std::uint8_t, 16> texdata{};
    std::string source_name, material;
    bool in_tail{}, sky_tool{};
    std::vector<std::uint16_t> relative, indices;
    Bytes vertices;
    auto profile() const { return bsp::vertex_profile47(View{mesh}.u32(24)); }
    std::size_t stride() const { return profile().stride + 24; }
    void classify(std::uint32_t boundary)
    {
        material = source_name;
        for (auto &c : material)
        {
            if (c == '\\')
                c = '/';
            else if (c >= 'A' && c <= 'Z')
                c = char(c - 'A' + 'a');
        }
        in_tail = ordinal >= boundary;
        sky_tool = bsp_mesh_flags().is_sky(View{mesh}.u32(24));
    }
};

struct ApexSkyStream
{
    std::uint32_t revision{}, boundary{};
    std::vector<ApexSkyMesh> meshes;
    std::string identity; // SHA256 of versioned stream, including BSP header digest
    std::array<std::uint8_t, 64> header_hash{};
};

namespace apex_sky
{
inline void check(bool valid)
{
    if (!valid)
        throw Error("Invalid Apex sky mesh stream");
}

// Versioned little-endian payload. No C++ struct padding or external paths.
inline Bytes pack(const ApexSkyStream &sky)
{
    Bytes out;
    auto append = [&](const auto &data) {
        auto bytes = std::as_bytes(std::span(data));
        if (bytes.empty())
            return;
        auto p = reinterpret_cast<const std::uint8_t *>(bytes.data());
        out.insert(out.end(), p, p + bytes.size());
    };
    append(std::array<std::uint32_t, 3>{1, sky.revision, sky.boundary});
    append(sky.header_hash);
    for (const auto &m : sky.meshes)
    {
        append(std::array<std::uint32_t, 3>{m.ordinal, std::uint32_t(m.source_name.size()),
                                            std::uint32_t(m.relative.size())});
        append(m.mesh);
        append(m.sort);
        append(m.texdata);
        append(m.source_name);
        append(m.relative);
        append(m.indices);
        append(m.vertices);
    }
    return out;
}

inline std::string encode(const ApexSkyStream &sky)
{
    auto bytes = pack(sky);
    check(bytes.size() <= 0x3fffffff);
    constexpr char digits[] = "0123456789abcdef";
    std::string s = sky.identity;
    s.reserve(64 + bytes.size() * 2);
    for (auto b : bytes)
    {
        s += digits[b >> 4];
        s += digits[b & 15];
    }
    return s;
}

inline std::shared_ptr<const ApexSkyStream> decode(std::string_view s)
{
    check(s.size() >= 64 && !(s.size() % 2));
    auto digest = s.substr(0, 64);
    s.remove_prefix(64);
    auto digit = [](char c) {
        if (c >= '0' && c <= '9')
            return c - '0';
        check(c >= 'a' && c <= 'f');
        return c - 'a' + 10;
    };
    Bytes bytes(s.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = std::uint8_t(digit(s[2 * i]) * 16 + digit(s[2 * i + 1]));
    check(sha256_hex(bytes) == digest);
    std::span<const std::uint8_t> data(bytes);
    auto read = [&](auto &dest) {
        auto size = std::span(dest).size_bytes();
        check(size <= data.size());
        if (size)
            std::memcpy(dest.data(), data.data(), size);
        data = data.subspan(size);
    };
    auto word = [&] {
        auto v = View{data}.u32(0);
        data = data.subspan(4);
        return v;
    };
    auto sky = std::make_shared<ApexSkyStream>();
    sky->identity = digest;
    check(word() == 1);
    sky->revision = word();
    sky->boundary = word();
    read(sky->header_hash);
    const MapImportBudgets limits;
    while (!data.empty())
    {
        auto id = word(), length = word(), count = word();
        check(sky->meshes.size() < limits.meshes && (sky->meshes.empty() || id > sky->meshes.back().ordinal));
        auto &m = sky->meshes.emplace_back();
        m.ordinal = id;
        read(m.mesh);
        read(m.sort);
        read(m.texdata);
        check(length && length <= data.size());
        m.source_name.resize(length);
        read(m.source_name);
        check(m.source_name.find('\0') == std::string::npos);
        m.classify(sky->boundary);
        check(m.in_tail || m.sky_tool);
        auto n = std::size_t(View{m.mesh}.u16(4)) * 3;
        check(count <= 65536 && count <= n && count * m.stride() + 2 * (count + n) <= data.size());
        m.relative.resize(count);
        read(m.relative);
        m.indices.resize(n);
        read(m.indices);
        for (auto index : m.indices)
            check(index < count);
        m.vertices.resize(count * m.stride());
        read(m.vertices);
    }
    check(!sky->meshes.empty());
    return sky;
}

// Called once before editable budgets, winding conversion and degenerate removal.
template <class Lumps>
std::shared_ptr<const ApexSkyStream> capture(Lumps &lumps, std::size_t first, std::size_t count, std::size_t tail,
                                             std::vector<std::string> &warnings)
{
    auto sky = std::make_shared<ApexSkyStream>();
    sky->revision = View{lumps.header}.u32(8);
    sky->boundary = tail <= count ? std::uint32_t(first + tail) : UINT32_MAX;
    View rows{lumps.get(0x50)}, sorts{lumps.get(0x52)}, textures{lumps.get(2)}, names{lumps.get(15)};
    View positions{lumps.get(3)}, normals{lumps.get(30)}, ib{lumps.get(0x4f)};
    std::unordered_map<std::uint16_t, std::uint16_t> compact;
    for (std::size_t i = first; i < first + count; ++i)
    {
        auto row = rows.slice(i * 28, 28);
        auto sort_id = row.u16(22);
        if (sort_id >= sorts.size() / 12 && i < sky->boundary)
            continue;
        try
        {
            auto sort = sorts.slice(sort_id * 12, 12);
            if (sort.u16(0) >= textures.size() / 16 && i < sky->boundary)
                continue;
            auto texture = textures.slice(sort.u16(0) * 16, 16);
            auto offset = texture.u32(0);
            if (offset >= names.size() && i < sky->boundary)
                continue;
            ApexSkyMesh m;
            m.ordinal = std::uint32_t(i);
            m.source_name = names.cstring(offset, names.size());
            m.classify(sky->boundary);
            if (!m.in_tail)
                continue;
            check(!m.source_name.empty());
            std::copy_n(row.bytes.begin(), 28, m.mesh.begin());
            std::copy_n(sort.bytes.begin(), 12, m.sort.begin());
            std::copy_n(texture.bytes.begin(), 16, m.texdata.begin());
            const auto profile = m.profile();
            const auto version = View{lumps.header}.u32(4);
            const auto disk = bsp::vertex_profile(version, row.u32(24));
            View stream{lumps.get(profile.lump)};
            auto indices = ib.slice(std::size_t(row.u32(0)) * 2, row.u16(4) * 6);
            compact.clear();
            for (std::size_t at = 0; at < indices.size(); at += 2)
            {
                auto relative = indices.u16(at);
                auto [it, added] = compact.try_emplace(relative, std::uint16_t(m.relative.size()));
                m.indices.push_back(it->second);
                if (!added)
                    continue;
                m.relative.push_back(relative);
                auto index = std::size_t(sort.u32(8)) + relative;
                // Versions 44 to 46 keep longer records; the stream holds the version 47 layout for all of them.
                std::array<std::uint8_t, 32> record{};
                bsp::vertex_record47(version, row.u32(24), stream.slice(index * disk.stride, disk.stride).bytes.data(),
                                     record.data());
                View vertex{std::span<const std::uint8_t>(record.data(), profile.stride)};
                auto append = [&](View v) {
                    m.vertices.insert(m.vertices.end(), v.bytes.begin(), v.bytes.end());
                };
                append(vertex);
                append(positions.slice(std::size_t(vertex.u32(0)) * 12, 12));
                append(normals.slice(std::size_t(vertex.u32(4)) * 12, 12));
            }
            sky->meshes.push_back(std::move(m));
        }
        catch (const Error &e)
        {
            warnings.push_back("Invalid BSP mesh " + std::to_string(i) + " during sky capture: " + e.what());
        }
    }
    if (sky->meshes.empty())
        return {};
    auto hash = sha256_hex(std::span<const std::uint8_t>(lumps.header).first(2064));
    std::copy_n(hash.begin(), 64, sky->header_hash.begin());
    sky->identity = sha256_hex(pack(*sky));
    return sky;
}
}
}
