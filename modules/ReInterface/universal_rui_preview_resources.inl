} // namespace universal_internal
} // namespace rsr
#include "formats/material.hpp"
#include "formats/audio.hpp"
#include "foundation/map_vpk_source.hpp"
namespace rsr
{
namespace universal_internal
{
namespace native_rui_preview
{

std::map<unsigned, std::string> indexed_strings(const V *node, unsigned limit)
{
    std::map<unsigned, std::string> result;
    if (!node || !node->IsObject())
        return result;
    for (auto entry = node->MemberBegin(); entry != node->MemberEnd(); ++entry)
    {
        if (!entry->value.IsString())
            continue;
        const std::string_view key{entry->name.GetString(), entry->name.GetStringLength()};
        unsigned offset = 0;
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), offset);
        if (parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size() && offset < limit)
            result.emplace(offset, entry->value.GetString());
    }
    return result;
}

// Every binding schema whose images, text and tokens tables this reader understands, the one the evaluator writes first.
// The evaluator takes its schema from the same file.
const std::vector<std::string> &preview_binding_schemas()
{
    static const auto result = [] {
        const auto file = root() / "modules" / "ReInterface" / "rui" / "preview_bindings_schemas.json";
        J list;
        list.Parse(read(file).c_str());
        if (list.HasParseError() || !list.IsArray() || list.Empty())
            throw Error(path_text(file.filename()) + " has no list of schemas");
        std::vector<std::string> schemas;
        for (const auto &schema : list.GetArray())
            if (schema.IsString())
                schemas.push_back(schema.GetString());
            else
                throw Error(path_text(file.filename()) + " has a schema that is not text");
        return schemas;
    }();
    return result;
}

bool current_preview_bindings(const V &bindings)
{
    return str(bindings, "schema") == preview_binding_schemas().front();
}

bool readable_preview_bindings(const V &bindings)
{
    const auto &schemas = preview_binding_schemas();
    return std::find(schemas.begin(), schemas.end(), str(bindings, "schema")) != schemas.end();
}

struct CallbackInput
{
    unsigned offset, slot;
    std::string kind;
    std::variant<int, std::string> value;
};

struct Resources
{
    std::map<unsigned, std::string> images, text;
    std::set<unsigned> unboundImages;
    std::map<std::string, std::string> tokens;
    std::vector<CallbackInput> inputs;

    std::string localized(std::string content) const
    {
        if (content.starts_with('#'))
        {
            if (const auto token = tokens.find(lower(content.substr(1))); token != tokens.end())
                return token->second;
        }
        return content;
    }
};

Resources resources(const V &manifest, unsigned instanceSize)
{
    Resources result;
    const auto *node = field(manifest, "preview_bindings");
    if (node && readable_preview_bindings(*node))
    {
        result.images = indexed_strings(field(*node, "images"), instanceSize);
        if (const auto *slots = field(*node, "unbound_images"); slots && slots->IsArray())
        {
            for (const auto &slot : slots->GetArray())
                if (slot.IsUint() && slot.GetUint() < instanceSize)
                    result.unboundImages.insert(slot.GetUint());
        }
        result.text = indexed_strings(field(*node, "text"), instanceSize);
        if (const auto *tokens = field(*node, "tokens"); tokens && tokens->IsObject())
        {
            for (auto entry = tokens->MemberBegin(); entry != tokens->MemberEnd(); ++entry)
                if (entry->value.IsString())
                    result.tokens.emplace(lower(entry->name.GetString()), entry->value.GetString());
        }
    }
    if (node)
        if (const auto *inputs = field(*node, "inputs"); inputs && inputs->IsObject())
        {
            for (auto row = inputs->MemberBegin(); row != inputs->MemberEnd(); ++row)
            {
                unsigned offset = 0;
                const auto *begin = row->name.GetString();
                const auto *end = begin + row->name.GetStringLength();
                const auto parsed = std::from_chars(begin, end, offset);
                const auto *slot = field(row->value, "slot");
                const auto *value = field(row->value, "value");
                if (parsed.ec != std::errc{} || parsed.ptr != end || offset >= instanceSize || !slot ||
                    !slot->IsUint() || !value)
                    continue;
                const auto kind = str(row->value, "kind");
                if (value->IsInt())
                    result.inputs.push_back({offset, slot->GetUint(), kind, value->GetInt()});
                else if (value->IsString())
                    result.inputs.push_back({offset, slot->GetUint(), kind, std::string(value->GetString())});
            }
            std::sort(result.inputs.begin(), result.inputs.end(),
                      [](const auto &a, const auto &b) { return a.slot < b.slot; });
        }
    for (auto &[offset, image] : indexed_strings(field(manifest, "preview_images"), instanceSize))
        result.images.insert_or_assign(offset, std::move(image));
    for (auto &[offset, text] : indexed_strings(field(manifest, "preview_text"), instanceSize))
        result.text.insert_or_assign(offset, std::move(text));
    return result;
}

// What a UI atlas stores for an image besides its texture rectangle. Both engines read it alike (
// TF|2 engine). Sprites that are not atlas images keep the neutral values.
struct ImageRecord
{
    std::array<float, 4> bounds{0.f, 0.f, 1.f, 1.f}; // part of the image that holds texels: min x, y, max x, y
    std::array<float, 2> offset{0.f, 0.f}, scale{1.f, 1.f}; // image uv to texture rectangle uv
    std::uint8_t flags = 0;                                 // added to the flags of every job that draws the image
    bool atlasImage = false;
};

// The records of 1 UI atlas in image order. Empty when the atlas cannot be read.
std::vector<ImageRecord> image_records(const Package &package, const Asset &asset)
{
    std::vector<ImageRecord> result;
    try
    {
        const auto document = inspect_auxiliary(package, asset);
        const auto column = [&](std::string_view name) {
            return std::size_t(std::find(document.columns.begin(), document.columns.end(), name) -
                               document.columns.begin());
        };
        const std::array columns{column("crop_left"),      column("crop_top"),       column("anchor_end_x"),
                                 column("anchor_end_y"),   column("anchor_start_x"), column("anchor_start_y"),
                                 column("ratio_x"),        column("ratio_y"),        column("flags")};
        for (const auto &row : document.rows)
        {
            auto &record = result.emplace_back();
            record.atlasImage = true;
            const auto read = [&](std::size_t at, auto &value) {
                if (at >= row.size() || row[at].empty())
                    return false;
                const auto &text = row[at];
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
                return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
            };
            read(columns[8], record.flags);
            // An atlas can leave the placements out.
            std::array<float, 8> placed{};
            bool complete = true;
            for (std::size_t i = 0; i < placed.size(); ++i)
                complete = read(columns[i], placed[i]) && std::isfinite(placed[i]) && complete;
            if (!complete)
                continue;
            record.bounds = {-placed[0], -placed[1], placed[2], placed[3]};
            record.offset = {placed[4], placed[5]};
            record.scale = {placed[6], placed[7]};
        }
    }
    catch (const Error &)
    {
        result.clear();
    }
    return result;
}

#include "universal_rui_preview_movie.inl"
#include "universal_rui_preview_keys.inl"

struct Sprite
{
    std::shared_ptr<GpuTexture> atlas; // a movie's luma plane when `movie` is set
    UiQuad image;
    ImageRecord record{};
    std::shared_ptr<Movie> movie{};
};

struct GlyphPlane
{
    unsigned width = 0, height = 0;
    Bytes distance;
};

GpuTexture upload_checked_atlas(ID3D11Device *device, const Bytes &dds)
{
    auto atlas = upload_dds(device, dds);
    if (atlas.slices != 1 || atlas.cube || atlas.volume)
        throw Error("The picture sheet of this RUI cannot be read");
    return atlas;
}

// The engine creates RUI atlases with their stored format (BC7_UNORM_SRGB), so its shader reads linear texels.
// The preview shader does the same: colour textures keep or get an sRGB format, plain formats hold linear data.
inline constexpr bool linear_rui_texels = true;

// Colour texels stored in a file that does not record their encoding (VTF): display-encoded, so read as sRGB.
void mark_display_encoded(Bytes &dds)
{
    if (!linear_rui_texels || dds.size() < 148 || View{dds}.u32(84) != 0x30315844)
        return;
    unsigned format = View{dds}.u32(128);
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        break;
    case DXGI_FORMAT_BC1_UNORM:
        format = DXGI_FORMAT_BC1_UNORM_SRGB;
        break;
    case DXGI_FORMAT_BC2_UNORM:
        format = DXGI_FORMAT_BC2_UNORM_SRGB;
        break;
    case DXGI_FORMAT_BC3_UNORM:
        format = DXGI_FORMAT_BC3_UNORM_SRGB;
        break;
    case DXGI_FORMAT_BC7_UNORM:
        format = DXGI_FORMAT_BC7_UNORM_SRGB;
        break;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        break;
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        format = DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
        break;
    default:
        return;
    }
    for (unsigned i = 0; i < 4; ++i)
        dds[128 + i] = std::uint8_t(format >> (8 * i));
}

