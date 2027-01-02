#include "formats/asset_locator.hpp"
#include "foundation/part_version.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/job_log.hpp"
#include "foundation/runtime_settings.hpp"
#include "formats/parallel_open.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/rpak_legacy.hpp"
#include "foundation/map_parallel_sort.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/resource_pool.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <set>
#include <map>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
namespace rsr
{
namespace
{
std::string normalize(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    return lower(std::move(name));
}
std::string path_key(const fs::path &path)
{
    return normalize(path_text(fs::absolute(path).lexically_normal()));
}
// `programs`: whether a folder has a program in it, looked up once per folder.
bool base_package(const fs::path &package, std::map<fs::path, bool> &programs)
{
    const auto has_program = [&](const fs::path &folder) {
        const auto [at, first] = programs.try_emplace(folder, false);
        std::error_code ec;
        if (first)
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end && !at->second; it.increment(ec))
                at->second = lower(path_text(it->path().extension())) == ".exe";
        return at->second;
    };
    for (auto folder = package.parent_path(); folder.has_relative_path(); folder = folder.parent_path())
        if (const auto name = lower(path_text(folder.filename())); name == "paks" || name == "vpk")
        {
            const auto content = folder.parent_path();
            return has_program(content) || has_program(content.parent_path());
        }
    return false;
}
LocatorIdentity identity(const fs::path &path, std::string format = {})
{
    auto absolute = fs::absolute(path).lexically_normal();
    if (!fs::is_regular_file(absolute))
        throw Error("Locator package is not a regular file: " + path_text(absolute));
    return {absolute, std::move(format), fs::file_size(absolute),
            std::int64_t(fs::last_write_time(absolute).time_since_epoch().count())};
}
bool unchanged(const LocatorIdentity &saved)
{
    try
    {
        auto now = identity(saved.package);
        return now.size == saved.size && now.modified == saved.modified;
    }
    catch (...)
    {
        return false;
    }
}
constexpr std::uint32_t kCacheRevision = 2; // of what a record holds; the layout is the same in all
struct Fact
{
    std::uint64_t guid = 0;
    std::string name, type;
    std::uint32_t version = 0;
};
struct Record
{
    LocatorIdentity source;
    std::vector<Fact> assets;
    std::uint64_t bytes = 0;
};
std::uint64_t footprint(const Record &record)
{
    std::uint64_t total = 4 + path_text(record.source.package).size() + 4 + record.source.format.size() + 8 + 8 + 4;
    for (const auto &asset : record.assets)
        total += 8 + 4 + asset.name.size() + 4 + asset.type.size() + 4;
    return total;
}
void number(Bytes &bytes, std::uint64_t value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        bytes.push_back(std::uint8_t(value >> (i * 8)));
}
void string(Bytes &bytes, std::string_view text)
{
    if (text.size() > (std::numeric_limits<std::uint32_t>::max)())
        throw Error("Locator string exceeds its 32-bit length field");
    number(bytes, text.size(), 4);
    bytes.insert(bytes.end(), text.begin(), text.end());
}
struct Cursor
{
    View view;
    std::uint64_t at = 0;
    std::uint64_t n(unsigned width)
    {
        view.require(at, width);
        auto value = width == 4 ? view.u32(at) : view.u64(at);
        at += width;
        return value;
    }
    std::string s()
    {
        auto size = n(4);
        view.require(at, size);
        std::string value(reinterpret_cast<const char *>(view.bytes.data() + at), size);
        at += size;
        if (value.find('\0') != std::string::npos)
            throw Error("Locator cache string contains NUL");
        return value;
    }
};
// Estimate reader peak from actual container metadata before acquiring a permit.
struct Reservation
{
    std::string format;
    std::uint64_t bytes = 0;  // for the package opened with all its contents
    std::uint64_t listed = 0; // for its table only
    std::uint64_t beside = 0; // the same while its family holds the unpacked file
    bool patch = false;
};
// listing: only the second is wanted, the first stays 0 where it takes a look at other files.
Reservation reservation(const LocatorIdentity &file, bool listing)
{
    auto bytes = read_range(file.package, 0, std::min<std::uint64_t>(128, file.size));
    View header{bytes};
    if (bytes.size() < 12)
        throw Error("Truncated package header");
    if (header.u32(0) == 0x55aa1234)
    {
        if (file.size > UINT64_MAX / 3)
            throw Error("VPK reservation overflow");
        return {"vpk", file.size * 3 + 16 * 1024 * 1024, file.size * 4, file.size * 4};
    }
    if (header.u32(0) != 0x6b615052)
        throw Error("Not an RPAK or directory VPK");
    const auto version = header.u16(4);
    std::uint64_t expanded = file.size, count = 0, own = 0, copy = 0; // copy: of own what the family does not hold
    bool patch = false;
    if (version == 8)
    {
        header.require(0, 128);
        expanded = std::max(expanded, header.u64(48));
        patch = header.u16(80) != 0;
        own = patch || (header.u16(6) & 0x8300) ? expanded : 0; // any other is mapped
        copy = patch ? 0 : own;
        if (patch && !listing)
        {
            // A numbered patch "<family>(NN).rpak" is read with the files of its chain (rpak_chain.cpp), which are
            // the other "<family>.rpak" / "<family>(KK).rpak" files beside it. Their headers declare each stored and
            // expanded size, so the reservation covers every file the chain can name.
            unsigned long number = 0;
            (void)package_family_name(file.package, &number);
            auto family = file.package.stem().native();
            if (number)
                family.resize(family.rfind(L'('));
            std::error_code ec;
            for (fs::directory_iterator it(file.package.parent_path(), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto &other = it->path();
                const auto name = other.stem().native();
                if (_wcsicmp(other.extension().c_str(), L".rpak") || other == file.package ||
                    _wcsnicmp(name.c_str(), family.c_str(), family.size()) ||
                    (name.size() != family.size() && (name[family.size()] != L'(' || name.back() != L')')))
                    continue;
                std::error_code sizeError;
                const auto size = fs::file_size(other, sizeError);
                if (sizeError || size < 128)
                    continue;
                const auto bytes = read_range(other, 0, 128);
                const View part{bytes};
                const auto declared = std::max<std::uint64_t>(size, part.u32(0) == 0x6b615052 ? part.u64(48) : 0);
                if (declared > UINT64_MAX / 8 - expanded)
                    throw Error("RPAK reservation overflow");
                expanded += declared;
            }
        }
        count = header.u32(88);
    }
    else if (version == 6 || version == 7)
    {
        header.require(0, 88);
        patch = version == 7 && header.u16(62);
        if (version == 7)
            expanded = std::max(expanded, header.u64(40));
        copy = patch ? 0 : expanded; // the normalized image of a whole one
        own = expanded + copy;
        count = header.u32(version == 7 ? 68 : 64);
    }
    else
        throw Error("RPak version " + std::to_string(version) + " is not supported, RUT reads 6, 7 and 8");
    if (expanded > UINT64_MAX / 4 || count > (UINT64_MAX - expanded * 4) / 512)
        throw Error("RPAK reservation overflow");
    const auto table = count * 512, rest = std::uint64_t(16 * 1024 * 1024);
    // The names of a table come out of the package, so a small one cannot need much.
    const auto names = table + std::min(rest, expanded);
    return {"rpak", expanded * 4 + table + rest, own + names, copy + names, patch};
}
// A record as the cache file holds it.
void put(Bytes &bytes, const Record &record)
{
    string(bytes, path_text(record.source.package));
    string(bytes, record.source.format);
    number(bytes, record.source.size, 8);
    number(bytes, std::uint64_t(record.source.modified), 8);
    number(bytes, record.assets.size(), 4);
    for (const auto &asset : record.assets)
    {
        number(bytes, asset.guid, 8);
        string(bytes, asset.name);
        string(bytes, asset.type);
        number(bytes, asset.version, 4);
    }
}
// Goes over a record to the one behind it.
void skip_record(Cursor &cursor, std::size_t limit)
{
    const auto skip = [&](std::uint64_t size) {
        cursor.view.require(cursor.at, size);
        cursor.at += size;
    };
    skip(cursor.n(4));
    skip(cursor.n(4));
    skip(16);
    const auto n = cursor.n(4);
    if (n > limit)
        throw Error("Locator asset count exceeds bound");
    for (std::uint64_t a = 0; a < n; ++a)
    {
        skip(8);
        skip(cursor.n(4));
        skip(cursor.n(4));
        skip(4);
    }
}
Record record_at(Cursor &cursor, std::size_t limit)
{
    Record record;
    record.source.package = path_utf8(cursor.s());
    record.source.format = cursor.s();
    if (!record.source.package.is_absolute() || (record.source.format != "rpak" && record.source.format != "vpk"))
        throw Error("Invalid locator source identity");
    record.source.size = cursor.n(8);
    record.source.modified = std::int64_t(cursor.n(8));
    auto n = cursor.n(4);
    if (n > limit)
        throw Error("Locator asset count exceeds bound");
    record.assets.reserve(std::size_t(n));
    for (std::uint64_t a = 0; a < n; ++a)
    {
        Fact fact;
        fact.guid = cursor.n(8);
        fact.name = cursor.s();
        fact.type = cursor.s();
        fact.version = std::uint32_t(cursor.n(4));
        record.assets.push_back(std::move(fact));
    }
    return record;
}
bool listed_format(const Package &package)
{
    return package.format == package_format::rpak || package.format == package_format::vpk ||
           package.format == package_format::valve_vpk || package.format == package_format::respawn_vpk;
}
Record record_of(const Package &package)
{
    Record record;
    record.source = identity(package.path, package.format == "rpak" ? "rpak" : "vpk");
    record.assets.reserve(package.assets.size());
    for (const auto &asset : package.assets)
        record.assets.push_back({asset.guid, asset.name, asset.type, asset.version});
    if (!unchanged(record.source))
        throw Error("Package changed while indexing");
    return record;
}
// What reading 1 package gave, kept in a folder that all RUT programs share: each package is read once, whoever asks
// for it. What it was read with (the package, its family, the code that reads) is in its key; the files its table names
// are looked at again, because they are known only after reading. The folder is in neither: a copy of a game that is made
// of hard links has the same files.
class KeptReading
{
    fs::path file_, package_;
    LocatorIdentity source_;
    std::string key_;
    HANDLE turn_{};
    bool held_{};

    static std::string stamp(const fs::path &path)
    {
        const auto file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return "none";
        BY_HANDLE_FILE_INFORMATION facts{};
        const bool known = GetFileInformationByHandle(file, &facts);
        CloseHandle(file);
        if (!known)
            return "none";
        const auto both = [](DWORD high, DWORD low) { return std::to_string(std::uint64_t(high) << 32 | low); };
        return both(facts.nFileSizeHigh, facts.nFileSizeLow) + " " +
               both(facts.ftLastWriteTime.dwHighDateTime, facts.ftLastWriteTime.dwLowDateTime) + " " +
               both(facts.nFileIndexHigh, facts.nFileIndexLow) + " " + std::to_string(facts.dwVolumeSerialNumber);
    }
    static std::string named(const fs::path &path)
    {
        return lower(path_text(path.filename())) + " " + stamp(path);
    }
    // What the STARPAK is that the package names.
    std::string found(const std::string &name) const
    {
        return named(stream_file(package_, name));
    }
    // The version of the code that reads tables: another build may read a package in another way, but most do not.
    static const std::string &reader()
    {
        static const std::string text = [] {
            const auto all = part_versions();
            const std::string_view before = "\"table\"";
            const auto at = all.find(before);
            const auto from = at == all.npos ? at : all.find('"', at + before.size());
            const auto to = from == all.npos ? from : all.find('"', from + 1);
            if (to == all.npos)
                throw Error("The program does not know the version of its package reader");
            return all.substr(from + 1, to - from - 1);
        }();
        return text;
    }

  public:
    struct Result
    {
        std::optional<Record> record;
        std::string outdated; // instead of a record
    };
    // Packages of the folders that were looked at, by family. 1 for a scan, so that each folder is listed once.
    class Families
    {
        std::mutex mutex_;
        std::map<fs::path, std::map<std::wstring, std::vector<fs::path>>> folders_;

      public:
        std::vector<fs::path> of(const fs::path &folder, const std::wstring &family)
        {
            std::lock_guard lock(mutex_);
            const auto [at, first] = folders_.try_emplace(folder);
            std::error_code error;
            if (first)
                for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
                    if (!_wcsicmp(it->path().extension().c_str(), L".rpak"))
                        at->second[package_family_name(it->path())].push_back(it->path());
            const auto found = at->second.find(family);
            return found == at->second.end() ? std::vector<fs::path>{} : found->second;
        }
    };
    KeptReading(const LocatorIdentity &source, Families &families, const fs::path &folder)
        : package_(source.package), source_(source)
    {
        key_ = "2\n" + reader() + "\n" + named(source.package);
        if (source.format == "rpak")
        {
            const auto family = package_family_name(source.package);
            std::set<fs::path> folders{source.package.parent_path(),
                                       beside_package(source.package, source.package.filename()).parent_path()};
            // A patch in a mod stands on the files of the game: where its first file is found.
            folders.insert(beside_package(source.package, family + L".rpak").parent_path());
            for (const auto &folder : folders)
                for (const auto &one : families.of(folder, family))
                    if (one != source.package)
                        key_ += "\n" + named(one);
        }
        const auto name = sha256_hex({reinterpret_cast<const std::uint8_t *>(key_.data()), key_.size()}).substr(0, 32);
        file_ = folder / (name + ".table");
        turn_ = CreateMutexW(nullptr, FALSE, (L"Local\\rut-table-" + path_utf8(name).wstring()).c_str());
    }
    ~KeptReading()
    {
        if (held_)
            ReleaseMutex(turn_);
        if (turn_)
            CloseHandle(turn_);
    }
    KeptReading(const KeptReading &) = delete;
    KeptReading &operator=(const KeptReading &) = delete;
    // Whether this thread is the one that reads the package now. Without the system's help everyone reads it.
    bool take(DWORD milliseconds)
    {
        if (!turn_ || held_)
            return true;
        const auto got = WaitForSingleObject(turn_, milliseconds);
        held_ = got == WAIT_OBJECT_0 || got == WAIT_ABANDONED;
        return held_ || got == WAIT_FAILED;
    }
    std::optional<Result> read() const
    {
        std::error_code error;
        if (!fs::is_regular_file(file_, error))
            return {};
        try
        {
            const auto data = read_file(file_);
            const View all{data};
            if (data.size() < 64 ||
                sha256_hex(all.slice(64, data.size() - 64).bytes) != std::string_view(reinterpret_cast<const char *>(data.data()), 64))
                throw Error("its digest does not match");
            Cursor cursor{View{all.slice(64, data.size() - 64).bytes}};
            const auto size = cursor.n(4); // the key has line ends, a name of an asset never
            const auto bytes = cursor.view.slice(cursor.at, size).bytes;
            cursor.at += size;
            if (std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()) != key_)
                return {};
            for (auto n = cursor.n(4); n; --n)
            {
                const auto name = cursor.s();
                if (cursor.s() != found(name))
                    return {};
            }
            Result out;
            if (cursor.n(4))
            {
                out.record = record_at(cursor, (std::numeric_limits<std::uint32_t>::max)());
                out.record->source = source_; // it may have been read in another folder
            }
            else
                out.outdated = cursor.s();
            if (cursor.at != cursor.view.size())
                throw Error("it is longer than it says");
            fs::last_write_time(file_, fs::file_time_type::clock::now(), error); // the cleanup removes the oldest first
            return out;
        }
        catch (const std::exception &e)
        {
            job_log::warn("The kept table " + path_text(file_.filename()) + " cannot be used (" + e.what() +
                          "), the package is read again");
            return {};
        }
    }
    void write(const Result &result, std::span<const std::string> named) const noexcept
    try
    {
        Bytes payload;
        string(payload, key_);
        number(payload, named.size(), 4);
        for (const auto &name : named)
        {
            string(payload, name);
            string(payload, found(name));
        }
        number(payload, result.record ? 1 : 0, 4);
        if (result.record)
            put(payload, *result.record);
        else
            string(payload, result.outdated);
        const auto digest = sha256_hex(payload);
        auto temporary = file_;
        temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetCurrentThreadId());
        bool written = false;
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output.write(digest.data(), std::streamsize(digest.size()));
            output.write(reinterpret_cast<const char *>(payload.data()), std::streamsize(payload.size()));
            written = bool(output.flush());
        }
        if (!written || !MoveFileExW(temporary.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            const auto code = GetLastError();
            std::error_code error;
            fs::remove(temporary, error);
            throw Error("Windows error " + std::to_string(code));
        }
    }
    catch (const std::exception &e)
    {
        job_log::warn("The table of a package could not be kept, so it is read again next time: " + std::string(e.what()));
    }
};
}
// What a kept table was made with.
RUT_VERSIONED_PART(table, (const void *)open_rpak_mapped, (const void *)open_vpk, (const void *)record_of,
                   (const void *)static_cast<void (*)(Bytes &, const Record &)>(put), (const void *)record_at);
