// Finds the running Blender receiver. New Blenders connect from the user startup
// script; an already-open Blender is asked through its own embedded Python
// (Py_AddPendingCall runs the connect on Blender's main thread). Sending never
// needs window focus, keystrokes or the cursor.
#include "formats/blender_bridge.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <vector>
#include <cstring>
#include <thread>
#include <chrono>
namespace rsr
{
namespace
{
std::vector<DWORD> blender_processes(const fs::path &executable)
{
    const auto target = fs::absolute(executable).wstring();
    struct Search
    {
        const std::wstring *target;
        std::vector<DWORD> pids;
    } search{&target};
    EnumWindows(
        [](HWND window, LPARAM raw) -> BOOL {
            auto &s = *reinterpret_cast<Search *>(raw);
            if (!IsWindowVisible(window))
                return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            for (const auto known : s.pids)
                if (known == pid)
                    return TRUE;
            auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!process)
                return TRUE;
            DWORD length = 32768;
            std::wstring name(length, L'\0');
            const bool okay = QueryFullProcessImageNameW(process, 0, name.data(), &length) != FALSE;
            CloseHandle(process);
            if (okay && _wcsicmp(name.substr(0, length).c_str(), s.target->c_str()) == 0)
            {
                s.pids.push_back(pid);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.pids;
}
std::vector<fs::path> receivers(const fs::path &executable, const fs::path &directory)
{
    auto inboxes = blender_connection_inboxes(directory, executable);
    std::erase_if(inboxes, [](const fs::path &inbox) { return !fs::is_regular_file(inbox / ".auto-update-v1"); });
    return inboxes;
}
fs::path connected_inbox(DWORD pid, const fs::path &directory, const std::vector<fs::path> &inboxes)
{
    const auto marker = directory / (std::to_string(pid) + ".ready");
    if (!fs::is_regular_file(marker))
        return {};
    const auto raw = read_file(marker);
    const std::string token(raw.begin(), raw.end());
    for (const auto &inbox : inboxes)
        if (path_text(inbox.filename()) == token)
            return inbox;
    return {};
}
struct Handle
{
    HANDLE value = nullptr;
    ~Handle()
    {
        if (value)
            CloseHandle(value);
    }
};
struct Remote
{
    HANDLE process;
    void *address = nullptr;
    ~Remote()
    {
        if (address)
            VirtualFreeEx(process, address, 0, MEM_RELEASE);
    }
};
// Blender's interpreter module (python<major><minor>.dll) and the remote address of an export,
// from its own image.
struct Python
{
    std::uintptr_t add_pending = 0, run_string = 0;
};
Python remote_python(HANDLE process)
{
    std::vector<HMODULE> modules(1024);
    DWORD bytes = 0;
    for (;;)
    {
        if (!EnumProcessModulesEx(process, modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes,
                                  LIST_MODULES_ALL))
            throw Error("Cannot list Blender modules");
        if (bytes <= modules.size() * sizeof(HMODULE))
            break;
        modules.resize(bytes / sizeof(HMODULE));
    }
    modules.resize(bytes / sizeof(HMODULE));
    for (const auto module : modules)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameExW(process, module, path.data(), static_cast<DWORD>(path.size())));
        if (path.empty())
            continue;
        const auto name = fs::path(path).stem().wstring();
        if (name.size() < 8 || _wcsnicmp(name.c_str(), L"python", 6) != 0 ||
            name.find_first_not_of(L"0123456789", 6) != std::wstring::npos)
            continue;
        const auto local = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!local)
            continue;
        const auto offset = [&](const char *symbol) -> std::uintptr_t {
            const auto at = reinterpret_cast<std::uintptr_t>(GetProcAddress(local, symbol));
            return at ? reinterpret_cast<std::uintptr_t>(module) + (at - reinterpret_cast<std::uintptr_t>(local)) : 0;
        };
        Python found{offset("Py_AddPendingCall"), offset("PyRun_SimpleString")};
        FreeLibrary(local);
        if (found.add_pending && found.run_string)
            return found;
    }
    throw Error("Blender's Python interpreter was not found in the running process");
}
}
bool request_blender_connection(std::uint32_t pid, const fs::path &directory)
{
    const auto script = path_text(fs::absolute(directory) / "connect_rsx.py", false);
    // Runs in Blender's __main__ on its main thread; everything stays inside one function so the
    // namespace is untouched.
    const auto quoted = json_string(script);
    const std::string code = "def _resource_retriever_connect():\n"
                             "    import pathlib, runpy, traceback\n"
                             "    try:\n"
                             "        bridge = runpy.run_path(" +
                             quoted +
                             ", run_name='rsx_bridge_library')\n"
                             "        bridge['connect'](pathlib.Path(" +
                             quoted +
                             ").parent)\n"
                             "    except BaseException:\n"
                             "        traceback.print_exc()\n"
                             "_resource_retriever_connect()\n"
                             "del _resource_retriever_connect\n";
    Handle process{OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                   PROCESS_VM_READ | PROCESS_VM_WRITE | SYNCHRONIZE,
                               FALSE, pid)};
    if (!process.value)
        throw Error("Windows denied access to the open Blender process");
    BOOL wow = FALSE;
    if (IsWow64Process(process.value, &wow) && wow)
        throw Error("The open Blender is a 32-bit build; it cannot receive transfers");
    const auto python = remote_python(process.value);
    // The command text must outlive this call: Blender's main thread reads it when the pending call runs.
    auto text = VirtualAllocEx(process.value, nullptr, code.size() + 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!text)
        throw Error("Cannot allocate the Blender connection request");
    if (!WriteProcessMemory(process.value, text, code.c_str(), code.size() + 1, nullptr))
    {
        VirtualFreeEx(process.value, text, 0, MEM_RELEASE);
        throw Error("Cannot write the Blender connection request");
    }
    // x64: Py_AddPendingCall(PyRun_SimpleString, text) from a short-lived thread; the
    // interpreter runs it on its main thread.
    std::vector<unsigned char> stub{0x48, 0x83, 0xEC, 0x28, 0x48, 0xB9};
    auto imm = [&](std::uintptr_t value) {
        unsigned char bytes[8];
        std::memcpy(bytes, &value, 8);
        stub.insert(stub.end(), bytes, bytes + 8);
    };
    imm(python.run_string);
    stub.insert(stub.end(), {0x48, 0xBA});
    imm(reinterpret_cast<std::uintptr_t>(text));
    stub.insert(stub.end(), {0x48, 0xB8});
    imm(python.add_pending);
    stub.insert(stub.end(), {0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
    Remote stubmem{process.value,
                   VirtualAllocEx(process.value, nullptr, stub.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)};
    DWORD old = 0;
    if (!stubmem.address || !WriteProcessMemory(process.value, stubmem.address, stub.data(), stub.size(), nullptr) ||
        !VirtualProtectEx(process.value, stubmem.address, stub.size(), PAGE_EXECUTE_READ, &old))
    {
        VirtualFreeEx(process.value, text, 0, MEM_RELEASE);
        throw Error("Cannot prepare the Blender connection request");
    }
    FlushInstructionCache(process.value, stubmem.address, stub.size());
    Handle thread{CreateRemoteThread(process.value, nullptr, 0,
                                     reinterpret_cast<LPTHREAD_START_ROUTINE>(stubmem.address), nullptr, 0, nullptr)};
    if (!thread.value)
    {
        VirtualFreeEx(process.value, text, 0, MEM_RELEASE);
        throw Error("Windows blocked the Blender connection request");
    }
    DWORD result = 1;
    if (WaitForSingleObject(thread.value, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeThread(thread.value, &result) ||
        result != 0)
    {
        VirtualFreeEx(process.value, text, 0, MEM_RELEASE);
        return false;
    }
    // Wake the main loop without focus: a repaint redraws Blender's Python-drawn UI, which runs pending calls.
    EnumWindows(
        [](HWND window, LPARAM target) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == static_cast<DWORD>(target))
                RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
            return TRUE;
        },
        static_cast<LPARAM>(pid));
    return true;
}
BlenderConnectionStatus blender_connection_status(const fs::path &executable, const fs::path &directory)
{
    BlenderConnectionStatus status;
    if (executable.empty() || !fs::is_regular_file(executable))
        return status;
    // Windows are enumerated front to back: with several projects open, the most recently used one receives.
    const auto pids = blender_processes(executable);
    status.open = !pids.empty();
    const auto inboxes = receivers(executable, directory);
    for (const auto pid : pids)
        if (auto inbox = connected_inbox(pid, directory, inboxes); !inbox.empty())
        {
            status.inbox = inbox;
            return status;
        }
    return status;
}
BlenderConnectionStatus ensure_blender_connection(const fs::path &executable, const fs::path &directory)
{
    install_blender_connection(directory);
    install_blender_startup(executable, directory);
    auto status = blender_connection_status(executable, directory);
    if (!status.open || !status.inbox.empty())
        return status;
    // Open but not connected (started before the startup script existed): connect the most
    // recently used project in place. Blender may have closed since the status check.
    const auto pids = blender_processes(executable);
    if (pids.empty())
        return blender_connection_status(executable, directory);
    const auto pid = pids.front();
    const auto marker = directory / (std::to_string(pid) + ".ready");
    const auto before = fs::exists(marker) ? fs::last_write_time(marker) : (fs::file_time_type::min)();
    if (!request_blender_connection(pid, directory))
        throw Error("Blender did not accept the connection request; retry the send");
    // Blender answers on its next main-loop pass; a modal dialog or a running render delays it.
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (fs::exists(marker) && fs::last_write_time(marker) != before)
        {
            status = blender_connection_status(executable, directory);
            if (!status.inbox.empty())
                return status;
        }
    }
    throw Error("Blender has not answered the connection request yet (busy, rendering or a dialog is open); "
                "send again once it is idle");
}
}
