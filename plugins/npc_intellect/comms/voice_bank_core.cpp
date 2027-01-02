#include "voice_bank_core.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

namespace npci
{
namespace
{
constexpr const char* kFormat = "npc-intellect-voice-bank-v1";
constexpr const char* kPackFormat = "resource-mod-pack-v1"; // written by modules/ReDeploy/scripts/universal_mod_packs.py
constexpr const char* kPackReceipt = "pack.json";

char folded(char letter)
{
    if (letter == '/')
        return '\\';
    return static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
}

// A name the bank list can hold as it is: the list is text with the name in quotes.
bool plain_name(std::string_view name)
{
    if (name.empty())
        return false;
    for (const char letter : name)
        if (!std::isalnum(static_cast<unsigned char>(letter)) && letter != '_' && letter != '-' && letter != '.')
            return false;
    return true;
}

struct Sha256
{
    std::array<std::uint32_t, 8> state{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                       0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

    static std::uint32_t turn(std::uint32_t value, int by)
    {
        return (value >> by) | (value << (32 - by));
    }

    void block(const unsigned char* in)
    {
        static constexpr std::array<std::uint32_t, 64> k{
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = (std::uint32_t{in[4 * i]} << 24) | (std::uint32_t{in[4 * i + 1]} << 16) |
                   (std::uint32_t{in[4 * i + 2]} << 8) | std::uint32_t{in[4 * i + 3]};
        for (std::size_t i = 16; i < 64; ++i)
        {
            const std::uint32_t low = turn(w[i - 15], 7) ^ turn(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t high = turn(w[i - 2], 17) ^ turn(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + low + w[i - 7] + high;
        }
        std::array<std::uint32_t, 8> v = state;
        for (std::size_t i = 0; i < 64; ++i)
        {
            const std::uint32_t one = v[7] + (turn(v[4], 6) ^ turn(v[4], 11) ^ turn(v[4], 25)) +
                                      ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const std::uint32_t two =
                (turn(v[0], 2) ^ turn(v[0], 13) ^ turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            v = {one + two, v[0], v[1], v[2], v[3] + one, v[4], v[5], v[6]};
        }
        for (std::size_t i = 0; i < 8; ++i)
            state[i] += v[i];
    }
};
} // namespace

bool inside_game(std::string_view path)
{
    if (path.empty() || path.front() == '\\' || path.front() == '/' || path.find(':') != std::string_view::npos)
        return false;
    std::size_t at = 0;
    while (at <= path.size())
    {
        const std::size_t end = std::min(path.find_first_of("\\/", at), path.size());
        const std::string_view part = path.substr(at, end - at);
        if (part.empty() || part == "." || part == "..")
            return false;
        at = end + 1;
    }
    return true;
}

bool same_game_path(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
        return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (folded(left[i]) != folded(right[i]))
            return false;
    return true;
}

std::string bank_list_text(const std::vector<std::string>& banks)
{
    std::string out;
    for (const std::string& bank : banks)
        out += "{\n    name: \"" + bank + "\"\n}\n";
    return out;
}

bool read_voice_bank(std::string_view text_in, VoiceBank& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back(error);
        return false;
    }
    std::string format;
    if (!document.IsObject() || !text(document, "format", format) || format != kFormat)
    {
        problems.push_back(std::string("is not a list of the format ") + kFormat);
        return false;
    }
    VoiceBank bank;
    const Json* const stock = member(document, "stock_project");
    std::int64_t size = 0;
    if (!text(document, "project", bank.project) || !text(document, "bank_list", bank.bank_list) || !stock ||
        !text(*stock, "file", bank.stock_file) || !text(*stock, "sha256", bank.stock_sha256) ||
        !integer(*stock, "size", size) || size <= 0)
    {
        problems.push_back("needs project, bank_list and stock_project with file, size and sha256");
        return false;
    }
    bank.stock_size = static_cast<std::uint64_t>(size);
    bank.banks = texts(document, "banks");
    bank.files = texts(document, "files");
    if (bank.banks.empty())
    {
        problems.push_back("names no bank");
        return false;
    }
    for (const std::string& name : bank.banks)
        if (!plain_name(name))
        {
            problems.push_back("the bank name " + name + " cannot stand in a bank list");
            return false;
        }
    std::vector<const std::string*> paths{&bank.project, &bank.stock_file, &bank.bank_list};
    for (const std::string& file : bank.files)
        paths.push_back(&file);
    for (const std::string* const path : paths)
        if (!inside_game(*path))
        {
            problems.push_back("the path " + *path + " is not inside the game folder");
            return false;
        }
    out = std::move(bank);
    return true;
}

ModFile mod_file(const std::filesystem::path& game, const std::string& route)
{
    ModFile out;
    out.path = game / route;
    const std::size_t first = route.find_first_of("\\/");
    const std::size_t second = first == std::string::npos ? first : route.find_first_of("\\/", first + 1);
    if (second == std::string::npos)
        return out;
    const std::filesystem::path mods = game / route.substr(0, first);
    const std::string folder = route.substr(first + 1, second - first - 1);
    const std::string rest = route.substr(second + 1);
    std::error_code error;
    if (std::filesystem::is_directory(mods / folder, error))
        return out;
    for (std::filesystem::directory_iterator at(mods, error), end; !error && at != end; at.increment(error))
    {
        std::ifstream file(at->path() / kPackReceipt, std::ios::binary);
        if (!file)
            continue;
        const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        rapidjson::Document receipt;
        std::string problem, format;
        if (!parse_json(content, receipt, problem) || !receipt.IsObject() || !text(receipt, "format", format) ||
            format != kPackFormat)
            continue;
        const Json* const parts = member(receipt, "parts");
        if (!parts || !parts->IsArray())
            continue;
        for (const Json& part : parts->GetArray())
        {
            std::string name;
            if (!part.IsObject() || !text(part, "folder", name) || !same_game_path(name, folder))
                continue;
            out.pack = at->path().filename().string();
            const Json* const on = member(part, "on");
            out.on = !on || !on->IsBool() || on->GetBool();
            out.path = at->path() / rest;
            // The pack can have the file by another name.
            if (const Json* const links = member(receipt, "links"); links && links->IsObject())
                for (const auto& link : links->GetObject())
                    if (link.value.IsString() && same_game_path(link.value.GetString(), name + "/" + rest))
                        out.path = at->path() / link.name.GetString();
            return out;
        }
    }
    return out;
}

std::string place_voice_bank(VoiceBank& bank, const std::filesystem::path& game)
{
    std::vector<std::string*> routes{&bank.bank_list};
    for (std::string& file : bank.files)
        routes.push_back(&file);
    std::string off;
    for (std::string* const route : routes)
    {
        const ModFile found = mod_file(game, *route);
        if (found.pack.empty())
            continue;
        if (!found.on && off.empty())
            off = *route + " belongs to a part of " + found.pack + " that is switched off";
        *route = found.path.lexically_relative(game).string();
    }
    return off;
}

bool other_bank_list(const std::filesystem::path& list, const std::vector<std::string>& banks)
{
    std::ifstream file(list, std::ios::binary);
    if (!file)
        return false;
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return content.find_first_not_of(" \t\r\n") != std::string::npos && content != bank_list_text(banks);
}

std::string sha256_hex(const unsigned char* bytes, std::size_t size)
{
    Sha256 hash;
    std::size_t at = 0;
    for (; at + 64 <= size; at += 64)
        hash.block(bytes + at);
    // The rest, the end mark, and the length in bits in the last 8 bytes of a block.
    std::array<unsigned char, 128> tail{};
    const std::size_t rest = size - at;
    if (rest)
        std::memcpy(tail.data(), bytes + at, rest);
    tail[rest] = 0x80;
    const std::size_t blocks = rest + 9 > 64 ? 2 : 1;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    for (std::size_t i = 0; i < 8; ++i)
        tail[blocks * 64 - 1 - i] = static_cast<unsigned char>(bits >> (8 * i));
    for (std::size_t i = 0; i < blocks; ++i)
        hash.block(tail.data() + 64 * i);
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const std::uint32_t word : hash.state)
        for (int shift = 28; shift >= 0; shift -= 4)
            out.push_back(digits[(word >> shift) & 15]);
    return out;
}

std::string why_not_usable(const VoiceBank& bank, const std::filesystem::path& game)
{
    std::error_code error;
    for (const std::string& file : bank.files)
        if (!std::filesystem::is_regular_file(game / file, error))
            return file + " is not there";
    if (!std::filesystem::is_regular_file(game / bank.project, error))
        return bank.project + " is not there";
    // Byte for byte: this is not a text file.
    std::ifstream file(game / bank.stock_file, std::ios::binary);
    if (!file)
        return bank.stock_file + " cannot be read";
    const std::string stock((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (stock.size() != bank.stock_size ||
        sha256_hex(reinterpret_cast<const unsigned char*>(stock.data()), stock.size()) != bank.stock_sha256)
        return bank.stock_file + " is not the file the voice bank was made for";
    return {};
}
} // namespace npci
