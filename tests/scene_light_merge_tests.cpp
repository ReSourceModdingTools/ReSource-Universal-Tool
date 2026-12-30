// Offline tests of the merge that lights the menu scene in any map.
// scene_light_merge_tests <scene folder> <maps folder> [<mod folder with lit maps>]
// <scene folder> holds what formats/menu_scene_lighting/scene_pack.py makes. Every BSP somewhere inside <maps folder>
// is merged and checked. A map that <mod folder> has lit already, by build_scene, must come out the same.
#include <algorithm>
#include <functional>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include "foundation/guid.hpp"
#include "formats/scene_light_merge.hpp"
#include "foundation/plugin_mods.hpp"
#include "plugins/rpak_only_maps/rpak_only_maps_core.hpp"

namespace
{
namespace fs = std::filesystem;
using scene_light::Bytes;
constexpr std::size_t light = 112, probe = 48, ref = 20, node = 8, maxAmbientFrames = 64, archive = 16 + 0x28 * 16,
                      gameLump = 0x23;

std::optional<Bytes> load(const fs::path &path, std::uint64_t at = 0, std::uint64_t size = ~0ull)
{
    std::error_code gone;
    const auto all = fs::file_size(path, gone);
    if (gone)
        return {};
    Bytes data(std::size_t((std::min)(size, all > at ? all - at : 0)));
    std::ifstream in(path, std::ios::binary);
    in.seekg(std::streamoff(at));
    in.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()));
    return data;
}
template <class T> T get(const Bytes &data, std::size_t at)
{
    T value;
    if (at + sizeof(T) > data.size())
        throw std::runtime_error("a record ends outside its lump");
    std::memcpy(&value, data.data() + at, sizeof(T));
    return value;
}
void need(bool ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(what);
}
// The probes a point gets: first and count, as the engine walks the tree.
std::pair<std::uint32_t, std::uint32_t> leaf(const Bytes &tree, std::size_t at, const float *point)
{
    for (int depth = 0; depth <= 64; ++depth)
    {
        const auto tag = get<std::uint32_t>(tree, at * node);
        if ((tag & 3) == 3)
            return {tag >> 2, get<std::uint32_t>(tree, at * node + 4)};
        at = (tag >> 2) + (point[tag & 3] > get<float>(tree, at * node + 4));
    }
    throw std::runtime_error("the light probe tree is too deep");
}

