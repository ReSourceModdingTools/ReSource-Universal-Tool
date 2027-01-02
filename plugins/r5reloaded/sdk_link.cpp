#include "sdk_link.hpp"
#include "fixes.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <functional>

namespace fixes::sdk
{
namespace
{
struct Machine
{
    const char *name;
    plugin::Callback callback;
    void (*start)(void *vm);
    std::vector<Function> functions;
    void *running = nullptr;
};
HMODULE sdk = nullptr;
plugin::FactorySystem *factory = nullptr;
plugin::PluginSystem *plugins = nullptr;
npci::VmInterface *bridge = nullptr;

template <Scripts where> void started(void *vm);
std::array<Machine, 3> machines{{{"server", plugin::Callback::server_script_functions, started<Scripts::server>, {}},
                                 {"client", plugin::Callback::client_script_functions, started<Scripts::client>, {}},
                                 {"ui", plugin::Callback::ui_script_functions, started<Scripts::ui>, {}}}};

Machine &machine(Scripts where)
{
    return machines[static_cast<std::size_t>(where)];
}

template <Scripts where> void started(void *vm)
{
    auto &to = machine(where);
    to.running = vm;
    static std::deque<npci::NativeBinding> bindings; // the game writes the types into them and keeps them
    std::string names, refused;
    for (const auto &function : to.functions)
    {
        auto &binding = bindings.emplace_back();
        binding.script_name = function.name;
        binding.native_name = function.native;
        binding.help = function.help;
        binding.returns = function.returns;
        binding.parameters = function.parameters;
        binding.function = reinterpret_cast<void *>(function.call);
        auto &list = bridge->RegisterFunction(vm, &binding, true) < 0 ? refused : names;
        list += (list.empty() ? "" : ",") + std::string(function.name);
    }
    plugin_output::line("script_functions", {{"scripts", to.name}, {"added", names}},
                        refused.empty() ? "" : "the game did not take " + refused);
}

void listen(plugin::Command command, Machine &to)
{
    plugin::Operation operation{command, to.callback, "ResourceR5Reloaded", reinterpret_cast<void *>(to.start)};
    plugins->RunOperation(&operation);
}
}

void connect(const char *module)
{
    sdk = module ? GetModuleHandleA(module) : nullptr;
    const auto get = sdk ? reinterpret_cast<plugin::FactorySystem *(*)()>(GetProcAddress(sdk, "GetFactorySystem")) : nullptr;
    factory = get ? get() : nullptr;
    // Another version lays its functions out differently. Calling into it would crash the game.
    if (!factory || std::strcmp(factory->GetVersion(), "VFactorySystem002") != 0)
    {
        factory = nullptr;
        throw std::runtime_error("the SDK does not offer VFactorySystem002");
    }
    plugins = static_cast<plugin::PluginSystem *>(interface_of("VPluginSystem002"));
    bridge = static_cast<npci::VmInterface *>(interface_of("VSquirrelVMBridge001"));
}

void disconnect()
{
    for (auto &to : machines)
        if (!to.functions.empty())
        {
            listen(plugin::Command::remove, to);
            to.functions.clear();
        }
}

HMODULE module()
{
    if (!sdk)
        throw std::runtime_error("the game did not name its SDK");
    return sdk;
}

void *interface_of(const char *version)
{
    void *found = factory ? factory->GetFactory(version) : nullptr;
    if (!found)
        throw std::runtime_error(std::string("the SDK does not offer ") + version);
    return found;
}

npci::VmInterface &scripts()
{
    return *bridge;
}

void add(Scripts where, const Function &function)
{
    if (!plugins || !bridge)
        throw std::runtime_error("the SDK does not offer its scripts to plugins");
    auto &to = machine(where);
    if (to.functions.empty())
    {
        // A script machine keeps the addresses of the functions as long as it runs.
        HMODULE ignored = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<const wchar_t *>(&add), &ignored);
        listen(plugin::Command::install, to);
        plugin_output::hook_set(std::string("start of the ") + to.name + " scripts", reinterpret_cast<const void *>(to.start), "callback");
    }
    to.functions.push_back(function);
}

int error(Scripts where, void *stack, const char *text)
{
    bridge->RaiseError(stack, "%s", text);
    bridge->ThrowError(machine(where).running, stack);
    return kError;
}

void **class_functions(HMODULE module, const char *name)
{
    auto *image = reinterpret_cast<unsigned char *>(module);
    const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
    const auto search = [&](const void *bytes, std::size_t size, auto accept) -> unsigned char * {
        const auto *section = IMAGE_FIRST_SECTION(headers);
        const std::string_view text(static_cast<const char *>(bytes), size);
        for (unsigned i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
        {
            if ((section->Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)) || !(section->Characteristics & IMAGE_SCN_MEM_READ))
                continue;
            // What the file holds; the rest of a section is empty at the start.
            const auto length = (std::min)(section->Misc.VirtualSize, section->SizeOfRawData);
            const std::string_view data(reinterpret_cast<const char *>(image + section->VirtualAddress), length);
            for (auto at = data.find(text); at != data.npos; at = data.find(text, at + 1))
                if (auto *found = image + section->VirtualAddress + at; accept(found))
                    return found;
        }
        return nullptr;
    };
    // type (its name stands at +16) <- locator (signature 1, offset 0, type at +12, itself at +20) <- the address before the functions
    const auto *type = search(name, std::strlen(name) + 1, [](const unsigned char *) { return true; });
    unsigned char *locator = nullptr;
    if (type)
    {
        const auto number = static_cast<std::uint32_t>(type - 16 - image);
        locator = search(&number, sizeof(number), [&](const unsigned char *at) {
            return read<std::uint32_t>(at - 12) == 1 && read<std::uint32_t>(at - 8) == 0 && read<std::uint32_t>(at + 8) == at - 12 - image;
        });
    }
    if (locator)
        locator -= 12;
    auto *before = locator ? search(&locator, sizeof(locator), [](const unsigned char *) { return true; }) : nullptr;
    if (!before)
        throw std::runtime_error(std::string("the class ") + name + " is not in " + plugin_output::place(image));
    return reinterpret_cast<void **>(before + sizeof(void *));
}

bool draws()
{
    static const bool answer = [] {
        const auto *process = static_cast<const unsigned char *>(class_functions(module(), ".?AVSVC_SystemSayText@@")[3]);
        return std::memcmp(process, "\xB0\x01\xC3", 3) != 0; // return true
    }();
    return answer;
}
}
