// Adapter of authored Alpha SerializeLoosePreview / WritePreviewSettings /
// RestorePreviewSettings. The bounded JSON reader is original infrastructure;
// no unchanged upstream application or third-party JSON source is included.
#include "formats/preview_settings.hpp"
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <iomanip>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace rsr
{
namespace
{
struct Json
{
    enum Kind
    {
        null,
        boolean,
        number,
        string,
        array,
        object
    } kind = null;
    std::string value;
    std::string_view raw; // view into the parsed text, valid while that text lives
    std::vector<Json> items;
    std::map<std::string, Json> fields;
};
struct Parser
{
    std::string_view text;
    std::size_t at = 0;
    // Recursion bound: the parser recurses per nesting level, so unbounded nesting would overflow the stack.
    static constexpr unsigned max_depth = 512;
    [[noreturn]] void fail()
    {
        throw Error("Invalid or excessive preview descriptor JSON at byte " + std::to_string(at));
    }
    void whitespace()
    {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\n' || text[at] == '\r'))
            ++at;
    }
    unsigned hex()
    {
        if (at + 4 > text.size())
            fail();
        unsigned result = 0;
        for (int n = 0; n < 4; ++n)
        {
            auto c = text[at++];
            if (c >= '0' && c <= '9')
                result = result * 16 + c - '0';
            else if (c >= 'a' && c <= 'f')
                result = result * 16 + c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                result = result * 16 + c - 'A' + 10;
            else
                fail();
        }
        return result;
    }
    void utf8(std::string &out, unsigned cp)
    {
        if (cp < 128)
            out += char(cp);
        else if (cp < 2048)
        {
            out += char(192 | (cp >> 6));
            out += char(128 | (cp & 63));
        }
        else if (cp < 65536)
        {
            out += char(224 | (cp >> 12));
            out += char(128 | ((cp >> 6) & 63));
            out += char(128 | (cp & 63));
        }
        else
        {
            out += char(240 | (cp >> 18));
            out += char(128 | ((cp >> 12) & 63));
            out += char(128 | ((cp >> 6) & 63));
            out += char(128 | (cp & 63));
        }
    }
    std::string quoted()
    {
        if (at == text.size() || text[at++] != '"')
            fail();
        std::string out;
        while (at < text.size())
        {
            auto c = static_cast<unsigned char>(text[at++]);
            if (c == '"')
                return out;
            if (c < 32)
                fail();
            if (c != '\\')
            {
                out += char(c);
                continue;
            }
            if (at == text.size())
                fail();
            switch (text[at++])
            {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                auto cp = hex();
                if (cp >= 0xd800 && cp <= 0xdbff)
                {
                    if (at + 2 > text.size() || text.substr(at, 2) != "\\u")
                        fail();
                    at += 2;
                    auto lo = hex();
                    if (lo < 0xdc00 || lo > 0xdfff)
                        fail();
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                }
                else if (cp >= 0xdc00 && cp <= 0xdfff)
                    fail();
                utf8(out, cp);
                break;
            }
            default:
                fail();
            }
        }
        fail();
    }
    Json value(unsigned depth = 0)
    {
        if (depth > max_depth)
            fail();
        whitespace();
        if (at == text.size())
            fail();
        const auto start = at;
        Json out;
        auto c = text[at];
        if (c == '"')
        {
            out.kind = Json::string;
            out.value = quoted();
        }
        else if (c == '{' || c == '[')
        {
            ++at;
            out.kind = c == '{' ? Json::object : Json::array;
            whitespace();
            const auto end = c == '{' ? '}' : ']';
            if (at < text.size() && text[at] == end)
                ++at;
            else
                for (;;)
                {
                    whitespace();
                    if (c == '{')
                    {
                        auto key = quoted();
                        whitespace();
                        if (at == text.size() || text[at++] != ':')
                            fail();
                        if (!out.fields.emplace(key, value(depth + 1)).second)
                            fail();
                    }
                    else
                        out.items.push_back(value(depth + 1));
                    whitespace();
                    if (at == text.size())
                        fail();
                    auto next = text[at++];
                    if (next == end)
                        break;
                    if (next != ',')
                        fail();
                }
        }
        else if (text.substr(at, 4) == "true" || text.substr(at, 5) == "false")
        {
            out.kind = Json::boolean;
            out.value = text[at] == 't' ? "true" : "false";
            at += out.value.size();
        }
        else if (text.substr(at, 4) == "null")
        {
            at += 4;
        }
        else
        {
            out.kind = Json::number;
            const auto begin = at;
            if (text[at] == '-')
                ++at;
            if (at == text.size())
                fail();
            if (text[at] == '0')
                ++at;
            else
            {
                if (text[at] < '1' || text[at] > '9')
                    fail();
                while (at < text.size() && text[at] >= '0' && text[at] <= '9')
                    ++at;
            }
            if (at < text.size() && text[at] == '.')
            {
                ++at;
                const auto digits = at;
                while (at < text.size() && text[at] >= '0' && text[at] <= '9')
                    ++at;
                if (digits == at)
                    fail();
            }
            if (at < text.size() && (text[at] == 'e' || text[at] == 'E'))
            {
                ++at;
                if (at < text.size() && (text[at] == '-' || text[at] == '+'))
                    ++at;
                const auto digits = at;
                while (at < text.size() && text[at] >= '0' && text[at] <= '9')
                    ++at;
                if (digits == at)
                    fail();
            }
            out.value = std::string(text.substr(begin, at - begin));
        }
        out.raw = text.substr(start, at - start);
        return out;
    }
    Json document()
    {
        if (text.starts_with("\xef\xbb\xbf"))
            at = 3;
        auto out = value();
        whitespace();
        if (at != text.size())
            fail();
        return out;
    }
};
const Json *field(const Json &json, const char *name)
{
    auto found = json.fields.find(name);
    return found == json.fields.end() ? nullptr : &found->second;
}
std::uint64_t integer(const Json &json)
{
    if (json.kind != Json::number)
        throw Error("Preview integer field has wrong JSON type");
    std::uint64_t result = 0;
    auto [end, error] = std::from_chars(json.value.data(), json.value.data() + json.value.size(), result);
    if (error != std::errc{} || end != json.value.data() + json.value.size())
        throw Error("Preview unsigned integer is out of range");
    return result;
}
float number(const Json &json, float low, float high)
{
    if (json.kind != Json::number)
        throw Error("Preview numeric field has wrong JSON type");
    char *end = nullptr;
    const double n = std::strtod(json.value.c_str(), &end);
    if (end != json.value.c_str() + json.value.size() || !std::isfinite(n))
        throw Error("Preview numeric field is nonfinite");
    return static_cast<float>(std::clamp(n, double(low), double(high)));
}
std::string text(const Json &json)
{
    if (json.kind != Json::string || json.value.find('\0') != std::string::npos)
        throw Error("Preview text field is invalid");
    return json.value;
}
PreviewSequenceSettings sequence(const Json &json)
{
    if (json.kind != Json::object)
        throw Error("Preview sequence choice must be an object");
    PreviewSequenceSettings out;
    if (auto f = field(json, "name"))
        out.name = text(*f);
    if (auto f = field(json, "guid"))
        out.guid = integer(*f);
    if (auto f = field(json, "index"))
    {
        if (f->kind != Json::number)
            throw Error("Sequence index must be integer");
        int value = 0;
        auto [end, error] = std::from_chars(f->value.data(), f->value.data() + f->value.size(), value);
        if (error != std::errc{} || end != f->value.data() + f->value.size() || value < -1)
            throw Error("Sequence index is invalid");
        out.index = value;
    }
    if (auto f = field(json, "variant"))
    {
        const auto v = integer(*f);
        if (v > static_cast<decltype(v)>((std::numeric_limits<int>::max)()))
            throw Error("Sequence variant exceeds bounds");
        out.variant = static_cast<int>(v);
    }
    return out;
}
std::string real(float value)
{
    if (!std::isfinite(value))
        throw Error("Cannot save nonfinite preview setting");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << value;
    return out.str();
}
std::string object(const std::map<std::string, std::string> &values)
{
    std::string out = "{";
    bool comma = false;
    for (const auto &[key, value] : values)
    {
        Parser{value}.document();
        if (comma)
            out += ',';
        comma = true;
        out += json_string(key) + ":" + value;
    }
    return out + '}';
}
std::string choice(const PreviewSequenceSettings &c)
{
    if (c.variant < 0 || c.index < -1)
        throw Error("Cannot save invalid sequence choice");
    return "{\"name\":" + json_string(c.name) + ",\"guid\":" + std::to_string(c.guid) +
           ",\"index\":" + std::to_string(c.index) + ",\"variant\":" + std::to_string(c.variant) + "}";
}
PreviewSettings read_settings(const Json &root)
{
    if (root.kind != Json::object)
        throw Error("preview_settings must be an object");
    PreviewSettings s;
    for (const auto &[key, value] : root.fields)
        s.additional_fields[key] = std::string(value.raw);
    auto flag = [&](const char *name, std::optional<bool> &target) {
        if (auto f = field(root, name))
        {
            if (f->kind != Json::boolean)
                throw Error(std::string("Preview flag must be boolean: ") + name);
            target = f->value == "true";
            s.additional_fields.erase(name);
        }
    };
    flag("free_roam", s.free_roam);
    flag("playing", s.playing);
    flag("looping", s.looping);
    flag("base_chosen", s.base_chosen);
    flag("pose_blending", s.pose_blending);
    flag("animation_audio", s.animation_audio);
    flag("show_hands", s.show_hands);
    auto scalar = [&](const char *name, std::optional<float> &target, float low, float high) {
        if (auto f = field(root, name))
        {
            target = number(*f, low, high);
            s.additional_fields.erase(name);
        }
    };
    scalar("free_roam_speed", s.free_roam_speed, .25f, 1000);
    scalar("frame", s.frame, 0, 1e9f);
    scalar("base_frame", s.base_frame, 0, 1e9f);
    scalar("additive_weight", s.additive_weight, 0, 1);
    scalar("playback_speed", s.playback_speed, .01f, 100);
    scalar("animation_audio_volume", s.animation_audio_volume, 0, 1);
    if (auto f = field(root, "animation_audio_folder"))
    {
        s.animation_audio_folder = text(*f);
        if (s.animation_audio_folder->size() > 32767)
            throw Error("Animation audio folder exceeds path limit"); /* Windows extended-length path maximum */
        s.additional_fields.erase("animation_audio_folder");
    }
    auto positions = [&](const char *name, auto &target, std::size_t count) {
        if (auto f = field(root, name))
        {
            if (f->kind != Json::array || f->items.size() != count)
                throw Error(std::string("Invalid preview camera pose: ") + name);
            typename std::remove_reference_t<decltype(target)>::value_type values;
            for (std::size_t i = 0; i < count; ++i)
                values[i] = number(f->items[i], -1e7f, 1e7f);
            target = values;
            s.additional_fields.erase(name);
        }
    };
    positions("free_roam_pose", s.free_roam_pose, 5);
    positions("orbit", s.orbit, 4);
    for (auto [name, target] : {std::pair{"sequence", &s.sequence}, std::pair{"base_animation", &s.base_animation}})
        if (auto f = field(root, name); f && f->kind != Json::null)
        {
            *target = sequence(*f);
            s.additional_fields.erase(name);
        }
    for (auto [name, target] : {std::pair{"skin", &s.skin}, std::pair{"bodypart", &s.bodypart},
                                std::pair{"lod", &s.lod}, std::pair{"hands_skin", &s.hands_skin}})
        if (auto f = field(root, name))
        {
            *target = integer(*f);
            s.additional_fields.erase(name);
        }
    if (auto f = field(root, "bodygroups"))
    {
        if (f->kind != Json::array)
            throw Error("Invalid preview bodygroup array");
        std::vector<std::uint64_t> values;
        for (const auto &v : f->items)
            values.push_back(integer(v));
        s.bodygroups = std::move(values);
        s.additional_fields.erase("bodygroups");
    }
    if (auto f = field(root, "pose_parameters"))
    {
        if (f->kind != Json::object)
            throw Error("Invalid pose parameter object");
        for (const auto &[name, value] : f->fields)
            s.pose_parameters[name] = number(value, -1e7f, 1e7f);
        s.additional_fields.erase("pose_parameters");
    }
    return s;
}
std::string write_settings(const PreviewSettings &s)
{
    auto out = s.additional_fields;
    auto flag = [&](const char *n, const auto &value) {
        if (value)
            out[n] = *value ? "true" : "false";
    };
    flag("free_roam", s.free_roam);
    flag("playing", s.playing);
    flag("looping", s.looping);
    flag("base_chosen", s.base_chosen);
    flag("pose_blending", s.pose_blending);
    flag("animation_audio", s.animation_audio);
    flag("show_hands", s.show_hands);
    auto scalar = [&](const char *n, const auto &value) {
        if (value)
            out[n] = real(*value);
    };
    scalar("free_roam_speed", s.free_roam_speed);
    scalar("frame", s.frame);
    scalar("base_frame", s.base_frame);
    scalar("additive_weight", s.additive_weight);
    scalar("playback_speed", s.playback_speed);
    scalar("animation_audio_volume", s.animation_audio_volume);
    if (s.animation_audio_folder)
        out["animation_audio_folder"] = json_string(*s.animation_audio_folder);
    auto array = [&](const char *n, const auto &values) {
        if (values)
        {
            std::string text = "[";
            for (std::size_t i = 0; i < values->size(); ++i)
            {
                if (i)
                    text += ',';
                text += real((*values)[i]);
            }
            out[n] = text + ']';
        }
    };
    array("free_roam_pose", s.free_roam_pose);
    array("orbit", s.orbit);
    if (s.sequence)
        out["sequence"] = choice(*s.sequence);
    if (s.base_animation)
        out["base_animation"] = choice(*s.base_animation);
    for (auto [n, value] : {std::pair{"skin", s.skin}, std::pair{"bodypart", s.bodypart}, std::pair{"lod", s.lod},
                            std::pair{"hands_skin", s.hands_skin}})
        if (value)
            out[n] = std::to_string(*value);
    if (s.bodygroups)
    {
        std::string text = "[";
        for (std::size_t i = 0; i < s.bodygroups->size(); ++i)
        {
            if (i)
                text += ',';
            text += std::to_string((*s.bodygroups)[i]);
        }
        out["bodygroups"] = text + ']';
    }
    if (!s.pose_parameters.empty())
    {
        std::map<std::string, std::string> values;
        for (const auto &[key, value] : s.pose_parameters)
            values[key] = real(value);
        out["pose_parameters"] = object(values);
    }
    return object(out);
}
fs::path resolve_path(const Json &value, const fs::path &descriptor)
{
    auto path = path_utf8(text(value));
    if (!path.empty() && path.is_relative() && !descriptor.empty())
        path = fs::absolute(descriptor).parent_path() / path;
    return path.lexically_normal();
}
}
PreviewDescriptor parse_preview_descriptor(std::string_view json, const fs::path &file)
{
    const auto root = Parser{json}.document();
    if (root.kind != Json::object)
        throw Error("Preview descriptor must be an object");
    PreviewDescriptor result;
    for (const auto &[key, value] : root.fields)
        result.additional_fields[key] = std::string(value.raw);
    auto erase = [&](const char *name) {
        result.additional_fields.erase(name);
    };
    if (auto f = field(root, "layout"))
    {
        result.layout = text(*f);
        erase("layout");
    }
    if (result.layout != "loaded-rpaks" && result.layout != "rmdl-v8-vg-rev1-rseq-v7")
        throw Error("Unknown authored preview layout");
    for (auto [name, target] : {std::pair{"model_guid", &result.model_guid}, std::pair{"rig_guid", &result.rig_guid},
                                std::pair{"hands_guid", &result.hands_guid}})
        if (auto f = field(root, name))
        {
            *target = integer(*f);
            erase(name);
        }
    for (auto [name, target] :
         {std::pair{"model", &result.model}, std::pair{"rig", &result.rig}, std::pair{"animations", &result.animations},
          std::pair{"asset_root", &result.asset_root}, std::pair{"hands", &result.hands},
          std::pair{"hands_asset_root", &result.hands_asset_root}})
        if (auto f = field(root, name))
        {
            *target = resolve_path(*f, file);
            erase(name);
        }
    if (auto f = field(root, "packages"))
    {
        if (f->kind != Json::array)
            throw Error("Invalid preview packages array");
        for (const auto &entry : f->items)
            result.packages.push_back(resolve_path(entry, file));
        erase("packages");
    }
    if (auto f = field(root, "first_person"))
    {
        if (f->kind != Json::boolean)
            throw Error("first_person must be boolean");
        result.first_person = f->value == "true";
        erase("first_person");
    }
    if (auto f = field(root, "preview_settings"))
    {
        result.settings = read_settings(*f);
        erase("preview_settings");
    }
    if (result.layout == "loaded-rpaks" && !result.model_guid)
        throw Error("Loaded-RPAK preview requires its actual model GUID");
    return result;
}
std::string serialize_preview_descriptor(const PreviewDescriptor &descriptor, const fs::path &file)
{
    auto out = descriptor.additional_fields;
    out["layout"] = json_string(descriptor.layout);
    if (descriptor.layout == "loaded-rpaks")
    {
        if (!descriptor.model_guid)
            throw Error("Cannot save loaded preview without its model GUID");
        out["model_guid"] = std::to_string(descriptor.model_guid);
        out["rig_guid"] = std::to_string(descriptor.rig_guid);
        if (descriptor.hands_guid)
            out["hands_guid"] = std::to_string(descriptor.hands_guid);
    }
    auto path = [&](const fs::path &original) {
        if (original.empty())
            return std::string{};
        auto value = original;
        if (!file.empty() && value.is_absolute())
        {
            std::error_code ec;
            auto relative = fs::relative(value, fs::absolute(file).parent_path(), ec);
            if (!ec && !relative.empty())
                value = relative;
        }
        return path_text(value);
    };
    for (auto [name, value] :
         {std::pair{"model", descriptor.model}, std::pair{"rig", descriptor.rig},
          std::pair{"animations", descriptor.animations}, std::pair{"asset_root", descriptor.asset_root},
          std::pair{"hands", descriptor.hands}, std::pair{"hands_asset_root", descriptor.hands_asset_root}})
        if (!value.empty())
            out[name] = json_string(path(value));
    if (!descriptor.packages.empty())
    {
        std::string list = "[";
        for (std::size_t i = 0; i < descriptor.packages.size(); ++i)
        {
            if (i)
                list += ',';
            list += json_string(path(descriptor.packages[i]));
        }
        out["packages"] = list + ']';
    }
    if (descriptor.first_person)
        out["first_person"] = *descriptor.first_person ? "true" : "false";
    out["preview_settings"] = write_settings(descriptor.settings);
    auto json = object(out);
    return json + '\n';
}
PreviewDescriptor load_preview_descriptor(const fs::path &file)
{
    auto bytes = read_file(file);
    return parse_preview_descriptor(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), file);
}
void save_preview_descriptor(const fs::path &destination, const PreviewDescriptor &descriptor)
{
    const auto file = fs::absolute(destination);
    const auto json = serialize_preview_descriptor(descriptor, file);
    const auto pending =
        file.parent_path() / (file.filename().wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                              std::to_wstring(GetTickCount64()) + L".tmp");
    auto handle = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw Error("Cannot create pending preview settings file");
    DWORD written = 0;
    bool okay =
        WriteFile(handle, json.data(), static_cast<DWORD>(json.size()), &written, nullptr) && written == json.size();
    CloseHandle(handle);
    if (!okay || !MoveFileExW(pending.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(pending.c_str());
        throw Error("Cannot save preview descriptor");
    }
}
int find_preview_sequence(const PreviewSequenceSettings &saved, std::span<const PreviewSequenceSettings> available)
{
    if (saved.variant < 0)
        return -1;
    auto matches = [&](const auto &value) {
        return (saved.guid ? value.guid == saved.guid : value.name == saved.name) && value.variant == saved.variant;
    };
    if (saved.index >= 0 && static_cast<std::size_t>(saved.index) < available.size() && matches(available[saved.index]))
        return saved.index;
    for (std::size_t i = 0; i < available.size(); ++i)
        if (matches(available[i]))
            return static_cast<int>(i);
    return -1;
}
}
