#include "formats/asset_profiles.hpp"
#include "foundation/core.hpp"
#include "formats/rig_profile.hpp"
#include <bit>
#include <sstream>
#include <unordered_map>

// Original S3 rig implementation. Format sources: ReSource catalogs045/043
// and the Peacekeeper layout (548-byte header/184-byte bones).
// Research credit r-ex/rexx and rika. Selected Alpha exports are reference DATA
// only; no existing application/helper/template implementation was used.
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Reference
{
    U guid;
    std::string name;
};
struct Rig
{
    Range studio;
    std::string name;
    U bones = 0, profile = 54;
    std::vector<Reference> sequences;
};
Range resolve(const Package &p, U at, U length)
{
    auto v = p.view();
    const U page = v.u32(at), offset = v.u32(at + 4);
    if (page >= p.segments.size())
        throw Error("Rig PagePtr index is invalid");
    const auto &block = p.segments[static_cast<std::size_t>(page)];
    if (offset > block.size || length > block.size - offset)
        throw Error("Rig PagePtr range exceeds its page");
    v.require(block.file_offset + offset, length);
    return {block.file_offset + offset, length};
}
void local_range(const Package &p, U at, U length)
{
    for (const auto &s : p.segments)
        if (at >= s.file_offset && at - s.file_offset <= s.size && length <= s.size - (at - s.file_offset))
        {
            p.view().require(at, length);
            return;
        }
    throw Error("Rig subheader exceeds its page");
}
// Parent chains are walked once per bone: 1 marks the current chain, 2 a verified path to a root (negative parent).
void require_acyclic(const std::vector<std::int64_t> &parents, const char *message)
{
    std::vector<std::uint8_t> state(parents.size());
    std::vector<std::size_t> chain;
    for (std::size_t i = 0; i < parents.size(); ++i)
    {
        chain.clear();
        for (auto at = std::int64_t(i); at >= 0 && state[std::size_t(at)] != 2; at = parents[std::size_t(at)])
        {
            if (state[std::size_t(at)] == 1)
                throw Error(message);
            state[std::size_t(at)] = 1;
            chain.push_back(std::size_t(at));
        }
        for (auto at : chain)
            state[at] = 2;
    }
}
std::string page_name(const Package &p, U at)
{
    const auto r = resolve(p, at, 1);
    const auto &page = p.segments[p.view().u32(at)];
    return p.view().cstring(r.offset, static_cast<std::size_t>((page.file_offset + page.size - r.offset)));
}
std::string route(std::string_view name, std::string_view extension)
{
    auto value = path_text(checked_relative(name));
    if (value.size() < extension.size() || lower(value.substr(value.size() - extension.size())) != extension)
        throw Error("Rig/sequence logical route has an unexpected extension");
    return value;
}
void rson_name(std::string_view name)
{
    for (unsigned char c : name)
        if (c <= 32 || c == '"' || c == '\'' || c == '[' || c == ']' || c == '{' || c == '}' || c == ',' || c == ':')
            throw Error("Rig sequence name requires an unsupported RSON quoting profile");
}
Rig decode(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "arig" || a.version < 4 || a.version > 7 || a.header.size != 40)
        throw Error("Native rig export requires ARIG4/5/6/7 header40");
    const U h = a.header.offset;
    local_range(p, h, 40);
    auto v = p.view();
    Rig result;
    result.name = route(page_name(p, h + 8), ".rrig");
    if (a.version > 4)
    {
        const auto native = inspect_native_rig_profile(p, a);
        if (!native.native_export_blocker.empty())
            throw Error(native.native_export_blocker);
        result.studio = native.studio;
        result.bones = native.bones;
        result.profile = native.studio_profile;
    }
    else
    {
        const auto minimum = resolve(p, h, 84);
        const U length = v.u32(minimum.offset + 80);
        if (length < 548 || length > 0x7fffffffU)
            throw Error("Rig Studio declared length is invalid for the admitted layout");
        result.studio = resolve(p, h, length);
        auto studio = v.slice(result.studio.offset, result.studio.size);
        if (studio.u32(0) != 0x54534449 || studio.u32(4) != 54)
            throw Error("Only the IDST54 rig Studio layout is supported");
        result.bones = studio.u32(160);
        const U boneOffset = studio.u32(164);
        if (result.bones > 65535 || boneOffset < 548)
            throw Error("Rig bone count/table base is invalid");
        studio.require(boneOffset, result.bones * 184);
        std::vector<std::int64_t> parents;
        parents.reserve(static_cast<std::size_t>(result.bones));
        for (U i = 0; i < result.bones; ++i)
        {
            const U bone = boneOffset + i * 184, encoded = studio.u32(bone);
            const auto relative = encoded <= 0x7fffffffU ? static_cast<std::int64_t>(encoded)
                                                         : static_cast<std::int64_t>(encoded) - 0x100000000LL;
            const auto named = static_cast<std::int64_t>(bone) + relative;
            if (named < 0 || static_cast<U>(named) >= studio.size())
                throw Error("Rig bone name offset is outside its Studio buffer");
            if (studio.cstring(static_cast<U>(named), (studio.size() - static_cast<std::size_t>(named))).empty())
                throw Error("Rig bone name is empty");
            const U parent = studio.u32(bone + 4);
            if (parent != UINT32_MAX && parent >= result.bones)
                throw Error("Rig bone parent index is invalid");
            parents.push_back(parent == UINT32_MAX ? -1 : std::int64_t(parent));
        }
        require_acyclic(parents, "Rig bone hierarchy contains a cycle");
    }
    const U count = a.version == 4 ? v.u32(h + 20) : v.u16(h + 18);
    if (count > 0x7fffffffU)
        throw Error("Rig animation reference count is negative");
    const auto list = count ? resolve(p, h + 24, count * 8) : Range{};
    std::unordered_map<U, const Asset *> sequences;
    for (const auto &candidate : p.assets)
        if (candidate.type == "aseq")
            if (!sequences.emplace(candidate.guid, &candidate).second)
                throw Error("Rig sequence GUID is ambiguous in this package");
    for (U i = 0; i < count; ++i)
    {
        const U guid = v.u64(list.offset + i * 8);
        const auto found = sequences.find(guid);
        if (found == sequences.end() || found->second->name.empty())
        {
            result.sequences.push_back({guid, {}});
            continue;
        }
        auto name = route(found->second->name, ".rseq");
        rson_name(name);
        result.sequences.push_back({guid, std::move(name)});
    }
    return result;
}
}

