// Model skins that ship as a flat placeholder colour -> the finished material of that colour, or textured variants made
// from the model's own albedo
// (see map_skin_variants.hpp). Included by map_terrain_blend.cpp: uses its shader reflection helper.
namespace rsr::map
{
namespace
{
using Lab = std::array<double, 3>; // OKLab L, a, b
double srgb_decode(double x) { return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); }
double srgb_encode(double x) { return x <= 0.0031308 ? x * 12.92 : 1.055 * std::pow(x, 1 / 2.4) - 0.055; }
Lab to_lab(std::uint32_t texel, bool srgb)
{
    std::array<double, 3> c{};
    for (unsigned i = 0; i < 3; ++i)
    {
        c[i] = double((texel >> (8 * i)) & 0xff) / 255;
        if (srgb)
            c[i] = srgb_decode(c[i]);
    }
    const double l = std::cbrt(0.4122214708 * c[0] + 0.5363325363 * c[1] + 0.0514459929 * c[2]),
                 m = std::cbrt(0.2119034982 * c[0] + 0.6806995451 * c[1] + 0.1073969566 * c[2]),
                 s = std::cbrt(0.0883024619 * c[0] + 0.2817188376 * c[1] + 0.6299787005 * c[2]);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}
std::array<double, 3> lab_to_linear(const Lab &v)
{
    const double l = v[0] + 0.3963377774 * v[1] + 0.2158037573 * v[2],
                 m = v[0] - 0.1055613458 * v[1] - 0.0638541728 * v[2],
                 s = v[0] - 0.0894841775 * v[1] - 1.2914855480 * v[2];
    const double l3 = l * l * l, m3 = m * m * m, s3 = s * s * s;
    return {4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3,
            -1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3,
            -0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3};
}
// 8-bit RGB of an OKLab colour; one outside the displayable range keeps lightness and hue and loses chroma.
std::uint32_t from_lab(const Lab &v, bool srgb)
{
    auto at = [&](double k) { return lab_to_linear({v[0], v[1] * k, v[2] * k}); };
    auto shows = [](const std::array<double, 3> &c) {
        return std::all_of(c.begin(), c.end(), [](double x) { return x >= -1e-6 && x <= 1 + 1e-6; });
    };
    auto c = at(1);
    if (!shows(c))
    {
        double low = 0, high = 1;
        while (high - low > 1.0 / 1024) // finer than one 8-bit step
        {
            const double k = (low + high) / 2;
            (shows(at(k)) ? low : high) = k;
        }
        c = at(low);
    }
    std::uint32_t out = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        const double x = std::clamp(c[i], 0.0, 1.0);
        out |= std::uint32_t(std::lround((srgb ? srgb_encode(x) : x) * 255)) << (8 * i);
    }
    return out;
}
double saturation(const Lab &v) { return v[0] > 0 ? std::hypot(v[1], v[2]) / v[0] : 0; }
std::uint32_t texel_at(const rsr::ui::RgbaImage &image, std::size_t i)
{
    const auto *p = image.rgba.data() + i * 4;
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16;
}
// Which texels of an albedo are paint, read from the texture itself: its saturation histogram split into 3 classes
// (neutral, worn or tinted, painted) at the 2 thresholds with the largest between-class variance, and the mean hue
// of the painted class.
struct PaintSplit
{
    bool found{};
    double painted{};             // saturation from which a texel is in the painted class
    double low{}, high{};         // recolour weight 0 .. 1
    std::array<double, 2> hue{};  // unit a, b
};
PaintSplit split_paint(const std::unordered_map<std::uint32_t, std::size_t> &colours, bool srgb)
{
    PaintSplit out;
    constexpr std::size_t bins = 256; // one per 8-bit source step
    std::vector<std::pair<Lab, double>> rows;
    double top = 0;
    for (const auto &[texel, count] : colours)
    {
        const auto v = to_lab(texel, srgb);
        rows.push_back({v, v[0] * double(count)}); // weighted by lightness: near-black texels show no colour
        top = std::max(top, saturation(v));
    }
    if (!(top > 0))
        return out;
    std::array<double, bins + 1> mass{}, moment{};
    for (const auto &[v, weight] : rows)
        mass[std::min(bins - 1, std::size_t(saturation(v) / top * bins)) + 1] += weight;
    for (std::size_t i = 1; i <= bins; ++i)
    {
        moment[i] = moment[i - 1] + (double(i) - 0.5) * mass[i];
        mass[i] += mass[i - 1];
    }
    auto mean = [&](std::size_t a, std::size_t b) { return (moment[b] - moment[a]) / (mass[b] - mass[a]); };
    auto score = [&](std::size_t a, std::size_t b) { return (moment[b] - moment[a]) * mean(a, b); };
    double best = -1;
    std::size_t first = 0, second = 0;
    for (std::size_t a = 1; a < bins; ++a)
        for (std::size_t b = a + 1; b < bins; ++b)
        {
            if (!(mass[a] > 0 && mass[b] > mass[a] && mass[bins] > mass[b]))
                continue;
            if (const double s = score(0, a) + score(a, b) + score(b, bins); s > best)
            {
                best = s;
                first = a;
                second = b;
            }
        }
    if (best < 0)
        return out;
    const double step = top / bins;
    out.painted = double(second) * step;
    out.low = (mean(0, first) + double(first)) / 2 * step;
    out.high = (double(first) + mean(first, second)) / 2 * step;
    for (const auto &[v, weight] : rows)
        if (saturation(v) >= out.painted)
            for (unsigned i = 0; i < 2; ++i)
                out.hue[i] += v[i + 1] * (v[0] > 0 ? weight / v[0] : 0);
    const double length = std::hypot(out.hue[0], out.hue[1]);
    if (!(length > 0) || !(out.high > out.low))
        return out;
    out.hue = {out.hue[0] / length, out.hue[1] / length};
    out.found = true;
    return out;
}
// Paint takes the target hue and keeps its lightness and chroma, so wear, dirt and shading stay as authored.
std::uint32_t repaint(std::uint32_t texel, const PaintSplit &paint, const std::array<double, 2> &target, bool srgb)
{
    const auto v = to_lab(texel, srgb);
    const double chroma = std::hypot(v[1], v[2]);
    if (!(chroma > 0))
        return texel;
    const double facing = (v[1] * paint.hue[0] + v[2] * paint.hue[1]) / chroma; // 1 = the paint's own hue
    const double weight = std::clamp((saturation(v) - paint.low) / (paint.high - paint.low), 0.0, 1.0) *
                          std::clamp(2 * facing, 0.0, 1.0);
    if (!(weight > 0))
        return texel;
    return from_lab({v[0], v[1] * (1 - weight) + target[0] * chroma * weight,
                     v[2] * (1 - weight) + target[1] * chroma * weight},
                    srgb);
}
} // namespace

