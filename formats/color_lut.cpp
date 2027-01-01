#include "formats/color_lut.hpp"
#include "formats/map_environment_lights.hpp"
#include "foundation/private_names.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr::color_lut
{
namespace
{
using Rgb = std::array<double, 3>;

[[noreturn]] void fail(const std::string &why)
{
    throw Error("Color correction: " + why);
}
std::string lower(std::string_view text)
{
    std::string out(text);
    for (auto &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return out;
}

// ---------------------------------------------------------------- transfer functions
// SMPTE ST 2084, the constants of the engine's post shader.
constexpr double m1 = 2610. / 16384, m2 = 2523. / 32, c1 = 3424. / 4096, c2 = 2413. / 128, c3 = 2392. / 128;
double pq_encode(double v)
{
    const double p = std::pow((std::max)(v, 0.), m1);
    return std::pow((c1 + c2 * p) / (1 + c3 * p), m2);
}
double pq_decode(double v)
{
    const double p = std::pow((std::max)(v, 0.), 1 / m2);
    return std::pow((std::max)(p - c1, 0.) / (c2 - c3 * p), 1 / m1);
}
double srgb_encode(double v)
{
    return v <= .0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - .055;
}
double srgb_decode(double v)
{
    return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
}
Rgb each(Rgb v, double (*f)(double))
{
    return {f(v[0]), f(v[1]), f(v[2])};
}
Rgb unit(Rgb v)
{
    for (auto &c : v)
        c = std::clamp(c, 0., 1.);
    return v;
}

// 1 operation of a color-correction profile, same meaning as in universal_map_color_correction_conversion.py.
struct Operation
{
    enum class Kind
    {
        pq_decode,
        srgb_decode,
        affine,
        peak_tone
    } kind{};
    Rgb scale{1, 1, 1}, offset{};
    double threshold{}, shoulder{}, exponent{}, domain_max{};

    Rgb forward(Rgb v) const
    {
        switch (kind)
        {
        case Kind::pq_decode:
            return each(v, color_lut::pq_decode);
        case Kind::srgb_decode:
            return each(v, color_lut::srgb_decode);
        case Kind::affine:
            for (int i = 0; i < 3; ++i)
                v[i] = v[i] * scale[i] + offset[i];
            return v;
        case Kind::peak_tone:
            break;
        }
        const double peak = *std::max_element(v.begin(), v.end());
        return peak < threshold ? v : scaled(v, (1 - shoulder * std::exp2(exponent * (peak - threshold))) / peak);
    }
    Rgb inverse(Rgb v) const
    {
        switch (kind)
        {
        case Kind::pq_decode:
            return each(v, pq_encode);
        case Kind::srgb_decode:
            return each(v, srgb_encode);
        case Kind::affine:
            for (int i = 0; i < 3; ++i)
                v[i] = (v[i] - offset[i]) / scale[i];
            return v;
        case Kind::peak_tone:
            break;
        }
        const double peak = *std::max_element(v.begin(), v.end());
        if (peak < threshold)
            return v;
        const double limit = 1 - shoulder * std::exp2(exponent * (domain_max - threshold));
        const double mapped =
            peak >= limit ? domain_max : threshold + std::log2((1 - peak) / shoulder) / exponent;
        return scaled(v, mapped / peak);
    }
    static Rgb scaled(Rgb v, double by)
    {
        return {v[0] * by, v[1] * by, v[2] * by};
    }
};
struct Transfer
{
    std::uint32_t header{}, alpha{};
    std::vector<Operation> scene, shown; // stored value to exposed linear RGB, and to linear RGB after the tone curve

    static Rgb run(const std::vector<Operation> &operations, Rgb v)
    {
        for (const auto &o : operations)
            v = o.forward(v);
        return v;
    }
    static Rgb undo(const std::vector<Operation> &operations, Rgb v)
    {
        for (auto o = operations.rbegin(); o != operations.rend(); ++o)
            v = o->inverse(v);
        return unit(v);
    }
};
std::vector<Operation> operations(const rapidjson::Value &profile, const char *key)
{
    const auto *rows = map::rb_profile::member(&profile, key);
    if (!rows || !rows->IsArray())
        fail(std::string("the profile lacks ") + key);
    std::vector<Operation> out;
    for (const auto &row : rows->GetArray())
    {
        const auto op = map::rb_profile::text(row, "op");
        const auto number = [&](const char *name) {
            const auto *v = map::rb_profile::member(&row, name);
            if (!v || !v->IsNumber())
                fail(std::string("a profile operation lacks ") + name);
            return v->GetDouble();
        };
        const auto triple = [&](const char *name, double fallback) -> Rgb {
            const auto *v = map::rb_profile::member(&row, name);
            if (!v)
                return {fallback, fallback, fallback};
            if (v->IsNumber())
                return {v->GetDouble(), v->GetDouble(), v->GetDouble()};
            if (!v->IsArray() || v->Size() != 3 || !(*v)[0].IsNumber() || !(*v)[1].IsNumber() || !(*v)[2].IsNumber())
                fail(std::string("a profile operation has an unusable ") + name);
            return {(*v)[0].GetDouble(), (*v)[1].GetDouble(), (*v)[2].GetDouble()};
        };
        Operation o;
        if (op == "st2084-decode")
            o.kind = Operation::Kind::pq_decode;
        else if (op == "srgb-decode")
            o.kind = Operation::Kind::srgb_decode;
        else if (op == "affine")
        {
            o.kind = Operation::Kind::affine;
            o.scale = triple("scale", 1);
            o.offset = triple("offset", 0);
            if (std::any_of(o.scale.begin(), o.scale.end(), [](double v) { return v == 0; }))
                fail("a profile scale of 0 cannot be inverted");
        }
        else if (op == "peak-exponential-tone")
        {
            o.kind = Operation::Kind::peak_tone;
            o.threshold = number("threshold");
            o.shoulder = number("shoulder");
            o.exponent = number("exponent");
            o.domain_max = number("domain_max");
            if (!(o.threshold > 0 && o.threshold < 1 && o.shoulder > 0 && o.exponent < 0 && o.domain_max > o.threshold))
                fail("the profile tone curve is not usable");
        }
        else
            fail("the profile operation " + std::string(op) + " is not supported");
        out.push_back(o);
    }
    return out;
}
const Transfer &transfer()
{
    static const Transfer loaded = [] {
        constexpr const char *name = "color-correction/apex-s3-hdr33-default-mode4.json";
        const auto *root = map::rb_profile_json(name);
        if (!root)
            fail(std::string("the profile ") + name + " is missing or unreadable");
        const auto *storage = map::rb_profile::member(root, "storage");
        if (!storage || map::rb_profile::text(*storage, "format") != "raw-hdr33-r10g10b10a2" ||
            map::rb_profile::text(*storage, "axis_order") != "rgb")
            fail(std::string("the profile ") + name + " describes another file layout");
        Transfer t;
        const auto header = map::rb_profile::text(*storage, "header_hex");
        std::uint32_t big{};
        const auto end = header.data() + header.size();
        const auto read = std::from_chars(header.data(), end, big, 16);
        if (header.size() != 8 || read.ec != std::errc{} || read.ptr != end)
            fail("the profile header_hex needs 8 hex digits");
        t.header = _byteswap_ulong(big);
        if (const auto *alpha = map::rb_profile::member(storage, "alpha_bits"))
            t.alpha = std::uint32_t(map::rb_profile::number(*alpha)) & 3;
        t.scene = operations(*root, "input_to_reference");
        t.shown = operations(*root, "output_to_reference");
        return t;
    }();
    return loaded;
}

// ---------------------------------------------------------------- tables
std::uint32_t word(std::span<const std::uint8_t> bytes, std::size_t at)
{
    return bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16 | std::uint32_t(bytes[at + 3]) << 24;
}
void put(Bytes &out, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(std::uint8_t(v >> (8 * i)));
}
std::uint32_t pack(Rgb v, std::uint32_t alpha)
{
    std::uint32_t out = alpha << 30;
    v = unit(v);
    for (int i = 0; i < 3; ++i)
        out |= std::uint32_t(std::floor(v[i] * 1023 + .5)) << (10 * i);
    return out;
}
Rgb unpack(std::uint32_t v)
{
    return {(v & 1023) / 1023., (v >> 10 & 1023) / 1023., (v >> 20 & 1023) / 1023.};
}
struct Table
{
    unsigned size{};
    std::vector<Rgb> texels; // red fastest
    bool curves{};           // 1 row per input value and channel instead of a cube
    Rgb low{}, high{1, 1, 1};

    Rgb sample(Rgb at) const
    {
        std::array<std::size_t, 3> cell{};
        Rgb t{};
        for (int i = 0; i < 3; ++i)
        {
            const double x = std::clamp((at[i] - low[i]) / (high[i] - low[i]), 0., 1.) * (size - 1);
            cell[i] = (std::min)(std::size_t(x), std::size_t{size} - 2);
            t[i] = x - double(cell[i]);
        }
        Rgb out{};
        if (curves)
        {
            for (int i = 0; i < 3; ++i)
                out[i] = std::lerp(texels[cell[i]][i], texels[cell[i] + 1][i], t[i]);
            return out;
        }
        // Axis by axis, because lerp between 2 equal values is exact: a weighted sum of 8 corners misses white by a
        // rounding error, which the inverse of the tone curve blows up.
        const std::size_t first = cell[0] + size * (cell[1] + size * cell[2]);
        const auto row = [&](std::size_t at, int i) { return std::lerp(texels[at][i], texels[at + 1][i], t[0]); };
        const auto plane = [&](std::size_t at, int i) { return std::lerp(row(at, i), row(at + size, i), t[1]); };
        for (int i = 0; i < 3; ++i)
            out[i] = std::lerp(plane(first, i), plane(first + std::size_t{size} * size, i), t[2]);
        return out;
    }
};
template <class Make> void lattice(unsigned size, Make &&make)
{
    for (unsigned b = 0; b < size; ++b)
        for (unsigned g = 0; g < size; ++g)
            for (unsigned r = 0; r < size; ++r)
                make(Rgb{double(r) / (size - 1), double(g) / (size - 1), double(b) / (size - 1)});
}
void need_hdr(std::span<const std::uint8_t> hdr)
{
    if (hdr.size() != hdr_bytes)
        fail("a .raw_hdr file must be " + std::to_string(hdr_bytes) + " bytes, this one is " +
             std::to_string(hdr.size()) + "; the game stops on any other size");
}
Table hdr_table(std::span<const std::uint8_t> hdr)
{
    need_hdr(hdr);
    Table out{hdr_size, {}};
    out.texels.reserve((hdr_bytes - hdr_header) / 4);
    for (std::size_t at = hdr_header; at < hdr.size(); at += 4)
        out.texels.push_back(unpack(word(hdr, at)));
    return out;
}
Table raw_table(std::span<const std::uint8_t> raw)
{
    if (raw.size() != raw_bytes)
        fail("a .raw file must be " + std::to_string(raw_bytes) + " bytes, this one is " + std::to_string(raw.size()));
    Table out{raw_size, {}};
    out.texels.reserve(raw_bytes / 3);
    for (std::size_t at = 0; at < raw.size(); at += 3)
        out.texels.push_back({raw[at] / 255., raw[at + 1] / 255., raw[at + 2] / 255.});
    return out;
}
// Adobe Cube LUT Specification 1.0, including its size bounds.
Table cube_table(std::span<const std::uint8_t> file)
{
    std::istringstream in(std::string(reinterpret_cast<const char *>(file.data()), file.size()));
    Table out;
    std::string line;
    std::size_t number = 0;
    const auto bad = [&](const std::string &why) { fail(".cube line " + std::to_string(number) + ": " + why); };
    while (std::getline(in, line))
    {
        ++number;
        if (number == 1 && line.starts_with("\xEF\xBB\xBF"))
            line.erase(0, 3);
        const auto first = line.find_first_not_of(" \t\r");
        if (first == line.npos || line[first] == '#')
            continue;
        const auto last = line.find_first_of(" \t\r", first);
        const auto key = line.substr(first, last == line.npos ? line.npos : last - first);
        const auto rest = last == line.npos ? std::string_view{} : std::string_view(line).substr(last);
        if (key == "TITLE")
            continue;
        if (key == "LUT_3D_SIZE" || key == "LUT_1D_SIZE")
        {
            double size{};
            const bool curves = key == "LUT_1D_SIZE";
            if (out.size)
                bad("a second table size");
            if (!map::environment_lights::parse(rest, {&size}) || size != std::floor(size) || size < 2 ||
                size > (curves ? 65536 : 256))
                bad("the table size is not one the format allows");
            out.size = unsigned(size);
            out.curves = curves;
        }
        else if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX")
        {
            auto &v = key == "DOMAIN_MIN" ? out.low : out.high;
            if (!map::environment_lights::parse(rest, {&v[0], &v[1], &v[2]}))
                bad(key + " needs 3 numbers");
        }
        else
        {
            Rgb v{};
            if (!map::environment_lights::parse(line, {&v[0], &v[1], &v[2]}))
                bad("expected 3 numbers, found \"" + key + "\"");
            out.texels.push_back(v);
        }
    }
    if (!out.size)
        fail("the .cube file has no LUT_3D_SIZE or LUT_1D_SIZE");
    const std::size_t rows = out.curves ? out.size : std::size_t{out.size} * out.size * out.size;
    if (out.texels.size() != rows)
        fail("the .cube file needs " + std::to_string(rows) + " rows, it has " + std::to_string(out.texels.size()));
    for (int i = 0; i < 3; ++i)
        if (!(out.high[i] > out.low[i]))
            fail("the .cube DOMAIN_MAX must be above DOMAIN_MIN");
    return out;
}
std::string numbers(std::initializer_list<double> values)
{
    std::string out;
    for (const double v : values)
    {
        char text[64];
        const auto end = std::to_chars(text, text + sizeof(text), v).ptr;
        if (!out.empty())
            out += ' ';
        out.append(text, end);
    }
    return out;
}
} // namespace

void validate(const Grade &grade)
{
    for (int i = 0; i < 3; ++i)
    {
        if (!std::isfinite(grade.slope[i]) || grade.slope[i] < 0)
            fail("gain must be 0 or more");
        if (!std::isfinite(grade.offset[i]))
            fail("offset must be a number");
        if (!std::isfinite(grade.power[i]) || grade.power[i] <= 0)
            fail("power must be above 0");
    }
    if (!std::isfinite(grade.saturation) || grade.saturation < 0)
        fail("saturation must be 0 or more");
}
Bytes neutral()
{
    const auto &t = transfer();
    Bytes out;
    out.reserve(hdr_bytes);
    put(out, t.header);
    lattice(hdr_size, [&](Rgb v) { put(out, pack(v, t.alpha)); });
    return out;
}
Bytes bake(std::span<const std::uint8_t> base, const Grade &grade)
{
    need_hdr(base);
    validate(grade);
    Bytes out(base.begin(), base.end());
    if (grade == Grade{})
        return out;
    const auto &t = transfer();
    const Rgb top = Transfer::run(t.scene, {1, 1, 1}); // the brightest color the table can hold
    for (std::size_t at = hdr_header; at < out.size(); at += 4)
    {
        const auto packed = word(base, at);
        auto v = Transfer::run(t.scene, unpack(packed));
        for (int i = 0; i < 3; ++i)
            v[i] = (std::min)(std::pow(std::clamp(v[i] * grade.slope[i] + grade.offset[i], 0., top[i]), grade.power[i]),
                              top[i]);
        const double luma = .2126 * v[0] + .7152 * v[1] + .0722 * v[2]; // ASC CDL weights
        for (int i = 0; i < 3; ++i)
            v[i] = std::clamp(luma + grade.saturation * (v[i] - luma), 0., top[i]);
        const auto made = pack(Transfer::undo(t.scene, v), packed >> 30);
        for (int i = 0; i < 4; ++i)
            out[at + i] = std::uint8_t(made >> (8 * i));
    }
    return out;
}
Bytes to_hdr(std::span<const std::uint8_t> file, std::string_view extension)
{
    const auto kind = lower(extension);
    if (kind == ".raw_hdr")
    {
        need_hdr(file);
        return {file.begin(), file.end()};
    }
    if (kind != ".raw" && kind != ".cube")
        fail("choose a .raw_hdr, .raw or .cube file");
    const auto table = kind == ".raw" ? raw_table(file) : cube_table(file);
    const auto &t = transfer();
    Bytes out;
    out.reserve(hdr_bytes);
    put(out, t.header);
    lattice(hdr_size, [&](Rgb v) {
        const auto shown = each(unit(Transfer::run(t.shown, v)), srgb_encode);
        put(out, pack(Transfer::undo(t.shown, each(unit(table.sample(shown)), srgb_decode)), t.alpha));
    });
    return out;
}
Bytes from_hdr(std::span<const std::uint8_t> hdr, std::string_view extension)
{
    const auto kind = lower(extension);
    if (kind == ".raw_hdr")
        return to_hdr(hdr, extension);
    if (kind != ".raw" && kind != ".cube")
        fail("choose a .raw_hdr, .raw or .cube file");
    const auto table = hdr_table(hdr);
    const auto &t = transfer();
    const auto shown = [&](Rgb v) {
        const auto stored = Transfer::undo(t.shown, each(v, srgb_decode));
        return each(unit(Transfer::run(t.shown, table.sample(stored))), srgb_encode);
    };
    Bytes out;
    if (kind == ".raw")
    {
        lattice(raw_size, [&](Rgb v) {
            for (const double c : unit(shown(v)))
                out.push_back(std::uint8_t(std::floor(c * 255 + .5)));
        });
        return out;
    }
    std::string text = "LUT_3D_SIZE " + std::to_string(hdr_size) + "\n";
    lattice(hdr_size, [&](Rgb v) {
        const auto c = shown(v);
        for (int i = 0; i < 3; ++i)
        {
            char number[64];
            const auto end = std::to_chars(number, number + sizeof(number), c[i], std::chars_format::fixed, 6).ptr;
            text.append(number, end);
            text += i < 2 ? ' ' : '\n';
        }
    });
    return {text.begin(), text.end()};
}
Report inspect(std::span<const std::uint8_t> hdr)
{
    const auto table = hdr_table(hdr);
    Report out;
    out.header = word(hdr, 0);
    std::size_t index = 0;
    lattice(hdr_size, [&](Rgb v) {
        const auto plain = unpack(pack(v, 0));
        for (int i = 0; i < 3; ++i)
            out.largest_change = (std::max)(out.largest_change, std::abs(table.texels[index][i] - plain[i]));
        out.alpha |= word(hdr, hdr_header + index * 4) >> 30 != 0;
        ++index;
    });
    return out;
}

// ---------------------------------------------------------------- entity
bool graded(const map::Entity &entity)
{
    for (const auto *key : {base_key, slope_key, offset_key, power_key, saturation_key})
        if (!entity.property(key).empty())
            return true;
    return false;
}
Grade read_grade(const map::Entity &entity)
{
    Grade out;
    const auto read = [&](const char *key, std::initializer_list<double *> values) {
        const auto text = entity.property(key);
        if (!text.empty() && !map::environment_lights::parse(text, values))
            fail(std::string(key) + " needs " + std::to_string(values.size()) +
                 (values.size() == 1 ? " number" : " numbers") + ", it holds \"" + text + "\"");
    };
    read(slope_key, {&out.slope[0], &out.slope[1], &out.slope[2]});
    read(offset_key, {&out.offset[0], &out.offset[1], &out.offset[2]});
    read(power_key, {&out.power[0], &out.power[1], &out.power[2]});
    read(saturation_key, {&out.saturation});
    validate(out);
    return out;
}
std::vector<std::pair<std::string, std::string>> grade_properties(const Grade &grade)
{
    validate(grade);
    return {{slope_key, numbers({grade.slope[0], grade.slope[1], grade.slope[2]})},
            {offset_key, numbers({grade.offset[0], grade.offset[1], grade.offset[2]})},
            {power_key, numbers({grade.power[0], grade.power[1], grade.power[2]})},
            {saturation_key, numbers({grade.saturation})}};
}
std::string route(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    const auto folded = lower(name);
    if (!folded.starts_with(folder) || !(folded.ends_with(".raw_hdr") || folded.ends_with(".raw")) ||
        folded.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-. ", folder.size()) != folded.npos)
        fail("\"" + name + "\" must be a .raw_hdr or .raw file in " + std::string(folder));
    // DT_ColorCorrection sends the name in a 260-byte string (m_netLookupFilename).
    if (name.size() >= 260)
        fail("the file name is longer than the 259 characters the game sends");
    return name;
}
bool is_hdr(std::string_view name)
{
    return lower(name).ends_with(".raw_hdr");
}
std::filesystem::path game_root(std::filesystem::path root)
{
    for (const auto *inner : {L"Win64", L"paks"})
        if (!_wcsicmp(root.filename().c_str(), inner))
            root = root.parent_path();
    return root;
}
std::filesystem::path find_loose(const std::filesystem::path &game, std::string_view name)
{
    if (game.empty())
        return {};
    const auto root = game_root(game);
    const std::filesystem::path relative{std::string(name)};
    std::error_code error;
    if (std::filesystem::is_regular_file(root / relative, error))
        return root / relative;
    for (std::filesystem::directory_iterator mod(root / "mods", error), end; !error && mod != end; mod.increment(error))
    {
        std::error_code missing;
        if (std::filesystem::is_regular_file(mod->path() / relative, missing))
            return mod->path() / relative;
    }
    return {};
}
Bytes entity_file(const map::Entity &entity, const std::function<Bytes(const std::string &route)> &load)
{
    const auto name = route(entity.property("filename"));
    const bool hdr = is_hdr(name);
    if (!graded(entity))
    {
        auto bytes = load(name);
        if (!bytes.empty())
            hdr ? void(need_hdr(bytes)) : void(raw_table(bytes));
        return bytes;
    }
    if (!hdr)
        fail("\"" + name + "\" holds edited colors, so its name must end in .raw_hdr");
    const auto grade = read_grade(entity);
    if (entity.property(base_key).empty())
        return bake(neutral(), grade);
    const auto base = route(entity.property(base_key));
    if (lower(base) == lower(name))
        fail("\"" + name + "\" is also its own starting file; give the edited colors another file name");
    const auto bytes = load(base);
    if (bytes.empty())
        fail("the starting file \"" + base + "\" of \"" + name + "\" was not found");
    return bake(to_hdr(bytes, std::string_view(base).substr(base.rfind('.'))), grade);
}
namespace
{
constexpr std::string_view grade_name = "grade_", grade_ending = ".raw_hdr";
constexpr std::size_t name_digits = 16;
}
std::string grade_route(const map::Entity &entity, std::span<const std::uint8_t> base)
{
    std::string values;
    for (const auto &[key, value] : grade_properties(read_grade(entity)))
        values += key + "=" + value + "\n";
    auto start = lower(entity.property(base_key));
    std::replace(start.begin(), start.end(), '\\', '/');
    return std::string(folder) + std::string(grade_name) +
           private_names::digest({values, start, private_names::text(base)}).substr(0, name_digits) +
           std::string(grade_ending);
}
bool made_route(std::string_view name)
{
    auto folded = lower(std::string(name));
    std::replace(folded.begin(), folded.end(), '\\', '/');
    const auto begin = std::string(folder) + std::string(grade_name);
    return folded.size() == begin.size() + name_digits + grade_ending.size() && folded.starts_with(begin) &&
           folded.ends_with(grade_ending) &&
           folded.find_first_not_of("0123456789abcdef", begin.size()) == begin.size() + name_digits;
}
std::string import_route(std::string_view stem, std::span<const std::uint8_t> hdr)
{
    std::string name;
    for (const char c : lower(std::string(stem)))
        name += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    return route(std::string(folder) + name + "_" +
                 private_names::digest({private_names::text(hdr)}).substr(0, name_digits) + ".raw_hdr");
}
void write_new(const std::filesystem::path &path, std::span<const std::uint8_t> bytes, bool replace)
{
    std::error_code error;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), error);
    if (error)
        fail("cannot create the folder of " + path_text(path) + ": " + error.message());
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        out.close();
        if (!out)
        {
            DeleteFileW(temporary.c_str());
            fail("cannot write " + path_text(path));
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
    {
        const auto code = GetLastError();
        DeleteFileW(temporary.c_str());
        fail(code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS
                 ? path_text(path) + " already exists"
                 : "cannot write " + path_text(path) + " (Windows error " + std::to_string(code) + ")");
    }
}

// ---------------------------------------------------------------- command line
int run_cli(const std::vector<std::string> &args)
{
    const auto usage = [] {
        fail("usage: color-lut inspect FILE\n"
             "       color-lut neutral NEW_FILE\n"
             "       color-lut convert FILE NEW_FILE\n"
             "       color-lut grade FILE NEW_FILE [slope=R,G,B] [offset=R,G,B] [power=R,G,B] [saturation=N]\n"
             "Files are .raw_hdr, .raw or .cube.");
    };
    const auto extension = [](const std::string &file) { return path_text(path_utf8(file).extension()); };
    const auto load = [&](const std::string &file) { return to_hdr(read_file(path_utf8(file)), extension(file)); };
    const auto save = [&](const std::string &file, const Bytes &hdr) {
        write_new(path_utf8(file), from_hdr(hdr, extension(file)), false);
    };
    if (args.size() == 3 && args[1] == "inspect")
    {
        const auto report = inspect(load(args[2]));
        std::cout << "{\"header\":" << report.header << ",\"alpha\":" << (report.alpha ? "true" : "false")
                  << ",\"largest_change\":" << report.largest_change << "}\n";
        return 0;
    }
    if (args.size() == 3 && args[1] == "neutral")
        save(args[2], neutral());
    else if (args.size() == 4 && args[1] == "convert")
        save(args[3], load(args[2]));
    else if (args.size() >= 4 && args[1] == "grade")
    {
        map::Entity entity;
        for (std::size_t i = 4; i < args.size(); ++i)
        {
            const auto at = args[i].find('=');
            const auto key = std::string("_resource_grade_") + args[i].substr(0, at);
            if (at == std::string::npos ||
                (key != slope_key && key != offset_key && key != power_key && key != saturation_key))
                usage();
            auto value = args[i].substr(at + 1);
            std::replace(value.begin(), value.end(), ',', ' ');
            entity.set_property(key, value);
        }
        save(args[3], bake(load(args[2]), read_grade(entity)));
    }
    else
        usage();
    std::cout << "{\"passed\":true}\n";
    return 0;
}

// ---------------------------------------------------------------- self-test
void self_test()
{
    const auto need = [](bool good, const char *why) {
        if (!good)
            fail(std::string("self-test: ") + why);
    };
    const auto refused = [&](const std::function<void()> &run, const char *why) {
        bool threw = false;
        try
        {
            run();
        }
        catch (const Error &)
        {
            threw = true;
        }
        need(threw, why);
    };
    const auto farthest = [](std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) {
        const auto x = hdr_table(a), y = hdr_table(b);
        double out = 0;
        for (std::size_t i = 0; i < x.texels.size(); ++i)
            for (int c = 0; c < 3; ++c)
                out = (std::max)(out, std::abs(x.texels[i][c] - y.texels[i][c]));
        return out;
    };
    const auto plain = neutral();
    need(plain.size() == hdr_bytes && inspect(plain).largest_change == 0, "the neutral table is not neutral");
    refused([&] { inspect(std::span(plain).first(plain.size() - 1)); }, "a short file was accepted");

    // Header and alpha survive, and an unchanged grade keeps every byte.
    auto marked = plain;
    marked[0] = 2;
    marked[hdr_header + 3] |= 0x40;
    need(bake(marked, {}) == marked, "an unchanged grade changed the file");
    Grade grade;
    grade.slope = {1.5, 1, .5};
    grade.power = {1.1, 1, 1};
    grade.saturation = .8;
    const auto made = bake(marked, grade);
    need(made[0] == 2 && inspect(made).alpha && inspect(made).largest_change > .01, "a grade was not applied");

    // Twice the light is undone by half the light, away from the end of the range; 1 step of rounding each way.
    Grade twice, half;
    twice.slope = {2, 2, 2};
    half.slope = {.5, .5, .5};
    const auto there = hdr_table(bake(plain, twice)), back = hdr_table(bake(bake(plain, twice), half)),
               start = hdr_table(plain);
    for (std::size_t i = 0; i < start.texels.size(); ++i)
        for (int c = 0; c < 3; ++c)
            if (there.texels[i][c] < 1)
                need(std::abs(back.texels[i][c] - start.texels[i][c]) <= 2.5 / 1023, "a grade is not reversible");
    Grade grey;
    grey.saturation = 0;
    for (const auto &v : hdr_table(bake(plain, grey)).texels)
        need(v[0] == v[1] && v[1] == v[2], "saturation 0 left some color");
    Grade wrong;
    wrong.power[1] = 0;
    refused([&] { bake(plain, wrong); }, "a power of 0 was accepted");

    // Exchange formats: neutral stays neutral as displayed, and a .cube round trip keeps what is shown.
    const auto shown = from_hdr(plain, ".raw");
    need(shown.size() == raw_bytes, "a .raw file has the wrong size");
    std::size_t at = 0;
    lattice(raw_size, [&](Rgb v) {
        for (int c = 0; c < 3; ++c)
            need(std::abs(shown[at++] - v[c] * 255) <= 2, "the neutral table is not neutral on screen");
    });
    const auto cube = from_hdr(made, ".cube");
    const auto again = from_hdr(to_hdr(cube, ".cube"), ".raw"), direct = from_hdr(made, ".raw");
    double total = 0;
    for (std::size_t i = 0; i < direct.size(); ++i)
        total += std::abs(int(again[i]) - int(direct[i]));
    need(total / double(direct.size()) < 2, "a .cube round trip changed the colors");
    const auto bytes = [](std::string_view s) { return Bytes(s.begin(), s.end()); };
    const auto curves = to_hdr(bytes("# x\nTITLE \"a\"\nLUT_1D_SIZE 2\n0 0 0\n1 1 1\n"), ".cube");
    const auto solid = to_hdr(bytes("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"), ".cube");
    need(farthest(curves, solid) <= 1.5 / 1023, "curves and a cube of the same colors differ");
    refused([&] { to_hdr(bytes("LUT_3D_SIZE 2\n0 0 0\n"), ".cube"); }, "a .cube file with missing rows was accepted");
    refused([&] { to_hdr(bytes("0 0 0\n"), ".cube"); }, "a .cube file without a size was accepted");

    // Entity keys.
    map::Entity entity;
    entity.set_property("classname", "color_correction");
    entity.set_property("filename", "materials\\correction\\test.raw_hdr");
    const auto none = [](const std::string &) { return Bytes{}; };
    need(!graded(entity) && entity_file(entity, none).empty(), "a missing file produced bytes");
    for (const auto &[key, value] : grade_properties(grade))
        entity.set_property(key, value);
    need(graded(entity) && read_grade(entity) == grade, "a grade changed on the entity");
    need(entity_file(entity, none) == bake(plain, grade), "the entity file differs from its grade");
    entity.set_property(base_key, "materials/correction/base.raw_hdr");
    refused([&] { entity_file(entity, none); }, "a missing starting file was accepted");
    need(entity_file(entity, [&](const std::string &) { return marked; }) == made, "the starting file was not used");
    entity.set_property(base_key, "materials/correction/TEST.raw_hdr");
    refused([&] { entity_file(entity, [&](const std::string &) { return marked; }); },
            "a file was accepted as its own start");
    refused([&] { route("materials/correction/../x.raw_hdr"); }, "a path outside the folder was accepted");

    // Names: equal for equal colors, another one for other colors or another start, and told from a user's own.
    entity.set_property(base_key, "materials\\correction\\Base.raw_hdr");
    auto same = entity;
    same.set_property(base_key, "materials/correction/base.raw_hdr");
    same.set_property("filename", "materials/correction/other.raw_hdr");
    const auto named = grade_route(entity, plain);
    need(named == grade_route(same, plain) && route(named) == named && made_route(named), "a grade has 2 names");
    need(named != grade_route(entity, marked), "2 starting files give 1 name");
    for (const auto &[key, value] : grade_properties(twice))
        same.set_property(key, value);
    need(named != grade_route(same, plain), "2 grades have 1 name");
    need(!made_route("materials/correction/grade_night.raw_hdr") && !made_route(named + "x"), "an own name is not seen");
    need(import_route("My Look", plain) == import_route("my look", plain) &&
             import_route("My Look", plain) != import_route("My Look", marked),
         "imported colors are not named by what they hold");

    entity.set_property(slope_key, "1 1");
    refused([&] { read_grade(entity); }, "an incomplete key was accepted");
}
} // namespace rsr::color_lut
