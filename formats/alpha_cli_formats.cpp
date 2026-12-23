#include "formats/alpha_cli_formats.hpp"
#include <cstdio>
#include <cstring>
#include <cstdint>
namespace rsr
{
namespace
{
// Minimal original data facade for our unchanged authored Alpha parser below.
struct CCommandLine
{
    std::vector<std::string> args{"resource-retriever"};
    explicit CCommandLine(std::span<const std::string> input) { args.insert(args.end(), input.begin(), input.end()); }
    bool HasParam(const char *key) const
    {
        for (size_t i = 1; i < args.size(); ++i)
            if (args[i] == key)
                return true;
        return false;
    }
    uint32_t GetArgC() const { return static_cast<uint32_t>(args.size()); }
    const char *GetParamValue(uint32_t index) const { return args.at(index).c_str(); }
    const char *GetParamValue(const char *key) const
    {
        for (size_t i = 1; i < args.size(); ++i)
            if (args[i] == key)
                return i + 1 < args.size() ? args[i + 1].c_str() : nullptr;
        return nullptr;
    }
};
struct Exporter
{
    bool exportFunc = false;
    std::vector<const char *> exportSettingArr;
    size_t exportSettingArrSize = 0;
    int exportSetting = -1;
};
struct Binding
{
    Exporter e;
};
struct AssetData
{
    std::map<uint32_t, Binding> m_assetTypeBindings;
};
thread_local AssetData g_assetData;
bool ApplyCLIExportFormats(const CCommandLine *cli)
{
    if (!cli->HasParam("--exportformats"))
        return true;

    unsigned occurrences = 0;
    for (uint32_t i = 1; i < cli->GetArgC(); ++i)
        if (strcmp(cli->GetParamValue(i), "--exportformats") == 0)
            ++occurrences;
    const char *value = cli->GetParamValue("--exportformats");
    if (occurrences != 1 || !value || !*value || *value == '-')
    {
        fprintf(stderr, "--exportformats requires one comma-separated TYPE=FORMAT list (e.g. mdl_=RMDL,arig=RRIG).\n");
        return false;
    }

    // Validate the complete list before changing any binding.
    std::vector<std::pair<uint32_t, int>> selections;
    const std::string list(value);
    size_t start = 0;
    do
    {
        const size_t end = list.find(',', start);
        const std::string item = list.substr(start, end == std::string::npos ? end : end - start);
        const size_t equals = item.find('=');
        if (equals == std::string::npos || equals == 0 || equals > 4 || equals + 1 == item.size())
        {
            fprintf(stderr, "Invalid export format selection '%s'; expected TYPE=FORMAT.\n", item.c_str());
            return false;
        }
        const std::string typeName = item.substr(0, equals);
        const std::string format = item.substr(equals + 1);
        uint32_t type = 0;
        for (size_t i = 0; i < typeName.size(); ++i)
            type |= static_cast<uint32_t>(static_cast<unsigned char>(typeName[i])) << (8 * i);
        auto found = g_assetData.m_assetTypeBindings.find(type);
        if (found == g_assetData.m_assetTypeBindings.end() || !found->second.e.exportFunc)
        {
            fprintf(stderr, "Unknown or non-exportable asset type '%s'.\n", typeName.c_str());
            return false;
        }
        for (const auto &selection : selections)
            if (selection.first == type)
            {
                fprintf(stderr, "Duplicate export format selection for '%s'.\n", typeName.c_str());
                return false;
            }
        const auto &exporter = found->second.e;
        int index = -1;
        for (size_t i = 0; i < exporter.exportSettingArrSize; ++i)
            if (_stricmp(format.c_str(), exporter.exportSettingArr[i]) == 0)
                index = static_cast<int>(i);
        if (index < 0)
        {
            fprintf(stderr, "Unknown format '%s' for '%s'. Available:", format.c_str(), typeName.c_str());
            for (size_t i = 0; i < exporter.exportSettingArrSize; ++i)
                fprintf(stderr, "%s%s", i ? ", " : " ", exporter.exportSettingArr[i]);
            fprintf(stderr, "\n");
            return false;
        }
        selections.emplace_back(type, index);
        if (end == std::string::npos)
            break;
        start = end + 1;
    } while (true);

    for (const auto &selection : selections)
        g_assetData.m_assetTypeBindings.at(selection.first).e.exportSetting = selection.second;
    return true;
}

}
std::map<std::string, std::string> parse_alpha_export_formats(
    std::span<const std::string> argv, const std::map<std::string, std::vector<std::string>> &available)
{
    if (argv.size() >= UINT32_MAX)
        throw Error("CLI argument count exceeds native parser bounds");
    g_assetData = {};
    struct Clear
    {
        ~Clear() { g_assetData = {}; }
    } cleanup;
    std::map<uint32_t, std::string> names;
    for (const auto &[name, formats] : available)
    {
        if (name.empty() || name.size() > 4)
            throw Error("Export route type must contain one to four bytes");
        uint32_t type = 0;
        for (size_t i = 0; i < name.size(); ++i)
            type |= uint32_t(static_cast<unsigned char>(name[i])) << (8 * i);
        if (!names.emplace(type, name).second)
            throw Error("Export route registry contains colliding native type names");
        auto &exporter = g_assetData.m_assetTypeBindings[type].e;
        exporter.exportFunc = !formats.empty();
        for (const auto &format : formats)
            exporter.exportSettingArr.push_back(format.c_str());
        exporter.exportSettingArrSize = formats.size();
    }
    CCommandLine command(argv);
    if (!ApplyCLIExportFormats(&command))
        throw Error("--exportformats rejected; use supported named TYPE=FORMAT selections");
    std::map<std::string, std::string> chosen;
    for (const auto &[type, binding] : g_assetData.m_assetTypeBindings)
        if (binding.e.exportSetting >= 0)
            chosen.emplace(names.at(type), binding.e.exportSettingArr.at(size_t(binding.e.exportSetting)));
    return chosen;
}
}