void validate(const scene_light::Scene &scene, const std::string &name, const scene_light::Merged &merged,
              const scene_light::ReadBsp &bsp, const scene_light::ReadFile &read)
{
    const auto old = bsp(0, scene_light::headerSize);
    const auto before = [&](unsigned id) {
        const auto size = get<std::uint32_t>(old, 20 + id * 16);
        char text[24];
        std::snprintf(text, sizeof(text), ".%04x.bsp_lump", id);
        auto data = size ? read(name + text) : std::nullopt;
        auto out = data ? *data : size ? bsp(get<std::uint32_t>(old, 16 + id * 16), size) : Bytes();
        out.resize(size);
        return out;
    };
    const auto after = [&](unsigned id) {
        char text[24];
        std::snprintf(text, sizeof(text), ".%04x.bsp_lump", id);
        const auto made = merged.files.find(name + text);
        if (made == merged.files.end())
            return before(id);
        need(get<std::uint32_t>(merged.header, 16 + id * 16) == 0 &&
                 get<std::uint32_t>(merged.header, 20 + id * 16) == made->second.size(),
             "the header has another lump size");
        return made->second;
    };
    // The realtime lights of the lightmap pages (lump 0x69). For every page the engine takes W x H light ids and a
    // W x 2H BC5 image, and steps over a third plane only while the baked light (lump 0x62) is inside the BSP. A lump
    // that moves out of the BSP must leave the engine with the same pages.
    if (get<std::uint32_t>(old, 4) >= 47 && get<std::uint32_t>(old, 20 + 0x69 * 16))
    {
        const auto file = [&](unsigned id, bool now) {
            char text[24];
            std::snprintf(text, sizeof(text), ".%04x.bsp_lump", id);
            return (now && merged.files.contains(name + text)) || read(name + text).has_value();
        };
        const auto pages = before(0x53);
        const auto taken = [&](const Bytes &data, bool bakedIsFile) {
            Bytes out;
            std::size_t at = 0;
            for (std::size_t row = 0; row + 8 <= pages.size(); row += 8)
            {
                if (pages[row] != 1)
                    continue;
                const std::size_t w = get<std::uint16_t>(pages, row + 4), h = get<std::uint16_t>(pages, row + 6),
                                  size = 4 * w * h + 16 * ((w + 3) / 4) * ((2 * h + 3) / 4);
                need(at + size <= data.size(), "the realtime lights of a lightmap page end outside their lump");
                out.insert(out.end(), data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(at + size));
                at += size + (bakedIsFile ? 0 : w * h / 2);
            }
            return out;
        };
        const auto made = merged.files.find(name + ".0069.bsp_lump");
        need(get<std::uint32_t>(merged.header, 20 + 0x69 * 16) == get<std::uint32_t>(old, 20 + 0x69 * 16),
             "the header has another size for the realtime lights of the lightmap pages");
        need(made == merged.files.end() || get<std::uint32_t>(merged.header, 16 + 0x69 * 16) == 0,
             "the realtime lights of the lightmap pages are a file and inside the map");
        need(taken(before(0x69), file(0x62, false)) ==
                 taken(made == merged.files.end() ? before(0x69) : made->second, file(0x62, true)),
             "the engine reads other realtime lights for the lightmap pages");
    }
    const auto lights = before(0x36), lit = after(0x36);
    const auto sky = [](const Bytes &rows) {
        std::size_t n = 0;
        while (n * light < rows.size() && get<std::uint32_t>(rows, n * light + 52) == 5)
            ++n;
        return n;
    };
    const auto oldSky = sky(lights), newSky = sky(lit);
    need(lit.size() / light <= 16352, "too many lights");
    // The engine moves an origin beyond these limits to the limit.
    for (std::size_t at = lit.size() - scene.spots * light; at < lit.size(); at += light)
        need(std::abs(get<float>(lit, at + 8)) < 65536, "a light of the scene is outside the world");
    for (std::size_t i = newSky; i < 2 * newSky; ++i)
        need(get<std::uint32_t>(lit, i * light + 52) == 3, "a sky has no sun");
    need(newSky >= scene.environments + (std::max<std::size_t>)(1, before(0x05).size() / 36), "too few skies");
    // The engine's own choice, light environment 0, and every other one of the map stay what they were.
    for (std::size_t i = 0; i < oldSky; ++i)
        need(!std::memcmp(&lights[i * light], &lit[i * light], light), "a sky of the map changed");
    for (std::size_t i = oldSky; i < newSky - scene.environments; ++i)
        need(!get<float>(lit, i * light + 12) && !get<float>(lit, (newSky + i) * light + 12), "a new sky is not black");
    const auto same = [&](std::size_t from, std::size_t to) {
        if (from * light >= lights.size()) // no light before, no light after
            return need(to * light >= lit.size(), "a name of no light got a light");
        need((from + 1) * light <= lights.size() && (to + 1) * light <= lit.size() &&
                 !std::memcmp(&lights[from * light], &lit[to * light], light),
             "a light reference names another light");
    };
    const auto tweak = before(0x55), newTweak = after(0x55);
    for (std::size_t at = 0; at < tweak.size(); at += 4)
        if (get<std::int32_t>(tweak, at) >= 0)
            same(get<std::uint32_t>(tweak, at), get<std::uint32_t>(newTweak, at));
        else
            need(get<std::int32_t>(newTweak, at) < 0, "an empty script light got a light");
    const auto parents = before(0x37), newParents = after(0x37);
    for (std::size_t at = 74; at < parents.size(); at += 76)
        same(get<std::uint16_t>(parents, at), get<std::uint16_t>(newParents, at));
    const auto pages = before(0x7a), newPages = after(0x7a);
    for (std::size_t at = 0; at < pages.size(); at += 2)
        if (get<std::uint16_t>(pages, at) != 0xffff)
            same(get<std::uint16_t>(pages, at) + oldSky, get<std::uint16_t>(newPages, at) + newSky);
    const auto probes = before(0x65), newProbes = after(0x65);
    for (std::size_t at = 0; at < newProbes.size(); at += probe)
        for (std::size_t slot = 0; slot < 4; ++slot)
            if (newProbes[at + 32 + slot])
            {
                const auto now = get<std::uint16_t>(newProbes, at + 36 + slot * 2) + newSky;
                if (at >= probes.size())
                    need(now * light < lit.size(), "a light probe of the scene names no light");
                else
                    same(get<std::uint16_t>(probes, at + 36 + slot * 2) + oldSky, now);
            }
    const auto refs = before(0x68), newRefs = after(0x68), tree = before(0x67), newTree = after(0x67);
    const auto samples = after(0x2a).size() / 16;
    need(merged.cubemapSamples + 1 == samples, "the cubemap of the scene has another place");
    const auto walked = !refs.empty() && !tree.empty() && !probes.empty() && !before(0x04).empty();
    const auto head = [](const Bytes &rows, const Bytes &nodes) {
        const auto row = rows.empty() ? 0 : get<std::uint32_t>(rows, 20);
        return row < nodes.size() / node ? row : 0;
    };
    const auto oldHead = head(before(0x04), tree), newHead = head(after(0x04), newTree);
    need(newHead == get<std::uint32_t>(after(0x04), 20), "the light probe tree starts outside its lump");
    for (std::size_t at = 0; at < newRefs.size(); at += ref)
    {
        need(get<std::uint32_t>(newRefs, at + 12) < newProbes.size() / probe, "a probe reference names no probe");
        need(get<std::int16_t>(newRefs, at + 16) < std::int64_t(samples), "a probe reference names no cubemap");
        const float point[3]{get<float>(newRefs, at), get<float>(newRefs, at + 4), get<float>(newRefs, at + 8)};
        const auto now = leaf(newTree, newHead, point);
        need(now.first + std::uint64_t(now.second) <= newRefs.size() / ref, "a tree leaf ends outside the references");
        if (walked && at < refs.size())
            need(now == leaf(tree, oldHead, point), "a place in the map gets other probes");
        else if (at >= (walked ? refs.size() : ref))
            need(now.first >= (walked ? refs.size() / ref : 1), "the scene gets probes of the map");
    }
    // Loaders ask 1 lump of a group whether it is a file, and treat the memory of all the same way.
    for (unsigned id = 0; id <= (std::min)(get<std::uint32_t>(old, 12), 127u); ++id)
    {
        char text[24];
        std::snprintf(text, sizeof(text), ".%04x.bsp_lump", id);
        const auto size = get<std::uint32_t>(merged.header, 20 + id * 16), place = get<std::uint32_t>(old, 16 + id * 16);
        need(!size || merged.files.contains(name + text) || place < scene_light::headerSize || bsp(place, 1).empty() ||
                 read(name + text),
             "a lump is still inside the BSP while others are files");
        if (id != gameLump || !size)
            continue;
        // Its table names places in the file that holds the lump.
        const auto had = before(id), has = after(id);
        const auto was = read(name + text) ? 0 : place;
        const auto now = merged.files.contains(name + text) ? 0 : was;
        need(get<std::uint32_t>(had, 0) == get<std::uint32_t>(has, 0), "a part of the game lump is gone");
        for (std::size_t at = 4; at < 4 + get<std::uint32_t>(had, 0) * std::size_t(16); at += 16)
        {
            const auto from = get<std::uint32_t>(had, at + 8) - was, to = get<std::uint32_t>(has, at + 8) - now;
            const auto length = get<std::uint32_t>(had, at + 12);
            need(std::uint64_t(from) + length <= had.size() && std::uint64_t(to) + length <= has.size() &&
                     length == get<std::uint32_t>(has, at + 12) && !std::memcmp(&had[from], &has[to], length),
                 "the game lump leads to other data");
        }
    }
    const auto grows = [&](unsigned id, std::size_t stride, const char *what) {
        const auto a = before(id), b = after(id);
        need(b.size() % stride == 0 && b.size() >= a.size() && std::equal(a.begin(), a.end(), b.begin()), what);
    };
    for (const auto &[id, stride] : {std::pair{0x05u, 36u}, {0x0eu, 64u}, {0x12u, 64u}, {0x13u, 4u}, {0x2au, 16u},
                                     {0x63u, 32u}, {0x7cu, 12u}, {0x7eu, 2u}, {0x7fu, 12u}})
        grows(id, stride, "the records of the map are not at the start of a lump");
    if (const auto shadow = after(0x05).size() / 36)
        need(shadow == newSky || !oldSky || before(0x05).size() / 36 != oldSky, "a sky has no shadow data");
    for (const auto &[file, data] : merged.files)
        if (file.ends_with(".ent"))
        {
            const auto had = read(file);
            const std::string text(data.begin(), data.end());
            need(text.starts_with("ENTITIES02 num_models=") && !text.back() && text.find('\0') == text.size() - 1 &&
                     std::count(text.begin(), text.end(), '{') == std::count(text.begin(), text.end(), '}'),
                 "an entity file is damaged");
            need(!had || std::equal(had->begin(), had->end() - 1, data.begin()), "an entity of the map changed");
        }
}
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::cout << "SKIP: give <scene or mod folder> <maps folder> [<mod folder with lit maps>]\n";
        return 0;
    }
    // The scene as files, or the mod that ships it.
    const auto mod = rpak_only_maps::readStore({argv[1]}, [](const std::string &) {});
    const auto scene = scene_light::readScene([&](const std::string &name) -> std::optional<Bytes> {
        if (mod.lights.empty())
            return load(fs::path(argv[1]) / name);
        const auto file = mod.lights[0].pak->open(rsr::string_to_guid(mod.lights[0].folder + "/" + name));
        return file ? std::optional(Bytes(file->data, file->data + file->size)) : std::nullopt;
    });
    const auto lit = argc > 3 ? rpak_only_maps::readStore({argv[3]}, [](const std::string &) {}) : rpak_only_maps::Store();
    int failures = 0, compared = 0, maps = 0;
    for (const auto &entry : fs::recursive_directory_iterator(argv[2], fs::directory_options::skip_permission_denied))
    {
        if (!entry.is_regular_file() || entry.path().extension() != ".bsp")
            continue;
        const auto root = entry.path().parent_path().parent_path();
        const auto name = "maps/" + modfiles::lower(entry.path().filename().string());
        std::string note;
        try
        {
            const auto read = [&](const std::string &file) { return load(root / file); };
            const auto bsp = [&](std::uint64_t at, std::uint64_t size) { return *load(entry.path(), at, size); };
            const auto merged = scene_light::merge(scene, name, bsp, read);
            ++maps;
            if (merged.present)
            {
                std::cout << "PASS " << entry.path().string() << " has the scene already\n";
                continue;
            }
            validate(scene, name, merged, bsp, read);
            const auto &cubemap = merged.files.at(scene_light::cubemapName(name));
            const auto frames = get<std::uint16_t>(cubemap, 24);
            need(frames == merged.cubemapSamples + 1, "the cubemap has another number of frames");
            note = std::to_string(frames) + " cubemaps, height " + std::to_string(int(merged.height));
            need(frames <= maxAmbientFrames, "it has more cubemaps than the engine has room for");
            const auto packed = merged.files.find(name + ".0028.bsp_lump");
            const auto holds = [&](const auto *from, const auto *to) {
                return std::search(from, to, std::boyer_moore_horspool_searcher(cubemap.begin(), cubemap.end())) != to;
            };
            const auto place = get<std::uint32_t>(bsp(archive, 4), 0);
            // An archive that never held the cubemap only moves out of the BSP.
            if (packed != merged.files.end() && (read(packed->first) || bsp(place, packed->second.size()) != packed->second))
            {
                need(holds(packed->second.data(), packed->second.data() + packed->second.size()),
                     "the zip archive lacks the cubemap");
                note += ", in its archive";
            }
            if (lit.find(name))
            {
                auto files = merged.files;
                files[name] = merged.header;
                for (const auto &[file, data] : files)
                {
                    const auto found = lit.find(file);
                    const auto want = found ? found->pak->open(found->guid) : std::nullopt;
                    const auto own = want ? std::nullopt : read(file);
                    if (want && file.ends_with(".0028.bsp_lump") && holds(want->data, want->data + want->size))
                        continue; // that builder makes a new archive with another order of its records
                    // That builder also puts the cubemap in the map's zip archive. The plugin serves it by its name.
                    auto mine = data;
                    if (want && file == name && want->size == mine.size())
                    {
                        std::copy_n(want->data + archive, 16, mine.begin() + archive);
                    }
                    // That builder left the places of the BSP in the game lump's table; validate() checked ours.
                    if (want && file == name + ".0023.bsp_lump" && want->size == mine.size() && mine.size() >= 4)
                    {
                        const auto was = get<std::uint32_t>(bsp(16 + gameLump * 16, 4), 0);
                        for (std::size_t at = 12; at + 8 <= mine.size() && at < 4 + get<std::uint32_t>(mine, 0) * std::size_t(16); at += 16)
                        {
                            const auto moved = get<std::uint32_t>(mine, at) + was;
                            if (!std::memcmp(&moved, want->data + at, 4))
                                std::memcpy(&mine[at], &moved, 4);
                        }
                    }
                    if (want ? want->size == mine.size() && !std::memcmp(want->data, mine.data(), mine.size())
                             : own ? *own == data : data.empty())
                        continue;
                    if (want && want->size == mine.size())
                        for (std::size_t i = 0; i < mine.size(); ++i)
                            if (mine[i] != want->data[i])
                            {
                                note += "\n     first difference at " + std::to_string(i);
                                break;
                            }
                    note += "\n     DIFFERS " + file + (want || own ? "" : " (not in the lit map)");
                    ++failures;
                }
                note += ", compared";
                ++compared;
            }
            std::cout << "PASS " << entry.path().string() << ": " << note << (merged.note.empty() ? "" : ", ")
                      << merged.note << '\n';
        }
        catch (const std::exception &error)
        {
            std::cout << "FAIL " << entry.path().string() << ": " << error.what() << '\n';
            ++failures;
        }
    }
    std::cout << maps << " maps, " << compared << " compared, " << failures << " failures\n";
    return failures != 0;
}