NativeRigProfile inspect_native_rig_profile(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "arig" || a.version < 5 || a.version > 7 || a.header.size != 40)
        throw Error("Compact rig profile requires ARIG5/6/7 header40");
    local_range(p, a.header.offset, 40);
    const auto beginning = resolve(p, a.header.offset, 0);
    const auto &page = p.segments[p.view().u32(a.header.offset)];
    const U available = page.file_offset + page.size - beginning.offset;
    auto v = p.view().slice(beginning.offset, available);
    v.require(0, 228);
    unsigned major = 0;
    for (const auto &m : p.assets)
        if (const auto *model = m.type == "mdl_" ? model_version_profile(m.version) : nullptr;
            model && model->layout == ModelRecordLayout::compact)
        {
            if (major && major != m.version)
                throw Error("Compact rig has ambiguous declared native model versions");
            major = m.version;
        }
    if (!major)
        throw Error("Compact ARIG requires declared MDL16–21 profile context");
    if ((a.version == 5 && major != 16) || (a.version == 6 && (major < 17 || major > 18)) ||
        (a.version == 7 && major < 19))
        throw Error("Compact ARIG and declared MDL profile disagree");
    NativeRigProfile out;
    out.studio_profile = major;
    out.bones = v.u16(116);
    auto offset = [](unsigned raw) {
        return U(raw & 0xfffe) << (4 * (raw & 1));
    };
    out.bone_headers = offset(v.u16(118));
    out.bone_data = offset(v.u16(120));
    out.attachment_count = v.u8(131);
    out.attachments = offset(v.u16(132));
    if (!out.bones)
        throw Error("Compact rig bone count invalid");
    v.require(out.bone_headers, U(out.bones) * 12);
    v.require(out.bone_data, U(out.bones) * (major < 19 ? 128 : 16));
    U extent = out.bone_data + U(out.bones) * (major < 19 ? 128 : 16);
    if (major >= 19)
    {
        out.linear_bones = offset(v.u16(202));
        v.require(out.linear_bones, 18);
        if (v.u16(out.linear_bones) != out.bones)
            throw Error("Compact rig linear bone count disagrees");
        extent = (out.linear_bones + 18 + U(out.bones) * 122 + 15) & ~U(15);
        v.require(0, extent);
        for (auto [field, stride] : std::vector<std::pair<unsigned, unsigned>>{
                 {2, 4}, {4, 2}, {6, 12}, {8, 16}, {10, 12}, {12, 48}, {14, 16}, {16, 12}})
        {
            const U at = out.linear_bones + offset(v.u16(out.linear_bones + field));
            v.require(at, U(out.bones) * stride);
            extent = std::max(extent, at + U(out.bones) * stride);
        }
    }
    std::vector<std::int64_t> parents;
    for (unsigned i = 0; i < out.bones; ++i)
    {
        const U header = out.bone_headers + U(i) * 12, data = out.bone_data + U(i) * (major < 19 ? 128 : 16),
                name = header + offset(v.u16(header + 10));
        const auto text = v.cstring(name, size_t(v.size() - std::min<U>(name, v.size())));
        if (text.empty())
            throw Error("Compact rig bone name is empty");
        extent = std::max(extent, name + text.size() + 1);
        const int parent = std::bit_cast<int16_t>(v.u16(data + (major < 19 ? 116 : 0)));
        if (parent < -1 || parent >= int(out.bones))
            throw Error("Compact rig parent is outside bone table");
        parents.push_back(parent);
    }
    require_acyclic(parents, "Compact rig hierarchy cycle");
    if (out.attachment_count)
    {
        v.require(out.attachments, U(out.attachment_count) * 56);
        extent = std::max(extent, out.attachments + U(out.attachment_count) * 56);
        for (unsigned i = 0; i < out.attachment_count; ++i)
        {
            const U at = out.attachments + U(i) * 56, name = at + offset(v.u16(at));
            if (v.u16(at + 2) >= out.bones)
                throw Error("Compact rig attachment parent exceeds bone count");
            const auto text = v.cstring(name, size_t(v.size() - std::min<U>(name, v.size())));
            extent = std::max(extent, name + text.size() + 1);
        }
    }
    // There is no original compact Studio allocation length. Follow every admitted
    // native reference explicitly, retaining its exact bytes without relocation.
    auto span = [&](U at, U bytes) {
        v.require(at, bytes);
        extent = std::max(extent, at + bytes);
    };
    auto string = [&](U base, U field, U maximum = (std::numeric_limits<U>::max)()) {
        const unsigned raw = v.u16(field);
        if (!raw)
            return;
        const U at = base + offset(raw);
        v.require(at, 1);
        const auto text = v.cstring(at, size_t(std::min<U>(maximum, v.size() - at)));
        span(at, text.size() + 1);
    };
    auto array = [&](U base, U field, U count, U stride) {
        if (!count)
            return U(0);
        if ((stride && count > v.size() / stride) || !v.u16(field))
            throw Error("Compact rig nonempty metadata table has invalid count/offset");
        const U at = base + offset(v.u16(field));
        span(at, count * stride);
        return at;
    };
    auto unsupported = [&](bool present, const char *name) {
        if (present)
        {
            if (!out.native_export_blocker.empty())
                out.native_export_blocker += "; ";
            out.native_export_blocker += "Compact native RRIG export requires unimplemented referenced ";
            out.native_export_blocker += name;
        }
    };
    span(0, major == 16 ? 224 : 228);
    string(0, 8);
    string(0, 166);
    string(0, 168, 16 * 1024 * 1024);
    string(0, 200);
    // Bone surface strings and the one fully declared procedural payload.
    for (unsigned i = 0; i < out.bones; ++i)
    {
        const U header = out.bone_headers + U(i) * 12, data = out.bone_data + U(i) * (major < 19 ? 128 : 16);
        string(header, header + 6);
        const U proc = data + (major < 19 ? 125 : 9), field = data + (major < 19 ? 126 : 10);
        const unsigned kind = v.u8(proc);
        if (kind == 5)
        {
            if (!v.u16(field))
                throw Error("Compact jiggle procedure has null native payload");
            span(data + offset(v.u16(field)), 124);
        }
        else
            unsupported(kind != 0 || v.u16(field) != 0, "procedural bone type");
    }
    // Native pose descriptors are compact uint16 string/flags plus three floats.
    const U poses = v.u16(162), poseTable = array(0, 164, poses, 16);
    for (U i = 0; i < poses; ++i)
        string(poseTable + i * 16, poseTable + i * 16);
    // IK chains own an explicitly counted compact link list.
    const U chains = v.u16(140), chainTable = array(0, 142, chains, 12);
    for (U i = 0; i < chains; ++i)
    {
        const U at = chainTable + i * 12;
        string(at, at);
        const U n = v.u16(at + 4), links = array(at, at + 6, n, 16);
        for (U j = 0; j < n; ++j)
            if (v.u16(links + j * 16) >= out.bones)
                throw Error("Compact IK link bone exceeds rig");
    }
    // Hitbox set headers and boxes retain both name and hit-data strings.
    const U sets = v.u8(54), setTable = array(0, 52, sets, 6);
    for (U i = 0; i < sets; ++i)
    {
        const U at = setTable + i * 6;
        string(at, at);
        const U n = v.u16(at + 2), boxes = array(at, at + 4, n, 32);
        for (U j = 0; j < n; ++j)
        {
            const U box = boxes + j * 32;
            if (v.u16(box) >= out.bones)
                throw Error("Compact hitbox references absent bone");
            string(box, box + 28);
            string(box, box + 30);
        }
    }
    // Auxiliary arrays whose element widths and bases are explicit in the profile.
    if (v.u16(174))
        span(offset(v.u16(174)), out.bones); // byte bone-name lookup
    if (v.u16(178))
    {
        if (major == 19)
            unsupported(true, "timestamp-dependent bone-state element width");
        else
            span(176 + offset(v.u16(176)), U(v.u16(178)) * (major >= 20 ? 2 : 1));
    }
    if (v.u16(186))
        span(184 + offset(v.u16(184)), U(v.u16(186)) * 4); // float LOD thresholds
    if (v.u16(196))
    {
        const U at = v.u16(198), n = v.u16(196);
        span(at, n * 100);
        for (U i = 0; i < n; ++i)
        {
            const U item = at + i * 100;
            const auto delta = std::bit_cast<int32_t>(v.u32(item));
            if (delta < 0 && U(-int64_t(delta)) > item)
                throw Error("Compact source-bone name precedes Studio");
            const U name = delta < 0 ? item - U(-int64_t(delta)) : item + U(delta);
            v.require(name, 1);
            const auto text = v.cstring(name, size_t((v.size() - name)));
            span(name, text.size() + 1);
        }
    }
    if (v.u16(210))
    {
        const U at = offset(v.u16(212)), n = v.u16(210);
        span(at, n * 4);
        for (U i = 0; i < n; ++i)
            if (v.u32(at + i * 4) >= out.bones)
                throw Error("Compact bone follower exceeds bone table");
    }
    // v16/17 linear arrays may coexist with the split default bone data.
    if (major < 19 && v.u16(202))
    {
        const U linear = offset(v.u16(202));
        span(linear, 14);
        if (v.u16(linear) != out.bones)
            throw Error("Compact supplemental linear count differs");
        for (auto [field, stride] :
             std::vector<std::pair<unsigned, unsigned>>{{2, 4}, {4, 4}, {6, 12}, {8, 16}, {10, 12}, {12, 48}})
            array(linear, linear + field, out.bones, stride);
    }
    unsupported(v.u16(122) || v.u16(124), "local sequence graph");
    unsupported(v.u16(126) || v.u16(128), "reserved auxiliary metadata");
    unsupported(v.u16(134) || v.u16(136) || v.u16(138), "local node graph");
    unsupported(v.u16(144) || v.u16(146) || v.u16(148) || v.u16(150) || v.u16(152), "material/skin tables");
    unsupported(v.u16(154) || v.u16(156) || v.u16(158) || v.u16(160), "bodypart/UI geometry");
    unsupported(v.u16(170) || v.u16(172) || v.u16(180) || v.u16(182), "virtual model/LOD group geometry");
    unsupported(v.u16(204) || v.u16(206) || v.u16(208), "procedural lookup arrays");
    unsupported(v.u16(214) || v.u16(216) || v.u16(218) || v.u16(220) || v.u16(222),
                "collision/unknown auxiliary regions");
    if (major > 16)
        unsupported(v.u32(224) != 0, "unknown extended header reference");
    out.studio = {beginning.offset, extent};
    return out;
}

