#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct CompanionDocument
{
    std::string name, text, json, blocker;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    std::vector<std::uint64_t> dependencies;
    std::vector<std::string> warnings;
    bool native_export = true;
};
bool companion_type(std::string_view);
CompanionDocument inspect_companion(const Package &, const Asset &);
ExportResult export_companion(const Package &, const Asset &);
std::string companion_blocker(const Package &, const Asset &);
}
