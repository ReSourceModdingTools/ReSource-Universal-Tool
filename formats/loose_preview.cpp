// Original loose-file adapters reusing the native readers and the authored
// Alpha .rpreview layout opt-in/name-selection contracts. No stock parser code.
#include "formats/loose_preview.hpp"
#include "formats/parallel_open.hpp"
#include <algorithm>
#include <format>
#include <fstream>
#include <set>
#include <map>
namespace rsr
{
namespace
{
// Reads a whole loose file; the only bound is the physical memory available to hold it.
Bytes bounded_file(const fs::path &path, const char *kind)
{
    if (path.empty() || !fs::is_regular_file(path))
        throw Error(std::string("Missing loose ") + kind + ": " + path_text(path));
    if (fs::file_size(path) > available_physical_memory())
        throw Error(std::string("Loose ") + kind + " exceeds available physical memory");
    return read_file(path);
}
void put(Bytes &bytes, unsigned at, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        bytes.at(at + n) = static_cast<std::uint8_t>(value >> (n * 8));
}
}
std::shared_ptr<const ModelPreview> load_loose_model(const fs::path &file)
{
    const auto rmdl = bounded_file(file, "RMDL");
    auto vgfile = file;
    vgfile.replace_extension(".vg");
    const auto vg = bounded_file(vgfile, "VG companion");
    // Season 3 stores a logical VG length followed by zero padding to a 4 KiB boundary.
    // Keep the strict parser and never trim unrecognized trailers or truncated streams.
    std::span<const std::uint8_t> payload(vg);
    if (vg.size() >= 224 && vg.size() % 4096 == 0)
    {
        const View header{vg};
        const std::size_t used = header.u32(12);
        if (header.u32(0) == 0x47567430 && header.u32(4) == 1 && used >= 224 && used < vg.size() &&
            vg.size() - used < 4096 && std::all_of(vg.begin() + used, vg.end(), [](auto b) { return b == 0; }))
            payload = payload.first(used);
    }
    auto model = parse_studio_model_preview(rmdl, payload);
    model.source_guid = 0;
    return std::make_shared<ModelPreview>(std::move(model));
}
std::shared_ptr<const ModelPreview> load_loose_rig(const fs::path &file)
{
    auto studio = bounded_file(file, "RRIG");
    const View view{studio};
    view.require(0, 548);
    if (view.u32(0) != 0x54534449 || view.u32(4) != 54 || view.u32(80) != studio.size())
        throw Error("Loose RRIG requires complete classic IDST54 Studio bytes");
    const auto name = path_text(file.filename());
    // preview_rig already owns the complete classic Studio parser. These local
    // PagePtrs describe the supplied Studio bytes only, not a claimed game asset.
    Package context;
    context.format = "rpak";
    context.path = file;
    context.version = 8;
    Bytes bytes(40 + studio.size() + name.size() + 1);
    put(bytes, 4, 40);
    put(bytes, 12, static_cast<std::uint32_t>(40 + studio.size()));
    std::copy(studio.begin(), studio.end(), bytes.begin() + 40);
    std::copy(name.begin(), name.end(), bytes.begin() + 40 + studio.size());
    context.segments.push_back({0, bytes.size()});
    context.storage = make_storage(std::move(bytes));
    Asset reference;
    reference.type = "arig";
    reference.version = 4;
    reference.name = name;
    reference.header = {0, 40};
    context.assets.push_back(reference);
    auto rig = preview_rig(context, context.assets.front());
    rig.source_guid = 0;
    return std::make_shared<ModelPreview>(std::move(rig));
}
std::shared_ptr<const AnimationClip> load_loose_animation(const fs::path &file, const ModelPreview &source,
                                                          const ModelPreview &target, unsigned blend)
{
    auto bytes = bounded_file(file, "RSEQ");
    auto clip = load_animation(bytes, source, blend);
    if (&source == &target)
        return clip;
    return bind_animation_model(*clip, target);
}
std::vector<LooseAnimation> enumerate_loose_animations(const fs::path &input)
{
    std::vector<fs::path> files;
    if (input.empty())
        return {};
    auto add = [&](const fs::path &file) {
        if (lower(path_text(file.extension())) != ".rseq")
            return;
        files.push_back(fs::absolute(file));
    };
    if (fs::is_regular_file(input))
        add(input);
    else if (fs::is_directory(input))
    {
        for (const auto &file : fs::recursive_directory_iterator(input))
            if (file.is_regular_file())
                add(file.path());
    }
    else
        throw Error("Loose animation input does not exist: " + path_text(input));
    std::sort(files.begin(), files.end());
    // Each file is inspected independently into its own slot, so the sorted order is kept.
    std::vector<LooseAnimation> result(files.size());
    parallel_for_budgeted(files.size(), nullptr, 0, [&](std::size_t i) {
        auto &entry = result[i];
        entry.path = files[i];
        try
        {
            const auto bytes = bounded_file(files[i], "RSEQ");
            entry.info = inspect_animation(bytes);
        }
        catch (const std::exception &error)
        {
            entry.blocker = error.what();
        }
    });
    return result;
}
namespace
{
std::size_t find_loose_sequence(const PreviewSequenceSettings &selected, std::span<const LooseAnimation> entries)
{
    if (selected.guid)
        throw Error("Saved loose sequence contains a RPAK GUID; no identity is invented for file-backed animation: " +
                    selected.name);
    auto matches = [&](std::size_t i) {
        const auto &e = entries[i];
        return e.blocker.empty() && (path_text(e.path.stem()) == selected.name || e.info.name == selected.name) &&
               selected.variant >= 0 && unsigned(selected.variant) < e.info.blends;
    };
    if (selected.index >= 0 && std::size_t(selected.index) < entries.size() && matches(selected.index))
        return std::size_t(selected.index);
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (matches(i))
            return i;
    throw Error("Saved animation is unavailable in the selected loose files: " + selected.name);
}
}
AnimationComposition prepare_loose_animation_composition(const PreviewSettings &saved,
                                                         std::span<const LooseAnimation> entries,
                                                         const ModelPreview &source, const ModelPreview &target,
                                                         std::span<const std::uint8_t> metadata)
{
    struct Cached
    {
        Bytes bytes;
        std::vector<std::shared_ptr<const AnimationClip>> clips;
    };
    std::map<fs::path, Cached> cache;
    const auto decode = [&](std::span<const std::uint8_t> bytes, unsigned variant) {
        auto clip = load_animation(bytes, source, variant);
        if (!metadata.empty())
            clip = animation_with_studio_pose_parameters(*clip, metadata);
        if (&source != &target)
            clip = bind_animation_model(*clip, target);
        return clip;
    };
    auto resolver = [&](const PreviewSequenceSettings &selection, bool require_base) {
        const auto &entry = entries[find_loose_sequence(selection, entries)];
        auto found = cache.find(entry.path);
        if (found == cache.end())
        {
            Cached loaded{bounded_file(entry.path, "RSEQ"), {}};
            const auto count = entry.info.blends;
            loaded.clips.resize(count);
            // The native grid sampler addresses at most 64 variants. Every variant is decoded because the
            // composition timeline and variant switching read sibling variants.
            if (saved.pose_blending.value_or(false) && count > 64)
                throw Error("Saved loose pose grid exceeds the native 64-variant sampling grid");
            // Variants decode independently into their own slots (deterministic order).
            parallel_for_budgeted(count, nullptr, 0, [&](std::size_t i) {
                loaded.clips[i] = decode(loaded.bytes, unsigned(i));
            });
            found = cache.emplace(entry.path, std::move(loaded)).first;
        }
        // A base may choose another discrete variant from the same source file.
        auto &slot = found->second.clips.at(unsigned(selection.variant));
        if (!slot)
            slot = decode(found->second.bytes, unsigned(selection.variant));
        if (require_base && animation_info(*slot).delta)
            throw Error("Saved base animation is additive");
        return found->second.clips;
    };
    return restore_animation_composition(saved, resolver);
}
LoosePreview load_loose_preview(const PreviewDescriptor &descriptor)
{
    if (descriptor.layout != loose_preview_layout)
        throw Error(std::string("Loose preview requires the explicit authored ") + loose_preview_layout + " layout");
    LoosePreview result;
    result.descriptor = descriptor;
    result.model = load_loose_model(descriptor.model);
    result.rig = descriptor.rig.empty() ? result.model : load_loose_rig(descriptor.rig);
    if (!descriptor.hands.empty())
        result.hands = load_loose_model(descriptor.hands);
    result.animations = enumerate_loose_animations(descriptor.animations);
    Bytes rig_metadata;
    if (!descriptor.rig.empty())
        rig_metadata = bounded_file(descriptor.rig, "RRIG");
    auto composition = std::make_shared<AnimationComposition>(prepare_loose_animation_composition(
        descriptor.settings, result.animations, *result.rig, *result.model, rig_metadata));
    result.variants = composition->variants;
    result.base_variants = composition->base_variants;
    if (composition->variant < result.variants.size())
        result.selected = result.variants[composition->variant];
    if (composition->base_variant < result.base_variants.size())
        result.base = result.base_variants[composition->base_variant];
    if (result.selected && descriptor.settings.sequence)
        result.selected_path =
            result.animations[find_loose_sequence(*descriptor.settings.sequence, result.animations)].path;
    if (result.base && descriptor.settings.base_animation)
        result.base_path =
            result.animations[find_loose_sequence(*descriptor.settings.base_animation, result.animations)].path;
    result.warnings = composition->warnings;
    for (const auto &e : result.animations)
        if (!e.blocker.empty())
            result.warnings.push_back(path_text(e.path) + ": " + e.blocker);
    result.prepared_composition = std::move(composition);
    return result;
}
fs::path loose_export_root(const fs::path &rmdl)
{
    for (auto dir = rmdl.parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path())
        if (lower(path_text(dir.filename())) == "mdl")
            return dir.parent_path();
    return rmdl.parent_path();
}
fs::path find_loose_animation_folder(const fs::path &rrig)
{
    // A folder beside the rig whose name carries the rig's name and that holds RSEQ files.
    const auto stem = lower(path_text(rrig.stem()));
    std::error_code ec;
    std::vector<fs::path> found;
    for (fs::directory_iterator it(rrig.parent_path(), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        if (!it->is_directory(ec) || lower(path_text(it->path().filename())).find(stem) == std::string::npos)
            continue;
        std::error_code inner;
        for (fs::directory_iterator file(it->path(), fs::directory_options::skip_permission_denied, inner), last;
             !inner && file != last; file.increment(inner))
            if (file->is_regular_file(inner) && lower(path_text(file->path().extension())) == ".rseq")
            {
                found.push_back(it->path());
                break;
            }
    }
    return found.size() == 1 ? found.front() : fs::path();
}
LooseRelated find_loose_related(const fs::path &rmdl)
{
    if (!fs::is_regular_file(rmdl))
        throw Error("Choose a loose model first");
    LooseRelated result;
    result.root = loose_export_root(rmdl);
    // The exported .rson beside the model names its rigs relative to the export root.
    auto rson = rmdl;
    rson.replace_extension(".rson");
    if (fs::is_regular_file(rson))
    {
        std::ifstream in(rson);
        std::string line;
        bool rigs = false;
        while (std::getline(in, line))
        {
            if (!rigs)
            {
                rigs = line.find("rigs") != std::string::npos && line.find(':') != std::string::npos;
                continue;
            }
            if (line.find(']') != std::string::npos)
                break;
            const auto dot = lower(line).find(".rrig");
            if (dot == std::string::npos)
                continue;
            const auto begin = line.find_first_not_of(" \t\r\n\"");
            if (begin == std::string::npos || begin > dot)
                continue;
            auto name = line.substr(begin, dot + 5 - begin);
            std::replace(name.begin(), name.end(), '\\', '/');
            auto path = result.root / path_utf8(name);
            if (fs::is_regular_file(path))
                result.rigs.push_back(path);
        }
    }
    // Without rson links: every RRIG under the export root that carries the model's name.
    if (result.rigs.empty())
    {
        const auto stem = lower(path_text(rmdl.stem()));
        std::error_code ec;
        for (fs::recursive_directory_iterator it(result.root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && lower(path_text(it->path().extension())) == ".rrig" &&
                lower(path_text(it->path().stem())) == stem)
                result.rigs.push_back(it->path());
    }
    std::sort(result.rigs.begin(), result.rigs.end());
    result.rigs.erase(std::unique(result.rigs.begin(), result.rigs.end()), result.rigs.end());
    if (result.rigs.size() == 1)
    {
        result.rig = result.rigs.front();
        result.animations = find_loose_animation_folder(result.rig);
    }
    return result;
}
std::string check_loose_preview(const PreviewDescriptor &descriptor)
{
    load_loose_model(descriptor.model);
    if (!descriptor.rig.empty())
        load_loose_rig(descriptor.rig);
    if (!descriptor.hands.empty())
        load_loose_model(descriptor.hands);
    if (descriptor.animations.empty())
        throw Error("Choose an animation folder or RSEQ file");
    const auto animations = enumerate_loose_animations(descriptor.animations);
    std::size_t ready = 0;
    std::string blockers;
    for (const auto &entry : animations)
        if (entry.blocker.empty())
            ++ready;
        else
            blockers += "\n" + path_text(entry.path.filename()) + ": " + entry.blocker;
    if (!ready)
        throw Error(animations.empty() ? "The animation input holds no RSEQ files"
                                       : "No readable RSEQ files" + blockers);
    return std::format("Ready: {} animation sequences, {} skipped.", ready, animations.size() - ready) + blockers;
}
}
