#pragma once
#include "native_patch.hpp"
#include <initializer_list>
#include <string_view>
#include <vector>

namespace resource::assettracker
{
// The game numbers its weapon types in 8 bits, and 255 means "no weapon". This makes it 9 bits with 511 as "no weapon":
// in the table of names, in every place that tests for "no weapon", in the 3 networked fields, and in the mod inventory.
//
// A slot of the mod inventory is 32 bits: the mod in the low 16, then 8 bits weapon and 8 bits count. A mod number
// never uses bit 15, so that bit becomes bit 8 of the weapon. Slot layout, saves and network stay as they are.
class WeaponTypes
{
  public:
    static constexpr unsigned stockTypes = 0x100, types = 0x200, none = types - 1, bits = 9;

    std::vector<native::Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        Need(!stubs_, "Weapon types already prepared");
        std::vector<Patch> all;
        const auto value = [&](std::uintptr_t rva, std::size_t at, std::uint32_t before, std::uint32_t after,
                               std::initializer_list<unsigned char> bytes) {
            auto patch = Expect(host + rva, bytes, differs);
            Need(std::uint32_t(Read32(patch.before.data() + at)) == before, differs);
            std::memcpy(patch.after.data() + at, &after, sizeof(after));
            all.push_back(std::move(patch));
        };
        const auto noWeapon = [&](std::uintptr_t rva, std::size_t at, std::initializer_list<unsigned char> bytes) {
            value(rva, at, stockTypes - 1, none, bytes);
        };
        // mov r9d,100: size of the table that the server makes and the client finds by name
        value(0xd58967, 2, stockTypes, types, {0x41, 0xb9, 0x00, 0x01, 0x00, 0x00});
        // Server
        noWeapon(0xffa78b, 6, {0xc7, 0x87, 0x90, 0x15, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // new weapon
        noWeapon(0xffa75f, 6, {0x81, 0xbf, 0x90, 0x15, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // and whether it has one
        noWeapon(0xffb0b5, 1, {0x3d, 0xff, 0x00, 0x00, 0x00});                                // weapon gets its name
        noWeapon(0xffb0bc, 2, {0x41, 0xb8, 0xff, 0x00, 0x00, 0x00});                          // and its 2 messages
        noWeapon(0xffb12c, 2, {0x41, 0xb8, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0xc0fcf1, 1, {0x3d, 0xff, 0x00, 0x00, 0x00});                                // loot gets its name
        noWeapon(0xc0fcf8, 2, {0x41, 0xb8, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0xc0fd42, 2, {0x41, 0xb8, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0xc0fc2a, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});                          // name of loot
        noWeapon(0xc0fdeb, 6, {0x81, 0xbd, 0xfc, 0x11, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // mods of loot, asked
        noWeapon(0xc0fec6, 6, {0x81, 0xb9, 0xfc, 0x11, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // and set
        noWeapon(0xc11046, 6, {0x81, 0xb9, 0xfc, 0x11, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // loot is empty already
        noWeapon(0xc1107b, 6, {0xc7, 0x83, 0xfc, 0x11, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // loot is emptied
        noWeapon(0xe69886, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});                          // name of a weapon
        noWeapon(0xfaae3b, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});                          // projectile
        noWeapon(0x1014977, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});
        // Client
        noWeapon(0xa3763a, 6, {0xc7, 0x83, 0xa0, 0x16, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00});  // new weapon
        noWeapon(0x691b29, 1, {0xb8, 0xff, 0x00, 0x00, 0x00});                                // new loot
        noWeapon(0x693ccc, 1, {0xb8, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0x8839fb, 1, {0xb9, 0xff, 0x00, 0x00, 0x00});                                // name of loot
        noWeapon(0x883a5a, 1, {0xb8, 0xff, 0x00, 0x00, 0x00});                                // loot gets its name
        noWeapon(0x883b0b, 1, {0xb8, 0xff, 0x00, 0x00, 0x00});                                // mods of loot, asked
        noWeapon(0x883be6, 1, {0xb8, 0xff, 0x00, 0x00, 0x00});                                // and set
        noWeapon(0x9e45b6, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});                          // projectile
        noWeapon(0x9e5c5c, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0xa51d20, 2, {0x81, 0xfa, 0xff, 0x00, 0x00, 0x00});                          // weapon
        noWeapon(0xa5c67b, 2, {0x81, 0xfd, 0xff, 0x00, 0x00, 0x00});
        // Mod inventory, values: "any weapon" when a mod is added or set, and an empty slot, 7fff ff 00
        noWeapon(0xdc67b4, 2, {0x41, 0xbf, 0xff, 0x00, 0x00, 0x00});
        noWeapon(0xdc6d3c, 2, {0x41, 0xbe, 0xff, 0x00, 0x00, 0x00});
        value(0xd8f893, 2, 0x00ff7fff, emptySlot, {0xc7, 0x00, 0xff, 0x7f, 0xff, 0x00});
        {
            // Load of a save: the count is in al. The slot starts as "no mod, no weapon".
            auto patch = Expect(host + 0xd8f79d, {0x88, 0x43, 0x03,        // mov [rbx+3],al
                                                  0xc6, 0x43, 0x02, 0xff,  // mov byte[rbx+2],ff
                                                  0x66, 0x89, 0x2b},       // mov [rbx],bp
                                differs);
            patch.after = {0xc7, 0x03, 0xff, 0xff, 0xff, 0x00, // mov dword[rbx],00ffffff
                           0x88, 0x43, 0x03,                   // mov [rbx+3],al
                           0x90};
            all.push_back(std::move(patch));
        }
        Fields(host, all);
        Slots(host, all);
        patches_ = all;
        return all;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !stubs_)
            return;
        VirtualFree(stubs_, 0, MEM_RELEASE);
        stubs_ = nullptr;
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
    static constexpr const char *differs = "Weapon type code differs";
    static constexpr std::uint32_t emptySlot = 0x00ffffff;

    // The descriptions of the 3 networked fields. The game counts their bits when it starts a server, so this is only
    // right before that.
    static void Fields(std::uintptr_t host, std::vector<native::Patch> &all)
    {
        using namespace native;
        struct Field
        {
            std::uintptr_t rva;
            std::uint32_t offset;
            std::string_view name;
        };
        static constexpr Field fields[] = {
            {0x16a35c110 - 0x140000000, 0x1590, "m_weaponNameIndex"},  // weapon
            {0x16a354a70 - 0x140000000, 0x1200, "m_weaponClassIndex"}, // projectile
            {0x16a356368 - 0x140000000, 0x34, "m_weaponClassIndex"},   // trail
        };
        for (auto &field : fields)
        {
            const auto *prop = reinterpret_cast<const unsigned char *>(host + field.rva);
            const char *name;
            std::memcpy(&name, prop + 0x40, sizeof(name));
            Need(name && field.name == name, "Weapon type network field is not set up");
            Need(Read32(prop) == 0 && Read32(prop + 4) == 8 && Read32(prop + 0x48) == 4 &&
                     std::uint32_t(Read32(prop + 0x78)) == field.offset,
                 "Weapon type network field differs");
            Need(Read32(prop + 0x80) == -1, "Weapon type network field is already in use; restart required");
            all.push_back({host + field.rva + 4, {8, 0, 0, 0}, {bits, 0, 0, 0}});
        }
    }
    // The places that take a slot of the mod inventory apart or put it together.
    void Slots(std::uintptr_t host, std::vector<native::Patch> &all)
    {
        using namespace native;
        stubs_ = AllocateNear(host, stubBytes);
        Need(stubs_ != nullptr, "Could not allocate the weapon type code near the game code");
        Code code(stubs_, stubBytes);
        const auto replace = [&](std::uintptr_t rva, std::initializer_list<unsigned char> bytes) {
            auto patch = Expect(host + rva, bytes, differs);
            Jump(patch, code.Here());
            all.push_back(std::move(patch));
        };
        // Script asks for the inventory: server, client
        const auto get = [&](std::uintptr_t mod, std::uintptr_t weapon, std::uintptr_t skip) {
            replace(mod, {0x48, 0x0f, 0xbf, 0xcb,              // movsx rcx,bx
                          0x48, 0x8b, 0x14, 0xc8});            // mov rdx,[rax+rcx*8]
            code.Bytes({0x0f, 0xb7, 0xcb});                    // movzx ecx,bx
            code.Bytes({0x81, 0xe1, 0xff, 0x7f, 0x00, 0x00});  // and ecx,7fff
            code.Bytes({0x48, 0x8b, 0x14, 0xc8});              // mov rdx,[rax+rcx*8]
            code.JumpTo(host + mod + 8);
            replace(weapon, {0x41, 0x80, 0xfe, 0xff,                          // cmp r14b,ff
                             0x74, 0x4f,                                      // je <skip>
                             0x0f, 0xb6, 0x94, 0x24, 0x82, 0x00, 0x00, 0x00,  // movzx edx,byte[rsp+82]
                             0x81, 0xfa, 0xff, 0x00, 0x00, 0x00,              // cmp edx,ff
                             0x74, 0x0f});                                    // je <empty name>
            code.Bytes({0x0f, 0xb7, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00});     // movzx edx,word[rsp+80]
            code.Bytes({0xc1, 0xea, 0x0f, 0xc1, 0xe2, 0x08});                 // shr edx,0f; shl edx,8
            code.Bytes({0x8a, 0x94, 0x24, 0x82, 0x00, 0x00, 0x00});           // mov dl,[rsp+82]
            code.Bytes({0x81, 0xfa});                                         // cmp edx,none
            code.U32(none);
            code.JumpIf(equal, host + skip);
            code.JumpTo(host + weapon + 22);
        };
        get(0xbe86c2, 0xbe86ef, 0xbe8744);
        get(0x85f499, 0x85f4c0, 0x85f515);
        // Save
        replace(0xd8f6f3, {0x48, 0x0f, 0xbf, 0x07,                 // movsx rax,word[rdi]
                           0x48, 0x8b, 0xcb});                     // mov rcx,rbx
        code.Bytes({0x0f, 0xb7, 0x07});                            // movzx eax,word[rdi]
        code.Bytes({0x25, 0xff, 0x7f, 0x00, 0x00});                // and eax,7fff
        code.Bytes({0x48, 0x8b, 0xcb});                            // mov rcx,rbx
        code.JumpTo(host + 0xd8f6fa);
        replace(0xd8f70f, {0x0f, 0xb6, 0x47, 0x02, 0x3c, 0xff, 0x74, 0x1d,                      // al = weapon; ff?
                           0x0f, 0xb6, 0xd0, 0x81, 0xfa, 0xff, 0x00, 0x00, 0x00, 0x74, 0x12});  // edx = weapon; ff?
        code.Bytes({0x0f, 0xb7, 0x17});                            // movzx edx,word[rdi]
        code.Bytes({0xc1, 0xea, 0x0f, 0xc1, 0xe2, 0x08});          // shr edx,0f; shl edx,8
        code.Bytes({0x8a, 0x57, 0x02});                            // mov dl,[rdi+2]
        code.Bytes({0x81, 0xfa});                                  // cmp edx,none
        code.U32(none);
        code.JumpIf(equal, host + 0xd8f734);
        code.JumpTo(host + 0xd8f722);
        // Load: the mod first, "no weapon" until its name is read
        replace(0xd8f843, {0x66, 0x44, 0x89, 0x0b,                 // mov [rbx],r9w
                           0x48, 0x8d, 0x54, 0x24, 0x20});         // lea rdx,[rsp+20]
        code.Bytes({0x41, 0x81, 0xc9, 0x00, 0x80, 0x00, 0x00});    // or r9d,8000
        code.Bytes({0x66, 0x44, 0x89, 0x0b});
        code.Bytes({0x48, 0x8d, 0x54, 0x24, 0x20});
        code.JumpTo(host + 0xd8f84c);
        replace(0xd8f87f, {0x88, 0x43, 0x02,                       // mov [rbx+2],al
                           0xeb, 0x90});                           // jmp d8f814
        code.Bytes({0x88, 0x43, 0x02});
        code.Bytes({0x66, 0x81, 0x23, 0xff, 0x7f});                // and word[rbx],7fff
        code.Bytes({0xc1, 0xe8, 0x08, 0xc1, 0xe0, 0x0f});          // shr eax,8; shl eax,0f
        code.Bytes({0x66, 0x09, 0x03});                            // or [rbx],ax
        code.JumpTo(host + 0xd8f814);
        // Add a mod: r8w = mod, r15d = weapon, rcx = slot. eax is free in both places.
        replace(0xdc68c7, {0x66, 0x44, 0x39, 0x01, 0x75, 0x10,     // cmp [rcx],r8w; jne
                           0x0f, 0xb6, 0x41, 0x02,                 // movzx eax,byte[rcx+2]
                           0x41, 0x3b, 0xc7, 0x75, 0x07});         // cmp eax,r15d; jne
        code.Bytes({0x0f, 0xb7, 0x01});                            // movzx eax,word[rcx]
        code.Bytes({0x25, 0xff, 0x7f, 0x00, 0x00});                // and eax,7fff
        code.Bytes({0x66, 0x41, 0x3b, 0xc0});                      // cmp ax,r8w
        code.JumpIf(notEqual, host + 0xdc68dd);
        code.Bytes({0x0f, 0xb7, 0x01});                            // movzx eax,word[rcx]
        code.Bytes({0xc1, 0xe8, 0x0f, 0xc1, 0xe0, 0x08});          // shr eax,0f; shl eax,8
        code.Bytes({0x8a, 0x41, 0x02});                            // mov al,[rcx+2]
        code.Bytes({0x41, 0x3b, 0xc7});                            // cmp eax,r15d
        code.JumpIf(notEqual, host + 0xdc68dd);
        code.JumpTo(host + 0xdc68d6);
        replace(0xdc690b, {0x66, 0x44, 0x89, 0x01,                 // mov [rcx],r8w
                           0x44, 0x88, 0x79, 0x02});               // mov [rcx+2],r15b
        code.Bytes({0x41, 0x8b, 0xc7});                            // mov eax,r15d
        code.Bytes({0xc1, 0xe8, 0x08, 0xc1, 0xe0, 0x0f});          // shr eax,8; shl eax,0f
        code.Bytes({0x66, 0x41, 0x0b, 0xc0});                      // or ax,r8w
        code.Bytes({0x66, 0x89, 0x01});                            // mov [rcx],ax
        code.Bytes({0x44, 0x88, 0x79, 0x02});
        code.JumpTo(host + 0xdc6913);
        // Set the inventory: si = mod, r14d = weapon, [r13+r8*4+5f2c] = slot. The call after it overwrites eax.
        replace(0xdc6fe0, {0x66, 0x43, 0x89, 0xb4, 0x85, 0x2c, 0x5f, 0x00, 0x00,  // mov [slot],si
                           0x48, 0x8b, 0xcb,                                      // mov rcx,rbx
                           0x47, 0x88, 0xb4, 0x85, 0x2e, 0x5f, 0x00, 0x00});      // mov [slot+2],r14b
        code.Bytes({0x41, 0x8b, 0xc6});                                           // mov eax,r14d
        code.Bytes({0xc1, 0xe8, 0x08, 0xc1, 0xe0, 0x0f});                         // shr eax,8; shl eax,0f
        code.Bytes({0x66, 0x0b, 0xc6});                                           // or ax,si
        code.Bytes({0x66, 0x43, 0x89, 0x84, 0x85, 0x2c, 0x5f, 0x00, 0x00});       // mov [slot],ax
        code.Bytes({0x48, 0x8b, 0xcb});
        code.Bytes({0x47, 0x88, 0xb4, 0x85, 0x2e, 0x5f, 0x00, 0x00});
        code.JumpTo(host + 0xdc6ff4);
        DWORD old = 0;
        Need(VirtualProtect(stubs_, stubBytes, PAGE_EXECUTE_READ, &old) != 0, "Could not publish the weapon type code");
        FlushInstructionCache(GetCurrentProcess(), stubs_, stubBytes);
    }

    static constexpr unsigned char equal = 4, notEqual = 5;
    static constexpr std::size_t stubBytes = 0x1000;
    unsigned char *stubs_ = nullptr;
    std::vector<native::Patch> patches_;
    bool published_ = false;
};
} // namespace resource::assettracker
