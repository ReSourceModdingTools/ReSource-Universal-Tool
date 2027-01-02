// Cosmetic items (GRX_RegisterItem). The game stops with a fatal error at a fixed number of them, although it keeps them in a tree
// and a list that grow, numbered with 16 bits. The limit becomes what those 16 bits can number.
// The message with a player's items has 1 bit per item for the first ones only. GRX_HasItem reads the bit of any number, so for
// a higher one it reads what lies behind the bits. Such an item can never be in the message: it is not owned.
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

namespace
{
constexpr std::uint32_t mostItems = 0xffff;       // the number 0xffff itself means "none" in the tree
constexpr std::uint32_t ownershipBits = 0x200 * 8; // size of the bits in the user info (MTXUserInfo_Construct clears 0x200 bytes)

using Native = std::int64_t(void *vm);
using ReadNumber = bool(void *vm, int argument, std::uint16_t *number);
using PushBool = void(void *vm, int value);
Native *hasItem = nullptr;
ReadNumber *readNumber = nullptr;
PushBool *pushBool = nullptr;
bool bounded = false;
unsigned char *limit = nullptr;
std::uint32_t limitBefore = 0;

plugin_output::Counter &beyond()
{
    static plugin_output::Counter counter("item_without_ownership_bit");
    return counter;
}

std::int64_t hasItemBounded(void *vm)
{
    std::uint16_t item = 0;
    if (!readNumber(vm, 2, &item))
        return -1; // the error is set, as in the original
    if (item < ownershipBits)
        return hasItem(vm);
    if (beyond().hit())
        plugin_output::line("item_without_ownership_bit", {{"item", item}, {"bits", ownershipBits}, {"result", "not owned"}, {"count", beyond().count()}});
    pushBool(vm, 0);
    return 1;
}

fixes::Result bound(const fixes::Game &game)
{
    auto *function = game.find("GRX_HasItem", "48 89 5C 24 10 57 48 83 EC 20 33 FF 4C 8D 44 24 30 48 8B D9 66 89 7C 24 30 8D 57 02 E8 ?? ?? ?? ?? 84 C0 75 05 "
                                              "8D 47 FF EB 4E 48 8D 0D ?? ?? ?? ?? FF 15 ?? ?? ?? ?? 0F B7 44 24 30 48 8B CB 44 8B C8 83 E0 1F 44 8B C0 49 C1 "
                                              "E9 05 48 8D 05 ?? ?? ?? ?? 42 8B 04 88 44 0F A3 C0 40 0F 92 C7 8B D7 E8");
    readNumber = reinterpret_cast<ReadNumber *>(fixes::target(function + 0x1d));
    pushBool = reinterpret_cast<PushBool *>(fixes::target(function + 0x62));
    hasItem = reinterpret_cast<Native *>(function);
    fixes::attach(reinterpret_cast<void **>(&hasItem), reinterpret_cast<void *>(hasItemBounded));
    bounded = true;
    plugin_output::hook_set("GRX_HasItem", function);
    plugin_output::value("item_without_ownership_bit", [] { return std::to_string(beyond().count()); });
    return {fixes::Outcome::set, "items from number " + std::to_string(ownershipBits) + " on are not owned"};
}

void unbound()
{
    fixes::detach(reinterpret_cast<void **>(&hasItem), reinterpret_cast<void *>(hasItemBounded));
    bounded = false;
}

fixes::Result raise(const fixes::Game &game)
{
    auto *check = game.find("the limit of cosmetic items", "B8 ?? ?? ?? ?? 8B DA 66 39 05 ?? ?? ?? ?? 48 8B E9 72");
    const auto *count = fixes::target(check + 10);
    const auto now = fixes::read<std::uint32_t>(check + 1);
    const auto shown = [check, count] {
        return std::to_string(fixes::read<std::uint16_t>(count)) + " of " + std::to_string(fixes::read<std::uint32_t>(check + 1));
    };
    plugin_output::value("cosmetic_items", shown);
    if (now > ownershipBits)
        return {fixes::Outcome::notNeeded, "the limit is " + std::to_string(now) + " already"};
    if (!bounded)
        throw std::runtime_error("more items need the bound on GRX_HasItem, which could not be set");
    fixes::write(check + 1, mostItems);
    limit = check + 1;
    limitBefore = now;
    return {fixes::Outcome::set, std::to_string(now) + " to " + std::to_string(mostItems)};
}

void lower()
{
    fixes::write(limit, limitBefore);
}
}

const fixes::Fix fixes::itemOwnership{"item_ownership", bound, unbound}, fixes::itemLimit{"cosmetic_item_limit", raise, lower};
