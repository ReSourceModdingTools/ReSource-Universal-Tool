// Playlists and game modes of mods. R5 Valkyrie merges each enabled mod's playlists_r5_patch.txt into the game's file on disk
// (rtech/playlists/playlists.cpp of its SDK); R5 Reloaded reads only the game's own file. Here the text is joined in memory, right
// after the game has read its file, so the file of the user stays as it is and a mod that is gone leaves nothing behind.
// The rules are those of Valkyrie: an entry names its mod in "for_mod", and one of the game itself is never replaced.
#include "fixes.hpp"
#include "foundation/map_pak_lists.hpp"
#include "foundation/plugin_output.hpp"

#include <array>

namespace
{
using Token = rsr::map::pak_lists::Token;
struct Node
{
    Token key;
    std::optional<Token> value; // a block when empty
    std::string condition;      // [$...] behind it
    std::vector<Node> children;
};

bool same(const Node &node, std::string_view name)
{
    return modfiles::lower(node.key.text) == modfiles::lower(name);
}
Node *child(Node &in, std::string_view name)
{
    const auto at = std::find_if(in.children.begin(), in.children.end(), [&](const Node &node) { return same(node, name); });
    return at == in.children.end() ? nullptr : &*at;
}

std::vector<Node> block(const std::vector<Token> &all, std::size_t &i, bool outermost)
{
    std::vector<Node> out;
    while (i < all.size() && !all[i].is('}'))
    {
        Node node{all[i++], {}, {}, {}};
        if (!node.key.quoted && node.key.text == "{")
            throw std::runtime_error("a block has no name");
        const auto condition = [&] {
            if (i < all.size() && !all[i].quoted && all[i].text.starts_with("["))
                node.condition = all[i++].text;
        };
        condition();
        if (i >= all.size() || all[i].is('}'))
            throw std::runtime_error("\"" + node.key.text + "\" has no value");
        if (all[i].is('{'))
        {
            node.children = block(all, ++i, false);
            if (i++ >= all.size())
                throw std::runtime_error("the block \"" + node.key.text + "\" is not closed");
        }
        else
        {
            node.value = all[i++];
            condition();
        }
        out.push_back(std::move(node));
    }
    if (outermost && i < all.size())
        throw std::runtime_error("a block is closed that was not opened");
    return out;
}
Node parse(std::string_view text)
{
    std::size_t i = 0;
    auto blocks = block(rsr::map::pak_lists::tokens(text, "{}", {}), i, true);
    if (blocks.empty() || blocks.front().value)
        throw std::runtime_error("there is no block in it");
    return std::move(blocks.front());
}

void print(const Node &node, std::string &out, std::size_t depth)
{
    const auto word = [&](const Token &token) { out += token.quoted ? '"' + token.text + '"' : token.text; };
    out.append(depth, '\t');
    word(node.key);
    if (node.value)
        out += '\t', word(*node.value);
    if (!node.condition.empty())
        out += ' ' + node.condition;
    out += '\n';
    if (node.value)
        return;
    out.append(depth, '\t') += "{\n";
    for (const auto &each : node.children)
        print(each, out, depth + 1);
    out.append(depth, '\t') += "}\n";
}

std::string owner(Node &entry)
{
    for (auto *in : {&entry, child(entry, "vars")})
        if (auto *value = in ? child(*in, "for_mod") : nullptr; value && value->value && !value->value->text.empty())
            return value->value->text;
    return {};
}
void merge(Node &into, Node &from) // what is there already stays
{
    for (auto &each : from.children)
        if (auto *there = child(into, each.key.text); !there)
            into.children.push_back(std::move(each));
        else if (!there->value && !each.value)
            merge(*there, each);
}

struct Mod
{
    std::string name;
    std::filesystem::path path;
};
constexpr std::array sections{"Playlists", "Gamemodes"};

void say(const std::string &mod, const std::string &entry, const char *result, const std::string &reason = {})
{
    plugin_output::line("mod_playlist", {{"mod", mod}, {"entry", entry}, {"result", result}}, reason);
}

// The game's text with the entries of the mods; empty when nothing changes.
std::string joined(std::string_view text, const std::vector<Mod> &mods)
{
    auto base = parse(text);
    bool changed = false;
    for (const auto *section : sections)
        if (auto *entries = child(base, section))
            changed |= std::erase_if(entries->children, [&](Node &entry) {
                           const auto mod = owner(entry);
                           return !mod.empty() && std::none_of(mods.begin(), mods.end(), [&](const Mod &each) { return each.name == mod; });
                       }) != 0;
    for (const auto &mod : mods)
        for (const auto *name : {"playlists_r5_patch.txt", "playlist_r5_patch.txt"})
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(mod.path / name, error))
                continue;
            try
            {
                auto added = parse(modfiles::readText(mod.path / name));
                for (const auto *section : sections)
                {
                    auto *from = child(added, section);
                    auto *into = child(base, section);
                    if (!from || !into)
                        continue;
                    std::erase_if(from->children, [&](Node &entry) {
                        const auto from_mod = owner(entry);
                        auto *there = child(*into, entry.key.text);
                        std::string reason;
                        if (from_mod != mod.name)
                            reason = from_mod.empty() ? "it has no for_mod" : "its for_mod is " + from_mod;
                        else if (there && owner(*there).empty())
                            reason = "the game has its own entry of this name";
                        if (!reason.empty())
                        {
                            say(mod.name, entry.key.text, "left out", reason);
                            return true;
                        }
                        if (there)
                            into->children.erase(into->children.begin() + (there - into->children.data()));
                        say(mod.name, entry.key.text, "added");
                        return false;
                    });
                }
                merge(base, added);
                changed = true;
            }
            catch (const std::exception &problem)
            {
                say(mod.name, name, "left out", problem.what());
            }
            break; // 1 file of a mod, as in Valkyrie
        }
    std::string out;
    if (changed)
        print(base, out, 0);
    return out;
}

