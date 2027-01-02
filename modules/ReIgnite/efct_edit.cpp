// EFCT creator/editor core (S3 EFCT v2). See formats/efct_edit.hpp.
// Operator layouts: modules/RePort/porting/efct_s3_operator_schemas.json.
// Element header / record prefix layouts and engine defaults: modules/RePort/porting/efct_s3_container_schema.json.
// encode_efct_asset/write_rpak follow the shipped S3 effects.rpak layout (efct-encode-check);
// modules/RePort/porting/efct_pack.py is the older, never game-tested layout and is no longer mirrored.
#include "formats/efct_edit.hpp"
#include "formats/settings.hpp"
#include "modules/ReIgnite/efct_rpak_patch.hpp"
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#include "foundation/private_names.hpp"
#include "foundation/replace_file.hpp"
#include <unordered_set>
#include <foundation/core/render/preview/efct_native_class_registry.h>
#include <rapidjson/document.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetObject
#include <algorithm>
#include <charconv>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <set>
#include <sstream>
#include <tuple>

namespace rsr::efct_edit
{
namespace
{
using U = std::uint64_t;
using Json = rapidjson::Value;
constexpr const char *kGroupKeys[6] = {"initializers", "operators", "renderers", "emitters", "forces", "constraints"};
int group_index(std::string_view key)
{
    for (int i = 0; i < 6; ++i)
        if (key == kGroupKeys[i])
            return i;
    return -1;
}
std::uint16_t prefix_size(int g)
{
    return g == 0 ? 112 : g == 2 ? 160 : 96;
}
std::uint16_t aligned_total(std::size_t prefix, std::size_t payload)
{
    return static_cast<std::uint16_t>((prefix + payload + 15) & ~std::size_t(15));
}

U get_n(const Bytes &b, std::size_t at, std::size_t n)
{
    if (at > b.size() || n > b.size() - at || n > 8)
        throw Error("EFCT field lies outside its record");
    U v = 0;
    for (std::size_t i = 0; i < n; ++i)
        v |= U(b[at + i]) << (8 * i);
    return v;
}
void put_n(Bytes &b, std::size_t at, std::size_t n, U v)
{
    if (at > b.size() || n > b.size() - at || n > 8)
        throw Error("EFCT field lies outside its record");
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = std::uint8_t(v >> (8 * i));
}
float get_f(const Bytes &b, std::size_t at)
{
    return std::bit_cast<float>(static_cast<std::uint32_t>(get_n(b, at, 4)));
}
void put_f(Bytes &b, std::size_t at, double v)
{
    put_n(b, at, 4, std::bit_cast<std::uint32_t>(static_cast<float>(v)));
}

std::string hex(std::span<const std::uint8_t> bytes)
{
    constexpr char d[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto b : bytes)
    {
        out.push_back(d[b >> 4]);
        out.push_back(d[b & 15]);
    }
    return out;
}
Bytes unhex(std::string_view text, std::size_t maximum)
{
    if (text.size() % 2)
        throw Error("EFCT hex field has an odd number of digits");
    if (text.size() > maximum * 2)
        throw Error("EFCT hex field is longer than " + std::to_string(maximum) + " bytes");
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        throw Error("EFCT hex field is not hexadecimal");
    };
    Bytes out(text.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = std::uint8_t(nib(text[2 * i]) * 16 + nib(text[2 * i + 1]));
    return out;
}
std::string float_text(double v)
{
    char buffer[64];
    const float f = static_cast<float>(v);
    for (int p = 1; p <= 9; ++p)
    {
        std::snprintf(buffer, sizeof buffer, "%.*g", p, double(f));
        if (static_cast<float>(std::strtod(buffer, nullptr)) == f)
            break;
    }
    return buffer;
}
std::string utf8(std::wstring_view w)
{
    if (w.empty())
        return {};
    const int n =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        throw Error("Invalid command-line Unicode");
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}
std::string read_text(const std::filesystem::path &path)
{
    const auto b = read_file(path);
    std::string s(b.begin(), b.end());
    if (s.starts_with("\xEF\xBB\xBF"))
        s.erase(0, 3);
    return s;
}
rapidjson::Document parse_json(std::string_view text)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseFullPrecisionFlag>(text.data(), text.size());
    if (d.HasParseError())
        throw Error("Invalid JSON at offset " + std::to_string(d.GetErrorOffset()));
    return d;
}
const Json *member(const Json &o, const char *key)
{
    if (!o.IsObject())
        return nullptr;
    auto it = o.FindMember(key);
    return it == o.MemberEnd() ? nullptr : &it->value;
}
std::string str(const Json &o, const char *key, std::string fallback = {})
{
    auto v = member(o, key);
    return v && v->IsString() ? std::string(v->GetString(), v->GetStringLength()) : fallback;
}
// Required typed members: a missing or mistyped profile/document value is an error, never a null dereference.
std::uint32_t required_uint(const Json &o, const char *key)
{
    const auto *v = member(o, key);
    if (!v || !v->IsUint())
        throw Error(std::string("EFCT document field '") + key + "' must be an unsigned integer");
    return v->GetUint();
}
const Json &required(const Json &o, const char *key, bool array)
{
    const auto *v = member(o, key);
    if (!v || (array ? !v->IsArray() : !v->IsObject()))
        throw Error(std::string("EFCT document field '") + key +
                    (array ? "' must be an array" : "' must be an object"));
    return *v;
}

FieldKind kind_from_text(std::string_view k)
{
    if (k == "float")
        return FieldKind::Float;
    if (k == "int")
        return FieldKind::Int;
    if (k == "uint")
        return FieldKind::UInt;
    if (k == "bool")
        return FieldKind::Bool;
    if (k == "vec3")
        return FieldKind::Vec3;
    if (k == "vec4")
        return FieldKind::Vec4;
    if (k == "rgba8")
        return FieldKind::Rgba8;
    if (k == "string")
        return FieldKind::String;
    if (k == "guid")
        return FieldKind::Guid;
    if (k == "pointer")
        return FieldKind::Pointer;
    return FieldKind::Pad;
}
// JSON default -> default_text ("1.5", "true", "0 0 1", "255 255 255 255", raw string).
std::string default_text(const Json &v)
{
    if (v.IsNull())
        return {};
    if (v.IsBool())
        return v.GetBool() ? "true" : "false";
    if (v.IsString())
        return std::string(v.GetString(), v.GetStringLength());
    if (v.IsInt64())
        return std::to_string(v.GetInt64());
    if (v.IsUint64())
        return std::to_string(v.GetUint64());
    if (v.IsNumber())
        return float_text(v.GetDouble());
    if (v.IsArray())
    {
        std::string out;
        for (const auto &x : v.GetArray())
        {
            if (!out.empty())
                out += ' ';
            out += default_text(x);
        }
        return out;
    }
    return {};
}
FieldSchema container_field(const Json &f, bool prefix)
{
    FieldSchema s;
    s.name = str(f, "name");
    s.kind = kind_from_text(str(f, "kind"));
    s.offset = required_uint(f, "offset");
    s.size = required_uint(f, "size");
    if (auto d = member(f, "default"))
        s.default_text = default_text(*d);
    if (auto e = member(f, "editable"); e && e->IsBool())
        s.editable = e->GetBool();
    s.meaning = str(f, "meaning");
    s.in_prefix = prefix;
    const auto g = str(f, "group");
    s.group = g.empty() ? -1 : group_index(g);
    return s;
}
FieldSchema profile_field(const Json &f)
{
    // [name, kind, fmt, offset, default]
    if (!f.IsArray() || f.Size() != 5 || !f[0].IsString() || !f[1].IsInt() || !f[2].IsString() || !f[3].IsUint())
        throw Error("EFCT operator profile field must be [name,kind,fmt,offset,default]");
    FieldSchema s;
    s.name = f[0].GetString();
    s.profile_kind = f[1].GetInt();
    const std::string fmt = f[2].GetString();
    s.offset = f[3].GetUint();
    s.default_text = default_text(f[4]);
    if (fmt == "f")
    {
        s.kind = FieldKind::Float;
        s.size = 4;
    }
    else if (fmt == "i")
    {
        s.kind = FieldKind::Int;
        s.size = 4;
    }
    else if (fmt == "I")
    {
        s.kind = FieldKind::UInt;
        s.size = 4;
    }
    else if (fmt == "B")
    {
        s.kind = FieldKind::Bool;
        s.size = 1;
    }
    else if (fmt == "3f")
    {
        s.kind = FieldKind::Vec3;
        s.size = 12;
    }
    else if (fmt == "4f")
    {
        s.kind = FieldKind::Vec4;
        s.size = 16;
    }
    else if (fmt == "4B")
    {
        s.kind = FieldKind::Rgba8;
        s.size = 4;
    }
    else if (fmt.size() > 1 && fmt.back() == 's')
    {
        s.kind = FieldKind::String;
        s.size = static_cast<std::uint32_t>(std::stoul(fmt.substr(0, fmt.size() - 1)));
    }
    else
        throw Error("Unknown EFCT operator profile format " + fmt);
    return s;
}
std::filesystem::path executable_directory()
{
    wchar_t p[32768];
    const auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n >= 32768)
        throw Error("Cannot locate executable");
    return std::filesystem::path(p).parent_path();
}
std::filesystem::path find_root(const std::filesystem::path &root)
{
    const auto probe = [](const std::filesystem::path &r) {
        return std::filesystem::exists(r / "modules/RePort/porting/efct_s3_operator_schemas.json") &&
               std::filesystem::exists(r / "modules/RePort/porting/efct_s3_container_schema.json");
    };
    if (!root.empty())
    {
        if (!probe(root))
            throw Error("The effect schemas are missing from modules/RePort/porting in " + path_text(root) + ". Install RUT again.");
        return root;
    }
    for (auto dir = executable_directory();; dir = dir.parent_path())
    {
        if (probe(dir))
            return dir;
        if (dir == dir.parent_path())
            break;
    }
    if (probe(std::filesystem::current_path()))
        return std::filesystem::current_path();
    throw Error(
        "The effect schemas are missing from modules/RePort/porting. Install RUT again.");
}
std::filesystem::path g_root;
// Relocated string block: u64 page pointer, u64 size including NUL, two zero u64s.
constexpr std::uint32_t kRelocatedStringBlock = 32;
void write_value(Bytes &b, const FieldSchema &f, const Value &v);
Value read_value(const Bytes &b, const FieldSchema &f);
}

