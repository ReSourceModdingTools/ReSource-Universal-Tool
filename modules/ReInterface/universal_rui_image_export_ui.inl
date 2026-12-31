// Export widget images as independent Season 3 HUD widgets backed by one UIMG atlas.
constexpr std::string_view kRuiOwnPicture = "rui/resource/images/";

// The picture under its name in the game, which follows from its pixels.
AtlasImage rui_own_picture(const fs::path &file)
{
    auto images = load_atlas_images({file});
    if (images.size() != 1)
        throw Error("This is not a flat picture. Choose another one.");
    auto &image = images.front();
    image.name = std::string(kRuiOwnPicture) + std::to_string(image.width) + "x" + std::to_string(image.height) + "_" +
                 sha256_hex(image.rgba).substr(0, 20);
    return std::move(image);
}
std::string rui_own_picture_package(const std::string &name)
{
    return "rui_image_" + name.substr(name.rfind('/') + 1);
}
bool rui_uses_picture(const J &project, const std::string &name)
{
    if (project.HasMember("image_defaults") && project["image_defaults"].IsObject())
        for (auto row = project["image_defaults"].MemberBegin(); row != project["image_defaults"].MemberEnd(); ++row)
            if (row->value.IsString() && name == row->value.GetString())
                return true;
    return false;
}
/* "own_pictures" of a project: the name in the game and the file, which is the picture itself until the project is
   saved and its package afterwards. Packs the pictures in use into `folder`, or takes their packages along. */
void pack_rui_own_pictures(J &project, const fs::path &from, const fs::path &folder)
{
    if (!project.HasMember("own_pictures"))
        return;
    auto &alloc = project.GetAllocator();
    V packed(rapidjson::kObjectType);
    for (auto row = project["own_pictures"].MemberBegin(); row != project["own_pictures"].MemberEnd(); ++row)
    {
        const std::string name = row->name.GetString();
        if (!rui_uses_picture(project, name))
            continue;
        const auto file = from / path_utf8(row->value.GetString());
        std::error_code error;
        if (!fs::is_regular_file(file, error))
            throw Error("Your picture " + path_text(file, false) + " is missing. Choose it again.");
        const auto stem = rui_own_picture_package(name);
        const auto package = folder / path_utf8(stem + ".rpak");
        if (lower(path_text(file.extension())) == ".rpak")
            fs::copy_file(file, package);
        else
        {
            auto image = rui_own_picture(file);
            image.name = name;
            std::vector<AtlasImage> images;
            images.push_back(std::move(image));
            const auto work = folder / path_utf8(stem);
            export_atlas(create_atlas(std::move(images)), work, stem);
            pack_manifest(work / "build.json", pack_tool());
            fs::rename(work / "packed" / package.filename(), package);
            fs::remove_all(work, error);
        }
        packed.AddMember(V(name.c_str(), alloc), V((stem + ".rpak").c_str(), alloc), alloc);
    }
    project.RemoveMember("own_pictures");
    if (!packed.ObjectEmpty())
        project.AddMember("own_pictures", packed, alloc);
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
