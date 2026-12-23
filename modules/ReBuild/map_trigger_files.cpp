// Original bounded draft file I/O. Only caller-selected .rtrigger files and
// exclusively created adjacent staging files are touched.
#include "formats/map_trigger_designer.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif
namespace rsr::map
{
namespace
{
#ifdef _WIN32
void windows_component(std::wstring component)
{
    auto invalid = []() {
        throw std::runtime_error(
            "Unsupported Windows trigger draft path component (device, alternate stream, or invalid name)");
    };
    if (component.empty() || component == L"." || component == L".." || component.back() == L'.' ||
        component.back() == L' ')
        invalid();
    for (wchar_t c : component)
        if (c < 32 || c == 127 || c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'|' || c == L'?' ||
            c == L'*' || c == L'/' || c == L'\\')
            invalid();
    auto base = component.substr(0, component.find(L'.'));
    while (!base.empty() && (base.back() == L' ' || base.back() == L'.'))
        base.pop_back();
    for (auto &c : base)
        if (c >= L'a' && c <= L'z')
            c = wchar_t(c - L'a' + L'A');
    if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" || base == L"CLOCK$" ||
        base == L"CONIN$" || base == L"CONOUT$")
        invalid();
    if (base.size() == 4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
        ((base[3] >= L'1' && base[3] <= L'9') || base[3] == L'\u00b9' || base[3] == L'\u00b2' || base[3] == L'\u00b3'))
        invalid();
}
void windows_path(const std::filesystem::path &path)
{
    auto full = path.wstring();
    std::replace(full.begin(), full.end(), L'/', L'\\');
    if (full.starts_with(L"\\\\?\\") || full.starts_with(L"\\\\.\\") || full.starts_with(L"\\??\\"))
        throw std::runtime_error("Windows device namespace is not a trigger draft path");
    auto root = path.root_name().wstring();
    if (!root.empty())
    {
        if (root.size() == 2 && ((root[0] >= L'a' && root[0] <= L'z') || (root[0] >= L'A' && root[0] <= L'Z')) &&
            root[1] == L':')
        {
            if (!path.has_root_directory())
                throw std::runtime_error("Windows drive-relative trigger draft paths are unsupported");
        }
        else if (root.starts_with(L"\\\\") && root.size() > 2)
            windows_component(root.substr(2));
        else
            throw std::runtime_error("Unsupported Windows trigger draft path root");
    }
    for (const auto &part : path.relative_path())
        windows_component(part.wstring());
}
#endif
void check_path(const std::filesystem::path &path)
{
#ifdef _WIN32
    windows_path(path);
#endif
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : char(c); });
    if (path.empty() || path.filename().empty() || ext != ".rtrigger")
        throw std::runtime_error("Choose a .rtrigger draft file; map and game files are not draft destinations");
}
}
bool read_trigger_draft_file(const std::filesystem::path &path, TriggerDraft &output, std::string &error)
{
    try
    {
        check_path(path);
        if (!std::filesystem::is_regular_file(path))
            throw std::runtime_error("Trigger draft is not a regular file");
        // Read at most one byte beyond the limit even if the file grows after stat.
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Cannot open trigger draft");
        std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (input.bad())
            throw std::runtime_error("Cannot read trigger draft");
        if (bytes.empty())
            throw std::runtime_error("Trigger draft is empty");
        return parse_trigger_draft(std::string_view(bytes), output, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool write_trigger_draft_file(const std::filesystem::path &path, const TriggerDraft &input, std::string &error)
{
    std::filesystem::path temporary;
    bool owned = false;
    struct Cleanup
    {
        std::filesystem::path &path;
        bool &owned;
        ~Cleanup()
        {
            if (owned)
            {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        }
    } cleanup{temporary, owned};
    try
    {
        check_path(path);
        std::string text;
        if (!serialize_trigger_draft(input, text, error))
            return false;
        auto parent = path.parent_path();
        if (parent.empty())
            parent = ".";
        if (!std::filesystem::is_directory(parent))
            throw std::runtime_error("Trigger draft destination folder does not exist");
        static std::atomic_uint64_t serial{};
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
        HANDLE file = INVALID_HANDLE_VALUE;
        for (unsigned attempt = 0; attempt < 32 && file == INVALID_HANDLE_VALUE; ++attempt)
        {
            temporary = parent / (path.filename().wstring() + L".draft-" + std::to_wstring(GetCurrentProcessId()) +
                                  L"-" + std::to_wstring(tick) + L"-" + std::to_wstring(++serial) + L".tmp");
            file =
                CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
                throw std::system_error(int(GetLastError()), std::system_category(),
                                        "Create trigger draft staging file");
        }
        if (file == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Cannot reserve trigger draft staging file");
        owned = true;
        struct Handle
        {
            HANDLE file;
            ~Handle()
            {
                if (file != INVALID_HANDLE_VALUE)
                    CloseHandle(file);
            }
        } handle{file};
        DWORD written = 0;
        if (!WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) || written != text.size())
            throw std::system_error(int(GetLastError()), std::system_category(), "Write trigger draft");
        if (!FlushFileBuffers(file))
            throw std::system_error(int(GetLastError()), std::system_category(), "Flush trigger draft");
        if (!CloseHandle(file))
            throw std::system_error(int(GetLastError()), std::system_category(), "Close trigger draft");
        handle.file = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(int(GetLastError()), std::system_category(), "Replace trigger draft");
#else
        int file = -1;
        for (unsigned attempt = 0; attempt < 32 && file < 0; ++attempt)
        {
            temporary = parent / (path.filename().string() + ".draft-" + std::to_string(getpid()) + "-" +
                                  std::to_string(tick) + "-" + std::to_string(++serial) + ".tmp");
            file = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (file < 0 && errno != EEXIST)
                throw std::system_error(errno, std::generic_category(), "Create trigger draft staging file");
        }
        if (file < 0)
            throw std::runtime_error("Cannot reserve trigger draft staging file");
        owned = true;
        struct Handle
        {
            int file;
            ~Handle()
            {
                if (file >= 0)
                    ::close(file);
            }
        } handle{file};
        std::size_t offset = 0;
        while (offset < text.size())
        {
            auto written = ::write(file, text.data() + offset, text.size() - offset);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                throw std::system_error(errno, std::generic_category(), "Write trigger draft");
            offset += std::size_t(written);
        }
        if (::fsync(file))
            throw std::system_error(errno, std::generic_category(), "Flush trigger draft");
        if (::close(file))
        {
            handle.file = -1;
            throw std::system_error(errno, std::generic_category(), "Close trigger draft");
        }
        handle.file = -1;
        if (::rename(temporary.c_str(), path.c_str()))
            throw std::system_error(errno, std::generic_category(), "Replace trigger draft");
#endif
        owned = false;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
