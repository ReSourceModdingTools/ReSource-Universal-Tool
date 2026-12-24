// What kind of being or thing an entity is, in the words of the running game: the AI class its settings name, and the
// name of the C++ class it is made of. For the glue of the modules.
#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>

#include "module.hpp"

namespace npci
{
class EngineClasses
{
  public:
    // False when the bindings lack the AI class. The native class needs nothing from them.
    bool load(const Build& build)
    {
        const auto field = [&](const char* name, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (!known || known->size != 4)
                return false;
            out = known->at;
            return true;
        };
        natives_.clear();
        ready_ = field("npc.settings_index", settings_index_) && build.global("ai_settings", rows_) &&
                 build.size("ai_settings", row_size_) && field("ai_settings.class", row_class_) &&
                 build.global("ai_class_names", names_) && build.value("ai_class.count", count_);
        return ready_;
    }

    // "spectre", "titan", "human", ... Empty for whoever is no NPC.
    std::string of(const Host& host, Handle who) const
    {
        const void* const npc = ready_ && who != kNoHandle ? host.npc(who) : nullptr;
        if (!npc)
            return {};
        const std::uintptr_t base = host.image().base;
        const auto* const rows = read<const unsigned char*>(reinterpret_cast<const void*>(base + rows_), 0);
        const std::int32_t row = read<std::int32_t>(npc, settings_index_);
        if (!rows || row < 0)
            return {};
        const std::int32_t kind = read<std::int32_t>(rows + static_cast<std::size_t>(row) * row_size_, row_class_);
        if (kind < 0 || kind >= count_)
            return {};
        const char* const name = read<const char*>(reinterpret_cast<const void*>(base + names_),
                                                   static_cast<std::size_t>(kind) * sizeof(const char*));
        return name ? std::string(name) : std::string();
    }

    // The C++ class as the compiler wrote it into the game, such as CPlayerDecoy. Empty when it cannot be read.
    const std::string& native(const Image& image, const void* entity)
    {
        const auto table = read<std::uintptr_t>(entity, 0);
        const auto [known, fresh] = natives_.try_emplace(table);
        if (fresh)
            known->second = read_native(image, table);
        return known->second;
    }

  private:
    // The table of an object's functions has the description of its class in front of it.
    static std::string read_native(const Image& image, std::uintptr_t table)
    {
        constexpr std::uintptr_t kPointer = sizeof(void*);
        constexpr std::uint32_t kTypeAt = 12, kSelfAt = 20, kLocatorSize = 24, kNameAt = 16;
        const auto inside = [&](std::uintptr_t at, std::uintptr_t size) {
            return at >= image.base && at - image.base < image.size && image.size - (at - image.base) >= size;
        };
        if (table % kPointer != 0 || !inside(table - kPointer, kPointer))
            return {};
        const auto locator = read<std::uintptr_t>(reinterpret_cast<const void*>(table - kPointer), 0);
        if (!inside(locator, kLocatorSize) ||
            read<std::uint32_t>(reinterpret_cast<const void*>(locator), kSelfAt) != locator - image.base)
            return {};
        const std::uintptr_t type =
            image.base + read<std::uint32_t>(reinterpret_cast<const void*>(locator), kTypeAt);
        if (!inside(type, kNameAt + 1))
            return {};
        const char* const text = reinterpret_cast<const char*>(type + kNameAt);
        const std::string_view name(text, strnlen(text, image.size - (type + kNameAt - image.base)));
        constexpr std::string_view kBefore = ".?AV", kAfter = "@@";
        return name.starts_with(kBefore) && name.ends_with(kAfter)
                   ? std::string(name.substr(kBefore.size(), name.size() - kBefore.size() - kAfter.size()))
                   : std::string();
    }

    bool ready_ = false;
    std::uint32_t settings_index_ = 0, rows_ = 0, row_size_ = 0, row_class_ = 0, names_ = 0;
    std::int64_t count_ = 0;
    std::map<std::uintptr_t, std::string> natives_; // by the table of the class's functions
};
} // namespace npci
