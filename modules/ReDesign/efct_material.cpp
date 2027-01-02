#include "engine/efct_material.hpp"
#include "formats/efct.hpp"
#include "engine/texture_gpu.hpp"
#include "engine/efct_material_gpu.hpp"
#include "formats/material.hpp"
#include <engine/core/render/preview/particle_draw.h>
#include <modules/ReDesign/core/render/preview/sprite_material_contract.h>
#include <modules/ReDesign/core/render/preview/sprite_modern_contract.h>
#include <engine/core/render/preview/trail_material_contract.h>
#include <modules/ReDesign/core/render/preview/trail_vertex_contract.h>
#include <d3d11shader.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <cmath>
#include <array>
#include <cstring>
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
#include "efct_material_reflection.inc"
inline void ValidateRefractionConstants(std::span<const uint8_t> pixel, std::span<const uint8_t> material)
{
    if (material.size() != 192 || !material.data())
        throw std::runtime_error("Native refraction requires complete 192-byte constants");
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(D3DReflect(pixel.data(), pixel.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
        !reflection)
        throw std::runtime_error("Native refraction reflection unavailable");
    auto *cb = reflection->GetConstantBufferByName("CBufRefractStatic");
    D3D11_SHADER_BUFFER_DESC bd{};
    if (!cb || FAILED(cb->GetDesc(&bd)) || bd.Size != 192)
        throw std::runtime_error("Unknown native refraction constant schema");
    for (auto [name, offset, columns] : {std::tuple{"c_refractTint", 48u, 3u}, std::tuple{"c_refractScale", 60u, 1u}})
    {
        auto *v = cb->GetVariableByName(name);
        D3D11_SHADER_VARIABLE_DESC d{};
        D3D11_SHADER_TYPE_DESC t{};
        if (!v || FAILED(v->GetDesc(&d)) || !v->GetType() || FAILED(v->GetType()->GetDesc(&t)) ||
            d.StartOffset != offset || d.Size != columns * 4 || t.Type != D3D_SVT_FLOAT || t.Rows != 1 ||
            t.Columns != columns || t.Elements || t.Members || !(d.uFlags & D3D_SVF_USED))
            throw std::runtime_error("Unknown native refraction parameter schema");
        for (uint32_t lane = 0; lane < columns; ++lane)
        {
            float f;
            memcpy(&f, static_cast<const uint8_t *>(material.data()) + offset + lane * 4, 4);
            if (!std::isfinite(f))
                throw std::runtime_error("Nonfinite native refraction parameter");
        }
    }
}

struct Located
{
    const Package *package = nullptr;
    const Asset *asset = nullptr;
};
Range pointer(const Package &p, uint64_t at, uint64_t count)
{
    auto v = p.view();
    auto page = v.u32(at), off = v.u32(at + 4);
    if (page >= p.segments.size())
        throw Error("EFCT material pointer page out of range");
    auto s = p.segments[page];
    if (off > s.size || count > s.size - off)
        throw Error("EFCT material pointer range exceeds page");
    v.require(s.file_offset + off, count);
    return {s.file_offset + off, count};
}
std::string normalize(std::string value)
{
    return material_asset_key(value);
}
Bytes shader_code(Located where, unsigned stage)
{
    const auto &p = *where.package;
    const auto &a = *where.asset;
    if (a.type != "shdr" || a.version != 12 || a.header.size != 32)
        throw Error("EFCT requires S3 SHDR v12");
    // Original shader exporter authenticates every permutation/reference/DXBC extent.
    (void)export_shader(p, a);
    auto v = p.view();
    if (v.u8(a.header.offset + 8) != stage)
        throw Error("EFCT shader stage mismatch");
    auto at = a.data.offset;
    auto stride = stage == 1 ? 24u : 16u;
    std::vector<uint64_t> visited;
    while (true)
    {
        if (std::find(visited.begin(), visited.end(), at) != visited.end())
            throw Error("EFCT shader reference cycle");
        visited.push_back(at);
        auto n = v.u32(at + 8);
        if (n <= 0x7fffffff)
        {
            if (!n)
                throw Error("EFCT default shader permutation empty");
            auto r = pointer(p, at, n);
            auto bytes = v.slice(r.offset, r.size).bytes;
            return Bytes(bytes.begin(), bytes.end());
        }
        at = a.data.offset + uint64_t(UINT32_MAX - n) * stride;
    }
}
unsigned semantic_slot(std::span<const uint8_t> code, const char *semantic, bool optional = false)
{
    ComPtr<ID3D11ShaderReflection> r;
    if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(r.GetAddressOf()))))
        throw Error("EFCT pixel reflection failed");
    D3D11_SHADER_INPUT_BIND_DESC d{};
    if (FAILED(r->GetResourceBindingDescByName(semantic, &d)))
    {
        if (optional)
            return UINT_MAX;
        throw Error(std::string("EFCT texture semantic absent: ") + semantic);
    }
    if (d.Type != D3D_SIT_TEXTURE || d.BindCount != 1 ||
        (d.Dimension != D3D_SRV_DIMENSION_TEXTURE2D && d.Dimension != D3D_SRV_DIMENSION_TEXTURE2DARRAY))
        throw Error("EFCT unsupported texture resource shape");
    return d.BindPoint;
}
// RUT's own ports of Titanfall 2 sprite cards name the same textures more briefly.
const char *albedo_semantic(std::span<const uint8_t> pixel)
{
    return semantic_slot(pixel, "albedoTexture", true) == UINT_MAX && semantic_slot(pixel, "albedo", true) != UINT_MAX
               ? "albedo"
               : "albedoTexture";
}
const char *ramp_semantic(std::span<const uint8_t> pixel)
{
    return semantic_slot(pixel, "colorRampTexture", true) == UINT_MAX ? "colorRamp" : "colorRampTexture";
}
// How the shader samples its albedo: the number of channels it takes, and whether no other sheet is drawn with it.
struct AlbedoUse
{
    unsigned channels = 1;
    bool alone = true;
};
AlbedoUse albedo_use(std::span<const uint8_t> pixel, unsigned slot)
{
    ComPtr<ID3DBlob> text;
    if (FAILED(D3DDisassemble(pixel.data(), pixel.size(), 0, nullptr, &text)))
        throw Error("EFCT pixel disassembly failed");
    const std::string_view all(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize());
    const std::string source = ", t" + std::to_string(slot) + ".";
    AlbedoUse out;
    for (std::size_t at = 0; at < all.size();)
    {
        const auto end = std::min(all.find('\n', at), all.size());
        const auto line = all.substr(at, end - at);
        at = end + 1;
        // sample_indexable(texture2darray)(float,float,float,float) r1.xyz, r0.zwxz, t0.xywz, s1
        const auto comma = line.find(", ");
        if (line.find("sample_") == line.npos || comma == line.npos)
            continue;
        if (line.find(source) == line.npos)
        {
            out.alone = out.alone && line.find("texture2darray") == line.npos;
            continue;
        }
        if (const auto dot = line.rfind('.', comma); dot != line.npos)
            out.channels = std::max(out.channels, unsigned(comma - dot - 1));
    }
    return out;
}
bool array_semantic(std::span<const uint8_t> code, const char *name)
{
    ComPtr<ID3D11ShaderReflection> r;
    D3D11_SHADER_INPUT_BIND_DESC d{};
    if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(r.GetAddressOf()))) ||
        FAILED(r->GetResourceBindingDescByName(name, &d)))
        throw Error("EFCT missing reflected texture");
    return d.Dimension == D3D_SRV_DIMENSION_TEXTURE2DARRAY;
}
}

