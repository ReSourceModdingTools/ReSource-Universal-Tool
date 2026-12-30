#pragma once
#include "native_patch.hpp"
#include <string_view>
#include <vector>

namespace resource::assettracker
{
// The server numbers every particle effect of a match in the string table "ParticleEffectNames". It has room for 2048
// names, and the map load stops when it is full. The client makes its copy with the size and the index bits that the
// server sends. Behind the table the game keeps an effect as 32 bits, with 2 exceptions on the network, both signed:
// 12 bits for an info_particle_system (up to 2047), and 11 bits for the effects that scripts start (only up to 1023,
// so above that the game itself shows another effect).
//
// How many names fit is what the game can send to a client that joins: 1 table is written into a block of 512 KB, and
// a full table must fit with names of 63 characters.
class ParticleEffectNames
{
  public:
    static constexpr unsigned stockNames = 0x800;
    static constexpr unsigned sendBytes = 0x80000, nameBytes = 64;
    static constexpr unsigned names = sendBytes / nameBytes;
    static_assert((names & (names - 1)) == 0 && names > stockNames, "the game wants a power of 2");
    static_assert(names < 0xffff, "ffff means that there is no such name");
    // The bits of an index of the table, and 1 for the sign
    static constexpr unsigned FieldBits()
    {
        unsigned bits = 1;
        for (unsigned last = names - 1; last; last >>= 1)
            ++bits;
        return bits;
    }
    // The descriptions of the networked fields that hold an effect. `rva` is where the game sets each of them up.
    struct Field
    {
        std::uintptr_t rva;
        std::uint32_t offset, bits;
        std::string_view name;
    };
    static constexpr Field fields[] = {
        {0x16a32ca00 - 0x140000000, 0xb28, 12, "m_iEffectIndex"}, // info_particle_system
        {0x16a30e680 - 0x140000000, 0x18, 11, "m_effectIndex"},   // started by a script in the world
        {0x16a307b40 - 0x140000000, 0x18, 11, "m_effectIndex"},   // and on an entity
    };

    std::vector<native::Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        Need(patches_.empty(), "Particle effect names already prepared");
        static constexpr const char *differs = "Particle effect name code differs";
        std::vector<Patch> all;
        // mov r9d,800: size of the table that the server makes. The game loads the name of the table right before it.
        auto table = Expect(host + 0xd587dd, {0x41, 0xb9, 0x00, 0x08, 0x00, 0x00}, differs);
        Need(std::uint32_t(Read32(table.before.data() + 2)) == stockNames, differs);
        std::memcpy(table.after.data() + 2, &names, sizeof(names));
        all.push_back(std::move(table));
        // mov edx,80000 and mov r9d,80000: the block for 1 table, as `names` counts on it. It stays as it is.
        const auto block = Expect(host + 0x25e6e3, {0xba, 0x00, 0x00, 0x08, 0x00}, differs);
        const auto limit = Expect(host + 0x25e78f, {0x41, 0xb9, 0x00, 0x00, 0x08, 0x00}, differs);
        Need(std::uint32_t(Read32(block.before.data() + 1)) == sendBytes &&
                 std::uint32_t(Read32(limit.before.data() + 2)) == sendBytes,
             differs);
        // The game counts the bits of its fields when it starts a server, so this is only right before that.
        for (auto &field : fields)
        {
            const auto *prop = reinterpret_cast<const unsigned char *>(host + field.rva);
            const char *name;
            std::memcpy(&name, prop + 0x40, sizeof(name));
            Need(name && field.name == name, "Particle effect network field is not set up");
            // Type int, signed, 4 bytes
            Need(Read32(prop) == 0 && std::uint32_t(Read32(prop + 4)) == field.bits && !(Read32(prop + 0x58) & 1) &&
                     Read32(prop + 0x48) == 4 && std::uint32_t(Read32(prop + 0x78)) == field.offset,
                 "Particle effect network field differs");
            Need(Read32(prop + 0x80) == -1, "Particle effect network field is already in use; restart required");
            all.push_back({host + field.rva + 4,
                           {static_cast<unsigned char>(field.bits), 0, 0, 0},
                           {static_cast<unsigned char>(FieldBits()), 0, 0, 0}});
        }
        patches_ = all;
        return all;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (!published_)
            patches_.clear();
    }
    bool Active() const
    {
        if (!published_)
            return false;
        for (auto &patch : patches_)
            if (std::memcmp(reinterpret_cast<const void *>(patch.address), patch.after.data(), patch.after.size()))
                return false;
        return true;
    }

  private:
    std::vector<native::Patch> patches_;
    bool published_ = false;
};
} // namespace resource::assettracker