// ---- schema -------------------------------------------------------------------------------
const Schema &Schema::get(const std::filesystem::path &requested)
{
    static std::shared_mutex lock;
    static std::map<std::filesystem::path, std::unique_ptr<Schema>> cache;
    // Loaded schemas by what was asked for: every effect read asks, so a loaded one is found without probing the disk.
    // Without a requested root the search ends at the working folder, which is therefore part of the question.
    static std::map<std::pair<bool, std::filesystem::path>, const Schema *> answered;
    const std::pair asked{requested.empty(), requested.empty() ? std::filesystem::current_path() : requested};
    {
        std::shared_lock guard(lock);
        if (auto it = answered.find(asked); it != answered.end())
            return *it->second;
    }
    std::scoped_lock guard(lock);
    const auto root = find_root(requested);
    if (auto it = cache.find(root); it != cache.end())
        return *answered.emplace(asked, it->second.get()).first->second;
    auto schema = std::make_unique<Schema>();
    {
        const auto doc = parse_json(read_text(root / "modules/RePort/porting/efct_s3_container_schema.json"));
        if (str(doc, "schema") != "resource-efct-s3-container-schema-v1")
            throw Error("Unsupported EFCT container schema");
        for (const auto &f : required(doc, "headerFields", true).GetArray())
            schema->header.push_back(container_field(f, false));
        for (const auto &f : required(doc, "recordPrefixFields", true).GetArray())
            schema->prefix.push_back(container_field(f, true));
    }
    const auto doc = parse_json(read_text(root / "modules/RePort/porting/efct_s3_operator_schemas.json"));
    if (str(doc, "schema") != "resource-efct-s3-operator-schemas-v1")
        throw Error("Unsupported EFCT operator schema profile");
    for (const auto &[key, entry] : required(doc, "operators", false).GetObject())
    {
        (void)key;
        for (const auto &[groupKey, variant] : required(entry, "variants", false).GetObject())
        {
            OperatorSchema op;
            op.name = str(entry, "efct");
            op.group = group_index(groupKey.GetString());
            if (op.group < 0)
                throw Error("Unknown EFCT profile group " + std::string(groupKey.GetString()));
            op.default_payload = unhex(str(variant, "defaultHex"), 65535);
            op.confidence = str(variant, "confidence");
            for (const auto &f : required(variant, "fields", true).GetArray())
                op.fields.push_back(profile_field(f));
            // Relocated payload strings: {name, offset, stride, count, defaults} from the profile
            // generator (string-block evidence). Each block is a page pointer plus the u64 size metadata.
            if (const auto *strings = member(variant, "relocatedStrings"))
            {
                const auto base = str(*strings, "name");
                const auto offset = required_uint(*strings, "offset"), stride = required_uint(*strings, "stride"),
                           count = required_uint(*strings, "count");
                const auto *defaults = member(*strings, "defaults");
                if (base.empty() || !count || stride < kRelocatedStringBlock ||
                    offset > op.default_payload.size() || count > (op.default_payload.size() - offset) / stride ||
                    (defaults && (!defaults->IsArray() || defaults->Size() > count)))
                    throw Error("Invalid relocatedStrings profile entry for " + op.name);
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    FieldSchema s;
                    s.name = base + " " + std::to_string(i);
                    s.kind = FieldKind::String;
                    s.offset = offset + i * stride;
                    s.size = stride;
                    s.profile_kind = 5;
                    s.relocated = true;
                    if (defaults && i < defaults->Size())
                    {
                        if (!(*defaults)[i].IsString())
                            throw Error("relocatedStrings defaults must be strings for " + op.name);
                        s.default_text = (*defaults)[i].GetString();
                    }
                    s.meaning = "Relocated payload string";
                    op.fields.push_back(s);
                }
            }
            // Common record prefix defaults (engine/corpus defaults from the container schema).
            op.default_prefix.assign(prefix_size(op.group), 0);
            for (const auto &f : schema->prefix)
                if (f.editable && (f.group < 0 || f.group == op.group) && f.offset + f.size <= op.default_prefix.size())
                    write_value(op.default_prefix, f, default_value(f));
            schema->operators.push_back(std::move(op));
        }
    }
    std::sort(schema->operators.begin(), schema->operators.end(),
              [](const auto &a, const auto &b) { return a.group != b.group ? a.group < b.group : a.name < b.name; });
    g_root = root;
    return *answered.emplace(asked, cache.emplace(root, std::move(schema)).first->second.get()).first->second;
}
const OperatorSchema *Schema::find(std::string_view name, int group) const
{
    for (const auto &op : operators)
        if (op.group == group && EfctNativeClassRegistry::SameName(op.name, name))
            return &op;
    return nullptr;
}
namespace
{
// Profile relocated-string field at a payload offset whose block fits the payload, or nullptr.
const FieldSchema *relocated_string_field(const OperatorSchema *op, std::uint32_t offset, std::size_t payload)
{
    if (op)
        for (const auto &f : op->fields)
            if (f.relocated && f.offset == offset && f.size >= kRelocatedStringBlock && f.offset <= payload &&
                f.size <= payload - f.offset)
                return &f;
    return nullptr;
}
}
std::vector<const OperatorSchema *> Schema::in_group(int group) const
{
    std::vector<const OperatorSchema *> out;
    for (const auto &op : operators)
        if (op.group == group)
            out.push_back(&op);
    std::sort(out.begin(), out.end(), [](auto a, auto b) { return a->name < b->name; });
    return out;
}
const std::vector<FieldSchema> &Schema::header_fields() const
{
    return header;
}
const std::vector<FieldSchema> &Schema::prefix_fields() const
{
    return prefix;
}
bool Schema::loads_in_engine(std::string_view name, int group) const
{
    return group >= 0 && group < 6 && EfctNativeClassRegistry::Registered(static_cast<unsigned char>(group), name);
}

