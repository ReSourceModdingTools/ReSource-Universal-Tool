#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "plugin_mods.hpp"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace modfiles
{
std::wstring wide(std::string_view utf8)
{
    const auto size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), size);
    return out;
}
fs::path pathOf(std::string_view utf8)
{
    return fs::path(wide(utf8));
}
std::string readText(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open " + text(path));
    std::ostringstream out;
    out << in.rdbuf();
    auto value = out.str();
    if (value.starts_with("\xEF\xBB\xBF"))
        value.erase(0, 3);
    return value;
}
std::string lower(std::string_view value)
{
    std::string out(value);
    for (auto &c : out)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
std::string text(const fs::path &path)
{
    const auto value = path.generic_u8string();
    return {reinterpret_cast<const char *>(value.data()), value.size()};
}
std::string gameName(std::string_view name)
{
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    if (name.size() > 2 && slash(name[0]) && slash(name[1]))
        if (const auto end = name.find_first_of("/\\", 2); end != name.npos)
            name.remove_prefix(end + 1);
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i)
    {
        if (!slash(name[i]))
            out += char(std::tolower(static_cast<unsigned char>(name[i])));
        else if (out == ".")
            out.clear();
        else if (!out.empty() && out.back() != '/')
            out += '/';
    }
    return out;
}
bool matches(std::string_view pattern, std::string_view name)
{
    std::size_t p = 0, n = 0, star = pattern.npos, retry = 0;
    while (n < name.size())
    {
        if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            retry = n;
        }
        else if (p < pattern.size() && pattern[p] == name[n])
            ++p, ++n;
        else if (star != pattern.npos)
        {
            p = star + 1;
            n = ++retry;
        }
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

std::map<std::string, std::string> readVdf(const fs::path &path, std::string_view header)
{
    const auto input = readText(path);
    std::map<std::string, std::string> out;
    std::string key;
    bool haveKey = false, inside = false;
    int depth = 0;
    const auto space = [&](std::size_t i) { return std::isspace(static_cast<unsigned char>(input[i])) != 0; };
    for (std::size_t i = 0; i < input.size();)
    {
        if (space(i))
        {
            ++i;
            continue;
        }
        if (input.compare(i, 2, "//") == 0)
        {
            i = (std::min)(input.find('\n', i), input.size());
            continue;
        }
        if (input[i] == '{' || input[i] == '}')
        {
            if (input[i++] == '{')
            {
                if (depth++ == 0)
                    inside = haveKey && lower(key) == header;
            }
            else if (--depth < 0)
                throw std::runtime_error(text(path) + " closes a brace that was not opened");
            haveKey = false;
            continue;
        }
        std::string token;
        if (input[i] == '"')
        {
            for (++i; i < input.size() && input[i] != '"'; ++i)
            {
                if (input[i] == '\\' && i + 1 < input.size() && (input[i + 1] == '"' || input[i + 1] == '\\'))
                    ++i;
                token += input[i];
            }
            if (i++ >= input.size())
                throw std::runtime_error(text(path) + " has text without a closing quote");
        }
        else
            while (i < input.size() && !space(i) && input[i] != '{' && input[i] != '}')
                token += input[i++];
        if (!haveKey)
        {
            key = std::move(token);
            haveKey = true;
            continue;
        }
        if (depth == 1 && inside)
            out.emplace(lower(key), std::move(token));
        haveKey = false;
    }
    if (depth)
        throw std::runtime_error(text(path) + " has a brace that is not closed");
    return out;
}

std::vector<fs::path> modFolders(const fs::path &mods, const Log &log)
{
    std::vector<fs::path> found, open{mods};
    while (!open.empty())
    {
        const auto folder = std::move(open.back());
        open.pop_back();
        std::error_code error;
        for (fs::directory_iterator at(folder, error), end; !error && at != end; at.increment(error))
        {
            std::error_code ignored;
            const auto attributes = GetFileAttributesW(at->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
                attributes & FILE_ATTRIBUTE_REPARSE_POINT)
                continue;
            (fs::is_regular_file(at->path() / "mod.vdf", ignored) ? found : open).push_back(at->path());
        }
        if (error)
            log("FAIL the folder " + text(folder) + " could not be read completely: " + error.message());
    }
    std::sort(found.begin(), found.end());
    return found;
}

std::vector<Root> findRoots(const fs::path &game, const std::vector<std::string> &extra, const Log &log)
{
    std::vector<Root> out;
    const auto mods = game / "mods";
    std::error_code error;
    std::map<std::string, std::string> states;
    if (fs::is_regular_file(mods / "mods.vdf", error))
    {
        try
        {
            states = readVdf(mods / "mods.vdf", "modlist");
        }
        catch (const std::exception &problem)
        {
            log(std::string("the list of enabled mods could not be read, so no mod is used: ") + problem.what());
            return out;
        }
    }
    std::set<std::string> ids;
    fs::recursive_directory_iterator at(mods, fs::directory_options::skip_permission_denied, error), end;
    while (!error && at != end)
    {
        const auto &entry = *at;
        std::error_code ignored;
        if (entry.is_regular_file(ignored) && lower(text(entry.path().filename())) == "mod.vdf")
        {
            try
            {
                const auto info = readVdf(entry.path(), "mod");
                const auto id = info.find("id");
                if (id == info.end() || id->second.empty())
                    log(text(entry.path()) + " has no id, so this mod is not used");
                else
                {
                    auto unique = lower(id->second);
                    const auto state = states.find(unique);
                    std::replace(unique.begin(), unique.end(), '.', '_'); // as the SDK compares them
                    if (!ids.insert(unique).second)
                        log(text(entry.path()) + " has the id of another mod, so this one is not used");
                    else if (state == states.end() || std::atoi(state->second.c_str()) != 0)
                        out.push_back({id->second, entry.path().parent_path(), {}, true});
                }
            }
            catch (const std::exception &problem)
            {
                log(std::string("a mod is not used: ") + problem.what());
            }
        }
        at.increment(error);
    }
    if (error && fs::exists(mods))
        log("the mods folder could not be read completely: " + error.message());
    for (const auto &name : extra)
    {
        const auto path = (game / pathOf(name)).lexically_normal();
        std::error_code ignored;
        if (fs::is_directory(path, ignored))
            out.push_back({name, path, {}});
        else
            log("the extra folder " + name + " does not exist");
    }
    return out;
}
void scan(Root &root, const Log &log)
{
    root.files.clear();
    std::error_code error;
    fs::recursive_directory_iterator at(root.path, fs::directory_options::skip_permission_denied, error), end;
    while (!error && at != end)
    {
        std::error_code ignored;
        if (at->is_regular_file(ignored))
        {
            FileState state;
            state.size = at->file_size(ignored);
            state.time = at->last_write_time(ignored).time_since_epoch().count();
            state.path = text(at->path().lexically_relative(root.path));
            auto name = gameName(state.path);
            root.files.emplace(std::move(name), std::move(state));
        }
        at.increment(error);
    }
    if (error)
        log(root.id + " could not be read completely: " + error.message());
}

Code::Code(const fs::path &executable)
{
    std::ifstream in(executable, std::ios::binary);
    const auto read = [&](std::uint64_t at, std::size_t size) {
        std::vector<std::uint8_t> out(size);
        in.seekg(std::streamoff(at));
        if (size && !in.read(reinterpret_cast<char *>(out.data()), std::streamsize(size)))
            throw std::runtime_error(text(executable) + " cannot be read as a program");
        return out;
    };
    const auto dos = read(0, sizeof(IMAGE_DOS_HEADER));
    const auto pe = std::uint64_t(get<IMAGE_DOS_HEADER>(dos.data()).e_lfanew);
    const auto file = get<IMAGE_FILE_HEADER>(read(pe + 4, sizeof(IMAGE_FILE_HEADER)).data());
    const auto table = pe + 4 + sizeof(IMAGE_FILE_HEADER) + file.SizeOfOptionalHeader;
    for (unsigned i = 0; i < file.NumberOfSections; ++i)
    {
        const auto section =
            get<IMAGE_SECTION_HEADER>(read(table + i * sizeof(IMAGE_SECTION_HEADER), sizeof(IMAGE_SECTION_HEADER)).data());
        if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
            sections_.push_back({section.VirtualAddress, read(section.PointerToRawData, section.SizeOfRawData)});
    }
}
std::optional<std::uint32_t> Code::find(std::string_view pattern) const
{
    std::vector<int> want;
    std::istringstream in{std::string(pattern)};
    for (std::string token; in >> token;)
        want.push_back(token == "??" ? -1 : std::stoi(token, nullptr, 16));
    std::optional<std::uint32_t> found;
    for (const auto &section : sections_)
        for (auto at = section.bytes.begin(); at != section.bytes.end();)
        {
            at = std::search(at, section.bytes.end(), want.begin(), want.end(),
                             [](std::uint8_t byte, int value) { return value < 0 || byte == value; });
            if (at == section.bytes.end())
                break;
            if (found)
                return std::nullopt;
            found = section.address + std::uint32_t(at++ - section.bytes.begin());
        }
    return found;
}
}