using ReadFile_ = bool();
ReadFile_ *original = nullptr;
char **buffer = nullptr;
std::uint32_t *buffer_size = nullptr;
void **allocator = nullptr;
std::filesystem::path folder;

void join()
{
    std::vector<Mod> mods;
    for (const auto &root : modfiles::findRoots(folder, {}, [](const std::string &text) { plugin_output::warn("Mod playlists: %s", text.c_str()); }))
    {
        const auto info = modfiles::readVdf(root.path / "mod.vdf", "mod");
        const auto name = info.find("name");
        mods.push_back({name == info.end() ? root.id : name->second, root.path});
    }
    const auto text = joined(*buffer, mods);
    if (text.empty())
        return;
    // The game frees this text itself, so the new one comes from its own allocator: entry 1 takes, entry 5 gives back.
    auto *table = *static_cast<void ***>(*allocator);
    const auto size = static_cast<std::uint32_t>(text.size() + 1);
    auto *place = static_cast<char *>(reinterpret_cast<void *(*)(void *, std::size_t)>(table[1])(*allocator, size));
    if (!place)
        throw std::runtime_error("the game gave no memory for the joined playlists");
    std::memcpy(place, text.c_str(), size);
    reinterpret_cast<void (*)(void *, void *)>(table[5])(*allocator, *buffer);
    *buffer = place;
    *buffer_size = size;
}

bool readFile()
{
    if (!original())
        return false;
    try
    {
        join();
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("The playlists of the mods are left out: %s", error.what());
    }
    return true;
}

fixes::Result set(const fixes::Game &game)
{
    if (const auto sdk = fixes::module_with("Failed to write merged playlist file"); !sdk.empty())
        return {fixes::Outcome::notNeeded, sdk + " does it"};
    auto *function = game.find("the reader of the playlist file", "48 89 5C 24 10 48 89 74 24 18 55 57 41 56 48 8D 6C 24 B9 48 81 EC A0 00 00 00 45 33 F6 48 8D 0D");
    auto *use = game.find("the text of the playlists", "48 8B 15 ?? ?? ?? ?? 48 8B F0 8D 48 01 89 0D ?? ?? ?? ?? 48 85 D2 74 ?? 48 8B 05");
    buffer = reinterpret_cast<char **>(fixes::target(use + 3));
    buffer_size = reinterpret_cast<std::uint32_t *>(fixes::target(use + 15));
    allocator = reinterpret_cast<void **>(fixes::target(use + 27));
    folder = game.folder();
    original = reinterpret_cast<ReadFile_ *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(readFile));
    plugin_output::hook_set("Playlists_ReadFile", function);
    return {fixes::Outcome::set, "playlists and game modes of the enabled mods are joined in memory"};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(readFile));
}
}

const fixes::Fix fixes::modPlaylists{"mod_playlists", set, remove};