// Makes a DX10 DDS deliver the texels the preview shader expects. Older DDS headers carry no sRGB format.
void set_texel_encoding(Bytes &dds)
{
    if (linear_rui_texels || dds.size() < 148 || View{dds}.u32(84) != 0x30315844)
        return;
    unsigned format = View{dds}.u32(128);
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
        --format;
        break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        format = DXGI_FORMAT_B8G8R8A8_UNORM;
        break;
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        format = DXGI_FORMAT_B8G8R8X8_UNORM;
        break;
    default:
        return;
    }
    for (unsigned i = 0; i < 4; ++i)
        dds[128 + i] = std::uint8_t(format >> (8 * i));
}

GpuTexture load_atlas(const Package &package, const Asset &asset, ID3D11Device *device,
                      GlyphPlane *glyphPlane = nullptr)
{
    auto output = export_rpak_texture(package, asset);
    for (auto &file : output.files)
    {
        if (lower(path_text(path_utf8(file.path).extension())) != ".dds")
            continue;
        const View dds{file.bytes};
        // The format word and the 148-byte data offset exist only behind a DX10 extended header.
        if (file.bytes.size() < 148 || dds.u32(84) != 0x30315844)
            return upload_checked_atlas(device, file.bytes);
        const unsigned format = dds.u32(128);
        if (glyphPlane && format == DXGI_FORMAT_R8_UNORM)
        {
            const auto width = dds.u32(16), height = dds.u32(12);
            const auto stride = dds.u32(20);
            constexpr std::size_t dataOffset = 148;
            if (width && height && stride >= width &&
                file.bytes.size() >= dataOffset && std::uint64_t(stride) * height <= file.bytes.size() - dataOffset)
            {
                glyphPlane->width = width;
                glyphPlane->height = height;
                glyphPlane->distance.resize(std::size_t(width) * height);
                for (unsigned y = 0; y < height; ++y)
                    std::copy_n(file.bytes.data() + dataOffset + std::size_t(y) * stride, width,
                                glyphPlane->distance.data() + std::size_t(y) * width);
            }
        }
        set_texel_encoding(file.bytes);
        return upload_checked_atlas(device, file.bytes);
    }
    throw Error("The picture sheet of this RUI cannot be read");
}

using PackageSnapshot = std::shared_ptr<const std::vector<Package>>;

using SampleNumber = std::variant<int, float, std::vector<float>>;

struct PreviewInputs
{
    std::vector<fs::path> packages;
    std::map<unsigned, fs::path> children;
    std::map<unsigned, std::string> targets;
    std::map<unsigned, fs::path> sceneFiles;
    std::map<unsigned, std::string> sampleText;
    std::map<unsigned, SampleNumber> sampleNumbers;
    std::map<std::string, int> counterSamples;
    bool linkCounters = true;
    bool dummyText = true;
    bool simulated = false; // the bindings hold a simulated frame, so empty text is really empty
    bool dummyNumbers = true;
    std::map<unsigned, fs::path> renderTargetFiles;
    std::set<unsigned> renderTargetCapture;
    std::map<unsigned, unsigned> nativeTargetCapture;
    bool requestWorldFrame = false;
    std::string liveState;
    fs::path liveStateFile;
    bool ignoreDeclaredState = false;
    std::map<unsigned, std::variant<int, std::string>> arguments;
};

fs::path relative_resource(const fs::path &project, const std::string &path)
{
    return project.parent_path() / path_utf8(path);
}

struct SpriteDirectory
{
    std::map<std::uint32_t, std::vector<fs::path>> packages;
    std::map<std::string, std::string> itemArtwork;
    // The shared index of installed assets, or null with the reason it could not be read.
    std::shared_ptr<const AssetLocator> installed;
    std::string installedError;
};

enum class Discovery
{
    sprites,
    artwork,
    installed
};

struct ItemTierArtwork
{
    fs::path family;
    std::string owner, layout, image;
};

