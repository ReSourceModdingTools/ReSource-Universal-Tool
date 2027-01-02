#include "formats/contextual_export.hpp"
#include "formats/structured.hpp"
#include <bit>
#include <array>
namespace rsr
{
void test_structured()
{
    auto package = []() {
        Package p;
        p.format = "rpak";
        p.storage = rsr::fixture_storage(2048);
        p.segments.push_back({0, 2048});
        return p;
    };
    auto put = [](Package &p, std::size_t at, std::uint64_t value, unsigned n = 4) {
        for (unsigned i = 0; i < n; ++i)
            rsr::fixture_bytes(p.storage).at(at + i) = static_cast<std::uint8_t>(value >> (i * 8));
    };
    auto pointer = [&](Package &p, std::size_t field, std::uint32_t offset) {
        put(p, field, 0);
        put(p, field + 4, offset);
    };
    auto string = [](Package &p, std::size_t at, std::string_view s) {
        for (std::size_t i = 0; i < s.size(); ++i)
            rsr::fixture_bytes(p.storage).at(at + i) = static_cast<std::uint8_t>(s[i]);
    };
    auto need = [](bool ok) {
        if (!ok)
            throw Error("structured fixture mismatch");
    };
    auto rejected = [&](const Package &p, const Asset &a) {
        need(!structured_blocker(p, a).empty());
    };
    auto p = package();
    Asset a;
    a.type = "wepn";
    a.version = 1;
    a.guid = 1;
    a.header = {0, 32};
    pointer(p, 0, 256);
    string(p, 256, "weapon/test");
    pointer(p, 8, 64);
    pointer(p, 64, 280);
    string(p, 280, "root");
    put(p, 76, 3, 2);
    pointer(p, 80, 320);
    pointer(p, 320, 300);
    string(p, 300, "count");
    put(p, 332, 0);
    put(p, 336, 42, 8);
    pointer(p, 344, 308);
    string(p, 308, "speed");
    put(p, 356, 1);
    put(p, 360, std::bit_cast<std::uint32_t>(1.5f));
    pointer(p, 368, 400);
    string(p, 400, "label");
    put(p, 380, 2);
    pointer(p, 384, 416);
    string(p, 416, "hello");
    auto w = preview_structured(p, a);
    need(w.fields == 3 && w.text.find("1.5") != std::string::npos && w.text.find("hello") != std::string::npos);
    a.type = "impa";
    need(export_structured(p, a).files.size() == 1);
    put(p, 380, 99);
    rejected(p, a);
    p = package();
    a.type = "stgs";
    a.header = {0, 72};
    put(p, 0, 2, 8);
    pointer(p, 8, 512);
    pointer(p, 16, 800);
    string(p, 800, "settings/test");
    put(p, 56, 64);
    Asset layout;
    layout.guid = 2;
    layout.type = "stlt";
    layout.version = 0;
    layout.header = {64, 72};
    p.assets.push_back(layout);
    pointer(p, 64, 820);
    string(p, 820, "layout/test");
    pointer(p, 72, 288);
    pointer(p, 80, 256);
    put(p, 88, 2);
    put(p, 92, 2);
    pointer(p, 120, 384);
    pointer(p, 128, 160);
    put(p, 256, 0, 2);
    put(p, 260, 1, 2);
    put(p, 288, 9, 2);
    put(p, 290, 0, 2);
    put(p, 292, 0);
    put(p, 296, 2, 2);
    put(p, 298, 8, 2);
    put(p, 300, 8);
    string(p, 384, "entries");
    string(p, 392, "speed");
    // One child layout, with a single integer at offset zero.
    pointer(p, 168, 320);
    pointer(p, 176, 272);
    put(p, 184, 1);
    put(p, 188, 1);
    put(p, 208, 4);
    pointer(p, 216, 420);
    string(p, 420, "value");
    put(p, 320, 1, 2);
    put(p, 512, 2);
    put(p, 516, 16);
    put(p, 520, std::bit_cast<std::uint32_t>(2.5f));
    put(p, 528, 7);
    put(p, 532, 9);
    auto settings = preview_structured(p, a);
    need(settings.fields == 4 && settings.text.find("dynamic_array") != std::string::npos &&
         settings.text.find("2.5") != std::string::npos);
    need(preview_structured(p, layout).fields == 3);
    {
        // Listed settings whose layout is in another package: that package is read again for them.
        auto owner = p, other = p;
        owner.format = other.format = "rpak";
        owner.path = "settings.rpak", other.path = "layout.rpak";
        owner.assets = {a};
        owner.assets[0].native_export = false;
        const std::vector<Package> files{owner, other};
        auto kept = files;
        refresh_contextual_eligibility(kept);
        // Contents for which there is room are kept: no package is read a 2nd time. Without room each is read once more.
        for (const std::uint64_t room : {std::uint64_t(0), UINT64_MAX})
        {
            auto listed = files;
            KeptContents contents(room);
            std::vector<ReleasedPackage> released;
            for (auto &file : listed)
                released.push_back(release_contents(file, &contents));
            std::atomic_size_t opened{0};
            refresh_released_eligibility(listed, released, [&](const fs::path &path) {
                ++opened;
                return files[path == files[0].path ? 0 : 1];
            });
            need(opened == (room ? 0u : 2u));
            need(kept[0].assets[0].native_export && listed[0].assets[0].native_export);
            need(listed[0].assets[0].name == kept[0].assets[0].name && listed[0].assets[0].blocker.empty());
            need(listed[0].storage->empty() && listed[1].storage->empty());
        }
    }
    put(p, 516, 63);
    rejected(p, a);

    // Nested native dynamic payloads are relative to the current element, but
    // remain bounded by the ORIGINAL STGS allocation rather than its stride.
    p = package();
    a.type = "stgs";
    a.version = 1;
    a.guid = 1;
    a.header = {0, 72};
    put(p, 0, 2, 8);
    pointer(p, 8, 1024);
    put(p, 56, 256);
    layout.guid = 2;
    layout.header = {64, 72};
    p.assets = {layout};
    auto layout_field = [&](unsigned h, unsigned fields, unsigned map, unsigned names, unsigned type, unsigned stride) {
        pointer(p, h + 8, fields);
        pointer(p, h + 16, map);
        put(p, h + 24, 1);
        put(p, h + 28, 1);
        put(p, h + 48, stride);
        pointer(p, h + 56, names);
        put(p, fields, type, 2);
        put(p, map, 0, 2);
    };
    layout_field(64, 400, 500, 600, 9, 8);
    pointer(p, 128, 160);
    string(p, 600, "outer");
    layout_field(160, 416, 504, 608, 9, 8);
    pointer(p, 224, 256);
    string(p, 608, "inner");
    layout_field(256, 432, 508, 616, 1, 4);
    string(p, 616, "value");
    put(p, 1024, 2);
    put(p, 1028, 32);
    put(p, 1056, 1);
    put(p, 1060, 128);
    put(p, 1064, 1);
    put(p, 1068, uint32_t(-24));
    put(p, 1184, 42);
    put(p, 1040, 99);
    const auto nativeBefore = rsr::fixture_bytes(p.storage);
    auto nested = preview_structured(p, a);
    need(nested.fields == 5 && nested.text.find("42") != std::string::npos &&
         nested.text.find("99") != std::string::npos && rsr::fixture_bytes(p.storage) == nativeBefore);
    auto externalValues = p;
    externalValues.assets.clear();
    auto externalLayout = p;
    std::array<Package, 2> loaded{externalValues, externalLayout};
    need(!structured_blocker(externalValues, a).empty() && structured_blocker(loaded, loaded[0], a).empty());
    need(preview_structured(loaded, loaded[0], a).text == nested.text &&
         export_structured(loaded, loaded[0], a).files.size() == 1);
    put(p, 1060, 300);
    rejected(p, a);
    put(p, 1060, 128);
    put(p, 1068, uint32_t(-2000));
    rejected(p, a);
    put(p, 1064, 0);
    put(p, 1068, 0xffffffff);
    need(structured_blocker(p, a).empty());
    p = package();
    a.type = "rson";
    a.version = 1;
    a.header = {0, 16};
    put(p, 0, 4098);
    put(p, 4, 2);
    pointer(p, 8, 32);
    pointer(p, 32, 64);
    pointer(p, 40, 80);
    string(p, 64, "one");
    string(p, 80, "two");
    auto rson = preview_structured(p, a);
    need(rson.fields == 2 && rson.text.find("[\"one\",\"two\"]") != std::string::npos);
    put(p, 0, 123);
    rejected(p, a);
    put(p, 0, 4098);
    put(p, 12, 2047);
    rejected(p, a);
    // An object root: fields are linked, and an array keeps its type when its values alone would give another one.
    p = package();
    put(p, 0, 8);
    put(p, 4, 1);
    pointer(p, 8, 64);
    pointer(p, 64, 512); // text
    put(p, 72, 2);
    put(p, 76, 1);
    pointer(p, 80, 520);
    pointer(p, 88, 104);
    pointer(p, 104, 528); // numbers
    put(p, 112, 0x1040);
    put(p, 116, 2);
    pointer(p, 120, 600);
    pointer(p, 128, 144);
    pointer(p, 136, 64);
    pointer(p, 144, 536); // mixed array of 1 integer
    put(p, 152, 0x1004);
    put(p, 156, 1);
    pointer(p, 160, 640);
    pointer(p, 168, 184);
    pointer(p, 176, 104);
    pointer(p, 184, 544); // double
    put(p, 192, 0x100);
    put(p, 196, 1);
    put(p, 200, std::bit_cast<std::uint64_t>(2.0), 8);
    pointer(p, 216, 144);
    string(p, 512, "name");
    string(p, 520, "value");
    string(p, 528, "list");
    string(p, 536, "one");
    string(p, 544, "real");
    put(p, 600, 5, 8);
    put(p, 608, std::uint64_t(-7), 8);
    put(p, 640, 0x20);
    put(p, 644, 1);
    put(p, 648, 3, 8);
    need(preview_structured(p, a).text.find(
             "{\"name\":\"value\",\"list\":[5,-7],\"one\":{\"$tag\":4100,\"$values\":[3]},\"real\":2.0}") !=
         std::string::npos);
    pointer(p, 208, 64); // the last field points back to the first
    rejected(p, a);
}
}
