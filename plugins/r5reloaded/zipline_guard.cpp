// CZipline::GetExclusiveOwnerPlayer reads its zipline without a look at the pointer. The trace filter of ziplines passes null when
// the zipline of its handle is gone, and the game crashes. No zipline has no owner, which the filter handles.
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

namespace
{
using OwnerOf = void *(void *zipline);
OwnerOf *original = nullptr;
plugin_output::Counter &nulls()
{
    static plugin_output::Counter counter("zipline_was_null");
    return counter;
}

void *ownerOf(void *zipline)
{
    if (zipline)
        return original(zipline);
    if (nulls().hit())
        plugin_output::line("zipline_was_null", {{"count", nulls().count()}, {"result", "no owner"}});
    return nullptr;
}

fixes::Result set(const fixes::Game &game)
{
    auto *function = game.find("the owner of a zipline", "48 83 EC 28 83 B9 1C 0B 00 00 01 4C 8B C1 0F 85");
    constexpr unsigned char start[] = {0x48, 0x83, 0xec, 0x28, 0x83, 0xb9, 0x1c, 0x0b, 0x00, 0x00, 0x01};
    if (!plugin_output::difference(function, start, sizeof(start)).empty())
        return {fixes::Outcome::notNeeded, fixes::hook_owner(function)};
    original = reinterpret_cast<OwnerOf *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(ownerOf));
    plugin_output::hook_set("owner of a zipline", function);
    plugin_output::value("zipline_was_null", [] { return std::to_string(nulls().count()); });
    return {fixes::Outcome::set, "a zipline that is gone has no owner"};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(ownerOf));
}
}

const fixes::Fix fixes::ziplineGuard{"zipline_guard", set, remove};
