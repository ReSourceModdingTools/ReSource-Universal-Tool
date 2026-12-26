#pragma once
#include "native_patch.hpp"

namespace resource::assettracker
{
// scripts/audio/banks.rson names the sound banks of the game. The client and the server each keep a list with room for
// 16 names, the client also 2 lists with the 16 handles Miles gave it, and the reader refuses a longer file. Miles
// itself numbers its banks with one byte and has 255 slots, so that is the length of the lists here.
class SoundBankSlots
{
  public:
    using Patch = native::Patch;
    static constexpr std::size_t stockBanks = 16, banks = 255, nameBytes = 64;
    static constexpr std::size_t countOffset = banks * nameBytes;
    static constexpr std::uint32_t serverNames = 0x25e58264, clientNames = 0x255b9728, clientHandles = 0x255b9b30,
                                   metadataHandles = 0xd4df268;

    using Log = void (*)(const char *line);

    std::vector<Patch> Prepare(std::uintptr_t host, Log log)
    {
        using namespace native;
        Need(!near_, "Sound bank lists already prepared");
        static constexpr const char *differs = "Sound bank list code differs";
        const auto stockCount = [&](std::uint32_t names) {
            return *reinterpret_cast<const std::uint32_t *>(host + names + stockBanks * nameBytes);
        };
        Need(stockCount(serverNames) <= stockBanks && stockCount(clientNames) <= stockBanks,
             "Sound bank lists already exceeded their original size; restart required");
        near_ = AllocateNear(host, blockBytes);
        Need(near_ != nullptr, "Could not allocate the sound bank lists near the game code");
        const auto server = Address(near_ + serverList), client = Address(near_ + clientList);
        const auto handles = Address(near_ + handleList), metadata = Address(near_ + metadataList);

        std::vector<Patch> patches;
        // One rip-relative operand per entry; it has to point at the original list first.
        const auto move = [&](Patch patch, std::size_t start, std::size_t at, std::size_t size, std::uint32_t from,
                              std::uintptr_t to) {
            Need(Target(patch, start, at, size) == host + from, differs);
            Retarget(patch, start, at, size, to);
            patches.push_back(std::move(patch));
        };
        const auto code = [&](std::uint32_t rva, std::initializer_list<unsigned char> bytes) {
            return Expect(host + rva, bytes, differs);
        };
        constexpr auto stockCountOffset = std::uint32_t(stockBanks * nameBytes);

        // The reader, shared by both sides: where it stores the count and how many it takes.
        for (auto patch : {code(0xbbfe89, {0x45, 0x89, 0xa5, 0x00, 0x04, 0x00, 0x00}),
                           code(0xbbffb3, {0x41, 0x89, 0x85, 0x00, 0x04, 0x00, 0x00})})
        {
            const auto offset = std::uint32_t(countOffset);
            std::memcpy(patch.after.data() + 3, &offset, sizeof(offset));
            patches.push_back(std::move(patch));
        }
        Code stubs(near_ + stubPage, stubBytes);
        {
            auto check = code(0xbbfef2, {0x83, 0xf8, 0x10, 0x76, 0x16}); // cmp eax,16; jbe
            Jump(check, stubs.Here());
            stubs.Bytes({0x3d}); // cmp eax,255
            stubs.U32(std::uint32_t(banks));
            stubs.JumpIf(6, host + 0xbbff0d);
            stubs.JumpTo(host + 0xbbfef7);
            patches.push_back(std::move(check));
            auto message = code(0xbbfef7, {0xba, 0x10, 0x00, 0x00, 0x00}); // mov edx,16: the number in the message
            const auto number = std::uint32_t(banks);
            std::memcpy(message.after.data() + 1, &number, sizeof(number));
            patches.push_back(std::move(message));
        }

        // The SDK replaces the reader by its own, which also reads the lists of the mods and knows only the original
        // layout. So both callers go through Read, which takes the count from where the reader in place left it.
        reader_ = reinterpret_cast<Reader>(host + 0xbbfdf0);
        log_ = log;
        const auto read = stubs.Here();
        stubs.Bytes({0x48, 0xb8}); // mov rax,Read
        stubs.U64(Address(reinterpret_cast<const void *>(&Read)));
        stubs.Bytes({0xff, 0xe0}); // jmp rax
        move(code(0x103de21, {0xe8, 0xca, 0x1f, 0xb8, 0xff}), 0, 1, 5, 0xbbfdf0, read);
        move(code(0x95aba9, {0xe8, 0x42, 0x52, 0x26, 0x00}), 0, 1, 5, 0xbbfdf0, read);

        // Server.
        move(code(0x103de17, {0x48, 0x8d, 0x35, 0x46, 0xa4, 0xe1, 0x24}), 0, 3, 7, serverNames, server);
        move(code(0x103de28, {0x39, 0x3d, 0x36, 0xa8, 0xe1, 0x24}), 0, 2, 6, serverNames + stockCountOffset,
             server + countOffset);
        move(code(0x103e111, {0x48, 0x8d, 0x35, 0x4c, 0xa1, 0xe1, 0x24}), 0, 3, 7, serverNames, server);
        move(code(0x103e118, {0x44, 0x3b, 0x35, 0x45, 0xa5, 0xe1, 0x24}), 0, 3, 7, serverNames + stockCountOffset,
             server + countOffset);

        // Client.
        move(code(0x95ab9f, {0x48, 0x8d, 0x05, 0x82, 0xeb, 0xc5, 0x24}), 0, 3, 7, clientNames, client);
        move(code(0x95abae, {0x44, 0x39, 0x2d, 0x73, 0xef, 0xc5, 0x24}), 0, 3, 7, clientNames + stockCountOffset,
             client + countOffset);
        move(code(0x95abd0, {0x48, 0x8d, 0x05, 0x51, 0xeb, 0xc5, 0x24}), 0, 3, 7, clientNames, client);
        {
            // lea rax,[sound state]; mov [rax+r13*8+0x530],rdi
            constexpr std::uint32_t inState = 0x530;
            auto store = code(0x95af7d, {0x48, 0x8d, 0x05, 0x7c, 0xe6, 0xc5, 0x24,
                                         0x4a, 0x89, 0xbc, 0xe8, 0x30, 0x05, 0x00, 0x00});
            const std::uint32_t none = 0;
            std::memcpy(store.after.data() + 11, &none, sizeof(none));
            move(std::move(store), 0, 3, 7, clientHandles - inState, handles);
        }
        move(code(0x95af93, {0x44, 0x3b, 0x25, 0x8e, 0xeb, 0xc5, 0x24}), 0, 3, 7, clientNames + stockCountOffset,
             client + countOffset);
        move(code(0x95b047, {0x8b, 0x1d, 0xdb, 0xea, 0xc5, 0x24}), 0, 2, 6, clientNames + stockCountOffset,
             client + countOffset);
        move(code(0x95b04d, {0x48, 0x8d, 0x15, 0xdc, 0xea, 0xc5, 0x24}), 0, 3, 7, clientHandles, handles);
        move(code(0x95b054, {0x48, 0x8d, 0x0d, 0x0d, 0x42, 0xb8, 0x0c}), 0, 3, 7, metadataHandles, metadata);
        // The sound lookup reads its copy of the handles through a register that also serves other fields, so only the
        // 2 reads move.
        {
            auto read = code(0x9afc00, {0x4b, 0x8b, 0x6c, 0xf5, 0x38}); // mov rbp,[r13+r14*8+0x38]
            Jump(read, stubs.Here());
            stubs.Bytes({0x48, 0xbd}); // mov rbp,<list>
            stubs.U64(metadata);
            stubs.Bytes({0x4a, 0x8b, 0x6c, 0xf5, 0x00}); // mov rbp,[rbp+r14*8]
            stubs.JumpTo(host + 0x9afc05);
            patches.push_back(std::move(read));
        }
        {
            auto read = code(0x9afce0, {0x49, 0x8b, 0x74, 0xed, 0x38}); // mov rsi,[r13+rbp*8+0x38]
            Jump(read, stubs.Here());
            stubs.Bytes({0x48, 0xbe}); // mov rsi,<list>
            stubs.U64(metadata);
            stubs.Bytes({0x48, 0x8b, 0x34, 0xee}); // mov rsi,[rsi+rbp*8]
            stubs.JumpTo(host + 0x9afce5);
            patches.push_back(std::move(read));
        }
        DWORD old = 0;
        Need(VirtualProtect(near_ + stubPage, stubBytes, PAGE_EXECUTE_READ, &old) != 0,
             "Could not publish the sound bank stubs");
        FlushInstructionCache(GetCurrentProcess(), near_ + stubPage, stubBytes);

        // The game may already have its banks.
        const auto carry = [&](std::size_t list, std::uint32_t names) {
            const auto count = stockCount(names);
            std::memcpy(near_ + list, reinterpret_cast<const void *>(host + names), count * nameBytes);
            std::memcpy(near_ + list + countOffset, &count, sizeof(count));
        };
        carry(serverList, serverNames);
        carry(clientList, clientNames);
        std::memcpy(near_ + handleList, reinterpret_cast<const void *>(host + clientHandles), stockBanks * 8);
        std::memcpy(near_ + metadataList, reinterpret_cast<const void *>(host + metadataHandles), stockBanks * 8);
        first_ = {patches.front().address, patches.front().after};
        return patches;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !near_)
            return;
        VirtualFree(near_, 0, MEM_RELEASE);
        near_ = nullptr;
    }
    bool Active() const
    {
        return published_ && !std::memcmp(reinterpret_cast<const void *>(first_.address), first_.bytes.data(),
                                          first_.bytes.size());
    }
    const unsigned char *ServerList() const { return near_ + serverList; }
    const unsigned char *ClientList() const { return near_ + clientList; }

