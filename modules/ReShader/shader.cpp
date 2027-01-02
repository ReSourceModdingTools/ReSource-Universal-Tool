#include "formats/shader.hpp"
#include "formats/rpak_chain.hpp"
#include "foundation/map_parallel.hpp"
#include <optional>
#include <array>
#include <map>
#include <set>
#include <unordered_map>
#include <limits>
#include <sstream>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>

// Original implementation. Native field facts: ReSource catalogs055/056;
// research credits r-ex/rexx and rika. MSW v3 framing was independently
// measured from selected Alpha export DATA and matched original shader bytes.
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Program
{
    Range code;
    unsigned reference = UINT32_MAX;
    std::array<std::uint8_t, 16> input{};
};
struct Shader
{
    std::array<std::uint8_t, 7> features{};
    unsigned stage = 0;
    std::vector<Program> programs;
};
// Version/offset facts from the declared Alpha disk profiles. CPU-less alias
// nonempty aliases remain excluded: Alpha did not resolve parent bytecode.
struct ShaderProfile
{
    unsigned size, flags;
    bool explicit_count = false, extended_features = false;
};
ShaderProfile shader_profile(const Asset &a)
{
    ShaderProfile profile{};
    switch (a.version)
    {
    case 8:
        profile = {32, 24, true, false};
        break;
    case 12:
        profile = {32, 24};
        break;
    case 13:
        profile = {40, 24};
        break;
    case 14:
    case 19:
    case 21:
        profile = {48, 24};
        break;
    case 15:
    case 16:
    case 17:
        profile = {56, 32, false, true};
        break;
    default:
        throw Error("Unsupported native SHDR version");
    }
    if (a.header.size != profile.size)
        throw Error("SHDR header size differs from its native version profile");
    return profile;
}
struct ShaderSet
{
    U vertex = 0, pixel = 0;
    unsigned vertex_textures = 0, pixel_textures = 0, samplers = 0, first = 0, resources = 0;
    bool counts_known = true;
};
void extent(const Package &p, U offset, U length)
{
    for (const auto &page : p.segments)
        if (offset >= page.file_offset && offset - page.file_offset <= page.size &&
            length <= page.size - (offset - page.file_offset))
        {
            p.view().require(offset, length);
            return;
        }
    throw Error("Shader data extent exceeds its page");
}
Range pointer(const Package &p, U at, U length)
{
    auto v = p.view();
    const U page = v.u32(at), offset = v.u32(at + 4);
    if (page >= p.segments.size())
        throw Error("Shader PagePtr index is invalid");
    const auto &s = p.segments[static_cast<std::size_t>(page)];
    if (offset > s.size || length > s.size - offset)
        throw Error("Shader PagePtr range exceeds its page: field=" + std::to_string(at) +
                    " page=" + std::to_string(page) + " offset=" + std::to_string(offset) +
                    " bytes=" + std::to_string(length) + " pageBytes=" + std::to_string(s.size));
    v.require(s.file_offset + offset, length);
    return {s.file_offset + offset, length};
}
// Runtime nullness depends on whether the field is a registered relocation.
// A registered raw{page0,offset0} becomes a real page-base pointer in Alpha.
// Retain the distinction without changing Package's ABI or resolving pointers.
bool registered_pointer(const Package &p, U field)
{
    struct Entry
    {
        std::weak_ptr<const ByteStorage> storage;
        std::vector<U> fields;
    };
    static thread_local std::vector<Entry> cache;
    for (auto &entry : cache)
        if (auto owner = entry.storage.lock(); owner && owner.get() == p.storage.get())
            return std::binary_search(entry.fields.begin(), entry.fields.end(), field);
    const auto v = p.view();
    if (v.size() < 128 || v.u32(0) != 0x6b615052)
        return false;
    if (v.u16(4) != 8)
        throw Error("Shader relocation proof requires normalized RPAK8 image");
    const U table = 128 + U(v.u16(72)) + v.u16(74) + U(v.u16(76)) * 16 + U(v.u16(78)) * 12, count = v.u32(84);
    if (count > v.size() / 8)
        throw Error("Shader relocation table count exceeds bounds");
    v.require(table, count * 8);
    Entry entry;
    entry.storage = p.storage;
    entry.fields.reserve(std::size_t(count));
    for (U i = 0; i < count; ++i)
    {
        const U page = v.u32(table + i * 8), offset = v.u32(table + i * 8 + 4);
        if (page >= p.segments.size())
            throw Error("Shader relocation source page is absent");
        const auto &s = p.segments[std::size_t(page)];
        if (offset > s.size || 8 > s.size - offset)
            throw Error("Shader relocation source crosses page");
        entry.fields.push_back(s.file_offset + offset);
    }
    std::sort(entry.fields.begin(), entry.fields.end());
    const bool found = std::binary_search(entry.fields.begin(), entry.fields.end(), field);
    std::erase_if(cache, [](const Entry &x) { return x.storage.expired(); });
    if (cache.size() >= 12)
        cache.erase(cache.begin());
    cache.push_back(std::move(entry));
    return found;
}
void dxbc(View v, unsigned stage)
{
    v.require(0, 32);
    if (v.u32(0) != 0x43425844 || v.u32(20) != 1 || v.u32(24) != v.size())
        throw Error("Invalid shader DXBC container header");
    const U count = v.u32(28);
    if (count > (v.size() - 32) / 4)
        throw Error("DXBC chunk table is truncated");
    const U tableEnd = 32 + count * 4;
    std::vector<Range> ranges;
    unsigned programs = 0;
    for (U i = 0; i < count; ++i)
    {
        const U at = v.u32(32 + i * 4);
        if (at < tableEnd)
            throw Error("DXBC chunk overlaps its table");
        v.require(at, 8);
        const U length = v.u32(at + 4);
        v.require(at + 8, length);
        for (const auto &r : ranges)
            if (at < r.offset + r.size && r.offset < at + 8 + length)
                throw Error("DXBC chunks overlap");
        ranges.push_back({at, 8 + length});
        const auto tag = v.u32(at);
        if (tag == 0x52444853 || tag == 0x58454853)
        {
            if (length < 8 || (length & 3) || U(v.u32(at + 12)) * 4 != length || (v.u32(at + 8) >> 16) != stage)
                throw Error("DXBC program stage or token count is inconsistent");
            ++programs;
        }
    }
    if (programs != 1)
        throw Error("DXBC requires exactly one SHDR/SHEX program chunk");
}
Shader decode(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "shdr")
        throw Error("Shader requires an RPAK SHDR asset");
    const auto profile = shader_profile(a);
    extent(p, a.header.offset, profile.size);
    auto v = p.view();
    const U h = a.header.offset;
    Shader result;
    result.stage = v.u8(h + 8);
    // Empty S3 MSW pixel shaders carry Invalid (255): MSW has no stage field
    // and the packer cannot infer a stage without bytecode. This is the null
    // pixel shader used by depth-only sets. Admit it only after proving every
    // native permutation empty; arbitrary unknown stages remain rejected.
    const bool null_stage = a.version == 12 && result.stage == 255;
    if (result.stage > 5 && !null_stage)
        throw Error("Unsupported native shader stage");
    std::array<unsigned, 9> features{};
    if (!profile.explicit_count)
        for (unsigned i = 0; i < (profile.extended_features ? 9u : 7u); ++i)
            features[i] = v.u8(h + 9 + i);
    unsigned count = profile.explicit_count ? v.u32(h + 12) : features[0];
    if (!profile.explicit_count && count == 255)
    {
        count = features[1] ? 2 : 1;
        for (unsigned i : {2u, 3u})
            if (features[i])
                count *= 2;
        if (profile.extended_features)
        {
            if (features[4])
                count *= 2;
            if (features[7])
                count *= 2;
        }
        else if (features[6])
            count *= 2;
    }
    else if (!profile.explicit_count && count > 127)
        throw Error("Invalid signed native shader permutation count");
    // Alpha preserves the legacy feature bits only for the old feature schema.
    if (!profile.explicit_count && !profile.extended_features && features[0] == 255)
        for (unsigned i = 0; i < 7; ++i)
            result.features[i] = std::uint8_t(features[i]);
    // Keep existing S3 explicit-count output byte-for-byte compatible.
    if (a.version == 12 && features[0] != 255)
        for (unsigned i = 0; i < 7; ++i)
            result.features[i] = std::uint8_t(features[i]);
    if (count > 255)
        throw Error("Shader permutation count exceeds MSW v3 descriptor capacity");
    // A native zero-count record is a valid empty MSW, not a parent alias.
    // Alpha never dereferences its permutation/input tables when count is zero.
    if (!count)
        return result;
    if (!a.data.offset)
        throw Error("Nonempty shader permutation table has no CPU records");
    const U stride = result.stage == 1 ? 24 : 16;
    extent(p, a.data.offset, U(count) * stride);
    const auto flags = pointer(p, h + profile.flags, U(count) * 16);
    for (unsigned i = 0; i < count; ++i)
    {
        const U cpu = a.data.offset + U(i) * stride;
        const U size = v.u32(cpu + 8);
        Program program;
        for (unsigned j = 0; j < 16; ++j)
            program.input[j] = v.u8(flags.offset + U(i) * 16 + j);
        if (size > 0x7fffffffU && !profile.explicit_count)
        {
            const U reference = U(UINT32_MAX) - size;
            if (v.u64(cpu) != 0 || reference >= count)
                throw Error("Unsupported native shader reference permutation");
            program.reference = static_cast<unsigned>(reference);
        }
        else if (size > 0x7fffffffU)
        {
        } // TF2 v8 negative lengths are empty, not references.
        else if (size)
        {
            if ((v.u64(cpu) != 0 && v.u32(cpu) != UINT32_MAX) || registered_pointer(p, cpu))
                program.code = pointer(p, cpu, size);
        }
        // MSW is a byte-preservation container. Alpha copies this bounded CPU
        // buffer without requiring executable DXBC. In particular its auxiliary
        // vertex-layout blob can be signature-only DXBC with no program chunk.
        // Auxiliary CPU fields are not part of the exported MSW descriptor.
        result.programs.push_back(program);
    }
    for (unsigned i = 0; i < count; ++i)
        if (result.programs[i].reference != UINT32_MAX)
        {
            std::vector<bool> visited(count);
            unsigned at = i;
            while (result.programs[at].code.size == 0)
            {
                if (visited[at])
                    throw Error("Native shader reference cycle");
                visited[at] = true;
                const auto target = result.programs[at].reference;
                if (target == UINT32_MAX)
                    break;
                if (target >= count)
                    throw Error("Native shader reference resolves outside permutation table");
                at = target;
            }
        }
    if (null_stage)
        for (const auto &program : result.programs)
            if (program.code.size)
                throw Error("Invalid native shader stage has nonempty bytecode");
    return result;
}
void append(Bytes &b, U value, unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        b.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
Bytes body(const Package &p, const Shader &s)
{
    Bytes out(s.features.begin(), s.features.end());
    append(out, s.programs.size(), 8);
    append(out, 0, 1);
    U cursor = U(s.programs.size()) * 24;
    U index = 0;
    for (const auto &program : s.programs)
    {
        if (program.reference != UINT32_MAX)
        {
            append(out, program.reference, 4);
            append(out, 0, 4);
        }
        else if (program.code.size)
        {
            if (program.code.size > UINT32_MAX || cursor > UINT32_MAX)
                throw Error("MSW v3 shader body exceeds 32-bit offset fields");
            append(out, program.code.size, 4);
            append(out, cursor - index * 24, 4);
            cursor += program.code.size;
        }
        else
        {
            append(out, UINT32_MAX, 4);
            append(out, UINT32_MAX, 4);
        }
        out.insert(out.end(), program.input.begin(), program.input.end());
        ++index;
    }
    for (const auto &program : s.programs)
        if (program.code.size)
        {
            const auto bytes = p.view().slice(program.code.offset, program.code.size).bytes;
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
    return out;
}
// The checks and the size of body(), without copying the bytecode.
U body_size(const Package &p, const Shader &s)
{
    U cursor = U(s.programs.size()) * 24;
    for (const auto &program : s.programs)
        if (program.reference == UINT32_MAX && program.code.size)
        {
            if (program.code.size > UINT32_MAX || cursor > UINT32_MAX)
                throw Error("MSW v3 shader body exceeds 32-bit offset fields");
            cursor += program.code.size;
        }
    U size = s.features.size() + 9 + U(s.programs.size()) * 24;
    for (const auto &program : s.programs)
        if (program.code.size)
            size += p.view().slice(program.code.offset, program.code.size).bytes.size();
    return size;
}
// The different payloads of 1 stage, each with the packages that hold it. A payload is the shader body itself, or
// whatever stands for it where only the question of an export is asked.
template <class Payload> using Variants = std::map<Payload, std::set<std::string>>;
using Providers = Variants<Bytes>;
// Every asset with a GUID, in loaded-package then asset order.
using Provider = std::pair<const Package *, const Asset *>;
using ProviderIndex = std::unordered_map<U, std::vector<Provider>>;
ProviderIndex index_providers(std::span<const Package> loaded)
{
    ProviderIndex index;
    for (const auto &p : loaded)
        if (p.storage_encoding != patch_table_only) // it has no contents to give
            for (const auto &a : p.assets)
                index[a.guid].emplace_back(&p, &a);
    return index;
}
void require_shader(const Asset &a)
{
    if (a.type != "shdr")
        throw Error("Packed MSW dependency GUID has a non-shader type");
}
void require_stage(unsigned found, unsigned stage)
{
    if (found != stage && !(stage == 0 && found == 255))
        throw Error("Packed MSW stage GUID has an unexpected shader type");
}
// index (optional) must have been built from loaded; without it the packages are scanned. bytes(package, asset) reads
// the payload of 1 provider.
template <class Payload, class Read>
Variants<Payload> stage_variants(std::span<const Package> loaded, const Package &owner, U guid,
                                 const ProviderIndex *index, Read bytes)
{
    std::vector<Provider> scanned;
    const std::vector<Provider> *found = &scanned;
    if (index)
    {
        if (const auto it = index->find(guid); it != index->end())
            found = &it->second;
    }
    else
    {
        for (const auto &a : owner.assets)
            if (a.guid == guid)
                scanned.emplace_back(&owner, &a);
        for (const auto &p : loaded)
            if (&p != &owner)
                for (const auto &a : p.assets)
                    if (a.guid == guid)
                        scanned.emplace_back(&p, &a);
    }
    const Asset *local = nullptr;
    for (const auto &[p, a] : *found)
        if (p == &owner)
        {
            if (local)
                throw Error("Ambiguous shader dependency GUID within owning package");
            local = a;
        }
    if (local)
        return {{bytes(owner, *local), {path_text(owner.path)}}};
    Variants<Payload> variants;
    for (const auto &[p, a] : *found)
    {
        auto value = bytes(*p, *a);
        auto source = path_text(p->path.lexically_normal());
        for (const auto &[payload, packages] : variants)
            if (payload != value && (source.empty() || packages.contains("") || packages.contains(source)))
                throw Error("Conflicting shader payloads from indistinguishable packages");
        variants[std::move(value)].insert(source);
    }
    if (variants.empty())
        throw Error("Packed MSW shader stage dependency is absent from loaded packages");
    return variants;
}
Providers stage_body(std::span<const Package> loaded, const Package &owner, U guid, unsigned stage,
                     const ProviderIndex *index)
{
    return stage_variants<Bytes>(loaded, owner, guid, index, [&](const Package &p, const Asset &a) {
        require_shader(a);
        const auto shader = decode(p, a);
        require_stage(shader.stage, stage);
        return body(p, shader);
    });
}
// use(pixel, vertex, multiple, pixel sources, vertex sources) for every pair that makes a shader set. size(payload) is
// the size of the body it stands for.
template <class Payload, class Size, class Use>
void stage_pairs(const Variants<Payload> &pixels, const Variants<Payload> &vertices, Size size, Use use)
{
    const bool multiple = pixels.size() > 1 || vertices.size() > 1;
    bool any = false;
    for (const auto &[pixel, pixel_sources] : pixels)
        for (const auto &[vertex, vertex_sources] : vertices)
        {
            // Never invent a pair of independently ambiguous stages.
            if (pixels.size() > 1 && vertices.size() > 1 &&
                std::none_of(pixel_sources.begin(), pixel_sources.end(),
                             [&](const auto &source) { return vertex_sources.contains(source); }))
                continue;
            if (size(pixel) > UINT32_MAX - 37 || size(vertex) > UINT32_MAX - 37 - size(pixel))
                throw Error("Packed MSW exceeds its 32-bit offsets");
            any = true;
            use(pixel, vertex, multiple, pixel_sources, vertex_sources);
        }
    if (!any)
        throw Error("Ambiguous shader stages have no common package provider");
}
ShaderSet decode_set(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "shds")
        throw Error("Shader set requires RPAK SHDS context");
    unsigned size = 0, stage = 0, counts = 24;
    switch (a.version)
    {
    case 8:
        size = 88;
        stage = 72;
        break;
    case 11:
        size = 64;
        stage = 48;
        break;
    case 12:
        size = 80;
        stage = 64;
        break;
    case 13:
        if (a.header.size == 80)
        {
            size = 80;
            stage = 64;
        }
        else
        {
            size = 112;
            stage = 96;
        }
        break;
    case 14:
        size = 64;
        stage = 48;
        counts = 16;
        break;
    case 15:
        size = 80;
        stage = 64;
        break;
    default:
        throw Error("Unsupported native SHDS version");
    }
    if (a.header.size != size)
        throw Error("SHDS header size differs from native version profile");
    extent(p, a.header.offset, size);
    const auto v = p.view();
    const auto h = a.header.offset;
    ShaderSet out;
    out.vertex = v.u64(h + stage);
    out.pixel = v.u64(h + stage + 8);
    if (a.version == 15)
    {
        out.counts_known = false;
        return out;
    }
    const auto first = v.u16(h + counts), second = v.u16(h + counts + 2);
    if (a.version == 8)
    {
        out.vertex_textures = first;
        out.pixel_textures = second;
    }
    else
    {
        if (second < first)
            throw Error("Shader set combined texture count precedes pixel count");
        out.pixel_textures = first;
        out.vertex_textures = second - first;
    }
    out.samplers = v.u16(h + counts + 4);
    out.first = a.version == 8 ? v.u16(h + counts + 6) : v.u8(h + counts + 6);
    out.resources = a.version == 8 ? v.u16(h + counts + 8) : v.u8(h + counts + 7);
    if (out.first > 255 || out.resources > 255)
        throw Error("Native SHDS resource range exceeds MSW v3 byte fields");
    return out;
}
ExportResult make(std::span<const Package> loaded, const Package &p, const Asset &a,
                  const ProviderIndex *index = nullptr)
{
    Bytes out;
    append(out, 0x0357534d, 4);
    std::string path;
    if (a.type == "shdr")
    {
        const auto decoded = decode(p, a);
        append(out, 0, 1);
        auto bytes = body(p, decoded);
        out.insert(out.end(), bytes.begin(), bytes.end());
        path = "shader/0x" + hex64(a.guid) + ".msw";
    }
    else if (a.type == "shds")
    {
        const auto set = decode_set(p, a);
        const auto vs = set.vertex, ps = set.pixel;
        if (!vs || !ps)
            throw Error("MSW shader set requires both vertex and pixel GUIDs");
        // Alpha v15 has GUID-only exports: its resource-count layout and stage
        // postload were not implemented. Preserve that actual export boundary.
        const Providers absent{{Bytes{}, {}}};
        const auto pixels = set.counts_known ? stage_body(loaded, p, ps, 0, index) : absent,
                   vertices = set.counts_known ? stage_body(loaded, p, vs, 1, index) : absent;
        ExportResult variants;
        stage_pairs(
            pixels, vertices, [](const Bytes &value) { return value.size(); },
            [&](const Bytes &pixel, const Bytes &vertex, bool multiple, const auto &pixel_sources,
                const auto &vertex_sources) {
                out.clear();
                append(out, 0x0357534d, 4);
                append(out, 1, 1);
                append(out, ps, 8);
                append(out, vs, 8);
                append(out, set.pixel_textures, 2);
                append(out, set.vertex_textures, 2);
                append(out, set.samplers, 2);
                append(out, set.first, 1);
                append(out, set.resources, 1);
                append(out, pixel.empty() ? 0 : 37, 4);
                append(out, vertex.empty() ? 0 : 37 + pixel.size(), 4);
                out.insert(out.end(), pixel.begin(), pixel.end());
                out.insert(out.end(), vertex.begin(), vertex.end());
                path = "shaderset/0x" + hex64(a.guid) + ".msw";
                if (multiple)
                {
                    const auto group =
                        "shaderset/0x" + hex64(a.guid) + "/variant-" + std::to_string(variants.files.size()) + "/";
                    path = group + "0x" + hex64(a.guid) + ".msw";
                    std::string warning = path + " candidate, pixel providers:";
                    for (const auto &src : pixel_sources)
                        warning += " " + src;
                    warning += "; vertex providers:";
                    for (const auto &src : vertex_sources)
                        warning += " " + src;
                    variants.warnings.push_back(std::move(warning));
                    variants.files.push_back({path, std::move(out)});
                }
            });
        if (!variants.files.empty())
            return variants;
    }
    else
        throw Error("Unsupported shader asset type");
    ExportResult result;
    result.files.push_back({path, std::move(out)});
    if (a.type == "shds" && a.version == 15)
        result.warnings.push_back("Alpha-compatible SHDS15 GUID-only MSW: native resource-count fields and "
                                  "embedded stage resolution are unavailable for this profile");
    return result;
}
}
// Throws what make() would. A set whose 2 stages are in its own package, the usual case, needs no copy of them.
static void check_shader(std::span<const Package> loaded, const Package &p, const Asset &a, const ProviderIndex *index)
{
    if (a.type == "shdr")
    {
        (void)body_size(p, decode(p, a));
        return;
    }
    if (a.type == "shds" && index)
    {
        const auto set = decode_set(p, a);
        if (set.vertex && set.pixel && set.counts_known)
        {
            // The size, or nothing where only make() can tell.
            const auto local_size = [&](U guid, unsigned stage) -> std::optional<U> {
                const auto found = index->find(guid);
                if (found == index->end())
                    return {};
                const Asset *local = nullptr;
                for (const auto &[owner, asset] : found->second)
                    if (owner == &p)
                    {
                        if (local)
                            return {};
                        local = asset;
                    }
                if (!local || local->type != "shdr")
                    return {};
                const auto shader = decode(p, *local);
                if (shader.stage != stage && !(stage == 0 && shader.stage == 255))
                    return {};
                return body_size(p, shader);
            };
            if (const auto pixel = local_size(set.pixel, 0))
                if (const auto vertex = local_size(set.vertex, 1))
                    if (*pixel <= UINT32_MAX - 37 && *vertex <= UINT32_MAX - 37 - *pixel)
                        return;
        }
    }
    (void)make(loaded, p, a, index);
}
static std::string blocker_of(const Package &p, const Asset &a, const ProviderIndex *index)
{
    try
    {
        check_shader(std::span<const Package>(&p, 1), p, a, index);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
std::string shader_blocker(const Package &p, const Asset &a)
{
    return blocker_of(p, a, nullptr);
}
std::function<std::string(const Asset &)> shader_checker(const Package &p)
{
    return [&p, index = std::make_shared<const ProviderIndex>(index_providers(std::span<const Package>(&p, 1)))](
               const Asset &a) { return blocker_of(p, a, index.get()); };
}
ExportResult export_shader(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Shader asset does not belong to this package");
    return make(std::span<const Package>(&p, 1), p, a);
}
std::string shader_preview_json(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Shader does not belong to package");
    std::ostringstream out;
    out << "{\n  \"type\":" << json_string(a.type) << ",\n  \"guid\":" << json_string(hex64(a.guid));
    if (a.type == "shds")
    {
        const auto set = decode_set(p, a);
        out << ",\n  \"resourceCountsKnown\":" << (set.counts_known ? "true" : "false")
            << ",\n  \"vertexTextures\":" << set.vertex_textures << ",\n  \"pixelTextures\":" << set.pixel_textures
            << ",\n  \"samplers\":" << set.samplers << ",\n  \"firstResource\":" << set.first
            << ",\n  \"resourceCount\":" << set.resources << ",\n  \"vertexShader\":" << json_string(hex64(set.vertex))
            << ",\n  \"pixelShader\":" << json_string(hex64(set.pixel)) << "\n}\n";
        return out.str();
    }
    const auto shader = decode(p, a);
    constexpr const char *names[] = {"pixel", "vertex", "geometry", "hull", "domain", "compute"};
    out << ",\n  \"stage\":" << json_string(shader.stage == 255 ? "null (no bytecode)" : names[shader.stage])
        << ",\n  \"features\":[";
    for (unsigned i = 0; i < shader.features.size(); ++i)
    {
        if (i)
            out << ',';
        out << unsigned(shader.features[i]);
    }
    out << "]";
    if (shader.programs.empty())
        out << ",\n  \"executableValidation\":\"Native shader declares zero permutations; empty MSW preserved\"";
    out << ",\n  \"permutations\":[\n";
    for (std::size_t i = 0; i < shader.programs.size(); ++i)
    {
        if (i)
            out << ",\n";
        const auto &program = shader.programs[i];
        out << "    {\"index\":" << i << ",\"bytes\":" << program.code.size;
        if (program.reference != UINT32_MAX)
            out << ",\"reference\":" << program.reference;
        if (program.code.size)
        {
            auto code = p.view().slice(program.code.offset, program.code.size).bytes;
            std::string validation;
            try
            {
                dxbc(View{code}, shader.stage);
            }
            catch (const std::exception &e)
            {
                validation = e.what();
            }
            if (!validation.empty())
            {
                out << ",\"executableValidation\":" << json_string(validation) << ",\"nativeBytesPreserved\":true";
            }
            else
            {
                Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
                if (SUCCEEDED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&reflection))))
                {
                    D3D11_SHADER_DESC desc{};
                    if (SUCCEEDED(reflection->GetDesc(&desc)))
                    {
                        out << ",\"instructions\":" << desc.InstructionCount << ",\"resources\":[";
                        for (unsigned r = 0; r < desc.BoundResources; ++r)
                        {
                            D3D11_SHADER_INPUT_BIND_DESC resource{};
                            if (FAILED(reflection->GetResourceBindingDesc(r, &resource)))
                                throw Error("Shader reflection resource is unavailable");
                            if (r)
                                out << ',';
                            out << "{\"name\":" << json_string(resource.Name ? resource.Name : "")
                                << ",\"kind\":" << resource.Type << ",\"slot\":" << resource.BindPoint
                                << ",\"count\":" << resource.BindCount << "}";
                        }
                        out << "],\"constantBuffers\":[";
                        for (unsigned b = 0; b < desc.ConstantBuffers; ++b)
                        {
                            auto *buffer = reflection->GetConstantBufferByIndex(b);
                            D3D11_SHADER_BUFFER_DESC bd{};
                            if (!buffer || FAILED(buffer->GetDesc(&bd)))
                                throw Error("Shader reflection buffer is unavailable");
                            if (b)
                                out << ',';
                            out << "{\"name\":" << json_string(bd.Name ? bd.Name : "") << ",\"bytes\":" << bd.Size
                                << ",\"variables\":[";
                            for (unsigned n = 0; n < bd.Variables; ++n)
                            {
                                auto *variable = buffer->GetVariableByIndex(n);
                                D3D11_SHADER_VARIABLE_DESC vd{};
                                if (!variable || FAILED(variable->GetDesc(&vd)))
                                    throw Error("Shader reflection variable is unavailable");
                                if (n)
                                    out << ',';
                                out << "{\"name\":" << json_string(vd.Name ? vd.Name : "")
                                    << ",\"offset\":" << vd.StartOffset << ",\"bytes\":" << vd.Size << "}";
                            }
                            out << "]}";
                        }
                        out << "]";
                    }
                }
                else
                    out << ",\"reflection\":\"unavailable\"";
            }
        }
        out << '}';
    }
    out << "\n  ]\n}\n";
    return out.str();
}
std::string shader_blocker(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    try
    {
        (void)make(loaded, p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ExportResult export_shader(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Shader asset does not belong to this package");
    return make(loaded, p, a);
}
std::string shader_preview_json(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    auto text = shader_preview_json(p, a);
    if (a.type == "shds")
    {
        const auto blocker = shader_blocker(loaded, p, a);
        const auto at = text.rfind('}');
        if (at != std::string::npos)
            text.insert(at, ",\n  \"packedExportReady\":" + std::string(blocker.empty() ? "true" : "false") +
                                ",\n  \"packedExportBlocker\":" + json_string(blocker) + "\n");
    }
    return text;
}
// What a shader set asks of 1 shader, or of itself, once the contents of its package are gone.
struct ShaderFacts
{
    struct Fact
    {
        std::string decode_error, body_error;
        unsigned stage = 0;
        std::pair<std::string, U> body; // hash and size
        ShaderSet set;
    };
    std::unordered_map<const Asset *, Fact> assets; // by the entry in Package::assets
};
std::shared_ptr<const ShaderFacts> shader_facts(const Package &p)
{
    auto result = std::make_shared<ShaderFacts>();
    for (const auto &a : p.assets)
    {
        if (a.type != "shdr" && a.type != "shds")
            continue;
        auto &fact = result->assets[&a];
        if (p.storage_encoding == patch_table_only)
        {
            fact.decode_error = a.blocker;
            continue;
        }
        std::optional<Shader> shader;
        try
        {
            if (a.type == "shds")
                fact.set = decode_set(p, a);
            else
                fact.stage = (shader = decode(p, a))->stage;
        }
        catch (const std::exception &e)
        {
            fact.decode_error = e.what();
        }
        if (shader)
            try
            {
                const auto bytes = body(p, *shader);
                fact.body = {sha256_hex(bytes), bytes.size()};
            }
            catch (const std::exception &e)
            {
                fact.body_error = e.what();
            }
    }
    return result;
}
void refresh_shader_eligibility(std::span<Package> loaded, std::span<const std::shared_ptr<const ShaderFacts>> facts)
{
    const std::span<const Package> context = loaded;
    const auto index = index_providers(context);
    using Payload = std::pair<std::string, U>;
    const auto known = [&](const Package &p, const Asset &a) -> const ShaderFacts::Fact & {
        const auto &fact = facts[std::size_t(&p - context.data())]->assets.at(&a);
        if (!fact.decode_error.empty())
            throw Error(fact.decode_error);
        return fact;
    };
    map::map_parallel_for(loaded.size(), {}, [&](std::size_t i) {
        for (auto &a : loaded[i].assets)
        {
            if (a.type != "shds") // a shader's own check never looks outside its package
                continue;
            a.blocker.clear();
            try
            {
                const auto &set = known(loaded[i], a).set;
                if (!set.vertex || !set.pixel)
                    throw Error("MSW shader set requires both vertex and pixel GUIDs");
                if (set.counts_known)
                {
                    const auto stage = [&](U guid, unsigned wanted) {
                        return stage_variants<Payload>(context, loaded[i], guid, &index,
                                                       [&](const Package &p, const Asset &shader) {
                                                           require_shader(shader);
                                                           const auto &fact = known(p, shader);
                                                           require_stage(fact.stage, wanted);
                                                           if (!fact.body_error.empty())
                                                               throw Error(fact.body_error);
                                                           return fact.body;
                                                       });
                    };
                    const auto pixels = stage(set.pixel, 0), vertices = stage(set.vertex, 1);
                    stage_pairs(pixels, vertices, [](const Payload &body) { return body.second; }, [](auto &&...) {});
                }
            }
            catch (const std::exception &e)
            {
                a.blocker = e.what();
            }
            a.native_export = a.blocker.empty();
        }
    });
}
void refresh_shader_eligibility(std::span<Package> loaded)
{
    const std::span<const Package> context = loaded;
    // One GUID index for every set's stage lookup instead of a scan of all
    // loaded assets per set; each shader is then probed on its own worker.
    const auto index = index_providers(context);
    std::vector<std::pair<const Package *, Asset *>> shaders;
    for (auto &p : loaded)
        for (auto &a : p.assets)
            if (a.type == "shdr" || a.type == "shds")
                shaders.emplace_back(&p, &a);
    std::vector<std::string> blockers(shaders.size());
    map::map_parallel_for(shaders.size(), {}, [&](std::size_t i) {
        const auto &[p, a] = shaders[i];
        try
        {
            check_shader(context, *p, *a, &index);
        }
        catch (const std::exception &e)
        {
            blockers[i] = e.what();
        }
    });
    for (std::size_t i = 0; i < shaders.size(); ++i)
    {
        shaders[i].second->blocker = std::move(blockers[i]);
        shaders[i].second->native_export = shaders[i].second->blocker.empty();
    }
}
}
