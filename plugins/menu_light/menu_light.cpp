// Menu Light: puts the light of a menu scene (a "sceneLights" row in resource_requirements.json of an enabled mod) in
// every map while the game opens it, so a menu that shows that scene is lit on every map. The files of the map are not
// changed, wherever they are: in a VPK, loose, or in a package that RPAK-Only Maps reads. The result is checked before
// the game gets it (formats/scene_light_merge.hpp); a map that cannot take the light is opened as it is.
// platform/ResourceMenuLight.log says for every map what was done.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <stdexcept>
#include "formats/scene_light_merge.hpp"
#include "foundation/engine_files.hpp"
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"

namespace
{
using namespace engine_files;
constexpr unsigned contract = 1;

// ---- The light of scenes for every map ----

struct Scene
{
    std::string name;
    scene_light::Scene data;
};
std::vector<Scene> scenes; // written at start only
struct LitMap
{
    std::string map;
    Bytes original;                       // header the light was added to
    std::shared_ptr<const Bytes> header; // nothing when the map stays as it is
    std::map<std::string, std::shared_ptr<const Bytes>> files;
    std::map<std::string, std::int64_t> times; // of every file that was read for it
};
std::mutex litMutex; // never held during a call of the engine
std::shared_ptr<const LitMap> litMap;
std::atomic<void *> fileSystem = nullptr;
// "maps/name.bsp" for that file and its lumps.
std::string mapOf(const std::string &name)
{
    const auto end = name.starts_with("maps/") ? name.find(".bsp") : name.npos;
    return end == name.npos || (end + 4 != name.size() && name[end + 4] != '.') ? std::string()
                                                                                : name.substr(0, end + 4);
}
Bytes part(const File &file, std::uint64_t from, std::uint64_t size)
{
    if (from >= file.size)
        return {};
    Bytes out(std::size_t((std::min)(size, file.size - from)));
    if (!out.empty() && !guardedCopy(out.data(), file.data + from, out.size()))
        throw std::runtime_error(file.name + " cannot be read");
    return out;
}
// Adds the scenes to the map in `bsp`, or takes the last result when none of the map's files changed.
std::shared_ptr<const LitMap> lightMap(void *self, const std::string &map, const File &bsp)
{
    const auto began = GetTickCount64();
    auto made = std::make_shared<LitMap>();
    made->map = map;
    made->original = part(bsp, 0, scene_light::headerSize);
    std::shared_ptr<const LitMap> last;
    {
        const std::lock_guard lock(litMutex);
        last = litMap;
    }
    if (last && last->map == map && last->original == made->original &&
        std::all_of(last->times.begin(), last->times.end(),
                    [&](const auto &row) { return originalTime(self, row.first) == row.second; }))
        return last;
    made->times[map] = originalTime(self, map);
    std::map<std::string, Bytes> files;
    auto header = made->original;
    std::string text;
    for (const auto &scene : scenes)
        try
        {
            const scene_light::ReadBsp inside = [&](std::uint64_t from, std::uint64_t size) {
                auto out = part(bsp, from, size);
                for (std::size_t i = 0; i < out.size() && from + i < header.size(); ++i)
                    out[i] = header[std::size_t(from) + i];
                return out;
            };
            const scene_light::ReadFile beside = [&](const std::string &name) -> std::optional<Bytes> {
                if (const auto found = files.find(name); found != files.end())
                    return found->second;
                made->times[name] = originalTime(self, name);
                const auto file = originalFile(self, name, "GAME");
                return file ? std::optional(part(*file, 0, file->size)) : std::nullopt;
            };
            auto merged = scene_light::merge(scene.data, map, inside, beside);
            if (merged.present)
            {
                text += ", " + scene.name + " is in the map already";
                continue;
            }
            scene_light::check(scene.data, map, merged, inside, beside);
            header = std::move(merged.header);
            for (auto &[name, data] : merged.files)
                files[name] = std::move(data);
            text += ", " + scene.name + " added at height " + std::to_string(std::int64_t(merged.height)) +
                    (merged.note.empty() ? "" : " " + merged.note);
        }
        catch (const std::exception &problem)
        {
            text += ", NOT " + scene.name + ", the map stays as it is: " + problem.what();
        }
    std::uint64_t size = 0;
    for (auto &[name, data] : files)
    {
        size += data.size();
        made->files[name] = std::make_shared<const Bytes>(std::move(data));
    }
    if (!files.empty())
        made->header = std::make_shared<const Bytes>(std::move(header));
    log("\"" + map + "\" from " + bsp.origin + text + ", " + std::to_string(files.size()) + " files, " +
        std::to_string(size) + " bytes, " + std::to_string(GetTickCount64() - began) + " ms");
    const std::lock_guard lock(litMutex);
    return litMap = std::move(made);
}
std::shared_ptr<const Bytes> litFile(const std::string &name)
{
    if (passing() || scenes.empty())
        return nullptr;
    const auto map = mapOf(name);
    if (map == name)
        return nullptr; // the open adds the header itself
    std::shared_ptr<const LitMap> lit;
    {
        const std::lock_guard lock(litMutex);
        lit = litMap;
    }
    // The archive of a map can be asked for before its BSP.
    if (const auto self = fileSystem.load(); self && !map.empty() && (!lit || lit->map != map))
    {
        const auto bsp = originalFile(self, map, "GAME");
        lit = bsp ? lightMap(self, map, *bsp) : nullptr;
    }
    if (!lit)
        return nullptr;
    const auto found = lit->files.find(name);
    return found == lit->files.end() ? nullptr : found->second;
}
// True when `file` is now the BSP `name` with the header of the lit map.
bool lightBsp(void *self, const char *name, const char *pathID, File &file) noexcept
{
    if (scenes.empty() || !name)
        return false;
    try
    {
        for (const auto &wanted : mod_packages::candidates(name, roots))
        {
            if (mapOf(wanted) != wanted || wanted.empty())
                continue;
            auto bsp = originalFile(self, wanted, pathID);
            if (!bsp)
                continue;
            const auto lit = lightMap(self, wanted, *bsp);
            if (!lit->header)
                return false;
            bsp->head = lit->header;
            bsp->origin += " with the scene light";
            file = std::move(*bsp);
            return true;
        }
    }
    catch (const std::exception &problem)
    {
        log(std::string("NOT in \"") + name + "\": " + problem.what());
    }
    catch (...)
    {
    }
    return false;
}
std::optional<File> lookup(const char *request, bool, std::string *why)
{
    try
    {
        if (request)
            for (auto &name : mod_packages::candidates(request, roots))
                if (auto data = litFile(name))
                {
                    const auto from = data->data();
                    const auto size = data->size();
                    return File{std::move(name), "the map with the menu light", nullptr, std::move(data), from, size,
                                startTime};
                }
    }
    catch (const std::exception &problem)
    {
        *why = std::string("\"") + request + "\": " + problem.what();
    }
    return std::nullopt;
}
bool isBsp(const char *name)
{
    const auto wanted = modfiles::gameName(name);
    return !wanted.empty() && mapOf(wanted) == wanted;
}
void readScenes(const std::vector<fs::path> &mods)
{
    mod_packages::readRows(mods, "ResourceMenuLight.dll", contract, "sceneLights",
                           [](const std::string &text) { log(text); }, [](const mod_packages::Row &row) {
        const auto from = modfiles::text(row.pak->path());
        try
        {
            const auto entry = row.json.FindMember("folder");
            if (entry == row.json.MemberEnd() || !entry->value.IsString())
                throw std::runtime_error("its \"sceneLights\" row has no \"folder\"");
            const auto folder = modfiles::gameName(entry->value.GetString());
            scenes.push_back({folder.substr(folder.rfind('/') + 1),
                              scene_light::readScene([&](const std::string &name) -> std::optional<Bytes> {
                                  const auto file = row.pak->open(rsr::string_to_guid(folder + "/" + name));
                                  return file ? std::optional(Bytes(file->data, file->data + file->size))
                                              : std::nullopt;
                              })});
            log("light " + scenes.back().name + " from " + from);
        }
        catch (const std::exception &problem)
        {
            log("FAIL the light in " + from + ": " + problem.what() + "; maps are opened without it");
        }
    });
}
Source lightSource()
{
    Source out;
    out.lookup = &lookup;
    out.before = [](void *self) { fileSystem = self; };
    out.open = &lightBsp;
    out.uncached = &isBsp;
    return out;
}
}

// RPAK-Only Maps asks this for the files it has too, so the changed ones are used whichever plugin was loaded first.
extern "C" __declspec(dllexport) bool ResourceMapLightServes(const char *name, void *self)
{
    bool out = false;
    quiet([&] {
        if (!name || passing() || scenes.empty())
            return;
        if (offered() == name)
            out = true;
        else if (!isBsp(name))
            out = litFile(name) != nullptr;
        else if (self)
        {
            File file;
            out = lightBsp(self, name, "GAME", file);
        }
    });
    return out;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    try
    {
        if (!begin("ResourceMenuLight", contract, {}))
            return false;
        readScenes(enabledMods());
        if (scenes.empty())
        {
            log("no enabled mod has a menu light, so nothing is changed and nothing is hooked");
            return true;
        }
        const bool serving = serve(lightSource());
        summary("at start");
        return serving;
    }
    catch (const std::exception &problem)
    {
        log(std::string("FAIL not started: ") + problem.what());
    }
    catch (...)
    {
        log("FAIL not started: unknown error");
    }
    return false;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    stop();
    return true;
}