  private:
    using Reader = void (*)(unsigned char *list);
    static inline Reader reader_ = nullptr;
    static inline Log log_ = nullptr;

    static void Read(unsigned char *list)
    {
        constexpr std::uint32_t untouched = UINT32_MAX;
        constexpr std::size_t stockCountOffset = stockBanks * nameBytes;
        std::memset(list, 0, countOffset);
        std::memcpy(list + countOffset, &untouched, sizeof(untouched));
        reader_(list);
        std::uint32_t count;
        std::memcpy(&count, list + countOffset, sizeof(count));
        const bool stockLayout = count == untouched;
        if (stockLayout)
        {
            // The count sits where this list keeps its 17th name.
            std::memcpy(&count, list + stockCountOffset, sizeof(count));
            std::memset(list + stockCountOffset, 0, sizeof(count));
            if (count > stockBanks)
                count = 0;
            std::memcpy(list + countOffset, &count, sizeof(count));
        }
        if (log_)
        {
            char text[128];
            std::snprintf(text, sizeof(text), "Sound bank list read: %u banks, reader with room for %u", unsigned(count),
                          unsigned(stockLayout ? stockBanks : banks));
            log_(text);
        }
    }

    // Names and count of each side, the 2 handle lists, then the stubs on their own page.
    static constexpr std::size_t listBytes = countOffset + nameBytes, handleBytes = (banks + 1) * 8;
    static constexpr std::size_t serverList = 0, clientList = listBytes, handleList = 2 * listBytes,
                                 metadataList = handleList + handleBytes, stubPage = metadataList + handleBytes,
                                 stubBytes = 0x1000, blockBytes = stubPage + stubBytes;
    static_assert(stubPage % 0x1000 == 0);

    struct
    {
        std::uintptr_t address = 0;
        std::vector<unsigned char> bytes;
    } first_;
    unsigned char *near_ = nullptr;
    bool published_ = false;
};
} // namespace resource::assettracker