const V *setting_value(const V &fields, std::string_view name)
{
    if (!fields.IsArray())
        return nullptr;
    for (const auto &entry : fields.GetArray())
        if (str(entry, "name") == name)
            return field(entry, "value");
    return nullptr;
}

void collect_item_tier_artwork(const Package &package, std::vector<ItemTierArtwork> &artwork)
{
    for (const auto &asset : package.assets)
    {
        if (asset.type != "stgs" || !asset.name.starts_with("settings/itemflav/gcard_badge/"))
            continue;
        try
        {
            const auto report = preview_structured(package, asset);
            J settings;
            settings.Parse(report.text.c_str());
            const auto *data = field(settings, "data");
            const auto *fields = data ? field(*data, "fields") : nullptr;
            const auto *ownLayout = fields ? setting_value(*fields, "hasOwnRui") : nullptr;
            const auto *tiers = fields ? setting_value(*fields, "tiers") : nullptr;
            if (!ownLayout || !ownLayout->IsBool() || ownLayout->GetBool() || !tiers || !tiers->IsArray())
                continue;
            const auto path = path_utf8(asset.name);
            const auto ownerPath = path.parent_path();
            const auto family = ownerPath.parent_path() / path.filename();
            const auto owner = path_text(ownerPath.filename());
            for (const auto &tier : tiers->GetArray())
            {
                const auto *layout = setting_value(tier, "ruiAsset");
                const auto *image = setting_value(tier, "imageAsset");
                if (!layout || !layout->IsString() || !layout->GetStringLength() || !image || !image->IsString() ||
                    !image->GetStringLength())
                    continue;
                artwork.push_back(
                    {family, owner, path_text(path_utf8(layout->GetString()).stem()), image->GetString()});
            }
        }
        catch (const Error &)
        {
        }
    }
}

std::map<std::string, std::string> index_item_tier_artwork(const std::vector<ItemTierArtwork> &artwork)
{
    std::map<std::string, std::string> result;
    std::map<fs::path, std::set<std::string>> owners;
    for (const auto &tier : artwork)
        owners[tier.family].insert(tier.owner);
    const auto add = [&](const std::string &layout, const std::string &image) {
        auto [entry, inserted] = result.try_emplace(layout, image);
        if (!inserted && entry->second != image)
            entry->second.clear();
    };
    for (const auto &tier : artwork)
    {
        add(tier.layout, tier.image);
        // A family can refer to one character's layout from every owner's
        // settings. Resolve another owner's export only when the canonical
        // layout contains exactly one owner token from that family.
        std::optional<std::pair<std::size_t, std::size_t>> token;
        for (const auto &owner : owners.at(tier.family))
        {
            const auto key = "_" + owner + "_";
            const auto at = tier.layout.find(key);
            if (at == std::string::npos)
                continue;
            if (token || tier.layout.find(key, at + 1) != std::string::npos)
            {
                token.reset();
                break;
            }
            token = {at + 1, owner.size()};
        }
        if (token)
        {
            auto alias = tier.layout;
            alias.replace(token->first, token->second, tier.owner);
            add(alias, tier.image);
        }
    }
    return result;
}

std::shared_ptr<const SpriteDirectory> index_sprite_directory(const fs::path &directory, bool forArtwork)
{
    using Identity = std::tuple<fs::path, std::uintmax_t, fs::file_time_type>;
    std::vector<Identity> files;
    std::error_code error;
    for (fs::directory_iterator item(directory, error), end; !error && item != end; item.increment(error))
    {
        std::error_code status;
        if (!item->is_regular_file(status) || lower(path_text(item->path().extension())) != ".rpak")
            continue;
        const auto size = item->file_size(status);
        if (status)
            continue;
        const auto modified = item->last_write_time(status);
        if (!status)
            files.emplace_back(item->path(), size, modified);
    }
    std::sort(files.begin(), files.end());

    // One background job per directory and resource kind retains only this index. Packages open in parallel
    // under the shared memory budget; per-file results merge in sorted file order, so the index is identical
    // to a serial scan.
    struct FileIndex
    {
        std::vector<std::uint32_t> hashes;
        std::vector<ItemTierArtwork> artwork;
    };
    std::vector<FileIndex> perFile(files.size());
    parallel_for_budgeted(
        files.size(), [&](std::size_t i) { return std::uint64_t(std::get<1>(files[i])); }, parallel_package_budget,
        [&](std::size_t i) {
            const auto &path = std::get<0>(files[i]);
            auto &out = perFile[i];
            try
            {
                if (!rpak_may_contain_type(path, forArtwork ? "stgs" : "uimg"))
                    return;
                const auto package = open_rpak(path);
                if (forArtwork)
                {
                    collect_item_tier_artwork(package, out.artwork);
                    return;
                }
                for (const auto &asset : package.assets)
                {
                    if (asset.type != "uimg")
                        continue;
                    try
                    {
                        for (const auto &image : preview_ui(package, asset).images)
                            if (image.blocker.empty())
                                out.hashes.push_back(image.hash);
                    }
                    catch (const Error &)
                    {
                    }
                }
            }
            catch (const Error &)
            {
            }
        });
    auto result = std::make_shared<SpriteDirectory>();
    std::vector<ItemTierArtwork> artwork;
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        const auto &path = std::get<0>(files[i]);
        for (const auto hash : perFile[i].hashes)
        {
            auto &matches = result->packages[hash];
            if (matches.empty() || matches.back() != path)
                matches.push_back(path);
        }
        std::move(perFile[i].artwork.begin(), perFile[i].artwork.end(), std::back_inserter(artwork));
    }
    result->itemArtwork = index_item_tier_artwork(artwork);
    return result;
}

// The shared index loads on its own thread and has no future to wait on, so this job waits for it. A preview that
// needed the index then reloads like one that needed a folder index.
std::shared_ptr<const SpriteDirectory> wait_for_installed_assets()
{
    auto result = std::make_shared<SpriteDirectory>();
    while (!(result->installed = installed_asset_index(&result->installedError)) && result->installedError.empty())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return result;
}

