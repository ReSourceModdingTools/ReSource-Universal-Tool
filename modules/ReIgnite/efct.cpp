#include "formats/efct.hpp"
#include "formats/native_blocks.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <iomanip>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "formats/efct_program_internal.hpp"
#include "formats/efct_edit.hpp"

// The bounded inspector and EffectInput mapping are adapted from our custom
// Alpha additions, reused with explicit user authorization. The package/page
// resolver and public owned model are original to this application. See
// docs/reused-alpha-efct.json for the unchanged CPU runtime's provenance.
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Reader
{
    const Package &package;
    View view;
    U text_bytes = 0;
    explicit Reader(const Package &p) : package(p), view(p.view()) {}
    void consume(U bytes)
    {
        if (bytes > 4 * 1024 * 1024 - text_bytes)
            throw Error("EFCT inspection text/payload budget exceeded");
        text_bytes += bytes;
    }
    Range pointer(U field, U size) const
    {
        const auto page = view.u32(field), offset = view.u32(field + 4);
        if (page >= package.segments.size())
            throw Error("EFCT PagePtr page index is invalid");
        const auto &s = package.segments[page];
        view.require(s.file_offset, s.size);
        if (offset > s.size || size > s.size - offset)
            throw Error("EFCT PagePtr crosses its declared page");
        return {s.file_offset + offset, size};
    }
    std::string string(U field)
    {
        const auto at = pointer(field, 1).offset;
        const auto &s = package.segments[view.u32(field)];
        // Bounded by the declared page; the inspection budget in consume() caps total text.
        auto value = view.cstring(at, static_cast<std::size_t>(s.size - (at - s.file_offset)));
        consume(value.size() + 1);
        return value;
    }
    Bytes bytes(U at, U size) const
    {
        const auto part = view.slice(at, size).bytes;
        return {part.begin(), part.end()};
    }
};
EfctBounds bounds(const EfctSortedAlpha::Bounds &b)
{
    return {b.minimum, b.maximum, b.valid};
}
// Payload-relative offset of a relocation that the operator profile declares as a relocated payload string
// (relocatedStrings, e.g. Emit Decal materials), or nullopt for any other relocation.
std::optional<U> relocated_string_field(const efct_edit::OperatorSchema *profile, const EfctOperator &op, U relative)
{
    if (!profile || relative < op.prefix.size())
        return std::nullopt;
    const U field = relative - U(op.prefix.size());
    for (const auto &f : profile->fields)
        if (f.relocated && f.offset == field && f.size <= op.payload.size() && field <= op.payload.size() - f.size)
            return field;
    return std::nullopt;
}
// Resolve each profile-declared relocated string pointer to its text and zero the 8 pointer bytes in the
// owned payload copy.
void resolve_payload_strings(Reader &r, const std::vector<U> &refs, const efct_edit::OperatorSchema *profile,
                             EfctOperator &op)
{
    for (auto it = std::lower_bound(refs.begin(), refs.end(), op.source.offset);
         it != refs.end() && *it < op.source.offset + op.source.size; ++it)
    {
        const auto relocated = relocated_string_field(profile, op, *it - op.source.offset);
        if (!relocated)
            continue;
        const U field = *relocated;
        auto text = r.string(*it);
        // Size, 1 and size again as in the strings of an element, or only the size.
        const U size = text.size() + 1, one = r.view.u64(*it + 16), again = r.view.u64(*it + 24);
        if (r.view.u64(*it + 8) != size || !((!one && !again) || (one == 1 && again == size)))
            throw Error("Unsupported relocated payload string storage metadata");
        std::fill(op.payload.begin() + static_cast<std::ptrdiff_t>(field),
                  op.payload.begin() + static_cast<std::ptrdiff_t>(field + 8), std::uint8_t(0));
        op.payload_strings.emplace_back(static_cast<std::uint32_t>(field), std::move(text));
    }
}
}
EfctDefinition inspect_efct(const Package &p, const Asset &a)
{
    if (!p.storage)
        throw Error("EFCT package storage is absent");
    if (p.format != "rpak" || p.version != 8 || a.type != "efct" || a.version != 2 || a.header.size != 16)
        throw Error("Not a Season 3 effect (" + p.format + " " + std::to_string(p.version) + ", " + a.type + " " +
                    std::to_string(a.version) + ", header " + std::to_string(a.header.size) +
                    " bytes): it needs rpak 8, efct 2 and a header of 16 bytes");
    Reader r(p);
    r.view.require(a.header.offset, 16);
    const U blocks = r.view.u64(a.header.offset + 8);
    EfctDefinition result;
    result.guid = a.guid;
    if (!blocks) // a particle file without effects, as the game ships 1
        return result;
    if (blocks != 1)
        throw Error("EFCT data-block count is unsupported: " + std::to_string(blocks));
    const auto data = r.pointer(a.header.offset, 40).offset;
    result.name = r.string(data);
    const U count = r.view.u64(data + 16), strings = r.view.u64(data + 32);
    if (!count || count > r.view.size() / 416 || strings > r.view.size() / 8)
        throw Error("EFCT element or dictionary count exceeds the file");
    const auto base = r.pointer(data + 8, count * 416).offset;
    std::vector<std::string> dictionary;
    if (strings)
    {
        const auto table = r.pointer(data + 24, strings * 8).offset;
        dictionary.reserve(static_cast<std::size_t>(strings));
        for (U i = 0; i < strings; ++i)
            dictionary.push_back(r.string(table + i * 8));
    }
    result.elements.reserve(static_cast<std::size_t>(count));
    for (U i = 0; i < count; ++i)
    {
        const auto e = base + i * 416;
        EfctElement element;
        element.source = {e, 416};
        element.name = r.string(e);
        element.material = r.string(e + 64);
        if (r.view.u64(e + 128))
            element.fallback = r.string(e + 128);
        element.maximum_particles = r.view.u32(e + 56);
        element.initial_particles = r.view.u32(e + 60);
        element.header = r.bytes(e, 0x140);
        const U children = r.view.u32(e + 0x28), scripts = r.view.u32(e + 0x2C);
        if (children > r.view.size() / 12)
            throw Error("EFCT child count exceeds the file");
        if (children)
        {
            const auto table = r.pointer(e + 0x18, children * 12).offset;
            for (U j = 0; j < children; ++j)
            {
                EfctChild child{std::bit_cast<float>(r.view.u32(table + j * 12)), r.view.u32(table + j * 12 + 4),
                                r.view.u32(table + j * 12 + 8)};
                if (child.index >= count || !std::isfinite(child.time))
                    throw Error("EFCT child index or time is invalid");
                element.children.push_back(child);
            }
        }
        if (scripts > r.view.size() / 8)
            throw Error("EFCT script count exceeds the file");
        if (scripts)
        {
            const auto table = r.pointer(e + 0x20, scripts * 8).offset;
            for (U j = 0; j < scripts; ++j)
                element.scripts.push_back(r.string(table + j * 8));
        }
        for (U g = 0; g < 6; ++g)
        {
            const auto n = r.view.u64(e + 0x148 + g * 16);
            if (n > r.view.size() / 8)
                throw Error("EFCT operator count exceeds the file");
            if (!n)
                continue;
            const auto table = r.pointer(e + 0x140 + g * 16, n * 8).offset;
            for (U j = 0; j < n; ++j)
            {
                const auto field = table + j * 8, op = r.pointer(field, 16).offset;
                const auto index = r.view.u16(op), bytes = r.view.u16(op + 2), offset = r.view.u16(op + 8),
                           stored = r.view.u16(op + 10);
                // The size of a record with its padding. The game does not read it, and the packages of Respawn
                // leave it 0.
                const U used = U(offset) + bytes, total = stored ? U(stored) : used;
                if (index >= dictionary.size() || offset < 16 || (stored && ((used + 15) & ~U(15)) != total))
                    throw Error("EFCT operator " + std::to_string(j) + " of element " + element.name +
                                " is invalid: name " + std::to_string(index) + " of " +
                                std::to_string(dictionary.size()) + ", " + std::to_string(bytes) + " bytes at " +
                                std::to_string(offset) + ", size " + std::to_string(stored));
                (void)r.pointer(field, total);
                r.consume(dictionary[index].size() + 1);
                r.consume(U(offset) + bytes);
                EfctOperator parsed;
                parsed.name = dictionary[index];
                parsed.dictionary_index = index;
                parsed.payload_offset = offset;
                parsed.payload_bytes = bytes;
                parsed.total_bytes = static_cast<std::uint16_t>((used + 15) & ~U(15));
                parsed.source = {op, total};
                parsed.prefix = r.bytes(op, offset);
                parsed.payload = r.bytes(op + offset, bytes);
                element.groups[static_cast<std::size_t>(g)].push_back(std::move(parsed));
            }
        }
        result.elements.push_back(std::move(element));
    }
    // Relocated payload strings are declared per operator by the profile (relocatedStrings); the package
    // relocation table is read only once an operator with such fields is present.
    const efct_edit::Schema *schema = nullptr;
    std::shared_ptr<const std::vector<U>> refs;
    for (auto &e : result.elements)
        for (std::size_t g = 0; g < e.groups.size(); ++g)
            for (auto &op : e.groups[g])
            {
                if (!schema)
                    schema = &efct_edit::Schema::get();
                const auto *profile = schema->find(op.name, int(g));
                if (!profile || std::none_of(profile->fields.begin(), profile->fields.end(),
                                             [](const auto &f) { return f.relocated; }))
                    continue;
                if (!refs)
                    refs = relocation_table(p);
                resolve_payload_strings(r, *refs, profile, op);
            }
    if (a.part)
    {
        // The links to the children are numbers, so they move with the effect.
        const std::size_t first = a.part - 1;
        if (first >= result.elements.size())
            throw Error("EFCT file " + result.name + " has no effect " + std::to_string(a.part));
        std::rotate(result.elements.begin(), result.elements.begin() + std::ptrdiff_t(first),
                    result.elements.begin() + std::ptrdiff_t(first) + 1);
        for (auto &element : result.elements)
            for (auto &child : element.children)
                child.index = child.index == first ? 0 : child.index < first ? child.index + 1 : child.index;
    }
    return result;
}
std::vector<std::string> efct_effect_names(const Package &p, const Asset &a)
{
    std::vector<std::string> names;
    Reader r(p);
    if (a.version != 2 || a.header.size != 16 || r.view.u64(a.header.offset + 8) != 1)
        return names;
    const auto data = r.pointer(a.header.offset, 40).offset;
    const auto file = r.string(data);
    const U count = r.view.u64(data + 16);
    if (!count || count > r.view.size() / 416)
        return names;
    const auto base = r.pointer(data + 8, count * 416).offset;
    names.reserve(static_cast<std::size_t>(count));
    for (U i = 0; i < count; ++i)
    {
        names.push_back(r.string(base + i * 416));
        if (names.back() == file)
            return {};
    }
    return names;
}

