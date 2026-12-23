#pragma once
#include <windows.h>
#include "foundation/local_folder.hpp"
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <string_view>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>
#pragma comment(lib, "bcrypt.lib")

namespace rsr::scene_cache
{
using Digest = std::array<unsigned char, 32>;
using Check = void (*)();
struct Miss
{
};
inline void require(bool ok)
{
    if (!ok)
        throw Miss{};
}

// The mapping is private (page-level copy on write). Structural edits detach
// the affected vector. Copies must also detach to isolate independent edits.
template <class T> class Array
{
    static_assert(std::is_trivially_copyable_v<T>);
    std::vector<T> local;
    std::shared_ptr<void> owner;
    std::span<T> view;
    void detach()
    {
        if (owner)
        {
            local.assign(view.begin(), view.end());
            owner.reset();
            view = {};
        }
    }

  public:
    using value_type = T;
    Array() = default;
    Array(std::initializer_list<T> v) : local(v) {}
    Array(const Array &a) : local(a.begin(), a.end()) {}
    Array(Array &&) noexcept = default;
    Array &operator=(Array a) noexcept
    {
        swap(a);
        return *this;
    }
    void swap(Array &a) noexcept
    {
        local.swap(a.local);
        owner.swap(a.owner);
        std::swap(view, a.view);
    }
    void map(std::shared_ptr<void> file, std::span<T> data) noexcept
    {
        std::vector<T>().swap(local);
        owner = std::move(file);
        view = data;
    }
    size_t size() const { return owner ? view.size() : local.size(); }
    size_t capacity() const { return owner ? view.size() : local.capacity(); }
    bool empty() const { return !size(); }
    bool mapped() const { return bool(owner); } // a view of a scene cache file (a resize copies it)
    T *data() { return owner ? view.data() : local.data(); }
    const T *data() const { return owner ? view.data() : local.data(); }
    T *begin() { return data(); }
    T *end() { return data() + size(); }
    const T *begin() const { return data(); }
    const T *end() const { return data() + size(); }
    T &operator[](size_t i) { return data()[i]; }
    const T &operator[](size_t i) const { return data()[i]; }
    void clear()
    {
        owner.reset();
        view = {};
        local.clear();
    }
    void assign(size_t n, const T &t)
    {
        local.assign(n, t);
        owner.reset();
        view = {};
    }
    void reserve(size_t n)
    {
        if (n > capacity())
        {
            detach();
            local.reserve(n);
        }
    }
    void resize(size_t n)
    {
        if (n != size())
        {
            detach();
            local.resize(n);
        }
    }
    void push_back(const T &t)
    {
        detach();
        local.push_back(t);
    }
    template <class It> void insert(T *at, It first, It last)
    {
        const auto i = empty() ? 0 : at - begin();
        detach();
        local.insert(local.begin() + i, first, last);
    }
};

struct Hash
{
    BCRYPT_HASH_HANDLE h{};
    Check check;
    explicit Hash(Check c) : check(c)
    {
        require(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h, nullptr, 0, nullptr, 0, 0) >= 0);
    }
    Hash(const Hash &) = delete;
    ~Hash() { BCryptDestroyHash(h); }
    void add(const void *ptr, size_t n)
    {
        auto p = (const unsigned char *)ptr;
        while (n)
        {
            check();
            auto len = ULONG(std::min<size_t>(n, 4 << 20));
            require(BCryptHashData(h, const_cast<PUCHAR>(p), len, 0) >= 0);
            p += len;
            n -= len;
        }
    }
    template <class T> void scalar(const T &x)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        add(&x, sizeof x);
    }
    template <class V> void range(const V &v)
    {
        using T = typename V::value_type;
        static_assert(std::is_trivially_copyable_v<T>);
        scalar(size_t(v.size()));
        add(v.data(), v.size() * sizeof(T));
    }
    Digest finish()
    {
        Digest d;
        require(BCryptFinishHash(h, d.data(), ULONG(d.size()), 0) >= 0);
        return d;
    }
};
inline std::filesystem::path location(std::string_view name, Check check)
{
    const auto root = local_data_folder();
    require(!root.empty());
    Hash hash(check);
    hash.range(name);
    std::wstring id;
    for (auto byte : hash.finish())
    {
        constexpr auto digits = L"0123456789abcdef";
        id += digits[byte >> 4];
        id += digits[byte & 15];
    }
    return std::filesystem::path(root) / L"ReSource" / L"SceneCache" / (id + L".rutscene");
}