// Inspect installed Steam library metadata rather than assuming a game, app ID,
// drive letter, or archive filename. VTF matches still require the full member path.
const std::vector<fs::path> &installed_rui_vpk_directories()
{
    static const auto result = [] {
        std::set<fs::path> folders;
        for (const auto &library : steamLibraries())
        {
            std::error_code error;
            for (fs::directory_iterator
                     games(library / "steamapps/common", fs::directory_options::skip_permission_denied, error),
                 end;
                 !error && games != end; games.increment(error))
            {
                std::error_code typeError;
                if (!games->is_directory(typeError))
                    continue;
                const auto content = games->path();
                folders.insert(content);
                folders.insert(content / "vpk");
                for (fs::directory_iterator child(content, fs::directory_options::skip_permission_denied, typeError),
                     stop;
                     !typeError && child != stop; child.increment(typeError))
                {
                    std::error_code kind;
                    if (child->is_directory(kind))
                        folders.insert(child->path());
                }
            }
        }
        std::vector<fs::path> archives;
        for (const auto &folder : folders)
        {
            std::error_code error;
            for (fs::directory_iterator item(folder, fs::directory_options::skip_permission_denied, error), end;
                 !error && item != end; item.increment(error))
            {
                std::error_code kind;
                if (item->is_regular_file(kind) && lower(path_text(item->path().filename())).ends_with("_dir.vpk"))
                    archives.push_back(item->path());
            }
        }
        return archives;
    }();
    return result;
}

struct NativeTypeface;

class SpriteCatalog
{
    using Entry = std::pair<const Package *, const Asset *>;
    PackageSnapshot snapshot;
    ID3D11Device *device;
    std::vector<std::shared_ptr<const Package>> opened;
    std::map<fs::path, const Package *> paths;
    struct AtlasImage
    {
        UiQuad quad;
        ImageRecord record;
    };
    // What 1 package holds. Every catalog that has the package open shares it.
    struct Contents
    {
        std::map<std::uint32_t, std::vector<AtlasImage>> images;
        std::map<std::uint64_t, std::size_t> textures; // positions in the package's assets
    };
    std::map<const Package *, std::shared_ptr<const Contents>> contents;
    std::map<Entry, std::shared_ptr<GpuTexture>> atlases;
    std::map<fs::path, std::shared_ptr<Movie>> movies;
    using DirectoryKey = std::pair<fs::path, Discovery>;
    struct ImageHit
    {
        const Package *package = nullptr;
        const AtlasImage *image = nullptr;
    };
    // Images and textures found outside the loaded packages. Previews recompose every frame, so each search runs once.
    std::map<std::pair<std::vector<const Package *>, std::uint32_t>, ImageHit> discoveredImages;
    std::map<std::pair<fs::path, std::uint64_t>, const Package *> discoveredAssets;
    std::map<std::string, const Package *> discoveredArchives;
    std::optional<KeyBindings> keyBindings;
    std::pair<bool, fs::file_time_type> keyBindingsFor{};
    std::map<Entry, std::string> textureFailures;
    std::map<fs::path, std::string> packageFailures;
    std::set<std::string> missing;
    std::map<DirectoryKey, std::shared_future<std::shared_ptr<const SpriteDirectory>>> directories;
    std::set<DirectoryKey> unresolvedDirectories;
    std::optional<std::vector<fs::path>> availableVpks;
    // Reader device for shared game scenes, created once per catalog on the preview adapter and dropped
    // after any failure so a removed device is recreated on the next capture.
    Microsoft::WRL::ComPtr<ID3D11Device1> sceneReader;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> sceneContext;

