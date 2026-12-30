// Original width-fitting editor asset browser; native decoding is delegated.
#include <atomic>
#include "foundation/map_asset_browser.hpp"
#include "engine/map_picker_tile.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_material_roles.hpp"
#include "engine/material_preview.hpp"
#include "foundation/guid.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "engine/ui_hint.hpp"
#include "modules/ReBuild/map_particle_preview.hpp"
#include "modules/ReBuild/map_tool_images.inc"
#include "engine/texture_gpu.hpp"
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include "engine/ui_kit.hpp"
#include "engine/ui_panes.hpp"
#include <cmath>
#include <algorithm>
#include <map>
#include <set>
#include <limits>
#include <array>
#include <cstring>
namespace rsr::map
{
namespace
{
std::string normalized(std::string_view value)
{
    auto result = lower(std::string(value));
    std::replace(result.begin(), result.end(), '\\', '/');
    return result;
}
std::string author_name(std::string name)
{
    const auto &names = map_material_names();
    name = normalized(name);
    MapMaterialNames::strip_front(name, names.prefixes);
    MapMaterialNames::strip_back(name, names.packed);
    MapMaterialNames::strip_back(name, names.world_suffix());
    return name;
}
bool contains(std::string_view value, std::string_view search)
{
    return search.empty() || normalized(value).find(normalized(search)) != std::string::npos;
}
using PassOwners = std::shared_ptr<const std::map<std::string, std::vector<std::string>>>;
// Pass materials (shadow, prepass, colour pass) of the loaded catalog and the visible materials they belong to, from
// the material role index; filled in once every header is read. UI thread only.
const PassOwners &pass_owners()
{
    static MapMaterialRoleView view;
    map_material_roles(MapMaterialRole::World, view);
    return view.depth_pass_owners;
}
// The visible materials `asset` (a catalog name) is only a pass of; null when it draws by itself.
const std::vector<std::string> *owners_of_pass(const std::string &asset)
{
    const auto &owners = pass_owners();
    if (!owners)
        return nullptr;
    const auto found = owners->find(asset);
    return found == owners->end() || found->second.empty() ? nullptr : &found->second;
}
struct Tile
{
    std::string name, preview, package, blocker;
    std::uint64_t guid{};
    std::size_t catalog_index = SIZE_MAX;
    bool tool{}, used{}, assignable = true;
};
struct BrowserState
{
    std::string search, selected_model;
    bool arm_selected = false; // a clicked model arms placement as soon as its mesh is loaded
    int preview = 160; // shared picker tile size (map_picker_tile_size), px at UI scale 1
    bool world_only = true;
    std::uint64_t revision = UINT64_MAX;
    PassOwners pass_owners; // the ones the tiles were built with
    std::vector<std::string> used;
    std::vector<Tile> tiles;
    std::vector<std::string> shelf;
    std::string shelf_filter;
    std::vector<std::size_t> filtered, models, model_filtered;
    std::string old_search, old_model_search;
    struct Row
    {
        bool tool{};
        std::size_t index{};
    };
    std::vector<Row> unified;
    std::optional<Row> unified_selected;
    int type_filter{};
    std::string unified_search;
    bool unified_dirty = true;
};
BrowserState state;
void refresh(std::span<const std::string> used)
{
    auto revision = map_assets_catalog_revision();
    const auto &owners = pass_owners();
    if (state.revision == revision && state.pass_owners == owners &&
        std::equal(used.begin(), used.end(), state.used.begin(), state.used.end()))
        return;
    state.revision = revision;
    state.pass_owners = owners;
    std::vector<std::string> copied_used(used.begin(), used.end());
    state.used = std::move(copied_used);
    std::map<std::string, Tile> tiles;
    auto add_tool = [&](const char *name) {
        Tile tile;
        tile.name = tile.preview = name;
        tile.tool = true;
        tiles.emplace(tile.name, std::move(tile));
    };
    for (const char *name : {"common/caulk", "common/clip", "common/nodraw", "common/trigger"})
        add_tool(name);
    for (const auto &image : detail::tool_images)
        add_tool(image.name);
    for (auto &name : state.used)
    {
        auto canonical = author_name(name);
        if (!tiles.contains(canonical))
        {
            Tile tile;
            tile.name = canonical;
            tile.preview = name;
            tiles.emplace(canonical, std::move(tile));
        }
        tiles[canonical].used = true;
    }
    state.models.clear();
    const auto &catalog = map_assets_catalog();
    for (std::size_t i = 0; i < catalog.size(); ++i)
    {
        const auto &asset = catalog[i];
        if (asset.kind == MapAssetKind::Model)
        {
            state.models.push_back(i);
            continue;
        }
        if (asset.kind != MapAssetKind::Material)
            continue;
        auto name = author_name(asset.name);
        auto [found, added] = tiles.try_emplace(name);
        auto &tile = found->second;
        if (added)
            tile.name = name;
        tile.preview = asset.name;
        tile.package = asset.package;
        tile.guid = asset.guid;
        tile.catalog_index = i;
        tile.blocker = asset.blocker;
        auto qualified = normalized(asset.name);
        tile.assignable = qualified.ends_with(map_material_names().world_suffix() + map_material_names().packed);
        if (!tile.assignable && tile.blocker.empty())
            tile.blocker = "Preview-only material family; world surfaces need a " +
                           map_material_names().world_suffix() + " provider";
        // A world material that is only a pass of another one draws nothing by itself.
        if (tile.assignable)
            if (const auto *visible = owners_of_pass(asset.name))
            {
                tile.assignable = false;
                if (tile.blocker.empty())
                    tile.blocker = "Only a render pass of " + author_name(visible->front()) +
                                   ". It shows nothing by itself, use that material instead";
            }
    }
    state.tiles.clear();
    for (auto &[unused, tile] : tiles)
        state.tiles.push_back(std::move(tile));
    state.shelf.clear();
    state.shelf_filter.clear();
    state.old_search = "\x01";
    state.old_model_search = "\x01";
    state.unified_dirty = true;
    state.unified_selected.reset();
}
struct ToolPreview
{
    GpuTexture texture;
    std::string error;
};
Microsoft::WRL::ComPtr<ID3D11Device> tool_device;
std::map<std::string, ToolPreview> tool_previews;
std::string tool_image_name(std::string name)
{
    name = author_name(std::move(name));
    if (name == "common/caulk")
        return {};
    if (name == "common/nodraw")
        return "tools/toolsnodraw";
    if (name == "common/clip")
        return "tools/toolsclip";
    if (name == "common/trigger")
        return "tools/toolstrigger";
    return name;
}
const ToolPreview *tool_preview(ID3D11Device *device, const std::string &name)
{
    if (!device)
        return nullptr;
    if (tool_device.Get() != device)
    {
        tool_previews.clear();
        tool_device = device;
    }
    auto key = tool_image_name(name);
    auto source = std::find_if(detail::tool_images.begin(), detail::tool_images.end(),
                               [&](const auto &image) { return key == image.name; });
    if (source == detail::tool_images.end())
        return nullptr;
    auto [found, added] = tool_previews.try_emplace(key);
    if (!added)
        return &found->second;
    try
    {
        const auto status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        struct Apartment
        {
            bool owned;
            ~Apartment()
            {
                if (owned)
                    CoUninitialize();
            }
        } apartment{SUCCEEDED(status)};
        if (FAILED(status) && status != RPC_E_CHANGED_MODE)
            throw Error("Tool image COM initialization failed");
        auto require = [](HRESULT result) {
            if (FAILED(result))
                throw Error("Tool image decoding or upload failed");
        };
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        require(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
        ComPtr<IWICStream> stream;
        require(factory->CreateStream(&stream));
        // IWICStream::InitializeFromMemory takes a DWORD byte count.
        if (source->png.empty() || source->png.size() > MAXDWORD)
            throw Error("Tool image is empty or larger than the WIC memory stream accepts");
        require(stream->InitializeFromMemory(const_cast<BYTE *>(source->png.data()), DWORD(source->png.size())));
        ComPtr<IWICBitmapDecoder> decoder;
        require(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder));
        ComPtr<IWICBitmapFrameDecode> frame;
        require(decoder->GetFrame(0, &frame));
        UINT width{}, height{};
        require(frame->GetSize(&width, &height));
        // Largest 2D texture Direct3D 11 can create.
        if (!width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
            throw Error("Tool image exceeds the Direct3D 11 texture size");
        ComPtr<IWICFormatConverter> convert;
        require(factory->CreateFormatConverter(&convert));
        require(convert->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom));
        Bytes rgba(std::size_t(width) * height * 4);
        require(convert->CopyPixels(nullptr, width * 4, UINT(rgba.size()), rgba.data()));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{rgba.data(), width * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        require(device->CreateTexture2D(&desc, &data, &texture));
        require(device->CreateShaderResourceView(texture.Get(), nullptr, &found->second.texture.view));
        found->second.texture.width = width;
        found->second.texture.height = height;
    }
    catch (const std::exception &e)
    {
        found->second.error = e.what();
    }
    return &found->second;
}
// Visible rows may request one model decode per frame; the worker/cache owns
// bounded decoding. The thumbnail renderer independently budgets one GPU render.
// shown: logical units the image is drawn at (rendered 1:1 at device pixels; 0: the renderer's default edge).
ModelThumbnailResult model_thumbnail(ID3D11Device *device, std::string_view name, float shown = 0)
{
    static int decode_frame = -1;
    auto model = map_assets_get_model(name);
    if (!model)
    {
        auto status = map_assets_status(name, MapAssetKind::Model);
        if (status.pending)
            return {nullptr, true, {}};
        if (status.requested)
            return {nullptr, false, status.blocker.empty() ? "Model preview unavailable" : status.blocker};
        if (decode_frame != ImGui::GetFrameCount() && map_assets_request_model(name))
            decode_frame = ImGui::GetFrameCount();
        return {nullptr, true, {}};
    }
    const unsigned pixels =
        shown > 0 ? unsigned(std::max(1l, std::lround(double(shown) * ImGui::GetIO().DisplayFramebufferScale.x))) : 0u;
    return map_model_thumbnail(device, model, map_assets_catalog_revision(), std::uint64_t(ImGui::GetFrameCount()),
                               ModelThumbnailPose::reference, {}, {}, 0, pixels);
}
struct DragData
{
    std::uint32_t schema = 0x3153414d, kind{};
    std::uint64_t guid{}, revision{};
    std::array<char, 1025> path{}, authoring{};
    std::array<char, 4097> package{};
};
bool identifier(std::string_view value)
{
    if (value.empty() || value.size() > 1024 || value.front() == '/' || value.front() == '\\')
        return false;
    for (unsigned char c : value)
        if (c < 32 || c == 127 || c == '"' || c == ':')
            return false;
    auto p = normalized(value);
    for (std::size_t at = 0; at <= p.size();)
    {
        auto end = p.find('/', at);
        if (end == p.npos)
            end = p.size();
        auto part = std::string_view(p).substr(at, end - at);
        if (part == ".." || part == ".")
            return false;
        if (end == p.size())
            break;
        at = end + 1;
    }
    return true;
}
MapAssetKind native_kind(MapBrowserAssetKind kind)
{
    return kind == MapBrowserAssetKind::Model      ? MapAssetKind::Model
           : kind == MapBrowserAssetKind::Particle ? MapAssetKind::Particle
                                                   : MapAssetKind::Material;
}
const char *type_name(MapBrowserAssetKind kind)
{
    switch (kind)
    {
    case MapBrowserAssetKind::Material:
        return "Material";
    case MapBrowserAssetKind::Model:
        return "Model";
    case MapBrowserAssetKind::Decal:
        return "Material for decal";
    case MapBrowserAssetKind::Particle:
        return "Particle";
    case MapBrowserAssetKind::ToolMaterial:
        return "Editor tool texture";
    }
    return "Unknown";
}
MapAssetSelection selection_for(const MapAssetEntry &entry, bool decal = false)
{
    MapAssetSelection result;
    result.kind = entry.kind == MapAssetKind::Model      ? MapBrowserAssetKind::Model
                  : entry.kind == MapAssetKind::Particle ? MapBrowserAssetKind::Particle
                  : decal                                ? MapBrowserAssetKind::Decal
                                                         : MapBrowserAssetKind::Material;
    result.path = entry.name;
    result.authoring_path = entry.kind == MapAssetKind::Material ? author_name(entry.name) : entry.name;
    result.package = entry.package;
    result.guid = entry.guid;
    result.catalog_revision = map_assets_catalog_revision();
    return result;
}
MapAssetSelection tool_selection(const Tile &tile)
{
    return {MapBrowserAssetKind::ToolMaterial, tile.name, tile.name, "Editor tool textures", 0,
            map_assets_catalog_revision()};
}
bool world_material_supported(const MapAssetEntry &entry)
{
    return entry.kind == MapAssetKind::Material &&
           normalized(entry.name).ends_with(map_material_names().world_suffix() + map_material_names().packed) &&
           !owners_of_pass(entry.name);
}
bool dependencies_ready(const MapAssetEntry &entry)
{
    return entry.blocker.empty() && entry.dependency_blocker.empty() && !entry.missing_dependencies &&
           !entry.ambiguous_dependencies;
}
bool current_selection(const MapAssetSelection &selection, std::string &error)
{
    if (selection.catalog_revision != map_assets_catalog_revision())
    {
        error = "Asset selection belongs to an older ReSearch snapshot; choose it again.";
        return false;
    }
    if (!identifier(selection.path) || !identifier(selection.authoring_path))
    {
        error = "Asset selection contains an unsafe or overlong identifier.";
        return false;
    }
    if (selection.kind == MapBrowserAssetKind::ToolMaterial)
    {
        bool known = selection.path == "common/caulk" || selection.path == "common/clip" ||
                     selection.path == "common/nodraw" || selection.path == "common/trigger";
        for (const auto &image : detail::tool_images)
            known |= selection.path == image.name;
        if (!known || selection.guid || selection.authoring_path != selection.path ||
            selection.package != "Editor tool textures")
        {
            error = "Unknown editor tool texture identity.";
            return false;
        }
        return true;
    }
    const auto &catalog = map_assets_catalog();
    const MapAssetEntry *entry = nullptr;
    for (const auto &candidate : catalog)
        if (candidate.kind == native_kind(selection.kind) && candidate.guid == selection.guid &&
            candidate.name == selection.path && candidate.package == selection.package)
        {
            if (entry)
            {
                error = "Asset selection has duplicate exact providers.";
                return false;
            }
            entry = &candidate;
        }
    if (!entry || !selection.guid)
    {
        error = "Exact asset path, GUID and owning package are no longer loaded.";
        return false;
    }
    if (selection.kind == MapBrowserAssetKind::Material && !world_material_supported(*entry))
    {
        error = "World surfaces need the " + map_material_names().world_suffix() +
                " material family; this material is preview-only.";
        return false;
    }
    if (selection.authoring_path != selection_for(*entry).authoring_path)
    {
        error = "Asset authoring path does not match its exact source identity.";
        return false;
    }
    if (!dependencies_ready(*entry))
    {
        error = !entry->blocker.empty() ? entry->blocker
                : !entry->dependency_blocker.empty()
                    ? entry->dependency_blocker
                    : "Required direct GUID providers are missing or ambiguous; resolve them in ReSearch.";
        return false;
    }
    return true;
}
bool pack_drag(const MapAssetSelection &selection, DragData &data)
{
    if (selection.path.size() >= data.path.size() || selection.authoring_path.size() >= data.authoring.size() ||
        selection.package.size() >= data.package.size())
        return false;
    std::memset(&data, 0, sizeof(data));
    data.schema = 0x3153414d;
    data.kind = static_cast<std::uint32_t>(selection.kind);
    data.guid = selection.guid;
    data.revision = selection.catalog_revision;
    std::memcpy(data.path.data(), selection.path.c_str(), selection.path.size() + 1);
    std::memcpy(data.authoring.data(), selection.authoring_path.c_str(), selection.authoring_path.size() + 1);
    std::memcpy(data.package.data(), selection.package.c_str(), selection.package.size() + 1);
    return true;
}
void drag_source(const MapAssetSelection &selection, bool enabled)
{
    if (!enabled)
        return;
    DragData data;
    if (!pack_drag(selection, data))
        return;
    if (ImGui::BeginDragDropSource())
    {
        ImGui::SetDragDropPayload(map_asset_payload_type, &data, sizeof(data));
        ImGui::TextWrapped("%s: %s", type_name(selection.kind), selection.authoring_path.c_str());
        ImGui::EndDragDropSource();
    }
}
// Placeholder swatch for a material tile without a preview: the theme's button tone, hue keyed to the
// material's shader family (the asset type suffix), so tiles of one family share a colour.
ImU32 swatch(const Tile &tile)
{
    auto family = normalized(tile.preview);
    const auto &names = map_material_names();
    MapMaterialNames::strip_back(family, names.packed);
    const auto underscore = family.find_last_of('_');
    family = underscore == std::string::npos || family.find('/', underscore) != std::string::npos
                 ? std::string{}
                 : family.substr(underscore + 1);
    const auto base = ImGui::GetStyleColorVec4(ImGuiCol_Button);
    float h{}, sat{}, val{};
    ImGui::ColorConvertRGBtoHSV(base.x, base.y, base.z, h, sat, val);
    h = float(std::hash<std::string>{}(family) % 360u) / 360.f;
    float r{}, g{}, b{};
    ImGui::ColorConvertHSVtoRGB(h, sat, val, r, g, b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1.f));
}
}
bool resolve_map_preset_asset(const MapAssetEntry &entry, MapAssetSelection &out, std::string &error)
{
    auto selected = selection_for(entry);
    if (!current_selection(selected, error))
        return false;
    out = std::move(selected);
    return true;
}
bool decode_map_asset_drop(const void *bytes, std::size_t size, MapAssetSelection &output, std::string &error)
{
    error.clear();
    if (!bytes || size != sizeof(DragData))
    {
        error = "Invalid map asset payload size.";
        return false;
    }
    DragData data;
    std::memcpy(&data, bytes, sizeof(data));
    if (data.schema != 0x3153414d || data.kind > static_cast<std::uint32_t>(MapBrowserAssetKind::ToolMaterial))
    {
        error = "Unsupported map asset payload schema or type.";
        return false;
    }
    auto read = [](const auto &text, std::string &result) {
        auto end = std::find(text.begin(), text.end(), char(0));
        if (end == text.end())
            return false;
        result.assign(text.begin(), end);
        return true;
    };
    MapAssetSelection selection;
    selection.kind = static_cast<MapBrowserAssetKind>(data.kind);
    selection.guid = data.guid;
    selection.catalog_revision = data.revision;
    if (!read(data.path, selection.path) || !read(data.authoring, selection.authoring_path) ||
        !read(data.package, selection.package))
    {
        error = "Unterminated map asset payload string.";
        return false;
    }
    if (!current_selection(selection, error))
        return false;
    output = std::move(selection);
    return true;
}
std::optional<MapAssetSelection> draw_map_asset_browser(ID3D11Device *device, std::span<const std::string> used)
{
    ImGui::PushID("map-unified-assets");
    refresh(used);
    const auto &catalog = map_assets_catalog();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##search", "Search names, package or GUID...", &state.search))
        state.unified_dirty = true;
    if (state.search.size() > 256)
        state.search.resize(256);
    const char *filters[] = {"All assets", "Materials and tools", "Models", "Choose a decal material", "Particles"};
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##asset-type", &state.type_filter, filters, 5))
    {
        state.unified_dirty = true;
        state.unified_selected.reset();
    }
    if (state.type_filter == 3)
        ImGui::TextDisabled("Decal materials");
    if (state.unified_dirty || state.unified_search != state.search)
    {
        state.unified_dirty = false;
        state.unified_search = state.search;
        state.unified.clear();
        if (state.type_filter == 0 || state.type_filter == 1)
            for (std::size_t i = 0; i < state.tiles.size(); ++i)
                if (state.tiles[i].tool && contains(state.tiles[i].name, state.search))
                    state.unified.push_back({true, i});
        for (std::size_t i = 0; i < catalog.size(); ++i)
        {
            const auto &entry = catalog[i];
            bool admitted =
                state.type_filter == 0 ||
                ((state.type_filter == 1 || state.type_filter == 3) && entry.kind == MapAssetKind::Material) ||
                (state.type_filter == 2 && entry.kind == MapAssetKind::Model) ||
                (state.type_filter == 4 && entry.kind == MapAssetKind::Particle);
            if (admitted && (contains(entry.name, state.search) || contains(entry.package, state.search) ||
                             contains("0x" + hex64(entry.guid), state.search)))
                state.unified.push_back({false, i});
        }
    }
    ImGui::TextDisabled("%zu results", state.unified.size());
    const float thumb = 56, row_height = std::max(thumb + 8, ImGui::GetTextLineHeight() * 3 + 8);
    const float list_room = ImGui::GetContentRegionAvail().y;
    const float list_height = ::rsr::ui::pane_extent("map.assets.list", list_room * .58f, row_height,
                                                     list_room - row_height - ::rsr::ui::pane_splitter_size());
    if (ImGui::BeginChild("assets", {0, list_height}, true, ImGuiWindowFlags_AlwaysVerticalScrollbar))
    {
        ImGui::SetScrollX(0);
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(state.unified.size()), row_height);
        while (clip.Step())
            for (int visible = clip.DisplayStart; visible < clip.DisplayEnd; ++visible)
            {
                const auto row = state.unified[visible];
                const auto *entry = row.tool ? nullptr : &catalog[row.index];
                const auto *tile = row.tool ? &state.tiles[row.index] : nullptr;
                const auto selection = row.tool ? tool_selection(*tile) : selection_for(*entry, state.type_filter == 3);
                const bool usable = row.tool || (dependencies_ready(*entry) && identifier(selection.path) &&
                                                 identifier(selection.authoring_path));
                ImGui::PushID(visible);
                const auto origin = ImGui::GetCursorScreenPos();
                const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
                const bool selected = state.unified_selected && state.unified_selected->tool == row.tool &&
                                      state.unified_selected->index == row.index;
                if (ImGui::InvisibleButton("asset", {width, row_height - ImGui::GetStyle().ItemSpacing.y}))
                {
                    state.unified_selected = row;
                    if (entry && entry->kind == MapAssetKind::Model)
                    {
                        map_assets_request_model(entry->name);
                        state.arm_selected = true;
                    }
                }
                drag_source(selection, usable && (row.tool || entry->kind != MapAssetKind::Material ||
                                                  selection.kind == MapBrowserAssetKind::Decal ||
                                                  world_material_supported(*entry)));
                auto *draw = ImGui::GetWindowDrawList();
                if (selected)
                    draw->AddRectFilled(origin, {origin.x + width, origin.y + row_height - 3},
                                        IM_COL32(43, 72, 88, 255));
                ID3D11ShaderResourceView *image = nullptr;
                if (row.tool)
                {
                    auto *preview = tool_preview(device, tile->name);
                    if (preview)
                        image = preview->texture.GetSRV();
                }
                else if (entry->kind == MapAssetKind::Model && entry->blocker.empty())
                {
                    image = model_thumbnail(device, entry->name, thumb).image;
                }
                else if (entry->kind == MapAssetKind::Material && entry->blocker.empty())
                {
                    map_assets_request_material_guid(entry->guid);
                    auto *material = map_assets_get_material_guid(entry->guid);
                    if (material)
                        image = material->picture_view();
                }
                const ImVec2 low{origin.x + 4, origin.y + 4}, high{low.x + thumb, low.y + thumb};
                if (image)
                    draw->AddImage((ImTextureID)(intptr_t)image, low, high);
                else
                {
                    draw->AddRectFilled(low, high, IM_COL32(40, 49, 60, 255));
                    const char *badge = row.tool                                ? "TOOL"
                                        : entry->kind == MapAssetKind::Model    ? "MODEL"
                                        : entry->kind == MapAssetKind::Particle ? "EFCT"
                                                                                : "MATL";
                    draw->AddText({low.x + 3, low.y + thumb * .35f}, IM_COL32(153, 183, 201, 255), badge);
                }
                const float text_x = origin.x + thumb + 12;
                const auto &full = row.tool ? tile->name : entry->name;
                auto slash = full.find_last_of("/\\");
                auto label = full.substr(slash == full.npos ? 0 : slash + 1);
                ImVec4 name_clip{text_x, origin.y + 2, origin.x + width - 2, origin.y + 2 + ImGui::GetTextLineHeight()};
                draw->AddText(nullptr, ImGui::GetFontSize(), {text_x, origin.y + 2}, IM_COL32(226, 233, 238, 255),
                              label.c_str(), nullptr, 0, &name_clip);
                std::string status = type_name(selection.kind);
                if (entry)
                {
                    status += "   ";
                    status += !entry->blocker.empty()              ? "provider unavailable"
                              : !entry->dependency_blocker.empty() ? "metadata limited"
                              : entry->missing_dependencies        ? "missing providers"
                              : entry->ambiguous_dependencies      ? "ambiguous dependencies"
                              : entry->dependency_count            ? "direct providers loaded"
                                                                   : "no direct refs recorded";
                }
                ImVec4 status_clip{text_x, origin.y + 2 + ImGui::GetTextLineHeight(), origin.x + width - 2,
                                   origin.y + 2 + ImGui::GetTextLineHeight() * 2};
                draw->AddText(nullptr, ImGui::GetFontSize(), {text_x, status_clip.y},
                              usable ? IM_COL32(146, 198, 168, 255) : IM_COL32(237, 181, 100, 255), status.c_str(),
                              nullptr, 0, &status_clip);
                const auto &owner = selection.package;
                auto owner_slash = owner.find_last_of("/\\");
                auto owner_label = owner.substr(owner_slash == owner.npos ? 0 : owner_slash + 1);
                ImVec4 owner_clip{
                    text_x, status_clip.w, origin.x + width - 2,
                    origin.y + row_height -
                        // The owner line repeats the type line for assets whose owner is their own kind (editor tool
                        // textures).
                        3};
                if (!owner_label.starts_with(type_name(selection.kind)))
                    draw->AddText(nullptr, ImGui::GetFontSize(), {text_x, status_clip.w}, IM_COL32(151, 168, 181, 255),
                                  owner_label.c_str(), nullptr, 0, &owner_clip);
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
                    ImGui::TextUnformatted(full.c_str());
                    ImGui::TextWrapped("Type: %s", type_name(selection.kind));
                    ImGui::TextWrapped("Owning package: %s", owner.c_str());
                    if (selection.guid)
                        ImGui::Text("GUID: %s", hex64(selection.guid).c_str());
                    if (entry && !entry->blocker.empty())
                        ImGui::TextWrapped("%s", entry->blocker.c_str());
                    if (entry)
                    {
                        auto preview = map_assets_status(entry->name, entry->kind);
                        const bool ready =
                            entry->kind == MapAssetKind::Material ? map_assets_get_material_guid(entry->guid) != nullptr
                            : entry->kind == MapAssetKind::Model  ? bool(map_assets_get_model(entry->name))
                                                                  : false;
                        ImGui::TextWrapped("Preview: %s", ready             ? "Decoded preview available"
                                                          : preview.pending ? "Loading..."
                                                                            : preview.blocker.c_str());
                    }
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    ::rsr::ui::pane_bar("map.assets.list", ::rsr::ui::PaneSide::Top, ImGui::GetContentRegionAvail().x,
                        ::rsr::ui::pane_splitter_size());
    std::optional<MapAssetSelection> result;
    if (ImGui::BeginChild("selection", {0, 0}, false, ImGuiWindowFlags_AlwaysVerticalScrollbar))
    {
        ImGui::SetScrollX(0);
        if (!state.unified_selected)
            ImGui::TextDisabled("Select an asset");
        else
        {
            auto row = *state.unified_selected;
            const auto *entry = row.tool ? nullptr : &catalog[row.index];
            auto selection =
                row.tool ? tool_selection(state.tiles[row.index]) : selection_for(*entry, state.type_filter == 3);
            const bool usable = row.tool || (dependencies_ready(*entry) && identifier(selection.path) &&
                                             identifier(selection.authoring_path));
            ImGui::TextWrapped("%s", selection.authoring_path.c_str());
            const bool world_blocked = entry && entry->kind == MapAssetKind::Material &&
                                       selection.kind != MapBrowserAssetKind::Decal &&
                                       !world_material_supported(*entry);
            if (selection.kind == MapBrowserAssetKind::Model && entry)
            {
                // Selecting a model is placing it: it arms once its mesh and dependencies are ready.
                if (state.arm_selected && usable && map_assets_get_model(entry->name))
                {
                    result = selection;
                    state.arm_selected = false;
                }
                else if (state.arm_selected && !map_assets_get_model(entry->name))
                {
                    auto status = map_assets_status(entry->name, MapAssetKind::Model);
                    ImGui::TextWrapped("%s", status.pending ? "Loading model..." : status.blocker.c_str());
                    if (!status.pending)
                        state.arm_selected = false;
                }
            }
            else
            {
                ImGui::BeginDisabled(!usable || world_blocked);
                const char *action = selection.kind == MapBrowserAssetKind::Model      ? "Place model"
                                     : selection.kind == MapBrowserAssetKind::Particle ? "Place particle"
                                     : selection.kind == MapBrowserAssetKind::Decal    ? "Use as decal"
                                                                                       : "Use material";
                if (ImGui::Button(action, {-1, 0}))
                    result = selection;
                ImGui::EndDisabled();
            }
            if (entry && entry->kind == MapAssetKind::Material && selection.kind != MapBrowserAssetKind::Decal)
            {
                ImGui::BeginDisabled(!usable);
                if (ImGui::Button("Use as decal", {-1, 0}))
                {
                    selection.kind = MapBrowserAssetKind::Decal;
                    result = selection;
                }
                ImGui::EndDisabled();
            }
            if (world_blocked)
                ImGui::TextWrapped("Preview only: world surfaces use another material family.");
            ImGui::Separator();
            ImGui::TextWrapped("Source: %s", selection.path.c_str());
            ImGui::TextWrapped("Owning package: %s", selection.package.c_str());
            if (selection.guid)
                ImGui::TextWrapped("GUID: %s", hex64(selection.guid).c_str());
            if (row.tool)
                ImGui::TextDisabled("Editor only, invisible in game");
            else
            {
                ImGui::TextWrapped("Dependencies loaded: %zu of %zu", entry->resolved_dependencies,
                                   entry->dependency_count);
                if (entry->missing_dependencies)
                    ImGui::TextWrapped("Missing providers: %zu", entry->missing_dependencies);
                if (entry->ambiguous_dependencies)
                    ImGui::TextWrapped("Ambiguous providers: %zu", entry->ambiguous_dependencies);
                if (!entry->blocker.empty())
                    ImGui::TextWrapped("%s", entry->blocker.c_str());
                if (!entry->dependency_blocker.empty())
                    ImGui::TextWrapped("%s", entry->dependency_blocker.c_str());
                for (auto guid : entry->missing_dependency_guids)
                    ImGui::TextWrapped("Missing GUID: %s", hex64(guid).c_str());
                for (auto guid : entry->ambiguous_dependency_guids)
                    ImGui::TextWrapped("Ambiguous GUID: %s", hex64(guid).c_str());
                ImGui::TextWrapped(
                    "Direct GUID availability only. Transitive closure, streaming files and runtime residency are not "
                    "verified here.");
                if (entry->kind == MapAssetKind::Model)
                {
                    map_assets_request_model(entry->name);
                    auto model = map_assets_get_model(entry->name);
                    if (model)
                    {
                        const float edge = std::min(192.f, std::max(1.f, ImGui::GetContentRegionAvail().x));
                        auto thumbnail = model_thumbnail(device, entry->name, edge);
                        if (thumbnail.image)
                        {
                            ImGui::Image((ImTextureID)(intptr_t)thumbnail.image, {edge, edge});
                        }
                        if (!thumbnail.blocker.empty())
                            ImGui::TextWrapped("%s", thumbnail.blocker.c_str());
                        ImGui::TextWrapped(
                            "Bind-pose geometry preview; neutral studio lighting. %zu vertices, %zu triangles across "
                            "all LODs.",
                            model->vertices.size(), model->indices.size() / 3);
                    }
                    else
                    {
                        auto preview = map_assets_status(entry->name, entry->kind);
                        ImGui::TextWrapped("Preview: %s",
                                           preview.pending ? "Loading bind-pose model..." : preview.blocker.c_str());
                    }
                }
                else if (entry->kind == MapAssetKind::Material)
                {
                    map_assets_request_material_guid(entry->guid);
                    auto *material = map_assets_get_material_guid(entry->guid);
                    if (material)
                        ImGui::TextWrapped(
                            "Preview texture loaded. Blend: %s. Native decal compatibility remains unverified.",
                            material->transparent ? "enabled" : "disabled");
                    else
                    {
                        auto preview = map_assets_status(entry->name, entry->kind);
                        ImGui::TextWrapped("Preview: %s",
                                           preview.pending ? "Loading material texture..." : preview.blocker.c_str());
                    }
                    if (selection.kind == MapBrowserAssetKind::Decal)
                        ImGui::TextWrapped(
                            "Selecting a material for a decal does not prove its shader or runtime dependencies are "
                            "compatible.");
                }
                else
                    draw_map_particle_preview(device, entry->name);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
    return result;
}
std::span<const std::string> map_material_shelf(std::span<const std::string> used, const char *filter)
{
    refresh(used);
    if (state.shelf_filter != filter || (state.shelf.empty() && !*filter))
    {
        state.shelf_filter = filter;
        state.shelf.clear();
        for (bool used_first : {true, false})
            for (const auto &tile : state.tiles)
                if (tile.used == used_first && tile.assignable && !tile.name.empty() && contains(tile.name, filter))
                    state.shelf.push_back(tile.name);
    }
    return state.shelf;
}
ID3D11ShaderResourceView *map_material_shelf_preview(ID3D11Device *device, const std::string &name)
{
    const auto key = author_name(name);
    auto it = std::lower_bound(state.tiles.begin(), state.tiles.end(), key,
                               [](const Tile &tile, const auto &value) { return tile.name < value; });
    if (it == state.tiles.end() || it->name != key)
        return nullptr;
    if (it->tool)
    {
        const auto *tool = tool_preview(device, key);
        return tool ? tool->texture.GetSRV() : nullptr;
    }
    if (it->catalog_index != SIZE_MAX)
        map_assets_request_material(it->preview);
    auto *binding = map_assets_get_material(it->preview);
    return binding ? binding->picture_view() : nullptr;
}
namespace
{
// ImGui frame in which a material thumbnail was last drawn while still resolving (catalog indexing, library scan,
// render queued); read by map_material_thumbnails_pending.
std::atomic<int> material_thumb_pending_frame{-2};
void mark_material_thumb_pending()
{
    material_thumb_pending_frame.store(ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0);
}
}
bool map_material_thumbnails_pending()
{
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    return material_thumb_pending_frame.load() >= frame - 1;
}
MapMaterialThumbnail map_material_thumbnail(std::string_view name, const std::filesystem::path &provider, float edge)
{
    MapMaterialThumbnail out;
    if (name.empty())
    {
        out.state = MapMaterialThumbState::NotFound;
        return out;
    }
    MaterialPreviewRequest request;
    MapAssetMaterialIdentity identity;
    const int loaded = provider.empty() ? map_assets_material_identity(name, identity) : 0;
    if (loaded < 0)
    {
        mark_material_thumb_pending();
        return out; // catalog still indexing
    }
    if (loaded > 0)
    {
        request.package_set = identity.packages;
        request.guid = identity.guid;
        request.material_name = identity.vmt_name;
    }
    else
    {
        std::filesystem::path package = provider;
        std::string asset(name);
        if (package.empty() && !map_library_material(name, package, asset))
        {
            if (map_library_scanning())
                mark_material_thumb_pending(); // the installed-game library may still hold it
            out.state = MapMaterialThumbState::NotFound;
            return out;
        }
        request.packages = {package};
        auto extension = package.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        if (extension == ".vpk")
            request.material_name = asset;
        else
            request.guid = string_to_guid(asset);
    }
    const float scale = std::max(1.f, ImGui::GetIO().DisplayFramebufferScale.x);
    const auto thumb = material_preview_thumb(request, unsigned(std::ceil(std::max(1.f, edge) * scale)));
    if (thumb.ready)
    {
        out.texture = reinterpret_cast<void *>(thumb.texture.GetTexID());
        out.state = MapMaterialThumbState::Ready;
        if (thumb.pending)
            mark_material_thumb_pending(); // another size stands in until this one is rendered
    }
    else if (thumb.failed)
        out.state = MapMaterialThumbState::Failed;
    else
        mark_material_thumb_pending();
    return out;
}
MapMaterialSurface map_material_surface(const std::string &name)
{
    refresh(state.used);
    MapMaterialSurface out;
    const auto key = author_name(name);
    auto it = std::lower_bound(state.tiles.begin(), state.tiles.end(), key,
                               [](const Tile &tile, const auto &value) { return tile.name < value; });
    if (it == state.tiles.end() || it->name != key || it->catalog_index == SIZE_MAX || !it->assignable)
    {
        out.reason = "not a loaded world material";
        return out;
    }
    map_assets_request_material(it->preview);
    const auto *binding = map_assets_get_material(it->preview);
    if (!binding)
    {
        auto status = map_assets_status(it->preview, MapAssetKind::Material);
        out.pending = status.pending || status.blocker.empty();
        out.reason = out.pending ? "loading" : status.blocker;
        return out;
    }
    if (!*binding)
    {
        out.reason = binding->blocker;
        return out;
    }
    if (!binding->textured || binding->depth_only || binding->shadow_only || binding->decal || binding->additive)
    {
        out.reason = "material draws no visible opaque surface";
        return out;
    }
    out.size = binding->mapping_size;
    if (!out.size[0] || !out.size[1])
        out.size = binding->texture_dimensions(0);
    if (!out.size[0] || !out.size[1])
    {
        out.reason = "material has no texture dimensions";
        return out;
    }
    out.preview = binding->picture_view();
    out.usable = true;
    return out;
}
int &map_picker_tile_size()
{
    return state.preview;
}
MapPickerTiles map_picker_tiles(float available_width)
{
    const float gap = ImGui::GetStyle().ItemSpacing.x, available = std::max(1.f, available_width);
    const float want = std::max(1.f, float(state.preview) * rsr::ui::met().scale);
    MapPickerTiles out;
    out.columns = std::max(1, int((available + gap) / (want + gap)));
    out.edge = std::max(1.f, std::floor((available - gap * float(out.columns - 1)) / float(out.columns)));
    return out;
}
bool map_picker_tile_size_control()
{
    // From 2 control heights up to the whole width: a single tile per row.
    const float scale = std::max(.01f, rsr::ui::met().scale);
    const int low = std::max(1, int(ImGui::GetFrameHeight() * 2 / scale)),
              high = std::max(low, int(ImGui::GetContentRegionAvail().x / scale));
    const auto &style = ImGui::GetStyle();
    const float side = ImGui::GetFrameHeight(), gap = style.ItemInnerSpacing.x, room = ImGui::GetContentRegionAvail().x;
    const int columns = map_picker_tiles(room).columns;
    bool changed = false;
    ImGui::PushID("picker-tile-size");
    // A small and a large picture at the ends of the slider: each makes the pictures 1 column smaller or larger.
    const auto step = [&](const char *id, float glyph, int to, const char *tip) {
        const bool possible = to >= 1 && int((room + style.ItemSpacing.x) / float(to) - style.ItemSpacing.x) >= low * scale;
        ImGui::BeginDisabled(!possible);
        const bool pressed = ImGui::InvisibleButton(id, {side, side});
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        rsr::ui::draw_icon(ImGui::GetWindowDrawList(), rsr::ui::Icon::Image, {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2},
                           side * glyph,
                           !possible                ? rsr::ui::tok().faint
                           : ImGui::IsItemHovered() ? rsr::ui::tok().text
                                                    : rsr::ui::tok().dim);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", tip);
        if (!pressed)
            return;
        state.preview = std::clamp(int(((room + style.ItemSpacing.x) / float(to) - style.ItemSpacing.x) / scale), low, high);
        changed = true;
    };
    step("smaller", .45f, columns + 1, "Smaller pictures, more in a row");
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(std::max(1.f, room - 2 * (side + gap)));
    changed |= ImGui::SliderInt("##size", &state.preview, low, high, "Picture size");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) || ImGui::IsItemActive())
        ImGui::SetTooltip("Drag to make the pictures below smaller or larger\n%d px, %d in a row", state.preview,
                          map_picker_tiles(room).columns);
    ImGui::SameLine(0, gap);
    step("larger", .9f, columns - 1, "Larger pictures, fewer in a row");
    ImGui::PopID();
    if (changed)
        ImGui::MarkIniSettingsDirty();
    return changed;
}
float map_picker_hover_edge(float tile_edge)
{
    // Twice the tile, bounded by half the smaller side of the main viewport so the tooltip stays on screen.
    const ImVec2 view = ImGui::GetMainViewport()->Size;
    return std::max(tile_edge, std::min(tile_edge * 2, std::min(view.x, view.y) * .5f));
}
float map_picker_tile_height(float edge, int caption_lines)
{
    return edge + rsr::ui::thumb_caption_height(caption_lines);
}
int map_picker_tile_columns(float edge)
{
    // Rounded: map_picker_tiles already divides the width into whole columns, float error must not drop one.
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    return std::max(1, int(std::floor((ImGui::GetContentRegionAvail().x + gap) / (edge + gap) + 1e-3f)));
}
bool map_picker_image_tile(const char *id, ImTextureRef texture, bool has_texture, const char *caption, bool selected,
                           float edge, rsr::ui::Icon fallback, bool slash, int caption_lines, bool failed,
                           const std::function<ImTextureRef(float)> &large)
{
    rsr::ui::ThumbCard card;
    card.texture = texture;
    card.has_texture = has_texture;
    card.icon = failed && !has_texture ? rsr::ui::Icon::Warning : fallback;
    card.tone = failed && !has_texture ? rsr::ui::Tone::Err : rsr::ui::Tone::Neutral;
    card.slash = slash;
    card.caption = caption;
    card.selected = selected;
    card.caption_lines = caption_lines;
    card.bone = true;
    const bool clicked = rsr::ui::thumb_card(id, card, {edge, map_picker_tile_height(edge, caption_lines)});
    // Large hover preview; the caller's tip or tooltip text appends under it (same frame tooltips merge).
    if (has_texture && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
    {
        const float big = map_picker_hover_edge(edge);
        ImTextureRef shown = texture;
        if (large)
            if (const auto made = large(big); made.GetTexID())
                shown = made;
        ImGui::BeginTooltip();
        ImGui::Image(shown, {big, big});
        ImGui::EndTooltip();
    }
    return clicked;
}
const std::string &map_model_browser_selection()
{
    return state.selected_model;
}
void draw_map_material_browser(std::string &selected, std::span<const std::string> used, ID3D11Device *device)
{
    ImGui::PushID("map-asset-material-browser");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##search", "Search materials...", &state.search);
    map_picker_tile_size_control();
    refresh(used);
    if (ImGui::Checkbox("World materials only", &state.world_only))
        state.old_search = "\x01";
    if (state.old_search != state.search)
    {
        state.old_search = state.search;
        state.filtered.clear();
        for (std::size_t i = 0; i < state.tiles.size(); ++i)
            if ((!state.world_only || state.tiles[i].assignable || state.tiles[i].used) &&
                contains(state.tiles[i].name, state.search))
                state.filtered.push_back(i);
    }
    ImGui::TextWrapped("Selected: %s", selected.c_str());
    auto selected_status = map_assets_status(selected, MapAssetKind::Material);
    const auto selected_name = author_name(selected);
    auto selected_tile = std::find_if(state.tiles.begin(), state.tiles.end(),
                                      [&](const auto &tile) { return tile.name == selected_name; });
    if (!(selected_tile != state.tiles.end() && selected_tile->tool) && !map_assets_get_material(selected))
        ImGui::TextWrapped("%s",
                           selected_status.pending ? "Loading native texture..." : selected_status.blocker.c_str());
    ImGui::TextDisabled("%zu materials", state.filtered.size());
    ImGui::Separator();
    if (ImGui::BeginChild("tiles", {0, 0}, false, ImGuiWindowFlags_AlwaysVerticalScrollbar))
    {
        ImGui::SetScrollX(0);
        const float gap = ImGui::GetStyle().ItemSpacing.x, available = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto fit = map_picker_tiles(available);
        const int columns = fit.columns;
        float width = fit.edge, thumb = std::max(1.f, width - 12),
              row_height = thumb + ImGui::GetTextLineHeight() * 3 + 18;
        int rows = int((state.filtered.size() + columns - 1) / columns);
        ImGuiListClipper clipper;
        clipper.Begin(rows, row_height);
        float left = ImGui::GetCursorPosX();
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                float y = ImGui::GetCursorPosY();
                for (int col = 0; col < columns; ++col)
                {
                    auto index = std::size_t(row) * columns + col;
                    if (index >= state.filtered.size())
                        break;
                    auto &tile = state.tiles[state.filtered[index]];
                    ImGui::SetCursorPos({left + col * (width + gap), y});
                    ImGui::PushID(tile.name.c_str());
                    if (!tile.tool)
                        map_assets_request_material(tile.preview);
                    auto *binding = map_assets_get_material(tile.preview);
                    auto status = map_assets_status(tile.preview, MapAssetKind::Material);
                    auto origin = ImGui::GetCursorScreenPos();
                    if (ImGui::InvisibleButton("tile", {width, row_height - ImGui::GetStyle().ItemSpacing.y}) &&
                        tile.assignable)
                        selected = tile.name;
                    if (tile.tool)
                        drag_source(tool_selection(tile), true);
                    else if (tile.catalog_index < map_assets_catalog().size())
                        drag_source(selection_for(map_assets_catalog()[tile.catalog_index]),
                                    tile.assignable && dependencies_ready(map_assets_catalog()[tile.catalog_index]) &&
                                        identifier(tile.preview));
                    auto *draw = ImGui::GetWindowDrawList();
                    draw->AddRectFilled(origin, {origin.x + width, origin.y + row_height - 4},
                                        IM_COL32(32, 39, 47, 255));
                    ImVec2 low{origin.x + (width - thumb) * .5f, origin.y + 5}, high{low.x + thumb, low.y + thumb};
                    auto *tool = tile.tool ? tool_preview(device, tile.name) : nullptr;
                    // Lit render through the material's own game shader; its texture shows while that renders.
                    const auto lit =
                        tile.tool ? MapMaterialThumbnail{} : map_material_thumbnail(tile.preview, {}, thumb);
                    void *texture = lit.texture                                  ? lit.texture
                                    : binding && binding->picture_view() ? static_cast<void *>(binding->picture_view())
                                    : tool                               ? static_cast<void *>(tool->texture.GetSRV())
                                                                         : nullptr;
                    if (texture)
                        draw->AddImage((ImTextureID)(intptr_t)texture, low, high);
                    else
                    {
                        draw->AddRectFilled(low, high, swatch(tile));
                        if (tile.name == "common/caulk")
                        {
                            for (int cell_y = 0; cell_y < 8; ++cell_y)
                                for (int x = 0; x < 8; ++x)
                                    if ((x + cell_y) % 2 == 0)
                                        draw->AddRectFilled(
                                            {low.x + x * thumb / 8, low.y + cell_y * thumb / 8},
                                            {low.x + (x + 1) * thumb / 8, low.y + (cell_y + 1) * thumb / 8},
                                            IM_COL32(96, 114, 128, 255));
                            float size = std::min(ImGui::GetFontSize(), thumb / 4);
                            auto text_size = ImGui::GetFont()->CalcTextSizeA(size, 10000, 0, "CAULK");
                            draw->AddText(ImGui::GetFont(), size,
                                          {low.x + (thumb - text_size.x) * .5f, low.y + (thumb - text_size.y) * .5f},
                                          IM_COL32(255, 255, 255, 255), "CAULK");
                        }
                        draw->AddRect(low, high, IM_COL32(93, 107, 118, 255));
                    }
                    if (selected_name == tile.name)
                        draw->AddRect(origin, {origin.x + width, origin.y + row_height - 4},
                                      IM_COL32(75, 187, 218, 255), 0, 0, 2);
                    auto label = tile.name.substr(
                        tile.name.find_last_of('/') == std::string::npos ? 0 : tile.name.find_last_of('/') + 1);
                    ImVec4 clip{origin.x + 4, high.y + 3, origin.x + width - 4,
                                high.y + 3 + ImGui::GetTextLineHeight() * 2};
                    draw->AddText(nullptr, ImGui::GetFontSize(), {clip.x, clip.y}, IM_COL32(225, 232, 237, 255),
                                  label.c_str(), nullptr, std::max(1.f, width - 8), &clip);
                    const char *badge = tile.tool          ? "Tool"
                                        : !tile.assignable ? "Preview only"
                                        : binding          ? "Texture"
                                        : status.pending   ? "Loading"
                                                           : "Missing";
                    draw->AddText({origin.x + 4, origin.y + row_height - ImGui::GetTextLineHeight() - 7},
                                  IM_COL32(151, 168, 181, 255), badge);
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::BeginTooltip();
                        if (texture)
                        {
                            const float big = map_picker_hover_edge(thumb);
                            const auto large = lit.texture ? map_material_thumbnail(tile.preview, {}, big)
                                                           : MapMaterialThumbnail{};
                            ImGui::Image((ImTextureID)(intptr_t)(large.texture ? large.texture : texture), {big, big});
                        }
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
                        ImGui::TextUnformatted(tile.name.c_str());
                        if (tile.guid)
                            ImGui::Text("GUID: %s", hex64(tile.guid).c_str());
                        if (!tile.package.empty())
                            ImGui::TextWrapped("Package: %s", tile.package.c_str());
                        if (!tile.blocker.empty())
                            ImGui::TextWrapped("%s", tile.blocker.c_str());
                        else if (!binding && !tile.tool)
                            ImGui::TextWrapped("%s", status.blocker.c_str());
                        if (tile.tool)
                        {
                            if (tile.name == "common/caulk")
                                ImGui::TextUnformatted("Generated CAULK editor guide");
                            else
                                ImGui::TextWrapped("Editor image: %s", tool_image_name(tile.name).c_str());
                            ImGui::TextDisabled("Editor only, invisible in game");
                            if (tool && !tool->error.empty())
                                ImGui::TextWrapped("%s", tool->error.c_str());
                        }
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
            }
    }
    ImGui::EndChild();
    ImGui::PopID();
}
std::optional<std::string> draw_map_model_browser(ID3D11Device *device)
{
    ImGui::PushID("map-asset-model-browser");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##search", "Search native model paths...", &state.search);
    refresh(state.used);
    const auto &catalog = map_assets_catalog();
    if (state.old_model_search != state.search)
    {
        state.old_model_search = state.search;
        state.model_filtered.clear();
        for (auto index : state.models)
            if (index < catalog.size() && contains(catalog[index].name, state.search))
                state.model_filtered.push_back(index);
    }
    map_picker_tile_size_control();
    std::optional<std::string> placement;
    if (!state.selected_model.empty())
    {
        auto selected = std::find_if(catalog.begin(), catalog.end(), [&](const auto &e) {
            return e.kind == MapAssetKind::Model && e.name == state.selected_model;
        });
        if (selected == catalog.end())
        {
            state.selected_model.clear();
            state.arm_selected = false;
        }
        else
        {
            // Selecting a model is placing it: the hologram arms once its mesh and dependencies are ready.
            auto model = map_assets_get_model(state.selected_model);
            ImGui::TextWrapped("%s", state.selected_model.c_str());
            if (!model)
            {
                auto status = map_assets_status(state.selected_model, MapAssetKind::Model);
                ImGui::TextWrapped("%s", status.pending ? "Loading model..." : status.blocker.c_str());
                if (!status.pending)
                    state.arm_selected = false;
            }
            else if (state.arm_selected && dependencies_ready(*selected))
            {
                placement = state.selected_model;
                state.arm_selected = false;
            }
        }
    }
    ImGui::TextDisabled("%zu models", state.model_filtered.size());
    rsr::ui::hint("Click a model to place it, or drag it into the view");
    rsr::ui::item_tooltip("Previews show each model in its standing pose with its own materials.");
    // The grid draws in the caller's window (no scrolling child): the pane keeps 1 scrollbar, and the clipper below
    // only draws the rows inside that window's visible rect.
    {
        const float gap = ImGui::GetStyle().ItemSpacing.x, available = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto fit = map_picker_tiles(available);
        const int columns = fit.columns;
        const float width = fit.edge, thumb = std::max(1.f, width - 12),
                    row_height = thumb + ImGui::GetTextLineHeight() * 2 + 16, left = ImGui::GetCursorPosX();
        ImGuiListClipper clip;
        clip.Begin(int((state.model_filtered.size() + columns - 1) / columns), row_height);
        while (clip.Step())
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
            {
                const float y = ImGui::GetCursorPosY();
                for (int col = 0; col < columns; ++col)
                {
                    const auto item = std::size_t(row) * columns + col;
                    if (item >= state.model_filtered.size())
                        break;
                    const auto &entry = catalog[state.model_filtered[item]];
                    ImGui::SetCursorPos({left + col * (width + gap), y});
                    ImGui::PushID(int(item));
                    const auto origin = ImGui::GetCursorScreenPos();
                    if (ImGui::InvisibleButton("model", {width, row_height - ImGui::GetStyle().ItemSpacing.y}))
                    {
                        state.selected_model = entry.name;
                        state.arm_selected = true;
                        map_assets_request_model(entry.name);
                    }
                    drag_source(selection_for(entry), dependencies_ready(entry) && identifier(entry.name));
                    auto preview = model_thumbnail(device, entry.name, thumb);
                    auto *draw = ImGui::GetWindowDrawList();
                    draw->AddRectFilled(origin, {origin.x + width, origin.y + row_height - 4},
                                        IM_COL32(32, 39, 47, 255));
                    const ImVec2 low{origin.x + (width - thumb) * .5f, origin.y + 5},
                        high{low.x + thumb, low.y + thumb};
                    if (preview.image)
                        draw->AddImage((ImTextureID)(intptr_t)preview.image, low, high);
                    else
                    {
                        draw->AddRectFilled(low, high, IM_COL32(25, 33, 41, 255));
                        const char *badge = !preview.blocker.empty() ? "Unavailable" : "Loading...";
                        const auto size = ImGui::CalcTextSize(badge);
                        draw->AddText({low.x + std::max(2.f, (thumb - size.x) * .5f), low.y + thumb * .4f},
                                      IM_COL32(159, 180, 193, 255), badge);
                    }
                    if (entry.name == state.selected_model)
                        draw->AddRect(origin, {origin.x + width, origin.y + row_height - 4},
                                      IM_COL32(75, 187, 218, 255), 0, 0, 2);
                    auto slash = entry.name.find_last_of("/\\");
                    auto label = entry.name.substr(slash == std::string::npos ? 0 : slash + 1);
                    ImVec4 clip_rect{origin.x + 4, high.y + 3, origin.x + width - 4, origin.y + row_height - 4};
                    draw->AddText(nullptr, ImGui::GetFontSize(), {clip_rect.x, clip_rect.y},
                                  IM_COL32(225, 232, 237, 255), label.c_str(), nullptr, std::max(1.f, width - 8),
                                  &clip_rect);
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::BeginTooltip();
                        if (preview.image)
                        {
                            const float big = map_picker_hover_edge(thumb);
                            ImGui::Image((ImTextureID)(intptr_t)preview.image, {big, big});
                        }
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
                        ImGui::TextWrapped("%s", entry.name.c_str());
                        ImGui::TextWrapped("Package: %s", entry.package.c_str());
                        if (!preview.blocker.empty())
                            ImGui::TextWrapped("%s", preview.blocker.c_str());
                        if (!entry.blocker.empty())
                            ImGui::TextWrapped("%s", entry.blocker.c_str());
                        auto status = map_assets_status(entry.name, MapAssetKind::Model);
                        if (!status.blocker.empty())
                            ImGui::TextWrapped("%s", status.blocker.c_str());
                        ImGui::TextWrapped(
                            "Geometry thumbnail only. Material, streaming and runtime readiness are separate.");
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
            }
    }
    ImGui::PopID();
    return placement;
}
void test_map_asset_browser()
{
    test_map_asset_catalog();
    auto need = [](bool value, const char *why) {
        if (!value)
            throw Error(why);
    };
    MapAssetSelection source{
        MapBrowserAssetKind::ToolMaterial, "tools/toolsclip", "tools/toolsclip", "Editor tool textures", 0,
        map_assets_catalog_revision()};
    DragData encoded;
    need(pack_drag(source, encoded), "Typed asset payload did not encode");
    MapAssetSelection decoded;
    std::string error;
    need(decode_map_asset_drop(&encoded, sizeof(encoded), decoded, error) && decoded.kind == source.kind &&
             decoded.path == source.path && decoded.authoring_path == source.authoring_path &&
             decoded.package == source.package,
         "Typed asset payload lost exact identity");
    decoded.path = "unchanged";
    need(!decode_map_asset_drop(&encoded, sizeof(encoded) - 1, decoded, error) && decoded.path == "unchanged",
         "Truncated payload mutated output");
    auto bad = encoded;
    bad.schema = 0;
    need(!decode_map_asset_drop(&bad, sizeof(bad), decoded, error), "Unknown payload schema admitted");
    bad = encoded;
    bad.kind = UINT32_MAX;
    need(!decode_map_asset_drop(&bad, sizeof(bad), decoded, error), "Unknown asset kind admitted");
    bad = encoded;
    bad.revision ^= 1;
    need(!decode_map_asset_drop(&bad, sizeof(bad), decoded, error), "Stale catalog payload admitted");
    bad = encoded;
    bad.path.fill('x');
    need(!decode_map_asset_drop(&bad, sizeof(bad), decoded, error), "Unterminated payload path admitted");
    bad = encoded;
    bad.guid = 1;
    need(!decode_map_asset_drop(&bad, sizeof(bad), decoded, error), "Tool payload with forged GUID admitted");
    auto unsafe = source;
    unsafe.path = unsafe.authoring_path = "../tools/toolsclip";
    need(pack_drag(unsafe, bad) && !decode_map_asset_drop(&bad, sizeof(bad), decoded, error),
         "Traversing asset identifier admitted");
    auto missing = source;
    missing.kind = MapBrowserAssetKind::Model;
    missing.path = missing.authoring_path = "mdl/__resource_browser_missing_test/model.rmdl";
    missing.package = "not-loaded.rpak";
    missing.guid = 0xfedcba9876543210ull;
    need(pack_drag(missing, bad) && bad.guid == missing.guid &&
             !decode_map_asset_drop(&bad, sizeof(bad), decoded, error),
         "Missing exact model provider admitted or GUID lost");
    need(author_name("material/World/Test_WLDC.rpak") == "world/test", "Material authoring path normalization changed");
    MapAssetEntry world;
    world.kind = MapAssetKind::Material;
    world.name = "material/world/test_wldc.rpak";
    need(world_material_supported(world), "Supported world family was blocked");
    world.name = "material/world/test_rgdu.rpak";
    need(!world_material_supported(world), "Unsupported world material family admitted");
}

}
