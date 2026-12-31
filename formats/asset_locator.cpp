#include "formats/asset_locator.hpp"
#include "foundation/job_log.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/rpak_legacy.hpp"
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
std::pair<std::string, std::uint64_t> reservation(const LocatorIdentity &file, bool &patch)
{
    auto bytes = read_range(file.package, 0, std::min<std::uint64_t>(128, file.size));
    View header{bytes};
    if (bytes.size() < 12)
        throw Error("Truncated package header");
    if (header.u32(0) == 0x55aa1234)
    {
        if (file.size > UINT64_MAX / 3)
            throw Error("VPK reservation overflow");
        return {"vpk", file.size * 3 + 16 * 1024 * 1024};
    }
    if (header.u32(0) != 0x6b615052)
        throw Error("Not an RPAK or directory VPK");
    const auto version = header.u16(4);
    std::uint64_t expanded = file.size, count = 0;
    if (version == 8)
    {
        header.require(0, 128);
        expanded = std::max(expanded, header.u64(48));
        if (header.u16(80))
        {
            // A numbered patch "<family>(NN).rpak" is read with the files of its chain (rpak_chain.cpp), which are
            // the other "<family>.rpak" / "<family>(KK).rpak" files beside it. Their headers declare each stored and
            // expanded size, so the reservation covers every file the chain can name.
            const auto stem = file.package.stem().native();
            const auto open = stem.rfind(L'(');
            if (open == std::wstring::npos || !open || stem.back() != L')')
                throw Error("Patch RPAK is not named as a numbered patch file, such as common(01).rpak");
            const auto family = stem.substr(0, open);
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
        count = header.u32(version == 7 ? 68 : 64);
    }
    else
        throw Error("RPak version " + std::to_string(version) + " is not supported, RUT reads 6, 7 and 8");
    if (expanded > UINT64_MAX / 4 || count > (UINT64_MAX - expanded * 4) / 512)
        throw Error("RPAK reservation overflow");
    return {"rpak", expanded * 4 + count * 512 + 16 * 1024 * 1024};
}
}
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
        std::size_t with_guid = 0, with_name = 0;
        for (const auto &[key, record] : records)
            for (const auto &asset : record.assets)
            {
                with_guid += asset.guid != 0;
                with_name += !asset.name.empty();
            }
        std::map<fs::path, bool> programs;
        std::vector<const std::pair<const std::string, Record> *> order; // packages of the game first, then by path
        order.reserve(records.size());
        for (const auto &entry : records)
            order.push_back(&entry);
        std::stable_partition(order.begin(), order.end(),
                              [&](const auto *entry) { return base_package(entry->second.source.package, programs); });
        std::vector<Entry>().swap(guids); // exact-size arrays: no capacity kept from a larger previous index
        std::vector<Entry>().swap(names);
        guids.reserve(with_guid);
        names.reserve(with_name);
        for (const auto *entry : order)
            for (std::size_t i = 0; i < entry->second.assets.size(); ++i)
            {
                const auto &asset = entry->second.assets[i];
                if (asset.guid)
                    guids.push_back({asset.guid, Reference{&entry->first, i}});
                if (!asset.name.empty())
                    names.push_back({name_hash(asset.name), Reference{&entry->first, i}});
            }
        // Stable: equal keys keep that order, so candidate order is deterministic.
        const auto by_key = [](const Entry &a, const Entry &b) { return a.first < b.first; };
        std::stable_sort(guids.begin(), guids.end(), by_key);
        std::stable_sort(names.begin(), names.end(), by_key);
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
        if (package.format != package_format::rpak && package.format != package_format::vpk &&
            package.format != package_format::valve_vpk && package.format != package_format::respawn_vpk)
            continue;
        Record record;
        record.source = identity(package.path, package.format == "rpak" ? "rpak" : "vpk");
        record.assets.reserve(package.assets.size());
        for (const auto &asset : package.assets)
        {
            record.assets.push_back({asset.guid, asset.name, asset.type, asset.version});
        }
        if (!unchanged(record.source))
            throw Error("Package changed while indexing");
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
        payload.reserve(std::size_t(impl->bytes));
        for (const auto &[key, record] : impl->records)
        {
            if (!unchanged(record.source))
            {
                whole = false;
                continue;
            }
            string(payload, path_text(record.source.package));
            string(payload, record.source.format);
            number(payload, record.source.size, 8);
            number(payload, std::uint64_t(record.source.modified), 8);
            number(payload, record.assets.size(), 4);
            for (const auto &asset : record.assets)
            {
                number(payload, asset.guid, 8);
                string(payload, asset.name);
                string(payload, asset.type);
                number(payload, asset.version, 4);
            }
            ++count;
        }
    }
    Bytes bytes{'R', 'S', 'R', 'L', 'O', 'C', '1', 0};
    number(bytes, 1, 4);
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
        header.u32(8) != 1 || header.u32(12) != 0)
        throw Error("Unsupported locator cache header");
    auto count = header.u64(16), size = header.u64(24);
    if (count > size || size != data.size() - 96)
        throw Error("Locator cache count/payload extent mismatch");
    std::string digest(reinterpret_cast<const char *>(data.data() + 32), 64);
    if (digest != sha256_hex(header.slice(96, size).bytes))
        throw Error("Locator cache integrity digest mismatch");
    Cursor cursor{View{header.slice(96, size).bytes}};
    auto replacement = std::make_shared<Impl>(impl->cache, impl->maximum, impl->asset_limit);
    for (std::uint64_t i = 0; i < count; ++i)
    {
        Record record;
        record.source.package = path_utf8(cursor.s());
        record.source.format = cursor.s();
        if (!record.source.package.is_absolute() || (record.source.format != "rpak" && record.source.format != "vpk"))
            throw Error("Invalid locator source identity");
        record.source.size = cursor.n(8);
        record.source.modified = std::int64_t(cursor.n(8));
        auto n = cursor.n(4);
        if (n > replacement->asset_limit)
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
        if (unchanged(record.source))
            replacement->insert(std::move(record));
    }
    if (cursor.at != cursor.view.size())
        throw Error("Locator cache trailing bytes");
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
    if (!options.workers || options.resident_budget < 16 * 1024 * 1024 || !options.max_packages)
        throw Error("Locator scan limits are invalid");
    NativeResourceRequest resource_request;
    resource_request.workers = options.workers;
    resource_request.memory_bytes = options.resident_budget;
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
    ChainDecodeCache chain_cache(options.resident_budget / 3);
    publish({});
    std::atomic_size_t next{0};
    std::vector<std::jthread> workers;
    auto count = std::min<std::size_t>(resources.workers(), paths.size());
    for (std::size_t i = 0; i < count; ++i)
        workers.emplace_back([&, place = rsr::job_log::here](std::stop_token) {
            const rsr::job_log::Bind bound(place);
            ChainDecodeScope scope(chain_cache);
            for (;;)
            {
                if (stop.stop_requested())
                    return;
                auto index = next.fetch_add(1);
                if (index >= paths.size())
                    return;
                const auto &path = paths[index];
                bool permit = false;
                std::uint64_t estimate = 0;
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
                        publish(path);
                        continue;
                    }
                    bool patch = false;
                    auto kind = reservation(source, patch);
                    source.format = kind.first;
                    estimate = kind.second;
                    // A package larger than the budget reads alone: it waits for every other reservation to drain.
                    if (estimate > options.resident_budget)
                        estimate = options.resident_budget;
                    // Compressed patch size excludes the parent images and reconstructed pages.
                    if (patch)
                        estimate = std::max(estimate, options.resident_budget / 4);
                    {
                        std::unique_lock lock(memory_mutex);
                        if (!memory_ready.wait(lock, stop,
                                               [&] { return resident <= options.resident_budget - estimate; }))
                            return;
                        resident += estimate;
                        permit = true;
                        std::lock_guard status(progress_mutex);
                        progress.resident = resident;
                        progress.peak_resident = std::max(progress.peak_resident, resident);
                    }
                    Package package;
                    bool deferred = false;
                    if (patch && options.defer_patch)
                    {
                        auto bytes = read_file(path);
                        deferred = options.defer_patch(path, patch_asset_guids(path, bytes));
                        if (!deferred)
                            package = open_legacy_rpak(path, std::move(bytes));
                    }
                    else
                        package = kind.first == "rpak" ? open_rpak(path) : open_vpk(path);
                    if (deferred)
                    {
                        std::lock_guard lock(progress_mutex);
                        ++progress.completed;
                    }
                    else
                    {
                        if (!unchanged(source))
                            throw Error("Package changed during locator scan");
                        auto assets = package.assets.size();
                        this->index(std::span<const Package>(&package, 1));
                        if (options.retain)
                            options.retain(std::move(package), estimate);
                        {
                            std::lock_guard lock(progress_mutex);
                            ++progress.indexed;
                            ++progress.completed;
                            progress.assets += assets;
                        }
                    }
                }
                catch (const std::exception &error)
                {
                    // Recorded here and reported by the single publish below (no duplicate callback).
                    std::lock_guard lock(progress_mutex);
                    ++progress.completed;
                    ++progress.rejected;
                    progress.errors.push_back(path_text(path) + ": " + error.what());
                }
                if (permit)
                {
                    {
                        std::lock_guard lock(memory_mutex);
                        resident -= estimate;
                        std::lock_guard status(progress_mutex);
                        progress.resident = resident;
                    }
                    memory_ready.notify_all();
                }
                publish(path);
            }
        });
    for (auto &worker : workers)
        worker.join();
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
        if (handle)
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
    std::thread([&index] {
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
