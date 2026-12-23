// VGUI screens and live cameras for map_scripts.inl (keys: formats/map_scripts.hpp). Included inside
// rsr::map::scripts after map_world_rui_script.inl, whose helpers it uses.
// Shipped callers followed: cl_mapspawn.gnut FS_CreateCameraTest (point camera, monitor image, world VGUI screen),
// client/cl_main_hud.nut Create_Hud (screen axes) and client/cl_pip.gnut (monitor slots).
namespace
{
// The game's KeyValues text as nested blocks: scripts/vgui_screens.txt and the .res layouts it names.
struct VguiBlock
{
    std::string name; // as written
    std::map<std::string, std::string> values; // lower case names
    std::map<std::string, VguiBlock> blocks;
};
std::string vgui_lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
VguiBlock vgui_blocks(const std::string &text)
{
    std::size_t at = 0;
    // Next word; quoted tells a "{" in quotes from a brace.
    const auto word = [&](bool &quoted) -> std::optional<std::string> {
        for (;;)
        {
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
                ++at;
            if (text.compare(at, 2, "//") != 0)
                break;
            at = (std::min)(text.find('\n', at), text.size());
        }
        quoted = false;
        if (at >= text.size())
            return std::nullopt;
        if (text[at] == '"')
        {
            quoted = true;
            const auto end = (std::min)(text.find('"', at + 1), text.size());
            auto out = text.substr(at + 1, end - at - 1);
            at = (std::min)(end + 1, text.size());
            return out;
        }
        if (text[at] == '{' || text[at] == '}')
            return std::string(1, text[at++]);
        const auto begin = at;
        while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && text[at] != '{' && text[at] != '}' &&
               text[at] != '"')
            ++at;
        return text.substr(begin, at - begin);
    };
    VguiBlock root;
    std::vector<VguiBlock *> open{&root};
    bool quoted = false;
    for (auto name = word(quoted); name; name = word(quoted))
    {
        if (!quoted && *name == "}")
        {
            if (open.size() > 1)
                open.pop_back();
            continue;
        }
        const auto key = vgui_lower(*name);
        auto value = word(quoted);
        // [$CONDITION] belongs to the entry before it.
        while (value && !quoted && value->starts_with("[$"))
            value = word(quoted);
        if (!value)
            break;
        if (!quoted && *value == "{")
        {
            open.push_back(&open.back()->blocks[key]);
            open.back()->name = *name;
        }
        else
            open.back()->values[key] = *value;
    }
    return root;
}
std::optional<VguiBlock> vgui_layout(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    return vgui_blocks({std::istreambuf_iterator<char>(in), {}});
}
// The self-test's own game folder; empty: the installed game.
std::filesystem::path vgui_test_folder;
// A screen as the game reads it: its pixel size and the elements of its layout.
struct VguiScreen
{
    double width = 0, height = 0;
    std::map<std::string, VguiBlock> elements; // lower case names
};
std::string vgui_value(const VguiBlock &block, const std::string &key, const std::string &absent)
{
    const auto found = block.values.find(key);
    return found == block.values.end() ? absent : found->second;
}
// Element control types that only draw a material. Text and nested RUIs of a world screen go into a RUI draw list whose
// context the main view never sets, and the game crashes on it.
bool vgui_draws_material(const VguiBlock &element)
{
    const auto control = vgui_lower(vgui_value(element, "controlname", ""));
    return control == "imagepanel" || control == "materialimage";
}
bool vgui_draws_text(const VguiBlock &element)
{
    return element.values.contains("labeltext") || vgui_lower(vgui_value(element, "controlname", "")) == "label";
}
// The layout decides which elements a world screen may paint, so a screen whose layout cannot be read is refused.
VguiScreen read_vgui_screen(const std::string &screen, const std::map<std::string, std::string> &set, const std::string &label)
{
    const auto game = vgui_test_folder.empty() ? environment_game_folder() : vgui_test_folder;
    if (game.empty())
        fail(label + " VGUI screen \"" + screen + "\" needs the game folder: its layout is read from scripts/vgui_screens.txt");
    const auto platform = game / "platform";
    const auto list = vgui_layout(platform / "scripts" / "vgui_screens.txt");
    if (!list || list->blocks.empty())
        fail(label + " VGUI screen \"" + screen + "\": the game folder has no readable platform/scripts/vgui_screens.txt");
    const auto &screens = list->blocks.begin()->second.blocks;
    const auto found = screens.find(vgui_lower(screen));
    if (found == screens.end())
        fail(label + " VGUI screen \"" + screen + "\" is not in the game's scripts/vgui_screens.txt");
    const auto file = vgui_value(found->second, "resfile", "");
    const auto layout = file.empty() ? std::nullopt : vgui_layout(platform / std::filesystem::path(file));
    if (!layout || layout->blocks.empty())
        fail(label + " VGUI screen \"" + screen + "\": its layout \"" + file + "\" is not a readable file of the game");
    VguiScreen out;
    out.width = numbers(vgui_value(found->second, "pixelswide", ""), 1, label + " VGUI screen pixelswide")[0];
    out.height = numbers(vgui_value(found->second, "pixelshigh", ""), 1, label + " VGUI screen pixelshigh")[0];
    if (!(out.width > 0 && out.height > 0))
        fail(label + " VGUI screen \"" + screen + "\" has no pixel size");
    out.elements = layout->blocks.begin()->second.blocks;
    for (const auto &[key, value] : set)
        if (const auto name = key.substr(0, key.rfind('.')); !out.elements.contains(vgui_lower(name)))
            fail(label + " VGUI screen \"" + screen + "\" has no element \"" + name + "\" (" + file + ")");
    return out;
}
struct VguiRect
{
    double x = 0, y = 0, width = 0, height = 0; // pixels from the upper left corner of the screen
};
// Where a layout puts an element: xpos ypos wide tall, from the screen's corner or from the element it is pinned to.
VguiRect vgui_rect(const VguiScreen &screen, const VguiBlock &element, const std::string &label, std::size_t depth = 0)
{
    if (depth > screen.elements.size())
        fail(label + ": the layout pins elements to each other in a circle");
    const auto pixels = [&](const std::string &key, double whole) {
        const auto text = vgui_value(element, key, "0");
        const bool percent = text.starts_with('%');
        const auto v = numbers(percent ? text.substr(1) : text, 1, label + " layout " + element.name + " " + key)[0];
        return percent ? v * whole / 100 : v;
    };
    VguiRect r{pixels("xpos", screen.width), pixels("ypos", screen.height), pixels("wide", screen.width),
               pixels("tall", screen.height)};
    const auto sibling = screen.elements.find(vgui_lower(vgui_value(element, "pin_to_sibling", "")));
    if (sibling == screen.elements.end())
        return r;
    // Corner names: TOP_LEFT, TOP, TOP_RIGHT, LEFT, CENTER, RIGHT, BOTTOM_LEFT, BOTTOM, BOTTOM_RIGHT.
    const auto corner = [&](const std::string &key, const VguiRect &of) {
        const auto name = vgui_lower(vgui_value(element, key, "top_left"));
        const auto along = [&](const char *low, const char *high) {
            return name.find(low) != name.npos ? 0.0 : name.find(high) != name.npos ? 1.0 : 0.5;
        };
        return std::pair{of.width * along("left", "right"), of.height * along("top", "bottom")};
    };
    const auto to = vgui_rect(screen, sibling->second, label, depth + 1);
    const auto from = corner("pin_corner_to_sibling", r), at = corner("pin_to_sibling_corner", to);
    r.x += to.x + at.first - from.first;
    r.y += to.y + at.second - from.second;
    return r;
}
// The game's own text of materials/<image>.vmt: the loose file, then the VPKs. Empty when it has none.
std::string vgui_material_text(const std::filesystem::path &game, const std::string &image)
{
    auto member = "materials/" + vgui_lower(image) + ".vmt";
    std::replace(member.begin(), member.end(), '\\', '/');
    if (std::ifstream in(game / "platform" / std::filesystem::path(member), std::ios::binary); in)
        return {std::istreambuf_iterator<char>(in), {}};
    std::error_code ec;
    for (std::filesystem::directory_iterator it(game / "vpk", ec), end; !ec && it != end; it.increment(ec))
    {
        if (!vgui_lower(it->path().filename().string())
                 .ends_with("_" + std::string(RespawnMapVpkNaming::dir_part) + std::string(RespawnMapVpkNaming::extension)))
            continue;
        try
        {
            const auto package = rsr::open_vpk(it->path());
            for (const auto &asset : package.assets)
                if (vgui_lower(asset.name) == member)
                    if (const auto data = rsr::export_vpk(package, asset, false); !data.files.empty())
                        return {data.files.front().bytes.begin(), data.files.front().bytes.end()};
        }
        catch (const std::exception &)
        {
            // Another VPK may hold it.
        }
    }
    return {};
}
// True when nothing in the material lets the scene behind it through or skips the depth test.
bool vgui_opaque(const VguiBlock &material)
{
    for (const auto &[key, value] : material.values)
    {
        if ((key == "$translucent" || key == "$vertexalpha" || key == "$additive" || key == "$alphatest" || key == "$ignorez") &&
            value != "0")
            return false;
        if ((key == "$alpha" && std::strtod(value.c_str(), nullptr) < 1) ||
            (key == "resultvar" && vgui_lower(value).starts_with("$alpha")))
            return false;
    }
    return std::all_of(material.blocks.begin(), material.blocks.end(), [](const auto &b) { return vgui_opaque(b.second); });
}
bool vgui_opaque_image(const std::string &image)
{
    const auto game = vgui_test_folder.empty() ? environment_game_folder() : vgui_test_folder;
    std::error_code ec;
    static std::mutex guard;
    static std::map<std::tuple<std::filesystem::path, std::filesystem::file_time_type, std::string>, bool> known;
    const std::lock_guard lock(guard);
    const std::tuple key{game, std::filesystem::last_write_time(game / "vpk", ec), vgui_lower(image)};
    if (const auto found = known.find(key); found != known.end())
        return found->second;
    const auto material = vgui_blocks(vgui_material_text(game, image));
    // A patch material takes the rest of its values from another file.
    return known[key] = !material.blocks.empty() && !material.blocks.contains("patch") && vgui_opaque(material);
}
// The game's materials for camera pictures, 1 for each picture id: "$Texture2" "_rt_Camera<id>".
constexpr std::string_view vgui_camera_picture = "vgui/hud/vdu_hud_cam";
std::map<std::string, VguiBlock> vgui_camera_materials()
{
    const auto game = vgui_test_folder.empty() ? environment_game_folder() : vgui_test_folder;
    const auto prefix = "materials/" + std::string(vgui_camera_picture);
    const auto loose = (game / "platform" / std::filesystem::path(prefix)).parent_path();
    std::error_code ec;
    static std::mutex guard;
    static std::map<std::tuple<std::filesystem::path, std::filesystem::file_time_type, std::filesystem::file_time_type>,
                    std::map<std::string, VguiBlock>>
        known;
    const std::lock_guard lock(guard);
    const std::tuple key{game, std::filesystem::last_write_time(game / "vpk", ec), std::filesystem::last_write_time(loose, ec)};
    if (const auto found = known.find(key); found != known.end())
        return found->second;
    auto &out = known[key];
    // The picture id of a member, empty for any other file.
    const auto id_of = [&](std::string member) {
        member = vgui_lower(std::move(member));
        if (!member.starts_with(prefix) || !member.ends_with(".vmt"))
            return std::string();
        const auto id = member.substr(prefix.size(), member.size() - prefix.size() - 4);
        return id.find_first_not_of("0123456789") == id.npos ? id : std::string();
    };
    const auto folder = prefix.substr(0, prefix.rfind('/') + 1);
    for (std::filesystem::directory_iterator it(loose, ec), end; !ec && it != end; it.increment(ec))
        if (const auto id = id_of(folder + it->path().filename().string()); !id.empty())
            if (std::ifstream in(it->path(), std::ios::binary); in)
                out[id] = vgui_blocks({std::istreambuf_iterator<char>(in), {}});
    bool packed = false;
    ec.clear();
    for (std::filesystem::directory_iterator it(game / "vpk", ec), end; !packed && !ec && it != end; it.increment(ec))
    {
        if (!vgui_lower(it->path().filename().string())
                 .ends_with("_" + std::string(RespawnMapVpkNaming::dir_part) + std::string(RespawnMapVpkNaming::extension)))
            continue;
        try
        {
            const auto package = rsr::open_vpk(it->path());
            for (const auto &asset : package.assets)
                if (const auto id = id_of(asset.name); !id.empty())
                    if (const auto data = rsr::export_vpk(package, asset, false); !data.files.empty())
                    {
                        const auto &bytes = data.files.front().bytes;
                        out.try_emplace(id, vgui_blocks({bytes.begin(), bytes.end()})); // a loose file wins
                        packed = true;
                    }
        }
        catch (const std::exception &)
        {
            // Another VPK may hold them.
        }
    }
    return out;
}
std::string vgui_text(const VguiBlock &block, const std::string &indent = {})
{
    std::string out = indent + "\"" + block.name + "\"\n" + indent + "{\n";
    for (const auto &[key, value] : block.values)
        out += indent + "\t\"" + key + "\" \"" + value + "\"\n";
    for (const auto &[key, inner] : block.blocks)
        out += vgui_text(inner, indent + "\t");
    return out + indent + "}\n";
}
// The map's own camera pictures. The game's materials skip the depth test ("$ignorez"), so a picture paints over whatever
// stands in front of its screen; these are the same materials with the test. "solid" also takes the blending off, for a
// picture that fills its screen. Empty when the game's cannot be turned into that: the pictures then keep the game's.
// The packager puts them in the map VPK: the game never opens a loose .vmt.
std::vector<File> vgui_camera_files(const std::string &picture, bool solid)
{
    std::vector<File> out;
    for (auto &[id, material] : vgui_camera_materials())
    {
        // A patch material takes the rest of its values from another file.
        if (material.blocks.size() != 1 || material.blocks.contains("patch"))
            return {};
        auto shader = material.blocks.begin()->second;
        shader.values.erase("$ignorez");
        if (solid)
        {
            shader.values["$translucent"] = shader.values["$vertexalpha"] = "0";
            if (!vgui_opaque(shader))
                return {};
        }
        out.push_back({"materials/" + picture + id + ".vmt", vgui_text(shader)});
    }
    return out;
}
// True when the element lies over the whole screen at full alpha. A place or colour that cannot be read counts as open.
bool vgui_fills(const VguiScreen &screen, const VguiBlock &element, const std::string &label)
{
    if (!vgui_draws_material(element) || vgui_value(element, "scaleimage", "0") != "1")
        return false;
    try
    {
        const auto r = vgui_rect(screen, element, label);
        return r.x <= 0 && r.y <= 0 && r.x + r.width >= screen.width && r.y + r.height >= screen.height &&
               numbers(vgui_value(element, "drawcolor", "255 255 255 255"), 4, label)[3] >= 255;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
// True when the element hides everything behind the screen: it fills it with an opaque image.
bool vgui_covers(const VguiScreen &screen, const VguiBlock &element, const std::string &label)
{
    const auto image = vgui_value(element, "image", "");
    return !image.empty() && vgui_value(element, "visible", "1") != "0" && vgui_fills(screen, element, label) &&
           vgui_opaque_image(image);
}
// The text of an element as a world RUI on the element's place, just in front of the screen. The panel keeps the
// proportions the game gives ui/info_debug_text.rpak: 120 x 360 units at textScale 1 (client/cl_utility.gnut
// __Dev_CreateTextInfoPanel). Uses ang, right, up and org of the screen's block.
std::string vgui_text_rui(const VguiScreen &screen, const VguiBlock &element, const std::string &text, double units_wide,
                          const std::string &label)
{
    const auto r = vgui_rect(screen, element, label);
    if (!(r.width > 0 && r.height > 0))
        fail(label + " VGUI text element \"" + element.name + "\" has no size");
    const double scale = r.width / screen.width * units_wide / 120;
    return "        {\n            vector corner = org + right * " + number(r.x / screen.width) + " + up * " +
           number(1 - r.y / screen.height) + " - AnglesToForward( ang ) * 0.05\n            var topo = "
           "RuiTopology_CreatePlane( corner, AnglesToRight( ang ) * " + number(120 * scale) + ", AnglesToUp( ang ) * " +
           number(-360 * scale) + ", true )\n            var rui = RuiCreate( $\"ui/info_debug_text.rpak\", topo, "
           "RUI_DRAW_WORLD, 0 )\n            RuiSetString( rui, \"titleText\", " +
           (text.starts_with('#') ? "Localize( " + squirrel_string(text) + " )" : squirrel_string(text)) +
           " )\n            RuiSetString( rui, \"mainText\", \"\" )\n            RuiSetFloat3( rui, \"pos\", corner )\n"
           "            RuiSetFloat( rui, \"textScale\", " + number(scale) + " )\n        }\n";
}
constexpr std::string_view vgui_types = R"(
struct ResourceMapFeed
{
    entity screen
    bool idleSolid
    bool pictureSolid
    string picture
    var element
    asset idle
    array<vector> corners
}

struct ResourceMapCamera
{
    entity camera
    vector origin
    vector angles
    vector move
    vector pan
    float moveTime
    float panTime
    float range
    float nearest
    bool wanted
    bool refused
    bool admitted
    bool taking
    float taken = -1.0
    PIPSlotState ornull slot = null
    PIPSlotState ornull still = null
    array<ResourceMapFeed> feeds
}

struct ResourceMapPictures
{
    array<CaptureRoom> rooms
    int allRooms
    array<PIPSlotState> monitors
    array<PIPSlotState> targets
    array<PIPSlotState> kept
    int unused
    int moving
    bool learned
}
)";
// The engine draws PIP_NUM_MONITORS camera views a frame, shared with the game's own banner cards,
// which take one without checking (client/cl_pip.gnut BeginMovingPIP). Each card first reserves a capture room and waits
// while none is free (mp/sh_gladiator_cards.nut, sh_scene_capture.gnut). The cameras reserve from the same pool, so that
// the rooms left to the cards never outnumber the views left to them, and 1 room stays free while cameras hold any.
// With more cameras in sight than views, the nearest are live and the others take turns on 1 view: each turn ends in a
// still picture, taken the way the cards take theirs (CaptureStillPIPThenEndMovingPIPThread). A camera that has to give
// its view to a card also leaves a still behind.
// Still targets are shared with the cards too. The game hands out the first free one and keeps the list private, but a
// slot once handed out can be read for good. So the cameras learn the targets by using them while no card is at work,
// and always leave 1 known target free. That is enough because the game takes 1 still at a time, over several frames.
// Slots are never tested with SetMonitorId: a camera moved from one id to another leaves the first marked in use.
constexpr std::string_view vgui_camera_functions = R"(
float function ResourceMap_ThereAndBack( float time )
{
    return time > 0.0 ? 0.5 - 0.5 * deg_cos( 360.0 * Time() / time ) : 0.0
}

// Distance to the nearest screen of the camera that is ahead of the view and in range, below 0 for none.
float function ResourceMap_NearestScreen( ResourceMapCamera cam, entity player )
{
    float nearest = -1.0
    vector eye = player.EyePosition()
    vector view = player.GetViewVector()
    foreach ( ResourceMapFeed feed in cam.feeds )
        foreach ( vector corner in feed.corners )
        {
            float away = Distance( eye, corner )
            if ( DotProduct( corner - eye, view ) <= 0.0 || ( cam.range > 0.0 && away > cam.range ) )
                continue
            if ( nearest < 0.0 || away < nearest )
                nearest = away
        }
    return nearest
}

array<CaptureRoom> function ResourceMap_ReserveFreeRooms()
{
    array<CaptureRoom> rooms
    while ( IsCaptureRoomAvailable() )
        rooms.append( ReserveCaptureRoom() )
    return rooms
}

int function ResourceMap_CountFreeRooms()
{
    array<CaptureRoom> rooms = ResourceMap_ReserveFreeRooms()
    foreach ( CaptureRoom room in rooms )
        ReleaseCaptureRoom( room )
    return rooms.len()
}

// Views that are not blocked by a still picture of a card.
int function ResourceMap_UsableViews( ResourceMapPictures pictures )
{
    int usable = 0
    foreach ( PIPSlotState slot in pictures.monitors )
        if ( slot.status == pictures.unused || slot.status == pictures.moving )
            usable++
    return usable
}

int function ResourceMap_CountUnused( ResourceMapPictures pictures, array<PIPSlotState> slots )
{
    int count = 0
    foreach ( PIPSlotState slot in slots )
        if ( slot.status == pictures.unused )
            count++
    return count
}

// Rooms the cameras must hold so that the cards cannot need more views than "live" cameras leave.
int function ResourceMap_RoomsFor( ResourceMapPictures pictures, int live )
{
    int rooms = pictures.allRooms + live - ResourceMap_UsableViews( pictures )
    return live > 0 && rooms > 0 ? rooms : 0
}

// How many cameras can be live when the cards leave "rooms" of all rooms.
int function ResourceMap_LiveCameras( ResourceMapPictures pictures, int rooms )
{
    for ( int live = ResourceMap_UsableViews( pictures ); live > 0; live-- )
    {
        int held = ResourceMap_RoomsFor( pictures, live )
        if ( held == 0 || held < rooms )
            return live
    }
    return 0
}

// Holds the rooms "live" cameras need, false when the cards have them.
bool function ResourceMap_HoldRooms( ResourceMapPictures pictures, int live )
{
    int held = ResourceMap_RoomsFor( pictures, live )
    while ( pictures.rooms.len() > held )
        ReleaseCaptureRoom( pictures.rooms.pop() )
    while ( pictures.rooms.len() < held && IsCaptureRoomAvailable() )
        pictures.rooms.append( ReserveCaptureRoom() )
    return pictures.rooms.len() == held
}

int function ResourceMap_CountLive( array<ResourceMapCamera> cameras )
{
    int live = 0
    foreach ( ResourceMapCamera cam in cameras )
        if ( cam.slot != null )
            live++
    return live
}

// Runs once before the first card: every view is handed out and given back, so that its state can be read from then on.
void function ResourceMap_LearnViews( ResourceMapPictures pictures )
{
    array<entity> holders
    for ( int index = 0; index < PIP_NUM_MONITORS; index++ )
    {
        entity holder = CreateClientSidePointCamera( <0, 0, 0>, <0, 0, 0>, 70.0 )
        holders.append( holder )
        try
        {
            pictures.monitors.append( BeginMovingPIP( holder, -1 ) )
        }
        catch ( error )
        {
            // Another script has this view. It counts as taken.
        }
    }
    foreach ( PIPSlotState slot in pictures.monitors )
    {
        pictures.moving = slot.status
        ReleasePIP( slot )
        pictures.unused = slot.status
    }
    foreach ( entity holder in holders )
        holder.Destroy()
}

void function ResourceMap_ShowSlot( ResourceMapCamera cam, PIPSlotState slot )
{
    foreach ( ResourceMapFeed feed in cam.feeds )
    {
        if ( IsValid( feed.screen ) )
            feed.screen.SetTranslucent( !feed.pictureSolid )
        Hud_SetImage( feed.element, CastStringToAsset( feed.picture + PIPSlotState_GetSlotID( slot ) ) )
        Hud_SetVisible( feed.element, true )
    }
}

// Without a picture an element shows the image of its layout. The screen is set only when that image or the picture is
// opaque and fills it.
void function ResourceMap_ShowIdle( ResourceMapFeed feed )
{
    if ( IsValid( feed.screen ) )
        feed.screen.SetTranslucent( !feed.idleSolid )
    if ( feed.idle != $"" )
        Hud_SetImage( feed.element, feed.idle )
    Hud_SetVisible( feed.element, feed.idle != $"" )
}

void function ResourceMap_ReleaseKept( ResourceMapPictures pictures )
{
    while ( pictures.kept.len() > 0 )
        ReleasePIP( pictures.kept.pop() )
}

void function ResourceMap_DropStill( ResourceMapCamera cam )
{
    if ( cam.still == null )
        return
    ReleasePIP( expect PIPSlotState( cam.still ) )
    cam.still = null
    if ( cam.slot == null )
        foreach ( ResourceMapFeed feed in cam.feeds )
            ResourceMap_ShowIdle( feed )
}

void function ResourceMap_StartFeed( ResourceMapPictures pictures, ResourceMapCamera cam, bool learning )
{
    if ( ResourceMap_CountUnused( pictures, pictures.monitors ) == 0 )
        return
    try
    {
        cam.slot = BeginMovingPIP( cam.camera, -1 )
    }
    catch ( error )
    {
        // Another script took the views without a room. Each new try could lose the game one more.
        cam.refused = true
        return
    }
    ResourceMap_ShowSlot( cam, expect PIPSlotState( cam.slot ) )
    if ( cam.still != null && learning )
    {
        // Kept in use, so that the next turn is handed a target not seen before.
        pictures.kept.append( expect PIPSlotState( cam.still ) )
        cam.still = null
    }
    ResourceMap_DropStill( cam )
}

// Ends the thread below. The game's own cleanup in it frees the target and lets the next card take its still.
void function ResourceMap_CancelStill( ResourceMapCamera cam )
{
    if ( !cam.taking )
        return
    cam.taking = false
    Signal( expect PIPSlotState( cam.slot ), "CancelPIPSnapshot" )
}

void function ResourceMap_StopFeed( ResourceMapCamera cam )
{
    ResourceMap_CancelStill( cam )
    foreach ( ResourceMapFeed feed in cam.feeds )
        ResourceMap_ShowIdle( feed )
    ReleasePIP( expect PIPSlotState( cam.slot ) )
    cam.slot = null
}

void function ResourceMap_StillThread( ResourceMapCamera cam )
{
    PIPSlotState slot = expect PIPSlotState( cam.slot )
    EndSignal( slot, "CancelPIPSnapshot" )
    PIPSlotState ornull[1] still = [null]
    CaptureStillPIPThenEndMovingPIPThread( slot, still )
    cam.slot = null
    cam.taking = false
    cam.taken = Time()
    cam.still = still[0]
    ResourceMap_ShowSlot( cam, expect PIPSlotState( cam.still ) )
}

// Turns the live picture of the camera into a still, now or not at all: a still that has to wait for a card, or that
// would take a view from the cards, is given up in the same frame.
void function ResourceMap_TakeStill( ResourceMapPictures pictures, ResourceMapCamera cam )
{
    if ( ResourceMap_CountUnused( pictures, pictures.targets ) + ResourceMap_CountUnused( pictures, pictures.monitors ) == 0 )
    {
        pictures.learned = true
        return
    }
    PIPSlotState slot = expect PIPSlotState( cam.slot )
    cam.taking = true
    thread ResourceMap_StillThread( cam )
    if ( slot.associatedProcessingSlotStateOrNull == null )
    {
        ResourceMap_CancelStill( cam )
        return
    }
    PIPSlotState target = expect PIPSlotState( slot.associatedProcessingSlotStateOrNull )
    if ( target.isUsableForMoving )
    {
        // The game hands these out last, so every other target is known or in use by a card.
        ResourceMap_CancelStill( cam )
        pictures.learned = true
        return
    }
    foreach ( PIPSlotState known in pictures.targets )
        if ( known.slotIndex == target.slotIndex )
            return
    pictures.targets.append( target )
}

// Stills the cameras may hold: the known targets that no card uses, less 1 for the next card.
int function ResourceMap_StillBudget( ResourceMapPictures pictures, array<ResourceMapCamera> cameras )
{
    int stills = ResourceMap_CountUnused( pictures, pictures.targets ) - 1
    foreach ( ResourceMapCamera cam in cameras )
    {
        if ( cam.still != null )
            stills++
        if ( cam.taking )
            stills++
    }
    return stills
}

void function ResourceMap_RunCameras( array<ResourceMapCamera> cameras )
{
    // The game has listed its rooms by then, and the cards wait 1 step longer before they take one.
    FlagWait( "EntitiesDidLoad" )
    ResourceMapPictures pictures
    pictures.allRooms = ResourceMap_CountFreeRooms()
    ResourceMap_LearnViews( pictures )
    while ( true )
    {
        WaitFrame()
        entity player = GetLocalClientPlayer()
        bool watching = IsValid( player ) && IsAlive( player ) && !IsMenuOpen()
        array<ResourceMapCamera> near
        foreach ( ResourceMapCamera cam in cameras )
        {
            cam.wanted = false
            cam.admitted = false
            cam.nearest = watching && !cam.refused ? ResourceMap_NearestScreen( cam, player ) : -1.0
            if ( cam.nearest < 0.0 )
                continue
            int at = 0
            while ( at < near.len() && near[at].nearest <= cam.nearest )
                at++
            near.insert( at, cam )
        }
        int open = pictures.rooms.len() + ResourceMap_CountFreeRooms()
        if ( open > pictures.allRooms )
            pictures.allRooms = open
        bool learning = !pictures.learned && open == pictures.allRooms
        if ( !learning )
            ResourceMap_ReleaseKept( pictures )

        // Who may be live and who may hold a still, nearest first. Cameras out of sight keep theirs while targets last.
        int budget = learning ? cameras.len() : ResourceMap_StillBudget( pictures, cameras )
        int views = ResourceMap_LiveCameras( pictures, open )
        if ( learning && near.len() > views && views >= ResourceMap_UsableViews( pictures ) )
            views-- // a still falls back to a free view when no target is left, which ends the learning
        int live = near.len() < views ? near.len() : views
        if ( near.len() > views && views > 0 && budget > 0 )
            live--
        foreach ( int index, ResourceMapCamera cam in near )
        {
            cam.wanted = index < live
            cam.admitted = budget > 0 && ( !cam.wanted || cam.taking || cam.still != null )
            if ( cam.admitted )
                budget--
        }
        foreach ( ResourceMapCamera cam in cameras )
        {
            if ( cam.nearest < 0.0 && cam.still != null && budget > 0 )
            {
                cam.admitted = true
                budget--
            }
            if ( cam.slot != null && ( cam.nearest < 0.0 || ( !cam.wanted && !cam.admitted ) ) )
                ResourceMap_StopFeed( cam )
            if ( !cam.admitted )
            {
                ResourceMap_CancelStill( cam )
                ResourceMap_DropStill( cam )
            }
        }

        foreach ( ResourceMapCamera cam in near )
        {
            cam.camera.SetOrigin( cam.origin + cam.move * ResourceMap_ThereAndBack( cam.moveTime ) )
            cam.camera.SetAngles( ClampAngles( cam.angles + cam.pan * ResourceMap_ThereAndBack( cam.panTime ) ) )
            if ( cam.slot != null && !cam.wanted && !cam.taking )
                ResourceMap_TakeStill( pictures, cam )
        }

        // Rooms follow the views: given back after them, reserved before them.
        int used = ResourceMap_CountLive( cameras )
        for ( int index = near.len() - 1; index >= 0 && !ResourceMap_HoldRooms( pictures, used ); index-- )
        {
            if ( near[index].slot == null )
                continue
            ResourceMap_StopFeed( near[index] )
            used--
        }
        array<ResourceMapCamera> starting
        ResourceMapCamera ornull turn = null
        bool taken = false
        foreach ( ResourceMapCamera cam in near )
        {
            if ( cam.wanted && cam.slot == null )
                starting.append( cam )
            if ( cam.wanted )
                continue
            if ( cam.slot != null )
                taken = true
            else if ( cam.admitted && ( turn == null || cam.taken < expect ResourceMapCamera( turn ).taken ) )
                turn = cam
        }
        if ( turn != null && !taken )
            starting.append( expect ResourceMapCamera( turn ) )
        foreach ( ResourceMapCamera cam in starting )
        {
            if ( used >= views || !ResourceMap_HoldRooms( pictures, used + 1 ) )
                break
            ResourceMap_StartFeed( pictures, cam, learning )
            if ( cam.slot != null )
                used++
        }
        ResourceMap_HoldRooms( pictures, used )
    }
}
)";
void vgui_script_output(const Document &document, std::map<std::string, std::string> &code,
                        std::map<std::string, std::string> &start, std::vector<File> &files, std::string_view map,
                        std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    // Named by map: a mod's files are visible on every map, and the game's own win over a mod's of the same name.
    // Returns the name a feed puts the picture id behind, empty when the material cannot be made.
    const auto camera_picture = [&](bool solid) {
        auto picture = "vgui/maps/" + std::string(map) + (solid ? "/camera_solid" : "/camera");
        auto made = vgui_camera_files(picture, solid);
        if (made.empty())
            return std::string();
        for (auto &file : made)
            if (std::none_of(files.begin(), files.end(), [&](const File &f) { return f.path == file.path; }))
                files.push_back(std::move(file));
        return picture;
    };
    struct Placed
    {
        std::string name;
        std::vector<double> at;
    };
    std::vector<Placed> cameras; // in the order of the script's camera list
    const auto origin_of = [](const Entity &e, const std::string &label) {
        return numbers(e.property("origin").empty() ? "0 0 0" : e.property("origin"), 3, label + " origin");
    };
    std::string make_cameras, make_screens;
    const auto label_of = [](const Entity &e) { return "Entity " + std::to_string(e.id); };
    for (const auto &e : document.entities)
    {
        const auto name = e.property(camera_key), label = label_of(e);
        if (name.empty())
            continue;
        const auto list = [&](std::string_view key, std::size_t count) {
            return numbers(e.property(key), count, label + " " + std::string(key));
        };
        const auto positive = [&](std::string_view key) {
            const auto v = list(key, 1)[0];
            if (!(v > 0))
                fail(label + " " + std::string(key) + " must be above 0");
            return number(v);
        };
        const auto placed = [&](std::string_view key) {
            return vector_literal(e.property(key).empty() ? std::vector<double>{0, 0, 0} : list(key, 3));
        };
        cameras.push_back({name, origin_of(e, label)});
        make_cameras += "    {\n        ResourceMapCamera cam\n        cam.origin = " + placed("origin") +
                        "\n        cam.angles = " + placed("angles") +
                        "\n        cam.camera = CreateClientSidePointCamera( cam.origin, cam.angles, " +
                        positive(camera_fov_key) + " )\n";
        if (!e.property(camera_far_key).empty())
            make_cameras += "        cam.camera.SetMonitorZFar( " + positive(camera_far_key) + " )\n";
        if (!e.property(camera_exposure_key).empty())
            make_cameras += "        cam.camera.SetMonitorExposure( " + positive(camera_exposure_key) + " )\n";
        for (const auto &[key, time, field] : {std::tuple{camera_pan_key, camera_pan_time_key, "pan"},
                                               std::tuple{camera_move_key, camera_move_time_key, "move"}})
        {
            if (e.property(key).empty() != e.property(time).empty())
                fail(label + " camera motion needs both " + std::string(key) + " and " + std::string(time));
            if (!e.property(key).empty())
                make_cameras += "        cam." + std::string(field) + " = " + vector_literal(list(key, 3)) + "\n        cam." +
                                field + "Time = " + positive(time) + "\n";
        }
        if (!e.property(camera_range_key).empty())
            make_cameras += "        cam.range = " + positive(camera_range_key) + "\n";
        make_cameras += "        cameras.append( cam )\n    }\n";
    }
    for (const auto &e : document.entities)
    {
        const auto screen = e.property(vgui_key), label = label_of(e);
        if (screen.empty())
            continue;
        const auto size = numbers(e.property(vgui_size_key), 2, label + " " + std::string(vgui_size_key));
        if (!(size[0] > 0 && size[1] > 0))
            fail(label + " VGUI screen size must be above 0");
        const auto place = [&](std::string_view key) {
            return vector_literal(numbers(e.property(key).empty() ? "0 0 0" : e.property(key), 3, label + " " + std::string(key)));
        };
        const auto set = prefixed(e, vgui_set_prefix);
        for (const auto &[key, value] : set)
            if (const auto dot = key.rfind('.'); dot == key.npos || dot == 0)
                fail(label + " VGUI value \"" + key + "\" needs <element>.<property>");
        auto layout = read_vgui_screen(screen, set, label);
        // A screen's origin is its lower left corner; its width runs along forward and its height along left of its angles.
        make_screens += "    {\n        vector ang = " + place("angles") + "\n        vector right = AnglesToRight( ang ) * " +
                        number(size[0]) + "\n        vector up = AnglesToUp( ang ) * " + number(size[1]) +
                        "\n        vector org = " + place("origin") + " - ( right + up ) * 0.5\n"
                        "        entity screen = CreateClientsideVGuiScreen( " + squirrel_string(screen) +
                        ", VGUI_SCREEN_PASS_WORLD, org, AnglesCompose( ang, <0.0, -90.0, 90.0> ), " + number(size[0]) + ", " +
                        number(size[1]) + " )\n        var panel = screen.GetPanel()\n";
        // Only elements that draw a material may be painted by the screen itself. What the layout stacks over a camera
        // picture (scan lines, static whose alpha changes every frame) stays off unless the entity sets it.
        const auto stack = [&](const VguiBlock &element) {
            return numbers(vgui_value(element, "zpos", "0"), 1, label + " layout " + element.name + " zpos")[0];
        };
        std::optional<double> picture;
        std::set<std::string> chosen;
        for (const auto &[key, value] : set)
        {
            const auto dot = key.rfind('.');
            const auto element = vgui_lower(key.substr(0, dot));
            chosen.insert(element);
            if (key.substr(dot + 1) == "camera")
                picture = (std::min)(picture.value_or(stack(layout.elements.at(element))), stack(layout.elements.at(element)));
        }
        // The game makes these screens translucent: they are drawn after every world RUI, write no depth, and so paint over
        // the RUIs in front of them (RUI group 2, then translucents). A screen that an opaque image
        // fills is drawn as opaque instead, which also writes its depth (C_VGuiScreen::DrawModel).
        bool solid = false;
        std::set<std::string> solid_idle, picture_fills; // camera elements that fill the screen without and with a picture
        for (auto [key, element] : layout.elements)
        {
            if (!vgui_draws_material(element) || (picture && !chosen.contains(key) && stack(element) > *picture))
            {
                make_screens += "        Hud_SetVisible( HudElement( " + squirrel_string(element.name) + ", panel ), false )\n";
                continue;
            }
            bool camera = false;
            for (const auto &[name, value] : set)
            {
                static const std::map<std::string, std::string> fields{
                    {"image", "image"}, {"color", "drawcolor"}, {"visible", "visible"}, {"x", "xpos"},
                    {"y", "ypos"},      {"width", "wide"},      {"height", "tall"}};
                const auto dot = name.rfind('.');
                if (vgui_lower(name.substr(0, dot)) != key)
                    continue;
                camera |= name.substr(dot + 1) == "camera";
                if (const auto field = fields.find(name.substr(dot + 1)); field != fields.end())
                    element.values[field->second] = value;
            }
            if (camera && vgui_fills(layout, element, label))
                picture_fills.insert(key);
            if (!vgui_covers(layout, element, label))
                continue;
            if (camera)
                solid_idle.insert(key);
            else
                solid = true;
        }
        if (solid)
            make_screens += "        screen.SetTranslucent( false )\n";
        for (const auto &[key, value] : set)
        {
            const auto dot = key.rfind('.');
            const auto element = key.substr(0, dot), property = key.substr(dot + 1);
            const auto what = label + " VGUI " + key;
            if (auto &placed = layout.elements.at(vgui_lower(element)); !vgui_draws_material(placed))
            {
                if (!vgui_draws_text(placed))
                    fail(what + ": a world screen cannot show an element of type " + vgui_value(placed, "controlname", "?"));
                static const std::map<std::string, std::string> fields{{"text", "labeltext"}, {"visible", "visible"},
                                                                       {"x", "xpos"},         {"y", "ypos"},
                                                                       {"width", "wide"},     {"height", "tall"}};
                if (property == "color")
                {
                    numbers(value, 4, what);
                    if (warnings)
                        warnings->push_back({e.id, what + ": world screen text keeps the colour of the game's text RUI"});
                    continue;
                }
                const auto field = fields.find(property);
                if (field == fields.end())
                    fail(what + ": a text element has text, color, visible, x, y, width and height");
                if (property == "visible" && value != "0" && value != "1")
                    fail(what + " is not 0 or 1");
                if (property != "text" && property != "visible")
                    numbers(value, 1, what);
                placed.values[field->second] = value;
                continue;
            }
            const auto target = "HudElement( " + squirrel_string(element) + ", panel )";
            const auto whole = [&](std::size_t count) {
                std::string out;
                for (const auto v : numbers(value, count, what))
                    out += ", " + std::to_string(std::llround(v));
                return out;
            };
            static const std::map<std::string, std::string> pixels{
                {"x", "Hud_SetX"}, {"y", "Hud_SetY"}, {"width", "Hud_SetWidth"}, {"height", "Hud_SetHeight"}};
            if (property == "image")
                make_screens += "        Hud_SetImage( " + target + ", " + asset_literal(value, what) + " )\n";
            else if (property == "color")
                make_screens += "        Hud_SetColor( " + target + whole(4) + " )\n";
            else if (property == "visible")
            {
                if (value != "0" && value != "1")
                    fail(what + " is not 0 or 1");
                make_screens += "        Hud_SetVisible( " + target + ", " + (value == "1" ? "true" : "false") + " )\n";
            }
            else if (const auto call = pixels.find(property); call != pixels.end())
                make_screens += "        " + call->second + "( " + target + whole(1) + " )\n";
            else if (property == "camera")
            {
                // Copies of a camera and its screen keep the name, so the nearest one is meant.
                const auto at = origin_of(e, label);
                const auto away = [&](const Placed &c) {
                    return std::hypot(c.at[0] - at[0], c.at[1] - at[1], c.at[2] - at[2]);
                };
                auto camera = cameras.end();
                for (auto c = cameras.begin(); c != cameras.end(); ++c)
                    if (c->name == value && (camera == cameras.end() || away(*c) < away(*camera)))
                        camera = c;
                if (camera == cameras.end())
                    fail(what + ": no camera is named \"" + value + "\"");
                if (set.contains(element + ".image") || set.contains(element + ".visible"))
                    fail(what + ": the camera sets the image and visibility of its element");
                const auto &shown = layout.elements.at(vgui_lower(element));
                auto idle = vgui_value(shown, "visible", "1") == "0" ? std::string() : vgui_value(shown, "image", "");
                std::replace(idle.begin(), idle.end(), '\\', '/');
                auto shows = picture_fills.contains(vgui_lower(element)) ? camera_picture(true) : std::string();
                const bool picture_solid = !shows.empty(), idle_solid = solid_idle.contains(vgui_lower(element));
                if (shows.empty())
                    shows = camera_picture(false);
                if (shows.empty())
                {
                    shows = vgui_camera_picture;
                    if (warnings)
                        warnings->push_back({e.id, what + ": the game's camera materials could not be read, so the picture "
                                                          "draws over what stands in front of its screen"});
                }
                make_screens += "        {\n            ResourceMapFeed feed\n            feed.element = " + target +
                                "\n            feed.picture = " + squirrel_string(shows) +
                                (idle.empty() ? std::string() : "\n            feed.idle = " + asset_literal(idle, what)) +
                                (!solid && (picture_solid || idle_solid) ? "\n            feed.screen = screen" : "") +
                                (!solid && idle_solid ? "\n            feed.idleSolid = true" : "") +
                                (!solid && picture_solid ? "\n            feed.pictureSolid = true" : "") +
                                "\n            feed.corners = [ org, org + right, org + up, org + right + up ]\n"
                                "            ResourceMap_ShowIdle( feed )\n            cameras[" +
                                std::to_string(camera - cameras.begin()) + "].feeds.append( feed )\n        }\n";
            }
            else
                fail(what + " is not image, color, visible, x, y, width, height or camera");
        }
        for (const auto &[key, element] : layout.elements)
            if (const auto text = vgui_value(element, "labeltext", "");
                vgui_draws_text(element) && !text.empty() && vgui_value(element, "visible", "1") != "0")
                make_screens += vgui_text_rui(layout, element, text, size[0], label);
        make_screens += "    }\n";
    }
    if (make_screens.empty() && make_cameras.empty())
        return;
    std::string out;
    if (!make_cameras.empty())
        out += std::string(vgui_types) + std::string(vgui_camera_functions);
    out += "\nvoid function ResourceMap_CreateVguiScreens()\n{\n";
    if (!make_cameras.empty())
        out += "    array<ResourceMapCamera> cameras\n" + make_cameras;
    out += make_screens;
    if (!make_cameras.empty())
        out += "    thread ResourceMap_RunCameras( cameras )\n";
    code["CLIENT"] += out + "}\n";
    start["CLIENT"] += "    AddCallback_EntitiesDidLoad( ResourceMap_CreateVguiScreens )\n";
}
} // namespace
