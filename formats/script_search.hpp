#pragma once
#include "foundation/core.hpp"
#include <atomic>
namespace rsr
{
struct ScriptSearchOptions
{
    std::string query, asset_name;
    std::uint64_t guid = 0; // zero means all eligible scripts
    bool case_sensitive = false;
    unsigned threads = 0; // zero selects available CPU concurrency
    std::size_t maximum_matches = 100000;
};
struct ScriptSearchMatch
{
    std::size_t package = 0, asset = 0, line = 0, column = 0;
    std::string text;
};
struct ScriptSearchResult
{
    ScriptSearchOptions options;
    std::vector<ScriptSearchMatch> matches;
    std::size_t scripts_searched = 0, scripts_unavailable = 0, matched_assets = 0;
    std::vector<std::string> errors;
    bool truncated = false, cancelled = false;
};
// Reuses the authored Alpha decoded-WRAP search and report contract. Columns are
// UTF-8 byte columns, just as the original CLI; package/asset indices are exact.
ScriptSearchResult search_scripts(std::span<const Package>, ScriptSearchOptions,
                                  const std::atomic_bool *cancel = nullptr);
std::string script_search_json(std::span<const Package>, const ScriptSearchResult &);
}