// ---- typed values -------------------------------------------------------------------------
Value default_value(const FieldSchema &f)
{
    Value v;
    v.kind = f.kind;
    if (f.kind == FieldKind::String || f.kind == FieldKind::Guid || f.kind == FieldKind::Pad)
    {
        v.s = f.default_text;
        return v;
    }
    if (f.default_text == "true")
    {
        v.f[0] = 1;
        return v;
    }
    if (f.default_text == "false")
        return v;
    std::istringstream in(f.default_text);
    for (auto &x : v.f)
        if (!(in >> x))
            break;
    return v;
}
namespace
{
Value read_value(const Bytes &b, const FieldSchema &f)
{
    Value v;
    v.kind = f.kind;
    const std::size_t at = f.offset;
    switch (f.kind)
    {
    case FieldKind::Float:
        v.f[0] = get_f(b, at);
        break;
    case FieldKind::Int:
        v.f[0] = static_cast<std::int32_t>(get_n(b, at, 4));
        break;
    case FieldKind::UInt:
    case FieldKind::Pointer:
        v.f[0] = double(get_n(b, at, std::min<std::size_t>(f.size ? f.size : 4, 8)));
        break;
    case FieldKind::Bool:
        v.f[0] = get_n(b, at, 1) ? 1 : 0;
        break;
    case FieldKind::Vec3:
    case FieldKind::Vec4:
        for (int i = 0; i < (f.kind == FieldKind::Vec4 ? 4 : 3); ++i)
            v.f[i] = get_f(b, at + 4 * i);
        break;
    case FieldKind::Rgba8:
        for (int i = 0; i < 4; ++i)
            v.f[i] = double(get_n(b, at + i, 1));
        break;
    case FieldKind::String: {
        if (at > b.size() || f.size > b.size() - at)
            throw Error("EFCT string field lies outside its record");
        const auto *p = reinterpret_cast<const char *>(b.data() + at);
        v.s.assign(p, strnlen(p, f.size));
        break;
    }
    case FieldKind::Guid:
    case FieldKind::Pad: {
        if (at > b.size() || f.size > b.size() - at)
            throw Error("EFCT field lies outside its record");
        v.s = hex(std::span(b).subspan(at, f.size));
        break;
    }
    }
    return v;
}
void write_value(Bytes &b, const FieldSchema &f, const Value &v)
{
    const std::size_t at = f.offset;
    auto finite = [&](double x) {
        if (!std::isfinite(x))
            throw Error(f.name + ": finite value required");
        return x;
    };
    switch (f.kind)
    {
    case FieldKind::Float:
        put_f(b, at, finite(v.f[0]));
        break;
    case FieldKind::Int:
        put_n(b, at, 4,
              static_cast<std::uint32_t>(
                  static_cast<std::int32_t>(std::clamp(std::llround(finite(v.f[0])), -2147483648LL, 2147483647LL))));
        break;
    case FieldKind::UInt: {
        const auto n = std::min<std::size_t>(f.size ? f.size : 4, 8);
        const double top = n >= 8 ? 1.8e19 : std::ldexp(1.0, int(8 * n)) - 1;
        put_n(b, at, n, static_cast<U>(std::clamp(std::round(finite(v.f[0])), 0.0, top)));
        break;
    }
    case FieldKind::Bool:
        put_n(b, at, 1, v.f[0] != 0);
        break;
    case FieldKind::Vec3:
    case FieldKind::Vec4:
        for (int i = 0; i < (f.kind == FieldKind::Vec4 ? 4 : 3); ++i)
            put_f(b, at + 4 * i, finite(v.f[i]));
        break;
    case FieldKind::Rgba8:
        for (int i = 0; i < 4; ++i)
            put_n(b, at + i, 1, static_cast<U>(std::clamp(std::lround(finite(v.f[i])), 0L, 255L)));
        break;
    case FieldKind::String:
        if (v.s.find('\0') != std::string::npos)
            throw Error(f.name + ": NUL-free string required");
        if (v.s.size() >= f.size)
            throw Error(f.name + ": string exceeds native fixed field (" + std::to_string(f.size - 1) + " bytes)");
        if (at > b.size() || f.size > b.size() - at)
            throw Error("EFCT string field lies outside its record");
        std::fill_n(b.begin() + std::ptrdiff_t(at), f.size, std::uint8_t(0));
        std::copy(v.s.begin(), v.s.end(), b.begin() + std::ptrdiff_t(at));
        break;
    case FieldKind::Guid: {
        const auto raw = unhex(v.s, f.size);
        if (raw.size() != f.size)
            throw Error(f.name + ": GUID hex size differs");
        if (at > b.size() || f.size > b.size() - at)
            throw Error("EFCT GUID field lies outside its record");
        std::copy(raw.begin(), raw.end(), b.begin() + std::ptrdiff_t(at));
        break;
    }
    case FieldKind::Pad:
    case FieldKind::Pointer:
        throw Error(f.name + ": writer-owned field is not editable");
    }
}
}
Value read_field(const FieldSchema &f, const EfctOperator &op)
{
    if (f.relocated)
    {
        Value v;
        v.kind = FieldKind::String;
        for (const auto &[offset, text] : op.payload_strings)
            if (offset == f.offset)
                v.s = text;
        return v;
    }
    return read_value(f.in_prefix ? op.prefix : op.payload, f);
}
void write_field(const FieldSchema &f, EfctOperator &op, const Value &v)
{
    if (f.relocated)
    {
        if (v.s.find('\0') != std::string::npos)
            throw Error(f.name + ": relocated string must be NUL-free");
        if (f.offset > op.payload.size() || f.size > op.payload.size() - f.offset)
            throw Error(f.name + ": relocated string block lies outside the payload");
        std::erase_if(op.payload_strings, [&](const auto &s) { return s.first == f.offset; });
        std::fill_n(op.payload.begin() + f.offset, f.size, std::uint8_t(0));
        if (!v.s.empty())
        {
            put_n(op.payload, f.offset + 8, 8, v.s.size() + 1);
            op.payload_strings.emplace_back(f.offset, v.s);
            std::sort(op.payload_strings.begin(), op.payload_strings.end());
        }
        return;
    }
    write_value(f.in_prefix ? op.prefix : op.payload, f, v);
}
Value read_header(const FieldSchema &f, const EfctElement &e)
{
    Value v;
    v.kind = f.kind;
    if (f.offset == 0x00 && f.kind == FieldKind::String)
    {
        v.s = e.name;
        return v;
    }
    if (f.offset == 0x40 && f.kind == FieldKind::String)
    {
        v.s = e.material;
        return v;
    }
    if (f.offset == 0x80 && f.kind == FieldKind::String)
    {
        v.s = e.fallback;
        return v;
    }
    if (f.offset == 0x38 && f.size == 4)
    {
        v.f[0] = static_cast<std::int32_t>(e.maximum_particles);
        return v;
    }
    if (f.offset == 0x3C && f.size == 4)
    {
        v.f[0] = static_cast<std::int32_t>(e.initial_particles);
        return v;
    }
    if (e.header.size() < 0x140)
        throw Error("EFCT element header is truncated");
    return read_value(e.header, f);
}
void read_particle_counts(EfctElement &e)
{
    e.maximum_particles = static_cast<std::uint32_t>(get_n(e.header, 0x38, 4));
    e.initial_particles = static_cast<std::uint32_t>(get_n(e.header, 0x3C, 4));
}
void write_header(const FieldSchema &f, EfctElement &e, const Value &v)
{
    if (f.offset == 0x00 && f.kind == FieldKind::String)
    {
        if (v.s.empty() || v.s.find('\0') != std::string::npos)
            throw Error("Element name must be a nonempty NUL-free string");
        e.name = v.s;
        return;
    }
    if (f.offset == 0x40 && f.kind == FieldKind::String)
    {
        if (v.s.find('\0') != std::string::npos)
            throw Error("Invalid material string");
        e.material = v.s;
        sync_header(e);
        return;
    }
    if (!f.editable)
        throw Error(f.name + ": writer-owned field is not editable");
    if (e.header.size() != 0x140)
        e.header.resize(0x140);
    write_value(e.header, f, v);
    if (f.offset >= 0x38 && f.offset < 0x40)
        read_particle_counts(e);
}

// ---- structural edits ---------------------------------------------------------------------
void sync_operator(EfctOperator &op)
{
    if (op.prefix.size() < 16)
        throw Error("EFCT operator prefix is truncated");
    if (op.prefix.size() > 65535 || op.payload.size() > 65535)
        throw Error("EFCT operator record exceeds 64 KiB");
    op.payload_offset = static_cast<std::uint16_t>(op.prefix.size());
    op.payload_bytes = static_cast<std::uint16_t>(op.payload.size());
    op.total_bytes = aligned_total(op.prefix.size(), op.payload.size());
    put_n(op.prefix, 0, 2, op.dictionary_index);
    put_n(op.prefix, 2, 2, op.payload_bytes);
    put_n(op.prefix, 8, 2, op.payload_offset);
    put_n(op.prefix, 10, 2, op.total_bytes);
}
EfctOperator make_operator(const OperatorSchema &s)
{
    EfctOperator op;
    op.name = s.name;
    op.dictionary_index = s.dictionary_index;
    op.prefix = s.default_prefix;
    op.payload = s.default_payload;
    if (op.prefix.size() < prefix_size(s.group))
        op.prefix.resize(prefix_size(s.group));
    put_n(op.prefix, 4, 2, s.group == 2 ? 96 : 0);
    put_n(op.prefix, 6, 2, s.group == 0 ? 96 : 0);
    for (const auto &f : s.fields)
        if (f.relocated && !f.default_text.empty())
            write_field(f, op, default_value(f));
    sync_operator(op);
    return op;
}
void identify_operator(const EfctElement &e, EfctOperator &op)
{
    // Operator GUID (+0x10, 16 bytes): unique in its element like a DMX element id.
    std::set<std::string_view> taken;
    for (const auto &g : e.groups)
        for (const auto &other : g)
            if (&other != &op && other.prefix.size() >= 32)
                taken.insert(private_names::text(std::span(other.prefix).subspan(16, 16)));
    for (std::size_t n = 0;; ++n)
    {
        for (const std::size_t half : {0, 1})
            put_n(op.prefix, 16 + 8 * half, 8,
                  std::stoull(private_names::digest({"efct-operator", e.name, op.name, std::to_string(n)})
                                  .substr(16 * half, 16),
                              nullptr, 16));
        if (!taken.contains(private_names::text(std::span(op.prefix).subspan(16, 16))))
            return;
    }
}
namespace
{
std::uint64_t effect_guid(const std::string &name)
{
    return string_to_guid("effect/" + name + ".rpak");
}
void put_element_ids(EfctElement &e)
{
    put_n(e.header, 8, 8, string_to_guid("efct-element/" + e.name));
    put_n(e.header, 16, 8, string_to_guid("efct-element-id/" + e.name));
}
// `n` moved from the effect `old` to `name`: the prefix changes; a name outside it becomes <name>/<leaf>.
std::string name_under(const std::string &n, const std::string &old, const std::string &name)
{
    if (n == old)
        return name;
    if (!old.empty() && n.starts_with(old + "/"))
        return name + n.substr(old.size());
    return name + "/" + n.substr(n.find_last_of('/') + 1);
}
std::set<std::string> element_names(std::span<const EfctDefinition> open)
{
    std::set<std::string> out;
    for (const auto &d : open)
        for (const auto &e : d.elements)
            out.insert(e.name);
    return out;
}
}
std::string free_name(const std::string &name, const std::set<std::string> &taken)
{
    auto out = name;
    for (std::size_t n = 2; taken.contains(out); ++n)
        out = name + std::to_string(n);
    return out;
}
void rename_element(EfctElement &e, std::string name)
{
    e.name = std::move(name);
    if (e.header.size() != 0x140)
        e.header.resize(0x140);
    put_element_ids(e);
    for (auto &g : e.groups)
        for (auto &op : g)
            if (op.prefix.size() >= 32)
                put_n(op.prefix, 16, 8, 0), put_n(op.prefix, 24, 8, 0);
    for (auto &g : e.groups)
        for (auto &op : g)
            if (op.prefix.size() >= 32)
                identify_operator(e, op);
    sync_header(e);
}
EfctDefinition duplicate_effect(const EfctDefinition &d, std::span<const EfctDefinition> open)
{
    std::set<std::string> effects;
    for (const auto &o : open)
        effects.insert(o.name);
    auto elements = element_names(open);
    auto copy = d;
    copy.name = free_name(d.name + "_copy", effects);
    copy.guid = effect_guid(copy.name);
    std::map<std::string, std::string> renamed; // elements that shared a name still do
    for (auto &e : copy.elements)
    {
        auto &name = renamed[e.name];
        if (name.empty())
            elements.insert(name = free_name(name_under(e.name, d.name, copy.name), elements));
        rename_element(e, name);
        e.source = {};
    }
    return copy;
}
EfctElement duplicate_element(const EfctElement &e, std::span<const EfctDefinition> open)
{
    auto copy = e;
    rename_element(copy, free_name(e.name + "_copy", element_names(open)));
    copy.source = {};
    return copy;
}
EfctElement make_element(std::string name)
{
    const auto &schema = Schema::get();
    EfctElement e;
    e.name = std::move(name);
    e.header.assign(0x140, 0);
    for (const auto &f : schema.header)
        if (f.editable && f.kind != FieldKind::String)
            write_value(e.header, f, default_value(f));
    read_particle_counts(e);
    if (!e.maximum_particles)
        e.maximum_particles = 1;
    put_element_ids(e);
    sync_header(e);
    return e;
}
EfctElement new_element(const EfctDefinition &d, std::span<const EfctDefinition> open)
{
    const auto taken = element_names(open);
    auto n = d.elements.size();
    const auto name = [&] { return d.name + "/element_" + std::to_string(n); };
    while (taken.contains(name()))
        ++n;
    return make_element(name());
}
EfctDefinition make_definition(std::string name)
{
    EfctDefinition d;
    d.name = name;
    d.guid = effect_guid(name);
    d.elements.push_back(make_element(std::move(name)));
    return d;
}
std::optional<std::uint32_t> child_target(const EfctDefinition &d, std::size_t element)
{
    const auto count = d.elements.size();
    // Elements that lead to this one, through any number of links.
    std::vector<char> leads(count, 0);
    leads.at(element) = 1;
    for (bool more = true; more;)
    {
        more = false;
        for (std::size_t i = 0; i < count; ++i)
            if (!leads[i] && std::ranges::any_of(d.elements[i].children,
                                                 [&](const auto &c) { return c.index < count && leads[c.index]; }))
                leads[i] = more = true;
    }
    std::optional<std::uint32_t> linked;
    for (std::size_t step = 1; step < count; ++step)
    {
        const auto i = std::uint32_t((element + step) % count);
        if (leads[i])
            continue;
        if (std::ranges::none_of(d.elements[element].children, [&](const auto &c) { return c.index == i; }))
            return i;
        if (!linked)
            linked = i;
    }
    return linked;
}
void sync_header(EfctElement &e)
{
    if (e.header.size() != 0x140)
        e.header.resize(0x140);
    put_n(e.header, 0x00, 8, 0); // name pointer (writer-owned)
    put_n(e.header, 0x18, 8, 0);
    put_n(e.header, 0x20, 8, 0);                   // children / scripts pointers
    put_n(e.header, 0x28, 4, e.children.size());
    put_n(e.header, 0x2C, 4, e.scripts.size());
    put_n(e.header, 0x38, 4, e.maximum_particles);
    put_n(e.header, 0x3C, 4, e.initial_particles);
    const U material = e.material.size() + 1;
    put_n(e.header, 0x40, 8, 0);
    put_n(e.header, 0x48, 8, material);
    put_n(e.header, 0x50, 8, 1);
    put_n(e.header, 0x58, 8, material);
    put_n(e.header, 0x80, 8, 0);
    put_n(e.header, 0x88, 8, 1);
    put_n(e.header, 0x90, 8, 1);
    put_n(e.header, 0x98, 8, 1);
}

