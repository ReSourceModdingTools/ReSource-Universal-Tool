// Original S3 static-prop collection/serialization.
#include "formats/map_static_props.hpp"
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rsr::map::bsp
{
namespace
{
constexpr std::size_t limit = static_prop_count_limit;
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw std::runtime_error(std::string(why));
}
// Literal messages: no std::string temporary is built on the passing path.
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
// Composed messages: built only when the check fails.
template <class Message> void need_lazy(bool pass, Message &&message)
{
    if (!pass)
        throw std::runtime_error(message());
}
std::string lower(std::string value)
{
    for (char &c : value)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return value;
}
bool model_path(std::string_view path)
{
    if (path.size() > 127 || !path.starts_with("mdl/") || !path.ends_with(".rmdl"))
        return false;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= path.size(); ++i)
    {
        if (i < path.size())
        {
            const auto c = static_cast<unsigned char>(path[i]);
            if (c < 33 || c > 126 || c == '\\' || c == ':' || c == '"')
                return false;
            if (c != '/')
                continue;
        }
        const auto part = path.substr(begin, i - begin); // view: no per-component allocation
        if (part.empty() || part == "." || part == "..")
            return false;
        begin = i + 1;
    }
    return true;
}
std::vector<double> numbers(std::string_view text, std::size_t count)
{
    std::vector<double> result;
    result.reserve(count);
    std::size_t at = 0;
    while (at < text.size())
    {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
            ++at;
        if (at == text.size())
            break;
        auto begin = at;
        while (at < text.size() && text[at] != ' ' && text[at] != '\t')
            ++at;
        auto token = text.substr(begin, at - begin);
        if (token.starts_with('+'))
            token.remove_prefix(1);
        double number{};
        auto parsed = std::from_chars(token.data(), token.data() + token.size(), number);
        need(!token.empty() && parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() &&
                 std::isfinite(number),
             "Malformed/nonfinite numeric value");
        need(result.size() < count, "Excess numeric components");
        result.push_back(number);
    }
    need(result.size() == count, "Wrong numeric component count");
    return result;
}
void coordinate(Vec3 point)
{
    for (double n : {point.x, point.y, point.z})
        need(std::isfinite(n) && std::isfinite(static_cast<float>(n)), "Static-prop position must fit finite float32");
}
// Numeric field checks; the model path is checked by the caller (once per unique path when a dictionary exists).
void instance_fields(const StaticPropInstance &prop)
{
    coordinate(prop.origin);
    coordinate(prop.lighting_origin);
    for (double n : {prop.angles.x, prop.angles.y, prop.angles.z})
        need(std::isfinite(n) && std::isfinite(static_cast<float>(n)), "Static-prop angles must fit finite float32");
    need(std::isfinite(prop.scale) && prop.scale > 0 && std::isfinite(static_cast<float>(prop.scale)),
         "Static-prop scale must be positive finite float32");
    // Any fade <= 0 selects the engine's automatic distance and +infinity asks for no fade; only a NaN is no distance.
    need(!std::isnan(prop.fade), "Static-prop fade distance is not a number");
}
} // namespace
bool static_prop_fade_draws(float fade)
{
    return fade <= 0 || std::isfinite(fade * fade);
}
float static_prop_row_fade(float fade)
{
    if (static_prop_fade_draws(fade))
        return fade;
    static const double never = [] {
        const auto *root = rb_profile_json("formats/rbsp47.json");
        const auto *rule = root ? rb_profile::member(root, "static_prop_fade") : nullptr;
        return rule ? rb_profile::real(*rule, "noFadeDistance", 0) : 0.0;
    }();
    need(never > 0, "formats/rbsp47.json has no static_prop_fade noFadeDistance for a prop that never fades");
    return float(never);
}
namespace
{
// Exact unsigned integer field (no float rounding), surrounded by optional blanks.
std::uint64_t whole_number(std::string_view text, std::uint64_t maximum, const char *why)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    std::uint64_t value{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    need(!text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && value <= maximum, why);
    return value;
}
// Row draw range of an instance: 0 opaque, 1 alpha sorted, 2 translucent only. A prop that states none is opaque.
std::uint32_t render_group(const StaticPropInstance &prop)
{
    return prop.render_group.value_or(std::uint8_t{});
}
void instance(const StaticPropInstance &prop)
{
    need(model_path(prop.model), "Static-prop model must be a canonical mdl/... .rmdl path of at most 127 bytes");
    instance_fields(prop);
}
void u16(std::vector<std::uint8_t> &bytes, std::uint16_t value)
{
    bytes.push_back(std::uint8_t(value));
    bytes.push_back(std::uint8_t(value >> 8));
}
void u32(std::vector<std::uint8_t> &bytes, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        bytes.push_back(std::uint8_t(value >> (n * 8)));
}
void f32(std::vector<std::uint8_t> &bytes, double value)
{
    const float encoded = static_cast<float>(value);
    need(std::isfinite(encoded), "Static-prop field cannot be represented as finite float32");
    u32(bytes, std::bit_cast<std::uint32_t>(encoded));
}
void point(std::vector<std::uint8_t> &bytes, Vec3 value)
{
    f32(bytes, value.x);
    f32(bytes, value.y);
    f32(bytes, value.z);
}
}
bool collect_static_props(const Document &document, StaticPropDictionary &output, std::string &error,
                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    error.clear();
    try
    {
        need(document.entities.size() <= 10000000, "Static-prop collection exceeds document entity limit");
        StaticPropDictionary next;
        std::set<ObjectId> identities;
        std::set<std::string> model_seen;
        const std::set<std::string> known = {"classname",
                                             "model",
                                             "origin",
                                             "angles",
                                             "modelscale",
                                             "skin",
                                             "solid",
                                             "staticpropflags",
                                             "lightingorigin",
                                             "lightingorigin_position",
                                             "rendercolor",
                                             "renderamt",
                                             "spawnflags",
                                             "fademindist",
                                             "fademaxdist",
                                             "script_name", // kept in maps/<map>_props.rson (map_static_prop_rui.hpp)
                                             "_resource_import_partition",
                                             "_resource_import_ordinal",
                                             "_resource_import_sha256",
                                             "_resource_source_model",
                                             "_resource_source_sprp13_row",
                                             "_resource_source_sprp13_model_index",
                                             "_resource_source_sprp13_file_offset",
                                             std::string(static_prop_key_contents_remove),
                                             std::string(static_prop_key_parent_model),
                                             std::string(static_prop_key_parent_entity),
                                             std::string(static_prop_key_parent_transform),
                                             "parentname",
                                             std::string(static_prop_key_render_group)};
        // Authoring identities of every entity, built on the first parented prop only.
        std::optional<std::unordered_set<ObjectId>> entity_ids;
        // Entities whose props move with them, by identity and by name.
        std::unordered_set<ObjectId> carriers;
        std::unordered_set<std::string> carrier_names;
        for (const auto &entity : document.entities)
            if (is_brush_model_entity(entity))
                carriers.insert(entity.id), carrier_names.insert(entity.property("targetname"));
        std::size_t unmoved = 0, named = 0;
        for (const auto &entity : document.entities)
        {
            if (!entity_io::partition_profile().static_props(lower(entity.property("classname"))))
                continue;
            try
            {
                need(entity.id && identities.insert(entity.id).second, "Missing or duplicate authoring identity");
                need(entity.brushes.empty(), "Brush geometry is not supported on prop_static");
                need(entity.properties.size() <= 10000000, "Excessive static-prop property count");
                need(next.instances.size() < limit, "The engine loads at most 500000 static props in 1 map");
                std::map<std::string, std::string> fields;
                for (const auto &[key, value] : entity.properties)
                {
                    auto canonical = lower(key);
                    // A compiled static prop has no name to carry. Names are mostly labels, so 1 warning covers them all.
                    if (canonical == "targetname")
                    {
                        named += !value.empty();
                        continue;
                    }
                    if (canonical == "_editor_scatter_group")
                    {
                        need(value.size() <= 128 && value.find_first_of("\r\n\t") == std::string::npos,
                             "Malformed editor scatter group metadata");
                        continue;
                    }
                    // A key the compiled prop cannot carry never stops a build. RUT's own bookkeeping is
                    // editor state; anything else is left out and reported.
                    if (!known.contains(canonical))
                    {
                        if (warnings && !canonical.starts_with("_resource_"))
                            warnings->emplace_back(entity.id, "prop_static entity " + std::to_string(entity.id) +
                                                                  ": property '" + key +
                                                                  "' is not used by a static prop and was left out.");
                        continue;
                    }
                    need_lazy(fields.emplace(canonical, value).second,
                              [&] { return "Duplicate property '" + key + "'"; });
                    need(value.size() <= 4096, "Excessive property value length");
                }
                auto text = [&](const std::string &key) {
                    auto found = fields.find(key);
                    return found == fields.end() ? std::string{} : found->second;
                };
                need(fields.contains("solid"), "Static-prop solid byte must be supplied");
                const auto solid = numbers(text("solid"), 1)[0];
                need(solid >= 0 && solid <= 255 && std::floor(solid) == solid,
                     "Static-prop solid must fit its native byte field");
                if (warnings && fields.contains("spawnflags") && text("spawnflags") != "0")
                    warnings->emplace_back(entity.id, "prop_static entity " + std::to_string(entity.id) +
                                                          ": spawnflags are not used by a static prop and were left out.");
                StaticPropInstance prop;
                prop.entity = entity.id;
                prop.model = text("model");
                prop.solid = std::uint8_t(solid);
                // The row holds 1 fade distance: any value <= 0 selects the engine's automatic distance (-1 and 0
                // both ship). +infinity means "never fades"; the encoder writes the engine's own distance for that.
                auto admit_fade = [&](double value, const char *origin) {
                    need_lazy(!std::isnan(value) && (std::isinf(value) || std::abs(value) <= 3.4028234663852886e38),
                              [&] { return std::string("Invalid static-prop fade distance from ") + origin; });
                    prop.fade = float(value);
                };
                if (fields.contains("fademaxdist"))
                {
                    auto token = lower(text("fademaxdist"));
                    token.erase(std::remove_if(token.begin(), token.end(), [](char c) { return c == ' ' || c == '\t'; }),
                                token.end());
                    if (token == "inf" || token == "+inf" || token == "infinity" || token == "+infinity")
                        admit_fade(std::numeric_limits<double>::infinity(), "fademaxdist");
                    else
                        admit_fade(numbers(text("fademaxdist"), 1)[0], "fademaxdist");
                }
                // The row has no near distance (the engine derives it), so fademindist only has to be a number.
                if (fields.contains("fademindist"))
                    numbers(text("fademindist"), 1);
                if (fields.contains("staticpropflags"))
                {
                    const auto flags = numbers(text("staticpropflags"), 1)[0];
                    need(flags >= 0 && flags <= 255 && std::floor(flags) == flags,
                         "Static-prop flags must be an exact byte0..255");
                    prop.flags = std::uint8_t(flags);
                }
                if (fields.contains("_resource_import_ordinal"))
                {
                    // "sprp" + the source game lump version: 13 for TF|2 rows, 47 to 51 for native rows.
                    const auto partition = text("_resource_import_partition");
                    need(partition.size() > 4 && partition.starts_with("sprp") &&
                             std::all_of(partition.begin() + 4, partition.end(),
                                         [](char c) { return c >= '0' && c <= '9'; }),
                         "Static-prop source ordinal must identify its sprp partition");
                    const auto ordinal = numbers(text("_resource_import_ordinal"), 1)[0];
                    need(ordinal >= 0 && ordinal < 16777216 && std::floor(ordinal) == ordinal,
                         "Source static-prop ordinal exceeds native24-bit range");
                    prop.source_ordinal = std::uint32_t(ordinal);
                }
                // Recovery already retains the entire sprp13 row as little-endian hex.
                if (prop.source_ordinal && fields.contains("_resource_source_sprp13_row"))
                {
                    const auto row = text("_resource_source_sprp13_row");
                    need(row.size() == 128, "Invalid sprp13 row size");
                    auto octet = [&](unsigned at) {
                        unsigned value{};
                        const auto first = row.data() + 2 * at;
                        const auto result = std::from_chars(first, first + 2, value, 16);
                        need(result.ec == std::errc{} && result.ptr == first + 2, "Invalid sprp13 row bytes");
                        return value;
                    };
                    prop.cubemap = std::uint16_t(octet(34) | (octet(35) << 8));
                    // 0 is the source row's "no authored distance"; prop.fade keeps the engine default.
                    if (const double row_fade = double(std::bit_cast<float>(std::uint32_t(
                            octet(36) | (octet(37) << 8) | (octet(38) << 16) | (std::uint32_t(octet(39)) << 24))));
                        row_fade != 0)
                        admit_fade(row_fade, "sprp13 row");
                }
                prop.source_model = text("_resource_source_model");
                prop.source_map_sha256 = text("_resource_import_sha256");
                if (!prop.source_map_sha256.empty())
                    need(prop.source_map_sha256.size() == 64 &&
                             std::all_of(prop.source_map_sha256.begin(), prop.source_map_sha256.end(),
                                         [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }),
                         "Malformed static-prop source map SHA256");
                auto vector = [&](const char *key, Vec3 fallback) {
                    if (!fields.contains(key))
                        return fallback;
                    auto values = numbers(text(key), 3);
                    return Vec3{values[0], values[1], values[2]};
                };
                prop.origin = vector("origin", {});
                prop.angles = vector("angles", {});
                prop.lighting_origin = vector("lightingorigin", vector("lightingorigin_position", prop.origin));
                if (fields.contains("modelscale"))
                    prop.scale = numbers(text("modelscale"), 1)[0];
                if (fields.contains("skin"))
                {
                    auto value = numbers(text("skin"), 1)[0];
                    need(value >= 0 && value <= 65535 && std::floor(value) == value,
                         "Skin must fit its native uint16 field");
                    // The loader keeps 1 byte of the row's skin, so the game shows skin & 255. The row is written
                    // with that value: every later stage (and the loader's material scan) then sees the shown skin.
                    const auto authored = std::uint32_t(value);
                    prop.skin = std::uint16_t(authored % static_prop_instance_skin_limit);
                    if (warnings && prop.skin != authored)
                        warnings->emplace_back(entity.id, "prop_static entity " + std::to_string(entity.id) +
                                                              ": skin " + std::to_string(authored) +
                                                              " cannot be shown on a static prop (the engine keeps 1 "
                                                              "byte of it). The prop is written with skin " +
                                                              std::to_string(prop.skin) +
                                                              ", which is what the game would show. Fix: use a skin "
                                                              "from 0 to 255.");
                }
                auto field = [&](std::string_view key) -> const std::string * {
                    const auto found = fields.find(std::string(key));
                    return found == fields.end() ? nullptr : &found->second;
                };
                if (const auto *mask = field(static_prop_key_contents_remove))
                    prop.contents_remove = std::uint32_t(
                        whole_number(*mask, 0xffffffffu, "Static-prop contents removal must be a 32-bit mask"));
                if (const auto *group = field(static_prop_key_render_group))
                    prop.render_group =
                        std::uint8_t(whole_number(*group, 2, "Static-prop render group must be 0, 1 or 2"));
                // The source "*N" index is provenance only: the model index of a rebuilt map is assigned by
                // the stage that writes brush models, which then sets parent_model from parent_entity.
                if (const auto *source = field(static_prop_key_parent_model))
                    whole_number(*source, 0xffffffffu, "Static-prop parent brush model must be a 32-bit index");
                if (const auto *owner = field(static_prop_key_parent_entity))
                {
                    const auto parent = whole_number(*owner, (std::numeric_limits<std::uint64_t>::max)(),
                                                     "Static-prop parent entity must be an authoring identity");
                    if (!entity_ids)
                    {
                        entity_ids.emplace();
                        entity_ids->reserve(document.entities.size());
                        for (const auto &other : document.entities)
                            entity_ids->insert(other.id);
                    }
                    const auto *transform = field(static_prop_key_parent_transform);
                    if (parent && transform && entity_ids->contains(parent))
                    {
                        const auto values = numbers(*transform, prop.parent_transform.size());
                        for (std::size_t n = 0; n < values.size(); ++n)
                        {
                            need(std::abs(values[n]) <= 3.4028234663852886e38,
                                 "Static-prop parent transform must fit finite float32");
                            prop.parent_transform[n] = float(values[n]);
                        }
                        prop.parent_entity = parent;
                        unmoved += !carriers.contains(parent);
                    }
                    else if (warnings)
                        warnings->emplace_back(entity.id, "prop_static entity " + std::to_string(entity.id) +
                                                              ": its parent brush entity " + std::to_string(parent) +
                                                              (transform ? " is not in the map"
                                                                         : " has no stored parent transform") +
                                                              ", so the prop is not parented.");
                }
                if (const auto *name = field("parentname");
                    name && !name->empty() && !carrier_names.contains(*name) && warnings)
                    warnings->emplace_back(entity.id, "prop_static entity " + std::to_string(entity.id) + ": its parent \"" +
                                                          *name +
                                                          "\" is not a brush entity with brushes, so the prop does not "
                                                          "move with it. Fix: use a prop_dynamic, or name a brush "
                                                          "entity.");
                if (fields.contains("renderamt"))
                {
                    auto alpha = numbers(text("renderamt"), 1)[0];
                    need(alpha >= 0 && alpha <= 255 && std::floor(alpha) == alpha, "Static-prop alpha must fit a byte");
                    prop.tint[3] = std::uint8_t(alpha);
                }
                if (fields.contains("rendercolor"))
                {
                    auto values = numbers(text("rendercolor"), 3);
                    for (unsigned n = 0; n < 3; ++n)
                    {
                        need(values[n] >= 0 && values[n] <= 255 && std::floor(values[n]) == values[n],
                             "Render color components must be integer0..255");
                        prop.tint[n] = std::uint8_t(values[n]);
                    }
                }
                instance(prop);
                if (model_seen.insert(prop.model).second)
                {
                    need(next.models.size() < 65536, "Static-prop profile admits at most 65536 model paths");
                    next.models.push_back(prop.model);
                }
                next.instances.push_back(std::move(prop));
            }
            catch (const std::exception &exception)
            {
                throw std::runtime_error("prop_static entity " + std::to_string(entity.id) + ": " + exception.what());
            }
        }
        order_static_prop_rows(next);
        if (named && warnings)
            warnings->emplace_back(ObjectId{}, std::to_string(named) +
                                                   " static props have a name (targetname), which a compiled static prop "
                                                   "cannot keep. Fix: use a prop_dynamic where another entity or a script "
                                                   "looks for the name.");
        if (unmoved && warnings)
            warnings->emplace_back(ObjectId{}, std::to_string(unmoved) +
                                                   " static props belong to an entity without brushes in this map, so "
                                                   "they stay at their world position and do not move with it.");
        // parent_model stays empty until append_brush_models writes the model of the owning brush entity.
        output = std::move(next);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
void order_static_prop_rows(StaticPropDictionary &dictionary)
{
    if (dictionary.first_transparent || dictionary.first_alpha_sorted)
        return;
    auto &rows = dictionary.instances;
    // Draw range, first row of the model, first row of the model and skin, own row.
    using Key = std::array<std::size_t, 4>;
    std::vector<Key> keys(rows.size());
    std::unordered_map<std::string_view, std::size_t> models;
    std::map<std::pair<std::size_t, std::uint16_t>, std::size_t> skins;
    for (std::size_t n = 0; n < rows.size(); ++n)
    {
        const auto model = models.emplace(rows[n].model, n).first->second;
        keys[n] = {render_group(rows[n]), model, skins.emplace(std::pair{model, rows[n].skin}, n).first->second, n};
    }
    if (std::is_sorted(keys.begin(), keys.end()))
        return;
    std::sort(keys.begin(), keys.end());
    std::vector<StaticPropInstance> ordered;
    ordered.reserve(rows.size());
    for (const auto &key : keys)
        ordered.push_back(std::move(rows[key[3]]));
    rows = std::move(ordered);
}
bool encode_static_prop_dictionary(const StaticPropDictionary &dictionary, std::vector<std::uint8_t> &output,
                                   std::string &error, StaticPropFormatPolicy policy)
{
    error.clear();
    try
    {
        need(dictionary.models.size() <= 65536 && dictionary.instances.size() <= limit,
             "Static-prop dictionary exceeds 65536 model paths or the 500000 props the engine loads");
        need(policy == StaticPropFormatPolicy::opaque_authored ||
                 policy == StaticPropFormatPolicy::source_render_subdivisions,
             "Unknown static-prop format policy");
        // Draw ranges: the opaque pass draws rows [0, firstTransparent) and the translucent list takes rows
        // [firstAlphaSorted, count). Stated range starts win; otherwise they follow the instances' render groups.
        const auto count = std::uint32_t(dictionary.instances.size());
        std::uint32_t alpha_start = count, transparent_start = count;
        std::size_t parent_count = 0;
        for (std::uint32_t n = 0; n < count; ++n)
        {
            const auto group = render_group(dictionary.instances[n]);
            need(group <= 2, "Static-prop render group must be 0, 1 or 2");
            if (group >= 1 && alpha_start == count)
                alpha_start = n;
            if (group >= 2 && transparent_start == count)
                transparent_start = n;
            parent_count += dictionary.instances[n].parent_model.has_value();
        }
        const auto first_transparent = dictionary.first_transparent.value_or(transparent_start),
                   first_alpha_sorted = dictionary.first_alpha_sorted.value_or(alpha_start);
        // A row between a larger firstAlphaSorted and firstTransparent would be in neither pass.
        need(first_alpha_sorted <= first_transparent && first_transparent <= count,
             "Static-prop draw ranges must satisfy firstAlphaSorted <= firstTransparent <= prop count");
        for (std::uint32_t n = 0; n < count; ++n)
            if (const auto &stated = dictionary.instances[n].render_group)
                need(*stated == std::uint32_t(n >= first_alpha_sorted) + std::uint32_t(n >= first_transparent),
                     "Static-prop rows are not grouped by their render group");

        // Each dictionary path is validated once; instances resolve their index with one hash lookup that is
        // reused for serialization. Error precedence matches the per-instance path check it replaces.
        std::unordered_map<std::string_view, std::uint16_t> names;
        names.reserve(dictionary.models.size());
        for (const auto &model : dictionary.models)
        {
            need(model_path(model), "Invalid static-prop model dictionary path");
            need(names.emplace(model, std::uint16_t(names.size())).second, "Duplicate static-prop dictionary path");
        }
        std::vector<std::uint16_t> model_index(dictionary.instances.size());
        std::vector<bool> used(names.size());
        std::size_t used_count = 0;
        for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
        {
            const auto &prop = dictionary.instances[n];
            const auto found = names.find(prop.model);
            if (found == names.end())
            {
                instance(prop);
                need(false, "Static-prop instance references a model absent from its dictionary");
            }
            instance_fields(prop);
            model_index[n] = found->second;
            if (!used[found->second])
            {
                used[found->second] = true;
                ++used_count;
            }
        }
        need(used_count == names.size(), "Static-prop dictionary contains unreferenced model paths");
        std::vector<std::uint8_t> next;
        // 65536 names, 500000 rows and as many parent rows stay far below the signed 32-bit lump length.
        const auto payload = 20 + dictionary.models.size() * 128 + (dictionary.instances.size() + parent_count) * 64;
        next.reserve(20 + payload);
        u32(next, 1);
        u32(next, 0x73707270);
        u32(next, 0x002f0000);
        u32(next, 20);
        u32(next, std::uint32_t(payload));
        u32(next, std::uint32_t(dictionary.models.size()));
        for (const auto &model : dictionary.models)
        {
            next.insert(next.end(), model.begin(), model.end());
            next.resize(next.size() + 128 - model.size(), 0);
        }
        u32(next, count);
        u32(next, first_transparent);
        u32(next, first_alpha_sorted);
        for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
        {
            const auto &prop = dictionary.instances[n];
            point(next, prop.origin);
            point(next, prop.angles);
            f32(next, prop.scale);
            u16(next, model_index[n]);
            next.push_back(prop.solid);
            next.push_back(prop.flags);
            u16(next, prop.skin);
            u16(next, prop.cubemap);
            u32(next, std::bit_cast<std::uint32_t>(static_prop_row_fade(prop.fade)));
            point(next, prop.lighting_origin);
            next.insert(next.end(), prop.tint.begin(), prop.tint.end());
            u32(next, 0); // +38: never read by the engine, 0 on every version 47 row
            u32(next, prop.contents_remove);
        }
        // Parent rows, ascending by prop index as the loader's merge walk requires: the prop's 3x4 transform in
        // its brush entity's space, the entity's brush model index, the prop index and 8 unread bytes.
        u32(next, std::uint32_t(parent_count));
        for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
        {
            const auto &prop = dictionary.instances[n];
            if (!prop.parent_model)
                continue;
            for (const float value : prop.parent_transform)
            {
                need(std::isfinite(value), "Static-prop parent transform must be finite");
                u32(next, std::bit_cast<std::uint32_t>(value));
            }
            u32(next, *prop.parent_model);
            u32(next, std::uint32_t(n));
            u32(next, 0);
            u32(next, 0);
        }
        output = std::move(next);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
}