bool synthesize_skin_variants(std::span<const Package> loaded, std::string_view map_name,
                              std::span<const ModelSkinUse> uses, SkinVariantSynthesis &out, std::string &error,
                              const std::atomic_bool *cancel)
{
    error.clear();
    out = {};
    try
    {
        if (uses.empty())
            return true;
        // Every texture below is decoded on this thread: 1 GPU decoder for all of them, not a D3D device per decode.
        const rsr::ui::TextureDecodeSession decoder;
        const auto index = loaded_guid_index(loaded);
        auto cancelled = [&] {
            if (cancel && cancel->load())
                throw Error("Skin variant generation cancelled");
        };
        auto find = [&](std::uint64_t guid, std::string_view type) -> std::optional<LoadedGuidIndex::Ref> {
            const auto refs = index->find(guid);
            const auto chosen = canonical_provider(loaded, refs);
            if (!guid || chosen == SIZE_MAX || loaded[refs[chosen].first].assets[refs[chosen].second].type != type)
                return std::nullopt;
            return refs[chosen];
        };
        auto material = [&](std::uint64_t guid) -> std::optional<MaterialPreviewInfo> {
            const auto at = find(guid, "matl");
            if (!at)
                return std::nullopt;
            return material_preview_info(loaded, loaded[at->first], loaded[at->first].assets[at->second]);
        };
        // Every loaded copy of a material. Packages of different game builds hold the same material with another
        // constant layout, so constants are only compared or taken between copies that share one.
        auto copies = [&](std::uint64_t guid) {
            std::vector<MaterialPreviewInfo> found;
            for (const auto &[package, asset] : index->find(guid))
                if (loaded[package].assets[asset].type == "matl")
                    found.push_back(material_preview_info(loaded, loaded[package], loaded[package].assets[asset]));
            return found;
        };
        auto same_constants = [&](std::uint64_t a, std::uint64_t b) {
            const auto others = copies(b);
            for (const auto &one : copies(a))
                for (const auto &other : others)
                    if (one.shader_set == other.shader_set && one.uber == other.uber)
                        return true;
            return false;
        };
        std::map<std::pair<std::size_t, std::uint64_t>, Reflection> reflections;
        auto albedo_slot = [&](std::uint64_t guid, const MaterialPreviewInfo &info) -> std::optional<unsigned> {
            const auto at = find(guid, "matl");
            if (!info.shader_set || !at)
                return std::nullopt;
            const std::pair key{at->first, info.shader_set};
            auto it = reflections.find(key);
            if (it == reflections.end())
                it = reflections.emplace(key, reflect(loaded, info.shader_set, &loaded[at->first])).first;
            const auto slot = it->second.textures.find("albedoTexture");
            if (slot == it->second.textures.end() || slot->second >= info.textures.size())
                return std::nullopt;
            return slot->second;
        };
        auto source = [&](std::uint64_t guid) {
            const auto at = find(guid, "txtr");
            if (!at)
                throw Error("texture 0x" + hex64(guid) + " is not in the loaded packages");
            auto exported = export_rpak_texture(loaded[at->first], loaded[at->first].assets[at->second]);
            rsr::ui::ThumbSource s;
            s.dds = std::make_shared<const std::vector<std::uint8_t>>(std::move(exported.files.at(0).bytes));
            return s;
        };
        // The one colour of a texture whose texels are all equal.
        std::unordered_map<std::uint64_t, std::optional<Lab>> flats;
        auto flat = [&](std::uint64_t guid) -> const std::optional<Lab> & {
            if (const auto it = flats.find(guid); it != flats.end())
                return it->second;
            const auto s = source(guid);
            const auto info = rsr::ui::texture_source_info(s);
            std::optional<Lab> colour;
            if (!info.cube && !info.volume && info.layers == 1)
            {
                const auto image = rsr::ui::decode_texture_mip(s, 0);
                const auto count = std::size_t(image.width) * image.height;
                std::size_t i = 1;
                while (i < count && texel_at(image, i) == texel_at(image, 0))
                    ++i;
                if (count && i == count)
                    colour = to_lab(texel_at(image, 0), info.srgb);
            }
            return flats.emplace(guid, colour).first->second;
        };
        // The mean paint hue of an albedo; nothing when it has no paint.
        auto paint_hue = [&](std::uint64_t guid) -> std::optional<std::array<double, 2>> {
            const auto s = source(guid);
            const auto info = rsr::ui::texture_source_info(s);
            if (info.cube || info.volume || info.layers != 1)
                return std::nullopt;
            const auto image = rsr::ui::decode_texture_mip(s, 0);
            std::unordered_map<std::uint32_t, std::size_t> colours;
            for (std::size_t i = 0, count = std::size_t(image.width) * image.height; i < count; ++i)
                ++colours[texel_at(image, i)];
            const auto paint = split_paint(colours, info.srgb);
            return paint.found ? std::optional(paint.hue) : std::nullopt;
        };
        // The finished material a placeholder stands for. No game asset links the two, so every loaded material that is
        // the base with another painted albedo is ranked by how near its paint hue is to the placeholder's. The base
        // competes too: 0 when nothing is nearer than the paint the model already has.
        std::map<std::array<std::uint64_t, 2>, std::uint64_t> finished;
        auto finished_material = [&](std::uint64_t base_guid, const MaterialPreviewInfo &base, unsigned slot,
                                     std::uint64_t placeholder) -> std::uint64_t {
            const std::array<std::uint64_t, 2> key{base_guid, placeholder};
            if (const auto it = finished.find(key); it != finished.end())
                return it->second;
            auto &best = finished[key];
            const auto colour = flat(placeholder);
            const double chroma = colour ? std::hypot((*colour)[1], (*colour)[2]) : 0;
            if (!(chroma > 0))
                return best;
            struct Candidate
            {
                std::uint64_t material{}, albedo{};
            };
            std::vector<std::vector<Candidate>> found(loaded.size());
            ParallelOptions scan;
            scan.cancel = cancel;
            map_parallel_for(loaded.size(), scan, [&](std::size_t p) {
                for (std::size_t a = 0; a < loaded[p].assets.size(); ++a)
                {
                    const auto &asset = loaded[p].assets[a];
                    if (asset.type != "matl" || asset.guid == base_guid)
                        continue;
                    const auto at = find(asset.guid, "matl");
                    if (!at || at->first != p || at->second != a)
                        continue; // the canonical copy is looked at once
                    MaterialPreviewInfo info;
                    try
                    {
                        info = material_preview_info(loaded, loaded[p], asset);
                    }
                    catch (const std::exception &)
                    {
                        continue; // a material this reader does not know is no candidate
                    }
                    if (info.shader_set != base.shader_set || info.textures.size() != base.textures.size())
                        continue;
                    // Drawn through the same passes: a colour pass on its own has the shader and textures of its
                    // owner, but is no material for a mesh.
                    if (!std::ranges::equal(info.pass_materials, base.pass_materials,
                                            [](std::uint64_t x, std::uint64_t y) { return !x == !y; }))
                        continue;
                    const auto albedo = info.textures[slot];
                    if (!albedo || albedo == placeholder || albedo == base.textures[slot] || !find(albedo, "txtr"))
                        continue;
                    info.textures[slot] = base.textures[slot];
                    if (info.textures == base.textures)
                        found[p].push_back({asset.guid, albedo});
                }
            });
            cancelled();
            auto facing = [&](std::uint64_t albedo) -> std::optional<double> {
                const auto hue = paint_hue(albedo);
                return hue ? std::optional(((*hue)[0] * (*colour)[1] + (*hue)[1] * (*colour)[2]) / chroma)
                           : std::nullopt;
            };
            auto nearest = facing(base.textures[slot]);
            for (const auto &package : found)
                for (const auto &candidate : package)
                {
                    cancelled();
                    if (flat(candidate.albedo))
                        continue;
                    if (const auto match = facing(candidate.albedo); match && (!nearest || *match > *nearest))
                    {
                        nearest = match;
                        best = candidate.material;
                    }
                }
            return best;
        };
        // The material and its versions for the other vertex formats, one per shader family (0 = none).
        auto versions = [&](std::uint64_t guid, const MaterialPreviewInfo &info) {
            std::vector<std::uint64_t> all{guid};
            const auto name = lower(info.name);
            const auto suffix = "_" + info.shader_family + ".rpak";
            for (const auto &family : material_shader_families())
                all.push_back(name.ends_with(suffix)
                                  ? string_to_guid(name.substr(0, name.size() - suffix.size()) + "_" +
                                                   std::string(family.code) + ".rpak")
                                  : 0);
            return all;
        };
        // (base albedo, flat albedo) -> generated texture; 0 when the pair is not a placeholder.
        std::map<std::array<std::uint64_t, 2>, std::uint64_t> made;
        auto variant = [&](std::uint64_t base, std::uint64_t placeholder) -> std::uint64_t {
            const std::array<std::uint64_t, 2> key{base, placeholder};
            if (const auto it = made.find(key); it != made.end())
                return it->second;
            const auto colour = flat(placeholder);
            if (!colour || flat(base))
                return made[key] = 0;
            const auto s = source(base);
            const auto info = rsr::ui::texture_source_info(s);
            if (info.cube || info.volume || info.layers != 1)
                return made[key] = 0;
            PaintSplit paint;
            const double chroma = std::hypot((*colour)[1], (*colour)[2]);
            const std::array<double, 2> target{chroma > 0 ? (*colour)[1] / chroma : 0,
                                               chroma > 0 ? (*colour)[2] / chroma : 0};
            std::vector<Bytes> mips;
            std::unordered_map<std::uint32_t, std::uint32_t> repainted;
            for (unsigned mip = 0; mip < info.mips; ++mip)
            {
                cancelled();
                auto image = rsr::ui::decode_texture_mip(s, mip);
                const auto count = std::size_t(image.width) * image.height;
                if (!mip)
                {
                    std::unordered_map<std::uint32_t, std::size_t> colours;
                    for (std::size_t i = 0; i < count; ++i)
                        ++colours[texel_at(image, i)];
                    paint = split_paint(colours, info.srgb);
                    // A placeholder names a paint colour: at least as saturated as the paint it stands for.
                    if (!paint.found || saturation(*colour) < paint.painted)
                        return made[key] = 0;
                }
                for (std::size_t i = 0; i < count; ++i)
                {
                    const auto texel = texel_at(image, i);
                    auto it = repainted.find(texel);
                    if (it == repainted.end())
                        it = repainted.emplace(texel, repaint(texel, paint, target, info.srgb)).first;
                    for (unsigned c = 0; c < 3; ++c) // alpha stays as authored
                        image.rgba[i * 4 + c] = std::uint8_t(it->second >> (8 * c));
                }
                mips.push_back(std::move(image.rgba));
            }
            MapAssetTextureContent content;
            content.texture = base;
            content.srgb = info.srgb;
            content.mips = std::move(mips);
            const auto at = *find(base, "txtr");
            MapAssetIsolationOptions options;
            options.map_name = std::string(map_name);
            options.identity_namespace =
                std::string(map_name) + "/skin-variant/" + hex64(base) + "/" + hex64(placeholder);
            options.roots = {{0, base}};
            options.texture_contents.push_back(std::move(content));
            options.cancel = cancel;
            OutputFile file;
            std::vector<MapAssetPrivateIdentity> identities;
            std::string failure;
            if (!derive_map_asset_package(loaded.subspan(at.first, 1), std::move(options), file, identities, failure) ||
                identities.size() != 1)
                throw Error(failure.empty() ? "the generated texture has an unexpected asset set" : failure);
            out.packages.push_back(parse_normalized_rpak(fs::path(file.path), std::move(file.bytes)));
            return made[key] = identities.front().private_guid;
        };
        std::set<std::uint64_t> patched;
        for (std::size_t use = 0; use < uses.size(); ++use)
        {
            cancelled();
            try
            {
                const auto at = find(uses[use].model, "mdl_");
                if (!at)
                    continue; // already reported: the model is not in the loaded packages
                const auto &model = loaded[at->first].assets[at->second];
                const auto studio = native_model_studio_bytes(loaded[at->first], model);
                if (native_model_profile(model, studio).studio_header != 548)
                    continue; // the isolation writer reports models of other profiles
                const View v{studio};
                const std::uint64_t textures = v.u32(208), rows = v.u32(212), columns = v.u32(224),
                                    families = v.u32(228), table = v.u32(232);
                if (uses[use].skin >= families)
                    continue;
                bool replaced = false;
                std::string look;
                for (std::uint64_t column = 0; column < columns; ++column)
                {
                    const std::uint64_t from = v.u16(table + column * 2),
                                        to = v.u16(table + (uses[use].skin * columns + column) * 2);
                    if (from == to || from >= textures || to >= textures)
                        continue;
                    const auto base_guid = v.u64(rows + from * 12 + 4), guid = v.u64(rows + to * 12 + 4);
                    const auto base = material(base_guid), skin = material(guid);
                    if (!base || !skin)
                        continue;
                    // A placeholder skin is its base material with nothing changed but the albedo.
                    const auto slot = albedo_slot(guid, *skin);
                    if (!slot || base->shader_set != skin->shader_set ||
                        base->textures.size() != skin->textures.size() || !same_constants(base_guid, guid))
                        continue;
                    const auto from_texture = base->textures[*slot], to_texture = skin->textures[*slot];
                    auto expected = base->textures;
                    expected[*slot] = to_texture;
                    if (!from_texture || !to_texture || from_texture == to_texture || expected != skin->textures)
                        continue;
                    const auto authored = finished_material(base_guid, *base, *slot, to_texture);
                    const auto authored_info = authored ? material(authored) : std::nullopt;
                    const auto texture =
                        authored_info ? authored_info->textures[*slot] : variant(from_texture, to_texture);
                    if (!texture)
                        continue;
                    replaced = true;
                    if (authored_info)
                        look = authored_info->name;
                    // The material, its versions for the other vertex formats (the writer may bind one of those),
                    // and the pass materials the engine draws in their place.
                    // Each is paired with the same version or pass of the finished material (0 = none).
                    std::vector<std::uint64_t> targets = versions(guid, *skin);
                    auto models = authored_info ? versions(authored, *authored_info)
                                                : std::vector<std::uint64_t>(targets.size());
                    for (std::size_t i = 0; i < targets.size(); ++i)
                    {
                        if (patched.contains(targets[i]))
                            continue;
                        const auto info = material(targets[i]);
                        if (!info)
                            continue;
                        const auto like = models[i] ? material(models[i]) : std::nullopt;
                        for (std::size_t pass = 0; pass < info->pass_materials.size(); ++pass)
                            if (const auto to_pass = info->pass_materials[pass];
                                to_pass && std::find(targets.begin(), targets.end(), to_pass) == targets.end())
                            {
                                targets.push_back(to_pass);
                                models.push_back(like ? like->pass_materials[pass] : 0);
                            }
                        const auto own = albedo_slot(targets[i], *info);
                        if (!own || info->textures[*own] != to_texture)
                            continue;
                        patched.insert(targets[i]);
                        // Glow and tint are part of the finished look; its constants fit a copy of the same layout.
                        const bool fits = like && like->shader_set == info->shader_set &&
                                          like->uber.size() == info->uber.size() && like->uber != info->uber;
                        // The placeholder states its own few texels as the material size; the new albedo has another.
                        const auto &sized = authored_info ? *authored_info : *base;
                        out.patches.push_back({targets[i],
                                               {{*own, texture}},
                                               fits ? like->uber : Bytes{},
                                               std::uint16_t(sized.width),
                                               std::uint16_t(sized.height)});
                    }
                }
                if (replaced)
                    out.notes.push_back({use, {}, std::move(look)});
            }
            catch (const std::exception &e)
            {
                cancelled();
                out.notes.push_back({use, e.what(), {}});
            }
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