    // Null while the index is still being built. The preview is then reported as pending and reloads when it is ready.
    const SpriteDirectory *directory_index(const fs::path &folder, Discovery kind)
    {
        // A folder's write time changes when a package is added, removed or replaced, which starts a new index.
        using JobKey = std::pair<DirectoryKey, fs::file_time_type>;
        static std::mutex guard;
        static std::map<JobKey, std::shared_future<std::shared_ptr<const SpriteDirectory>>> jobs;
        const DirectoryKey key{folder, kind};
        auto [catalog, fresh] = directories.try_emplace(key);
        if (fresh)
        {
            fs::file_time_type changed{};
            if (kind != Discovery::installed)
            {
                std::error_code error;
                changed = fs::last_write_time(folder, error);
                if (error)
                    changed = {};
            }
            std::lock_guard lock(guard);
            auto [job, start] = jobs.try_emplace(JobKey{key, changed});
            if (start)
                job->second = std::async(std::launch::async, [key] {
                                  return key.second == Discovery::installed
                                             ? wait_for_installed_assets()
                                             : index_sprite_directory(key.first, key.second == Discovery::artwork);
                              }).share();
            catalog->second = job->second;
        }
        if (catalog->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        {
            unresolvedDirectories.insert(key);
            return nullptr;
        }
        return catalog->second.get().get();
    }

    const Package *add(const fs::path &input)
    {
        const auto extension = lower(path_text(input.extension()));
        if (extension != ".rpak" && extension != ".vpk")
            return nullptr;
        const auto key = path_utf8(lower(path_text(fs::weakly_canonical(input), false)));
        if (const auto found = paths.find(key); found != paths.end())
            return found->second;
        opened.push_back(rsr::map::open_package_shared(input));
        paths.emplace(key, opened.back().get());
        return opened.back().get();
    }

    void index(const Package &package)
    {
        static PackageCache<Contents> shared;
        if (auto &held = contents[&package]; !held)
            held = shared.get(package, [](const Package &read) { return contents_of(read); });
    }
    static Contents contents_of(const Package &package)
    {
        Contents out;
        for (std::size_t at = 0; at < package.assets.size(); ++at)
        {
            const auto &asset = package.assets[at];
            if (asset.type == "txtr")
                out.textures.try_emplace(asset.guid, at);
            if (asset.type != "uimg")
                continue;
            try
            {
                auto atlas = preview_ui(package, asset);
                const auto records = image_records(package, asset);
                for (std::size_t i = 0; i < atlas.images.size(); ++i)
                {
                    auto &image = atlas.images[i];
                    if (!image.blocker.empty())
                        continue;
                    ImageRecord record;
                    record.atlasImage = true;
                    if (records.size() == atlas.images.size())
                        record = records[i];
                    const auto hash = image.hash;
                    out.images[hash].push_back({std::move(image), record});
                }
            }
            catch (const Error &)
            {
            }
        }
        return out;
    }
    static const Asset *texture_asset(const Package &package, const Contents &held, std::uint64_t guid)
    {
        const auto found = held.textures.find(guid);
        return found == held.textures.end() ? nullptr : &package.assets[found->second];
    }

    std::shared_ptr<GpuTexture> texture(const Package &package, std::uint64_t guid)
    {
        const auto *found = texture_asset(package, *contents.at(&package), guid);
        if (!found)
            return {};
        const Entry entry{&package, found};
        auto [cached, fresh] = atlases.try_emplace(entry);
        if (fresh)
        {
            try
            {
                cached->second = std::make_shared<GpuTexture>(load_atlas(package, *found, device));
            }
            catch (const std::exception &cause)
            {
                textureFailures[entry] = path_text(package.path.filename()) + ": " + cause.what();
            }
        }
        return cached->second;
    }

    // Opens a package found by an index. A failure is kept so a missing image can name it.
    const Package *open_discovered(const fs::path &path)
    {
        if (packageFailures.contains(path))
            return nullptr;
        try
        {
            const auto *package = add(path);
            if (package)
                index(*package);
            return package;
        }
        catch (const std::exception &cause)
        {
            packageFailures.emplace(path, path_text(path.filename()) + ": " + cause.what());
            return nullptr;
        }
    }

    // Distinct package folders in scope order, so an image comes from its own game before any other.
    static std::vector<fs::path> package_folders(const std::vector<const Package *> &packages)
    {
        std::vector<fs::path> folders;
        for (const auto *package : packages)
            if (package->format == "rpak")
                if (auto folder = package->path.parent_path();
                    std::find(folders.begin(), folders.end(), folder) == folders.end())
                    folders.push_back(std::move(folder));
        return folders;
    }

    // The engine keeps 1 entry per hash and a later load replaces it, so a patch wins over the package it patches.
    // Copies in another folder belong to another game or mod and never replace the first folder's image.
    ImageHit loaded_image(const std::vector<const Package *> &packages, std::uint32_t hash) const
    {
        ImageHit best;
        std::size_t bestIndex = 0;
        for (std::size_t i = 0; i < packages.size(); ++i)
        {
            const auto &table = contents.at(packages[i])->images;
            const auto found = table.find(hash);
            if (found == table.end() || found->second.empty())
                continue;
            if (!best.package || (packages[i]->path.parent_path() == best.package->path.parent_path() &&
                                  package_supersedes(*packages[i], i, *best.package, bestIndex)))
            {
                best = {packages[i], &found->second.back()};
                bestIndex = i;
            }
        }
        return best;
    }

    // Loaded packages first, then every package folder in scope. searching is set while an index is still building.
    ImageHit locate_image(const std::vector<const Package *> &packages, std::uint32_t hash, bool discover,
                          bool &searching)
    {
        auto hit = loaded_image(packages, hash);
        if (hit.package || !discover)
            return hit;
        const std::pair key{packages, hash};
        if (const auto known = discoveredImages.find(key); known != discoveredImages.end())
            return known->second;
        for (const auto &folder : package_folders(packages))
        {
            const auto *catalog = directory_index(folder, Discovery::sprites);
            if (!catalog)
            {
                searching = true;
                return {};
            }
            const auto found = catalog->packages.find(hash);
            if (found == catalog->packages.end())
                continue;
            std::vector<const Package *> candidates;
            for (const auto &path : found->second)
                if (const auto *package = open_discovered(path))
                    candidates.push_back(package);
            hit = loaded_image(candidates, hash);
            if (hit.package)
                break;
        }
        discoveredImages.emplace(key, hit);
        return hit;
    }

    // The installed package that holds an asset no loaded package has: the owner's folder first, newest copy first.
    const Package *locate_asset(const Package &owner, std::uint64_t guid, std::string_view type, bool &searching)
    {
        const std::pair key{owner.path.parent_path(), guid};
        if (const auto known = discoveredAssets.find(key); known != discoveredAssets.end())
            return known->second;
        const auto *catalog = directory_index({}, Discovery::installed);
        if (!catalog)
        {
            searching = true;
            return nullptr;
        }
        const Package *best = nullptr;
        if (catalog->installed)
        {
            const auto lookup = catalog->installed->find_guid(guid);
            for (const bool ownFolder : {true, false})
            {
                for (const auto &candidate : lookup.candidates)
                {
                    std::error_code error;
                    const bool local = fs::equivalent(candidate.source.package.parent_path(), key.first, error);
                    if (candidate.type != type || local != ownFolder)
                        continue;
                    const auto *package = open_discovered(candidate.source.package);
                    if (package && (!best || package_supersedes(*package, 1, *best, 0)))
                        best = package;
                }
                if (best)
                    break;
            }
        }
        discoveredAssets.emplace(key, best);
        return best;
    }

    std::shared_ptr<GpuTexture> scoped_texture(const Package &owner, std::uint64_t guid,
                                               const std::vector<const Package *> &packages, bool discover,
                                               bool &searching)
    {
        if (auto own = texture(owner, guid))
            return own;
        for (const auto *package : packages)
            if (package != &owner)
                if (auto found = texture(*package, guid))
                    return found;
        if (discover)
            if (const auto *package = locate_asset(owner, guid, "txtr", searching))
                return texture(*package, guid);
        return {};
    }

    std::string texture_problem(std::uint64_t guid) const
    {
        for (const auto &[entry, reason] : textureFailures)
            if (entry.second->guid == guid)
                return reason;
        std::string reason = "atlas texture 0x" + hex64(guid) + " is not in any loaded or indexed package";
        if (const auto index = directories.find({fs::path{}, Discovery::installed});
            index != directories.end() && index->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            if (const auto &error = index->second.get()->installedError; !error.empty())
                reason += " (" + error + ")";
        return reason;
    }

    // Published names, 0x image hashes and 0x asset GUIDs all reduce to the 32-bit key of the engine's image table.
    static std::optional<std::uint64_t> image_guid(const std::string &name)
    {
        if (!name.starts_with("0x"))
            return string_to_guid(name);
        std::uint64_t guid = 0;
        const auto parsed = std::from_chars(name.data() + 2, name.data() + name.size(), guid, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size())
            return {};
        return guid;
    }

    std::optional<Sprite> atlas_image(const std::vector<const Package *> &packages, std::uint64_t guid, bool discover,
                                      bool &searching, std::string *problem = nullptr)
    {
        const auto hash = std::uint32_t(guid) ^ std::uint32_t(guid >> 32);
        const auto hit = locate_image(packages, hash, discover, searching);
        if (!hit.package)
        {
            if (problem)
            {
                *problem = "no loaded or installed UI atlas has it";
                for (const auto &[path, reason] : packageFailures)
                    *problem += "; " + reason;
            }
            return {};
        }
        if (auto atlas = scoped_texture(*hit.package, hit.image->quad.texture_guid, packages, discover, searching))
            return Sprite{std::move(atlas), hit.image->quad, hit.image->record};
        if (problem)
            *problem = texture_problem(hit.image->quad.texture_guid);
        return {};
    }

  public:
    /* Built faces by (package, descriptor): the previews recompose every frame and glyph tables never change. */
    std::map<std::pair<const Package *, std::uint64_t>, std::shared_ptr<NativeTypeface>> typefaces;
    void begin_preview()
    {
        unresolvedDirectories.clear();
        missing.clear();
    }

    // 1 line for each image, font or package this preview needed and could not load, with the reason.
    std::vector<std::string> missing_resources() const { return {missing.begin(), missing.end()}; }

    // Resolves a RUI image exactly as the engine does: only the name's
    // hash counts, only UI atlas images qualify, and an unknown name draws the image called "missing".
    std::optional<Sprite> image(const std::vector<const Package *> &packages, const std::string &name)
    {
        if (!device || name.empty())
            return {};
        bool searching = false;
        std::string problem = "not a valid image hash";
        if (const auto guid = image_guid(name))
            if (auto sprite = atlas_image(packages, *guid, true, searching, &problem))
                return sprite;
        if (searching)
            return {};
        missing.insert("Image " + name + ": " + problem);
        return atlas_image(packages, string_to_guid("missing"), true, searching);
    }

    // The key a `%name%` code shows, or null when no key has that command or name.
    const KeyBindings::Row *key_binding(const std::vector<const Package *> &packages, bool titanfall,
                                        const std::string &name)
    {
        const auto file = KeyBindings::settings(titanfall);
        std::error_code error;
        const auto changed = fs::last_write_time(file, error);
        if (!keyBindings || keyBindingsFor != std::pair{titanfall, changed})
        {
            constexpr std::string_view type = "rson";
            const auto guid = string_to_guid("scripts/keys_keyboard.rson");
            const Package *source = nullptr;
            const Asset *table = nullptr;
            const auto look = [&](const Package *package) {
                if (!package || table)
                    return;
                for (const auto &asset : package->assets)
                    if (asset.type == type && asset.guid == guid)
                    {
                        source = package;
                        table = &asset;
                        return;
                    }
            };
            for (const auto *package : packages)
                look(package);
            bool searching = false;
            for (const auto *package : packages)
                if (!table && package->format == "rpak")
                {
                    look(locate_asset(*package, guid, type, searching));
                    break;
                }
            std::vector<std::string> texts;
            if (table)
                try
                {
                    J keys;
                    keys.Parse(preview_structured(*source, *table).text.c_str());
                    if (const auto *rows = keys.HasParseError() ? nullptr : field(keys, "data"); rows && rows->IsArray())
                        for (const auto &row : rows->GetArray())
                            texts.emplace_back(row.IsString() ? row.GetString() : "");
                }
                catch (const std::exception &cause)
                {
                    missing.insert(std::string("Key names: ") + cause.what());
                }
            if (searching)
                return nullptr; // asked again when the index of installed packages is ready
            keyBindings = KeyBindings::load(titanfall, texts);
            keyBindingsFor = {titanfall, changed};
        }
        const auto row = keyBindings->rows.find(lower(name));
        return row == keyBindings->rows.end() ? nullptr : &row->second;
    }

    // A nested widget's layout, from the loaded packages or else the installed ones.
    std::pair<const Package *, const Asset *> find_widget(const std::vector<const Package *> &packages,
                                                          const std::string &name)
    {
        const auto guid = string_to_guid("ui/" + name + ".rpak");
        const auto in = [&](const Package &package) -> const Asset * {
            const auto found = std::find_if(package.assets.begin(), package.assets.end(), [&](const Asset &asset) {
                return asset.type == "ui" && asset.guid == guid;
            });
            return found == package.assets.end() ? nullptr : &*found;
        };
        for (const auto *package : packages)
            if (const auto *asset = in(*package))
                return {package, asset};
        bool searching = false;
        for (const auto *package : packages)
        {
            if (package->format != "rpak")
                continue;
            if (const auto *located = locate_asset(*package, guid, "ui", searching))
                return {located, in(*located)};
            break;
        }
        if (!searching)
            missing.insert("Widget " + name + " was not found in the game packages");
        return {};
    }

    auto pending_directories() const
    {
        std::vector<std::shared_future<std::shared_ptr<const SpriteDirectory>>> pending;
        for (const auto &key : unresolvedDirectories)
            pending.push_back(directories.at(key));
        return pending;
    }

    std::shared_ptr<GpuTexture> font_texture(const Package &preferred, std::uint64_t guid,
                                             const std::vector<const Package *> &packages, GlyphPlane &plane)
    {
        const auto upload = [&](const Package &package) -> std::shared_ptr<GpuTexture> {
            const auto *found = texture_asset(package, *contents.at(&package), guid);
            if (!found)
                return {};
            try
            {
                return std::make_shared<GpuTexture>(load_atlas(package, *found, device, &plane));
            }
            catch (const std::exception &cause)
            {
                missing.insert("Font atlas in " + path_text(package.path.filename()) + ": " + cause.what());
                return {};
            }
        };
        if (auto local = upload(preferred))
            return local;
        for (const auto *package : packages)
            if (package != &preferred)
                if (auto found = upload(*package))
                    return found;
        bool searching = false;
        if (const auto *package = locate_asset(preferred, guid, "txtr", searching))
            return upload(*package);
        if (!searching)
            missing.insert("Font atlas 0x" + hex64(guid) + " was not found in the game packages");
        return {};
    }

    std::optional<Sprite> shared_scene(unsigned pid, unsigned slot = resource::rui_scene::scene_channel)
    {
        if (!device || !pid)
            return {};
        const auto channel = resource::rui_scene::name(pid, slot);
        struct EventHandle
        {
            HANDLE value;
            ~EventHandle()
            {
                if (value)
                    CloseHandle(value);
            }
        };
        EventHandle request{OpenEventW(EVENT_MODIFY_STATE, FALSE, (channel + L".Request").c_str())};
        EventHandle ready{OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, (channel + L".Ready").c_str())};
        if (!request.value || !ready.value || !ResetEvent(ready.value) || !SetEvent(request.value) ||
            WaitForSingleObject(ready.value, 750) != WAIT_OBJECT_0)
            return {};
        using Microsoft::WRL::ComPtr;
        if (!sceneReader)
        {
            ComPtr<IDXGIDevice> graphics;
            ComPtr<IDXGIAdapter> adapter;
            ComPtr<ID3D11Device> created;
            ComPtr<ID3D11DeviceContext> createdContext;
            ComPtr<ID3D11Device1> shared;
            if (FAILED(device->QueryInterface(IID_PPV_ARGS(&graphics))) || FAILED(graphics->GetAdapter(&adapter)) ||
                FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &created,
                                         nullptr, &createdContext)) ||
                FAILED(created.As(&shared)))
                return {};
            sceneReader = std::move(shared);
            sceneContext = std::move(createdContext);
        }
        ID3D11Device1 *sharedReader = sceneReader.Get();
        ID3D11Device1 *reader = sceneReader.Get();
        ID3D11DeviceContext *context = sceneContext.Get();
        struct DropIfRemoved
        {
            SpriteCatalog &owner;
            ~DropIfRemoved()
            {
                if (FAILED(owner.sceneReader->GetDeviceRemovedReason()))
                {
                    owner.sceneReader.Reset();
                    owner.sceneContext.Reset();
                }
            }
        } drop{*this};

