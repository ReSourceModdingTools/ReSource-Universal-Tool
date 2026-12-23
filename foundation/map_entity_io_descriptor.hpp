#pragma once
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::entity_io
{
inline constexpr char order_key[] = "_resource_entity_partition_order";

// Bytes of the header line at the start of a .ent file, LF included. The rule is the game's own:
// it copies 255 bytes, needs the LF among them and scans the line once. 1 field
// means version 1, 2 fields mean version 2 or higher with a model count of 0 or more. A line without any field is
// dropped unread. The model count is not compared with the BSP: the game keeps the first value and raises no error.
inline std::size_t sidecar_header_bytes(std::string_view body)
{
    const auto lf = body.substr(0, 255).find('\n');
    if (lf == body.npos)
        throw std::runtime_error("Missing or oversized entity partition header");
    const std::string line(body.substr(0, lf + 1));
    int version = -1, models = -1;
    const int fields = sscanf_s(line.c_str(), "ENTITIES%d num_models=%d\n", &version, &models);
    if ((fields == 1 && version != 1) || (fields == 2 && (version < 2 || models < 0)))
        throw std::runtime_error("Invalid entity partition version or model count");
    return lf + 1;
}
inline void strip_sidecar_header(std::string &body)
{
    body.erase(0, sidecar_header_bytes(body));
}

// Entity text blocks the S3 engine holds per map: lump 0 (when used) plus every .ent file. The engine stops the
// game on the 17th ("Too many entries in CDiscardableArray. Maximum is 16").
inline constexpr std::size_t engine_text_blocks = 16;
// The fault of a map with more blocks than that, else nothing. files: its .ent files; main_present: lump 0 is used.
// Readers and writers name it in these words.
inline std::optional<std::string> text_block_problem(std::size_t files, bool main_present)
{
    if (files + (main_present ? 1 : 0) <= engine_text_blocks)
        return std::nullopt;
    return "The map lists more than the " + std::to_string(engine_text_blocks) + " entity text blocks the game holds";
}
// The same fault as the sentence the import reports for every partition list problem.
inline std::optional<std::string> text_block_warning(std::size_t files, bool main_present)
{
    auto problem = text_block_problem(files, main_present);
    if (problem)
        *problem = "Entity partition list: " + *problem + ".";
    return problem;
}
// The engine formats "%s_%s.ent" into a buffer of this size.
inline constexpr std::size_t engine_path_bytes = 0x104;

// Partition names of lump 0x18 in file order. The engine processes the main lump before scanning the 01 tokens.
// A name becomes part of a file name next to the BSP, so it may not leave that folder; repeated names cannot be
// represented independently by the recovery document.
// problems: when given, every fault is noted there and costs only the name it concerns. Without it a fault throws.
inline std::vector<std::string> descriptor_names(std::string_view text, bool main_present,
                                                 std::vector<std::string> *problems = nullptr)
{
    auto fault = [&](std::string message) {
        if (!problems)
            throw std::runtime_error(message);
        problems->push_back(std::move(message));
    };
    while (!text.empty() && text.back() == '\0')
        text.remove_suffix(1);
    if (!text.starts_with("01"))
    {
        fault("Unsupported entity partition version");
        return {};
    }
    text.remove_prefix(2);
    std::vector<std::string> result;
    std::set<std::string_view> seen;
    bool main = false;
    while (!text.empty())
    {
        auto end = text.find(' ');
        auto token = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (token.empty())
            continue;
        if (token.front() == '*')
        {
            main = true;
            continue;
        }
        const bool unusable = token.size() + std::string_view("_.ent").size() >= engine_path_bytes ||
                              std::any_of(token.begin(), token.end(), [](char c) {
                                  return static_cast<unsigned char>(c) < 0x20 ||
                                         std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos;
                              });
        if (unusable)
        {
            std::string shown(token.substr(0, engine_path_bytes));
            std::replace_if(
                shown.begin(), shown.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }, '?');
            fault("Entity partition name " + shown + " cannot name a file next to the map");
            continue;
        }
        if (!seen.insert(token).second)
        {
            fault("Entity partition " + std::string(token) + " is listed more than once");
            continue;
        }
        result.emplace_back(token);
    }
    if (main != main_present)
        fault("Entity lump and partition marker disagree");
    // Reading more than the game holds loses nothing, so this is a note and never a refusal.
    if (problems)
        if (auto problem = text_block_problem(result.size(), main_present))
            problems->push_back(std::move(*problem));
    return result;
}

inline std::array<std::size_t, 5> emission_order(const std::string &original,
                                                 const std::array<std::string_view, 6> &names)
{
    std::array<std::size_t, 5> order{};
    std::array<bool, 5> used{};
    std::size_t count = 0;
    if (!original.empty())
    {
        for (const auto &token : descriptor_names(original, true))
            for (std::size_t i = 0; i < used.size(); ++i)
                if (token == names[i])
                {
                    order[count++] = i;
                    used[i] = true;
                }
    }
    for (std::size_t i = 0; i < used.size(); ++i)
        if (!used[i])
            order[count++] = i;
    return order;
}
}
