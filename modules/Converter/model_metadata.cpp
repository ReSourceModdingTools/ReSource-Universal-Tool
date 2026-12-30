#include "formats/asset_profiles.hpp"
#include "formats/studio_model.hpp"
#include "formats/rig_profile.hpp"
#include "formats/model_metadata.hpp"
#include <bit>
#include <cmath>
#include <sstream>
#include <iomanip>
#include <set>
namespace rsr
{
namespace
{
using U = std::uint64_t;
// Independent native metadata profiles, from the declared Studio disk structs.
// No unchanged RSX QC writer/reader bodies are incorporated.
struct Reader
{
    View v;
    int s(U at) const { return std::bit_cast<int32_t>(v.u32(at)); }
    float f(U at) const
    {
        float x = std::bit_cast<float>(v.u32(at));
        if (!std::isfinite(x) || std::abs(x) > 1e10f)
            throw Error("Model metadata float exceeds finite bounds");
        return x;
    }
    PreviewVec3 vec(U at) const { return {f(at), f(at + 4), f(at + 8)}; }
    U rel(U base, int offset, U size = 1) const
    {
        if (offset < 0 && U(-int64_t(offset)) > base)
            throw Error("Model metadata relative pointer precedes buffer");
        U target = offset < 0 ? base - U(-int64_t(offset)) : base + U(offset);
        if (offset >= 0 && target < base)
            throw Error("Model metadata pointer overflow");
        v.require(target, size);
        return target;
    }
    unsigned count(U at) const
    {
        int n = s(at); /* every entry occupies file bytes, so the file size bounds any table */
        if (n < 0 || U(n) > v.size())
            throw Error("Model metadata table count exceeds bounds at " + std::to_string(at) + ": " +
                        std::to_string(n));
        return unsigned(n);
    }
    U table(U base, U field, U count, U stride) const { return count ? rel(base, s(field), count * stride) : 0; }
    std::string text(U base, U field) const
    {
        int offset = s(field);
        if (!offset)
            return {};
        auto at = rel(base, offset);
        return v.cstring(at, size_t(v.size() - at));
    }
};
void valid_bone(unsigned bone, size_t count)
{
    if (bone >= count)
        throw Error("Model metadata references an absent bone");
}
std::span<const uint8_t> studio_bytes(const Package &p, const Asset &a)
{
    if (p.format == "rpak" && a.type == "mdl_")
        return native_model_studio_bytes(p, a);
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid || p.format != "rpak" ||
        !((a.type == "mdl_" && a.version >= 9 && a.version <= 12 && a.header.size == 120) ||
          (a.type == "arig" && a.version == 4 && a.header.size == 40)))
        throw Error("Model metadata requires owned classic Studio MDL9-12/header120 or ARIG4 context");
    auto v = p.view();
    auto pointer = [&](U field, U length) {
        U page = v.u32(field), offset = v.u32(field + 4);
        if (page >= p.segments.size())
            throw Error("Model metadata page index exceeds package");
        const auto &segment = p.segments[page];
        if (offset > segment.size || length > segment.size - offset)
            throw Error("Model metadata extent exceeds page");
        return segment.file_offset + offset;
    };
    auto begin = pointer(a.header.offset, 84);
    U length = v.u32(begin + 80);
    if (length < 548)
        throw Error("S3 metadata Studio length is shorter than the 548-byte header");
    auto bytes = v.slice(pointer(a.header.offset, length), length).bytes;
    if (a.type == "mdl_" && native_model_profile(a, bytes).studio_header != 548)
        throw Error("Model metadata requires the classic 548-byte Studio header");
    return bytes;
}
void vector_json(std::ostream &out, const PreviewVec3 &v)
{
    out << '[' << v[0] << ',' << v[1] << ',' << v[2] << ']';
}
}
static ModelMetadata inspect_studio_metadata(std::span<const uint8_t> bytes, const NativeModelProfile *native)
{
    Reader r{View{bytes}};
    r.v.require(0, 84);
    auto version = r.v.u32(4);
    if (r.v.u32(0) != 0x54534449 || (version != 52 && version != 53 && version != 54))
        throw Error("Model metadata requires IDST52/53 or S3 IDST54");
    const bool tf1 = version == 52, apex = version == 54;
    const unsigned nativeHeader = native ? native->studio_header : 548;
    const bool intermediate = apex && native && nativeHeader != 548;
    if (intermediate && nativeHeader != 520 && nativeHeader != 524 && nativeHeader != 532 && nativeHeader != 536 &&
        nativeHeader != 544)
        throw Error("Unsupported intermediate metadata header profile");
    if (intermediate && native->bone_stride != 180)
        throw Error("Intermediate metadata bone declaration disagrees with Studio profile");
    auto H = [&](U offset) -> U {
        if (intermediate)
        {
            if (offset == 400)
                return nativeHeader == 520 ? 416 : nativeHeader == 544 ? 428 : 420;
            if (offset >= 292 && offset <= 348)
                return offset - (nativeHeader == 544 ? 12 : 20);
        }
        return offset - (tf1 ? 4 : 0) - (offset >= 292 && !apex ? 4 : 0);
    };
    const U length = r.v.u32(H(80));
    if (length != bytes.size())
        throw Error("Model metadata Studio declared length mismatch");
    r.v.require(0, apex ? nativeHeader : tf1 ? 408 : 716);
    ModelMetadata out;
    out.studio_version = version;
    auto extended = tf1 ? 0 : r.s(12);
    if (extended > 0)
        out.name = r.text(0, 12);
    if (out.name.empty())
        out.name = r.v.cstring(tf1 ? 12 : 16, 64);
    out.eye = r.vec(H(84));
    out.illumination = r.vec(H(96));
    out.hull_min = r.vec(H(108));
    out.hull_max = r.vec(H(120));
    out.view_min = r.vec(H(132));
    out.view_max = r.vec(H(144));
    out.flags = r.v.u32(H(156));
    out.mass = r.f(H(336));
    out.contents = r.v.u32(H(340));
    out.surface = r.text(0, H(316));
    if (tf1)
    {
        const int hdr2 = r.s(400);
        out.illumination_attachment = hdr2 ? r.s(r.rel(0, hdr2, 12) + 8) : 0;
    }
    else
        out.illumination_attachment = r.s(H(400));
    if (out.illumination_attachment < 0)
        throw Error("Negative illumination attachment index");
    const unsigned bones = r.count(H(160));
    const U stride = apex  ? (intermediate ? native->bone_stride : 184)
                     : tf1 ? 216
                           : 244,
            bone_at = r.table(0, H(164), bones, stride);
    out.bones.reserve(bones);
    for (unsigned i = 0; i < bones; ++i)
    {
        U at = bone_at + U(i) * stride;
        NativeBoneMetadata bone;
        bone.name = r.text(at, at);
        const U flags = apex ? 148 : tf1 ? 160 : 184;
        bone.flags = r.v.u32(at + flags);
        bone.procedure = r.s(at + flags + 4);
        bone.physics_bone = r.s(at + flags + 12);
        bone.surface = r.text(at, at + flags + 16);
        bone.contents = r.v.u32(at + flags + 20);
        int procedure = r.s(at + flags + 8);
        if (bone.procedure == 5 && procedure)
        {
            const U pos = r.rel(at, procedure, apex ? 124 : 120);
            NativeJiggle jiggle;
            jiggle.apex = apex;
            jiggle.flags = apex ? r.v.u8(pos) : r.v.u32(pos);
            if (jiggle.flags & ~127u)
                throw Error("Model jiggle procedure has unsupported native flags");
            jiggle.values[0] = r.f(pos + 4);
            jiggle.values[1] = r.f(pos + 8);
            jiggle.values[2] = apex ? r.f(pos + 12) : 0;
            for (unsigned n = 3; n < 30; ++n)
                jiggle.values[n] = r.f(pos + (apex ? 4 : 0) + n * 4);
            bone.jiggle = jiggle;
        }
        else if (bone.procedure)
            out.warnings.push_back("Native procedural bone " + bone.name + " type " + std::to_string(bone.procedure) +
                                   " has no supported QC directive; retained in metadata");
        out.bones.push_back(std::move(bone));
    }
    const unsigned sets = r.count(H(176));
    const auto sets_at = r.table(0, H(180), sets, 12);
    for (unsigned i = 0; i < sets; ++i)
    {
        U at = sets_at + U(i) * 12;
        NativeHitboxSet set;
        set.name = r.text(at, at);
        const unsigned n = r.count(at + 4);
        const auto hitboxes = r.table(at, at + 8, n, apex ? 44 : 68);
        for (unsigned j = 0; j < n; ++j)
        {
            U b = hitboxes + U(j) * (apex ? 44 : 68);
            NativeHitbox box;
            box.bone = r.v.u32(b);
            valid_bone(box.bone, bones);
            box.group = r.s(b + 4);
            box.minimum = r.vec(b + 8);
            box.maximum = r.vec(b + 20);
            for (unsigned axis = 0; axis < 3; ++axis)
                if (box.minimum[axis] > box.maximum[axis])
                    throw Error("Model hitbox minimum exceeds maximum");
            box.name = r.text(b, b + 32);
            int crit = r.s(b + 36);
            if (crit < 0 || crit > 1)
                throw Error("Native hitbox forceCritPoint is not boolean");
            box.force_crit = crit != 0;
            box.hitdata_group = r.text(b, b + 40);
            set.boxes.push_back(std::move(box));
        }
        out.hitbox_sets.push_back(std::move(set));
    }
    const unsigned chains = r.count(H(292));
    auto chain_at = r.table(0, H(296), chains, apex ? 20 : 32);
    for (unsigned i = 0; i < chains; ++i)
    {
        U at = chain_at + U(i) * (apex ? 20 : 32);
        NativeIkChain chain;
        chain.name = r.text(at, at);
        chain.type = r.s(at + 4);
        unsigned links = r.count(at + 8);
        if (links != 3)
            throw Error("Native IK chain is outside the three-link solver profile");
        auto link_at = r.table(at, at + 12, links, apex ? 16 : 28);
        chain.angle_cosine = r.f(at + 16);
        if (chain.angle_cosine < -1 || chain.angle_cosine > 1)
            throw Error("IK chain cosine exceeds unit range");
        for (unsigned j = 0; j < links; ++j)
        {
            U p = link_at + U(j) * (apex ? 16 : 28);
            NativeIkLink link;
            link.bone = r.v.u32(p);
            valid_bone(link.bone, bones);
            link.knee = r.vec(p + 4);
            chain.links.push_back(link);
        }
        out.ik_chains.push_back(std::move(chain));
    }
    const unsigned locks = r.count(H(328));
    auto locks_at = r.table(0, H(332), locks, apex ? 16 : 32);
    for (unsigned i = 0; i < locks; ++i)
    {
        U at = locks_at + U(i) * (apex ? 16 : 32);
        NativeIkLock lock;
        lock.chain = r.v.u32(at);
        if (lock.chain >= chains)
            throw Error("IK autoplay lock references absent chain");
        lock.position = r.f(at + 4);
        lock.rotation = r.f(at + 8);
        lock.flags = r.s(at + 12);
        out.ik_locks.push_back(lock);
    }
    const unsigned poses = r.count(H(308));
    auto pose_at = r.table(0, H(312), poses, 20);
    for (unsigned i = 0; i < poses; ++i)
    {
        U at = pose_at + U(i) * 20;
        out.pose_parameters.push_back({r.text(at, at), r.s(at + 4), r.f(at + 8), r.f(at + 12), r.f(at + 16)});
    }
    const int include_marker = r.s(H(344));
    const bool external_includes = apex && !intermediate && include_marker == -1;
    if (external_includes)
        out.warnings.push_back(
            "Packed native model uses external rig/sequence ownership; no inline include array was inferred");
    unsigned include_count = external_includes ? 0 : r.count(H(344));
    auto include_at = external_includes ? 0 : r.table(0, H(348), include_count, 8);
    for (unsigned i = 0; i < include_count; ++i)
        out.includes.push_back(r.text(include_at + U(i) * 8, include_at + U(i) * 8 + 4));
    unsigned kv = r.count(H(324));
    if (kv)
    {
        auto at = r.rel(0, r.s(H(320)), kv);
        auto source = r.v.slice(at, kv).bytes;
        out.keyvalues.assign(reinterpret_cast<const char *>(source.data()), source.size());
        while (!out.keyvalues.empty() && out.keyvalues.back() == 0)
            out.keyvalues.pop_back();
        if (out.keyvalues.find('\0') != std::string::npos)
            throw Error("Model keyvalues contain embedded binary NUL");
    }
    if (version == 53)
    {
        const U size = r.count(456);
        if (size)
        {
            auto at = r.rel(0, r.s(440), size);
            auto source = r.v.slice(at, size).bytes;
            out.physics.assign(source.begin(), source.end());
        }
    }
    return out;
}