EfctSheetData::Sheet inspect_efct_sheet(const Package &p, const Asset &a, unsigned arraySlices)
{
    if (p.format != "rpak" || a.type != "txan" || a.version != 1 || a.header.size != 24)
        throw Error("EFCT requires TXAN v1/header24");
    auto v = p.view();
    v.require(a.header.offset, 24);
    auto h = a.header.offset;
    auto count = v.u32(h + 16);
    if (!count)
        throw Error("EFCT TXAN has no sequences");
    auto descriptors = pointer(p, h, uint64_t(count) * 12);
    auto descriptorbytes = v.slice(descriptors.offset, descriptors.size).bytes;
    auto slotcount = EfctSheetData::SlotExtent(descriptorbytes, count);
    // Four shipped TXANs (electric_arc_anim, exp_burst, sparks, flash_core) store a slot table
    // shorter than the last sequence needs; the engine reads the following page bytes unchecked.
    // Read the same bytes while they stay inside the page; past the page end, repeat the last
    // readable slot (the engine would read unrelated memory) and record the count.
    auto page = v.u32(h + 8), off = v.u32(h + 12);
    if (page >= p.segments.size())
        throw Error("EFCT material pointer page out of range");
    const auto &segment = p.segments[page];
    if (off >= segment.size)
        throw Error("EFCT material pointer range exceeds page");
    const uint64_t readable = std::min<uint64_t>(slotcount, segment.size - off);
    auto table = pointer(p, h + 8, readable);
    auto stored = v.slice(table.offset, table.size).bytes;
    std::vector<uint8_t> slots(stored.begin(), stored.end());
    const uint32_t clamped = uint32_t(slotcount - readable);
    if (clamped)
    {
        if (slots.empty())
            throw Error("EFCT TXAN slot table starts at its page end");
        slots.resize(slotcount, slots.back());
    }
    auto sheet = EfctSheetData::Decode(descriptorbytes, count, slots, arraySlices);
    sheet.clampedTailSlots = clamped;
    return sheet;
}