        ComPtr<ID3D11Texture2D> scene;
        if (FAILED(sharedReader->OpenSharedResourceByName(channel.c_str(), DXGI_SHARED_RESOURCE_READ,
                                                          IID_PPV_ARGS(&scene))))
            return {};
        D3D11_TEXTURE2D_DESC layout{};
        scene->GetDesc(&layout);
        if (!resource::rui_scene::supported(layout.Format) || layout.SampleDesc.Count != 1 || layout.ArraySize != 1 ||
            layout.MipLevels != 1 || !layout.Width || !layout.Height)
            return {};
        const auto width = layout.Width, height = layout.Height;
        layout.Usage = D3D11_USAGE_STAGING;
        layout.BindFlags = layout.MiscFlags = 0;
        layout.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        ComPtr<IDXGIKeyedMutex> mutex;
        if (FAILED(reader->CreateTexture2D(&layout, nullptr, &staging)) || FAILED(scene.As(&mutex)) ||
            mutex->AcquireSync(0, 50) != S_OK)
            return {};
        context->CopyResource(staging.Get(), scene.Get());
        context->Flush();
        if (FAILED(mutex->ReleaseSync(0)))
            return {};
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return {};
        layout.Usage = D3D11_USAGE_IMMUTABLE;
        layout.CPUAccessFlags = 0;
        layout.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA copy{mapped.pData, mapped.RowPitch, 0};
        ComPtr<ID3D11Texture2D> local;
        const auto status = device->CreateTexture2D(&layout, &copy, &local);
        context->Unmap(staging.Get(), 0);
        if (FAILED(status))
            return {};
        GpuTexture texture;
        if (FAILED(device->CreateShaderResourceView(local.Get(), nullptr, &texture.view)))
            return {};
        texture.width = width;
        texture.height = height;
        texture.slices = 1;
        texture.format = layout.Format;
        return Sprite{std::make_shared<GpuTexture>(std::move(texture)), {}};
    }

    std::optional<resource::rui_scene::WorldState> shared_world_state(unsigned pid)
    {
        const auto channel = resource::rui_scene::name(pid, resource::rui_scene::world_channel) + L".State";
        const auto handle = OpenFileMappingW(FILE_MAP_READ, FALSE, channel.c_str());
        if (!handle)
            return {};
        const auto memory = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, sizeof(resource::rui_scene::WorldState));
        std::optional<resource::rui_scene::WorldState> state;
        if (memory)
        {
            resource::rui_scene::WorldState copy;
            std::memcpy(&copy, memory, sizeof(copy));
            if (copy.version == 1)
                state = copy;
            UnmapViewOfFile(memory);
        }
        CloseHandle(handle);
        return state;
    }

    std::optional<Sprite> scene_file(const fs::path &path)
    {
        if (!device || path.empty())
            return {};
        if (movie_file(path))
        {
            // Previews recompose every frame; a movie keeps playing across them.
            auto &movie = movies[path];
            if (!movie)
                movie = std::make_shared<Movie>(device, path);
            return Sprite{std::shared_ptr<GpuTexture>(movie, &movie->planes[0]), {}, {}, movie};
        }
        auto source = load_atlas_images({path});
        if (source.size() != 1)
            throw Error("The background is not a flat picture. Choose another one.");
        const auto &image = source.front();
        auto texture = upload_dds(device, atlas_dds(image.width, image.height, image.rgba, linear_rui_texels));
        return Sprite{std::make_shared<GpuTexture>(std::move(texture)), {}};
    }

    SpriteCatalog(PackageSnapshot packages, ID3D11Device *gpu) : snapshot(std::move(packages)), device(gpu) {}

    std::vector<const Package *> scope(const V &manifest, const fs::path &project,
                                       const std::vector<const Package *> &inherited, const PreviewInputs &inputs,
                                       std::string &error)
    {
        std::vector<const Package *> result;
        const auto append = [&](const Package *p) {
            if (p && std::find(result.begin(), result.end(), p) == result.end())
                result.push_back(p);
        };
        if (snapshot && paths.empty())
        {
            for (const auto &package : *snapshot)
                if (package.format == "rpak" || lower(path_text(package.path.extension())) == ".vpk")
                    paths.try_emplace(path_utf8(lower(path_text(fs::weakly_canonical(package.path), false))), &package);
        }
        const auto open = [&](const fs::path &input, bool required) {
            if (input.empty())
                return;
            try
            {
                const auto *package = add(input);
                if (!package && required)
                    throw Error("Choose a game package (.rpak) or a _dir.vpk file");
                append(package);
            }
            catch (const std::exception &cause)
            {
                if (error.empty() && required)
                    error = path_text(input.filename()) + ": " + cause.what();
            }
        };
        const auto source = str(manifest, "source");
        if (!source.empty())
        {
            const auto package = relative_resource(project, source);
            std::error_code status;
            if (!fs::is_regular_file(package, status))
                missing.insert("Package " + path_text(package.filename()) + ": the layout's source file was not found");
            open(package, false);
        }
        for (const auto &path : inputs.packages)
            open(path, true);
        if (const auto *packages = field(manifest, "preview_resource_packages"); packages && packages->IsArray())
        {
            for (const auto &path : packages->GetArray())
            {
                if (path.IsString())
                    open(relative_resource(project, path.GetString()), true);
            }
        }
        for (const auto *package : inherited)
            append(package);
        if (snapshot)
            for (const auto &package : *snapshot)
                if (package.format == "rpak" || lower(path_text(package.path.extension())) == ".vpk")
                    append(&package);
        // A widget can be part of a separately loaded layout family. Consider
        // companion archives named for the layout or one of its parent stems.
        // The sprite lookup still requires the callback's exact resource hash.
        auto name = str(manifest, "name");
        const auto leaf = path_utf8(name);
        if (!source.empty() && !name.empty() && leaf == leaf.filename())
        {
            const auto directory = relative_resource(project, source).parent_path();
            for (;;)
            {
                const auto candidate = directory / path_utf8(name + ".rpak");
                std::error_code status;
                if (fs::is_regular_file(candidate, status))
                    open(candidate, false);
                const auto separator = name.rfind('_');
                if (separator == std::string::npos || !separator)
                    break;
                name.resize(separator);
            }
        }
        for (const auto *package : result)
            index(*package);
        return result;
    }

    // A texture chosen to stand in for a runtime target: a RUI image, a texture asset or a VTF. Layout images use
    // image() instead, because the engine never draws the last two as RUI images.
    std::optional<Sprite> find(const std::vector<const Package *> &packages, const std::string &name,
                               bool direct = false, bool discover = true)
    {
        if (!device || name.empty())
            return {};
        const auto parsedGuid = image_guid(name);
        if (!parsedGuid)
            return {};
        const auto guid = *parsedGuid;
        bool searching = false;
        if (auto sprite = atlas_image(packages, guid, discover, searching))
            return sprite;
        if (searching)
            return {};
        if (direct)
        {
            for (const auto *package : packages)
            {
                if (auto atlas = texture(*package, guid))
                    return Sprite{std::move(atlas), {}};
            }
            if (!name.starts_with("0x") && !name.starts_with("texture/") && !name.ends_with(".rpak"))
            {
                const auto textureGuid = string_to_guid("texture/" + name + ".rpak");
                for (const auto *package : packages)
                {
                    if (auto atlas = texture(*package, textureGuid))
                        return Sprite{std::move(atlas), {}};
                }
            }
        }
        if (direct && !name.starts_with("0x"))
        {
            // Retail RUI image keys can also be material-relative VTF paths.
            auto path = lower(name);
            std::replace(path.begin(), path.end(), '\\', '/');
            if (!path.starts_with("materials/"))
                path.insert(0, "materials/");
            if (!path.ends_with(".vtf"))
                path += ".vtf";
            const auto matchVpk = [&](const Package *package) -> std::optional<Sprite> {
                if (lower(path_text(package->path.extension())) != ".vpk")
                    return {};
                for (const auto &asset : package->assets)
                {
                    if (!asset.native_export || lower(path_text(path_utf8(asset.name))) != path)
                        continue;
                    auto [cached, fresh] = atlases.try_emplace({package, &asset});
                    if (fresh)
                    {
                        try
                        {
                            auto files = export_vpk(*package, asset, false).files;
                            if (!files.empty())
                            {
                                auto dds = vtf_preview_dds(files.front().bytes, 0, 0, 0, 0, true, false);
                                mark_display_encoded(dds);
                                cached->second = std::make_shared<GpuTexture>(upload_dds(device, dds));
                            }
                        }
                        catch (const std::exception &cause)
                        {
                            missing.insert("Texture " + name + ": " + cause.what());
                        }
                    }
                    if (cached->second)
                        return Sprite{cached->second, {}};
                }
                return {};
            };
            for (const auto *package : packages)
                if (auto match = matchVpk(package))
                    return match;
            const auto known = discoveredArchives.find(path);
            if (known != discoveredArchives.end())
                return known->second ? matchVpk(known->second) : std::nullopt;
            if (discover)
            {
                const auto slash = path.rfind('/');
                const auto folder = path.substr(0, slash);
                const auto leaf = path.substr(slash + 1, path.size() - slash - 5);
                if (!availableVpks)
                {
                    availableVpks.emplace();
                    std::set<fs::path> scanned;
                    for (const auto *package : packages)
                    {
                        auto root = package->path.parent_path();
                        while (!root.empty())
                        {
                            const auto directory = root / "vpk";
                            if (scanned.insert(directory).second)
                            {
                                std::error_code error;
                                for (fs::directory_iterator
                                         item(directory, fs::directory_options::skip_permission_denied, error),
                                     end;
                                     !error && item != end; item.increment(error))
                                {
                                    std::error_code typeError;
                                    if (item->is_regular_file(typeError) &&
                                        lower(path_text(item->path().filename())).ends_with("_dir.vpk"))
                                        availableVpks->push_back(item->path());
                                }
                            }
                            if (root == root.parent_path())
                                break;
                            root = root.parent_path();
                        }
                    }
                    const auto &installed = installed_rui_vpk_directories();
                    availableVpks->insert(availableVpks->end(), installed.begin(), installed.end());
                }
                for (const auto &archive : *availableVpks)
                    try
                    {
                        // Directory strings let us skip unrelated archives before parsing the catalog. Only
                        // the header and directory tree are read (tree size from the header; the version
                        // header is at most 28 bytes), never preload or payload data behind them.
                        const auto size = fs::file_size(archive);
                        const auto head = read_range(archive, 0, std::min<std::uint64_t>(12, size));
                        if (head.size() < 12 || View{head}.u32(0) != 0x55aa1234)
                            continue;
                        const auto treeEnd = std::min<std::uint64_t>(size, 28ull + View{head}.u32(8));
                        const auto tree = read_range(archive, 0, treeEnd);
                        const auto directory = lower(std::string(tree.begin(), tree.end()));
                        if (directory.find(leaf + char(0)) == std::string::npos ||
                            directory.find(folder + char(0)) == std::string::npos)
                            continue;
                        if (const auto *pak = add(archive))
                            if (auto match = matchVpk(pak))
                            {
                                discoveredArchives.emplace(path, pak);
                                return match;
                            }
                    }
                    catch (const std::exception &)
                    {
                    }
                discoveredArchives.emplace(path, nullptr);
            }
        }
        return {};
    }

    std::optional<Sprite> item_artwork(const std::vector<const Package *> &packages, const std::string &layout)
    {
        if (layout.empty())
            return {};
        for (const auto &folder : package_folders(packages))
        {
            const auto *catalog = directory_index(folder, Discovery::artwork);
            if (!catalog)
                return {};
            if (const auto artwork = catalog->itemArtwork.find(layout); artwork != catalog->itemArtwork.end())
                return image(packages, artwork->second);
        }
        return {};
    }
};

} // namespace native_rui_preview
