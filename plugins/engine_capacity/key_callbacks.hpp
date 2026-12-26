#pragma once
#include "native_patch.hpp"
#include <memory>

namespace resource::assettracker
{
// Client scripts hang their functions on console commands with RegisterConCommandTriggeredCallback. The game has 50
// records for that in one array, copies the ones it is about to run to an array of 50 on its stack and remembers 15
// pressed commands a frame. Here the records grow whenever the free list is empty and the other 2 grow with what a
// frame holds, so scripts have no limit left to share.
class KeyCallbacks
{
  public:
    using Patch = native::Patch;
    // A record of the game: the script function, the command it hangs on, and the neighbours in its list.
    struct Record
    {
        std::uint64_t function[2];
        void *command;
        Record *previous, *next;
    };
    static_assert(sizeof(Record) == 0x28);
    static constexpr std::size_t stockRecords = 50, stockPressed = 15;

    std::vector<Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        Need(!stubs_, "Key callbacks already prepared");
        static constexpr const char *differs = "Key callback code differs";
        const auto code = [&](std::uint32_t rva, std::initializer_list<unsigned char> bytes) {
            return Expect(host + rva, bytes, differs);
        };
        // Where the game keeps the first free record, the pressed commands and their number.
        const auto take = code(0x784615, {0x48, 0x8b, 0x05, 0x04, 0x66, 0xe1, 0x27}); // mov rax,[free]
        const auto press = code(0x7844ac, {0x4c, 0x8d, 0x05, 0x4d, 0xc9, 0xe0, 0x27}); // lea r8,[pressed]
        auto trigger = code(0x7844a0, {0x48, 0x63, 0x0d, 0x2d, 0xe9, 0xe0, 0x27});     // movsxd rcx,[count]
        code(0x7844a7, {0x83, 0xf9, 0x0f, 0x7d, 0x13});                                // cmp ecx,15; jge
        code(0x7844b3, {0x49, 0x89, 0x14, 0xc8, 0xff, 0xc1});                          // mov [r8+rcx*8],rdx; inc ecx
        free_ = reinterpret_cast<Record **>(Target(take, 0, 3, 7));
        pressed_ = reinterpret_cast<Record **>(Target(press, 0, 3, 7));
        count_ = reinterpret_cast<std::int32_t *>(Target(trigger, 0, 3, 7));
        // The list of a command and the size of a record, as the code around reads them.
        code(0x7846a8, {0x48, 0x89, 0x43, 0x20, 0x0f, 0x11, 0x03, 0x48, 0x89, 0x7b, 0x10}); // next, function, command
        // A new client script engine: the stock records are free again, so are the added ones. Only rbx and rdi live.
        auto fresh = code(0x7836ec, {0x48, 0x8b, 0x0d, 0xe5, 0xd1, 0x7c, 0x27}); // mov rcx,[command system]
        // No free record: rax is 0.
        auto empty = code(0x784621, {0x8d, 0x50, 0x32, 0x48, 0x8d, 0x0d, 0xe5, 0x54, 0xc9, 0x00});
        code(0x784653, {0x48, 0x8b, 0x50, 0x20, 0x48, 0x8d, 0x48, 0x20}); // mov rdx,[rax+20]; lea rcx,[rax+20]
        // Run what was pressed: from the read of the count to the end of the loop over the copies.
        auto run = code(0x783fa6, {0x8b, 0x05, 0x28, 0xee, 0xe0, 0x27, 0x44, 0x8b, 0xcd, 0x85, 0xc0, 0x7e, 0x65,
                                   0x4c, 0x8b, 0xc5, 0x4c, 0x8d, 0x15, 0x43, 0xce, 0xe0, 0x27});
        Need(Target(run, 0, 2, 6) == Address(count_) && Target(run, 16, 3, 7) == Address(pressed_), differs);
        const auto call = code(0x784040, {0x48, 0x89, 0x6c, 0x24, 0x28, 0x4c, 0x8d, 0x44, 0x24, 0x30, 0x41,
                                          0xb9, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0x6c, 0x24, 0x20, 0x48,
                                          0x8b, 0xd3, 0x48, 0x8b, 0xce, 0xe8, 0x90, 0x1b, 0x8d, 0x00});
        script_ = reinterpret_cast<Script>(Target(call, 27, 1, 5));
        code(0x784080, {0x4c, 0x8d, 0x9c, 0x24, 0x10, 0x08, 0x00, 0x00}); // lea r11,[rsp+810]

        stubs_ = AllocateNear(host, stubBytes);
        Need(stubs_ != nullptr, "Could not allocate the key callback code near the game code");
        Code stubs(stubs_, stubBytes);
        const auto load = [&](auto function) {
            stubs.Bytes({0x48, 0xb8}); // mov rax,<function>
            stubs.U64(reinterpret_cast<std::uint64_t>(function));
        };
        const auto rip = [&](std::initializer_list<unsigned char> opcode, std::uintptr_t target) {
            stubs.Bytes(opcode);
            stubs.U32(std::uint32_t(Relative(target, stubs.Here() + 4)));
        };

