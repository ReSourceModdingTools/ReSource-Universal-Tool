#include "material_catalog.h"

#include "foundation/plugin_output.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include <rapidjson/document.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace resource::materials::catalog
{
namespace
{

// Authored VMT fields of Titanfall 2 materials, loaded once from <plugin>.catalog.json next to the plugin DLL.
// make_catalog.py makes that file on the user's PC. Without it the plugin works and has no authored values.
struct CatalogField
{
    std::string name;
    std::string rawValue;
};

struct CatalogMaterial
{
    std::string sourcePath;
    std::string packedRoute;
    std::string sourceSha256;
    std::string offlineResult;
    std::vector<CatalogField> fields; // sorted by name
};

std::filesystem::path CatalogPath()
{
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&CatalogPath), &self))
        return {};
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;)
    {
        const auto length = GetModuleFileNameW(self, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0)
            return {};
        if (length < buffer.size())
        {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    // Beside the DLL, and named after the one that holds only this plugin.
    return (std::filesystem::path(buffer).parent_path() / plugin_output::file()).replace_extension(L".catalog.json");
}

std::string Text(const rapidjson::Value &value)
{
    return value.IsString() ? std::string(value.GetString(), value.GetStringLength()) : std::string{};
}

// VMT keys, proxy names and Source asset paths are case-insensitive. Fold the catalog and
// script-supplied queries the same way: ASCII lowercase, forward slashes in paths.
std::string Fold(std::string_view text, bool path)
{
    std::string folded(text);
    for (auto &c : folded)
    {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        else if (path && c == '\\')
            c = '/';
    }
    return folded;
}

std::vector<CatalogMaterial> Load()
{
    std::vector<CatalogMaterial> materials;
    std::ifstream file(CatalogPath(), std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    rapidjson::Document doc;
    doc.Parse(text.data(), text.size());
    if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("materials") || !doc["materials"].IsArray())
        return materials;
    for (const auto &row : doc["materials"].GetArray())
    {
        if (!row.IsObject() || !row.HasMember("source"))
            continue;
        CatalogMaterial material{Fold(Text(row["source"]), true),
                                 row.HasMember("route") ? Fold(Text(row["route"]), true) : std::string{},
                                 row.HasMember("sha256") ? Text(row["sha256"]) : std::string{},
                                 row.HasMember("result") ? Text(row["result"]) : std::string{},
                                 {}};
        if (row.HasMember("fields") && row["fields"].IsArray())
            for (const auto &field : row["fields"].GetArray())
                if (field.IsArray() && field.Size() == 2)
                {
                    auto name = Fold(Text(field[0]), false);
                    auto value = Text(field[1]);
                    if (name.starts_with("proxy.") && name.ends_with(".name"))
                        value = Fold(value, false);
                    material.fields.push_back({std::move(name), std::move(value)});
                }
        std::stable_sort(material.fields.begin(), material.fields.end(),
                         [](const CatalogField &a, const CatalogField &b) { return a.name < b.name; });
        materials.push_back(std::move(material));
    }
    std::sort(materials.begin(), materials.end(),
              [](const CatalogMaterial &a, const CatalogMaterial &b) { return a.sourcePath < b.sourcePath; });
    return materials;
}

const std::vector<CatalogMaterial> &Catalog()
{
    static const std::vector<CatalogMaterial> catalog = Load();
    return catalog;
}

// The route that a converted material has in the source game: without the digest that RePort puts before the geometry
// (material_identity.py, private_names.py). Empty when the route has none.
std::string SourceRoute(std::string_view route)
{
    constexpr std::size_t digits = 8;
    const auto geometry = route.rfind('_');
    if (geometry == route.npos || geometry <= digits || route[geometry - digits - 1] != '_')
        return {};
    const auto digest = route.substr(geometry - digits, digits);
    if (digest.find_first_not_of("0123456789abcdef") != digest.npos)
        return {};
    return std::string(route.substr(0, geometry - digits - 1)) + std::string(route.substr(geometry));
}

const CatalogMaterial *FindExact(const std::string &folded)
{
    const std::string_view id = folded;
    const auto &catalog = Catalog();
    const auto bySource = [&catalog](std::string_view path) -> const CatalogMaterial * {
        const auto source = std::lower_bound(
            catalog.begin(), catalog.end(), path,
            [](const CatalogMaterial &entry, std::string_view wanted) { return entry.sourcePath < wanted; });
        return source != catalog.end() && source->sourcePath == path ? &*source : nullptr;
    };
    if (const auto *source = bySource(id))
        return source;
    if (id.empty() || !id.ends_with(".rpak"))
        return nullptr;
    const auto route = std::find_if(catalog.begin(), catalog.end(),
                                    [id](const CatalogMaterial &entry) { return entry.packedRoute == id; });
    if (route != catalog.end())
        return &*route;
    // material/<name>_<geometry>.rpak is the packed form of materials/<name>.vmt for any geometry.
    constexpr std::string_view packed = "material/";
    const auto geometry = id.rfind('_');
    if (!id.starts_with(packed) || geometry == id.npos || geometry < packed.size())
        return nullptr;
    return bySource("materials/" + std::string(id.substr(packed.size(), geometry - packed.size())) + ".vmt");
}

const CatalogMaterial *FindMaterial(std::string_view query)
{
    const auto folded = Fold(query, true);
    if (const auto *material = FindExact(folded))
        return material;
    const auto source = SourceRoute(folded);
    return source.empty() ? nullptr : FindExact(source);
}

std::string_view Trim(std::string_view text)
{
    constexpr std::string_view spaces = " \t\r\n";
    const auto start = text.find_first_not_of(spaces);
    if (start == text.npos)
        return {};
    return text.substr(start, text.find_last_not_of(spaces) - start + 1);
}

} // namespace

