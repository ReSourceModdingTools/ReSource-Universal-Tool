// Export widget images as independent Season 3 HUD widgets backed by one UIMG atlas.
std::string export_rui_native_image(const fs::path &input, const fs::path &parent)
{
    auto images = load_atlas_images({input});
    if (images.size() != 1)
        throw Error("This is not a flat picture. Choose another one.");
    auto pixels = sha256_hex(images.front().rgba);
    const auto tag =
        std::to_string(images.front().width) + "x" + std::to_string(images.front().height) + "_" + pixels.substr(0, 20);
    const auto imagePath = "rui/resource/images/" + tag;
    const auto atlasName = "rui_image_" + tag;
    images.front().name = imagePath;
    export_atlas(create_atlas(std::move(images)), parent / path_utf8(atlasName), atlasName);
    return imagePath;
}

struct RuiHudImage
{
    fs::path source;
    std::array<double, 4> bounds;
    std::string color;
};

std::string export_rui_hud_images(const fs::path &parent, const std::string &projectName, const std::string &identity,
                                  double width, double height, const std::vector<RuiHudImage> &layers)
{
    std::string stem = "rui_images_";
    for (const unsigned char c : lower(projectName))
    {
        if (stem.size() >= 34)
            break;
        stem += ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ? char(c) : '_';
    }
    const auto identityBytes = std::span(reinterpret_cast<const uint8_t *>(identity.data()), identity.size());
    stem += "_" + sha256_hex(identityBytes).substr(0, 12);
    const auto directory = parent / path_utf8(stem);
    const auto show = stem + "_Show";
    const auto hide = stem + "_Hide";
    std::map<fs::path, std::string> names;
    std::vector<AtlasImage> images;
    std::ostringstream script;
    script.imbue(std::locale::classic());
    script.setf(std::ios::fixed, std::ios::floatfield);
    script.precision(8);
    script << "// Install the atlas RPAK and register this as a client script.\n"
           << "// script_client " << show << "()\n"
           << "// script_client " << hide << "()\n"
           << "global function " << show << "\nglobal function " << hide << "\n\n"
           << "struct\n{\n    array<var> widgets\n    array<var> topologies\n} file\n\n"
           << "void function AddImage( asset image, float x, float y, float w, float h, vector tint, int sort )\n"
           << "{\n"
           << "    var topo = RuiTopology_CreatePlane( <x, y, 0>, <w, 0, 0>, <0, h, 0>, false )\n"
           << "    file.topologies.append( topo )\n"
           << "    var widget = RuiCreate( $\"ui/basic_image.rpak\", topo, RUI_DRAW_HUD, sort )\n"
           << "    if ( widget == null )\n"
           << "        throw \"Could not create the stock basic_image RUI\"\n"
           << "    file.widgets.append( widget )\n"
           << "    RuiSetResolution( widget, w, h )\n"
           << "    RuiSetImage( widget, \"basicImage\", image )\n"
           << "    RuiSetFloat3( widget, \"basicImageColor\", tint )\n"
           << "    RuiSetFloat( widget, \"basicImageAlpha\", 1.0 )\n"
           << "}\n\nvoid function " << hide << "()\n{\n"
           << "    foreach ( widget in file.widgets )\n        RuiDestroyIfAlive( widget )\n"
           << "    foreach ( topo in file.topologies )\n        RuiTopology_Destroy( topo )\n"
           << "    file.widgets.clear()\n    file.topologies.clear()\n}\n\n"
           << "void function " << show << "()\n{\n    " << hide << "()\n"
           << "    UISize screen = GetScreenSize()\n"
           << "    float sw = float( screen.width )\n    float sh = float( screen.height )\n"
           << "    try\n    {\n";
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        const auto &layer = layers[i];
        auto [key, inserted] = names.try_emplace(fs::canonical(layer.source));
        if (inserted)
        {
            key->second = "rui/resource/" + stem + "/image_" + std::to_string(images.size() + 1);
            auto decoded = load_atlas_images({key->first});
            if (decoded.size() != 1)
                throw Error("A file holds more than a flat picture. Choose another one.");
            decoded.front().name = key->second;
            images.push_back(std::move(decoded.front()));
        }
        const auto &rect = layer.bounds;
        const auto &hex = layer.color;
        if (hex.size() != 7 || hex[0] != '#' ||
            hex.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
            throw Error("RUI layer color must be #RRGGBB: " + hex);
        const auto rgb = std::stoul(hex.substr(1), nullptr, 16);
        auto channel = [&](unsigned shift) {
            return double((rgb >> shift) & 255) / 255.0;
        };
        script << "        AddImage( $\"" << key->second << "\", "
               << "sw * " << rect[0] / width << ", sh * " << rect[1] / height << ", "
               << "sw * " << (rect[2] - rect[0]) / width << ", sh * " << (rect[3] - rect[1]) / height << ", <"
               << channel(16) << ", " << channel(8) << ", " << channel(0) << ">, RUI_SORT_SCREENFADE + " << i + 1
               << " )\n";
    }
    script << "    }\n    catch ( error )\n    {\n        " << hide << "()\n        throw error\n    }\n}\n";
    const auto text = script.str();
    export_atlas(create_atlas(std::move(images)), directory, stem, {{stem + ".nut", Bytes(text.begin(), text.end())}});
    return path_text(directory, false);
}
