// Adds the light of a small lit scene (a menu room) to any rBSP map while the map is opened. The scene is placed above
// everything the map has, or in free space inside it when that is beyond the limits of the world, so it changes nothing the player sees in the map. What a map lacks (sky, sun, light probes,
// a cubemap) gets the value the engine itself uses for a map without it.
// The scene is built by formats/menu_scene_lighting/scene_pack.py. Nothing here needs the game.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace scene_light
{
using Bytes = std::vector<std::uint8_t>;
// A file by its game name; nothing when there is none.
using ReadFile = std::function<std::optional<Bytes>(const std::string &name)>;
// Bytes of the BSP itself; shorter than asked for when it ends before.
using ReadBsp = std::function<Bytes(std::uint64_t offset, std::uint64_t size)>;

inline constexpr const char *sceneFormat = "resource-scene-light-v1";
inline constexpr std::size_t headerSize = 16 + 128 * 16;

struct Value
{
    enum Kind
    {
        text,
        tweak,       // first tweak slot of the scene + number
        environment, // first light environment of the scene + number, written "*N"
        model,       // first brush model of the scene + number, written "*N"
        origin       // point + the place of the scene
    } kind = text;
    std::string words;
    std::uint32_t number = 0;
    double point[3]{};
};
struct Row
{
    std::string partition;
    std::vector<std::pair<std::string, Value>> keys;
};
struct Scene
{
    std::string lightPrefix; // script names of the scene's lights
    double clearance = 0, bottom = 0;
    std::size_t environments = 0, spots = 0;
    std::map<unsigned, Bytes> lumps; // lights are ordered sky, sun, spots
    std::vector<Row> rows;
    Bytes cubemap;
};
// Throws with the reason when the scene cannot be used.
Scene readScene(const ReadFile &read);

struct Merged
{
    Bytes header; // replaces the first bytes of the BSP
    std::map<std::string, Bytes> files;
    std::uint32_t cubemapSamples = 0; // of the map alone; the frame of the scene comes after them
    double height = 0;
    std::string note;
    bool present = false; // the map has the scene already: nothing was made
};
// `map` is the game name of the BSP, "maps/name.bsp". Throws with the reason when the map cannot take the scene.
Merged merge(const Scene &scene, const std::string &map, const ReadBsp &bsp, const ReadFile &read);
// Throws with the reason when the engine would read something else for the map alone than before the merge, or the scene
// is damaged. `bsp` and `read` give the map before the merge (formats/scene_light_check.cpp).
void check(const Scene &scene, const std::string &map, const Merged &merged, const ReadBsp &bsp, const ReadFile &read);
std::string cubemapName(const std::string &map);
}
