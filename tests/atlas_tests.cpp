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
    // A saved sheet opens again as it was, and what opened builds the same sheet.
    {
        fs::create_directories(root / "images");
        const auto save_png = [&](const char *file, unsigned width, unsigned height) {
            const auto picture = image(file, width, height);
            const auto data = encode_texture_png(width, height, picture.rgba);
            const auto path = root / "images" / file;
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(data.data()), data.size());
            return path;
        };
        // Sizes that pack in another order than the sources have.
        const std::vector<fs::path> files{save_png("small.png", 8, 8), save_png("wide.png", 40, 12),
                                          save_png("tall.png", 12, 40)};
        const auto reopen = [&](AtlasOptions wanted, const char *name) {
            auto images = load_atlas_images(files);
            for (std::size_t i = 0; i < images.size(); ++i)
                images[i].name = "named/image_" + std::to_string(i);
            const auto saved = create_atlas(images, wanted);
            export_atlas(saved, root / name, name);
            const auto opened = open_atlas(root / name / (std::string(name) + ".atlas.json"));
            check(opened.name == name && opened.missing.empty() && opened.sources.size() == files.size(),
                  "saved sheet: name or images changed");
            for (std::size_t i = 0; i < files.size(); ++i)
                check(fs::equivalent(opened.sources[i], files[i]) && opened.names[i] == images[i].name,
                      "saved sheet: order or image names changed");
            const auto &o = opened.options;
            check(o.mode == wanted.mode && o.padding == wanted.padding && o.extrusion == wanted.extrusion &&
                      o.srgb == wanted.srgb && o.expanded_ui_registry == wanted.expanded_ui_registry &&
                      o.existing_ui_entries == wanted.existing_ui_entries,
                  "saved sheet: settings changed");
            if (wanted.mode == AtlasMode::particles)
                check(o.duration == wanted.duration && o.loop == wanted.loop, "saved sheet: length or loop changed");
            auto again_images = load_atlas_images(opened.sources);
            for (std::size_t i = 0; i < again_images.size(); ++i)
                again_images[i].name = opened.names[i];
            check(create_atlas(again_images, o).rgba == saved.rgba, "saved sheet builds another sheet");
        };
        AtlasOptions pictures;
        pictures.padding = 6;
        pictures.extrusion = 2;
        pictures.srgb = false;
        pictures.expanded_ui_registry = true;
        pictures.existing_ui_entries = 17;
        reopen(pictures, "saved_ui");
        for (const auto &path : files)
        { // the frames of an animation have 1 size
            const auto name = path.filename().string();
            save_png(name.c_str(), 16, 16);
        }
        AtlasOptions animated;
        animated.mode = AtlasMode::particles;
        animated.duration = 2.5f;
        animated.loop = false;
        reopen(animated, "saved_frames");
        fs::remove(files[1]);
        const auto partial = open_atlas(root / "saved_ui/saved_ui.atlas.json");
        check(partial.sources.size() == 2 && partial.missing == std::vector<std::string>{"named/image_1"} &&
                  partial.names[1] == "named/image_2",
              "saved sheet: a missing image is not reported");
        fs::remove(files[0]);
        fs::remove(files[2]);
        fails([&] { open_atlas(root / "saved_ui/saved_ui.atlas.json"); });
        fails([&] { open_atlas(root / "ui/build.json"); });
    }
}
}
