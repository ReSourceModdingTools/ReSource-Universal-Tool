#pragma once
// Season 3 color correction files (materials/correction): .raw_hdr reader and writer, the color grade authored on a
// color_correction entity, and exchange with .raw and .cube. The
// tone curve comes from app/profiles/color-correction.
#include "formats/map_document.hpp"
#include "foundation/core.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::color_lut
{
// u32 header (skipped by the engine), then R10G10B10A2 texels, red fastest. The engine refuses any other size.
inline constexpr unsigned hdr_size = 33;
inline constexpr std::size_t hdr_header = 4, hdr_bytes = hdr_header + std::size_t{hdr_size} * hdr_size * hdr_size * 4;
// RGB8 triplets, red fastest.
inline constexpr unsigned raw_size = 32;
inline constexpr std::size_t raw_bytes = std::size_t{raw_size} * raw_size * raw_size * 3;

inline constexpr std::string_view folder = "materials/correction/";

// ASC CDL on exposed linear RGB, before the tone mapper: (rgb * slope + offset) ^ power, then saturation.
struct Grade
{
    std::array<double, 3> slope{1, 1, 1}, offset{}, power{1, 1, 1};
    double saturation{1};
    bool operator==(const Grade &) const = default;
};
void validate(const Grade &grade); // throws Error naming the bad value

Bytes neutral();
// The base file with the grade applied after it. An unchanged grade returns the base bytes as they are.
Bytes bake(std::span<const std::uint8_t> base, const Grade &grade);
// By extension: .raw_hdr, .raw or .cube. The last 2 hold colors as displayed; the S3 tone curve is taken out or put in.
Bytes to_hdr(std::span<const std::uint8_t> file, std::string_view extension);
Bytes from_hdr(std::span<const std::uint8_t> hdr, std::string_view extension);

struct Report
{
    std::uint32_t header{};
    bool alpha{};             // some texel has alpha bits; the game ignores them
    double largest_change{};  // largest channel difference from the neutral table, 0 to 1 of the stored range
};
Report inspect(std::span<const std::uint8_t> hdr); // throws Error when the game would refuse the file

// Entity side. The grade is stored on the entity, so it is undone, saved, copied and packaged with it.
inline constexpr const char *base_key = "_resource_grade_base", *slope_key = "_resource_grade_slope",
                            *offset_key = "_resource_grade_offset", *power_key = "_resource_grade_power",
                            *saturation_key = "_resource_grade_saturation";
bool graded(const map::Entity &entity);
Grade read_grade(const map::Entity &entity); // throws Error on an unreadable key
std::vector<std::pair<std::string, std::string>> grade_properties(const Grade &grade);
// Forward slashes; throws Error unless the name is a file in the correction folder that the game can take.
std::string route(std::string name);
bool is_hdr(std::string_view route);
// The game root from a game folder or its paks folders.
std::filesystem::path game_root(std::filesystem::path folder);
// The loose file in the game folder, else in an installed mod; empty when there is none.
std::filesystem::path find_loose(const std::filesystem::path &game, std::string_view route);
// Bytes of the entity's `filename`: baked when it has a grade, otherwise the loaded file. `load` returns no bytes for
// a file it cannot find; so does this when an ungraded file is missing.
Bytes entity_file(const map::Entity &entity, const std::function<Bytes(const std::string &route)> &load);
// The file name of edited colors: made from the grade and the starting file (its name and bytes, none for unchanged
// colors), so other colors always have another name. made_route: whether a name is one of these, not the user's own.
std::string grade_route(const map::Entity &entity, std::span<const std::uint8_t> base);
bool made_route(std::string_view route);
// The file name of imported colors: the name of their file and what they hold.
std::string import_route(std::string_view stem, std::span<const std::uint8_t> hdr);
void write_new(const std::filesystem::path &path, std::span<const std::uint8_t> bytes, bool replace);

int run_cli(const std::vector<std::string> &args);
void self_test();
} // namespace rsr::color_lut