ModelMetadata inspect_model_metadata(std::span<const uint8_t> bytes)
{
    return inspect_studio_metadata(bytes, nullptr);
}
ModelMetadata inspect_model_metadata(std::span<const uint8_t> bytes, const NativeModelProfile &profile)
{
    if (profile.compact)
        throw Error("Compact metadata must use the compact native reader");
    return inspect_studio_metadata(bytes, &profile);
}
ModelMetadata inspect_compact_model_metadata(std::span<const uint8_t> bytes, unsigned profile)
{
    if (profile < 16 || profile > 21)
        throw Error("Compact metadata requires declared native Studio16–21 profile");
    Reader r{View{bytes}};
    r.v.require(0, profile == 16 ? 224 : 228);
    auto offset = [](unsigned raw) {
        return U(raw & 0xfffe) << (4 * (raw & 1));
    };
    auto text = [&](U base, U field) {
        const unsigned raw = r.v.u16(field);
        if (!raw)
            return std::string{};
        const U at = base + offset(raw);
        r.v.require(at, 1);
        return r.v.cstring(at, size_t(r.v.size() - at));
    };
    auto table = [&](U base, U field, U count, U stride) {
        if (stride && count > r.v.size() / stride)
            throw Error("Compact metadata count exceeds the file");
        const U at = base + offset(r.v.u16(field));
        if (count && !r.v.u16(field))
            throw Error("Compact metadata array has null offset");
        r.v.require(at, count * stride);
        return at;
    };
    ModelMetadata out;
    out.studio_version = profile;
    out.flags = r.v.u32(0);
    out.name = text(0, 8);
    if (out.name.empty())
        out.name = r.v.cstring(10, 33);
    out.mass = r.f(44);
    out.contents = r.v.u32(48);
    out.illumination_attachment = r.v.u8(55);
    out.illumination = r.vec(56);
    out.hull_min = r.vec(68);
    out.hull_max = r.vec(80);
    out.view_min = r.vec(92);
    out.view_max = r.vec(104);
    out.surface = text(0, 166);
    out.keyvalues = text(0, 168);
    const unsigned bones = r.v.u16(116);
    if (!bones)
        throw Error("Compact metadata has no bones");
    const U headers = table(0, 118, bones, 12), data = table(0, 120, bones, profile < 19 ? 128 : 16);
    for (unsigned i = 0; i < bones; ++i)
    {
        const U h = headers + U(i) * 12, d = data + U(i) * (profile < 19 ? 128 : 16);
        NativeBoneMetadata bone;
        bone.name = text(h, h + 10);
        bone.contents = r.v.u32(h);
        bone.physics_bone = r.v.u16(h + 8);
        bone.surface = text(h, h + 6);
        bone.flags = r.v.u32(d + (profile < 19 ? 120 : 4));
        bone.procedure = r.v.u8(d + (profile < 19 ? 125 : 9));
        const U procField = d + (profile < 19 ? 126 : 10);
        if (bone.procedure == 5)
        {
            const U at = d + offset(r.v.u16(procField));
            r.v.require(at, 124);
            NativeJiggle jiggle;
            jiggle.apex = true;
            jiggle.flags = r.v.u8(at);
            if (jiggle.flags & ~127u)
                throw Error("Compact jiggle flags outside native profile");
            for (unsigned j = 0; j < 30; ++j)
                jiggle.values[j] = r.f(at + 4 + U(j) * 4);
            bone.jiggle = jiggle;
        }
        else if (bone.procedure)
            out.warnings.push_back("Native procedural bone " + bone.name + " type " + std::to_string(bone.procedure) +
                                   " lacks decoded QC metadata");
        out.bones.push_back(std::move(bone));
    }
    const U sets = r.v.u8(54), setTable = table(0, 52, sets, 6);
    for (U i = 0; i < sets; ++i)
    {
        const U at = setTable + i * 6;
        NativeHitboxSet set;
        set.name = text(at, at);
        const U n = r.v.u16(at + 2), boxes = table(at, at + 4, n, 32);
        for (U j = 0; j < n; ++j)
        {
            const U box = boxes + j * 32;
            NativeHitbox value;
            value.bone = r.v.u16(box);
            valid_bone(value.bone, bones);
            value.group = r.v.u16(box + 2);
            value.minimum = r.vec(box + 4);
            value.maximum = r.vec(box + 16);
            value.name = text(box, box + 28);
            value.hitdata_group = text(box, box + 30);
            for (unsigned c = 0; c < 3; ++c)
                if (value.minimum[c] > value.maximum[c])
                    throw Error("Compact hitbox min exceeds max");
            set.boxes.push_back(std::move(value));
        }
        out.hitbox_sets.push_back(std::move(set));
    }
    const U chains = r.v.u16(140), chainTable = table(0, 142, chains, 12);
    for (U i = 0; i < chains; ++i)
    {
        const U at = chainTable + i * 12;
        NativeIkChain chain;
        chain.name = text(at, at);
        chain.type = r.v.u16(at + 2);
        chain.angle_cosine = r.f(at + 8);
        if (chain.angle_cosine < -1 || chain.angle_cosine > 1)
            throw Error("Compact IK cosine outside unit range");
        // table() bounds the link count by the file; no separate cap.
        const U count = r.v.u16(at + 4), links = table(at, at + 6, count, 16);
        for (U j = 0; j < count; ++j)
        {
            const U p = links + j * 16;
            NativeIkLink link;
            link.bone = r.v.u16(p);
            valid_bone(link.bone, bones);
            link.knee = r.vec(p + 4);
            chain.links.push_back(link);
        }
        out.ik_chains.push_back(std::move(chain));
    }
    const U poses = r.v.u16(162), poseTable = table(0, 164, poses, 16);
    for (U i = 0; i < poses; ++i)
    {
        const U at = poseTable + i * 16;
        out.pose_parameters.push_back({text(at, at), int(r.v.u16(at + 2)), r.f(at + 4), r.f(at + 8), r.f(at + 12)});
    }
    return out;
}
ModelMetadata model_metadata(const Package &p, const Asset &a)
{
    if (const auto *model = a.type == "mdl_" ? model_version_profile(a.version) : nullptr;
        p.format == "rpak" && model && model->layout == ModelRecordLayout::compact)
    {
        if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
            throw Error("Compact model metadata ownership mismatch");
        return inspect_compact_model_metadata(native_model_studio_bytes(p, a), a.version);
    }
    if (p.format == "rpak" && a.type == "arig" && a.version >= 5 && a.version <= 7)
    {
        if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
            throw Error("Compact metadata rig ownership mismatch");
        const auto profile = inspect_native_rig_profile(p, a);
        auto out = inspect_compact_model_metadata(p.view().slice(profile.studio.offset, profile.studio.size).bytes,
                                                  profile.studio_profile);
        if (!profile.native_export_blocker.empty())
            out.warnings.push_back(profile.native_export_blocker);
        return out;
    }
    ModelMetadata out;
    if (is_vpk_package(p))
    {
        if (a.type != "mdl")
            throw Error("VPK model metadata requires MDL member");
        auto result = export_vpk(p, a, false);
        if (result.files.size() != 1)
            throw Error("VPK MDL metadata export was not singular");
        out = inspect_model_metadata(result.files.front().bytes);
        if (out.physics.empty())
        {
            auto name = path_utf8(a.name);
            name.replace_extension(".phy");
            const auto wanted = lower(path_text(name));
            for (const auto &asset : p.assets)
                if (lower(asset.name) == wanted)
                {
                    auto phy = export_vpk(p, asset, false);
                    if (phy.files.size() != 1)
                        throw Error("VPK PHY export was not singular");
                    out.physics = std::move(phy.files.front().bytes);
                    break;
                }
        }
    }
    else
    {
        const auto bytes = studio_bytes(p, a);
        if (a.type != "mdl_")
            out = inspect_model_metadata(bytes);
        else
        {
            const auto profile = native_model_profile(a, bytes);
            out = inspect_model_metadata(bytes, profile);
            auto v = p.view();
            auto page = v.u32(a.header.offset), offset = v.u32(a.header.offset + 4);
            U base = p.segments.at(size_t(page)).file_offset + offset;
            U size = v.u32(base + profile.physics_size_field);
            if (size)
            {
                auto phy_page = v.u32(a.header.offset + 32), phy_offset = v.u32(a.header.offset + 36);
                if (phy_page >= p.segments.size())
                    throw Error("Model PHY metadata bounds exceed profile");
                const auto &segment = p.segments[phy_page];
                if (phy_offset > segment.size || size > segment.size - phy_offset)
                    throw Error("Model PHY payload exceeds source page");
                auto phyBytes = v.slice(segment.file_offset + phy_offset, size).bytes;
                out.physics.assign(phyBytes.begin(), phyBytes.end());
            }
        }
    }
    if (!out.physics.empty())
    {
        try
        {
            out.collision = decode_phy(out.physics);
            for (const auto &warning : out.collision->warnings)
                out.warnings.push_back(warning);
        }
        catch (const Error &e)
        {
            out.warnings.push_back(std::string("Native PHY preserved; collision decode unavailable: ") + e.what());
        }
    }
    return out;
}
std::string model_metadata_json(const ModelMetadata &m)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << "{\"schema\":\"resource-model-metadata-v1\",\"studioVersion\":" << m.studio_version
        << ",\"name\":" << json_string(m.name) << ",\"flags\":" << m.flags << ",\"contents\":" << m.contents
        << ",\"surface\":" << json_string(m.surface) << ",\"mass\":" << m.mass;
    auto vec = [&](const char *key, const PreviewVec3 &v) {
        out << ",\"" << key << "\":";
        vector_json(out, v);
    };
    vec("eye", m.eye);
    vec("illumination", m.illumination);
    vec("hullMin", m.hull_min);
    vec("hullMax", m.hull_max);
    vec("viewMin", m.view_min);
    vec("viewMax", m.view_max);
    out << ",\"illuminationAttachment\":" << m.illumination_attachment << ",\"physicsBytes\":" << m.physics.size()
        << ",\"bones\":[";
    bool comma = false;
    for (const auto &b : m.bones)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(b.name) << ",\"flags\":" << b.flags << ",\"contents\":" << b.contents
            << ",\"surface\":" << json_string(b.surface) << ",\"physicsBone\":" << b.physics_bone
            << ",\"procedure\":" << b.procedure;
        if (b.jiggle)
        {
            out << ",\"jiggleFlags\":" << b.jiggle->flags << ",\"jiggleValues\":[";
            for (size_t i = 0; i < 30; ++i)
            {
                if (i)
                    out << ',';
                out << b.jiggle->values[i];
            }
            out << ']';
        }
        out << '}';
    }
    out << "],\"hitboxSets\":[";
    comma = false;
    for (const auto &set : m.hitbox_sets)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(set.name) << ",\"boxes\":[";
        bool box_comma = false;
        for (const auto &box : set.boxes)
        {
            if (box_comma)
                out << ',';
            box_comma = true;
            out << "{\"bone\":" << box.bone << ",\"group\":" << box.group << ",\"name\":" << json_string(box.name)
                << ",\"hitdataGroup\":" << json_string(box.hitdata_group)
                << ",\"forceCrit\":" << (box.force_crit ? "true" : "false") << ",\"minimum\":";
            vector_json(out, box.minimum);
            out << ",\"maximum\":";
            vector_json(out, box.maximum);
            out << '}';
        }
        out << "]}";
    }
    out << "],\"ikChains\":[";
    comma = false;
    for (const auto &c : m.ik_chains)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(c.name) << ",\"type\":" << c.type << ",\"angleCosine\":" << c.angle_cosine
            << ",\"links\":[";
        for (size_t i = 0; i < c.links.size(); ++i)
        {
            if (i)
                out << ',';
            out << "{\"bone\":" << c.links[i].bone << ",\"knee\":";
            vector_json(out, c.links[i].knee);
            out << '}';
        }
        out << "]}";
    }
    out << "],\"ikLocks\":[";
    comma = false;
    for (const auto &l : m.ik_locks)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"chain\":" << l.chain << ",\"position\":" << l.position << ",\"rotation\":" << l.rotation
            << ",\"flags\":" << l.flags << '}';
    }
    out << "],\"poseParameters\":[";
    comma = false;
    for (const auto &p : m.pose_parameters)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(p.name) << ",\"flags\":" << p.flags << ",\"start\":" << p.start
            << ",\"end\":" << p.end << ",\"loop\":" << p.loop << '}';
    }
    out << "],\"includes\":[";
    comma = false;
    for (const auto &name : m.includes)
    {
        if (comma)
            out << ',';
        comma = true;
        out << json_string(name);
    }
    out << "],\"keyvalues\":" << json_string(m.keyvalues)
        << ",\"physicsSha256\":" << json_string(m.physics.empty() ? std::string{} : sha256_hex(m.physics))
        << ",\"warnings\":[";
    comma = false;
    for (const auto &w : m.warnings)
    {
        if (comma)
            out << ',';
        comma = true;
        out << json_string(w);
    }
    out << "]}\n";
    return out.str();
}
}

