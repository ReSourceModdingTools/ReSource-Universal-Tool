#include "formats/map_asset_isolation.hpp"
#include "formats/rpak.hpp"
#include "foundation/guid.hpp"
#include <algorithm>

namespace rsr::map
{
namespace
{
void require(bool v, const std::string &text)
{
    if (!v)
        throw Error(text);
}
void put(Bytes &b, std::size_t p, std::uint64_t x, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(p + i) = std::uint8_t(x >> (i * 8));
}
Package texture()
{
    const std::string name = "texture/isolation_fixture.rpak";
    const auto guid = string_to_guid(name);
    const std::size_t table = 128 + 48 + 36 + 8 + 80, total = table + 56 + name.size() + 1 + 16;
    Bytes b(total);
    put(b, 0, 0x6b615052);
    put(b, 4, 8, 2);
    put(b, 24, total, 8);
    put(b, 48, total, 8);
    put(b, 76, 3, 2);
    put(b, 78, 3, 2);
    put(b, 84, 1);
    put(b, 88, 1);
    std::size_t cursor = 128;
    for (auto size : {std::size_t(56), name.size() + 1, std::size_t(16)})
    {
        put(b, cursor, 3);
        put(b, cursor + 4, 16);
        put(b, cursor + 8, size, 8);
        cursor += 16;
    }
    unsigned page = 0;
    for (auto size : {std::size_t(56), name.size() + 1, std::size_t(16)})
    {
        put(b, cursor, page++);
        put(b, cursor + 4, 16);
        put(b, cursor + 8, size);
        cursor += 12;
    }
    put(b, cursor, 0);
    put(b, cursor + 4, 8);
    cursor += 8;
    put(b, cursor, guid, 8);
    put(b, cursor + 16, 0);
    put(b, cursor + 24, 2);
    put(b, cursor + 32, UINT64_MAX, 8);
    put(b, cursor + 40, UINT64_MAX, 8);
    put(b, cursor + 48, 3, 2);
    put(b, cursor + 50, 1, 2);
    put(b, cursor + 68, 56);
    put(b, cursor + 72, 8, 1);
    std::copy_n("txtr", 4, b.begin() + std::ptrdiff_t(cursor + 76));
    cursor += 80;
    put(b, cursor, guid, 8);
    put(b, cursor + 8, 1);
    put(b, cursor + 16, 1, 2);
    put(b, cursor + 18, 1, 2);
    put(b, cursor + 20, 1, 2);
    put(b, cursor + 22, 31, 2);
    put(b, cursor + 24, 16);
    put(b, cursor + 30, 1, 1);
    put(b, cursor + 33, 1, 1);
    cursor += 56;
    std::copy(name.begin(), name.end(), b.begin() + std::ptrdiff_t(cursor));
    cursor += name.size() + 1;
    std::fill(b.begin() + std::ptrdiff_t(cursor), b.end(), 127);
    return parse_normalized_rpak("fixture.rpak", std::move(b));
}
// 1 asset of a package fixture. Every page belongs to it alone; page 0 is its header.
struct FixtureAsset
{
    struct Place
    {
        unsigned page{}, offset{};
    };
    std::string type, name;
    unsigned version{};
    std::vector<Bytes> pages;
    std::vector<std::pair<Place, Place>> pointers; // field, target
    std::vector<Place> guids;
    int data = -1; // the page of its CPU data
};
void write(Bytes &b, std::size_t at, std::string_view text)
{
    std::copy(text.begin(), text.end(), b.begin() + std::ptrdiff_t(at));
}
Bytes string_page(std::string_view text)
{
    Bytes b(text.size() + 1);
    write(b, 0, text);
    return b;
}
Package package(const std::vector<FixtureAsset> &assets)
{
    std::size_t pages = 0, pointers = 0, guids = 0, bytes = 0, held = 0;
    for (const auto &a : assets)
    {
        pages += a.pages.size();
        pointers += a.pointers.size();
        guids += a.guids.size();
        for (const auto &page : a.pages)
        {
            bytes += page.size();
            held += (page.size() + 15) & ~std::size_t(15);
        }
    }
    // Every page has the same kind, so they share 1 segment, as the pages of a retail package do.
    std::size_t segment = 128, page_row = segment + 16, pointer = page_row + pages * 12,
                row = pointer + pointers * 8, guid = row + assets.size() * 80, at = guid + guids * 8;
    const std::size_t total = at + bytes;
    Bytes b(total);
    put(b, 0, 0x6b615052);
    put(b, 4, 8, 2);
    put(b, 24, total, 8);
    put(b, 48, total, 8);
    put(b, 76, 1, 2);
    put(b, 78, pages, 2);
    put(b, 84, pointers);
    put(b, 88, assets.size());
    put(b, 92, guids);
    put(b, segment, 3);
    put(b, segment + 4, 16);
    put(b, segment + 8, held, 8);
    std::size_t first = 0, first_guid = 0;
    for (const auto &a : assets)
    {
        for (const auto &[field, target] : a.pointers)
        {
            put(b, pointer, first + field.page);
            put(b, pointer + 4, field.offset);
            pointer += 8;
        }
        for (const auto &field : a.guids)
        {
            put(b, guid, first + field.page);
            put(b, guid + 4, field.offset);
            guid += 8;
        }
        put(b, row, string_to_guid(a.name), 8);
        put(b, row + 16, first);
        put(b, row + 24, a.data < 0 ? UINT32_MAX : first + std::size_t(a.data));
        put(b, row + 32, UINT64_MAX, 8);
        put(b, row + 40, UINT64_MAX, 8);
        put(b, row + 48, pages, 2);
        put(b, row + 50, 1, 2);
        put(b, row + 56, first_guid);
        put(b, row + 64, a.guids.size(), 2);
        put(b, row + 68, a.pages[0].size());
        put(b, row + 72, a.version, 1);
        write(b, row + 76, a.type);
        row += 80;
        std::vector<std::size_t> starts;
        for (const auto &page : a.pages)
        {
            put(b, page_row, 0);
            put(b, page_row + 4, 16);
            put(b, page_row + 8, page.size());
            page_row += 12;
            std::copy(page.begin(), page.end(), b.begin() + std::ptrdiff_t(at));
            starts.push_back(at);
            at += page.size();
        }
        for (const auto &[field, target] : a.pointers)
        {
            put(b, starts[field.page] + field.offset, first + target.page);
            put(b, starts[field.page] + field.offset + 4, target.offset);
        }
        first += a.pages.size();
        first_guid += a.guids.size();
    }
    return parse_normalized_rpak("fixture.rpak", std::move(b));
}
std::string texture_name(unsigned i)
{
    return "texture/isolation_fixture_" + std::to_string(i) + ".rpak";
}
FixtureAsset texture_asset(unsigned i)
{
    FixtureAsset a{"txtr", texture_name(i), 8, {Bytes(56), string_page(texture_name(i)), Bytes(16, std::uint8_t(i))}, {}, {}, 2};
    auto &h = a.pages[0];
    put(h, 0, string_to_guid(a.name), 8);
    put(h, 16, 1, 2);
    put(h, 18, 1, 2);
    put(h, 20, 1, 2);
    put(h, 22, 31, 2);
    put(h, 24, 16);
    put(h, 30, 1, 1);
    put(h, 33, 1, 1);
    a.pointers.push_back({{0, 8}, {1, 0}});
    return a;
}
// A sequence of 1 frame with 1 event that has these options.
FixtureAsset sequence_asset(const std::string &name, std::string_view options)
{
    constexpr std::size_t animation = 216, event = 292, end = event + 272;
    FixtureAsset a{"aseq", name, 7, {Bytes(48), string_page(name), Bytes(end + 8)}, {}, {}};
    a.pointers = {{{0, 0}, {2, 0}}, {{0, 8}, {1, 0}}};
    auto &s = a.pages[2];
    put(s, 4, 280);
    put(s, 24, 1);
    put(s, 28, event);
    put(s, 56, 1);
    put(s, 60, 212);
    put(s, 68, 1);
    put(s, 72, 1);
    put(s, 156, 208);
    put(s, 184, 212);
    put(s, 208, 0x3f800000);
    put(s, 212, animation);
    put(s, animation + 4, 52);
    put(s, animation + 8, 0x41f00000);
    put(s, animation + 16, 1);
    write(s, 268, "take");
    write(s, 280, "sequence");
    write(s, event + 12, options);
    put(s, event + 268, 272);
    write(s, end, "event_1");
    return a;
}
std::string event_text(const Package &p, const Asset &a)
{
    const auto v = p.view();
    const auto studio = p.segments[v.u32(a.header.offset)].file_offset + v.u32(a.header.offset + 4);
    return std::string(v.cstring(studio + v.u32(studio + 28) + 12, 256));
}
const MapAssetPrivateIdentity &identity(const MapAssetIsolationResult &result, std::string_view source)
{
    const auto found = std::find_if(result.identities.begin(), result.identities.end(),
                                    [&](const auto &x) { return x.source_guid == string_to_guid(source); });
    require(found != result.identities.end(), "Isolation did not pack " + std::string(source));
    return *found;
}
bool same_files(const MapAssetIsolationResult &a, const MapAssetIsolationResult &b)
{
    return a.receipt_json == b.receipt_json &&
           std::equal(a.files.begin(), a.files.end(), b.files.begin(), b.files.end(),
                      [](const auto &x, const auto &y) { return x.path == y.path && x.bytes == y.bytes; });
}
MapAssetIsolationResult isolate(const Package &p, std::vector<std::string> roots,
                                std::vector<MapAssetDropped> *dropped = nullptr)
{
    MapAssetIsolationOptions o;
    o.map_name = "mp_isolation";
    o.dropped = dropped;
    for (const auto &root : roots)
        o.roots.push_back({0, string_to_guid(root)});
    MapAssetIsolationResult result;
    std::string error;
    require(isolate_map_assets(std::span<const Package>(&p, 1), o, result, error), error);
    return result;
}
// Assets that cannot be packed leave with the roots that need them, and the rest is what it is without them.
void test_dropped_assets()
{
    const std::string good = "animseq/isolation_good.rseq", bad = "animseq/isolation_bad.rseq";
    std::vector<FixtureAsset> assets;
    for (unsigned i = 0; i < 7; ++i)
        assets.push_back(texture_asset(i));
    put(assets[1].pages[0], 24, 17); // does not hold its texels: known when it is collected
    for (const unsigned i : {4u, 5u}) // need each other
    {
        put(assets[i].pages[0], 0, string_to_guid(texture_name(9 - i)), 8);
        assets[i].guids.push_back({0, 0});
    }
    assets.push_back(sequence_asset(good, "attach " + texture_name(6)));
    assets.push_back(sequence_asset(bad, "attach " + texture_name(6) + " " + texture_name(1)));
    auto p = package(assets);
    p.assets[3].version = 9; // not a known profile: known when the closure is made

    std::vector<MapAssetDropped> dropped;
    const auto mixed = isolate(p,
                               {bad, texture_name(0), texture_name(1), texture_name(3), texture_name(4), good,
                                "texture/not_loaded.rpak", texture_name(2)},
                               &dropped);
    const auto why = [&](const std::string &name) {
        const auto found = std::find_if(dropped.begin(), dropped.end(),
                                        [&](const auto &x) { return x.root.guid == string_to_guid(name); });
        require(found != dropped.end() && !found->reason.empty(), "No reason given for leaving out " + name);
        return found->reason;
    };
    require(dropped.size() == 5, "Isolation left out " + std::to_string(dropped.size()) + " roots instead of 5");
    require(why(bad).find(p.assets[1].name) != std::string::npos, "The reason does not name the asset: " + why(bad));
    require(why(texture_name(3)).find("v9") != std::string::npos, "Wrong reason: " + why(texture_name(3)));
    (void)why(texture_name(1));
    (void)why(texture_name(4));
    (void)why("texture/not_loaded.rpak");
    require(mixed.identities.size() == 4 && mixed.structurally_valid, "Isolation did not pack the remaining roots");
    std::vector<MapAssetDropped> none{{}};
    const auto clean = isolate(p, {texture_name(0), good, texture_name(2)}, &none);
    require(none.empty() && same_files(mixed, clean), "Assets left out changed the package of the others");
    require(same_files(clean, isolate(p, {texture_name(0), good, texture_name(2)})),
            "Asking for the assets left out changed the package");

    const auto empty = isolate(p, {texture_name(1)}, &dropped);
    require(dropped.size() == 1 && empty.files.empty() && empty.identities.empty(),
            "Isolation without a root left did not succeed empty");
    MapAssetIsolationOptions strict;
    strict.map_name = "mp_isolation";
    strict.roots = {{0, string_to_guid(texture_name(0))}, {0, string_to_guid(texture_name(1))}};
    auto result = clean;
    std::string error;
    require(!isolate_map_assets(std::span<const Package>(&p, 1), strict, result, error) && !error.empty() &&
                same_files(result, clean),
            "Strict isolation accepted an asset that cannot be packed");
}
// The assets a sequence event names by path are packed, and the event names the packed copies.
void test_event_assets()
{
    const std::string name = "animseq/isolation_events.rseq", crowded = "animseq/isolation_crowded.rseq";
    auto backslashed = texture_name(1);
    std::replace(backslashed.begin(), backslashed.end(), '/', '\\');
    const auto p = package({texture_asset(0), texture_asset(1), texture_asset(2),
                            sequence_asset(name, "prop@0x1_0  " + texture_name(0) + " REF mdl/not_loaded.rmdl \"" +
                                                     backslashed + "\" 0.5"),
                            sequence_asset(crowded, std::string(220, 'x') + " " + texture_name(2))});
    std::vector<MapAssetDropped> dropped;
    const auto result = isolate(p, {name, crowded}, &dropped);
    require(result.identities.size() == 3, "Isolation did not pack exactly the assets the event names");
    require(identity(result, name).private_name == name, "Sequence lost the name the engine finds it by");
    const auto output = parse_normalized_rpak("private.rpak", result.files[0].bytes);
    const auto sequence = std::find_if(output.assets.begin(), output.assets.end(),
                                       [](const Asset &a) { return a.type == "aseq"; });
    require(sequence != output.assets.end(), "Isolated sequence is missing");
    const auto expected = "prop@0x1_0  " + identity(result, texture_name(0)).private_name +
                          " REF mdl/not_loaded.rmdl \"" + identity(result, texture_name(1)).private_name + "\" 0.5";
    require(event_text(output, *sequence) == expected,
            "Sequence event does not name the packed assets: " + event_text(output, *sequence));
    require(dropped.size() == 1 && dropped[0].root.guid == string_to_guid(crowded) &&
                dropped[0].reason.find("does not fit") != std::string::npos,
            "An event without room for the packed name was not refused");
}
// Settings a sequence event names, with their layout and the asset paths among their values.
void test_event_settings()
{
    const std::string name = "animseq/isolation_window.rseq", values = "settings/isolation/window.rpak",
                      shape = "settings_layout/isolation_window.rpak";
    FixtureAsset layout{"stlt", shape, 0, {Bytes(72), string_page(shape), Bytes(16), Bytes(4), Bytes(11)}, {}, {}};
    put(layout.pages[0], 24, 2);
    put(layout.pages[0], 28, 1);
    put(layout.pages[2], 8 + 2, 1, 2); // the field in place 1: its name
    put(layout.pages[3], 0, 1, 2);
    put(layout.pages[3], 2, 7, 2); // its help text
    write(layout.pages[4], 1, "asset");
    write(layout.pages[4], 7, "use");
    layout.pointers = {{{0, 0}, {1, 0}}, {{0, 8}, {2, 0}}, {{0, 16}, {3, 0}}, {{0, 56}, {4, 0}}};
    FixtureAsset settings{
        "stgs", values, 1, {Bytes(72), string_page(values), Bytes(8), string_page(texture_name(0)), Bytes(8)}, {}, {}};
    put(settings.pages[0], 0, string_to_guid(shape), 8);
    put(settings.pages[0], 56, 8);
    put(settings.pages[4], 0, string_to_guid(texture_name(0)), 8);
    settings.pointers = {{{0, 8}, {2, 0}}, {{0, 16}, {1, 0}}, {{0, 24}, {1, 0}}, {{2, 0}, {3, 0}}};
    settings.guids = {{0, 0}, {4, 0}};
    const auto p = package({sequence_asset(name, "window " + values), settings, layout, texture_asset(0)});
    const auto result = isolate(p, {name});
    require(result.identities.size() == 4 && identity(result, values).private_name == values &&
                identity(result, shape).private_name == shape,
            "Settings of a sequence event are not packed under their own names");
    const auto output = parse_normalized_rpak("private.rpak", result.files[0].bytes);
    const auto v = output.view();
    const auto packed = std::find_if(output.assets.begin(), output.assets.end(),
                                     [](const Asset &a) { return a.type == "stgs"; });
    require(packed != output.assets.end(), "Isolated settings are missing");
    const auto follow = [&](std::uint64_t field) {
        return output.segments[v.u32(field)].file_offset + v.u32(field + 4);
    };
    require(v.cstring(follow(follow(packed->header.offset + 8)), 256) == identity(result, texture_name(0)).private_name,
            "Settings value does not name the packed asset");
}
}
void test_map_asset_isolation()
{
    auto p = texture();
    auto metadata = parse_normalized_rpak_metadata("metadata-only.rpak", rsr::fixture_bytes(p.storage));
    require(metadata.assets.size() == p.assets.size() && metadata.assets[0].guid == p.assets[0].guid &&
                metadata.assets[0].header.offset == p.assets[0].header.offset && !metadata.assets[0].native_export &&
                p.assets[0].native_export,
            "Metadata parser changed structural inventory or performed native admission");
    MapAssetIsolationOptions o;
    o.map_name = "mp_isolation";
    o.roots.push_back({0, p.assets[0].guid});
    MapAssetIsolationResult result;
    std::string error;
    require(isolate_map_assets(std::span<const Package>(&p, 1), o, result, error), error);
    require(result.structurally_valid && !result.engine_ready && result.identities.size() == 1,
            "Native isolation result flags/count wrong");
    auto output = parse_normalized_rpak("private.rpak", result.files[0].bytes);
    require(output.assets[0].guid != p.assets[0].guid &&
                output.view()
                        .cstring(output.segments[output.view().u32(output.assets[0].header.offset + 8)].file_offset +
                                 output.view().u32(output.assets[0].header.offset + 12))
                        .find("mrvn/") != std::string::npos,
            "Texture identity/name was not privatized");
    require(output.view().slice(output.assets[0].data.offset, 16).bytes[0] == 127, "Texture payload changed");
    auto damaged = result;
    damaged.files[0].bytes.back() ^= 1;
    require(!validate_map_asset_isolation(damaged, error), "Changed isolated package passed receipt check");
    auto malformed = result;
    auto decoded = parse_normalized_rpak("private.rpak", malformed.files[0].bytes);
    auto old_hash = sha256_hex(malformed.files[0].bytes);
    put(malformed.files[0].bytes, std::size_t(decoded.assets[0].header.offset + 24), 17);
    auto hash_at = malformed.receipt_json.find(old_hash);
    malformed.receipt_json.replace(hash_at, old_hash.size(), sha256_hex(malformed.files[0].bytes));
    require(!validate_map_asset_isolation(malformed, error),
            "Malformed texture header accepted despite valid file hash");
    auto sentinel = result.receipt_json;
    p.assets[0].version = 9;
    require(!isolate_map_assets(std::span<const Package>(&p, 1), o, result, error) && result.receipt_json == sentinel,
            "Unsupported isolation was not transactional");
    p = texture();
    p.assets[0].dependencies.push_back(1);
    o.roots[0].guid = 1;
    require(!isolate_map_assets(std::span<const Package>(&p, 1), o, result, error), "Missing isolation root accepted");
    std::atomic_bool cancelled{true};
    o.roots[0].guid = p.assets[0].guid;
    o.cancel = &cancelled;
    require(!isolate_map_assets(std::span<const Package>(&p, 1), o, result, error), "Cancelled isolation accepted");
    test_dropped_assets();
    test_event_assets();
    test_event_settings();
}
}
