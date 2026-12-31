#include "formats/rb_audio_zones_scripts.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

namespace rsr::map::audio_zones
{
namespace
{
std::string folded(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return s;
}
void check(const Definition &d)
{
    // Text must stay a valid single-line Squirrel/soundscape string literal; length and counts follow the data.
    auto safe = [](std::string_view s) {
        return s.find("//") == s.npos && std::all_of(s.begin(), s.end(), [](unsigned char c) {
                   return c >= 32 && c < 127 && c != '"' && c != '\\' && c != '{' && c != '}';
               });
    };
    if (d.name.empty() || !safe(d.name) || d.name.front() == ' ' || d.name.back() == ' ' || !safe(d.loop) ||
        (!d.loop.empty() && (d.loop.front() == ' ' || d.loop.back() == ' ')))
        throw std::runtime_error(
            "Give the soundscape a name. The name and the loop event cannot hold quotes or start or end with a space.");
    if (!d.automatic)
    {
        if (!d.loop.empty())
            throw std::runtime_error("A soundscape without automatic DSP cannot have a loop event. Turn on automatic DSP or clear the loop.");
        return;
    }
    double mix{};
    const auto end = d.mix.data() + d.mix.size();
    const auto parsed = std::from_chars(d.mix.data(), end, mix, std::chars_format::fixed);
    if (d.mix.find_first_not_of("0123456789.") != d.mix.npos || parsed.ec != std::errc{} || parsed.ptr != end ||
        !std::isfinite(mix) || mix < 0 || mix > 1)
        throw std::runtime_error("DSP mix must be a decimal from 0 to 1.");
}
}

// Reader for the shipped S3 profile. The game indexes nonempty
// top-level blocks. It does not establish a general playback grammar.
std::vector<Definition> parse_stock(std::string_view input)
{
    auto skip = [&] {
        while (!input.empty())
        {
            if (input.starts_with("//"))
                input.remove_prefix(std::min(input.size(), input.find('\n')));
            else if (std::string_view(" \t\r\n").find(input.front()) != input.npos)
                input.remove_prefix(1);
            else
                break;
        }
    };
    auto token = [&] {
        skip();
        if (!input.starts_with('"'))
            throw std::runtime_error("This soundscape script cannot be read: a name or value is not in quotes.");
        input.remove_prefix(1);
        auto end = input.find('"');
        if (end == input.npos)
            throw std::runtime_error("This soundscape script cannot be read: a closing quote is missing.");
        std::string text(input.substr(0, end));
        input.remove_prefix(end + 1);
        return text;
    };
    std::vector<Definition> rows;
    skip();
    while (!input.empty())
    {
        Definition row;
        row.name = token();
        skip();
        if (!input.starts_with('{'))
            throw std::runtime_error("Missing block for " + row.name);
        input.remove_prefix(1);
        std::set<std::string> keys;
        for (;;)
        {
            skip();
            if (input.starts_with('}'))
                break;
            auto key = folded(token());
            auto value = token();
            if (!keys.insert(key).second)
                throw std::runtime_error("Repeated field in " + row.name);
            if (key == "dsp" && (value == "1" || value == "0"))
                row.automatic = value == "1";
            else if (key == "dsp_volume")
                row.mix = value;
            else if (key == "playlooping" && !value.empty())
                row.loop = value;
            else
                throw std::runtime_error("Season 3 has no such setting or value in soundscape " + row.name + " (" + key + ")");
        }
        input.remove_prefix(1);
        if (!keys.contains("dsp") || keys.contains("dsp_volume") != row.automatic)
            throw std::runtime_error("The DSP settings cannot be read in soundscape " + row.name);
        check(row);
        rows.push_back(std::move(row));
        skip();
    }
    if (rows.empty())
        throw std::runtime_error("No soundscapes in installed script.");
    return rows;
}

std::vector<Definition> definitions(const Document &doc)
{
    std::vector<Definition> out;
    std::set<std::string> seen;
    if (doc.entities.empty())
        return out;
    for (const auto &[key, value] : doc.entities.front().properties)
    {
        if (!key.starts_with(prefix))
            continue;
        auto split = value.find(' ');
        Definition d{key.substr(prefix.size()), value.substr(0, split),
                     split == value.npos ? std::string{} : value.substr(split + 1)};
        if (value == "off")
        {
            d.automatic = false;
            d.mix = "1.0";
        }
        check(d);
        if (!seen.insert(folded(d.name)).second)
            throw std::runtime_error("Duplicate soundscape name " + d.name);
        out.push_back(std::move(d));
    }
    return out;
}

Files compile(const Document &doc, std::string_view map)
{
    // S3 platform/scripts/audio/audio_soundscapes.txt uses automatic DSP 1,
    // dsp_volume and an optional scalar playlooping. Its sibling manifest
    // references the stock script by a scripts/audio relative path.
    auto rows = definitions(doc);
    if (rows.empty())
        return {};
    if (map.empty() ||
        map.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != map.npos)
        throw std::runtime_error("The map name can only hold letters, digits and _ to compile soundscapes.");
    // The game loads manifest entries first, then this optional
    // file unless already listed. Never shadow the shared manifest.
    const auto path = "scripts/soundscapes_" + std::string(map) + ".txt";
    std::string script;
    for (const auto &d : rows)
    {
        // The stock "Nothing" block has only dsp 0.
        if (!d.automatic)
        {
            script += "\"" + d.name + "\"\n{\n\t\"dsp\" \"0\"\n}\n";
            continue;
        }
        script += "\"" + d.name + "\"\n{\n\t\"dsp\" \"1\"\n\t\"dsp_volume\" \"" + d.mix + "\"\n";
        if (!d.loop.empty())
            script += "\t\"playlooping\" \"" + d.loop + "\"\n";
        script += "}\n";
    }
    return {{path, std::move(script)}};
}

bool update(Editor &editor, const Panel &p, bool remove, std::string &error)
{
    try
    {
        if (!remove)
            check(p.draft);
        if ((remove && p.original.empty()) || (!p.original.empty() && editor.revision() != p.revision))
            throw std::runtime_error("Map changed. Reload the soundscape definition.");
        auto next = editor.document();
        auto &props = next.entities.at(0).properties;
        if (!p.original.empty())
        {
            const auto key = std::string(prefix) + p.original;
            if (std::erase_if(props, [&](const auto &kv) { return kv.first == key; }) != 1)
                throw std::runtime_error("Soundscape definition disappeared.");
            for (auto &e : next.entities)
            {
                auto cls = e.property("classname");
                if (cls != "env_soundscape" && cls != "env_soundscape_triggerable")
                    continue;
                if (folded(e.property("soundscape")) != folded(p.original))
                    continue;
                if (remove)
                    throw std::runtime_error("Reassign soundscape entity " + std::to_string(e.id) +
                                             " before removing this definition.");
                e.set_property("soundscape", p.draft.name);
            }
        }
        if (!remove)
            props.emplace_back(std::string(prefix) + p.draft.name,
                               !p.draft.automatic ? "off"
                                                  : p.draft.mix + (p.draft.loop.empty() ? "" : " " + p.draft.loop));
        (void)definitions(next);
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