std::optional<std::string_view> ReadField(std::string_view id, std::string_view query)
{
    const auto *material = FindMaterial(id);
    if (!material)
        return std::nullopt;
    const auto folded = Fold(query, false);
    const std::string_view name = folded;
    const auto &fields = material->fields;
    const auto field =
        std::lower_bound(fields.begin(), fields.end(), name,
                         [](const CatalogField &entry, std::string_view key) { return entry.name < key; });
    if (field != fields.end() && field->name == name)
        return std::string_view(field->rawValue);
    return std::nullopt;
}

std::optional<NumericField> ReadNumeric(std::string_view id, std::string_view name)
{
    if (Fold(name, false) == "opacity")
    {
        if (!FindMaterial(id))
            return std::nullopt;
        if (!ReadField(id, "$alpha"))
            return NumericField{{1.0f}, 1};
        name = "$alpha";
    }
    const auto field = ReadField(id, name);
    if (!field)
        return std::nullopt;
    auto text = Trim(*field);
    const bool vector = text.size() >= 2 &&
                        ((text.front() == '[' && text.back() == ']') || (text.front() == '{' && text.back() == '}'));
    if (vector)
        text = Trim(text.substr(1, text.size() - 2));

    NumericField result;
    while (!text.empty() && result.width < result.value.size())
    {
        if (text.front() == '+')
            text.remove_prefix(1);
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result.value[result.width]);
        if (error != std::errc{} || !std::isfinite(result.value[result.width]))
            return std::nullopt;
        ++result.width;
        const std::string_view tail = text.substr(static_cast<std::size_t>(end - text.data()));
        if (!tail.empty() && Trim(tail).size() == tail.size())
            return std::nullopt;
        text = Trim(tail);
    }
    if (!text.empty() || (vector ? result.width < 2 : result.width != 1))
        return std::nullopt;
    return result;
}

std::string ListFields(std::string_view id)
{
    const auto *material = FindMaterial(id);
    if (!material)
        return {};
    std::string result;
    for (const auto &field : material->fields)
    {
        if (!result.empty())
            result += ' ';
        result += field.name;
    }
    return result;
}

bool HasProxy(std::string_view id, std::string_view query)
{
    const auto *material = FindMaterial(id);
    if (!material)
        return false;
    const auto name = Fold(query, false);
    return std::any_of(material->fields.begin(), material->fields.end(), [&name](const CatalogField &field) {
        return field.name.starts_with("proxy.") && field.name.ends_with(".name") && field.rawValue == name;
    });
}

} // namespace resource::materials::catalog
