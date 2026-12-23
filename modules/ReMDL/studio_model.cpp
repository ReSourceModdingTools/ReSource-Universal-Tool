#include "foundation/core.hpp"
#include "formats/file_stat_cache.hpp"
#include "formats/studio_model.hpp"
#include "formats/rpak_other_codecs.hpp"
#include <array>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

// Original native S3 model exporter. Facts: ReSource catalogs051,043,072,073
// (research credit r-ex/rexx and rika), plus the files themselves.
// Selected Alpha OUTPUT DATA is reference only. No upstream application reader
// or prior helper implementation is included, translated, or used at runtime.
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Ref
{
    U guid;
    std::string name;
};
struct Source
{
    fs::path path;
    U start = 0, capacity = 0, fileSize = 0;
    fs::file_time_type timestamp{};
};
struct Geometry
{
    Source source;
    U size = 0, meshes = 0, lods = 0;
    Bytes decoded;
};
struct Model
{
    std::string name;
    Range studio, physics;
    U bones = 0;
    Geometry streamed;
    bool hasStream = false, hasStatic = false;
    Geometry permanent;
    std::vector<std::pair<std::string, Range>> components;
    std::vector<Ref> rigs, sequences;
    NativeModelProfile profile;
};
struct Directory
{
    U size = 0;
    fs::file_time_type timestamp{};
    std::map<U, U> records;
};
std::map<fs::path, Directory> indexes;
std::mutex indexMutex;
void page_extent(const Package &p, U offset, U length)
{
    for (const auto &page : p.segments)
        if (offset >= page.file_offset && offset - page.file_offset <= page.size &&
            length <= page.size - (offset - page.file_offset))
        {
            p.view().require(offset, length);
            return;
        }
    throw Error("Model data exceeds its source page");
}
Range page_pointer(const Package &p, U at, U length)
{
    auto v = p.view();
    const U index = v.u32(at), offset = v.u32(at + 4);
    if (index >= p.segments.size())
        throw Error("Model PagePtr index is invalid");
    const auto &page = p.segments[static_cast<std::size_t>(index)];
    if (offset > page.size || length > page.size - offset)
        throw Error("Model PagePtr extent exceeds its page");
    v.require(page.file_offset + offset, length);
    return {page.file_offset + offset, length};
}
bool null_pointer(View v, U at)
{
    return v.u64(at) == 0 || v.u32(at) == UINT32_MAX;
}
std::string source_name(const Package &p, U at)
{
    auto r = page_pointer(p, at, 1);
    const auto &page = p.segments[p.view().u32(at)];
    // The name may run to the end of its owning page, never beyond it.
    return p.view().cstring(r.offset, static_cast<std::size_t>(page.file_offset + page.size - r.offset));
}
std::string safe_name(std::string_view input, std::string_view extension)
{
    auto result = path_text(checked_relative(input));
    if (result.size() < extension.size() || lower(result.substr(result.size() - extension.size())) != extension)
        throw Error("Native model dependency has an unexpected route extension");
    for (unsigned char c : result)
        if (c <= 32 || c == '\'' || c == '"' || c == '[' || c == ']' || c == '{' || c == '}' || c == ',' || c == ':')
            throw Error("Native model route requires an unsupported RSON quoting profile");
    return result;
}
void current_source(const Source &source)
{
    if (!source.path.empty() && cached_file_stat(source.path) != CachedFileStat{source.fileSize, source.timestamp})
        throw Error("Model streaming companion changed during inspection/export");
}
Bytes source_bytes(const Package &p, const Source &source, U at, U length)
{
    if (at > source.capacity || length > source.capacity - at)
        throw Error("Model geometry read exceeds its authenticated source allocation");
    if (source.path.empty())
    {
        const auto bytes = p.view().slice(source.start + at, length).bytes;
        return Bytes(bytes.begin(), bytes.end());
    }
    current_source(source);
    auto bytes = read_companion_range(source.path, source.start + at, length);
    current_source(source);
    return bytes;
}
Source stream_source(const Package &p, const Asset &a, U allocation)
{
    const U slot = a.streaming_offset & 4095;
    if (a.streaming_offset == UINT64_MAX || slot >= p.streaming_paths.size())
        throw Error("Model stream handle does not reference a declared STARPAK");
    Source out;
    out.path = cached_streaming_companion(p.path, p.streaming_paths[slot]);
    {
        CachedFileStat stat;
        try
        {
            stat = cached_file_stat(out.path);
        }
        catch (const std::exception &)
        {
            throw Error("Required model STARPAK companion is absent: " + path_text(out.path));
        }
        out.fileSize = stat.size;
        out.timestamp = stat.time;
    }
    out.start = a.streaming_offset & ~U(4095);
    out.capacity = allocation;
    std::lock_guard lock(indexMutex);
    auto &index = indexes[out.path];
    if (index.records.empty() || index.size != out.fileSize || index.timestamp != out.timestamp)
    {
        if (out.fileSize < 16)
            throw Error("Model STARPAK footer is truncated");
        auto header = read_companion_range(out.path, 0, 8);
        if (View{header}.u32(0) != 0x6b505253 || View{header}.u32(4) != 1)
            throw Error("Unsupported model STARPAK signature/version");
        auto last = read_companion_range(out.path, out.fileSize - 8, 8);
        const U count = View{last}.u64(0);
        if (count > (out.fileSize - 16) / 16)
            throw Error("Invalid model STARPAK directory count");
        const U table = out.fileSize - 8 - count * 16;
        auto bytes = read_companion_range(out.path, table, count * 16);
        View v{bytes};
        Directory next;
        next.size = out.fileSize;
        next.timestamp = out.timestamp;
        U previousEnd = 4096;
        for (U i = 0; i < count; ++i)
        {
            const U offset = v.u64(i * 16), size = v.u64(i * 16 + 8);
            if (offset < previousEnd || (offset & 4095) || !size || (size & 4095) || offset > table ||
                size > table - offset)
                throw Error("Model STARPAK directory has invalid/overlapping chunk extents");
            next.records.emplace(offset, size);
            previousEnd = offset + size;
        }
        current_source(out);
        index = std::move(next);
    }
    const auto found = index.records.find(out.start);
    if (found == index.records.end() || found->second != allocation)
        throw Error("Model STARPAK allocation differs from the declared model allocation");
    return out;
}
Geometry geometry(const Package &p, Source source, bool streamed)
{
    auto bytes = source_bytes(p, source, 0, 224);
    View h{bytes};
    if (h.u32(0) != 0x47567430 || h.u32(4) != 1)
        throw Error("Only uncompressed VG revision1 is supported");
    Geometry result;
    result.source = std::move(source);
    result.size = h.u32(12);
    if (result.size < 224 || result.size > 0x7fffffffU || result.size > result.source.capacity)
        throw Error("VG declared logical length exceeds its authenticated allocation");
    if (streamed && result.source.capacity - result.size >= 4096)
        throw Error("Model stream contains unsupported data beyond the VG logical extent");
    constexpr std::array<U, 9> strides = {1, 72, 2, 1, 1, 48, 8, 16, 35};
    std::array<Range, 9> ranges{};
    for (std::size_t i = 0; i < strides.size(); ++i)
    {
        const U offset = h.u64(16 + i * 16), count = h.u64(24 + i * 16);
        if (!count)
            continue;
        if (count > result.size / strides[i])
            throw Error("VG buffer count overflows its logical file");
        const U length = count * strides[i];
        if (offset < 224 || offset > result.size || length > result.size - offset)
            throw Error(std::string(streamed ? "Streamed VG buffer " : "Resident VG buffer ") + std::to_string(i) +
                        " exceeds the declared file");
        ranges[i] = {offset, length};
    }
    result.meshes = h.u64(40);
    result.lods = h.u64(120);
    auto check = [streamed](U offset, U count, U stride, U extent, std::string_view field) {
        if (!count)
            return;
        if (offset > extent || count > extent / stride || count * stride > extent - offset)
            throw Error(std::string(streamed ? "Streamed VG mesh " : "Resident VG mesh ") + std::string(field) +
                        " range exceeds its buffer");
    };
    auto meshBytes = source_bytes(p, result.source, ranges[1].offset, ranges[1].size);
    View meshes{meshBytes};
    for (U i = 0; i < result.meshes; ++i)
    {
        const U m = i * 72;
        if (!meshes.u64(m))
            continue;
        const U stride = meshes.u32(m + 12), vertices = meshes.u32(m + 16);
        if (vertices && !stride)
            throw Error("VG mesh has vertices with zero vertex stride");
        check(meshes.u32(m + 8), vertices, stride ? stride : 1, ranges[3].size, "vertices");
        check(U(meshes.u32(m + 32)) * 2, meshes.u32(m + 36), 2, ranges[2].size, "indices");
        check(meshes.u32(m + 24), meshes.u32(m + 28), 1, ranges[4].size, "extra weights");
        if (meshes.u32(m + 44))
        {
            const U legacyBase = h.u64(128);
            if (legacyBase < 224 || legacyBase > result.size)
                throw Error("VG mesh legacy weight base is invalid");
            const U weightBytes = U(meshes.u32(m + 44)) * 16, encoded = meshes.u32(m + 40);
            auto fits = [&](U relative) {
                const U offset = legacyBase + relative;
                return offset <= result.size && weightBytes <= result.size - offset;
            };
            if (!fits(encoded * 16) && !fits(encoded))
                throw Error("VG mesh legacy weights exceed both observed native offset profiles");
        }
        check(U(meshes.u32(m + 48)) * 35, meshes.u32(m + 52), 35, ranges[8].size, "strips");
    }
    auto lodBytes = source_bytes(p, result.source, ranges[6].offset, ranges[6].size);
    View lods{lodBytes};
    for (U i = 0; i < result.lods; ++i)
    {
        const U first = lods.u16(i * 8), count = lods.u16(i * 8 + 2);
        if (first > result.meshes || count > result.meshes - first)
            throw Error("VG LOD mesh range is invalid");
    }
    return result;
}
U studio_bones(View v)
{
    if (v.u32(0) != 0x54534449 || v.u32(4) != 54 || v.u32(80) != v.size())
        throw Error("Unsupported/invalid model Studio IDST54 layout");
    const U count = v.u32(160), offset = v.u32(164);
    if (count > 65535 || offset < 548)
        throw Error("Invalid model bone table");
    v.require(offset, count * 184);
    std::vector<U> parents;
    parents.reserve(static_cast<std::size_t>(count));
    for (U i = 0; i < count; ++i)
    {
        const U at = offset + i * 184, value = v.u32(at);
        const auto delta =
            value <= 0x7fffffffU ? static_cast<std::int64_t>(value) : static_cast<std::int64_t>(value) - 0x100000000LL;
        const auto name = static_cast<std::int64_t>(at) + delta;
        if (name < 0 || static_cast<U>(name) >= v.size() ||
            v.cstring(static_cast<U>(name), v.size() - static_cast<std::size_t>(name)).empty())
            throw Error("Model bone name is invalid");
        const U parent = v.u32(at + 4);
        if (parent != UINT32_MAX && parent >= count)
            throw Error("Model bone parent index is invalid");
        parents.push_back(parent);
    }
    // Linear cycle check: each chain walk stops at a bone already proven acyclic (state 2);
    // meeting a bone of the current walk (state 1) is a cycle.
    std::vector<std::uint8_t> state(static_cast<std::size_t>(count), 0);
    for (U i = 0; i < count; ++i)
    {
        U at = i;
        while (at != UINT32_MAX && state[static_cast<std::size_t>(at)] != 2)
        {
            if (state[static_cast<std::size_t>(at)] == 1)
                throw Error("Model bone hierarchy contains a cycle");
            state[static_cast<std::size_t>(at)] = 1;
            at = parents[static_cast<std::size_t>(at)];
        }
        for (at = i; at != UINT32_MAX && state[static_cast<std::size_t>(at)] == 1;
             at = parents[static_cast<std::size_t>(at)])
            state[static_cast<std::size_t>(at)] = 2;
    }
    return count;
}
std::vector<Ref> references(const Package &p, U pointerAt, U count, std::string_view type, std::string_view extension,
                            std::span<const Package> loaded = {})
{
    std::vector<Ref> result;
    if (!count)
        return result;
    if (count > 0x7fffffffU)
        throw Error("Negative model reference count");
    const auto list = page_pointer(p, pointerAt, count * 8);
    std::unordered_map<U, const Asset *> lookup;
    for (const auto &a : p.assets)
        if (a.type == type)
            if (!lookup.emplace(a.guid, &a).second)
                throw Error("Ambiguous model reference identity");
    // Named candidates of this type across the loaded packages, built once on the first unresolved GUID
    // (in load order, so conflict detection sees the same candidates as a full scan).
    std::unordered_map<U, std::vector<const Asset *>> named;
    bool namedBuilt = false;
    for (U i = 0; i < count; ++i)
    {
        const U guid = p.view().u64(list.offset + i * 8);
        const auto found = lookup.find(guid);
        if (found == lookup.end() || found->second->name.empty())
        {
            if (!namedBuilt)
            {
                for (const auto &source : loaded)
                    for (const auto &candidate : source.assets)
                        if (candidate.type == type && !candidate.name.empty())
                            named[candidate.guid].push_back(&candidate);
                namedBuilt = true;
            }
            std::string resolved;
            if (const auto candidates = named.find(guid); candidates != named.end())
                for (const Asset *candidate : candidates->second)
                {
                    auto name = safe_name(candidate->name, extension);
                    if (!resolved.empty() && resolved != name)
                        throw Error("Conflicting loaded model reference names");
                    resolved = std::move(name);
                }
            result.push_back({guid, std::move(resolved)});
            continue;
        }
        result.push_back({guid, safe_name(found->second->name, extension)});
    }
    return result;
}
U fixed_offset(unsigned encoded)
{
    return U(encoded & 0xfffe) << (4 * (encoded & 1));
}
Geometry grouped_geometry(const Package &p, Source source, View studio, const NativeModelProfile &profile)
{
    const U field = profile.group_offset_field;
    const U groups = profile.compact ? studio.u16(profile.group_count_field) : studio.u32(profile.group_count_field);
    if (!groups || groups > 256)
        throw Error("Native model group count outside bounded profile");
    const U table = field + (profile.compact ? fixed_offset(studio.u16(field)) : studio.u32(field));
    studio.require(table, groups * 16);
    Geometry out;
    out.source = std::move(source);
    for (U i = 0; i < groups; ++i)
    {
        const U at = table + i * 16, offset = studio.u32(at), stored = studio.u32(at + 4),
                decoded = profile.compact ? studio.u32(at + 8) : stored;
        if (!stored || !decoded || stored > 512 * 1024 * 1024 || decoded > 512 * 1024 * 1024 - out.decoded.size())
            throw Error("Native model group lengths invalid/exceed512MiB");
        auto bytes = source_bytes(p, out.source, offset, stored);
        if (profile.compact)
        {
            const auto kind = studio.u8(at + 12);
            if (kind > 3)
                throw Error("Unknown native model group compression tag");
            bytes = decode_profile_stream(bytes, size_t(decoded), ProfileStreamCodec(kind));
        }
        // Old groups already include the full native VG2/3 group header.
        if (bytes.size() != decoded)
            throw Error("Native model group decoder returned wrong extent");
        out.decoded.insert(out.decoded.end(), bytes.begin(), bytes.end());
    }
    out.size = out.decoded.size();
    return out;
}
Model inspect(const Package &p, const Asset &a, std::span<const Package> loaded = {})
{
    if (p.format != "rpak" || a.type != "mdl_" || a.version < 8 || a.version > 21)
        throw Error("Native model requires declared MDL8–21 profile");
    if (a.optional_streaming_offset != UINT64_MAX)
        throw Error("Optional model streaming route remains unsupported");
    const bool compact = a.version >= 16, old = a.version == 8;
    unsigned header = compact ? 96 : old ? 80 : a.version <= 11 ? 120 : a.version == 12 ? unsigned(a.header.size) : 128;
    if (a.header.size != header || (a.version == 12 && header != 104 && header != 120))
        throw Error("Native model asset header size differs from version profile");
    page_extent(p, a.header.offset, header);
    const auto v = p.view();
    const U h = a.header.offset;
    const U name_field = compact || old ? 8 : 16, physics_field = old ? 24 : 32, component_field = old ? 32 : 40,
            static_field = compact ? 24 : 48;
    Model result;
    result.name = safe_name(source_name(p, h + name_field), ".rmdl");
    U length = 0, physics_size = 0;
    if (compact)
    {
        if (!a.data.offset)
            throw Error("Compact model requires declared CPU model/physics sizes");
        page_extent(p, a.data.offset, 16);
        length = v.u32(a.data.offset + 12);
        physics_size = v.u32(a.data.offset + 8);
        if (length < 224 || length > 128 * 1024 * 1024 || physics_size > 512 * 1024 * 1024)
            throw Error("Compact model CPU lengths exceed native profile");
    }
    else
    {
        if (a.data.offset)
            throw Error("Classic model has unsupported extra CPU descriptor");
        const auto first = page_pointer(p, h, 84);
        length = v.u32(first.offset + 80);
        if (length < 256 || length > 128 * 1024 * 1024)
            throw Error("Model Studio length invalid");
    }
    result.studio = page_pointer(p, h, length);
    const auto studio = v.slice(result.studio.offset, length);
    result.profile = native_model_profile(a, studio.bytes);
    if (compact)
    {
        result.bones = studio.u16(116);
        const auto headers = fixed_offset(studio.u16(118)), data = fixed_offset(studio.u16(120));
        if (result.bones > 4096)
            throw Error("Compact model bone count exceeds profile");
        studio.require(headers, result.bones * 12);
        studio.require(data, result.bones * (a.version < 19 ? 128 : 16));
    }
    else
    {
        if (studio.u32(0) != 0x54534449 || studio.u32(4) != 54 || studio.u32(80) != studio.size())
            throw Error("Native classic model IDST54 header invalid");
        result.bones = studio.u32(160);
        const auto bones = studio.u32(164);
        if (result.bones > 4096 || bones < result.profile.studio_header)
            throw Error("Model bone table invalid");
        studio.require(bones, result.bones * result.profile.bone_stride);
        if (result.profile.bone_stride == 184)
            (void)studio_bones(studio);
        physics_size = studio.u32(result.profile.physics_size_field);
    }
    const U phy_ptr = compact ? a.data.offset : h + physics_field;
    if (!physics_size && !compact && !null_pointer(v, phy_ptr))
    {
        // Some classic models omit the redundant Studio size. In PHY v1 the final
        // property block is NUL terminated. Never search beyond the owning page.
        const auto at = page_pointer(p, phy_ptr, 20).offset;
        const auto &page = p.segments[v.u32(phy_ptr)];
        const U available = page.size - v.u32(phy_ptr + 4), properties = v.u32(at + 16);
        if (v.u32(at) == 20 && v.u32(at + 4) == 1 && properties >= 20 && properties < available &&
            v.u32(at + 8) <= (properties - 20) / 4)
        {
            const auto text = v.cstring(at + properties, size_t(available - properties));
            physics_size = properties + text.size() + 1;
        }
    }
    if (physics_size)
    {
        if (physics_size > 512 * 1024 * 1024 || null_pointer(v, phy_ptr))
            throw Error("Native model physics lacks a complete declared source extent");
        result.physics = page_pointer(p, phy_ptr, physics_size);
        if (!compact)
        {
            const auto phy = v.slice(result.physics.offset, result.physics.size);
            if (phy.u32(0) == 16 && phy.u32(4) == 0)
            {
                // Legacy VPHY payloads remain byte-preserved. Validate each declared surface;
                // this is not a claim about a transformed collision overlay or game behavior.
                const U solids = phy.u32(8);
                if (!solids || solids > 65536)
                    throw Error("Invalid legacy PHY solid count");
                U at = 16;
                for (U solid = 0; solid < solids; ++solid)
                {
                    phy.require(at, 32);
                    const U size = phy.u32(at);
                    const auto id = phy.u32(at + 4);
                    if (size < 76 || (id != 0x59485056 && id != 0x53505649) || phy.u16(at + 8) != 256 ||
                        phy.u16(at + 10) != 0)
                        throw Error("Unsupported legacy PHY surface header");
                    phy.require(at, size + 4);
                    at += size + 4;
                }
                if (at < physics_size)
                    (void)phy.cstring(at, size_t(physics_size - at));
            }
            else
            {
                if (physics_size < 20 || phy.u32(0) != 20 || phy.u32(4) != 1 || phy.u32(8) > physics_size / 4)
                    throw Error("Unsupported classic model PHY header");
                const U properties = phy.u32(16);
                if (properties)
                {
                    if (properties < 20 || properties >= physics_size)
                        throw Error("PHY properties offset exceeds declared file");
                    (void)phy.cstring(properties, size_t(physics_size - properties));
                }
            }
        }
    }
    else if (!null_pointer(v, phy_ptr))
        throw Error("Model physics pointer lacks declared native byte length");
    const U allocation = old ? 0 : v.u32(h + (compact ? 44 : 72));
    if (allocation)
    {
        auto stream = stream_source(p, a, allocation);
        result.streamed = result.profile.vg_revision == 1
                              ? geometry(p, std::move(stream), true)
                              : grouped_geometry(p, std::move(stream), studio, result.profile);
        result.hasStream = true;
    }
    else if (a.streaming_offset != UINT64_MAX)
        throw Error("Model stream handle has no declared allocation");
    if (!old && !null_pointer(v, h + static_field))
    {
        if (result.profile.vg_revision == 1)
        {
            auto start = page_pointer(p, h + static_field, 224);
            const U declared = v.u32(start.offset + 12);
            const auto complete = page_pointer(p, h + static_field, declared);
            Source resident;
            resident.start = complete.offset;
            resident.capacity = complete.size;
            result.permanent = geometry(p, std::move(resident), false);
        }
        else
        {
            if (!allocation)
                throw Error("Resident group geometry lacks declared streamingDataSize");
            auto resident = page_pointer(p, h + static_field, allocation);
            Source source;
            source.start = resident.offset;
            source.capacity = resident.size;
            result.permanent = grouped_geometry(p, std::move(source), studio, result.profile);
        }
        result.hasStatic = true;
    }
    if (old)
    {
        const U component_size = v.u32(h + 52);
        if (component_size)
        {
            const auto components = page_pointer(p, h + component_field, component_size);
            for (auto tuple : std::array<std::array<unsigned, 2>, 4>{{{448, 464}, {452, 468}, {456, 472}, {540, 544}}})
            {
                const U offset = studio.u32(tuple[0]), size = studio.u32(tuple[1]);
                if (!size)
                    continue;
                if (offset > component_size || size > component_size - offset)
                    throw Error("Native component file exceeds declared allocation");
                const std::string extension = tuple[0] == 448   ? ".dx11.vtx"
                                              : tuple[0] == 452 ? ".vvd"
                                              : tuple[0] == 456 ? ".vvc"
                                                                : ".vvw";
                result.components.push_back({extension, {components.offset + offset, size}});
            }
        }
    }
    const U rigs = old ? 40 : compact ? 32 : 56, rig_count = old ? 48 : compact ? 40 : 64;
    const U seqs = old ? 64 : compact ? 80 : header == 104 ? 88 : header == 128 ? 112 : 104;
    const U seq_count = old ? 60 : compact ? 74 : header == 104 ? 84 : header == 128 ? 108 : 100;
    result.rigs = references(p, h + rigs, v.u32(h + rig_count), "arig", ".rrig", loaded);
    result.sequences =
        references(p, h + seqs, compact ? v.u16(h + seq_count) : v.u32(h + seq_count), "aseq", ".rseq", loaded);
    return result;
}
// Consumes already-decoded group bytes (no copy); raw VG geometry is read from its source.
Bytes geometry_bytes(const Package &p, Geometry &geometry)
{
    return geometry.decoded.empty() ? source_bytes(p, geometry.source, 0, geometry.size)
                                    : std::move(geometry.decoded);
}
void rson_list(std::ostringstream &out, std::string_view key, const std::vector<Ref> &refs)
{
    out << key << ":\n[\n";
    for (const auto &ref : refs)
    {
        if (ref.name.empty())
            continue;
        auto name = ref.name;
        std::replace(name.begin(), name.end(), '/', '\\');
        out << "\t" << name << "\n";
    }
    out << "]\n";
}
void json_refs(std::ostringstream &out, const std::vector<Ref> &refs)
{
    out << "[";
    bool comma = false;
    for (const auto &ref : refs)
    {
        if (comma)
            out << ",";
        comma = true;
        out << "{\"guid\":" << json_string("0x" + hex64(ref.guid)) << ",\"name\":" << json_string(ref.name) << "}";
    }
    out << "]";
}
}
std::span<const std::uint8_t> native_model_studio_bytes(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "mdl_" || a.version < 8 || a.version > 21 || a.index >= p.assets.size() ||
        p.assets[a.index].guid != a.guid)
        throw Error("Native model Studio requires an owned declared MDL8–21 asset");
    const bool compact = a.version >= 16;
    const auto expected = compact           ? 96u
                          : a.version == 8  ? 80u
                          : a.version <= 11 ? 120u
                          : a.version == 12 ? unsigned(a.header.size)
                                            : 128u;
    if (a.header.size != expected || (a.version == 12 && expected != 104 && expected != 120))
        throw Error("Native model Studio asset header profile mismatch");
    page_extent(p, a.header.offset, expected);
    const auto v = p.view();
    U length = 0;
    if (compact)
    {
        if (!a.data.offset)
            throw Error("Compact model Studio CPU size is absent");
        page_extent(p, a.data.offset, 16);
        length = v.u32(a.data.offset + 12);
    }
    else
    {
        const auto minimum = page_pointer(p, a.header.offset, 84);
        length = v.u32(minimum.offset + 80);
    }
    if (length < (compact ? 224u : 256u) || length > 128 * 1024 * 1024)
        throw Error("Native model Studio declared size outside bounded profile");
    const auto span = page_pointer(p, a.header.offset, length);
    const auto bytes = v.slice(span.offset, span.size).bytes;
    if (!compact && (View{bytes}.u32(0) != 0x54534449 || View{bytes}.u32(4) != 54))
        throw Error("Classic native model Studio signature differs");
    return bytes;
}
NativeModelProfile native_model_profile(const Asset &a, std::span<const std::uint8_t> bytes)
{
    View studio{bytes};
    NativeModelProfile p;
    if (a.version >= 8 && a.version <= 12 && a.header.size != 104)
    {
        if (a.header.size != (a.version == 8 ? 80 : 120))
            throw Error("Classic model header version/size mismatch");
        return p;
    }
    if (a.version == 12 && a.header.size == 104)
    {
        studio.require(0, 412);
        const auto marker = studio.u32(408);
        if (studio.u32(404) == 520)
        {
            p.studio_header = 520;
            p.physics_size_field = 468;
        }
        else if (marker == 524 || marker == 532 || marker == 536)
        {
            p.studio_header = marker;
            p.physics_size_field = 472;
        }
        else
            throw Error("Native MDL12 minor header marker is ambiguous");
        p.bone_stride = 180;
        p.model_stride = 112;
        p.mesh_stride = 76;
        p.vg_revision = 2;
        p.group_offset_field = 372;
        p.group_count_field = 376;
        return p;
    }
    if (a.version >= 13 && a.version <= 15 && a.header.size == 128)
    {
        p.studio_header = a.version == 13 ? 532 : 544;
        p.bone_stride = 180;
        p.physics_size_field = a.version == 13 ? 472 : 480;
        p.vg_revision = a.version == 13 ? 2 : 3;
        p.group_offset_field = a.version == 13 ? 372 : 380;
        p.group_count_field = p.group_offset_field + 4;
        p.model_stride = a.version == 13 ? 112 : 124;
        p.mesh_stride = 76;
        p.bodypart_stride = a.version == 15 ? 24 : 16;
        if (a.version == 13)
        {
            const U parts = studio.u32(236), table = studio.u32(240);
            if (parts > 65536)
                throw Error("Native model bodypart count exceeds profile");
            studio.require(table, parts * 16);
            U total = 0, first = 0;
            for (U i = 0; i < parts; ++i)
            {
                const U at = table + i * 16, n = studio.u32(at + 4);
                if (n > 65536 || total > 65536 - n)
                    throw Error("Native model bodymodel count exceeds profile");
                if (n && !first)
                {
                    first = at + studio.u32(at + 12);
                    studio.require(first, 84);
                }
                total += n;
            }
            if (total > 1)
            {
                const U offset = studio.u32(first + 80), stride = offset / total;
                p.model_stride = offset % total == 0 && (stride == 112 || stride == 116) ? unsigned(stride) : 0;
            }
        }
        return p;
    }
    if (a.version >= 16 && a.version <= 21 && a.header.size == 96)
    {
        p.compact = true;
        p.studio_header = a.version == 16 ? 224 : a.version >= 20 ? 244 : 228;
        if (a.version == 19)
        {
            studio.require(0, 218);
            if (fixed_offset(studio.u16(216)) == 244)
                p.studio_header = 244;
            else if (fixed_offset(studio.u16(200)) != 228)
                throw Error("Compact MDL19 minor profile requires a declared Studio header marker");
        }
        p.bone_stride = a.version >= 19 ? 16 : 128;
        p.vg_revision = 4;
        p.group_offset_field = p.studio_header == 244 ? 196 : 180;
        p.group_count_field = p.group_offset_field + 2;
        p.bone_map_16 = p.studio_header == 244;
        return p;
    }
    throw Error("Native model version/header profile unsupported");
}
std::string studio_model_blocker(const Package &p, const Asset &a)
{
    try
    {
        (void)inspect(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ExportResult export_studio_model(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Model does not belong to this package");
    auto model = inspect(p, a, loaded);
    const auto stem = model.name.substr(0, model.name.size() - 5);
    ExportResult result;
    auto studio = p.view().slice(model.studio.offset, model.studio.size).bytes;
    result.files.push_back({model.name, Bytes(studio.begin(), studio.end())});
    if (model.hasStream)
        result.files.push_back({stem + ".vg", geometry_bytes(p, model.streamed)});
    if (model.hasStatic)
        result.files.push_back({stem + ".vg_static", geometry_bytes(p, model.permanent)});
    if (model.physics.size)
    {
        const auto bytes = p.view().slice(model.physics.offset, model.physics.size).bytes;
        result.files.push_back({stem + ".phy", Bytes(bytes.begin(), bytes.end())});
    }
    for (const auto &component : model.components)
    {
        const auto bytes = p.view().slice(component.second.offset, component.second.size).bytes;
        result.files.push_back({stem + component.first, Bytes(bytes.begin(), bytes.end())});
    }
    std::ostringstream rson;
    rson_list(rson, "rigs", model.rigs);
    rson_list(rson, "seqs", model.sequences);
    const auto relationships = rson.str();
    result.files.push_back({stem + ".rson", Bytes(relationships.begin(), relationships.end())});
    std::ostringstream manifest;
    manifest << "{\"schema\":\"resource-studio-model-references-v1\",\"guid\":" << json_string("0x" + hex64(a.guid))
             << ",\"name\":" << json_string(model.name) << ",\"version\":" << a.version
             << ",\"studio_version\":" << (model.profile.compact ? a.version : 54)
             << ",\"studio_bytes\":" << model.studio.size << ",\"bone_count\":" << model.bones
             << ",\"physics_bytes\":" << model.physics.size
             << ",\"vg_version\":1,\"vg_layout_revision\":" << model.profile.vg_revision
             << ",\"vg_bytes\":" << model.streamed.size
             << ",\"vg_static_bytes\":" << (model.hasStatic ? model.permanent.size : 0)
             << ",\"dependency_assets_exported\":false,\"rigs\":";
    json_refs(manifest, model.rigs);
    manifest << ",\"sequences\":";
    json_refs(manifest, model.sequences);
    manifest << ",\"declared_dependencies\":[";
    bool comma = false;
    std::unordered_map<U, const Asset *> lookup;
    if (!a.dependencies.empty())
    {
        std::unordered_set<U> wanted(a.dependencies.begin(), a.dependencies.end());
        lookup.reserve(wanted.size());
        for (const auto &item : p.assets)
            if (wanted.contains(item.guid))
                lookup.emplace(item.guid, &item);
    } /* only the declared dependencies (first match wins, as before): no per-model map of every package asset */
    for (U guid : a.dependencies)
    {
        if (comma)
            manifest << ",";
        comma = true;
        manifest << "{\"guid\":" << json_string("0x" + hex64(guid));
        const auto found = lookup.find(guid);
        if (found != lookup.end())
            manifest << ",\"type\":" << json_string(found->second->type)
                     << ",\"name\":" << json_string(found->second->name);
        manifest << ",\"resolved\":" << (found != lookup.end() ? "true" : "false") << "}";
    }
    manifest << "]}\n";
    const auto meta = manifest.str();
    result.files.push_back({stem + ".references.json", Bytes(meta.begin(), meta.end())});
    if (!a.dependencies.empty() || !model.rigs.empty() || !model.sequences.empty())
        result.warnings.push_back("Native model/geometry and references exported; material, rig and animation "
                                  "dependencies require their own exports.");
    if (std::any_of(model.rigs.begin(), model.rigs.end(), [](const Ref &r) { return r.name.empty(); }) ||
        std::any_of(model.sequences.begin(), model.sequences.end(), [](const Ref &r) { return r.name.empty(); }))
        result.warnings.push_back("Unresolved rig/sequence GUIDs are retained in references JSON; unnamed paths are "
                                  "omitted from RSON. Load the dependency packages to resolve them.");
    return result;
}
ExportResult export_studio_model(const Package &p, const Asset &a)
{
    return export_studio_model(std::span<const Package>(&p, 1), p, a);
}

}