struct EfctMaterialBinding::Impl
{
    GpuTexture texture, ramp;
    EfctPreviewDraw::SnapshotBatch values;
    EfctMaterialFacade facade;
    std::string authored_reference;
    EfctMaterialKind kind{};
};
const EfctMaterialFacade &EfctMaterialBinding::facade() const
{
    if (!*this)
        throw Error(blocker.empty() ? "EFCT material unavailable" : blocker);
    return implementation->facade;
}
bool EfctMaterialBinding::matches_reference(std::string_view reference, EfctMaterialKind kind) const
{
    if (!*this || reference.empty() || kind != implementation->kind)
        return false;
    const auto family =
        kind == EfctMaterialKind::Trail ? EfctPreviewDraw::Family::Trail : EfctPreviewDraw::Family::Sprite;
    if (implementation->values.family != family ||
        implementation->authored_reference != normalize(std::string(reference)))
        return false;
    auto native = normalize(name);
    const std::string_view suffix = kind == EfctMaterialKind::Trail ? "_ptcs" : "_ptcu";
    if (!native.ends_with(suffix))
        return false;
    native.resize(native.size() - suffix.size());
    return native == implementation->authored_reference;
}
void EfctMaterialBinding::bind(EfctPreviewDraw::SnapshotBatch &batch) const
{
    if (!*this)
        throw Error(blocker.empty() ? "EFCT material binding unavailable" : blocker);
    const auto &v = implementation->values;
    batch.refraction = implementation->facade.refraction;
    batch.rgbaTexture = implementation->texture.view;
    batch.colorRamp = implementation->ramp.view;
    batch.rampChannels = implementation->facade.rampChannels;
    batch.blend = v.blend;
    batch.family = v.family;
    batch.modernSprite = v.modernSprite;
    batch.uvAffine = v.uvAffine;
    batch.trailDepthFeatherUsed = v.trailDepthFeatherUsed;
    batch.trailTargetAlphaMaxRgb = v.trailTargetAlphaMaxRgb;
    batch.trailAdditiveBlendWeight = v.trailAdditiveBlendWeight;
    batch.spriteNativeErosion = v.spriteNativeErosion;
    batch.spriteNativePixelProgram = v.spriteNativePixelProgram;
    batch.spriteTargetAlphaMaxRgb = v.spriteTargetAlphaMaxRgb;
    batch.spriteDepthFeatherUsed = v.spriteDepthFeatherUsed;
    batch.spriteAdditiveBlendWeight = v.spriteAdditiveBlendWeight;
    batch.overbrightFactor = v.overbrightFactor;
    batch.alphaTestRef = v.alphaTestRef;
    batch.depthFeatherScale = v.depthFeatherScale;
}
struct EfctMaterialLibrary::Impl
{
    ComPtr<ID3D11Device> device;
    std::map<uint64_t, std::vector<Located>> guids;
    std::map<std::pair<std::string, EfctMaterialKind>, std::vector<Located>> names;
    std::map<std::pair<std::string, EfctMaterialKind>, EfctMaterialBinding> cache;
    std::map<std::pair<uint64_t, bool>, GpuTexture> textures;
    std::mutex mutex;
    const Package *base = nullptr; // first loaded package: Located package index = package - base
    Located find(uint64_t guid, const char *type)
    {
        auto it = guids.find(guid);
        if (it == guids.end() || it->second.empty())
            throw Error(std::string("EFCT dependency not loaded: ") + type + " 0x" + hex64(guid));
        // Copies of one GUID in several loaded packages are one asset: the shared canonical copy.
        auto item = it->second.front();
        for (const auto &l : it->second)
            if (package_supersedes(*l.package, std::size_t(l.package - base), *item.package,
                                   std::size_t(item.package - base)))
                item = l;
        if (item.asset->type != type)
            throw Error("EFCT dependency has wrong asset type");
        return item;
    }
};
namespace
{
// Sheet particle materials: MATL v15/header256 of render type 8 (sprite, name
// ends _ptcu) or 9 (trail, _ptcs), reported by package/asset index with the
// normalized base name. Shared by the library and the CPU span lookup.
template <class Visit> void for_each_particle_material(std::span<const Package> packages, Visit &&visit)
{
    for (std::size_t pi = 0; pi < packages.size(); ++pi)
    {
        const auto &p = packages[pi];
        for (std::size_t ai = 0; ai < p.assets.size(); ++ai)
        {
            const auto &a = p.assets[ai];
            if (a.type != "matl" || a.version != 15 || a.header.size != 256)
                continue;
            try
            {
                const auto type = p.view().u8(a.header.offset + 242);
                if (type != 8 && type != 9)
                    continue;
                auto name = normalize(material_name(p, a));
                if (!name.ends_with(type == 8 ? "_ptcu" : "_ptcs"))
                    continue;
                name.resize(name.size() - 5);
                visit(pi, ai, std::move(name), type == 9);
            }
            catch (const Error &)
            {
            }
        }
    }
}
// One GUID is one asset, so copies of a material in several loaded paks are not ambiguous:
// the list keeps the shared canonical copy (package_supersedes). Different GUIDs stay ambiguous.
template <class List, class Item, class Guid, class Supersedes>
void add_unique(List &list, Item item, Guid &&guid_of, Supersedes &&supersedes)
{
    const auto guid = guid_of(item);
    auto found = std::find_if(list.begin(), list.end(), [&](const auto &l) { return guid_of(l) == guid; });
    if (found == list.end())
        list.push_back(item);
    else if (supersedes(item, *found))
        *found = item;
}
}
EfctMaterialLibrary::EfctMaterialLibrary(std::span<const Package> packages, ID3D11Device *device)
    : implementation(std::make_shared<Impl>())
{
    if (!device)
        throw Error("EFCT material library requires device");
    implementation->device = device;
    implementation->base = packages.data();
    for (const auto &p : packages)
        for (const auto &a : p.assets)
            if (!a.part)
                implementation->guids[a.guid].push_back({&p, &a});
    for_each_particle_material(packages, [&](std::size_t pi, std::size_t ai, std::string name, bool trail) {
        const Located item{&packages[pi], &packages[pi].assets[ai]};
        add_unique(implementation->names[{std::move(name), trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite}],
                   item, [](const Located &l) { return l.asset->guid; },
                   [&](const Located &a, const Located &b) {
                       return package_supersedes(*a.package, std::size_t(a.package - packages.data()), *b.package,
                                                 std::size_t(b.package - packages.data()));
                   });
    });
}
namespace
{
// Name and TXAN lookup for efct_material_sequence_spans, built once per loaded
// package set instead of decoding every MATL name for every effect element.
struct SheetIndex
{
    using Ref = LoadedGuidIndex::Ref; // package, asset
    std::shared_ptr<const LoadedGuidIndex> loaded;
    std::map<std::string, std::array<std::vector<Ref>, 2>, std::less<>> names; // [0] sprite, [1] trail
};
std::shared_ptr<const SheetIndex> sheet_index(std::span<const Package> packages)
{
    static std::mutex mutex;
    static std::shared_ptr<const SheetIndex> last;
    std::lock_guard lock(mutex);
    if (last && last->loaded->matches(packages))
        return last;
    auto index = std::make_shared<SheetIndex>();
    index->loaded = loaded_guid_index(packages);
    for_each_particle_material(packages, [&](std::size_t pi, std::size_t ai, std::string name, bool trail) {
        add_unique(index->names[std::move(name)][trail ? 1 : 0], SheetIndex::Ref{pi, ai},
                   [&](const SheetIndex::Ref &r) { return packages[r.first].assets[r.second].guid; },
                   [&](const SheetIndex::Ref &a, const SheetIndex::Ref &b) {
                       return package_supersedes(packages[a.first], a.first, packages[b.first], b.first);
                   });
    });
    // A package without storage cannot be recognised again; do not keep its index.
    const bool reusable =
        std::all_of(packages.begin(), packages.end(), [](const Package &p) { return bool(p.storage); });
    if (reusable)
        last = index;
    return index;
}
}
std::vector<float> efct_material_sequence_spans(std::span<const Package> packages, std::string_view reference,
                                                bool trail)
{
    // Same authored-reference rule as EfctMaterialLibrary::resolve (MATL v15/header256, unique per
    // name+kind); the element's kind picks the bound material (_ptcs for a trail element, else
    // _ptcu), the other kind is a fallback. The sheet is that MATL's +0xF8 TXAN GUID.
    const auto want = normalize(std::string(reference));
    if (want.empty())
        return {};
    const auto index = sheet_index(packages);
    const auto named = index->names.find(want);
    if (named == index->names.end())
        return {};
    // Preferred kind first, the other kind as fallback.
    for (const auto *list : {&named->second[trail ? 1 : 0], &named->second[trail ? 0 : 1]})
    {
        if (list->size() > 1)
            return {};
        if (list->empty())
            continue;
        const auto &p = packages[list->front().first];
        const auto &a = p.assets[list->front().second];
        try
        {
            const auto animation = p.view().u64(a.header.offset + 248);
            if (!animation)
                return {};
            // Copies of one TXAN GUID across paks are byte-identical (txan RE 2026-12-12): use the first.
            const Package *tp = nullptr;
            const Asset *ta = nullptr;
            for (const auto &[package, asset] : index->loaded->find(animation))
                if (packages[package].assets[asset].type == "txan")
                {
                    tp = &packages[package];
                    ta = &tp->assets[asset];
                    break;
                }
            if (!ta || tp->format != "rpak" || ta->version != 1 || ta->header.size != 24)
                return {};
            auto v = tp->view();
            v.require(ta->header.offset, 24);
            const auto count = v.u32(ta->header.offset + 16);
            if (!count)
                return {};
            const auto descriptors = pointer(*tp, ta->header.offset, uint64_t(count) * 12);
            const auto bytes = v.slice(descriptors.offset, descriptors.size).bytes;
            std::vector<float> spans;
            spans.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                float span = 0;
                std::memcpy(&span, bytes.data() + size_t(i) * 12 + 4, 4);
                spans.push_back(std::isfinite(span) ? span : 0.f);
            }
            return spans;
        }
        catch (const std::exception &)
        {
            return {};
        }
    }
    return {};
}
std::vector<std::string> efct_material_names(std::span<const Package> packages)
{
    const auto index = sheet_index(packages);
    std::vector<std::string> names;
    names.reserve(index->names.size());
    for (const auto &[name, found] : index->names)
        names.push_back(name);
    return names;
}
std::optional<EfctMaterialPicture> efct_material_picture(std::span<const Package> packages, std::string_view reference,
                                                         bool trail)
{
    const auto want = normalize(std::string(reference));
    if (want.empty())
        return std::nullopt;
    const auto index = sheet_index(packages);
    const auto named = index->names.find(want);
    if (named == index->names.end())
        return std::nullopt;
    const auto find = [&](uint64_t guid, const char *type) -> Located {
        for (const auto &[package, asset] : index->loaded->find(guid))
            if (packages[package].assets[asset].type == type)
                return {&packages[package], &packages[package].assets[asset]};
        throw Error(std::string("EFCT dependency not loaded: ") + type + " 0x" + hex64(guid));
    };
    for (const auto *list : {&named->second[trail ? 1 : 0], &named->second[trail ? 0 : 1]})
    {
        if (list->size() != 1)
            continue;
        try
        {
            const auto &p = packages[list->front().first];
            const auto &a = p.assets[list->front().second];
            const auto v = p.view();
            const auto h = a.header.offset;
            const auto shds = find(v.u64(h + 88), "shds");
            if (shds.asset->version != 11 || shds.asset->header.size != 64)
                continue;
            const auto pixel =
                shader_code(find(shds.package->view().u64(shds.asset->header.offset + 56), "shdr"), 0);
            const auto first = pointer(p, h + 96, 0), last = pointer(p, h + 104, 0);
            if (v.u32(h + 96) != v.u32(h + 104) || last.offset < first.offset)
                continue;
            const auto slots = (last.offset - first.offset) / 8;
            pointer(p, h + 96, slots * 8);
            // The sprite sheet; a refracting material has no sheet, its normal map is the shape it draws.
            for (const char *semantic : {albedo_semantic(pixel), "normalTexture"})
            {
                const auto slot = semantic_slot(pixel, semantic, true);
                if (slot == UINT_MAX || slot >= slots)
                    continue;
                const auto guid = v.u64(first.offset + uint64_t(slot) * 8);
                if (!guid)
                    continue;
                const auto image = find(guid, "txtr");
                return EfctMaterialPicture{std::size_t(image.package - packages.data()),
                                           std::size_t(image.asset - image.package->assets.data()),
                                           semantic == std::string_view("normalTexture")};
            }
        }
        catch (const std::exception &)
        {
        }
    }
    return std::nullopt;
}
EfctMaterialBinding EfctMaterialLibrary::resolve(std::string_view reference, EfctMaterialKind kind)
{
    std::lock_guard lock(implementation->mutex);
    auto key = std::make_pair(normalize(std::string(reference)), kind);
    if (auto it = implementation->cache.find(key); it != implementation->cache.end())
        return it->second;
    EfctMaterialBinding out;
    try
    {
        auto names = implementation->names.find(key);
        if (names == implementation->names.end())
            throw Error("EFCT material reference not found in loaded packages");
        if (names->second.size() != 1)
            throw Error("EFCT authored material reference is ambiguous");
        auto selected = names->second.front();
        const auto &p = *selected.package;
        const auto &a = *selected.asset;
        auto v = p.view();
        auto h = a.header.offset;
        out.material_guid = a.guid;
        out.name = material_name(p, a);
        if (v.u16(h + 240) > 1 && !v.u64(h + 248))
            throw Error("EFCT animation frame count has no TXAN reference");
        auto shds = implementation->find(v.u64(h + 88), "shds");
        if (shds.asset->version != 11 || shds.asset->header.size != 64)
            throw Error("EFCT requires S3 SHDS v11");
        auto sv = shds.package->view();
        auto sh = shds.asset->header.offset;
        auto pixel = shader_code(implementation->find(sv.u64(sh + 56), "shdr"), 0);
        auto vertex = shader_code(implementation->find(sv.u64(sh + 48), "shdr"), 1);
        auto cpu = pointer(p, a.data.offset, v.u32(a.data.offset + 8));
        auto uber = v.slice(cpu.offset, cpu.size).bytes;
        auto value = std::make_shared<EfctMaterialBinding::Impl>();
        value->authored_reference = key.first;
        value->kind = kind;
        auto &b = value->values;
        auto &f = value->facade;
        b.family = kind == EfctMaterialKind::Trail ? EfctPreviewDraw::Family::Trail : EfctPreviewDraw::Family::Sprite;
        auto first = pointer(p, h + 96, 0), last = pointer(p, h + 104, 0);
        if (v.u32(h + 96) != v.u32(h + 104) || last.offset < first.offset || (last.offset - first.offset) % 8)
            throw Error("EFCT texture slot delimiters invalid");
        auto slots = (last.offset - first.offset) / 8;
        pointer(p, h + 96, slots * 8);
        auto load = [&](const char *semantic, bool optional) -> std::pair<GpuTexture, uint64_t> {
            auto slot = semantic_slot(pixel, semantic, optional);
            if (slot == UINT_MAX)
                return {};
            if (slot >= slots)
                throw Error("EFCT texture semantic exceeds MATL handle table");
            auto id = v.u64(first.offset + slot * 8);
            if (!id)
                throw Error("EFCT required texture handle is zero");
            bool array = array_semantic(pixel, semantic);
            auto cachekey = std::make_pair(id, array);
            if (auto cached = implementation->textures.find(cachekey); cached != implementation->textures.end())
                return {cached->second, id};
            auto txtr = implementation->find(id, "txtr");
            auto dds = export_rpak_texture(*txtr.package, *txtr.asset);
            if (dds.files.size() != 1)
                throw Error("EFCT texture export did not yield one DDS");
            if (View{dds.files[0].bytes}.u32(140) > 1 && !array)
                throw Error("EFCT texture array disagrees with reflected Texture2D semantic");
            auto texture = upload_dds(implementation->device.Get(), dds.files[0].bytes, array, true);
            implementation->textures.emplace(cachekey, texture);
            return {texture, id};
        };
        uint32_t blend = v.u32(h + 144);
        auto enabled = (blend >> 1) & 1, src = ((blend >> 2) & 31) + 1, dst = ((blend >> 7) & 31) + 1,
             op = ((blend >> 12) & 7) + 1;
        auto srca = ((blend >> 15) & 31) + 1, dsta = ((blend >> 20) & 31) + 1, opa = ((blend >> 25) & 7) + 1;
        bool alpha = srca == D3D11_BLEND_INV_DEST_ALPHA && dsta == D3D11_BLEND_ONE && opa == D3D11_BLEND_OP_ADD;
        if (kind == EfctMaterialKind::Sprite && uber.size() == 192 &&
            EfctRefraction::PixelProgram(pixel.data(), pixel.size()))
        {
            // Exact authored Alpha native-refraction route; no basic-material fallback.
            if (v.u8(h + 243) != 2 || v.u16(h + 240) || v.u64(h + 248))
                throw Error("Native refraction requires verified legacy MATL v15/frame contract");
            if (v.u8(h + 120) != 2 || v.u8(h + 122) != 29)
                throw Error("Unverified native refraction sampler selectors");
            if (!enabled || src != D3D11_BLEND_SRC_ALPHA || dst != D3D11_BLEND_INV_SRC_ALPHA ||
                op != D3D11_BLEND_OP_ADD || !alpha)
                throw Error("Unknown native refraction color/alpha blend");
            if (v.u16(h + 180) != 0 && v.u16(h + 180) != 7)
                throw Error("Unverified native refraction depth/stencil mode");
            ValidateRefractionConstants(pixel, uber);
            if (semantic_slot(pixel, "normalTexture") != 1 || semantic_slot(pixel, "opacityMultiplyTexture") != 6)
                throw Error("Native refraction texture slots disagree with complete shader");
            auto normal = load("normalTexture", false), opacity = load("opacityMultiplyTexture", false);
            if (normal.first.slices != 1 || opacity.first.slices != 1)
                throw Error("Native refraction requires singleton texture slices");
            value->texture = std::move(normal.first);
            out.texture_guid = normal.second;
            f.refraction = EfctRefraction::Create(implementation->device.Get(), vertex.data(), vertex.size(),
                                                  pixel.data(), pixel.size(), uber.data(), uber.size(),
                                                  value->texture.GetSRV(), opacity.first.GetSRV());
            b.refraction = f.refraction;
        }
        else
        {
            if (!enabled || op != D3D11_BLEND_OP_ADD || src != D3D11_BLEND_ONE ||
                (dst != D3D11_BLEND_ONE && dst != D3D11_BLEND_INV_SRC_ALPHA))
                throw Error("EFCT unsupported authored premultiplied blend equation");
            b.blend = dst == D3D11_BLEND_ONE ? EfctPreviewDraw::Blend::PremultipliedAdd
                                             : EfctPreviewDraw::Blend::PremultipliedOver;
            bool density = false;
            auto constants = ReadSpriteCardConstants(pixel.data(), pixel.size(), uber.data(), uber.size(),
                                                     kind == EfctMaterialKind::Trail);
            if (kind == EfctMaterialKind::Trail)
            {
                std::optional<EfctTrailMaterialContract::Program> program;
                try
                {
                    program = EfctTrailMaterialContract::Validate(pixel.data(), pixel.size());
                }
                catch (const std::runtime_error &)
                {
                }
                if (!alpha)
                    throw Error("EFCT unsupported trail target alpha equation");
                // As with sprites, an unknown complete PS keeps the basic appearance its reflected constants give.
                if (program)
                {
                    if (EfctTrailMaterialContract::Depth(*program) != constants.depthFeatherUsed)
                        throw Error("EFCT trail depth contract mismatch");
                    density = EfctTrailMaterialContract::Density(*program);
                    b.trailTargetAlphaMaxRgb = EfctTrailMaterialContract::MaxRgbAlpha(*program);
                    if (EfctTrailMaterialContract::Uv(*program))
                        b.uvAffine = ReadSpriteUvAffine(pixel.data(), pixel.size(), uber.data(), uber.size());
                }
                b.trailDepthFeatherUsed = constants.depthFeatherUsed;
                b.trailAdditiveBlendWeight = constants.additiveBlendWeight;
                f.nativeTrailTargetAlpha = true;
                f.nativeTrailModeProgram =
                    EfctTrailVertexContract::NeutralWidths(vertex.data(), vertex.size(), uber.data(), uber.size());
                f.nativeTrailModernRoute =
                    v.u8(h + 243) == 4; // same route byte as the modern sprite packer (render context bit 0)
                // The established layer gate requires this proof only for modern trail modes.
                out.native_pixel_program = program.has_value();
            }
            else
            {
                std::optional<EfctSpriteMaterialContract::Program> program;
                try
                {
                    program = EfctSpriteMaterialContract::Validate(pixel.data(), pixel.size());
                }
                catch (const std::runtime_error &)
                {
                }
                if (program)
                {
                    if (EfctSpriteMaterialContract::Depth(*program) != constants.depthFeatherUsed)
                        throw Error("EFCT sprite depth contract mismatch");
                    density = EfctSpriteMaterialContract::Density(*program);
                    b.spriteTargetAlphaMaxRgb = EfctSpriteMaterialContract::MaxRgbAlpha(*program);
                    b.spriteNativeErosion = b.spriteNativePixelProgram = alpha;
                    out.native_pixel_program = alpha;
                    if (EfctSpriteMaterialContract::Weight(*program))
                    {
                        constants = ReadSpriteCardConstants(pixel.data(), pixel.size(), uber.data(), uber.size(), true);
                        b.spriteAdditiveBlendWeight = constants.additiveBlendWeight;
                    }
                }
                // Unknown complete PS retains only the historical basic legacy appearance route.
                // Modern geometry and erosion still require the exact complete-program flags.
                b.spriteDepthFeatherUsed = constants.depthFeatherUsed;
                out.modern_sprite = v.u8(h + 243) == 4;
                if (out.modern_sprite)
                {
                    try
                    {
                        b.modernSprite = ReadModernSpriteParams(vertex.data(), vertex.size(), uber.data(), uber.size());
                    }
                    catch (const std::runtime_error &)
                    {
                    }
                }
            }
            b.overbrightFactor = constants.overbrightFactor;
            b.alphaTestRef = constants.alphaTestRef;
            b.depthFeatherScale = constants.depthFeatherScale;
            out.depth_feather_used = constants.depthFeatherUsed;
            auto albedo = load(albedo_semantic(pixel), false);
            value->texture = std::move(albedo.first);
            out.texture_guid = albedo.second;
            auto ramp = load(ramp_semantic(pixel), true);
            value->ramp = std::move(ramp.first);
            // The original basic adapter authenticates reflected ramp semantics even when no complete modern PS
            // contract is available.
            if (!out.native_pixel_program)
                density = bool(value->ramp.view);
            if (!out.native_pixel_program)
            {
                const auto use = albedo_use(pixel, semantic_slot(pixel, albedo_semantic(pixel)));
                f.rampChannels = use.channels;
                if (!b.uvAffine && use.alone)
                    try
                    {
                        b.uvAffine = ReadSpriteUvAffine(pixel.data(), pixel.size(), uber.data(), uber.size());
                    }
                    catch (const std::runtime_error &)
                    {
                        // this shader does not move its texture
                    }
            }
            if (density != (value->ramp.view != nullptr))
                throw Error("EFCT density/ramp shader contract mismatch");
            f.arraySlices = value->texture.slices;
            if (v.u16(h + 240) > f.arraySlices)
                throw Error("EFCT material frame count exceeds albedo array slices");
            auto animation = v.u64(h + 248);
            if (f.arraySlices > 1 && !animation)
                throw Error("EFCT albedo array has no TXAN sequence table");
            if (animation)
            {
                auto sheet = implementation->find(animation, "txan");
                f.sheet = inspect_efct_sheet(*sheet.package, *sheet.asset, f.arraySlices);
            }
        }
        f.texture = std::make_shared<GpuTexture>(value->texture);
        if (value->ramp.view)
            f.rampTexture = std::make_shared<GpuTexture>(value->ramp);
        f.depthFeatherUsed = out.depth_feather_used;
        f.modernSpriteBackend = out.modern_sprite;
        f.nativeSpriteErosion = b.spriteNativeErosion;
        f.nativeSpritePixelProgram = b.spriteNativePixelProgram;
        f.spriteTargetAlphaMaxRgb = b.spriteTargetAlphaMaxRgb;
        f.trailTargetAlphaMaxRgb = b.trailTargetAlphaMaxRgb;
        f.additive = b.blend == EfctPreviewDraw::Blend::PremultipliedAdd;
        f.overbrightFactor = b.overbrightFactor;
        f.alphaTestRef = b.alphaTestRef;
        f.depthFeatherScale = b.depthFeatherScale;
        f.additiveBlendWeight =
            kind == EfctMaterialKind::Trail ? b.trailAdditiveBlendWeight : b.spriteAdditiveBlendWeight;
        f.modernSpriteParams = b.modernSprite;
        f.uvAffine = b.uvAffine;
        f.hardwareDepthEnabled = (v.u16(h + 180) & 0x1) != 0;
        f.hardwareDepthWrite = (v.u16(h + 180) & 0x10) != 0;
        out.implementation = std::move(value);
    }
    catch (const std::exception &e)
    {
        out.implementation.reset();
        out.blocker = e.what();
    }
    implementation->cache[key] = out;
    return out;
}
}

namespace rsr
{
void ValidateModernSpriteMaterial(const EfctMaterialFacade &m, bool modern, bool erosion)
{
    if (!modern && !erosion)
        return;
    if (!m || !modern || !m.modernSpriteBackend || !m.modernSpriteParams || !m.nativeSpritePixelProgram ||
        (erosion && !m.nativeSpriteErosion))
        throw Error("EFCT modern sprite geometry lacks complete material contracts");
}
void ValidateTrailRendererMaterial(const EfctMaterialFacade &m, const EfctTrailRenderer::Config &cfg)
{
    if (EfctTrailGeometry::ModernParameters(cfg.geometry) &&
        (!m || !m.nativeTrailTargetAlpha || !m.nativeTrailModeProgram))
        throw Error("EFCT trail modes lack complete material contracts");
}
}