namespace
{
// Child graph checks of efct_pack.py (no cycles, depth <= 128, <= 16384 links). Order is kept.
void check_child_graph(const EfctDefinition &d)
{
    const auto n = d.elements.size();
    std::vector<char> finished(n, 0), active(n, 0);
    struct Item
    {
        std::size_t node;
        bool leaving;
        std::size_t depth;
    };
    for (std::size_t root = 0; root < n; ++root)
    {
        std::vector<Item> stack{{root, false, 0}};
        while (!stack.empty())
        {
            const auto item = stack.back();
            stack.pop_back();
            if (item.leaving)
            {
                active[item.node] = 0;
                finished[item.node] = 1;
                continue;
            }
            if (active[item.node])
                throw Error("Cyclic EFCT child composition");
            if (finished[item.node])
                continue;
            active[item.node] = 1;
            stack.push_back({item.node, true, item.depth});
            const auto &children = d.elements[item.node].children;
            for (auto it = children.rbegin(); it != children.rend(); ++it)
            {
                if (it->index >= n)
                    throw Error("EFCT count exceeds bounded profile");
                stack.push_back({it->index, false, item.depth + 1});
            }
        }
    }
}
std::vector<std::string> first_use_dictionary(const EfctDefinition &d, std::map<std::string, std::uint16_t> &symbols);
}
bool order_for_registration(EfctDefinition &d, std::set<std::string> &registered)
{
    check_child_graph(d);
    bool loads = true;
    std::set<std::string> own;
    for (const auto &e : d.elements)
    {
        // The first definition of a name wins: a registered element is skipped with its links.
        if (registered.contains(e.name) || own.contains(e.name))
            continue;
        for (const auto &link : e.children)
        {
            const auto &child = d.elements[link.index].name;
            loads = loads && (registered.contains(child) || own.contains(child));
        }
        own.insert(e.name);
    }
    if (!loads)
    {
        const auto n = d.elements.size();
        std::vector<std::uint32_t> order, index(n, UINT32_MAX);
        for (std::size_t root = 0; root < n; ++root)
        {
            std::vector<std::pair<std::size_t, std::size_t>> stack; // element, next link
            if (index[root] == UINT32_MAX)
                stack.emplace_back(root, 0);
            while (!stack.empty())
            {
                const auto at = stack.back().first;
                const auto &children = d.elements[at].children;
                if (stack.back().second < children.size())
                {
                    const std::size_t child = children[stack.back().second++].index;
                    if (index[child] == UINT32_MAX)
                        stack.emplace_back(child, 0);
                    continue;
                }
                index[at] = static_cast<std::uint32_t>(order.size());
                order.push_back(static_cast<std::uint32_t>(at));
                stack.pop_back();
            }
        }
        std::vector<EfctElement> elements;
        elements.reserve(n);
        for (const auto at : order)
            elements.push_back(std::move(d.elements[at]));
        for (auto &e : elements)
            for (auto &link : e.children)
                link.index = index[link.index];
        d.elements = std::move(elements);
    }
    registered.merge(own);
    return !loads;
}
void normalize_for_pack(EfctDefinition &d)
{
    check_child_graph(d);
    std::map<std::string, std::uint16_t> symbols;
    (void)first_use_dictionary(d, symbols);
    for (auto &e : d.elements)
        for (auto &g : e.groups)
            for (auto &op : g)
            {
                op.dictionary_index = symbols.at(op.name);
                if (op.prefix.size() >= 2)
                    put_n(op.prefix, 0, 2, op.dictionary_index);
            }
}

// ---- diagnostics --------------------------------------------------------------------------
namespace
{
// The game reads an operator by the sizes of its class, so a record of another size reads past its end.
bool damaged(const EfctOperator &op, int group, const Schema *schema)
{
    if (op.prefix.size() != prefix_size(group) || get_n(op.prefix, 2, 2) != op.payload.size() ||
        get_n(op.prefix, 8, 2) != op.prefix.size())
        return true;
    // Effects that are kept as whole particle files leave the total size out (0).
    if (const auto total = get_n(op.prefix, 10, 2); total && total != aligned_total(op.prefix.size(), op.payload.size()))
        return true;
    const auto *known = schema ? schema->find(op.name, group) : nullptr;
    return known && known->default_payload.size() != op.payload.size();
}
std::string damaged_text(const EfctOperator &op)
{
    return op.name + ": the operator is damaged and cannot be saved";
}
}
std::vector<Issue> validate(const EfctDefinition &d)
{
    std::vector<Issue> out;
    const Schema *schema = nullptr;
    try
    {
        schema = &Schema::get();
    }
    catch (const std::exception &e)
    {
        out.push_back({2, -1, -1, -1, std::string("The operator settings are missing. Install RUT again. ") + e.what()});
    }
    if (d.name.empty())
        out.push_back({2, -1, -1, -1, "The effect has no name"});
    if (d.elements.empty())
        out.push_back({2, -1, -1, -1, "The effect has no elements"});
    if (!d.guid)
        out.push_back({2, -1, -1, -1, "The effect has no asset ID. Set one on the Effect tab under Advanced"});
    std::set<std::string> names;
    for (std::size_t i = 0; i < d.elements.size(); ++i)
    {
        const auto &e = d.elements[i];
        const int ei = int(i);
        if (e.name.empty())
            out.push_back({2, ei, -1, -1, "The element has no name"});
        else if (!names.insert(lower(e.name)).second)
            out.push_back({1, ei, -1, -1, "2 elements are named '" + e.name + "'. Give each its own name"});
        if (e.header.size() != 0x140)
            out.push_back({2, ei, -1, -1, "The element is damaged and cannot be saved"});
        const auto maximum = e.maximum_particles, initial = e.initial_particles;
        if (!maximum)
            out.push_back({1, ei, -1, -1, "Max particles is 0. The game uses 1"});
        else if (maximum > 0x7fffffffu)
            out.push_back({1, ei, -1, -1, "Max particles is fewer than 0. The game uses 1"});
        else if (maximum > 5000)
            out.push_back({1, ei, -1, -1, "The game uses at most 5000 particles for each element"});
        if (initial > 0x7fffffffu)
            out.push_back({1, ei, -1, -1, "The particles at the start are fewer than 0. The game uses 0"});
        else if (initial)
            out.push_back({0, ei, -1, -1, "The game starts with these particles already there. The preview does not show them"});
        for (std::size_t c = 0; c < e.children.size(); ++c)
        {
            const auto &child = e.children[c];
            if (child.index >= d.elements.size())
                out.push_back(
                    {2, ei, -1, int(c),
                     "Child link " + std::to_string(c + 1) + " points at an element that does not exist"});
            else if (child.index == i)
                out.push_back(
                    {2, ei, -1, int(c), "Child link " + std::to_string(c + 1) + " points at its own element"});
            if (!std::isfinite(child.time) || child.time < 0)
                out.push_back({2, ei, -1, int(c), "A child link cannot start before 0 seconds"});
        }
        bool renderer = false;
        for (int g = 0; g < 6; ++g)
            for (std::size_t j = 0; j < e.groups[g].size(); ++j)
            {
                const auto &op = e.groups[g][j];
                const int oi = int(j);
                if (g == 2)
                    renderer = true;
                if (schema && !schema->loads_in_engine(op.name, g))
                    out.push_back(
                        {1, ei, g, oi, op.name + " is not in the game as one of the " + kGroupNames[g] + ", so the game skips it"});
                if (damaged(op, g, schema))
                    out.push_back({2, ei, g, oi, damaged_text(op)});
                if (schema && !schema->find(op.name, g))
                    out.push_back({0, ei, g, oi, op.name + ": RUT does not know its settings and keeps it as it is"});
                if (schema)
                    for (const auto &[offset, text] : op.payload_strings)
                        if (!relocated_string_field(schema->find(op.name, g), offset, op.payload.size()))
                            out.push_back({2, ei, g, oi,
                                           damaged_text(op)});
                if (g == 2 && lower(op.name).find("sprite") != std::string::npos && e.material.empty())
                    out.push_back({1, ei, g, oi, op.name + ": the element has no material, so nothing is drawn"});
            }
        if (!renderer)
            out.push_back({0, ei, -1, -1, "The element has no renderer, so it draws nothing itself"});
    }
    try
    {
        check_child_graph(d);
    }
    catch (const std::exception &e)
    {
        if (std::string_view(e.what()).find("Cyclic") != std::string_view::npos)
            out.push_back({2, -1, -1, -1, "The child links form a loop"});
    }
    return out;
}