enum Slot : unsigned
{
    Solid,
    Triangles,
    Nodes,
    Indices,
    Bounds,
    Jobs,
    Runs,
    Sources,
    Tangents,
    Count
};
struct Section
{
    uint32_t version, stride;
    uint64_t offset, count;
    Digest digest;
};
struct Header
{
    uint32_t magic = 0x53545552, version = 1, endian = 0x01020304, sections = Count;
    uint64_t bytes = 0;
    Digest inputs{};
    Section dir[Count]{};
};
static_assert(sizeof(Section) == 56 && sizeof(Header) == 56 + 56 * Count);
static_assert(sizeof(size_t) == 8 && std::endian::native == std::endian::little);
struct Handle
{
    HANDLE h;
    explicit Handle(HANDLE value) : h(value) { require(h && h != INVALID_HANDLE_VALUE); }
    Handle(const Handle &) = delete;
    ~Handle()
    {
        if (h)
            CloseHandle(h);
    }
};
inline uint64_t aligned(uint64_t x)
{
    return (x + 65535) & ~uint64_t(65535);
}
struct Reader
{
    Header header;
    std::shared_ptr<void> owner;
    Check check;
    Reader(const std::filesystem::path &path, const Digest &key, Check c) : check(c)
    {
        Handle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr));
        LARGE_INTEGER size{};
        require(GetFileSizeEx(f.h, &size) && size.QuadPart >= sizeof(Header));
        Handle m(CreateFileMappingW(f.h, nullptr, PAGE_WRITECOPY, 0, 0, nullptr));
        owner = {MapViewOfFile(m.h, FILE_MAP_COPY, 0, 0, 0), UnmapViewOfFile};
        require(bool(owner));
        std::memcpy(&header, owner.get(), sizeof header);
        Header expected;
        require(header.magic == expected.magic && header.version == expected.version &&
                header.endian == expected.endian && header.sections == Count &&
                header.bytes == uint64_t(size.QuadPart) && header.inputs == key);
        uint64_t pos = sizeof header;
        for (auto &s : header.dir)
        {
            require(s.offset == aligned(pos) && s.offset <= header.bytes && s.stride &&
                    s.count <= (header.bytes - s.offset) / s.stride);
            pos = s.offset + s.count * s.stride;
        }
        require(pos == header.bytes);
    }
    template <class T> std::span<T> get(Slot slot, unsigned version = 1)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        auto &s = header.dir[slot];
        require(s.stride == sizeof(T) && s.version == version);
        auto p = reinterpret_cast<T *>(static_cast<unsigned char *>(owner.get()) + s.offset);
        Hash h(check);
        h.scalar(header.inputs);
        h.scalar(slot);
        h.add(p, s.count * sizeof(T));
        require(h.finish() == s.digest);
        return {p, s.count};
    }
};
struct Writer
{
    std::filesystem::path path, temp;
    Header header;
    Check check;
    HANDLE file = INVALID_HANDLE_VALUE;
    Writer(const std::filesystem::path &dest, const Digest &key, Check c) : path(dest), check(c)
    {
        header.inputs = key;
        header.bytes = sizeof header;
        std::filesystem::create_directories(path.parent_path());
        temp = path;
        temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId()) + L"." +
                std::to_wstring(GetTickCount64()) + L".tmp";
        file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(file != INVALID_HANDLE_VALUE);
    }
    Writer(const Writer &) = delete;
    ~Writer()
    {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        if (!temp.empty())
            DeleteFileW(temp.c_str());
    }
    void seek(uint64_t n)
    {
        LARGE_INTEGER p{};
        p.QuadPart = n;
        require(SetFilePointerEx(file, p, nullptr, FILE_BEGIN));
    }
    void write(const void *p, DWORD n)
    {
        DWORD done{};
        require(WriteFile(file, p, n, &done, nullptr) && done == n);
    }
    template <class V> void put(Slot slot, const V &v, unsigned version = 1)
    {
        using T = typename V::value_type;
        static_assert(std::is_trivially_copyable_v<T>);
        auto &s = header.dir[slot];
        s = {version, sizeof(T), aligned(header.bytes), v.size(), {}};
        seek(s.offset);
        Hash h(check);
        h.scalar(header.inputs);
        h.scalar(slot);
        auto p = reinterpret_cast<const unsigned char *>(v.data());
        size_t bytes = v.size() * sizeof(T);
        header.bytes = s.offset + bytes;
        while (bytes)
        {
            auto n = DWORD(std::min<size_t>(bytes, 4 << 20));
            h.add(p, n);
            write(p, n);
            p += n;
            bytes -= n;
        }
        s.digest = h.finish();
    }
    void publish()
    {
        seek(header.bytes);
        require(SetEndOfFile(file));
        seek(0);
        write(&header, sizeof header);
        check();
        require(CloseHandle(file));
        file = INVALID_HANDLE_VALUE;
        require(MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING));
        temp.clear();
    }
};
}
