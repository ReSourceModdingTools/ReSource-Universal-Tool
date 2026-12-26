// Adapted from our authored Alpha vscript_search_cli.inl. No upstream parser
// or application scaffolding is incorporated; WRAP bytes use the original core.
#include "formats/script_search.hpp"
#include "foundation/job_log.hpp"
#include "formats/wrap.hpp"
#include <algorithm>
#include <mutex>
#include <thread>
#include <sstream>
#include <tuple>
namespace rsr
{
ScriptSearchResult search_scripts(std::span<const Package> packages, ScriptSearchOptions options,
                                  const std::atomic_bool *cancel)
{
    if (options.query.empty() || options.query.size() > 65536 || options.query.find('\0') != std::string::npos)
        throw Error("VScript search needs a nonempty text query of at most 65536 bytes");
    if (!options.maximum_matches || options.maximum_matches > 1000000 || options.threads > 256)
        throw Error("VScript search limits are invalid");
    struct Ref
    {
        std::size_t p, a;
    };
    std::vector<Ref> scripts;
    for (std::size_t pi = 0; pi < packages.size(); ++pi)
    {
        const auto &p = packages[pi];
        for (std::size_t ai = 0; ai < p.assets.size(); ++ai)
        {
            const auto &a = p.assets[ai];
            if (options.guid && a.guid != options.guid)
                continue;
            if (!options.asset_name.empty() && a.name != options.asset_name)
                continue;
            if (a.type == "wrap")
            {
                try
                {
                    if (!inspect_wrap(p, a).script)
                        continue;
                }
                catch (const std::exception &)
                {
                    if (!lower(a.name).ends_with(".nut") && !lower(a.name).ends_with(".gnut"))
                        continue;
                }
            }
            else if (lower(p.format).find("vpk") != std::string::npos)
            {
                const auto ext = lower(fs::path(a.name).extension().string());
                if (ext != ".nut" && ext != ".gnut")
                    continue;
            }
            else
                continue;
            scripts.push_back({pi, ai});
        }
    }
    if ((options.guid || !options.asset_name.empty()) && scripts.empty())
        throw Error("Selected VScript was not found");
    ScriptSearchResult result;
    result.options = options;
    result.matched_assets = scripts.size();
    const auto needle = options.case_sensitive ? options.query : lower(options.query);
    // Scripts finish in any order, but results are committed strictly in script order so the match cap and the
    // stored-text budget always keep the same (first) matches regardless of thread timing.
    constexpr std::size_t text_budget = 16 * 1024 * 1024, stored_line = 65536;
    struct Outcome
    {
        bool done = false, failed = false, truncated = false;
        std::vector<ScriptSearchMatch> matches;
        std::string error;
    };
    std::vector<Outcome> outcomes(scripts.size());
    std::size_t committed = 0, text_bytes = 0;
    std::atomic_size_t next{0};
    std::mutex mutex;
    const auto commit_ready = [&] { // caller holds mutex
        for (; committed < outcomes.size() && outcomes[committed].done; ++committed)
        {
            auto &outcome = outcomes[committed];
            if (outcome.failed)
            {
                ++result.scripts_unavailable;
                result.errors.push_back(std::move(outcome.error));
                continue;
            }
            ++result.scripts_searched;
            result.truncated |= outcome.truncated;
            for (auto &match : outcome.matches)
            {
                const auto stored = match.text.size();
                if (result.matches.size() >= options.maximum_matches || stored > text_budget - text_bytes)
                {
                    result.truncated = true;
                    break;
                }
                text_bytes += stored;
                result.matches.push_back(std::move(match));
            }
            outcome = {true};
        }
    };
    unsigned workers =
        options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
    workers = static_cast<unsigned>(std::min<std::size_t>(workers, scripts.size()));
    std::vector<std::jthread> pool;
    for (unsigned worker = 0; worker < workers; ++worker)
        pool.emplace_back([&, place = rsr::job_log::here] {
            const rsr::job_log::Bind bound(place);
            for (;;)
            {
                if (cancel && cancel->load())
                {
                    std::lock_guard lock(mutex);
                    result.cancelled = true;
                    return;
                }
                const auto job = next.fetch_add(1);
                if (job >= scripts.size())
                    return;
                const auto [pi, ai] = scripts[job];
                const auto &p = packages[pi];
                const auto &a = p.assets[ai];
                Outcome outcome;
                outcome.done = true;
                try
                {
                    Bytes bytes;
                    if (a.type == "wrap")
                    {
                        if (inspect_wrap(p, a).decoded_size > 64 * 1024 * 1024)
                            throw Error("Script exceeds 64 MiB search bound");
                        bytes = read_wrap(p, a);
                    }
                    else
                    {
                        std::uint64_t size = a.preload.size;
                        for (const auto &chunk : a.chunks)
                            size += chunk.expanded;
                        if (size > 64 * 1024 * 1024)
                            throw Error("Script exceeds 64 MiB search bound");
                        auto decoded = export_vpk(p, a, false);
                        if (decoded.files.size() != 1)
                            throw Error("VPK script did not produce one file");
                        bytes = std::move(decoded.files.front().bytes);
                    }
                    std::string_view source(reinterpret_cast<const char *>(bytes.data()), bytes.size());
                    // ASCII folding preserves byte offsets, so fold the whole script once and search line views of
                    // it instead of allocating a folded copy per line.
                    std::string folded;
                    if (!options.case_sensitive)
                        folded = lower(std::string(source));
                    const std::string_view haystack = options.case_sensitive ? source : std::string_view(folded);
                    std::size_t lineStart = 0;
                    auto &matches = outcome.matches;
                    std::size_t lineNumber = 1, local_text = 0;
                    bool &truncated = outcome.truncated;
                    while (!source.empty())
                    {
                        const auto end = source.find('\n');
                        auto line = source.substr(0, end);
                        while (!line.empty() && (line.back() == '\r' || line.back() == '\0'))
                            line.remove_suffix(1);
                        const auto searchable = haystack.substr(lineStart, line.size());
                        for (std::size_t column = 0;
                             (column = searchable.find(needle, column)) != std::string_view::npos;
                             column += needle.size())
                        {
                            if (matches.size() >= options.maximum_matches)
                            {
                                truncated = true;
                                break;
                            }
                            const auto stored = std::min(stored_line, line.size());
                            if (stored > text_budget - local_text)
                            {
                                truncated = true;
                                break;
                            }
                            local_text += stored;
                            matches.push_back({pi, ai, lineNumber, column + 1, std::string(line.substr(0, stored))});
                            if (line.size() > stored_line)
                                truncated = true;
                        }
                        if (end == source.npos || matches.size() >= options.maximum_matches)
                            break;
                        source.remove_prefix(end + 1);
                        lineStart += end + 1;
                        ++lineNumber;
                        if (cancel && cancel->load())
                            break;
                    }
                }
                catch (const std::exception &e)
                {
                    outcome.failed = true;
                    outcome.matches.clear();
                    outcome.error = a.name + ": " + e.what();
                }
                std::lock_guard lock(mutex);
                outcomes[job] = std::move(outcome);
                commit_ready();
            }
        });
    pool.clear();
    std::sort(result.matches.begin(), result.matches.end(), [](const auto &a, const auto &b) {
        return std::tie(a.package, a.asset, a.line, a.column) < std::tie(b.package, b.asset, b.line, b.column);
    });
    std::sort(result.errors.begin(), result.errors.end());
    return result;
}
std::string script_search_json(std::span<const Package> packages, const ScriptSearchResult &result)
{
    std::ostringstream out;
    out << "{\"schema\":\"resource-vscript-search-v1\",\"query\":" << json_string(result.options.query)
        << ",\"case_sensitive\":" << (result.options.case_sensitive ? "true" : "false") << ",\"matches\":[";
    bool comma = false;
    for (const auto &match : result.matches)
    {
        if (match.package >= packages.size() || match.asset >= packages[match.package].assets.size())
            throw Error("Search result no longer belongs to its package snapshot");
        const auto &p = packages[match.package];
        const auto &a = p.assets[match.asset];
        if (comma)
            out << ',';
        comma = true;
        out << "{\"asset\":" << json_string(a.name)
            << ",\"guid\":" << (p.format == "rpak" ? json_string(hex64(a.guid)) : "null")
            << ",\"rpak\":" << json_string(path_text(p.path)) << ",\"line\":" << match.line
            << ",\"column\":" << match.column << ",\"text\":" << json_string(match.text) << '}';
    }
    out << "],\"scripts_searched\":" << result.scripts_searched
        << ",\"scripts_unavailable\":" << result.scripts_unavailable << ",\"match_count\":" << result.matches.size()
        << ",\"truncated\":" << (result.truncated ? "true" : "false")
        << ",\"cancelled\":" << (result.cancelled ? "true" : "false") << ",\"errors\":[";
    comma = false;
    for (const auto &error : result.errors)
    {
        if (comma)
            out << ',';
        comma = true;
        out << json_string(error);
    }
    out << "]}";
    return out.str();
}
}