std::string model_blocker(const Package &p, const Asset &a)
{
    try
    {
        (void)decode(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ExportResult export_model(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Rig asset does not belong to this package");
    const auto rig = decode(p, a);
    const auto stem = rig.name.substr(0, rig.name.size() - 5);
    auto source = p.view().slice(rig.studio.offset, rig.studio.size).bytes;
    std::ostringstream rson;
    rson << "seqs:\n[\n";
    for (const auto &ref : rig.sequences)
    {
        if (ref.name.empty())
            continue;
        auto name = ref.name;
        std::replace(name.begin(), name.end(), '/', '\\');
        rson << "\t" << name << "\n";
    }
    rson << "]\n";
    std::ostringstream refs;
    refs << "{\"schema\":\"resource-rig-references-v1\",\"guid\":" << json_string("0x" + hex64(a.guid))
         << ",\"name\":" << json_string(rig.name) << ",\"version\":" << a.version
         << ",\"studio_version\":" << rig.profile << ",\"studio_bytes\":" << rig.studio.size
         << ",\"bone_count\":" << rig.bones << ",\"animation_clips_exported\":false,\"sequences\":[";
    bool comma = false;
    for (const auto &ref : rig.sequences)
    {
        if (comma)
            refs << ",";
        comma = true;
        refs << "{\"guid\":" << json_string("0x" + hex64(ref.guid)) << ",\"name\":" << json_string(ref.name) << "}";
    }
    refs << "]}\n";
    const auto text = rson.str(), manifest = refs.str();
    ExportResult result;
    result.files.push_back({rig.name, Bytes(source.begin(), source.end())});
    result.files.push_back({stem + ".rson", Bytes(text.begin(), text.end())});
    result.files.push_back({stem + ".references.json", Bytes(manifest.begin(), manifest.end())});
    if (!rig.sequences.empty())
        result.warnings.push_back("Rig and declared animation GUID references exported; "
                                  "animation clip files require separate native exports.");
    const auto unresolved = std::count_if(rig.sequences.begin(), rig.sequences.end(),
                                          [](const Reference &ref) { return ref.name.empty(); });
    if (unresolved)
        result.warnings.push_back(std::to_string(unresolved) +
                                  " unresolved sequence GUIDs retained in references JSON;"
                                  " unnamed entries cannot be emitted as path strings in RSON.");
    return result;
}
}
