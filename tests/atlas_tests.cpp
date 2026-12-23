#include "formats/atlas.hpp"
#include "formats/texture_export_options.hpp"
#include <formats/core/render/preview/efct_sheet_data.h>
#include <rapidjson/document.h>
#include <chrono>
#include <fstream>
namespace rsr
{
namespace
{
void check(bool value, const char *text)
{
    if (!value)
        throw Error(std::string("Atlas test: ") + text);
}
template <class F> void fails(F action)
{
    bool caught = false;
    try
    {
        action();
    }
    catch (const std::exception &)
    {
        caught = true;
    }
    check(caught, "invalid request accepted");
}
AtlasImage image(std::string name, unsigned width, unsigned height)
{
    AtlasImage i;
    i.name = name;
    i.width = width;
    i.height = height;
    i.rgba.resize(std::size_t(width) * height * 4);
    for (std::size_t p = 0; p < i.rgba.size(); p += 4)
    {
        i.rgba[p] = 123;
        i.rgba[p + 1] = 45;
        i.rgba[p + 2] = 67;
        i.rgba[p + 3] = p % 8 ? 128 : 0;
    }
    return i;
}
}
void test_atlas()
{
    auto a = create_atlas({image("a", 19, 13), image("b", 24, 21), image("c", 9, 17)});
    auto again = create_atlas(a.images, a.options);
    check(a.rgba == again.rgba, "packing is not deterministic");
    for (auto &r : a.rects)
    {
        check(r.x >= 4 && r.y >= 4 && r.x + r.width + 4 <= a.width && r.y + r.height + 4 <= a.height,
              "padding outside canvas");
        auto &i = a.images[r.input];
        auto at = (std::size_t(r.y) * a.width + r.x) * 4;
        check(std::equal(i.rgba.begin(), i.rgba.begin() + 4, a.rgba.begin() + at),
              "RGBA including transparent pixels changed");
        check(std::equal(i.rgba.begin(), i.rgba.begin() + 4, a.rgba.begin() + at - 4), "edge extrusion incorrect");
        for (auto &other : a.rects)
            if (r.input != other.input)
                check(r.x + r.width + 4 <= other.x - 4 || other.x + other.width + 4 <= r.x - 4 ||
                          r.y + r.height + 4 <= other.y - 4 || other.y + other.height + 4 <= r.y - 4,
                      "padded rectangles overlap");
    }
    AtlasOptions rectangular;
    rectangular.custom_width = 100;
    rectangular.custom_height = 70;
    auto rectangle = create_atlas(a.images, rectangular);
    check(rectangle.width == 100 && rectangle.height == 70, "non-power-of-two rectangular canvas");
    AtlasOptions reserved;
    reserved.existing_ui_entries = 8192;
    fails([&] { create_atlas({image("a", 1, 1)}, reserved); });
    reserved.expanded_ui_registry = true;
    check(create_atlas({image("a", 1, 1)}, reserved).images.size() == 1, "expanded registry profile");
    check(a.rgba[3] == 0, "empty canvas is not transparent");
    fails([&] { create_atlas({image("same", 2, 2), image("SAME", 2, 2)}); });
    fails([&] {
        AtlasOptions o;
        o.size = 64;
        create_atlas({image("too-big", 60, 60)}, o);
    });
    fails([&] {
        AtlasOptions o;
        o.extrusion = 5;
        create_atlas(a.images, o);
    });
    AtlasOptions options;
    options.mode = AtlasMode::particles;
    fails([&] { create_atlas(a.images, options); });
    options.duration = 0;
    fails([&] { create_atlas({image("frame", 2, 2)}, options); });
    options.duration = 1;
    std::vector<AtlasImage> tooMany;
    for (unsigned i = 0; i < 257; ++i)
        tooMany.push_back(image("frame" + std::to_string(i), 1, 1));
    fails([&] { create_atlas(tooMany, options); });
    auto root = fs::temp_directory_path() /
                path_utf8("rsr-atlas-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(root);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{root};
    auto png = encode_texture_png(a.width, a.height, a.rgba);
    auto p = root / "roundtrip.png";
    {
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char *>(png.data()), png.size());
    }
    auto decoded = load_atlas_images({p});
    check(decoded.size() == 1 && decoded[0].rgba == a.rgba, "PNG alpha round trip");
    export_atlas(a, root / "ui", "test_ui");
    auto manifest = read_file(root / "ui/build.json");
    rapidjson::Document d;
    d.Parse(reinterpret_cast<const char *>(manifest.data()), manifest.size());
    check(!d.HasParseError() && d["keepDevOnly"].GetBool(), "dev mode missing");
    check(d["files"].Size() == 1 && d["files"][0]["unkCount"].GetUint() == 0, "UIMG resident recipe contract");
    // StagedExport merges into an existing directory: re-export replaces same-named files only.
    {
        std::ofstream keep(root / "ui/keep.txt", std::ios::binary);
        keep << "user";
    }
    export_atlas(a, root / "ui", "test_ui");
    check(fs::exists(root / "ui/keep.txt") && fs::exists(root / "ui/build.json"), "re-export merge contract");
    {
        std::ofstream file(root / "not_a_directory", std::ios::binary);
        file << "x";
    }
    fails([&] { export_atlas(a, root / "not_a_directory", "test_ui"); });
    auto particles = create_atlas({image("frame0", 8, 8), image("frame1", 8, 8)}, options);
    export_atlas(particles, root / "particles", "test_particles");
    auto txan = read_file(root / "particles/texture_anim/test_particles.txan");
    auto sheet = EfctSheetData::Decode(std::span<const std::uint8_t>(txan).subspan(16, 12), 1,
                                       std::span<const std::uint8_t>(txan).subspan(28), 2);
    check(sheet.slots == Bytes({0, 1}), "TXAN frame order");
    auto dds = read_file(root / "particles/texture/atlases/test_particles.dds");
    View v{dds};
    check(v.u32(12) == 8 && v.u32(16) == 8 && v.u32(140) == 2 && dds.size() == 148 + 2 * 8 * 8 * 4,
          "DDS array header/payload");
}
}
