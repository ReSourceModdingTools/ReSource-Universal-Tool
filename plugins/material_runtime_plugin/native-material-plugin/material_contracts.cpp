#include "material_contracts.h"

#include "foundation/plugin_output.hpp"

#include "script_material_values.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <rapidjson/document.h>

namespace resource::materials::contracts
{
namespace
{

constexpr std::pair<std::string_view, OrdinaryMaterial::Packet> Packets[]{
    {"color", OrdinaryMaterial::Packet::RPT1},
    {"sonar_tint", OrdinaryMaterial::Packet::SonarTint},
    {"beacon_phase", OrdinaryMaterial::Packet::BeaconPhase},
    {"script_uv", OrdinaryMaterial::Packet::ScriptUV},
    {"camera_monitor", OrdinaryMaterial::Packet::CameraMonitor},
};

std::string Text(const rapidjson::Value &row, const char *key)
{
    const auto field = row.FindMember(key);
    if (field == row.MemberEnd())
        return {};
    if (!field->value.IsString())
        throw std::runtime_error(std::string(key) + " is not text");
    return {field->value.GetString(), field->value.GetStringLength()};
}

template <typename T> T Hex(const rapidjson::Value &row, const char *key, bool needed = true)
{
    const auto text = Text(row, key);
    T value{};
    if (text.empty() && !needed)
        return value;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (error != std::errc{} || end != text.data() + text.size() || !value)
        throw std::runtime_error(std::string(key) + " is not a hexadecimal number above 0");
    return value;
}

Contract Parse(const rapidjson::Value &row)
{
    if (!row.IsObject())
        throw std::runtime_error("it is not an object");
    Contract result;
    result.route = Text(row, "route");
    result.name = Text(row, "name");
    result.model = Hex<std::uint64_t>(row, "model");
    result.material = Hex<std::uint64_t>(row, "material");
    result.shaderSet = Hex<std::uint64_t>(row, "shaderSet");
    result.pixelAsset = Hex<std::uint64_t>(row, "pixel");
    result.colorPassGuid = Hex<std::uint64_t>(row, "colorPass", false);
    result.checksum = Hex<std::uint32_t>(row, "checksum", false);
    if (result.route.empty())
        throw std::runtime_error("route is missing");
    if (result.name.size() >= models::HeaderNameBytes)
        throw std::runtime_error("name does not fit the name field of a model header");
    const auto properties = row.FindMember("properties");
    if (properties == row.MemberEnd() || !properties->value.IsArray() || properties->value.Empty())
        throw std::runtime_error("properties is missing");
    for (const auto &entry : properties->value.GetArray())
    {
        const std::string name = entry.IsString() ? entry.GetString() : "";
        const auto known = std::find_if(PropertyCatalog.begin(), PropertyCatalog.end(),
                                        [&name](const PropertyInfo &info) { return info.name == name; });
        if (known == PropertyCatalog.end())
            throw std::runtime_error("property '" + name + "' is unknown");
        result.writeMask |= PropertyMask(known->property);
    }
    if (const auto packet = Text(row, "packet"); !packet.empty())
    {
        const auto known = std::find_if(std::begin(Packets), std::end(Packets),
                                        [&packet](const auto &entry) { return entry.first == packet; });
        if (known == std::end(Packets))
            throw std::runtime_error("packet '" + packet + "' is unknown");
        result.packet = known->second;
    }
    return result;
}

void Read(const std::filesystem::path &path, bool needed, std::vector<Contract> &result)
{
    const auto file = models::Utf8(path);
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        if (needed)
            models::Report(file + " cannot be read, so its materials take no script values");
        return;
    }
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    rapidjson::Document document;
    document.Parse(text.data(), text.size());
    if (document.HasParseError() || !document.IsObject() || !document.HasMember("contracts") ||
        !document["contracts"].IsArray())
    {
        models::Report(file + " is not a list of contracts, so its materials take no script values");
        return;
    }
    std::size_t number = 0;
    for (const auto &row : document["contracts"].GetArray())
    {
        ++number;
        try
        {
            auto contract = Parse(row);
            // The first file that gives a model wins.
            if (std::none_of(result.begin(), result.end(),
                             [&contract](const Contract &other) { return other.model == contract.model; }))
                result.push_back(std::move(contract));
            else
                models::Report(file + ", contract " + std::to_string(number) +
                               " is not used: an earlier file or row already has one for its model");
        }
        catch (const std::exception &error)
        {
            models::Report(file + ", contract " + std::to_string(number) + " is left out: " + error.what());
        }
    }
}

std::vector<Contract> Load()
{
    std::vector<Contract> result;
    // Beside the DLL, and named after the one that holds only this plugin.
    const auto folder = models::ModulePath(reinterpret_cast<const void *>(&Load)).parent_path();
    Read((folder / plugin_output::file()).replace_extension(L".contracts.json"), true, result);
    for (const auto &root : models::ModRoots())
        Read(root / L"resource_material_contracts.json", false, result);
    for (const auto &alias : models::Catalog())
    {
        // 1 contract per material. The model a mod gives it has a name of its own.
        const auto base = std::find_if(result.begin(), result.end(), [&alias](const Contract &contract) {
            return contract.material == alias.material;
        });
        if (base == result.end() || std::any_of(result.begin(), result.end(), [&alias](const Contract &contract) {
                return contract.model == alias.model;
            }))
            continue;
        auto copy = *base;
        copy.model = alias.model;
        copy.shaderSet = alias.shaderSet;
        copy.pixelAsset = alias.pixel;
        copy.checksum = alias.checksum;
        copy.name = alias.name;
        copy.route.clear();
        result.push_back(std::move(copy));
    }
    return result;
}

} // namespace

const std::vector<Contract> &All()
{
    static const std::vector<Contract> contracts = Load();
    return contracts;
}

const Contract *ByModel(std::uint64_t model) noexcept
{
    for (const auto &contract : All())
        if (contract.model == model)
            return &contract;
    return nullptr;
}

const Contract *ByMaterial(std::uint64_t material) noexcept
{
    for (const auto &contract : All())
        if (contract.material == material)
            return &contract;
    return nullptr;
}

} // namespace resource::materials::contracts
