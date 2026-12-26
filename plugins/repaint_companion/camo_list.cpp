#include "camo_list.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <map>
#include <set>
#include "foundation/plugin_mods.hpp"

namespace repaint_companion
{
namespace
{
constexpr std::string_view folder = "texture/", extension = ".rpak";
}

std::string nameKey(std::string_view name)
{
    auto key = modfiles::lower(name);
    std::replace(key.begin(), key.end(), '\\', '/');
    if (key.starts_with(folder))
        key.erase(0, folder.size());
    if (key.ends_with(extension))
        key.resize(key.size() - extension.size());
    return key;
}
std::string texturePath(std::string_view name)
{
    return std::string(folder) + nameKey(name) + std::string(extension);
}
std::string listPath(std::string_view package)
{
    auto name = modfiles::lower(package);
    if (const auto cut = name.find_last_of("/\\"); cut != name.npos)
        name.erase(0, cut + 1);
    if (name.ends_with(extension))
        name.resize(name.size() - extension.size());
    return "texture_list/camo_skins/" + name + std::string(extension);
}

int Merged::find(std::string_view name) const
{
    const auto key = nameKey(name);
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (nameKey(entries[i].name) == key)
            return int(i);
    return -1;
}
bool Merged::sameNumbers(const Merged &other) const
{
    return std::equal(entries.begin(), entries.end(), other.entries.begin(), other.entries.end(),
                      [](const Texture &a, const Texture &b) { return a.name == b.name; });
}

Merged merge(const std::vector<Texture> &game, const std::vector<List> &mods, const Merged *running, std::size_t room)
{
    struct Offer
    {
        Texture texture;
        std::string path;
    };
    std::map<std::string, Offer> offers; // in the order the numbers are given
    for (const auto &list : mods)
        for (const auto &texture : list.textures)
        {
            auto &offer = offers.try_emplace(nameKey(texture.name), Offer{texture, list.path}).first->second;
            if (!offer.texture.asset)
                offer.texture.asset = texture.asset;
        }
    Merged out;
    out.entries = running ? running->entries : game;
    for (std::size_t i = 0; i < out.entries.size(); ++i)
    {
        auto offer = offers.extract(nameKey(out.entries[i].name));
        // The game's own textures are always there. Of the others, only what a list names now counts as loaded.
        if (i >= game.size())
            out.entries[i].asset = offer ? offer.mapped().texture.asset : 0;
    }
    for (const auto &[key, offer] : offers)
        if (out.entries.size() < room)
            out.entries.push_back(offer.texture);
        else
            out.dropped.push_back(offer.texture.name + " (" + offer.path + ")");
    for (std::size_t i = game.size(); i < out.entries.size(); ++i)
        if (!out.entries[i].asset)
            out.missing.push_back(out.entries[i].name);
    return out;
}

Native::Native(const Merged &list)
{
    names_.reserve(list.entries.size());
    for (std::size_t i = 0; i < list.entries.size() && i < limit; ++i)
    {
        names_.push_back(list.entries[i].name);
        pointers_[i] = names_.back().c_str();
        textures_[limit + i] = list.entries[i].asset;
    }
    header_ = {textures_.data() + limit, pointers_.data(), names_.size()};
}
void Native::set(std::size_t number, std::uint64_t asset)
{
    if (number < limit)
        std::atomic_ref(textures_[limit + number]).store(asset, std::memory_order_release);
}

namespace
{
// SendProp and SendTable, as much of them as this needs.
struct Table;
struct Prop
{
    std::int32_t type, bits;
    std::uint8_t a[0x10];
    Prop *element; // of an array
    std::uint8_t b[0x20];
    const char *name;
    std::uint8_t c[0x28];
    Table *table; // of a prop that is a table
    std::uint8_t d[0x10];
};
struct Table
{
    Prop *props;
    std::int32_t count;
};
static_assert(sizeof(Prop) == 0x88 && offsetof(Prop, element) == 0x18 && offsetof(Prop, name) == 0x40 &&
              offsetof(Prop, table) == 0x70);

void widen(Table *table, std::set<const void *> &seen, Widened &out)
{
    if (!table || !seen.insert(table).second)
        return;
    for (std::int32_t i = 0; i < table->count; ++i)
        for (auto prop = &table->props[i]; prop && (prop == &table->props[i] || seen.insert(prop).second);
             prop = prop->element)
        {
            widen(prop->table, seen, out);
            if (!prop->name || std::string_view(prop->name) != "m_camoIndex")
                continue;
            if (prop->bits < indexBits)
            {
                prop->bits = indexBits;
                ++out.changed;
            }
            out.bits = out.bits ? std::min(out.bits, prop->bits) : prop->bits;
        }
}
}
Widened widen(void *const *tables, int count)
{
    Widened out;
    std::set<const void *> seen;
    for (int i = 0; i < count; ++i)
        widen(static_cast<Table *>(tables[i]), seen, out);
    return out;
}

const std::vector<Pattern> patterns = {
    // cmp qword [list+10h], 200h; mov [the list], list
    {"client list", "48 81 78 10 00 02 00 00 48 89 05 ?? ?? ?? ??"},
    {"server list", "48 81 7F 10 00 02 00 00 48 89 3D ?? ?? ?? ??"},
    // CModelRenderSystem::SetupDrawModel: movsxd rax, camo; cmp eax, -1; je past the bind; bind(list[camo])
    {"model draw", "48 63 47 5C 83 F8 FF 74 1A 48 8B D0 48 8B 05 ?? ?? ?? ?? 48 8B 08 48 8B 03 48 8B 14 D1 48 8B CB "
                   "FF 50 28"},
    {"pak unload", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 8B C1 8B D9 25 FF 01 00 00"},
    {"asset lookup", "8B D1 4C 8D 0D ?? ?? ?? ?? 81 E2 FF FF 03 00"},
    {"asset tracker", "41 0F B6 94 CF ?? ?? ?? ??"},
    {"pak slots", "8B C1 8B F9 25 FF 01 00 00 48 69 C8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 39 3C 01"},
    // SendTable_Init(tables, count)
    {"network tables", "89 54 24 10 56 57 48 83 EC 48 83 3D ?? ?? ?? ?? 00 4C 89 64 24 78 4C 8B E1"},
    // CClient::SendSignonData: mov rax, [the value of sv_allowSendTableTransmitToClients]; cmp [rax+6Ch], 0; je refuse
    {"send tables", "48 8B 05 ?? ?? ?? ?? 44 39 78 6C 0F 84 ?? ?? ?? ?? 44 38 3D"},
    // CLC_ClientInfo::WriteToBuffer
    {"client info write", "48 89 5C 24 08 57 48 83 EC 20 48 8B FA 48 8B D9 8B 51 28 41 B8 20 00 00 00 48 8B CF E8 ?? "
                          "?? ?? ?? 8B 53 20 41 B8 20 00 00 00 48 8B CF E8 ?? ?? ?? ?? 8B 53 24 41 B8 20 00 00 00 48 "
                          "8B CF E8 ?? ?? ?? ?? 8B 53 2C 41 B8 20 00 00 00 48 8B CF E8 ?? ?? ?? ?? 48 8D 53 30"},
    // CClient::ProcessClientInfo
    {"client info read", "48 83 EC 28 8B 42 20 89 81 8C 03 00 00 8B 42 24 89 81 90 03 00 00 48 8B 81 68 03 00 00"},
    // CClient::Disconnect(reputation, format, ...)
    {"disconnect", "48 8B C4 4C 89 40 18 4C 89 48 20 53 56 57 48 81 EC ?? ?? ?? ?? 83 B9 ?? ?? ?? ?? ?? 49 8B F8 8B F2"},
};
}