        Jump(trigger, stubs.Here());
        load(&Trigger);
        stubs.Bytes({0xff, 0xe0}); // jmp rax

        Jump(fresh, stubs.Here());
        load(&Reset);
        stubs.Bytes({0xff, 0xd0}); // call rax
        rip({0x48, 0x8b, 0x0d}, Target(fresh, 0, 3, 7));
        stubs.JumpTo(host + 0x7836f3);

        Jump(empty, stubs.Here());
        load(&Grow);
        stubs.Bytes({0xff, 0xd0});       // call rax
        stubs.Bytes({0x48, 0x85, 0xc0}); // test rax,rax
        stubs.JumpIf(5, host + 0x784653);
        stubs.Bytes({0x8d, 0x50, 0x32}); // out of memory: the message of the game
        rip({0x48, 0x8d, 0x0d}, Target(empty, 3, 3, 7));
        stubs.JumpTo(host + 0x78462b);

        // The call is made from the game's own function, so that a stack walk through a script call finds its frame.
        {
            const auto entry = stubs.Here();
            load(&Run);
            stubs.Bytes({0xff, 0xe0});
            run.after.assign(run.before.size(), 0x90);
            const unsigned char arguments[] = {0x48, 0x8b, 0xce,              // mov rcx,rsi: the script engine
                                               0x48, 0x8d, 0x54, 0x24, 0x30}; // lea rdx,[rsp+30]: the player
            std::memcpy(run.after.data(), arguments, sizeof(arguments));
            constexpr std::size_t callAt = sizeof(arguments), jumpAt = callAt + 5;
            const auto toRun = Relative(entry, run.address + jumpAt);
            const auto toEnd = Relative(host + 0x784080, run.address + jumpAt + 5);
            run.after[callAt] = 0xe8;
            std::memcpy(run.after.data() + callAt + 1, &toRun, sizeof(toRun));
            run.after[jumpAt] = 0xe9;
            std::memcpy(run.after.data() + jumpAt + 1, &toEnd, sizeof(toEnd));
        }
        DWORD old = 0;
        Need(VirtualProtect(stubs_, stubBytes, PAGE_EXECUTE_READ, &old) != 0, "Could not publish the key callbacks");
        FlushInstructionCache(GetCurrentProcess(), stubs_, stubBytes);
        patches_ = {trigger, fresh, empty, run};
        return patches_;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !stubs_)
            return;
        VirtualFree(stubs_, 0, MEM_RELEASE);
        stubs_ = nullptr;
    }
    bool Active() const
    {
        if (!published_)
            return false;
        for (const auto &patch : patches_)
            if (std::memcmp(reinterpret_cast<const void *>(patch.address), patch.after.data(), patch.after.size()))
                return false;
        return true;
    }
    static std::size_t Added() { return blocks_.size() * stockRecords; }

  private:
    using Script = void (*)(void *engine, Record *function, void *arguments, std::int64_t count, void *, void *);

    // Links the next block of records into the empty free list and returns its first record.
    static Record *Grow() noexcept
    {
        if (used_ == blocks_.size())
        {
            try
            {
                blocks_.push_back(std::make_unique<Record[]>(stockRecords));
            }
            catch (const std::bad_alloc &)
            {
                return nullptr;
            }
        }
        Record *block = blocks_[used_++].get();
        for (std::size_t i = 0; i < stockRecords; ++i)
            block[i] = {{0, 0}, nullptr, i ? &block[i - 1] : nullptr, i + 1 < stockRecords ? &block[i + 1] : nullptr};
        return *free_ = block;
    }
    static void Reset() noexcept
    {
        used_ = 0;
        more_.clear();
    }
    // The game empties its own list in several places by setting the count to 0. What did not fit there is valid only
    // while that list is full, so it goes with it.
    static void Trigger(void *, Record *list)
    {
        if (*count_ >= std::int32_t(stockPressed))
            return more_.push_back(list);
        more_.clear();
        pressed_[(*count_)++] = list;
    }
    static void Run(void *engine, void *player)
    {
        // Copies, because a function may add and remove records.
        std::vector<Record> records;
        const auto add = [&](const Record *record) {
            for (; record; record = record->next)
                records.push_back(*record);
        };
        const auto count = *count_;
        for (std::int32_t i = 0; i < count; ++i)
        {
            add(pressed_[i]);
            pressed_[i] = nullptr;
        }
        if (count >= std::int32_t(stockPressed))
            for (const auto *list : more_)
                add(list);
        more_.clear();
        *count_ = 0;
        for (auto &record : records)
            script_(engine, &record, player, 1, nullptr, nullptr);
    }

    static constexpr std::size_t stubBytes = 0x1000;
    static inline Record **free_ = nullptr, **pressed_ = nullptr;
    static inline std::int32_t *count_ = nullptr;
    static inline Script script_ = nullptr;
    static inline std::vector<std::unique_ptr<Record[]>> blocks_;
    static inline std::size_t used_ = 0;
    static inline std::vector<Record *> more_;
    unsigned char *stubs_ = nullptr;
    std::vector<Patch> patches_;
    bool published_ = false;
};
} // namespace resource::assettracker