// ---- undo ---------------------------------------------------------------------------------
namespace
{
std::uint64_t next_number()
{
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}
std::shared_ptr<const History::Entry> entry(const OpenEffect &e, std::uint64_t id = next_number())
{
    return std::make_shared<const History::Entry>(History::Entry{id, e});
}
}
const std::vector<std::shared_ptr<const History::Entry>> &History::now() const
{
    return steps_[at_].effects;
}
void History::reset(std::span<const OpenEffect> open, bool saved)
{
    Step first{"Open", {}, 0};
    for (const auto &e : open)
        first.effects.push_back(entry(e));
    steps_.assign(1, std::move(first));
    at_ = changed_ = 0;
    document_ = next_number();
    saved_.clear();
    if (saved)
        mark_saved(snapshot());
}
void History::push(std::vector<std::shared_ptr<const Entry>> effects, std::string label, std::size_t changed)
{
    steps_.erase(steps_.begin() + std::ptrdiff_t(at_ + 1), steps_.end());
    steps_.push_back({std::move(label), std::move(effects), changed});
    const auto cap = std::size_t((std::max)(1.0, rsr::runtime_setting("efctUndoDepth", 200))); // setting efctUndoDepth
    if (steps_.size() > cap)
        steps_.erase(steps_.begin(), steps_.begin() + std::ptrdiff_t(steps_.size() - cap));
    at_ = steps_.size() - 1;
    changed_ = changed;
}
void History::edit(std::size_t index, const OpenEffect &e, std::string label)
{
    auto effects = now();
    auto &slot = effects.at(index);
    slot = entry(e, slot->id);
    push(std::move(effects), std::move(label), index);
}
void History::add(std::span<const OpenEffect> open, std::string label)
{
    auto effects = now();
    const auto first = effects.size();
    for (const auto &e : open)
        effects.push_back(entry(e));
    push(std::move(effects), std::move(label), first);
}
void History::remove(std::size_t index, std::string label)
{
    auto effects = now();
    if (index >= effects.size())
        throw Error("No such effect");
    effects.erase(effects.begin() + std::ptrdiff_t(index));
    push(std::move(effects), std::move(label), index);
}
bool History::can_undo() const
{
    return at_ > 0;
}
bool History::can_redo() const
{
    return at_ + 1 < steps_.size();
}
bool History::undo()
{
    if (!can_undo())
        return false;
    changed_ = steps_[at_--].changed;
    return true;
}
bool History::redo()
{
    if (!can_redo())
        return false;
    changed_ = steps_[++at_].changed;
    return true;
}
std::string History::undo_label() const
{
    return can_undo() ? steps_[at_].label : std::string();
}
std::string History::redo_label() const
{
    return can_redo() ? steps_[at_ + 1].label : std::string();
}
std::vector<OpenEffect> History::effects() const
{
    std::vector<OpenEffect> out;
    for (const auto &e : now())
        out.push_back(e->effect);
    return out;
}
std::size_t History::changed() const
{
    return changed_;
}
History::Snapshot History::snapshot() const
{
    return {document_, now(), true};
}
void History::mark_saved(const Snapshot &written)
{
    if (written.document != document_)
        return;
    // An effect that was removed is not missing from a save that never covered every effect.
    std::erase_if(saved_, [&](const auto &s) {
        return written.whole || std::ranges::none_of(now(), [&](const auto &e) { return e->id == s.first; });
    });
    for (const auto &e : written.effects)
        saved_[e->id] = e;
}
bool History::unsaved() const
{
    if (now().size() != saved_.size())
        return true;
    for (std::size_t i = 0; i < now().size(); ++i)
        if (unsaved(i))
            return true;
    return false;
}
bool History::unsaved(std::size_t index) const
{
    const auto &e = now().at(index);
    const auto found = saved_.find(e->id);
    return found == saved_.end() || found->second != e;
}

// ---- interchange ----------------------------------------------------------------------------
namespace
{
// efct_interchange_json identity: GUID bytes 8..23 in .NET/uuid little-endian field order.
std::string element_id(const Bytes &header)
{
    Bytes g;
    for (unsigned i : {11u, 10u, 9u, 8u, 13u, 12u, 15u, 14u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u})
        g.push_back(header.at(i));
    return hex(g);
}
void set_element_id(Bytes &header, std::string text)
{
    std::erase_if(text, [](char c) { return c == '-' || c == '{' || c == '}'; });
    const auto raw = unhex(text, 16);
    if (raw.size() != 16)
        throw Error("EFCT element id must be a 128-bit GUID");
    constexpr unsigned order[16] = {11, 10, 9, 8, 13, 12, 15, 14, 16, 17, 18, 19, 20, 21, 22, 23};
    for (unsigned i = 0; i < 16; ++i)
        header.at(order[i]) = raw[i];
}
U json_u64(const Json &v, const char *what)
{
    if (v.IsUint64())
        return v.GetUint64();
    if (v.IsString())
    {
        std::string_view s(v.GetString(), v.GetStringLength());
        const bool sixteen = s.starts_with("0x") || s.starts_with("0X");
        if (sixteen)
            s.remove_prefix(2);
        U r = 0;
        const auto end = s.data() + s.size();
        if (const auto got = std::from_chars(s.data(), end, r, sixteen ? 16 : 10); got.ec == std::errc() && got.ptr == end)
            return r;
    }
    throw Error(std::string("Invalid ") + what);
}
}
std::string to_pack_json(std::span<const EfctDefinition> defs)
{
    std::ostringstream out;
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    out << "{\"schema\":\"resource-efct-pack-v1\",\"source\":\"RUT EFCT editor\",\"effects\":[";
    for (std::size_t di = 0; di < defs.size(); ++di)
    {
        const auto &d = defs[di];
        if (di)
            out << ',';
        out << "{\"guid\":" << json_string("0x" + hex64(d.guid)) << ",\"name\":" << json_string(d.name)
            << ",\"elements\":[";
        for (std::size_t i = 0; i < d.elements.size(); ++i)
        {
            const auto &e = d.elements[i];
            if (i)
                out << ',';
            if (e.header.size() != 0x140)
                throw Error("EFCT element header must be 320 bytes");
            out << "{\"name\":" << json_string(e.name) << ",\"id\":" << json_string(element_id(e.header))
                << ",\"material\":" << json_string(e.material)
                << ",\"fallback\":" << json_string(e.fallback) << ",\"maximumParticles\":" << e.maximum_particles
                << ",\"initialParticles\":" << e.initial_particles << ",\"headerHex\":" << json_string(hex(e.header)) << ",\"children\":[";
            for (std::size_t j = 0; j < e.children.size(); ++j)
            {
                if (j)
                    out << ',';
                const auto &c = e.children[j];
                out << "{\"time\":" << c.time << ",\"flags\":" << c.flags << ",\"index\":" << c.index << '}';
            }
            out << ']';
            if (!e.scripts.empty())
            {
                out << ",\"scripts\":[";
                for (std::size_t j = 0; j < e.scripts.size(); ++j)
                    out << (j ? "," : "") << json_string(e.scripts[j]);
                out << ']';
            }
            for (int g = 0; g < 6; ++g)
            {
                out << ",\"" << kGroupKeys[g] << "\":[";
                for (std::size_t j = 0; j < e.groups[g].size(); ++j)
                {
                    const auto &op = e.groups[g][j];
                    if (j)
                        out << ',';
                    out << "{\"name\":" << json_string(op.name) << ",\"prefixHex\":" << json_string(hex(op.prefix))
                        << ",\"payloadHex\":" << json_string(hex(op.payload))
                        << ",\"sourceRelocations\":[],\"payloadStrings\":[";
                    for (std::size_t k = 0; k < op.payload_strings.size(); ++k)
                    {
                        if (k)
                            out << ',';
                        out << "{\"offset\":" << op.payload_strings[k].first
                            << ",\"value\":" << json_string(op.payload_strings[k].second) << '}';
                    }
                    out << "]}";
                }
                out << ']';
            }
            out << '}';
        }
        out << "]}";
    }
    out << "],\"unsupportedFeatures\":[],\"inGameValidated\":false}";
    return out.str();
}
std::vector<EfctDefinition> from_pack_json(std::string_view json)
{
    const auto doc = parse_json(json);
    if (str(doc, "schema") != "resource-efct-pack-v1")
        throw Error("Unknown EFCT packing schema");
    if (const auto *missing = member(doc, "unsupportedFeatures"); missing && missing->IsArray() && !missing->Empty())
    {
        std::string names;
        for (const auto &feature : missing->GetArray())
            if (feature.IsString())
                names += (names.empty() ? ": " : ", ") + std::string(feature.GetString(), feature.GetStringLength());
        throw Error("The effect was exported with features Season 3 does not support" + names);
    }
    const auto *effects = member(doc, "effects");
    if (!effects || !effects->IsArray())
        throw Error("EFCT pack document has no effects array");
    std::vector<EfctDefinition> result;
    for (const auto &effect : effects->GetArray())
    {
        EfctDefinition d;
        d.name = str(effect, "name");
        if (auto g = member(effect, "guid"))
            d.guid = json_u64(*g, "EFCT guid");
        const auto *elements = member(effect, "elements");
        if (!elements || !elements->IsArray())
            throw Error("EFCT effect has no elements array");
        for (const auto &element : elements->GetArray())
        {
            EfctElement e;
            try
            {
                e.name = str(element, "name");
                e.material = str(element, "material");
                e.fallback = str(element, "fallback");
                e.header = unhex(str(element, "headerHex"), 320);
                if (e.header.size() != 320)
                    throw Error("EFCT element header must be 320 bytes");
                if (auto id = member(element, "id"); id && id->IsString())
                    set_element_id(e.header, id->GetString());
                if (auto m = member(element, "maximumParticles"))
                {
                    // Older files hold both counts in 1 number, the start count in its high half.
                    const auto counts = json_u64(*m, "maximumParticles");
                    e.maximum_particles = static_cast<std::uint32_t>(counts);
                    e.initial_particles = static_cast<std::uint32_t>(counts >> 32);
                }
                if (auto m = member(element, "initialParticles"))
                {
                    const auto count = json_u64(*m, "initialParticles");
                    if (count > 0xffffffffu) // a negative count is written as its 32 bits; the game starts with 0 then
                        throw Error("initialParticles does not fit in 32 bits");
                    e.initial_particles = static_cast<std::uint32_t>(count);
                }
                if (auto children = member(element, "children"); children && children->IsArray())
                    for (const auto &c : children->GetArray())
                    {
                        EfctChild child;
                        if (auto t = member(c, "time"))
                        {
                            if (!t->IsNumber())
                                throw Error("EFCT child time must be a number");
                            child.time = static_cast<float>(t->GetDouble());
                        }
                        if (auto f = member(c, "flags"))
                        {
                            if (!f->IsUint())
                                throw Error("EFCT child flags must be an unsigned integer");
                            child.flags = f->GetUint();
                        }
                        child.index = required_uint(c, "index");
                        e.children.push_back(child);
                    }
                if (auto scripts = member(element, "scripts"); scripts && scripts->IsArray())
                    for (const auto &script : scripts->GetArray())
                    {
                        if (!script.IsString())
                            throw Error("EFCT scripts must be names");
                        e.scripts.emplace_back(script.GetString(), script.GetStringLength());
                    }
                for (int g = 0; g < 6; ++g)
                {
                    const auto *ops = member(element, kGroupKeys[g]);
                    if (!ops || !ops->IsArray())
                        continue;
                    for (const auto &o : ops->GetArray())
                    {
                        EfctOperator op;
                        op.name = str(o, "name");
                        op.prefix = unhex(str(o, "prefixHex"), 65535);
                        op.payload = unhex(str(o, "payloadHex"), 65535);
                        if (op.prefix.size() < 16)
                            throw Error("EFCT operator prefix is truncated");
                        op.dictionary_index = static_cast<std::uint16_t>(get_n(op.prefix, 0, 2));
                        op.payload_bytes = static_cast<std::uint16_t>(get_n(op.prefix, 2, 2));
                        op.payload_offset = static_cast<std::uint16_t>(get_n(op.prefix, 8, 2));
                        op.total_bytes = static_cast<std::uint16_t>(get_n(op.prefix, 10, 2));
                        if (auto r = member(o, "sourceRelocations"); r && r->IsArray() && !r->Empty())
                            throw Error("Nested EFCT relocations require a typed relocation mapping (" + op.name + ")");
                        if (auto s = member(o, "payloadStrings"); s && s->IsArray())
                            for (const auto &entry : s->GetArray())
                                op.payload_strings.emplace_back(required_uint(entry, "offset"), str(entry, "value"));
                        e.groups[g].push_back(std::move(op));
                    }
                }
            }
            catch (const std::exception &x)
            {
                throw Error(d.name + ", element " + std::to_string(d.elements.size() + 1) + " " + e.name + ": " + x.what());
            }
            d.elements.push_back(std::move(e));
        }
        result.push_back(std::move(d));
    }
    return result;
}

