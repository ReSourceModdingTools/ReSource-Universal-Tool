#include "formats/map_audio_entities.hpp"
#include "formats/map_audio_point.hpp"
#include "foundation/map_vpk_source.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>
namespace rsr::map
{
namespace audio_zones
{
namespace
{
// RSON tokens: braces, brackets, colons, quoted text and bare words. // and /* */ are comments.
struct Tokens
{
    std::string_view text;
    std::string_view value;
    char kind = 0; // punctuation itself, '"' quoted, 'w' word, 0 end
    explicit Tokens(std::string_view input) : text(input) { next(); }
    void next()
    {
        for (;;)
        {
            const auto start = text.find_first_not_of(" \t\r\n,");
            text.remove_prefix(std::min(start, text.size()));
            if (text.starts_with("/*"))
            {
                const auto end = text.find("*/", 2);
                if (end == text.npos)
                    throw std::runtime_error("comment without an end");
                text.remove_prefix(end + 2);
            }
            else if (text.starts_with("//"))
                text.remove_prefix(std::min(text.find('\n'), text.size()));
            else
                break;
        }
        kind = 0;
        value = {};
        if (text.empty())
            return;
        if (std::string_view("{}[]:").find(text.front()) != std::string_view::npos)
        {
            kind = text.front();
            value = text.substr(0, 1);
            text.remove_prefix(1);
        }
        else if (text.front() == '"')
        {
            const auto end = text.find('"', 1);
            if (end == text.npos)
                throw std::runtime_error("text without a closing quote");
            kind = '"';
            value = text.substr(1, end - 1);
            text.remove_prefix(end + 1);
        }
        else
        {
            const auto end = std::min(text.find_first_of(" \t\r\n,{}[]:\""), text.size());
            kind = 'w';
            value = text.substr(0, end);
            text.remove_prefix(end);
        }
    }
    std::string take(char wanted, const char *what)
    {
        if (kind != wanted)
            throw std::runtime_error(std::string("expected ") + what +
                                     (value.empty() ? std::string(" before the end") : " before " + std::string(value)));
        std::string out(value);
        next();
        return out;
    }
    std::string key()
    {
        if (kind != 'w' && kind != '"')
            throw std::runtime_error("expected a key" + (value.empty() ? std::string{} : " before " + std::string(value)));
        std::string out(value);
        next();
        take(':', "a colon");
        return out;
    }
};
std::string read_text(const std::filesystem::path &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("not found");
    std::string body((std::istreambuf_iterator<char>(in)), {});
    if (in.bad())
        throw std::runtime_error("could not be read");
    return body;
}
template <class Row> const Row *named(const std::vector<Row> &rows, std::string_view name)
{
    const auto wanted = lower(std::string(name));
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const auto &row) { return lower(row.name) == wanted; });
    return at == rows.end() ? nullptr : &*at;
}
}
std::vector<Environment> parse_environments(std::string_view input)
{
    std::vector<Environment> out;
    Tokens in(input);
    while (in.kind)
    {
        in.take('{', "{");
        // Overrides apply after the inherited copy, wherever the inherit key stands in the entry.
        Environment own;
        bool roof = false, suffixes = false, event = false;
        while (in.kind != '}')
        {
            const auto key = in.key();
            if (key == "name")
                own.name = in.take('"', "a quoted name");
            else if (key == "inherit")
                own.inherit = in.take('"', "a quoted name");
            else if (key == "listener_play_event")
                own.listener_play_event = in.take('"', "a quoted event"), event = true;
            else if (key == "allow_roof")
            {
                const auto word = in.take('w', "true or false");
                if (word != "true" && word != "false" && word != "1" && word != "0")
                    throw std::runtime_error("allow_roof is neither true nor false");
                own.allow_roof = word == "true" || word == "1";
                roof = true;
            }
            else if (key == "emitter_suffixes")
            {
                in.take('[', "[");
                while (in.kind != ']')
                    own.suffixes.push_back(in.take('"', "a quoted suffix"));
                in.next();
                suffixes = true;
            }
            else if (key == "emitter_controllers" || key == "listener_controllers")
            {
                auto &values = key.front() == 'e' ? own.emitter : own.listener;
                in.take('{', "{");
                while (in.kind != '}')
                {
                    auto name = in.key();
                    const auto number = in.take('w', "a number");
                    double value{};
                    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), value);
                    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size())
                        throw std::runtime_error(name + " is not a number");
                    values.emplace_back(std::move(name), value);
                }
                in.next();
            }
            else
                throw std::runtime_error("unknown key " + key);
        }
        in.next();
        if (own.name.empty())
            throw std::runtime_error("an environment has no name");
        if (out.empty())
        {
            if (own.name != "default")
                throw std::runtime_error("the first environment must be default");
            out.push_back(std::move(own));
            continue;
        }
        const auto *parent = own.inherit.empty() ? &out.front() : named(out, own.inherit);
        if (!parent)
            throw std::runtime_error(own.name + " inherits " + own.inherit + ", which is not defined before it");
        Environment full = *parent;
        full.name = own.name;
        full.inherit = own.inherit;
        if (roof)
            full.allow_roof = own.allow_roof;
        if (suffixes)
            full.suffixes = std::move(own.suffixes);
        if (event)
            full.listener_play_event = std::move(own.listener_play_event);
        const auto merge = [](Environment::Controllers &into, Environment::Controllers &from) {
            for (auto &[name, value] : from)
            {
                const auto at = std::find_if(into.begin(), into.end(), [&](const auto &kv) { return kv.first == name; });
                if (at == into.end())
                    into.emplace_back(std::move(name), value);
                else
                    at->second = value;
            }
        };
        merge(full.emitter, own.emitter);
        merge(full.listener, own.listener);
        out.push_back(std::move(full));
    }
    if (out.empty())
        throw std::runtime_error("no environments in the file");
    return out;
}
const Environment *Library::environment(std::string_view name) const
{
    return named(environments, name);
}
const Definition *Library::soundscape(std::string_view name) const
{
    return named(soundscapes, name);
}
Library read_library(std::filesystem::path folder)
{
    Library out;
    if (folder.empty())
    {
        const auto game = environment_game_folder();
        if (game.empty())
        {
            out.problems.push_back("No game folder is set, so no soundscapes or environments can be listed.");
            return out;
        }
        folder = game / "platform" / "scripts" / "audio";
    }
    out.folder = folder;
    const auto problem = [&](const std::filesystem::path &file, const std::exception &e) {
        out.problems.push_back(path_text(file) + "  " + e.what());
    };
    const auto environments = folder / "environments.rson";
    try
    {
        out.environments = parse_environments(read_text(environments));
    }
    catch (const std::exception &e)
    {
        problem(environments, e);
    }
    // The manifest names the soundscape scripts by path from the folder that holds scripts.
    std::vector<std::filesystem::path> files;
    const auto manifest = folder / "audio_soundscapes_manifest.txt";
    try
    {
        const auto body = read_text(manifest);
        for (Tokens in(body); in.kind;)
        {
            const bool file = in.kind == '"' && lower(std::string(in.value)) == "file";
            in.next();
            if (file)
                files.push_back(folder.parent_path().parent_path() / path_utf8(in.take('"', "a quoted file")));
        }
    }
    catch (const std::exception &e)
    {
        problem(manifest, e);
        files.push_back(folder / "audio_soundscapes.txt");
    }
    for (const auto &file : files)
        try
        {
            for (auto &row : parse_stock(read_text(file)))
                if (!out.soundscape(row.name))
                    out.soundscapes.push_back(std::move(row));
        }
        catch (const std::exception &e)
        {
            problem(file, e);
        }
    const auto by_name = [](const auto &a, const auto &b) { return lower(a.name) < lower(b.name); };
    std::sort(out.environments.begin(), out.environments.end(), by_name);
    std::sort(out.soundscapes.begin(), out.soundscapes.end(), by_name);
    return out;
}
}
namespace
{
constexpr std::string_view segment_prefix = "polyline_segment_";
}
bool parse_audio_segment(std::string_view text, Vec3 &start, Vec3 &end)
{
    double n[6];
    const auto skip = [&] {
        const auto at = text.find_first_not_of(" \t");
        text.remove_prefix(std::min(at, text.size()));
    };
    const auto symbol = [&](char wanted) {
        skip();
        if (!text.starts_with(wanted))
            return false;
        text.remove_prefix(1);
        return true;
    };
    for (int point = 0; point < 2; ++point)
    {
        if (!symbol('('))
            return false;
        for (int axis = 0; axis < 3; ++axis)
        {
            skip();
            auto &value = n[point * 3 + axis];
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec != std::errc{} || !std::isfinite(value))
                return false;
            text.remove_prefix(std::size_t(parsed.ptr - text.data()));
        }
        if (!symbol(')'))
            return false;
    }
    skip();
    if (!text.empty())
        return false;
    start = {n[0], n[1], n[2]};
    end = {n[3], n[4], n[5]};
    return true;
}
std::string audio_segment_text(Vec3 start, Vec3 end)
{
    std::string out;
    const auto number = [&](double value) {
        char text[32];
        const auto written = std::to_chars(text, text + sizeof text, value + 0.0);
        out.append(text, written.ptr);
    };
    for (const auto &p : {start, end})
    {
        out += out.empty() ? "(" : " (";
        number(p.x), out += ' ', number(p.y), out += ' ', number(p.z);
        out += ')';
    }
    return out;
}
std::vector<AudioSegment> audio_path(const AudioProperties &properties, std::vector<std::string> *unreadable)
{
    std::vector<std::pair<std::uint64_t, AudioSegment>> found;
    for (const auto &[key, value] : properties)
    {
        if (!key.starts_with(segment_prefix))
            continue;
        std::uint64_t number{};
        const auto *first = key.data() + segment_prefix.size(), *last = key.data() + key.size();
        const auto parsed = std::from_chars(first, last, number);
        AudioSegment row{key};
        if (parsed.ec == std::errc{} && parsed.ptr == last && parse_audio_segment(value, row.start, row.end))
            found.emplace_back(number, std::move(row));
        else if (unreadable)
            unreadable->push_back(key);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<AudioSegment> out;
    for (auto &[_, row] : found)
        out.push_back(std::move(row));
    return out;
}
std::vector<Vec3> audio_path_points(const std::vector<AudioSegment> &segments)
{
    std::vector<Vec3> out;
    for (const auto &s : segments)
    {
        if (out.empty())
            out.push_back(s.start);
        else if (out.back().x != s.start.x || out.back().y != s.start.y || out.back().z != s.start.z)
            return {};
        out.push_back(s.end);
    }
    return out;
}
void set_audio_path_points(AudioProperties &properties, const std::vector<Vec3> &points)
{
    const auto segments = audio_path(properties);
    std::erase_if(properties, [&](const auto &kv) {
        return std::any_of(segments.begin(), segments.end(), [&](const auto &s) { return s.key == kv.first; });
    });
    for (std::size_t i = 1; i < points.size(); ++i)
        properties.emplace_back(std::string(segment_prefix) + std::to_string(i - 1),
                                      audio_segment_text(points[i - 1], points[i]));
}
}