std::string efct_interchange_json(std::span<const Package> packages,
                                  std::span<const std::pair<std::size_t, std::size_t>> selected)
{
    auto hex = [](const auto &bytes) {
        constexpr char digits[] = "0123456789abcdef";
        std::string out;
        out.reserve(bytes.size() * 2);
        for (auto b : bytes)
        {
            out.push_back(digits[b >> 4]);
            out.push_back(digits[b & 15]);
        }
        return out;
    };
    auto identity = [&](const Bytes &bytes) {
        Bytes guid;
        for (unsigned i : {11u, 10u, 9u, 8u, 13u, 12u, 15u, 14u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u})
            guid.push_back(bytes.at(i));
        return hex(guid);
    };
    std::map<std::size_t, std::shared_ptr<const std::vector<U>>> relocations;
    for (const auto [pi, ai] : selected)
    {
        if (pi >= packages.size() || ai >= packages[pi].assets.size())
            throw Error("EFCT selection index outside package");
        if (relocations.contains(pi))
            continue;
        relocations[pi] = relocation_table(packages[pi]);
    }
    std::ostringstream out;
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    out << "{\"schema\":\"resource-efct-pack-v1\",\"source\":\"native S3 EFCT2\",\"effects\":[";
    bool effectComma = false;
    std::vector<std::string> blockers;
    constexpr std::array<const char *, 6> groups = {"initializers", "operators", "renderers",
                                                    "emitters",     "forces",    "constraints"};
    for (const auto [pi, ai] : selected)
    {
        const auto &p = packages[pi];
        const auto &a = p.assets[ai];
        if (a.type != "efct")
            continue;
        const auto d = inspect_efct(p, a);
        Reader reader(p);
        const auto &refs = *relocations[pi];
        if (effectComma)
            out << ',';
        effectComma = true;
        out << "{\"guid\":" << json_string("0x" + hex64(a.guid)) << ",\"name\":" << json_string(d.name)
            << ",\"elements\":[";
        for (std::size_t i = 0; i < d.elements.size(); ++i)
        {
            const auto &e = d.elements[i];
            if (i)
                out << ',';
            out << "{\"name\":" << json_string(e.name) << ",\"id\":" << json_string(identity(e.header))
                << ",\"material\":" << json_string(e.material) << ",\"fallback\":" << json_string(e.fallback)
                << ",\"maximumParticles\":" << e.maximum_particles
                << ",\"initialParticles\":" << e.initial_particles << ",\"headerHex\":" << json_string(hex(e.header))
                << ",\"children\":[";
            for (std::size_t j = 0; j < e.children.size(); ++j)
            {
                if (j)
                    out << ',';
                const auto &c = e.children[j];
                out << "{\"time\":" << c.time << ",\"flags\":" << c.flags << ",\"index\":" << c.index << '}';
            }
            out << "],\"scripts\":[";
            for (std::size_t j = 0; j < e.scripts.size(); ++j)
                out << (j ? "," : "") << json_string(e.scripts[j]);
            out << ']';
            for (std::size_t g = 0; g < 6; ++g)
            {
                out << ',' << json_string(groups[g]) << ":[";
                bool comma = false;
                for (const auto &op : e.groups[g])
                {
                    if (comma)
                        out << ',';
                    comma = true;
                    // inspect_efct already resolved profile-declared relocated string pointers into payload_strings and
                    // zeroed them in the payload; every other relocation needs typed conversion.
                    const auto &strings = op.payload_strings;
                    std::vector<U> unknown;
                    for (auto it = std::lower_bound(refs.begin(), refs.end(), op.source.offset);
                         it != refs.end() && *it < op.source.offset + op.source.size; ++it)
                    {
                        const U relative = *it - op.source.offset;
                        const bool resolved =
                            relative >= op.prefix.size() &&
                            std::any_of(strings.begin(), strings.end(), [&](const auto &s) {
                                return s.first == relative - op.prefix.size();
                            });
                        if (!resolved)
                            unknown.push_back(relative);
                    }
                    out << "{\"name\":" << json_string(op.name) << ",\"prefixHex\":" << json_string(hex(op.prefix))
                        << ",\"payloadHex\":" << json_string(hex(op.payload)) << ",\"sourceRelocations\":[";
                    for (std::size_t k = 0; k < unknown.size(); ++k)
                    {
                        if (k)
                            out << ',';
                        out << unknown[k];
                    }
                    out << "],\"payloadStrings\":[";
                    for (std::size_t k = 0; k < strings.size(); ++k)
                    {
                        if (k)
                            out << ',';
                        out << "{\"offset\":" << strings[k].first << ",\"value\":" << json_string(strings[k].second)
                            << '}';
                    }
                    out << "]}";
                    if (!unknown.empty())
                        blockers.push_back(d.name + " / " + op.name +
                                           ": nested payload relocation needs typed relocation conversion");
                }
                out << ']';
            }
            out << '}';
        }
        out << "]}";
    }
    out << "],\"unsupportedFeatures\":[";
    for (std::size_t i = 0; i < blockers.size(); ++i)
    {
        if (i)
            out << ',';
        out << json_string(blockers[i]);
    }
    out << "],\"inGameValidated\":false}";
    return out.str();
}
EfctCompileResult compile_efct(const EfctDefinition &definition)
{
    return compile_efct(definition, {});
}
EfctCompileResult compile_efct(const EfctDefinition &definition, std::span<const Package> packages)
{
    try
    {
        if (definition.elements.empty())
            throw Error("EFCT compile definition has no elements");
        EfctPreviewLayer::EffectInput input;
        input.name = definition.name;
        for (const auto &e : definition.elements)
        {
            if (e.header.size() != 0x140)
                throw Error("EFCT compile element header is not the 0x140-byte native layout");
            EfctPreviewLayer::ElementInput item;
            item.name = e.name;
            item.maxParticles = e.maximum_particles;
            item.childCount = e.children.size();
            item.material = e.material;
            item.elementHeader = e.header;
            if (!packages.empty() && !e.material.empty())
            {
                bool trail = false;
                for (const auto &group : e.groups)
                    for (const auto &op : group)
                        trail |= op.name == "render_sprite_trail";
                item.sequenceFrameSpans = efct_material_sequence_spans(packages, e.material, trail);
            }
            for (const auto &child : e.children)
            {
                if (child.index >= definition.elements.size() || !std::isfinite(child.time))
                    throw Error("EFCT compile child link is invalid");
                item.children.push_back({child.time, child.flags, child.index});
            }
            for (std::size_t g = 0; g < 6; ++g)
                for (const auto &op : e.groups[g])
                    item.groups[g].push_back({op.name, op.prefix, op.payload, op.payload_strings});
            input.elements.push_back(std::move(item));
        }
        // Single EFCT core: the native data-driven runtime (efct_native_runtime.h).
        auto native = EfctNative::Compile(input);
        if (!native.program)
            return {{}, "Native runtime: " + native.blocker, {}};
        auto program = std::make_shared<EfctProgram>();
        program->name = definition.name;
        program->native = std::move(native.program);
        const auto status = program->native->Status();
        return {std::move(program), status.empty() ? std::string() : "Native runtime partial: " + status, "native"};
    }
    catch (const std::exception &e)
    {
        return {{}, e.what()};
    }
}
EfctProgramInfo efct_program_info(const EfctProgram &program)
{
    if (!program.native)
        throw Error("EFCT program has no native runtime");
    const auto &n = *program.native;
    EfctProgramInfo info;
    info.duration = n.duration;
    info.window_limit = n.windowLimit;
    info.fit_distance = n.fitDistance;
    info.indefinite = n.indefinite;
    info.has_plane = n.hasPlane;
    info.policy =
        "Native data-driven EFCT runtime (fixed 1/120 s steps; incremental checkpointed seek, bit-identical to replay "
        "from 0)";
    info.runtime = "native";
    info.runtime_status = n.Status();
    info.dropped_at_load = n.droppedAtLoad;
    for (const auto &layer : n.layers)
        info.layers.push_back(
            {layer.spec.name, layer.spec.leaf.material, layer.spec.trail, layer.spec.leaf.requiresModernSprite});
    return info;
}
EfctSample sample_efct(const EfctProgram &program, double time, std::uint32_t seed,
                       const std::array<float, 3> &lighting)
{
    if (!std::isfinite(time) || time < 0)
        throw Error("EFCT sample time must be finite and nonnegative");
    // Preserve all runtime admission, work ledgers, clock guards and math. A
    // compile admission does not guarantee every requested seek is admitted.
    if (!program.native)
        throw Error("EFCT program has no native runtime");
    {
        EfctNative::EvaluateOptions options;
        options.env.lighting = lighting;
        const auto frame = EfctNative::Evaluate(*program.native, time, seed, options);
        EfctSample sample;
        sample.effect_time = frame.effectTime;
        for (std::size_t layer = 0; layer < frame.layers.size(); ++layer)
        {
            const auto &state = frame.layers[layer];
            const auto &leaf = program.native->layers[layer].spec.leaf;
            sample.layer_times.push_back(state.effectTime);
            sample.layer_bounds.push_back(bounds(state.collectionBounds));
            if (state.collectionBounds.valid)
            {
                if (!sample.collection_bounds.valid)
                    sample.collection_bounds = bounds(state.collectionBounds);
                else
                    for (std::size_t a = 0; a < 3; ++a)
                    {
                        sample.collection_bounds.minimum[a] =
                            std::min(sample.collection_bounds.minimum[a], state.collectionBounds.minimum[a]);
                        sample.collection_bounds.maximum[a] =
                            std::max(sample.collection_bounds.maximum[a], state.collectionBounds.maximum[a]);
                    }
            }
            for (const auto &p : state.particles)
            {
                EfctParticle out;
                out.center = p.center;
                out.previous_center = p.previousCenterSource;
                out.normal = p.normal21;
                out.color = p.color;
                out.radius = p.authoredRadius;
                out.lifetime = p.lifetime;
                out.rotation = p.rotationRadians;
                out.alpha2 = p.alpha2;
                out.render_opacity = p.renderOpacity;
                out.render_size = p.renderSize;
                out.birth_time = p.birthTime;
                out.sequence = p.sequence;
                out.layer = layer;
                out.layer_orientation = static_cast<unsigned>(leaf.orientation);
                out.trail_length = p.trailLength;
                out.current_dt = p.currentDt;
                out.color_scale23 = p.colorScale23;
                out.normal_roll = p.normalRoll19;
                out.yaw = p.yawRadians12;
                out.native_float_age = p.nativeFloatAge;
                sample.particles.push_back(out);
            }
        }
        return sample;
    }
}
std::vector<double> efct_sample_times(const EfctProgram &program, bool extended_indefinite)
{
    if (!program.native)
        throw Error("EFCT program has no native runtime");
    const auto &n = *program.native;
    std::set<double> times{0., 1. / 60, .05, .1, .25, .5, 1., 2., 5., 10.};
    if (!n.indefinite)
    {
        times.insert(n.duration * .5);
        times.insert(std::min(n.duration, double(n.windowLimit)));
    }
    else if (extended_indefinite)
        times.insert(n.windowLimit);
    std::vector<double> result;
    for (double t : times)
        if (std::isfinite(t) && t >= 0 && t <= n.windowLimit)
            result.push_back(t);
    return result;
}
}
