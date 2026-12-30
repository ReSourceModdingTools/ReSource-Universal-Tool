#include "modules/ReDesign/camo/camo_design.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
namespace rsr
{
namespace
{
constexpr std::string_view kSchema = "resource-camos-v1"; // camo_mod.py SCHEMA
constexpr std::size_t kLeastId = 4;                       // universal_mod_files.py MOD_ID_MIN_LENGTH
bool letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool digit(char c)
{
    return c >= '0' && c <= '9';
}
std::string lowered(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return out;
}
// camo_mod.py slug(): what the texture of the pattern is called.
std::string slug(std::string_view name)
{
    std::string out;
    for (const char c : lowered(name))
        if (letter(c) || digit(c))
            out += c;
        else if (!out.empty() && out.back() != '_')
            out += '_';
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    return out;
}
std::string text_of(const rapidjson::Value &row, const char *key)
{
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString(), it->value.GetStringLength())
                                                         : std::string();
}
const rapidjson::Value *rows_of(const rapidjson::Value &row, const char *key)
{
    const auto it = row.FindMember(key);
    if (it == row.MemberEnd() || it->value.IsNull())
        return nullptr;
    if (!it->value.IsArray())
        throw Error(std::string("The camo design is damaged: \"") + key + "\" is not a list");
    return &it->value;
}
}
const CamoPattern *CamoDesign::pattern(std::string_view wanted) const
{
    const auto it = std::find_if(patterns.begin(), patterns.end(), [&](const auto &p) { return p.name == wanted; });
    return it == patterns.end() ? nullptr : &*it;
}
CamoWorn *CamoDesign::worn_by(std::string_view model)
{
    const auto it = std::find_if(worn.begin(), worn.end(), [&](const auto &w) { return w.model == model; });
    return it == worn.end() ? nullptr : &*it;
}
CamoDesign read_camo_design(std::string_view text, const fs::path &folder)
{
    rapidjson::Document doc;
    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    doc.Parse(text.data(), text.size());
    if (doc.HasParseError() || !doc.IsObject() || text_of(doc, "schema") != kSchema)
        throw Error("This is not a camo design");
    CamoDesign out;
    out.id = text_of(doc, "id");
    out.name = text_of(doc, "name");
    out.author = text_of(doc, "author");
    out.description = text_of(doc, "description");
    if (auto version = text_of(doc, "version"); !version.empty())
        out.version = std::move(version);
    if (const auto *rows = rows_of(doc, "patterns"))
        for (const auto &row : rows->GetArray())
        {
            if (!row.IsObject() || text_of(row, "file").empty())
                throw Error("The camo design is damaged: a camo has no picture");
            CamoPattern p;
            p.file = path_utf8(text_of(row, "file"));
            if (p.file.is_relative() && !folder.empty())
                p.file = (folder / p.file).lexically_normal();
            if (const auto it = row.FindMember("layer"); it != row.MemberEnd() && it->value.IsUint())
                p.layer = it->value.GetUint();
            p.name = camo_pattern_name(out, text_of(row, "name"));
            out.patterns.push_back(std::move(p));
        }
    if (const auto *rows = rows_of(doc, "worn"))
        for (const auto &row : rows->GetArray())
        {
            CamoWorn w;
            if (row.IsObject())
            {
                w.model = text_of(row, "model");
                w.camo = text_of(row, "camo");
            }
            if (w.model.empty() || w.camo.empty())
                throw Error("The camo design is damaged: a worn camo has no model or no name");
            if (const auto *mask = rows_of(row, "mask"))
                for (const auto &guid : mask->GetArray())
                {
                    unsigned long long value = 0;
                    if (!guid.IsString() || std::sscanf(guid.GetString(), "%llx", &value) != 1)
                        throw Error("The camo design is damaged: a camo mask has no material");
                    w.mask.push_back(value);
                }
            if (!out.worn_by(w.model))
                out.worn.push_back(std::move(w));
        }
    return out;
}
std::string write_camo_design(const CamoDesign &design, const fs::path &folder)
{
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> out(buffer);
    out.SetIndent(' ', 2);
    const auto text = [&](const char *key, std::string_view value) {
        out.Key(key);
        out.String(value.data(), rapidjson::SizeType(value.size()));
    };
    out.StartObject();
    text("schema", kSchema);
    text("id", design.id);
    text("name", design.name);
    text("author", design.author);
    text("version", design.version);
    text("description", design.description);
    out.Key("patterns");
    out.StartArray();
    for (const auto &p : design.patterns)
    {
        const auto nearby = folder.empty() ? fs::path() : p.file.lexically_relative(folder);
        const bool below = !nearby.empty() && *nearby.begin() != "..";
        out.StartObject();
        text("name", p.name);
        text("file", path_text(below ? nearby : p.file));
        if (p.layer)
        {
            out.Key("layer");
            out.Uint(p.layer);
        }
        out.EndObject();
    }
    out.EndArray();
    out.Key("worn");
    out.StartArray();
    for (const auto &w : design.worn)
    {
        out.StartObject();
        text("model", w.model);
        text("camo", w.camo);
        if (!w.mask.empty())
        {
            out.Key("mask");
            out.StartArray();
            for (const auto guid : w.mask)
            {
                char hex[24];
                std::snprintf(hex, sizeof hex, "0x%016llx", static_cast<unsigned long long>(guid));
                out.String(hex);
            }
            out.EndArray();
        }
        out.EndObject();
    }
    out.EndArray();
    out.EndObject();
    return std::string(buffer.GetString(), buffer.GetSize()) + "\n";
}
std::string camo_pattern_name(const CamoDesign &design, std::string_view wanted, std::size_t self)
{
    std::string base(wanted);
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!base.empty() && blank(base.back()))
        base.pop_back();
    while (!base.empty() && blank(base.front()))
        base.erase(base.begin());
    if (slug(base).empty())
        base = base.empty() ? "Camo" : "Camo " + base;
    const auto taken = [&](const std::string &name) {
        for (std::size_t i = 0; i < design.patterns.size(); ++i)
            if (i != self && slug(design.patterns[i].name) == slug(name))
                return true;
        return false;
    };
    std::string name = base;
    for (unsigned n = 2; taken(name); ++n)
        name = base + " " + std::to_string(n);
    return name;
}
void rename_camo_pattern(CamoDesign &design, std::size_t index, std::string_view wanted)
{
    auto &pattern = design.patterns.at(index);
    const auto name = camo_pattern_name(design, wanted, index);
    for (auto &w : design.worn)
        if (w.camo == pattern.name)
            w.camo = name;
    pattern.name = name;
}
void remove_camo_pattern(CamoDesign &design, std::size_t index)
{
    const auto name = design.patterns.at(index).name;
    std::erase_if(design.worn, [&](const auto &w) { return w.camo == name; });
    design.patterns.erase(design.patterns.begin() + std::ptrdiff_t(index));
}
std::string camo_mod_id(std::string_view author, std::string_view name)
{
    std::string out;
    for (const auto part : {author, name})
    {
        std::string kept;
        for (const char c : part)
            if (letter(c))
                kept += c;
        if (!kept.empty())
            out += (out.empty() ? "" : ".") + kept;
    }
    return out;
}
std::string camo_mod_id_error(std::string_view id)
{
    if (id.size() < kLeastId)
        return "The mod ID needs at least " + std::to_string(kLeastId) + " letters";
    if (!std::all_of(id.begin(), id.end(), [](char c) { return letter(c) || c == '.' || c == '_'; }))
        return "The mod ID can only have letters, \".\" and \"_\"";
    return {};
}
std::string camo_list_name(std::string_view texture)
{
    auto name = lowered(texture);
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.starts_with("texture/"))
        name.erase(0, 8);
    if (name.ends_with(".rpak"))
        name.resize(name.size() - 5);
    return name;
}
Bytes camo_pattern_dds(unsigned width, unsigned height, std::span<const std::uint8_t> rgba)
{
    if (!width || !height || rgba.size() != std::size_t(width) * height * 4)
        throw Error("The picture of a camo has no pixels");
    const unsigned mips = unsigned(std::bit_width(std::max(width, height)));
    Bytes out(148);
    const auto put = [&](std::size_t at, std::uint32_t value) { std::memcpy(out.data() + at, &value, 4); };
    put(0, 0x20534444);  // "DDS "
    put(4, 124);         // header size
    put(8, 0x2100f);     // caps, height, width, pitch, pixel format, mip count
    put(12, height);
    put(16, width);
    put(20, width * 4);
    put(28, mips);
    put(76, 32);         // pixel format size
    put(80, 4);          // four character code
    put(84, 0x30315844); // "DX10"
    put(108, 0x401008);  // complex, texture, mip map
    put(128, 28);        // DXGI_FORMAT_R8G8B8A8_UNORM
    put(132, 3);         // 2D
    put(140, 1);         // 1 texture
    std::vector<std::uint8_t> level(rgba.begin(), rgba.end());
    for (unsigned w = width, h = height;;)
    {
        const auto *bytes = reinterpret_cast<const Bytes::value_type *>(level.data());
        out.insert(out.end(), bytes, bytes + level.size());
        if (w == 1 && h == 1)
            break;
        const unsigned nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        std::vector<std::uint8_t> next(std::size_t(nw) * nh * 4);
        for (unsigned y = 0; y < nh; ++y)
            for (unsigned x = 0; x < nw; ++x)
            {
                // An odd side is not halved exactly, so a pixel covers up to 3 of the level above.
                const unsigned x0 = unsigned(std::uint64_t(x) * w / nw), x1 = unsigned(std::uint64_t(x + 1) * w / nw);
                const unsigned y0 = unsigned(std::uint64_t(y) * h / nh), y1 = unsigned(std::uint64_t(y + 1) * h / nh);
                const unsigned count = (x1 - x0) * (y1 - y0);
                for (unsigned c = 0; c < 4; ++c)
                {
                    unsigned sum = 0;
                    for (unsigned v = y0; v < y1; ++v)
                        for (unsigned u = x0; u < x1; ++u)
                            sum += level[(std::size_t(v) * w + u) * 4 + c];
                    next[(std::size_t(y) * nw + x) * 4 + c] = std::uint8_t((sum + count / 2) / count);
                }
            }
        level = std::move(next);
        w = nw;
        h = nh;
    }
    return out;
}
}