// ---- encoder (layout of shipped S3 effects.rpak; see rsr/efct_edit.hpp) -----------------------
namespace
{
std::vector<std::string> first_use_dictionary(const EfctDefinition &d, std::map<std::string, std::uint16_t> &symbols)
{
    std::vector<std::string> names;
    symbols.clear();
    for (const auto &e : d.elements)
        for (const auto &g : e.groups)
            for (const auto &op : g)
            {
                if (op.name.empty())
                    throw Error("EFCT operator without class name");
                if (symbols.contains(op.name))
                    continue;
                if (names.size() >= 65535)
                    throw Error("EFCT dictionary exceeds profile");
                symbols.emplace(op.name, static_cast<std::uint16_t>(names.size()));
                names.push_back(op.name);
            }
    return names;
}
Bytes efct_text(std::string_view v)
{
    if (v.find('\0') != std::string_view::npos)
        throw Error("Invalid EFCT text");
    Bytes b(v.begin(), v.end());
    b.push_back(0);
    return b;
}
}
EncodedEfct encode_efct_asset(const EfctDefinition &d)
{
    const auto n = d.elements.size();
    if (n < 1 || n > (std::numeric_limits<std::uint32_t>::max)())
        throw Error("EFCT element count outside the 32-bit child index (" + d.name + ")");
    check_child_graph(d);
    std::map<std::string, std::uint16_t> symbols;
    const auto dictionary = first_use_dictionary(d, symbols);
    EncodedEfct out;
    auto &b = out.data;
    auto alloc = [&](std::size_t size, std::size_t alignment, const char *kind) -> std::uint32_t {
        b.resize((b.size() + alignment - 1) / alignment * alignment, 0);
        const auto at = b.size();
        if (at + size > 0x7fffffffULL)
            throw Error("EFCT asset exceeds 2 GiB");
        b.resize(at + size, 0);
        out.allocations.push_back({static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(size), kind});
        return static_cast<std::uint32_t>(at);
    };
    auto pointer = [&](std::uint32_t field, std::uint32_t target) {
        put_n(b, field, 4, 0);
        put_n(b, field + 4, 4, target);
        out.pointers.push_back(field);
    };
    auto string = [&](std::string_view v, std::size_t alignment, const char *kind) {
        const auto t = efct_text(v);
        const auto at = alloc(t.size(), alignment, kind);
        std::copy(t.begin(), t.end(), b.begin() + at);
        return at;
    };
    const auto block = alloc(40, 16, "data block");
    const auto name = string(d.name, 1, "effect name");
    pointer(block, name);
    const auto empty =
        static_cast<std::uint32_t>(name + d.name.size()); // shipped: "" strings share the effect name's NUL
    auto text_at = [&](std::string_view v, std::size_t alignment, const char *kind) {
        return v.empty() ? empty : string(v, alignment, kind);
    };
    if (!dictionary.empty())
    {
        const auto table = alloc(8 * dictionary.size(), 8, "dictionary table");
        pointer(block + 24, table);
        for (std::size_t i = 0; i < dictionary.size(); ++i)
            pointer(static_cast<std::uint32_t>(table + 8 * i), string(dictionary[i], 1, "dictionary string"));
    }
    put_n(b, block + 32, 8, dictionary.size());
    std::vector<std::uint32_t> names(n);
    for (std::size_t i = 0; i < n; ++i)
        names[i] = text_at(d.elements[i].name, 8, "element name");
    const auto base = alloc(416 * n, 8, "elements");
    pointer(block + 8, base);
    put_n(b, block + 16, 8, n);
    auto element = [&](std::size_t i) {
        return static_cast<std::uint32_t>(base + 416 * i);
    };
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &e = d.elements[i];
        const auto at = element(i);
        if (e.header.size() != 0x140)
            throw Error("EFCT element header must be 320 bytes");
        std::copy(e.header.begin(), e.header.end(), b.begin() + at);
        // Writer-owned fields: name, children/scripts pointers and counts, string blocks.
        for (auto [from, size] :
             {std::pair<std::uint32_t, std::uint32_t>{0x00, 8}, {0x18, 0x18}, {0x40, 0x20}, {0x80, 0x20}})
            std::fill_n(b.begin() + at + from, size, std::uint8_t(0));
        pointer(at, names[i]);
        // The game clamps both numbers when it loads the effect: stock effects have 0 and less.
        put_n(b, at + 0x38, 4, e.maximum_particles);
        put_n(b, at + 0x3C, 4, e.initial_particles);
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &e = d.elements[i];
        const auto at = element(i);
        auto block_string = [&](std::uint32_t field, std::string_view v, const char *kind) {
            const U size = v.size() + 1;
            pointer(field, text_at(v, 8, kind));
            put_n(b, field + 8, 8, size);
            put_n(b, field + 16, 8, 1);
            put_n(b, field + 24, 8, size);
        };
        block_string(at + 0x40, e.material, "material");
        block_string(at + 0x80, e.fallback, "fallback");
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &children = d.elements[i].children;
        if (children.empty())
            continue;
        if (children.size() > (std::numeric_limits<std::uint32_t>::max)())
            throw Error("EFCT child count exceeds its 32-bit field");
        const auto at = element(i), table = alloc(12 * children.size(), 8, "child table");
        pointer(at + 0x18, table);
        put_n(b, at + 0x28, 4, children.size());
        for (std::size_t j = 0; j < children.size(); ++j)
        {
            const auto &c = children[j];
            if (!std::isfinite(c.time) || c.time < 0)
                throw Error("Invalid EFCT child delay");
            if (c.index >= n)
                throw Error("EFCT child index outside element list");
            put_n(b, table + j * 12, 4, std::bit_cast<std::uint32_t>(c.time));
            put_n(b, table + j * 12 + 4, 4, c.flags);
            put_n(b, table + j * 12 + 8, 4, c.index);
        }
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &scripts = d.elements[i].scripts;
        if (scripts.empty())
            continue;
        const auto at = element(i), table = alloc(8 * scripts.size(), 8, "script table");
        pointer(at + 0x20, table);
        put_n(b, at + 0x2C, 4, scripts.size());
        for (std::size_t j = 0; j < scripts.size(); ++j)
        {
            if (scripts[j].size() >= 0x104) // the game copies each name into a field of this size
                throw Error("EFCT element '" + d.elements[i].name + "' has a script name longer than 259 letters");
            pointer(static_cast<std::uint32_t>(table + 8 * j), string(scripts[j], 1, "script name"));
        }
    }
    std::vector<std::array<std::uint32_t, 6>> tables(n);
    for (std::size_t i = 0; i < n; ++i)
        for (int g = 0; g < 6; ++g)
        {
            const auto &ops = d.elements[i].groups[g];
            if (ops.empty())
                continue;
            tables[i][g] = alloc(8 * ops.size(), 8, "operator table");
            pointer(element(i) + 0x140 + g * 16, tables[i][g]);
            put_n(b, element(i) + 0x148 + g * 16, 8, ops.size());
        }
    struct Decal
    {
        std::uint32_t field;
        const std::string *value;
    };
    std::vector<Decal> decals;
    for (std::size_t i = 0; i < n; ++i)
        for (int g = 0; g < 6; ++g)
        {
            const auto &ops = d.elements[i].groups[g];
            for (std::size_t j = 0; j < ops.size(); ++j)
            {
                const auto &op = ops[j];
                const auto &prefix = op.prefix;
                const auto &payload = op.payload;
                if (damaged(op, g, &Schema::get(g_root)))
                    throw Error(d.elements[i].name + ", " + damaged_text(op));
                const auto total = aligned_total(prefix.size(), payload.size());
                if (prefix.size() + payload.size() + 15 > 65535)
                    throw Error("EFCT operator record exceeds 65535 bytes (" + op.name + ")");
                const auto at = alloc(total, 8, "record");
                pointer(static_cast<std::uint32_t>(tables[i][g] + 8 * j), at);
                std::copy(prefix.begin(), prefix.end(), b.begin() + at);
                std::copy(payload.begin(), payload.end(), b.begin() + at + prefix.size());
                put_n(b, at, 2, symbols.at(op.name));
                put_n(b, at + 2, 2, payload.size());
                put_n(b, at + 8, 2, prefix.size());
                put_n(b, at + 10, 2, get_n(prefix, 10, 2) ? total : 0);
                const auto *profile =
                    op.payload_strings.empty() ? nullptr : Schema::get(g_root).find(op.name, g);
                std::vector<std::pair<std::uint32_t, const std::string *>> strings;
                for (const auto &[offset, value] : op.payload_strings)
                    strings.emplace_back(offset, &value);
                std::sort(strings.begin(), strings.end(),
                          [](const auto &x, const auto &y) { return x.first < y.first; });
                for (std::size_t k = 0; k < strings.size(); ++k)
                {
                    const auto offset = strings[k].first;
                    if (!relocated_string_field(profile, offset, payload.size()) ||
                        (k && strings[k - 1].first == offset))
                        throw Error("Unsupported nested EFCT string field (" + op.name + ")");
                    const auto field = static_cast<std::uint32_t>(at + prefix.size() + offset);
                    // Size, 1 and size again as in the strings of an element, or only the size: kept as the effect has it.
                    const U size = strings[k].second->size() + 1, one = get_n(payload, offset + 16, 8) == 1;
                    put_n(b, field + 8, 8, size);
                    put_n(b, field + 16, 8, one);
                    put_n(b, field + 24, 8, one ? size : 0);
                    decals.push_back({field, strings[k].second});
                }
            }
        }
    for (const auto &dc : decals)
        pointer(dc.field, text_at(*dc.value, 8, "decal string"));
    b.resize((b.size() + 15) & ~std::size_t(15), 0);
    std::sort(out.pointers.begin(), out.pointers.end());
    return out;
}
bool efct_page_fits(std::size_t page_bytes, const EncodedEfct &e)
{
    return page_bytes == 0 || ((page_bytes + 15) & ~std::size_t(15)) + e.data.size() <= kEfctDataPageLimit;
}
std::uint32_t place_efct_asset(const EncodedEfct &e, std::uint32_t page, Bytes &bytes,
                               std::vector<std::uint32_t> &fields)
{
    bytes.resize((bytes.size() + 15) & ~std::size_t(15), 0);
    if (bytes.size() + e.data.size() > 0x7fffffffULL)
        throw Error("EFCT page exceeds 2 GiB");
    const auto base = static_cast<std::uint32_t>(bytes.size());
    bytes.insert(bytes.end(), e.data.begin(), e.data.end());
    for (auto f : e.pointers)
    {
        put_n(bytes, base + f, 4, page);
        put_n(bytes, base + f + 4, 4, get_n(bytes, base + f + 4, 4) + base);
        fields.push_back(base + f);
    }
    return base;
}
Bytes efct_head(std::uint32_t page, std::uint32_t offset)
{
    Bytes h(16, 0);
    put_n(h, 0, 4, page);
    put_n(h, 4, 4, offset);
    put_n(h, 8, 8, 1);
    return h;
}

