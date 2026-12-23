#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Text file kinds of a game or mod folder, driven by profiles/textdata/file-kinds.json, plus the UTF-16 text
// conversion and the bracket and quote check the kinds need.
namespace rsr::textkind
{
enum class Escapes
{
    Never,
    Always,
    Either, // the files of this language exist with both readings
};
struct Language
{
    std::string id;
    std::vector<std::string> line_comments, quotes;
    std::vector<std::pair<std::string, std::string>> block_comments;
    std::vector<std::pair<char, char>> pairs;
    Escapes escapes = Escapes::Never;
    bool block_optional = false, structured = false, compiled = false;
};
struct Rule
{
    std::vector<std::string> extensions, paths, first_tokens; // lower case
};
struct Kind
{
    std::string id, label, editor;
    std::size_t language = 0;
    bool compile = false, binary = false;
    std::vector<Rule> rules;
};
struct Profile
{
    std::size_t probe_bytes = 0;
    std::vector<Language> languages;
    std::vector<Kind> kinds;
    std::size_t text = 0, binary = 0; // fallback kinds
    std::string error;                // why no kinds are available
    explicit operator bool() const { return error.empty() && !kinds.empty(); }
};
Profile parse_profile(std::string_view json); // the reason of a refusal is in error
const Profile &profile();                     // the shipped profile, read once
// Reads the first bytes of a file. Called only when the path alone does not decide.
using Head = std::function<std::string()>;
std::string read_head(const std::filesystem::path &path, std::size_t bytes);
std::size_t classify(const Profile &profile, const std::filesystem::path &path, const Head &head);
std::size_t classify(const Profile &profile, const std::filesystem::path &path); // reads the file itself
// Pattern and path are lower case with forward slashes. See the profile's about text.
bool path_matches(std::string_view pattern, std::string_view path);

// UTF-16 text. A code unit without a partner survives the round trip. Empty when the bytes are no such text.
struct Utf16
{
    std::string text;
    bool big_endian = false;
};
bool has_utf16_mark(std::string_view raw);
std::optional<Utf16> decode_utf16(std::string_view raw);
std::string encode_utf16(std::string_view text, bool big_endian); // with the byte order mark

struct Problem
{
    std::size_t offset = 0, line = 0; // line is one based
    std::string message;
};
// First bracket or quote problem. Reported only when every reading the language allows fails.
std::optional<Problem> check_structure(const Language &language, std::string_view text);
}
