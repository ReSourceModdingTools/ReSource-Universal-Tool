// Elements of client and UI scripts: the game's own code that adds and removes them, before and after the patch.
// The executable is mapped, never started.
// Usage: hud_elements_tests <r5apex.exe>
#include "../plugins/engine_capacity/hud_elements.hpp"
#include <memory>
using resource::assettracker::HudElements;
namespace native = resource::assettracker::native;
namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old;
    native::Need(VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old) != 0,
                 "VirtualProtect");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
}
void replace(std::uintptr_t address, const void *function)
{
    unsigned char code[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
    std::memcpy(code + 2, &function, sizeof(function));
    write(address, code, sizeof(code));
}
std::int64_t live = 0;
struct Element
{
    void **table;
    unsigned char pad[0x18];
    std::int32_t index, unused; // +20
    void *panel;                // +28
    std::int64_t handle;        // +30
    void *manager, *parent, *child, *previous, *next;
    unsigned char rest[0x210];
};
static_assert(sizeof(Element) == 0x270 && offsetof(Element, next) == 0x58);
void destroy(Element *element, unsigned) { --live, delete element; }
void *elementTable[] = {reinterpret_cast<void *>(&destroy)};
Element *construct(Element *element, void *panel, void *manager)
{
    *element = {};
    element->table = elementTable;
    element->panel = panel;
    element->handle = -1;
    element->manager = manager;
    ++live;
    return element;
}
void *allocate(void *, std::size_t) { return new Element; }
std::int64_t registered() { return 7; }
void nothing() {}
struct Panel
{
    unsigned char bytes[0x160]{};
};
using Add = Element *(*)(unsigned char *, Panel *);
using Remove = void (*)(unsigned char *, Element *);
using Clear = void *(*)(unsigned char *);
struct Result
{
    std::size_t added, wrong;
    std::int64_t left;
};
// Adds elements, removes every 3rd, adds again and ends with one of the 2 functions that remove all.
Result run(std::uintptr_t host, std::size_t wanted, bool destroyManager)
{
    const auto add = reinterpret_cast<Add>(host + 0x98dba0);
    const auto remove = reinterpret_cast<Remove>(host + 0x98e480);
    auto manager = std::make_unique<unsigned char[]>(0xfa50);
    std::memset(manager.get(), 0xcd, HudElements::countAt); // the game does not clear it
    Result result{};
    std::vector<Element *> all;
    Panel panel;
    const auto more = [&](std::size_t count) {
        for (std::size_t i = 0; i < count; ++i)
            if (auto *element = add(manager.get(), &panel))
                all.push_back(element);
    };
    more(wanted);
    result.added = all.size();
    std::vector<Element *> kept;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i % 3)
            kept.push_back(all[i]);
        else
            remove(manager.get(), all[i]);
    all = kept;
    more(wanted / 4);
    unsigned char *first = manager.get() + HudElements::arrayAt;
    if (wanted > std::size_t(HudElements::stockElements))
        std::memcpy(&first, first, sizeof(first));
    auto **array = reinterpret_cast<Element **>(first);
    for (auto *element : all)
        result.wrong += array[element->index] != element;
    std::int32_t count;
    std::memcpy(&count, manager.get() + HudElements::countAt, sizeof(count));
    result.wrong += std::size_t(count) != all.size();
    reinterpret_cast<Clear>(host + (destroyManager ? 0x97cde0 : 0x98e560))(manager.get());
    result.left = live;
    return result;
}
} // namespace

int main(int argc, char **argv)
try
{
    native::Need(argc == 2, "usage: hud_elements_tests <r5apex.exe>");
    const auto image = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    native::Need(image != nullptr, "could not map the executable");
    const auto host = native::Address(image);
    void *heapTable[] = {nullptr, reinterpret_cast<void *>(&allocate)};
    void *heap[] = {heapTable}, *heapPointer = heap;
    write(host + 0xd40b538, &heapPointer, sizeof(heapPointer));
    replace(host + 0x97d590, reinterpret_cast<void *>(&construct));
    replace(host + 0x1056680, reinterpret_cast<void *>(&registered));
    for (const auto rva : {0x10567b0, 0x9c4ae0, 0x117fcf0, 0x8ddb70})
        replace(host + rva, reinterpret_cast<void *>(&nothing));

    const std::size_t stock = HudElements::stockElements, many = stock * 5 + 3;
    auto result = run(host, stock, true);
    check(result.added == stock && !result.wrong && !result.left, "before: 8000 elements work");
    {
        Panel panel;
        auto manager = std::make_unique<unsigned char[]>(0xfa50);
        std::int32_t full = HudElements::stockElements;
        std::memcpy(manager.get() + HudElements::countAt, &full, sizeof(full));
        check(!reinterpret_cast<Add>(host + 0x98dba0)(manager.get(), &panel), "before: element 8001 is refused");
    }

    HudElements elements;
    const auto places = elements.Prepare(host, [](const char *line) { std::printf("     %s\n", line); });
    for (const auto &place : places)
        write(place.address, place.after.data(), place.after.size());
    elements.Publish();
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    check(elements.Active(), "every place is patched");
    for (const bool destroyManager : {false, true})
    {
        result = run(host, many, destroyManager);
        check(result.added == many && !result.wrong && !result.left,
              std::string("after: ") + std::to_string(result.added) + " elements, wrong " +
                  std::to_string(result.wrong) + ", left " + std::to_string(result.left));
    }
    std::printf("     now %s, most %d\n", HudElements::Used().c_str(), HudElements::Most());
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}
