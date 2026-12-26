// The part of RePaintCompanion that does not need the game: how the game's camo list and the lists of the mods become
// 1 list, and the memory the engine reads it from. repaint_companion.cpp connects it to the engine.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace repaint_companion
{
inline constexpr std::uint32_t listType = 0x736c7874; // "txls"
inline constexpr std::uint32_t loadedStatus = 9;
// The width of a camo number on the network, signed. The game sends 10 bits, too few for its own list and a mod's; the
// skin number beside it already has 16.
inline constexpr int indexBits = 16;
inline constexpr std::size_t numbers(int bits) { return std::size_t(1) << (bits - 1); }
inline constexpr std::size_t limit = numbers(indexBits);

// A name as lookups compare it: lower case, forward slashes, no "texture/" in front and no ".rpak" at the end.
std::string nameKey(std::string_view name);
// The path whose hash is the GUID of the texture.
std::string texturePath(std::string_view name);
// The path of the list a package carries, from the package's path as the engine has it.
std::string listPath(std::string_view package);

struct Texture
{
    std::string name;
    std::uint64_t guid = 0;
    std::uint64_t asset = 0; // the engine's texture; 0 while it is not loaded
};
struct List
{
    std::string path;
    std::vector<Texture> textures;
};
struct Merged
{
    std::vector<Texture> entries;              // the index is the camo number
    std::vector<std::string> dropped, missing; // no number left; not loaded
    int find(std::string_view name) const;     // -1 when there is none
    bool sameNumbers(const Merged &other) const;
};
// The game's list keeps its numbers. The textures of the mods follow by name, whatever package brings them, so that a
// server and a client with the same mods count alike even when their packages are not the same files. A name has 1
// number. With `running`, the list a level already uses, every number stays what it was and new ones go to the end.
// `room` is how many numbers the network can carry.
Merged merge(const std::vector<Texture> &game, const std::vector<List> &mods, const Merged *running,
             std::size_t room = limit);

// The list as the engine reads it: textures, names, count. It reads textures[number] without a check, and the number
// comes over the network, so every number the network can carry has a place. Unused ones, -1 too, are empty.
class Native
{
  public:
    explicit Native(const Merged &list);
    Native(const Native &) = delete;
    Native &operator=(const Native &) = delete;
    const void *header() const { return &header_; }
    void set(std::size_t number, std::uint64_t asset); // while the engine may be reading it

  private:
    struct Header
    {
        const std::uint64_t *textures;
        const char *const *names;
        std::uint64_t count;
    };
    static_assert(sizeof(Header) == 0x18);
    std::array<std::uint64_t, limit * 2> textures_{};
    std::array<const char *, limit> pointers_{};
    std::vector<std::string> names_;
    Header header_{};
};

// Gives every camo number in the engine's network tables indexBits, in place, before the engine reads them.
struct Widened
{
    int changed = 0, bits = 0; // `bits`: the narrowest of them now, 0 when there is none
};
Widened widen(void *const *tables, int count);

struct Pattern
{
    const char *name, *bytes;
};
// Everything repaint_companion.cpp looks for in the game, so the tests can check it against a game file.
extern const std::vector<Pattern> patterns;
}