// ---- standalone RPak8 writer ----------------------------------------------------------------------
void check_asset_ids(std::span<const EfctDefinition> effects)
{
    std::map<std::uint64_t, const EfctDefinition *> seen;
    for (const auto &d : effects)
    {
        if (!d.guid)
            throw Error(d.name + " has no asset ID. Set one on the Effect tab under Advanced");
        if (const auto [at, added] = seen.emplace(d.guid, &d); !added)
            throw Error(at->second->name + " and " + d.name + " have the same asset ID 0x" + hex64(d.guid) +
                        ". Set another one on the Effect tab under Advanced");
    }
}
Bytes write_rpak(std::span<const EfctDefinition> effects)
{
    if (effects.empty() || effects.size() > 65535)
        throw Error("EFCT effect count outside profile");
    check_asset_ids(effects);
    struct Page
    {
        std::uint32_t segment, align;
        Bytes bytes;
    };
    std::vector<Page> pages;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pointers;
    std::vector<Bytes> assets;
    std::set<std::string> registered;
    for (std::size_t first = 0; first < effects.size(); first += kEfctHeadsPerPage)
    {
        const auto count = std::min(kEfctHeadsPerPage, effects.size() - first);
        const auto head_page = static_cast<std::uint32_t>(pages.size());
        pages.push_back({0, 8, Bytes(16 * count, 0)});
        std::uint32_t data_page = UINT32_MAX;
        for (std::size_t k = 0; k < count; ++k)
        {
            const auto &effect = effects[first + k];
            auto ordered = effect;
            order_for_registration(ordered, registered);
            const auto encoded = encode_efct_asset(ordered);
            if (data_page == UINT32_MAX || !efct_page_fits(pages[data_page].bytes.size(), encoded))
            {
                data_page = static_cast<std::uint32_t>(pages.size());
                pages.push_back({1, 16, {}});
            }
            std::vector<std::uint32_t> fields;
            const auto at = place_efct_asset(encoded, data_page, pages[data_page].bytes, fields);
            for (auto f : fields)
                pointers.emplace_back(data_page, f);
            const auto head = efct_head(data_page, at);
            std::copy(head.begin(), head.end(), pages[head_page].bytes.begin() + 16 * k);
            pointers.emplace_back(head_page, static_cast<std::uint32_t>(16 * k));
            Bytes asset(80, 0);
            put_n(asset, 0, 8, effect.guid);
            put_n(asset, 16, 4, head_page);
            put_n(asset, 20, 4, 16 * k);
            put_n(asset, 24, 4, 0xffffffffu);
            put_n(asset, 32, 8, ~U(0));
            put_n(asset, 40, 8, ~U(0));
            put_n(asset, 48, 2, std::max(head_page, data_page) + 1);
            put_n(asset, 50, 2, 1);
            put_n(asset, 68, 4, 16);
            asset[72] = 2;
            std::memcpy(asset.data() + 76, "efct", 4);
            assets.push_back(std::move(asset));
        }
        pages[data_page].bytes.resize((pages[data_page].bytes.size() + 15) & ~std::size_t(15), 0);
    }
    if (pages.size() > 0xffff)
        throw Error("EFCT page count exceeds 65535");
    std::sort(pointers.begin(), pointers.end());
    U segment_size[2]{};
    for (const auto &p : pages)
    {
        auto &s = segment_size[p.segment];
        s = (s + p.align - 1) / p.align * p.align + p.bytes.size();
    }
    Bytes metadata;
    auto add = [&](U v, std::size_t n) {
        const auto at = metadata.size();
        metadata.resize(at + n);
        put_n(metadata, at, n, v);
    };
    add(0x40, 4);
    add(8, 4);
    add(segment_size[0], 8);
    add(0x43, 4);
    add(16, 4);
    add(segment_size[1], 8);
    for (const auto &p : pages)
    {
        add(p.segment, 4);
        add(p.align, 4);
        add(p.bytes.size(), 4);
    }
    for (const auto &[page, offset] : pointers)
    {
        add(page, 4);
        add(offset, 4);
    }
    for (const auto &a : assets)
        metadata.insert(metadata.end(), a.begin(), a.end());
    U size = 128 + metadata.size();
    for (const auto &p : pages)
        size += p.bytes.size();
    Bytes out(128, 0);
    out.reserve(static_cast<std::size_t>(size));
    put_n(out, 0, 4, 0x6b615052);
    put_n(out, 4, 2, 8);
    put_n(out, 8, 8, package_time_now());
    put_n(out, 24, 8, size);
    put_n(out, 48, 8, size);
    put_n(out, 76, 2, 2);
    put_n(out, 78, 2, pages.size());
    put_n(out, 84, 4, pointers.size());
    put_n(out, 88, 4, assets.size());
    out.insert(out.end(), metadata.begin(), metadata.end());
    for (const auto &p : pages)
        out.insert(out.end(), p.bytes.begin(), p.bytes.end());
    return out;
}
void save_rpak(std::span<const EfctDefinition> defs, const std::filesystem::path &path)
{
    const auto bytes = write_rpak(defs);
    replace_file(path, bytes);
}