struct AssetLocator::Impl
{
    fs::path cache;
    std::uint64_t maximum;
    std::size_t asset_limit;
    mutable std::mutex mutex;
    std::map<std::string, Record> records;
    std::uint64_t bytes = 96;
    std::size_t assets = 0;
    struct Reference
    {
        const std::string *package; /* key of records (node-stable until the next insert marks dirty) */
        std::size_t asset;
    };
    std::once_flag lazy_once;
    bool lazy = false;
    std::string lazy_error; // written once, inside lazy_once
    mutable bool dirty = true;
    // What the cache file holds, so that an index nothing was added to is not written again. `changes` counts the
    // changes to `records`. The file is durable while it was written from (or read into) the records as they are now,
    // with no record left out, and still has the size and time it had then.
    std::uint64_t changes = 0;
    bool durable_known = false;
    std::uint64_t durable_changes = 0, durable_size = 0;
    fs::file_time_type durable_time{};
    bool durable() const
    {
        std::lock_guard lock(mutex);
        if (!durable_known || durable_changes != changes)
            return false;
        std::error_code error;
        const auto size = fs::file_size(cache, error);
        if (error || size != durable_size)
            return false;
        const auto time = fs::last_write_time(cache, error);
        return !error && time == durable_time;
    }
    // Lookup indexes over every installed asset, as two flat arrays sorted by key (GUID, or the hash of the normalized
    // name): one allocation each instead of a hash node plus a key string per asset (millions of small blocks).
    // Name hits are confirmed against the record's own name, so hash collisions never alias.
    using Entry = std::pair<std::uint64_t, Reference>;
    mutable std::vector<Entry> guids, names;
    std::optional<std::set<std::string>> answering; // folders, each with a slash at its end
    void answer(std::span<const fs::path> folders)
    {
        for (const auto &folder : folders)
        {
            auto key = path_key(folder);
            if (!key.ends_with('/'))
                key += '/';
            dirty |= answering->insert(std::move(key)).second;
        }
    }
    static char fold(char c)
    {
        return c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    }
    static std::uint64_t name_hash(std::string_view name)
    {
        std::uint64_t h = 0xcbf29ce484222325ull; // FNV-1a over the normalized characters
        for (char c : name)
            h = (h ^ std::uint8_t(fold(c))) * 0x100000001b3ull;
        return h;
    }
    static bool same_name(std::string_view name, std::string_view normalized)
    {
        if (name.size() != normalized.size())
            return false;
        for (std::size_t i = 0; i < name.size(); ++i)
            if (fold(name[i]) != normalized[i])
                return false;
        return true;
    }
    static std::pair<std::vector<Entry>::const_iterator, std::vector<Entry>::const_iterator>
    range(const std::vector<Entry> &index, std::uint64_t key)
    {
        return std::equal_range(index.begin(), index.end(), Entry{key, {}},
                                [](const Entry &a, const Entry &b) { return a.first < b.first; });
    }
    const Fact &fact(const Reference &ref) const
    {
        return records.at(*ref.package).assets.at(ref.asset);
    }
    Impl(fs::path path, std::uint64_t limit, std::size_t count)
        : cache(std::move(path)), maximum(limit), asset_limit(count)
    {
        if (!limit || !count)
            throw Error("Locator cache limits must be nonzero");
    }
    void insert(Record record)
    {
        record.bytes = footprint(record);
        auto key = path_key(record.source.package);
        auto old = records.find(key);
        if (old != records.end() && old->second.source.size == record.source.size &&
            old->second.source.modified == record.source.modified &&
            std::ranges::equal(old->second.assets, record.assets, [](const Fact &a, const Fact &b) {
                return a.guid == b.guid && a.version == b.version && a.name == b.name && a.type == b.type;
            }))
            return; // known already: the lookup indexes stay valid
        const auto previous = old == records.end() ? 0 : old->second.bytes;
        const auto previous_assets = old == records.end() ? 0 : old->second.assets.size();
        if (record.bytes > maximum || bytes - previous > maximum - record.bytes || record.assets.size() > asset_limit ||
            assets - previous_assets > asset_limit - record.assets.size())
            throw Error("Locator cache capacity reached; clear cache or increase explicit cache limits");
        bytes = bytes - previous + record.bytes;
        assets = assets - previous_assets + record.assets.size();
        records.insert_or_assign(std::move(key), std::move(record));
        dirty = true;
        ++changes;
    }
    void rebuild() const
    {
        if (!dirty)
            return;
        std::map<fs::path, bool> programs;
        std::vector<const std::pair<const std::string, Record> *> order; // packages of the game first, then by path
        order.reserve(records.size());
        for (const auto &entry : records)
            order.push_back(&entry);
        std::stable_partition(order.begin(), order.end(),
                              [&](const auto *entry) { return base_package(entry->second.source.package, programs); });
        if (answering)
            std::erase_if(order, [&](const auto *entry) {
                return std::ranges::none_of(*answering, [&](const auto &folder) { return entry->first.starts_with(folder); }) &&
                       base_package(entry->second.source.package, programs);
            });
        std::vector<Entry>().swap(guids); // exact-size arrays: no capacity kept from a larger previous index
        std::vector<Entry>().swap(names);
        // Each package has its place in the arrays, so they are filled side by side.
        std::vector<std::pair<std::size_t, std::size_t>> starts(order.size() + 1);
        parallel_for_budgeted(order.size(), {}, 0, [&](std::size_t p) {
            for (const auto &asset : order[p]->second.assets)
                starts[p + 1].first += asset.guid != 0, starts[p + 1].second += !asset.name.empty();
        });
        for (std::size_t p = 0; p < order.size(); ++p)
            starts[p + 1].first += starts[p].first, starts[p + 1].second += starts[p].second;
        guids.resize(starts.back().first);
        names.resize(starts.back().second);
        parallel_for_budgeted(order.size(), {}, 0, [&](std::size_t p) {
            auto [guid, name] = starts[p];
            const auto &[key, record] = *order[p];
            for (std::size_t i = 0; i < record.assets.size(); ++i)
            {
                const auto &asset = record.assets[i];
                if (asset.guid)
                    guids[guid++] = {asset.guid, Reference{&key, i}};
                if (!asset.name.empty())
                    names[name++] = {name_hash(asset.name), Reference{&key, i}};
            }
        });
        // Stable: equal keys keep that order, so candidate order is deterministic.
        const auto by_key = [](const Entry &a, const Entry &b) { return a.first < b.first; };
        map::ParallelOptions options;
        options.memory_budget_bytes = map::map_parallel_max_memory;
        map::map_parallel_sort(guids.begin(), guids.end(), options, by_key);
        map::map_parallel_sort(names.begin(), names.end(), options, by_key);
        dirty = false;
    }
};
bool base_game_package(const fs::path &package)
{
    std::map<fs::path, bool> programs;
    return base_package(fs::absolute(package).lexically_normal(), programs);
}
AssetLocator::AssetLocator(fs::path cache, std::uint64_t maximum, std::size_t count)
    : impl(std::make_shared<Impl>(std::move(cache), maximum, count))
{
}
void AssetLocator::answer_from(std::span<const fs::path> folders)
{
    std::lock_guard lock(impl->mutex);
    impl->answering.emplace();
    impl->dirty = true;
    impl->answer(folders);
}
void AssetLocator::load_lazily()
{
    impl->lazy = true;
}
void AssetLocator::ensure() const
{
    if (!impl->lazy)
        return;
    std::call_once(impl->lazy_once, [this] {
        try
        {
            const_cast<AssetLocator *>(this)->load();
        }
        catch (const std::exception &e)
        {
            impl->lazy_error = e.what();
            std::fprintf(stderr, "Asset index: %s\n", e.what());
        }
    });
}
void AssetLocator::ensure_loaded() const
{
    ensure();
    if (!impl->lazy_error.empty())
        throw Error(impl->lazy_error);
}
std::shared_ptr<AssetLocator> shared_asset_locator(const fs::path &cache)
{
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<AssetLocator>> open;
    std::lock_guard lock(mutex);
    auto &slot = open[path_key(cache)];
    auto locator = slot.lock();
    if (!locator)
    {
        locator = std::make_shared<AssetLocator>(cache);
        locator->load_lazily();
        slot = locator;
    }
    return locator;
}
void AssetLocator::clear()
{
    if (impl->lazy)
        std::call_once(impl->lazy_once, [] {});
    std::lock_guard lock(impl->mutex);
    impl->records.clear();
    std::vector<Impl::Entry>().swap(impl->guids); // the indexes point into the cleared records
    std::vector<Impl::Entry>().swap(impl->names);
    impl->assets = 0;
    impl->bytes = 96;
    impl->dirty = true;
    impl->lazy_error.clear();
    ++impl->changes;
}
LocatorStats AssetLocator::stats() const
{
    ensure();
    std::lock_guard lock(impl->mutex);
    return {impl->records.size(), impl->assets, impl->bytes};
}
void AssetLocator::index(std::span<const Package> packages)
{
    ensure();
    for (const auto &package : packages)
    {
        if (!listed_format(package))
            continue;
        auto record = record_of(package);
        std::lock_guard lock(impl->mutex);
        impl->insert(std::move(record));
    }
    std::lock_guard lock(impl->mutex);
    impl->rebuild(); // here, on the caller's worker, not in the next lookup
}
void AssetLocator::save() const
{
    ensure();
    Bytes payload;
    std::uint64_t count = 0, written_from = 0;
    bool whole = true; // no record was left out
    {
        std::lock_guard lock(impl->mutex);
        written_from = impl->changes;
        std::vector<const Record *> all;
        for (const auto &[key, record] : impl->records)
            all.push_back(&record);
        std::vector<Bytes> rows(all.size());
        parallel_for_budgeted(all.size(), {}, 0, [&](std::size_t i) {
            if (unchanged(all[i]->source))
                put(rows[i], *all[i]);
        });
        payload.reserve(std::size_t(impl->bytes));
        for (auto &row : rows) // a row is never empty: it holds its package
        {
            whole &= !row.empty();
            count += !row.empty();
            payload.insert(payload.end(), row.begin(), row.end());
            Bytes().swap(row);
        }
    }
    Bytes bytes{'R', 'S', 'R', 'L', 'O', 'C', '1', 0};
    number(bytes, kCacheRevision, 4);
    number(bytes, 0, 4);
    number(bytes, count, 8);
    number(bytes, payload.size(), 8);
    auto digest = sha256_hex(payload);
    if (digest.size() != 64)
        throw Error("Unexpected locator cache digest size");
    bytes.insert(bytes.end(), digest.begin(), digest.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    if (bytes.size() > impl->maximum)
        throw Error("Locator cache exceeds durable size bound");
    if (!impl->cache.parent_path().empty())
        fs::create_directories(impl->cache.parent_path());
    auto temporary = impl->cache;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(GetCurrentThreadId());
    try
    {
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size())) ||
                !output.flush())
                throw Error("Cannot write locator cache");
        }
        if (!MoveFileExW(temporary.c_str(), impl->cache.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            const auto code = GetLastError();
            throw Error("Cannot replace the asset index " + path_text(impl->cache) + " (Windows error " +
                        std::to_string(code) + "). Another program may have it open.");
        }
    }
    catch (...)
    {
        std::error_code error;
        fs::remove(temporary, error);
        throw;
    }
    std::error_code unread;
    const auto written_size = fs::file_size(impl->cache, unread);
    const auto written_time = unread ? fs::file_time_type{} : fs::last_write_time(impl->cache, unread);
    std::lock_guard lock(impl->mutex);
    impl->durable_known = whole && !unread && written_size == bytes.size();
    impl->durable_changes = written_from;
    impl->durable_size = written_size;
    impl->durable_time = written_time;
}
std::string AssetLocator::persist() const noexcept
{
    try
    {
        // An index that was read from the file, or saved to it, and not changed since is in the file already.
        ensure();
        if (impl->durable())
            return {};
        save();
        return {};
    }
    catch (const std::exception &e)
    {
        try
        {
            return *e.what() ? e.what() : "Unknown error";
        }
        catch (...)
        {
        }
    }
    catch (...)
    {
    }
    return "Unknown error"; // short enough to need no allocation
}
void AssetLocator::load()
{
    if (!fs::exists(impl->cache))
        return;
    if (fs::file_size(impl->cache) > impl->maximum)
        throw Error("Locator cache exceeds bounded input size");
    // Taken before the read: a file replaced after this no longer matches and is written again (Impl::durable).
    std::error_code unread;
    const auto read_size = fs::file_size(impl->cache, unread);
    const auto read_time = unread ? fs::file_time_type{} : fs::last_write_time(impl->cache, unread);
    auto data = read_file(impl->cache);
    View header{data};
    header.require(0, 96);
    // RSELOC1 is the legacy magic of caches written before the rename; the layout is identical.
    const std::string_view magic(reinterpret_cast<const char *>(data.data()), 8);
    if ((magic != std::string_view("RSRLOC1\0", 8) && magic != std::string_view("RSELOC1\0", 8)) ||
        !header.u32(8) || header.u32(8) > kCacheRevision || header.u32(12) != 0)
        throw Error("Unsupported locator cache header");
    auto count = header.u64(16), size = header.u64(24);
    if (count > size || size != data.size() - 96)
        throw Error("Locator cache count/payload extent mismatch");
    const std::string digest(reinterpret_cast<const char *>(data.data() + 32), 64);
    const auto payload = header.slice(96, size).bytes;
    auto replacement = std::make_shared<Impl>(impl->cache, impl->maximum, impl->asset_limit);
    bool intact = false;
    std::string damage;
    std::vector<std::uint64_t> starts; // of the records
    parallel_for_budgeted(2, {}, 0, [&](std::size_t job) {
        if (!job)
            intact = digest == sha256_hex(payload);
        else
            try
            {
                Cursor cursor{View{payload}};
                for (std::uint64_t i = 0; i < count; ++i)
                    starts.push_back(cursor.at), skip_record(cursor, replacement->asset_limit);
                if (cursor.at != cursor.view.size())
                    throw Error("Locator cache trailing bytes");
            }
            catch (const std::exception &e)
            {
                damage = e.what();
            }
    });
    if (!intact)
        throw Error("Locator cache integrity digest mismatch");
    if (!damage.empty())
        throw Error(damage);
    std::vector<std::optional<Record>> read(starts.size());
    parallel_for_budgeted(starts.size(), {}, 0, [&](std::size_t i) {
        Cursor cursor{View{payload}, starts[i]};
        auto record = record_at(cursor, replacement->asset_limit);
        // Revision 1 has no rows for the effects inside a particle file: a package with effects is read again.
        const bool complete = header.u32(8) >= 2 || std::ranges::none_of(record.assets, [](const Fact &fact) {
                                  return fact.type == "efct";
                              });
        if (complete && unchanged(record.source))
            read[i] = std::move(record);
    });
    for (auto &record : read)
        if (record)
            replacement->insert(std::move(*record));
    // A record of a package that changed is not read, so the file then holds more than the index does.
    const bool whole = replacement->records.size() == count;
    std::lock_guard lock(impl->mutex);
    impl->records = std::move(replacement->records);
    impl->assets = replacement->assets;
    impl->bytes = replacement->bytes;
    impl->dirty = true;
    ++impl->changes;
    impl->durable_known = whole && !unread && read_size == data.size();
    impl->durable_changes = impl->changes;
    impl->durable_size = read_size;
    impl->durable_time = read_time;
}
std::vector<LocatorLookup> AssetLocator::find_guids(std::span<const std::uint64_t> ids) const
{
    ensure();
    std::vector<LocatorLookup> results(ids.size());
    std::lock_guard lock(impl->mutex);
    impl->rebuild();
    std::unordered_map<std::string, bool> valid;
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        if (!ids[i])
            continue;
        auto &result = results[i];
        std::unordered_set<std::string> stale;
        auto [begin, end] = Impl::range(impl->guids, ids[i]);
        for (auto it = begin; it != end; ++it)
        {
            const auto &ref = it->second;
            const auto &record = impl->records.at((*ref.package));
            auto [status, inserted] = valid.emplace((*ref.package), false);
            if (inserted)
                status->second = unchanged(record.source);
            if (!status->second)
            {
                stale.insert((*ref.package));
                continue;
            }
            const auto &asset = record.assets.at(ref.asset);
            result.candidates.push_back({record.source, asset.guid, asset.name, asset.type, asset.version});
        }
        result.stale_packages = stale.size();
        result.ambiguous = result.candidates.size() > 1;
    }
    return results;
}
LocatorLookup AssetLocator::find_guid(std::uint64_t guid) const
{
    auto batch = find_guids(std::span<const std::uint64_t>(&guid, 1));
    return std::move(batch.front());
}
LocatorLookup AssetLocator::find_name(std::string_view name) const
{
    ensure();
    LocatorLookup result;
    std::lock_guard lock(impl->mutex);
    impl->rebuild();
    const auto wanted = normalize(std::string(name));
    auto [begin, end] = Impl::range(impl->names, Impl::name_hash(wanted));
    std::unordered_map<std::string, bool> valid;
    for (auto it = begin; it != end; ++it)
    {
        const auto &ref = it->second;
        if (!Impl::same_name(impl->fact(ref).name, wanted))
            continue; // hash collision with another name
        const auto &record = impl->records.at((*ref.package));
        auto [status, inserted] = valid.emplace((*ref.package), false);
        if (inserted)
        {
            status->second = unchanged(record.source);
            if (!status->second)
                ++result.stale_packages;
        }
        if (!status->second)
            continue;
        const auto &asset = record.assets.at(ref.asset);
        result.candidates.push_back({record.source, asset.guid, asset.name, asset.type, asset.version});
    }
    result.ambiguous = result.candidates.size() > 1;
    return result;
}
void AssetLocator::each_holder(std::span<const std::string> exact_names,
                               const std::function<void(std::size_t, const std::filesystem::path &, std::string_view,
                                                        std::string_view)> &visit) const
{
    ensure();
    std::lock_guard lock(impl->mutex);
    impl->rebuild();
    std::unordered_map<std::string, bool> valid;
    for (std::size_t i = 0; i < exact_names.size(); ++i)
    {
        const auto wanted = normalize(exact_names[i]);
        auto [begin, end] = Impl::range(impl->names, Impl::name_hash(wanted));
        for (auto it = begin; it != end; ++it)
        {
            const auto &fact = impl->fact(it->second);
            if (!Impl::same_name(fact.name, wanted))
                continue; // hash collision with another name
            const auto &record = impl->records.at(*it->second.package);
            auto [status, inserted] = valid.emplace(*it->second.package, false);
            if (inserted)
                status->second = unchanged(record.source);
            if (status->second)
                visit(i, record.source.package, fact.name, fact.type);
        }
    }
}
std::vector<std::string> AssetLocator::names_ending(std::span<const std::string_view> suffixes) const
{
    ensure();
    std::vector<std::string> out;
    {
        std::lock_guard lock(impl->mutex);
        impl->rebuild();
        for (const auto &entry : impl->names)
        {
            const std::string_view name = impl->fact(entry.second).name;
            for (auto s : suffixes)
                if (name.size() >= s.size() && Impl::same_name(name.substr(name.size() - s.size()), s))
                {
                    out.push_back(normalize(std::string(name)));
                    break;
                }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}
std::vector<std::string> AssetLocator::names_of_type(std::string_view type) const
{
    ensure();
    std::vector<std::string> out;
    {
        std::lock_guard lock(impl->mutex);
        impl->rebuild();
        for (const auto &entry : impl->names)
        {
            const auto &fact = impl->fact(entry.second);
            if (fact.type == type)
                out.push_back(normalize(fact.name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}
std::vector<MissingAssetDependency> AssetLocator::missing_dependencies(std::span<const Package> packages) const
{
    ensure();
    std::unordered_set<std::uint64_t> present;
    std::unordered_set<std::string> present_names;
    for (const auto &package : packages)
        for (const auto &asset : package.assets)
        {
            if (asset.guid)
                present.insert(asset.guid);
            present_names.insert(normalize(asset.name));
        }
    std::vector<MissingAssetDependency> result;
    std::lock_guard lock(impl->mutex);
    impl->rebuild();
    // One provenance stat per candidate source across the entire dependency batch.
    std::unordered_map<std::string, bool> identities;
    std::unordered_map<std::uint64_t, LocatorLookup> guid_cache;
    std::unordered_map<std::string, LocatorLookup> name_cache;
    // `name`: the normalized name a name-hash range must match (hash collisions skipped); null for GUID ranges.
    auto lookup = [&](auto begin, auto end, const std::string *name) {
        LocatorLookup found;
        std::unordered_set<std::string> stale;
        for (auto it = begin; it != end; ++it)
        {
            const auto &ref = it->second;
            if (name && !Impl::same_name(impl->fact(ref).name, *name))
                continue;
            const auto &record = impl->records.at((*ref.package));
            auto [valid, inserted] = identities.emplace((*ref.package), false);
            if (inserted)
                valid->second = unchanged(record.source);
            if (!valid->second)
            {
                stale.insert((*ref.package));
                continue;
            }
            const auto &asset = record.assets.at(ref.asset);
            found.candidates.push_back({record.source, asset.guid, asset.name, asset.type, asset.version});
        }
        found.stale_packages = stale.size();
        found.ambiguous = found.candidates.size() > 1;
        return found;
    };
    for (const auto &package : packages)
        for (const auto &asset : package.assets)
        {
            std::set<std::uint64_t> seen;
            std::set<std::string> seen_names;
            for (auto guid : asset.dependencies)
                if (guid && !present.contains(guid) && seen.insert(guid).second)
                {
                    auto [found, inserted] = guid_cache.try_emplace(guid);
                    if (inserted)
                    {
                        auto range = Impl::range(impl->guids, guid);
                        found->second = lookup(range.first, range.second, nullptr);
                    }
                    result.push_back({asset.guid, guid, asset.name, {}, found->second});
                }
            for (const auto &name : asset.dependency_names)
            {
                auto key = normalize(name);
                if (name.empty() || present_names.contains(key) || !seen_names.insert(key).second)
                    continue;
                auto [found, inserted] = name_cache.try_emplace(key);
                if (inserted)
                {
                    auto range = Impl::range(impl->names, Impl::name_hash(key));
                    found->second = lookup(range.first, range.second, &key);
                }
                result.push_back({asset.guid, 0, asset.name, name, found->second});
            }
        }
    return result;
}
LocatorProgress AssetLocator::scan(std::span<const fs::path> roots, const LocatorScanOptions &options,
                                   std::stop_token stop, std::function<void(const LocatorProgress &)> callback)
{
    ensure();
    if (!options.workers || (options.resident_budget && options.resident_budget < 16 * 1024 * 1024) || !options.max_packages)
        throw Error("Locator scan limits are invalid");
    {
        std::lock_guard lock(impl->mutex);
        if (impl->answering)
            impl->answer(roots);
    }
    NativeResourceRequest resource_request;
    resource_request.workers = options.workers;
    resource_request.memory_bytes = options.resident_budget; // room that is measured is not claimed
    resource_request.cancel = stop;
    NativeResourceLease resources(resource_request);
    LocatorProgress progress;
    std::mutex progress_mutex, memory_mutex;
    std::condition_variable_any memory_ready;
    std::uint64_t resident = 0;
    std::vector<fs::path> paths;
    std::unordered_set<std::string> seen;
    auto publish = [&](const fs::path &path, std::string error = {}) {
        std::lock_guard lock(progress_mutex);
        progress.current = path;
        if (!error.empty())
            progress.errors.push_back(std::move(error));
        if (callback)
        {
            try
            {
                callback(progress);
            }
            catch (const std::exception &e)
            {
                progress.errors.push_back(std::string("Locator progress callback: ") + e.what());
            }
            catch (...)
            {
                progress.errors.push_back("Locator progress callback failed");
            }
        }
    };
    auto add = [&](const fs::path &path) {
        auto extension = lower(path_text(path.extension()));
        // A VPK is a package only as its directory file (the directory signature);
        // the data archives it names are read through it.
        if (extension != ".rpak" && extension != ".vpk")
            return;
        if (extension == ".vpk")
        {
            try
            {
                auto head = read_range(path, 0, std::min<std::uint64_t>(4, fs::file_size(path)));
                if (head.size() < 4 || View{head}.u32(0) != 0x55aa1234)
                    return;
            }
            catch (const std::exception &)
            {
            }
        }
        auto absolute = fs::absolute(path).lexically_normal();
        if (!seen.insert(normalize(path_text(absolute))).second)
            return;
        if (paths.size() >= options.max_packages)
            throw Error("Locator scan package ceiling reached");
        paths.push_back(std::move(absolute));
        progress.discovered = paths.size();
    };
    for (const auto &root : roots)
    {
        if (stop.stop_requested())
            break;
        try
        {
            if (fs::is_regular_file(root))
                add(root);
            else if (options.recursive)
            {
                for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied), end;
                     it != end && !stop.stop_requested(); ++it)
                    if (it->is_regular_file())
                        add(it->path());
            }
            else
                for (const auto &entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied))
                    if (entry.is_regular_file())
                        add(entry.path());
        }
        catch (const std::exception &error)
        {
            publish(root, error.what());
        }
    }
    // The files of a patch family are unpacked once for all its packages, so they are reserved once: with the first that
    // is read, until the last is done. Given back in between they would be read and unpacked again for the next.
    struct FamilyFiles
    {
        std::once_flag sized;
        std::uint64_t bytes = 0;
        std::size_t members = 0, left = 0; // left: of the members those that are not done
        bool held = false;
    };
    std::unordered_map<std::wstring, FamilyFiles> family_files;
    std::vector<FamilyFiles *> files_of;
    // A table that is only read here is kept for every other program, and taken from what they kept.
    const bool keeps = !options.retain && !options.defer_patch;
    const bool limited = options.resident_budget != 0;
    // Without a budget of the caller: what is free beside the reserve. It can be nothing while games run, so a family
    // always gets its files and 1 reader (least, measured from the headers) as long as the PC has that memory at all.
    auto room = limited ? options.resident_budget : memory_for_jobs();
    { // The longest reading first, so that no large package is left alone at the end.
        std::unordered_map<std::wstring, std::uint64_t> sizes;
        std::vector<std::pair<std::wstring, fs::path>> rows;
        auto families = package_families(paths);
        for (std::size_t i = 0; i < paths.size(); ++i)
        {
            std::error_code ignored;
            const auto size = fs::file_size(paths[i], ignored);
            rows.emplace_back(std::move(families[i]), std::move(paths[i]));
            sizes[rows.back().first] += ignored ? 0 : size;
        }
        std::ranges::stable_sort(rows, [&](const auto &a, const auto &b) {
            const auto x = sizes.at(a.first), y = sizes.at(b.first);
            return x != y ? x > y : a < b;
        });
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            paths[i] = std::move(rows[i].second);
            files_of.push_back(&family_files[rows[i].first]);
            ++files_of.back()->members;
            ++files_of.back()->left;
        }
    }
    // The patches of 1 package are made from the same files: each is unpacked once, and given back after the last.
    // A list reserves these files by itself, other scans count them into each reader.
    ChainDecodeCache chain_cache(!keeps ? room / 3 : limited ? room : std::max(room, available_physical_memory()), paths);
    auto readers_room = keeps ? room : room - room / 3;
    std::uint64_t least = 0;
    std::size_t active = 0; // readers with a reservation
    publish({});
    const auto tables = !keeps || !options.kept_tables.empty() ? options.kept_tables : shared_cache_folder(L"package-tables");
    KeptReading::Families families;
    std::vector<std::size_t> elsewhere; // packages that another program reads at this moment
    const auto add_record = [&](Record record) {
        const auto assets = record.assets.size();
        {
            std::lock_guard lock(impl->mutex);
            impl->insert(std::move(record)); // sorted once, after the last package
        }
        std::lock_guard lock(progress_mutex);
        ++progress.indexed;
        ++progress.completed;
        progress.assets += assets;
    };
    const auto add_outdated = [&](std::string why) {
        std::lock_guard lock(progress_mutex);
        ++progress.completed;
        progress.outdated.push_back(std::move(why));
    };
    // A package is done, read or not, or left for later: the last of a family gives its files back.
    const auto leave_family = [&](std::size_t index) {
        {
            std::scoped_lock lock(memory_mutex, progress_mutex);
            auto &files = *files_of[index];
            if (--files.left || !files.held)
                return;
            files.held = false;
            resident -= files.bytes;
            progress.resident = resident;
        }
        memory_ready.notify_all();
    };
    // waits: for another program that reads this package, instead of leaving it for later.
    const auto read_one = [&](std::size_t index, bool waits) {
        if (stop.stop_requested())
            return;
        ChainDecodeScope scope(chain_cache);
        PackageListScope listing(!options.retain);
        const auto &path = paths[index];
        bool permit = false;
        std::uint64_t estimate = 0;
        FamilyFiles *shared = nullptr;
        std::optional<KeptReading> kept;
        const auto outdated = [&](const ChainMismatch &error) { return path_text(path) + ": " + error.what(); };
        try
        {
            auto source = identity(path);
            bool cached = false;
            std::size_t existing_assets = 0;
            {
                std::lock_guard lock(impl->mutex);
                auto found = impl->records.find(path_key(path));
                if (found != impl->records.end() && found->second.source.size == source.size &&
                    found->second.source.modified == source.modified)
                {
                    cached = true;
                    existing_assets = found->second.assets.size();
                }
            }
            if (cached)
            {
                {
                    std::lock_guard lock(progress_mutex);
                    ++progress.completed;
                    ++progress.reused;
                    progress.assets += existing_assets;
                }
                leave_family(index);
                chain_cache.finished(path);
                publish(path);
                return;
            }
            const bool listing = PackageListScope::active() && !options.defer_patch;
            const auto kind = reservation(source, listing);
            const bool patch = kind.patch;
            source.format = kind.format;
            std::optional<KeptReading::Result> known;
            if (keeps)
            {
                kept.emplace(source, families, tables);
                known = kept->read();
                if (!known)
                {
                    if (!kept->take(0))
                    {
                        if (!waits)
                        {
                            {
                                std::lock_guard lock(progress_mutex);
                                elsewhere.push_back(index);
                            }
                            leave_family(index);
                            return;
                        }
                        map::PermitPause pause;
                        while (!kept->take(200))
                            if (stop.stop_requested())
                                return;
                    }
                    known = kept->read(); // the other one may have finished in between
                }
            }
            if (known)
            {
                {
                    std::lock_guard lock(progress_mutex);
                    ++progress.kept;
                }
                if (known->record)
                    add_record(std::move(*known->record));
                else
                    add_outdated(path_text(path) + ": " + known->outdated);
            }
            else
            {
                const bool family_holds = listing && kind.format == "rpak" && (patch || files_of[index]->members > 1);
                estimate = family_holds ? kind.beside : listing ? kind.listed : patch ? std::max(kind.bytes, package_memory_cost(path)) : kind.bytes;
                if (family_holds)
                {
                    shared = files_of[index];
                    std::call_once(shared->sized, [&] { shared->bytes = std::min(package_family_memory(path), limited ? options.resident_budget : UINT64_MAX); });
                }
                // A package larger than the caller's budget reads alone: it waits for every other reservation to drain.
                const auto family = shared ? shared->bytes : 0;
                if (limited)
                    estimate = std::min(estimate, readers_room);
                {
                    std::unique_lock lock(memory_mutex);
                    least = std::max(least, family + estimate);
                    if (!limited && !keeps && patch)
                        chain_cache.hold_at_least(estimate / 2); // its files are half of the estimate
                    const auto needed = [&] { return estimate + (shared && !shared->held ? family : 0); };
                    const auto full = [&] {
                        // The packages of a family are read one after another, so whoever holds files goes on.
                        if (!resident || (!active && shared && shared->held))
                            return false;
                        if (limited)
                            return resident + needed() > readers_room;
                        if (resident + needed() <= least)
                            return available_physical_memory() < needed();
                        // Other programs take memory and give it back, so what is free is looked at again.
                        const auto free = memory_for_jobs();
                        readers_room = std::max(readers_room, free);
                        return resident + needed() > readers_room || free < needed();
                    };
                    const auto reserve = [&] {
                        resident += needed();
                        ++active;
                        if (shared)
                            shared->held = true;
                    };
                    if (full())
                    {
                        const auto wanted = needed(), all = std::max(readers_room, least);
                        lock.unlock(); // never held while the pool is asked for anything
                        map::PermitPause pause;
                        load_trace("locator: " + path_text(path.filename()) + " waits for " + std::to_string(wanted) +
                                   " bytes of " + std::to_string(all));
                        lock.lock();
                        while (full())
                        {
                            memory_ready.wait_for(lock, std::chrono::milliseconds(200));
                            if (stop.stop_requested())
                            {
                                lock.unlock();
                                return;
                            }
                        }
                        reserve();
                        lock.unlock();
                    }
                    else
                        reserve();
                    permit = true;
                }
                {
                    std::scoped_lock lock(memory_mutex, progress_mutex);
                    progress.resident = resident;
                    progress.peak_resident = std::max(progress.peak_resident, resident);
                }
                Package package;
                bool deferred = false;
                try
                {
                    if (patch && options.defer_patch)
                    {
                        auto bytes = read_file(path);
                        deferred = options.defer_patch(path, patch_asset_guids(path, bytes));
                        if (!deferred)
                            package = open_legacy_rpak(path, std::move(bytes));
                    }
                    else
                        package = kind.format != "rpak" ? open_vpk(path)
                                  : options.retain         ? open_rpak(path)
                                                           : open_rpak_mapped(path); // only its table is wanted
                }
                catch (const ChainMismatch &error)
                {
                    if (kept)
                        kept->write({{}, error.what()}, {});
                    throw;
                }
                if (deferred)
                {
                    std::lock_guard lock(progress_mutex);
                    ++progress.completed;
                }
                else
                {
                    if (!unchanged(source))
                        throw Error("Package changed during locator scan");
                    KeptReading::Result result{record_of(package), {}};
                    if (kept)
                    {
                        auto named = package.streaming_paths;
                        named.insert(named.end(), package.optional_streaming_paths.begin(),
                                     package.optional_streaming_paths.end());
                        kept->write(result, named);
                    }
                    if (options.retain)
                        options.retain(std::move(package), estimate);
                    add_record(std::move(*result.record));
                }
            }
        }
        catch (const ChainMismatch &error)
        {
            add_outdated(outdated(error));
        }
        catch (const std::exception &error)
        {
            // Recorded here and reported by the single publish below (no duplicate callback).
            std::lock_guard lock(progress_mutex);
            ++progress.completed;
            ++progress.rejected;
            progress.errors.push_back(path_text(path) + ": " + error.what());
        }
        kept.reset(); // others that wait for it go on
        if (permit)
        {
            {
                std::scoped_lock lock(memory_mutex, progress_mutex);
                resident -= estimate;
                --active;
                progress.resident = resident;
            }
            memory_ready.notify_all();
        }
        leave_family(index);
        chain_cache.finished(path);
        publish(path);
    };
    parallel_for_budgeted(paths.size(), {}, 0, [&](std::size_t i) { read_one(i, false); }, resources.workers());
    auto left = std::move(elsewhere);
    std::ranges::sort(left); // the families together again
    for (const auto i : left)
        ++files_of[i]->left;
    parallel_for_budgeted(left.size(), {}, 0, [&](std::size_t i) { read_one(left[i], true); }, resources.workers());
    if (progress.kept)
        job_log::info(std::to_string(progress.kept) + " of " + std::to_string(paths.size()) +
                      " package tables were read before and kept");
    std::ranges::sort(progress.errors); // in the same order every time, whichever package was ready first
    std::ranges::sort(progress.outdated);
    {
        std::lock_guard lock(impl->mutex);
        impl->rebuild(); // here, not in the next lookup
    }
    {
        std::lock_guard lock(progress_mutex);
        progress.cancelled = stop.stop_requested();
        progress.current.clear();
        if (callback)
        {
            try
            {
                callback(progress);
            }
            catch (const std::exception &e)
            {
                progress.errors.push_back(std::string("Locator progress callback: ") + e.what());
            }
            catch (...)
            {
                progress.errors.push_back("Locator progress callback failed");
            }
        }
    }
    return progress;
}
namespace
{
struct InstalledIndex
{
    std::mutex mutex;
    std::condition_variable finished;
    std::shared_ptr<AssetLocator> locator;
    InstalledIndexStatus status;
    std::function<void(const InstalledIndexStatus &)> watcher;
    bool started = false, running = false, again = false;
    std::shared_ptr<const job_log::Pulse> pulse; // of the reader
};
InstalledIndex &installed_index()
{
    // Never destroyed: the detached reader may still be running when static destruction runs at exit.
    static InstalledIndex &index = *new InstalledIndex;
    return index;
}
// One process at a time brings a cache file up to date; the next one finds the finished file.
class IndexFileTurn
{
    HANDLE handle = nullptr;

  public:
    explicit IndexFileTurn(const fs::path &file)
    {
        const auto name = L"Local\\rut-asset-index-" + std::to_wstring(std::hash<std::string>{}(path_key(file)));
        handle = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!handle)
            return;
        const map::PermitPause pause;
        WaitForSingleObject(handle, INFINITE);
    }
    ~IndexFileTurn()
    {
        if (handle)
        {
            ReleaseMutex(handle);
            CloseHandle(handle);
        }
    }
    IndexFileTurn(const IndexFileTurn &) = delete;
    IndexFileTurn &operator=(const IndexFileTurn &) = delete;
};
// Reads the index and brings it up to date with the packages of the installed game: new and changed ones are read, the
// others are taken from the file.
void read_installed_index(InstalledIndex &index)
{
    std::shared_ptr<AssetLocator> loaded;
    std::string failure, notice;
    LocatorProgress progress;
    job_log::Job log("research", "index of the game files");
    {
        std::lock_guard lock(index.mutex);
        index.pulse = job_log::pulse();
    }
    try
    {
        const auto file = installed_asset_index_file();
        if (file.empty())
            throw Error("the executable path is unavailable");
        const IndexFileTurn turn(file);
        loaded = shared_asset_locator(file);
        bool rebuilt = false;
        try
        {
            loaded->ensure_loaded();
        }
        catch (const std::exception &)
        {
            loaded->clear(); // an unreadable cache is read again from the game
            rebuilt = true;
        }
        const auto game = map::environment_game_folder();
        std::error_code ec;
        if (!game.empty() && fs::is_directory(game, ec))
        {
            const fs::path roots[]{game};
            auto answering = map::chosen_source_folders();
            answering.push_back(game);
            loaded->answer_from(answering);
            progress = loaded->scan(roots, {}, {}, [&](const LocatorProgress &now) {
                std::function<void(const InstalledIndexStatus &)> watcher;
                InstalledIndexStatus status;
                {
                    std::lock_guard lock(index.mutex);
                    index.status.done = now.completed;
                    index.status.total = now.discovered;
                    index.status.read = now.indexed;
                    status = index.status;
                    watcher = index.watcher;
                }
                job_log::step("read the packages", now.discovered, now.completed);
                if (watcher)
                    watcher(status);
            });
            for (const auto &error : progress.errors)
                job_log::warn(error);
            for (const auto &file : progress.outdated)
                job_log::warn(file);
            for (const auto &error : progress.errors)
                notice += (notice.empty() ? "" : "\n") + error;
            if (progress.indexed || rebuilt || !fs::is_regular_file(file, ec))
                if (const auto unsaved = loaded->persist(); !unsaved.empty())
                    notice += (notice.empty() ? "" : "\n") +
                              ("The index of the game files could not be saved, so the next start reads them again: " +
                               unsaved);
        }
        else if (!loaded->stats().packages)
            throw Error(map::game_folder_missing_text());
    }
    catch (const std::exception &e)
    {
        failure = std::string("The game files could not be read: ") + e.what();
        loaded.reset();
        log.fail(failure);
    }
    std::function<void(const InstalledIndexStatus &)> watcher;
    InstalledIndexStatus status;
    {
        std::lock_guard lock(index.mutex);
        index.locator = std::move(loaded);
        index.status.failure = std::move(failure);
        index.status.notice = std::move(notice);
        index.status.read = progress.indexed;
        ++index.status.version;
        index.status.reading = index.running = index.again;
        status = index.status;
        watcher = index.watcher;
    }
    index.finished.notify_all();
    if (watcher)
        watcher(status);
}
// The caller holds the lock.
void start_installed_index(InstalledIndex &index)
{
    index.started = index.running = index.status.reading = true;
    rsr::map::Worker([&index] {
        for (;;)
        {
            {
                std::lock_guard lock(index.mutex);
                index.again = false;
            }
            read_installed_index(index);
            std::lock_guard lock(index.mutex);
            if (!index.running)
                return;
        }
    }).detach();
}
}
fs::path installed_asset_index_file()
{
    std::vector<wchar_t> module(MAX_PATH);
    DWORD n = 0;
    while ((n = GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()))) >= module.size())
        module.resize(module.size() * 2);
    return n ? fs::path(module.data()).parent_path() / "resource-assets.cache" : fs::path{};
}
std::shared_ptr<const AssetLocator> installed_asset_index(std::string *why)
{
    auto &index = installed_index();
    std::lock_guard lock(index.mutex);
    if (!index.started)
        start_installed_index(index);
    if (index.running)
        job_log::waits_for(index.pulse); // who needs it asks again until it is there
    if (why)
        *why = index.status.failure;
    return index.locator;
}
std::shared_ptr<const AssetLocator> wait_installed_asset_index(std::string *why)
{
    auto &index = installed_index();
    std::unique_lock lock(index.mutex);
    if (!index.started)
        start_installed_index(index);
    while (!index.finished.wait_for(lock, std::chrono::seconds(1), [&] { return !index.running; }))
        job_log::waits_for(index.pulse);
    if (why)
        *why = index.status.failure;
    return index.locator;
}
void refresh_installed_asset_index()
{
    auto &index = installed_index();
    std::lock_guard lock(index.mutex);
    if (index.running)
        index.again = true;
    else
        start_installed_index(index);
}
InstalledIndexStatus installed_asset_index_status()
{
    auto &index = installed_index();
    std::lock_guard lock(index.mutex);
    return index.status;
}
void watch_installed_asset_index(std::function<void(const InstalledIndexStatus &)> watcher)
{
    auto &index = installed_index();
    std::lock_guard lock(index.mutex);
    index.watcher = std::move(watcher);
}
}