namespace rsr
{
StaticModelBounds static_model_bounds(std::span<const std::uint8_t> studio)
{
    const Reader reader{View{studio}};
    reader.v.require(0, 548);
    if (reader.v.u32(0) != 0x54534449 || reader.v.u32(4) != 54 || reader.v.u32(80) != studio.size())
        throw Error("Expected a complete classic S3 RMDL54 header");
    StaticModelBounds bounds{reader.vec(108), reader.vec(120),   reader.vec(132),
                             reader.vec(144), reader.v.u32(156), reader.v.u32(340), reader.f(364)};
    for (unsigned i = 0; i < 3; ++i)
        if (bounds.hull_min[i] > bounds.hull_max[i] || bounds.view_min[i] > bounds.view_max[i])
            throw Error("Inverted static model bounds");
    return bounds;
}
StaticModelMaterials static_model_materials(std::span<const std::uint8_t> studio)
{
    const Reader reader{View{studio}};
    reader.v.require(0, 548);
    if (reader.v.u32(0) != 0x54534449 || reader.v.u32(4) != 54 || reader.v.u32(80) != studio.size())
        throw Error("Expected a complete classic S3 RMDL54 header");
    const U textures = reader.v.u32(208), columns = reader.v.u32(224), families = reader.v.u32(228);
    // Every skin entry is a u16 texture row, so a table that does not fit the file is refused before it is read.
    if (columns && families > studio.size() / 2 / columns)
        throw Error("Model skin table exceeds the Studio data");
    const U rows = reader.table(0, 212, textures, 12), table = reader.table(0, 232, columns * families, 2);
    StaticModelMaterials out;
    out.rui_meshes = reader.v.u32(300) != 0;
    if (!columns || !families)
    {
        auto &skin = out.skins.emplace_back();
        for (U t = 0; t < textures; ++t)
            skin.push_back(reader.v.u64(rows + t * 12 + 4));
        return out;
    }
    for (U f = 0; f < families; ++f)
    {
        auto &skin = out.skins.emplace_back();
        for (U c = 0; c < columns; ++c)
        {
            const U texture = reader.v.u16(table + (f * columns + c) * 2);
            if (texture >= textures)
                throw Error("Model skin names an absent material");
            skin.push_back(reader.v.u64(rows + texture * 12 + 4));
        }
    }
    return out;
}
std::vector<unsigned> static_model_drawn_columns(std::span<const std::uint8_t> studio)
{
    const Reader reader{View{studio}};
    reader.v.require(0, 548);
    if (reader.v.u32(0) != 0x54534449 || reader.v.u32(4) != 54 || reader.v.u32(80) != studio.size())
        throw Error("Expected a complete classic S3 RMDL54 header");
    constexpr U part_size = 16, model_size = 136, mesh_size = 92;
    std::vector<unsigned> out;
    const U parts = reader.count(236), part_table = reader.table(0, 240, parts, part_size);
    for (U p = 0; p < parts; ++p)
    {
        const U part = part_table + p * part_size, models = reader.count(part + 4),
                model_table = reader.table(part, part + 12, models, model_size);
        for (U m = 0; m < models; ++m)
        {
            const U model = model_table + m * model_size, meshes = reader.count(model + 76),
                    mesh_table = reader.table(model, model + 80, meshes, mesh_size);
            for (U k = 0; k < meshes; ++k)
                out.push_back(reader.v.u32(mesh_table + k * mesh_size));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}
PreviewVec3 model_lighting_origin(std::span<const std::uint8_t> studio)
{
    const Reader reader{View{studio}};
    reader.v.require(0, 548);
    if (reader.v.u32(0) != 0x54534449 || reader.v.u32(4) != 54 || reader.v.u32(80) != studio.size())
        throw Error("Expected a complete classic S3 RMDL54 header");
    auto origin = reader.vec(96);
    // The attachment index counts from 1; the game uses illumposition when it is outside the table.
    if (const int attachment = reader.s(400); attachment > 0 && attachment <= reader.s(244))
    {
        const U at = reader.rel(0, reader.s(248), U(attachment) * 60) + U(attachment - 1) * 60;
        const int bone = reader.s(at + 8);
        if (bone < 0 || bone >= reader.s(160))
            throw Error("Illumination attachment names an absent bone");
        const U pose = reader.rel(0, reader.s(164), (U(bone) + 1) * 184) + U(bone) * 184 + 84;
        // The bone stores model space to bone space, so its bind position is the transposed rotation.
        const PreviewVec3 local{reader.f(at + 24) - reader.f(pose + 12), reader.f(at + 40) - reader.f(pose + 28),
                                reader.f(at + 56) - reader.f(pose + 44)};
        for (unsigned i = 0; i < 3; ++i)
            origin[i] = reader.f(pose + i * 4) * local[0] + reader.f(pose + 16 + i * 4) * local[1] +
                        reader.f(pose + 32 + i * 4) * local[2];
    }
    return origin;
}
}