// ---- templates ------------------------------------------------------------------------------
std::vector<Template> templates(const std::filesystem::path &requested)
{
    const auto root = find_root(requested.empty() && !g_root.empty() ? g_root : requested);
    const auto dir = root / "modules/RePort/porting/efct_templates";
    std::vector<Template> out;
    if (!std::filesystem::is_directory(dir))
        return out;
    for (const auto &entry : std::filesystem::directory_iterator(dir))
    {
        if (!entry.is_regular_file() || lower(path_text(entry.path().extension())) != ".json")
            continue;
        try
        {
            const auto doc = parse_json(read_text(entry.path()));
            const auto *t = member(doc, "template");
            if (!t || str(doc, "schema") != "resource-efct-pack-v1" || !member(doc, "effects"))
                continue;
            Template item{str(*t, "id", path_text(entry.path().stem())), str(*t, "title"), str(*t, "description"),
                          entry.path()};
            if (item.title.empty())
                item.title = item.id;
            item.summary = str(*t, "summary");
            if (const auto *order = member(*t, "order"))
                item.order = int(json_u64(*order, "template order"));
            const auto defs = from_pack_json(read_text(entry.path()));
            item.empty = std::all_of(defs.begin(), defs.end(), [](const auto &def) {
                return std::all_of(def.elements.begin(), def.elements.end(), [](const auto &el) {
                    return std::all_of(el.groups.begin(), el.groups.end(), [](const auto &g) { return g.empty(); });
                });
            });
            out.push_back(std::move(item));
        }
        catch (const std::exception &)
        {
            continue;
        }
    }
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return std::tie(a.order, a.id) < std::tie(b.order, b.id); });
    return out;
}
std::vector<EfctDefinition> instantiate_all(const Template &t, std::string name)
{
    if (name.empty() || name.find('\0') != std::string::npos)
        throw Error("EFCT name must be a nonempty NUL-free string");
    std::replace(name.begin(), name.end(), '\\', '/');
    auto defs = from_pack_json(read_text(t.file));
    if (defs.empty())
        throw Error("Template " + t.id + " holds no effects");
    const std::string old = defs.front().name;
    for (auto &d : defs)
    {
        d.name = name_under(d.name, old, name);
        d.guid = effect_guid(d.name);
        for (auto &e : d.elements)
            rename_element(e, name_under(e.name, old, name));
    }
    return defs;
}
EfctDefinition instantiate(const Template &t, std::string name)
{
    return std::move(instantiate_all(t, std::move(name)).front());
}

// ---- CLI ------------------------------------------------------------------------------------
int run_cli(std::span<const std::wstring> wargs)
{
    std::vector<std::string> args;
    for (const auto &a : wargs)
        args.push_back(utf8(a));
    if (args.empty())
        throw Error("Missing EFCT editor command");
    const auto command = args[0];
    std::vector<std::string> positional;
    std::map<std::string, std::string> options;
    bool force = false;
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        const auto &a = args[i];
        if (a == "--force")
        {
            force = true;
            continue;
        }
        if (a.starts_with("--"))
        {
            if (i + 1 >= args.size())
                throw Error("Missing value after " + a);
            options[a] = args[++i];
            continue;
        }
        positional.push_back(a);
    }
    auto destination = [&](const std::string &text) {
        const auto p = path_utf8(text);
        if (std::filesystem::exists(p) && !force)
            throw Error("Destination already exists (pass --force to replace): " + text);
        return p;
    };
    auto save = [&](const std::vector<EfctDefinition> &defs, const std::filesystem::path &out) {
        const auto ext = lower(path_text(out.extension()));
        if (ext == ".json")
        {
            const auto text = to_pack_json(defs);
            replace_file(out, std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
            return text.size();
        }
        const auto bytes = write_rpak(defs);
        replace_file(out, bytes);
        return bytes.size();
    };
    auto receipt = [&](std::string_view schema, const std::filesystem::path &out, std::size_t bytes,
                       const std::vector<EfctDefinition> &defs) {
        std::size_t errors = 0, warnings = 0;
        for (const auto &d : defs)
            for (const auto &i : validate(d))
            {
                errors += i.severity == 2;
                warnings += i.severity == 1;
            }
        std::cout << "{\"schema\":" << json_string(schema) << ",\"output\":" << json_string(path_text(out))
                  << ",\"bytes\":" << bytes << ",\"effects\":[";
        for (std::size_t i = 0; i < defs.size(); ++i)
        {
            if (i)
                std::cout << ',';
            std::cout << "{\"name\":" << json_string(defs[i].name)
                      << ",\"guid\":" << json_string("0x" + hex64(defs[i].guid))
                      << ",\"elements\":" << defs[i].elements.size() << '}';
        }
        std::cout << "],\"validationErrors\":" << errors << ",\"validationWarnings\":" << warnings
                  << ",\"inGameValidated\":false}\n";
    };
    if (command == "efct-templates")
    {
        const auto list = templates();
        std::cout << "{\"schema\":\"resource-efct-templates-v1\",\"templates\":[";
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            if (i)
                std::cout << ',';
            std::cout << "{\"id\":" << json_string(list[i].id) << ",\"title\":" << json_string(list[i].title)
                      << ",\"description\":" << json_string(list[i].description)
                      << ",\"file\":" << json_string(path_text(list[i].file)) << '}';
        }
        std::cout << "]}\n";
        return 0;
    }
    if (command == "efct-new")
    {
        if (!options.contains("--template") || !options.contains("--name") || !options.contains("--out"))
            throw Error("usage: efct-new --template ID --name NAME --out FILE.rpak|FILE.json [--force]");
        const auto list = templates();
        auto it = std::find_if(list.begin(), list.end(), [&](const auto &t) { return t.id == options["--template"]; });
        if (it == list.end())
            throw Error("Unknown EFCT template " + options["--template"] + " (see efct-templates)");
        const auto defs = instantiate_all(*it, options["--name"]);
        const auto out = destination(options["--out"]);
        receipt("resource-efct-new-receipt-v1", out, save(defs, out), defs);
        return 0;
    }
    if (command == "efct-pack")
    {
        if (positional.size() != 2)
            throw Error("usage: efct-pack IN.json OUT.rpak [--force]");
        const auto text = read_text(path_utf8(positional[0]));
        const auto defs = from_pack_json(text);
        const auto out = destination(positional[1]);
        const auto bytes = write_rpak(defs);
        replace_file(out, bytes);
        receipt("resource-efct-pack-receipt-v1", out, bytes.size(), defs);
        return 0;
    }
    if (command == "efct-unpack")
    {
        if (positional.size() != 2)
            throw Error("usage: efct-unpack IN.rpak [--asset NAME|GUID] OUT.json [--force]");
        const auto package = open_rpak(path_utf8(positional[0]));
        const auto wanted = options.contains("--asset") ? lower(options["--asset"]) : std::string();
        std::vector<EfctDefinition> defs;
        std::unordered_set<std::uint64_t> files; // the effects of a file have its ID: the file is taken once, in its own order
        for (const auto &a : package.assets)
        {
            if (a.type != "efct" || (a.part && wanted.empty()) || files.contains(a.guid))
                continue;
            if (!wanted.empty())
            {
                auto n = lower(a.name);
                std::replace(n.begin(), n.end(), '\\', '/');
                auto w = wanted;
                std::replace(w.begin(), w.end(), '\\', '/');
                auto bare = n;
                if (bare.starts_with("effect/"))
                    bare = bare.substr(7);
                if (bare.ends_with(".rpak"))
                    bare.resize(bare.size() - 5);
                if (n != w && bare != w && lower("0x" + hex64(a.guid)) != w && lower(hex64(a.guid)) != w)
                    continue;
            }
            files.insert(a.guid);
            auto file = a;
            file.part = 0;
            defs.push_back(inspect_efct(package, file));
        }
        if (defs.empty())
            throw Error(wanted.empty() ? "Package holds no EFCT assets"
                                       : "EFCT asset not found: " + options["--asset"]);
        const auto out = destination(positional[1]);
        const auto text = to_pack_json(defs);
        replace_file(out, std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
        receipt("resource-efct-unpack-receipt-v1", out, text.size(), defs);
        return 0;
    }
    if (command == "efct-encode-check")
    {
        if (positional.size() != 1)
            throw Error("usage: efct-encode-check PACKAGE.rpak [--patch-all OUT.rpak [--force]]");
        const auto source = path_utf8(positional[0]);
        const auto rc = efct_encode_check(source);
        if (options.contains("--patch-all"))
        { // re-save every EFCT asset into a copy via save_into_rpak
            const auto out = destination(options["--patch-all"]);
            const auto package = open_rpak(source);
            std::vector<EfctDefinition> defs;
            for (const auto &a : package.assets)
                if (a.type == "efct" && !a.part)
                    defs.push_back(inspect_efct(package, a));
            const auto r = save_into_rpak(source, defs, out);
            std::cout << "{\"schema\":\"resource-efct-patch-all-v1\",\"output\":" << json_string(path_text(r.written))
                      << ",\"replaced\":" << r.replaced.size() << ",\"added\":" << r.added.size()
                      << ",\"warnings\":" << r.warnings.size() << "}\n";
        }
        return rc;
    }
    throw Error("Unknown EFCT editor command " + command);
}
}
