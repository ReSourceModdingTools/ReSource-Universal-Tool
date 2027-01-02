#include "formats/stream_dedup.hpp"
#include "formats/scratch.hpp"
#include "formats/rpak.hpp"
#include "formats/rpak_codec.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/publish_rename.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#define NOMINMAX
#include <Windows.h>

namespace rsr
{
namespace
{
using U = std::uint64_t;
using Span = std::span<const std::uint8_t>;
constexpr U stream_page = 4096;           // STARPAK entries start and end on this boundary; handles keep it free
constexpr U no_stream = UINT64_MAX;       // asset record without streamed data
constexpr std::size_t engine_slots = 4;   // file handles the engine has per package and stream set
constexpr std::size_t path_limit = 32767; // bytes of 1 stream path list in the package header

void need(bool ok, const char *why)
{
    if (!ok)
        throw Error(why);
}
void put(Bytes &b, std::size_t at, U value, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
void append(Bytes &b, U value)
{
    const auto at = b.size();
    b.resize(at + 8);
    put(b, at, value, 8);
}
std::vector<std::string> stream_paths(Span list)
{
    std::vector<std::string> out;
    for (std::size_t at = 0; at < list.size() && list[at];)
    {
        const auto end = std::find(list.begin() + std::ptrdiff_t(at), list.end(), std::uint8_t(0));
        need(end != list.end(), "a stream path is not terminated");
        out.emplace_back(list.begin() + std::ptrdiff_t(at), end);
        at = std::size_t(end - list.begin()) + 1;
    }
    return out;
}
// Where the RPAK v8 tables lie in an uncompressed image without patch data.
struct Tables
{
    static constexpr std::size_t header = 128, record = 80;
    std::array<std::size_t, 2> list_bytes{}; // mandatory, optional
    std::size_t assets_at{}, assets{};
    explicit Tables(View v)
    {
        v.require(0, header);
        need(v.u32(0) == 0x6b615052 && v.u16(4) == 8, "it is not a version 8 RPAK");
        need(!(v.u16(6) & 0x8300), "it is compressed");
        need(v.u64(24) == v.size() && v.u64(48) == v.size() && v.u16(80) == 0, "it is a patch or incomplete");
        list_bytes = {v.u16(72), v.u16(74)};
        const U at = header + U(list_bytes[0]) + list_bytes[1] + U(v.u16(76)) * 16 + U(v.u16(78)) * 12 +
                     U(v.u32(84)) * 8;
        assets = v.u32(88);
        need(at <= v.size() && assets <= (v.size() - at) / record, "its asset table is truncated");
        assets_at = std::size_t(at);
    }
    std::size_t handle(std::size_t asset, unsigned set) const { return assets_at + asset * record + (set ? 40 : 32); }
};
// Entries of a STARPAK (offset to size), from the directory at its end.
std::map<U, U> stream_entries(Span data)
{
    const View v{data};
    need(v.size() >= stream_page + 8 && v.u32(0) == 0x6b505253 && v.u32(4) == 1, "a STARPAK has an unknown format");
    const U count = v.u64(v.size() - 8);
    need(count <= (v.size() - stream_page - 8) / 16, "a STARPAK directory is truncated");
    const U table = v.size() - 8 - count * 16;
    std::map<U, U> out;
    for (U i = 0; i < count; ++i)
    {
        const U at = v.u64(table + i * 16), bytes = v.u64(table + i * 16 + 8);
        need(at >= stream_page && !(at % stream_page) && bytes && !(bytes % stream_page) && at <= table &&
                 bytes <= table - at && out.emplace(at, bytes).second,
             "a STARPAK entry is invalid");
    }
    U end = stream_page;
    for (const auto &[at, bytes] : out)
    {
        need(at >= end, "STARPAK entries overlap");
        end = at + bytes;
    }
    return out;
}
// Tells most unequal entries apart from their first page; equality is always decided by comparing all bytes.
U page_key(const std::uint8_t *data)
{
    U key = 14695981039346656037ull;
    for (std::size_t i = 0; i < stream_page; i += 8)
    {
        U word;
        std::memcpy(&word, data + i, 8);
        key = (key ^ word) * 1099511628211ull;
        key ^= key >> 29;
    }
    return key;
}
map::ParallelOptions parallel(const std::atomic_bool *cancel)
{
    map::ParallelOptions out;
    out.cancel = cancel;
    return out;
}
void stop_if(const std::atomic_bool *cancel)
{
    need(!cancel || !*cancel, "Cancelled");
}
// Names of the packages an executable asks for by name ("<name>.rpak"), where the extension starts in [from, to).
void package_names(Span image, std::size_t from, std::size_t to, std::set<std::string> &out)
{
    constexpr std::string_view extension = ".rpak";
    const std::string_view text(reinterpret_cast<const char *>(image.data()), image.size());
    const auto name_byte = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    const auto reach = text.substr(0, std::min(text.size(), to + extension.size() - 1));
    for (auto at = reach.find(extension, from); at != reach.npos; at = reach.find(extension, at + extension.size()))
    {
        auto first = at;
        while (first && name_byte(text[first - 1]))
            --first;
        const auto end = at + extension.size();
        if (first < at && end < text.size() && !text[end])
            out.emplace(text.substr(first, end - first));
    }
}
// Stream paths a package declares, {mandatory, optional}. The lists stand at the start of a package, so nothing behind
// them is read or unpacked.
std::array<std::vector<std::string>, 2> declared_streams(const fs::path &package)
{
    Bytes head(Tables::header);
    std::ifstream in(package, std::ios::binary);
    in.read(reinterpret_cast<char *>(head.data()), std::streamsize(head.size()));
    const View v{head};
    if (!in || v.u32(0) != 0x6b615052 || v.u16(4) != 8 || !(v.u16(72) || v.u16(74)))
        return {};
    if (const auto lists = rpak_stream_lists(package))
        return {stream_paths((*lists)[0]), stream_paths((*lists)[1])};
    const auto opened = open_rpak_metadata(package);
    return {opened.streaming_paths, opened.optional_streaming_paths};
}
} // namespace

std::string stream_path_text(std::string_view declared)
{
    std::string out(declared);
    std::replace(out.begin(), out.end(), '\\', '/');
    return lower(out);
}

GameStreams::GameStreams(const fs::path &root) : root_(root)
{
    constexpr std::size_t piece = std::size_t(1) << 20;
    std::vector<StoragePtr> programs;
    std::vector<std::pair<std::size_t, std::size_t>> pieces; // program, where the piece starts
    for (const auto &entry : fs::directory_iterator(root))
        if (entry.is_regular_file() && lower(path_text(entry.path().extension())) == ".exe")
        {
            programs.push_back(file_view(entry.path()));
            for (std::size_t at = 0; at < programs.back()->size(); at += piece)
                pieces.push_back({programs.size() - 1, at});
        }
    std::vector<std::set<std::string>> found(pieces.size());
    map::map_parallel_for(pieces.size(), {}, [&](std::size_t i) {
        const auto [program, at] = pieces[i];
        package_names(programs[program]->span(), at, at + piece, found[i]);
    });
    std::set<std::string> names;
    for (auto &part : found)
        names.merge(part);
    std::vector<fs::path> packages;
    for (const auto &name : names)
    {
        std::error_code ec;
        if (const auto package = root / L"paks" / L"Win64" / path_utf8(name); fs::is_regular_file(package, ec))
            packages.push_back(package);
    }
    load_trace("streams: game packages named");
    std::vector<std::array<std::vector<std::string>, 2>> declared_by(packages.size());
    map::map_parallel_for(packages.size(), {}, [&](std::size_t i) { declared_by[i] = declared_streams(packages[i]); });
    for (const auto &sets : declared_by)
        for (const bool optional : {false, true})
            for (const auto &declared : sets[optional])
            {
                const auto file = root / checked_relative(declared);
                std::error_code ec;
                if (find(declared, optional) || !fs::is_regular_file(file, ec))
                    continue;
                auto view = map_file_storage(file);
                if (!view)
                    continue; // these files are far too large to read as a whole
                Entries entries;
                for (const auto &[at, bytes] : stream_entries(view->span()))
                    entries.by_size[bytes].push_back(at);
                files_.push_back({declared, file, optional, view->size()});
                entries.view = std::move(view);
                entries_.push_back(std::move(entries));
            }
}
const GameStreamFile *GameStreams::find(std::string_view declared, bool optional) const
{
    const auto wanted = stream_path_text(declared);
    for (const auto &file : files_)
        if (file.optional == optional && stream_path_text(file.declared) == wanted)
            return &file;
    return nullptr;
}
std::vector<std::vector<GameStreams::Place>> GameStreams::locate(std::span<const Span> ranges, bool optional,
                                                                const std::atomic_bool *cancel) const
{
    std::vector<std::vector<Place>> out(ranges.size());
    std::set<U> sizes;
    for (const auto range : ranges)
        sizes.insert(range.size());
    std::lock_guard lock(mutex_);
    for (std::size_t f = 0; f < files_.size(); ++f)
    {
        if (files_[f].optional != optional)
            continue;
        auto &entries = entries_[f];
        const auto *data = entries.view->data();
        std::vector<U> unread;
        for (const auto size : sizes)
            if (const auto found = entries.by_size.find(size); found != entries.by_size.end())
                for (const auto at : found->second)
                    if (!entries.keys.contains(at))
                        unread.push_back(at);
        std::vector<U> keys(unread.size());
        map::map_parallel_for(unread.size(), parallel(cancel),
                              [&](std::size_t i) { keys[i] = page_key(data + unread[i]); });
        stop_if(cancel);
        for (std::size_t i = 0; i < unread.size(); ++i)
            entries.keys.emplace(unread[i], keys[i]);
        map::map_parallel_for(ranges.size(), parallel(cancel), [&](std::size_t i) {
            const auto found = entries.by_size.find(ranges[i].size());
            if (found == entries.by_size.end())
                return;
            const auto key = page_key(ranges[i].data());
            for (const auto at : found->second)
                if (entries.keys.at(at) == key && !std::memcmp(data + at, ranges[i].data(), ranges[i].size()))
                {
                    out[i].push_back({f, at});
                    return;
                }
        });
        stop_if(cancel);
    }
    return out;
}
std::shared_ptr<const GameStreams> game_streams(const fs::path &root)
{
    static std::mutex mutex;
    static std::map<fs::path, std::weak_ptr<const GameStreams>> known;
    std::error_code ec;
    const auto folder = fs::weakly_canonical(root, ec);
    if (ec || root.empty() || !game_root(folder))
        return {};
    std::lock_guard lock(mutex);
    auto &held = known[folder];
    if (auto game = held.lock())
        return game;
    auto game = std::make_shared<const GameStreams>(folder);
    if (game->files().empty())
        return {};
    held = game;
    return game;
}
std::shared_ptr<const GameStreams> game_streams_for(std::span<const fs::path> files)
{
    for (const auto &file : files)
        for (auto folder = fs::absolute(file).parent_path();; folder = folder.parent_path())
        {
            if (auto game = game_streams(folder))
                return game;
            if (folder == folder.parent_path())
                break;
        }
    return game_streams(map::environment_game_folder());
}

StreamDedupReport deduplicate_streams(std::span<Bytes *const> packages, std::span<StreamBank> banks,
                                      const GameStreams *game, const std::atomic_bool *cancel)
{
    StreamDedupReport report;
    for (auto &bank : banks)
    {
        report.bytes_before += bank.data.size();
        bank.kept.clear();
        bank.changed = false;
    }
    report.bytes_after = report.bytes_before;
    constexpr std::size_t foreign = SIZE_MAX;
    struct Reference
    {
        std::size_t asset{}, slot{}, bank{};
        U offset{};
    };
    struct Set // 1 stream path list of 1 package
    {
        std::vector<std::string> paths;
        std::vector<std::size_t> banks; // by path; foreign: a STARPAK that is not ours to change
        std::vector<Reference> references;
        std::set<std::size_t> game; // chosen game files
    };
    try
    {
        std::vector<std::map<U, U>> entries;
        for (const auto &bank : banks)
            entries.push_back(stream_entries(bank.data));
        std::vector<int> bank_set(banks.size(), -1);
        std::vector<Tables> tables;
        std::vector<std::array<Set, 2>> sets(packages.size());
        for (std::size_t p = 0; p < packages.size(); ++p)
        {
            const View v{*packages[p]};
            const auto &t = tables.emplace_back(v);
            for (unsigned s = 0; s < 2; ++s)
            {
                auto &set = sets[p][s];
                set.paths = stream_paths(
                    Span{*packages[p]}.subspan(Tables::header + (s ? t.list_bytes[0] : 0), t.list_bytes[s]));
                for (const auto &path : set.paths)
                {
                    const auto leaf = stream_path_text(path_text(checked_relative(path).filename()));
                    std::size_t bank = 0;
                    while (bank < banks.size() && stream_path_text(banks[bank].leaf) != leaf)
                        ++bank;
                    if (bank == banks.size())
                        bank = foreign;
                    else
                    {
                        need(bank_set[bank] < 0 || bank_set[bank] == int(s),
                             "a STARPAK is used as mandatory and as optional data");
                        bank_set[bank] = int(s);
                    }
                    set.banks.push_back(bank);
                }
                for (std::size_t a = 0; a < t.assets; ++a)
                {
                    const U handle = v.u64(t.handle(a, s));
                    if (handle == no_stream || handle < stream_page)
                        continue;
                    const Reference use{a, std::size_t(handle % stream_page), 0, handle - handle % stream_page};
                    need(use.slot < set.paths.size(), "an asset names an unknown STARPAK");
                    const auto bank = set.banks[use.slot];
                    need(bank == foreign || entries[bank].contains(use.offset), "an asset names an unknown entry");
                    set.references.push_back({a, use.slot, bank, use.offset});
                }
            }
        }
        for (const auto set : bank_set)
            need(set >= 0, "a STARPAK is not used by the packages");

        // Entries the game already stores.
        using Entry = std::pair<std::size_t, U>; // bank, offset
        std::map<Entry, std::vector<GameStreams::Place>> places;
        if (game)
            for (unsigned s = 0; s < 2; ++s)
            {
                std::set<Entry> used;
                for (const auto &pair : sets)
                    for (const auto &use : pair[s].references)
                        if (use.bank != foreign)
                            used.insert({use.bank, use.offset});
                std::vector<Span> ranges;
                for (const auto &[bank, at] : used)
                    ranges.push_back(banks[bank].data.subspan(std::size_t(at), std::size_t(entries[bank].at(at))));
                auto found = game->locate(ranges, s == 1, cancel);
                std::size_t i = 0;
                for (const auto &entry : used)
                    places.emplace(entry, std::move(found[i++]));
            }
        const auto place = [&](const Set &set, const Reference &use) -> const GameStreams::Place * {
            if (const auto found = places.find({use.bank, use.offset}); found != places.end())
                for (const auto &at : found->second)
                    if (set.game.contains(at.file))
                        return &at;
            return nullptr;
        };
        // Path list of a set after deduplication: what it needs, in the order it had, then the game's files.
        const auto new_paths = [&](const Set &set) {
            std::set<std::size_t> own;
            for (const auto &use : set.references)
                if (use.bank != foreign && !place(set, use))
                    own.insert(use.bank);
            std::vector<std::string> out;
            for (std::size_t i = 0; i < set.paths.size(); ++i)
                if (set.banks[i] == foreign || own.contains(set.banks[i]))
                    out.push_back(set.paths[i]);
            for (const auto file : set.game)
            {
                const auto &declared = game->files()[file].declared;
                if (std::none_of(out.begin(), out.end(), [&](const auto &path) {
                        return stream_path_text(path) == stream_path_text(declared);
                    }))
                    out.push_back(declared);
            }
            return out;
        };
        for (auto &pair : sets)
            for (auto &set : pair)
            {
                // The file that saves most first, while the engine has a file handle for it.
                std::map<std::size_t, U> saved;
                std::set<Entry> counted;
                for (const auto &use : set.references)
                    if (use.bank != foreign && counted.insert({use.bank, use.offset}).second)
                        if (const auto found = places.find({use.bank, use.offset}); found != places.end())
                            for (const auto &at : found->second)
                                saved[at.file] += entries[use.bank].at(use.offset);
                std::vector<std::pair<U, std::size_t>> order;
                for (const auto &[file, bytes] : saved)
                    order.push_back({bytes, file});
                std::sort(order.rbegin(), order.rend());
                for (const auto &[bytes, file] : order)
                {
                    set.game.insert(file);
                    // A STARPAK of the package that has to stay and is declared like the game's own hides that one.
                    bool hidden = false;
                    for (const auto &use : set.references)
                        hidden |= use.bank != foreign && !place(set, use) &&
                                  stream_path_text(set.paths[use.slot]) ==
                                      stream_path_text(game->files()[file].declared);
                    if (hidden || new_paths(set).size() > std::max(engine_slots, set.paths.size()))
                        set.game.erase(file);
                }
            }

        // Equal entries within 1 STARPAK. Only entries of the same size are compared.
        std::vector<std::map<U, U>> moved(banks.size()); // old to new offset
        std::vector<std::set<U>> kept(banks.size());
        for (const auto &pair : sets)
            for (const auto &set : pair)
                for (const auto &use : set.references)
                    if (use.bank != foreign && !place(set, use))
                        kept[use.bank].insert(use.offset);
        for (std::size_t b = 0; b < banks.size(); ++b)
        {
            auto &bank = banks[b];
            const auto range = [&](U at) { return bank.data.subspan(std::size_t(at), std::size_t(entries[b].at(at))); };
            std::map<U, std::vector<U>> same_size;
            for (const auto at : kept[b])
                same_size[entries[b].at(at)].push_back(at);
            std::vector<U> compared;
            for (const auto &[bytes, group] : same_size)
                if (group.size() > 1)
                    compared.insert(compared.end(), group.begin(), group.end());
            std::vector<U> keys(compared.size());
            map::map_parallel_for(compared.size(), parallel(cancel),
                                  [&](std::size_t i) { keys[i] = page_key(range(compared[i]).data()); });
            stop_if(cancel);
            std::map<std::pair<U, U>, std::vector<U>> alike; // size and key to the entries, in file order
            for (std::size_t i = 0; i < compared.size(); ++i)
                alike[{range(compared[i]).size(), keys[i]}].push_back(compared[i]);
            std::vector<const std::vector<U> *> groups;
            for (const auto &[key, group] : alike)
                if (group.size() > 1)
                    groups.push_back(&group);
            std::vector<std::vector<std::pair<U, U>>> twins(groups.size()); // copy, first
            map::map_parallel_for(groups.size(), parallel(cancel), [&](std::size_t g) {
                std::vector<U> first;
                for (const auto entry : *groups[g])
                {
                    const auto data = range(entry);
                    const auto twin = std::find_if(first.begin(), first.end(), [&](U at) {
                        return !std::memcmp(range(at).data(), data.data(), data.size());
                    });
                    if (twin == first.end())
                        first.push_back(entry);
                    else
                        twins[g].push_back({entry, *twin});
                }
            });
            stop_if(cancel);
            std::map<U, U> copy_of;
            for (const auto &found : twins)
                copy_of.insert(found.begin(), found.end());
            U end = stream_page;
            for (const auto at : kept[b])
                if (!copy_of.contains(at))
                {
                    const U bytes = entries[b].at(at);
                    bank.kept.push_back({at, bytes});
                    moved[b].emplace(at, end);
                    end += bytes;
                }
            for (const auto &[copy, first] : copy_of)
                moved[b].emplace(copy, moved[b].at(first));
            const U size = bank.kept.empty() ? 0 : end + bank.kept.size() * 16 + 8;
            // Dropped or shared entries always make the directory shorter.
            bank.changed = bank.kept.size() != entries[b].size();
            if (bank.changed)
                report.bytes_after -= bank.data.size() - size;
            report.changed |= bank.changed;
        }
        if (!report.changed)
            return report;

        // All packages are built before the first one is replaced.
        std::vector<Bytes> images;
        std::set<std::size_t> used_files;
        for (std::size_t p = 0; p < packages.size(); ++p)
        {
            const Span source{*packages[p]};
            const auto &t = tables[p];
            std::array<Bytes, 2> lists;
            // Everything behind the lists is copied once, straight into the new image. The handles that change are
            // noted here (where in those bytes, new value) and written into the image.
            const Span records = source.subspan(Tables::header + t.list_bytes[0] + t.list_bytes[1]);
            std::vector<std::pair<std::size_t, U>> handles;
            for (unsigned s = 0; s < 2; ++s)
            {
                const auto &set = sets[p][s];
                const auto paths = new_paths(set);
                const auto slot = [&](std::string_view path) {
                    const auto wanted = stream_path_text(path);
                    for (std::size_t i = 0; i < paths.size(); ++i)
                        if (stream_path_text(paths[i]) == wanted)
                            return U(i);
                    throw Error("a stream path was lost");
                };
                for (const auto &path : paths)
                {
                    lists[s].insert(lists[s].end(), path.begin(), path.end());
                    lists[s].push_back(0);
                }
                for (const auto &use : set.references)
                {
                    U handle = 0;
                    if (use.bank == foreign)
                        handle = use.offset | slot(set.paths[use.slot]);
                    else if (const auto *at = place(set, use))
                    {
                        used_files.insert(at->file);
                        handle = at->offset | slot(game->files()[at->file].declared);
                    }
                    else
                        handle = moved[use.bank].at(use.offset) | slot(set.paths[use.slot]);
                    const std::size_t at = t.handle(use.asset, s) - (source.size() - records.size());
                    need(at <= records.size() && 8 <= records.size() - at, "an asset record lies outside the package");
                    handles.push_back({at, handle});
                }
            }
            // The tables behind the lists stay 8-byte aligned, as in the game's own packages.
            if (auto &last = lists[1].empty() ? lists[0] : lists[1]; !last.empty())
                last.resize(last.size() + (8 - (lists[0].size() + lists[1].size()) % 8) % 8);
            need(lists[0].size() <= path_limit && lists[1].size() <= path_limit, "a stream path list is too long");
            Bytes image(source.begin(), source.begin() + Tables::header);
            image.reserve(Tables::header + lists[0].size() + lists[1].size() + records.size());
            for (const Span part : {Span{lists[0]}, Span{lists[1]}, records})
                image.insert(image.end(), part.begin(), part.end());
            const std::size_t records_at = image.size() - records.size();
            for (const auto &[at, handle] : handles)
                put(image, records_at + at, handle, 8);
            put(image, 24, image.size(), 8);
            put(image, 48, image.size(), 8);
            put(image, 72, lists[0].size(), 2);
            put(image, 74, lists[1].size(), 2);
            images.push_back(std::move(image));
        }
        for (const auto file : used_files)
            report.game_files.push_back(game->files()[file]);
        for (std::size_t p = 0; p < packages.size(); ++p)
            *packages[p] = std::move(images[p]);
    }
    catch (const std::exception &e)
    {
        for (auto &bank : banks)
        {
            bank.kept.clear();
            bank.changed = false;
        }
        report.changed = false;
        report.bytes_after = report.bytes_before;
        report.game_files.clear();
        stop_if(cancel);
        report.notes.push_back(std::string("Streamed data was left as it is: ") + e.what());
    }
    return report;
}
namespace
{
Bytes stream_directory(const StreamBank &bank)
{
    Bytes out;
    U at = stream_page;
    for (const auto &range : bank.kept)
    {
        append(out, at);
        append(out, range.bytes);
        at += range.bytes;
    }
    append(out, bank.kept.size());
    return out;
}
}
void compact_stream_bank(Bytes &bytes, const StreamBank &bank)
{
    if (!bank.changed)
        return;
    if (bank.kept.empty())
    {
        Bytes{}.swap(bytes);
        return;
    }
    // Entries only move towards the start and are in file order, so none is overwritten before it has moved.
    std::size_t at = stream_page;
    for (const auto &range : bank.kept)
    {
        need(range.from >= at && range.from + range.bytes <= bytes.size(), "STARPAK entries are out of order");
        std::memmove(bytes.data() + at, bytes.data() + range.from, std::size_t(range.bytes));
        at += std::size_t(range.bytes);
    }
    const auto directory = stream_directory(bank);
    // The caller holds the image for the rest of its work: it gives back the room of the entries that left.
    bytes.resize(at + directory.size());
    std::copy(directory.begin(), directory.end(), bytes.begin() + std::ptrdiff_t(at));
    bytes.shrink_to_fit();
}
namespace
{
std::string leaf_text(std::string_view declared)
{
    const auto path = stream_path_text(declared);
    return path.substr(path.rfind('/') + 1);
}
// Writes the parts behind each other. Every piece has its place in the file, so they are read and written side by side.
void write_parts(const fs::path &path, std::span<const Span> parts, const std::atomic_bool *cancel)
{
    constexpr std::size_t piece = std::size_t(8) << 20;
    struct Run
    {
        Span bytes;
        U at;
    };
    std::vector<Run> runs; // what lies beside each other in memory is 1 run
    U size = 0;
    for (const auto part : parts)
    {
        if (!runs.empty() && runs.back().bytes.data() + runs.back().bytes.size() == part.data())
            runs.back().bytes = {runs.back().bytes.data(), runs.back().bytes.size() + part.size()};
        else if (!part.empty())
            runs.push_back({part, size});
        size += part.size();
    }
    std::vector<std::vector<Run>> jobs; // small runs together, large ones in pieces
    std::size_t room = 0;
    for (auto run : runs)
        while (!run.bytes.empty())
        {
            if (!room)
                jobs.emplace_back(), room = piece;
            const auto n = std::min(room, run.bytes.size());
            jobs.back().push_back({run.bytes.first(n), run.at});
            run = {run.bytes.subspan(n), run.at + n};
            room -= n;
        }
    constexpr auto failed = "Cannot write the new package files";
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    const HANDLE opened = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    need(opened != INVALID_HANDLE_VALUE, failed);
    const Handle file(opened, &CloseHandle);
    own_scratch(path);
    if (!size)
        return;
    // Written through a view: writes that make a file longer go 1 after the other, those into a view do not.
    const Handle room_of(CreateFileMappingW(opened, nullptr, PAGE_READWRITE, DWORD(size >> 32), DWORD(size), nullptr), &CloseHandle);
    need(bool(room_of), failed);
    const std::unique_ptr<void, decltype(&UnmapViewOfFile)> view(MapViewOfFile(room_of.get(), FILE_MAP_WRITE, 0, 0, 0),
                                                                 &UnmapViewOfFile);
    need(bool(view), failed);
    map::map_parallel_for(jobs.size(), parallel(cancel), [&](std::size_t i) {
        for (const auto &run : jobs[i])
            std::memcpy(static_cast<std::uint8_t *>(view.get()) + run.at, run.bytes.data(), run.bytes.size());
    });
    stop_if(cancel);
}
// New files beside the ones they replace. Until `replace` returns the old files can be put back, and are when anything
// fails; the staged and old files are removed in every case.
class FileSwap
{
  public:
    FileSwap() = default;
    FileSwap(const FileSwap &) = delete;
    FileSwap &operator=(const FileSwap &) = delete;
    ~FileSwap()
    {
        std::error_code ec;
        for (const auto &row : rows_)
            fs::remove(row.staged, ec);
    }
    // `parts` are the bytes of the new file, in order; without them the file is removed.
    void add(const fs::path &target, std::span<const Span> parts, const std::atomic_bool *cancel = nullptr)
    {
        rows_.push_back({target, beside(target, L".rut-new"), beside(target, L".rut-old"), !parts.empty()});
        if (!parts.empty())
            write_parts(rows_.back().staged, parts, cancel);
    }
    void replace()
    {
        std::size_t done = 0;
        try
        {
            for (; done < rows_.size(); ++done)
            {
                const auto &row = rows_[done];
                fs::rename(row.target, row.old);
                if (row.written)
                    try
                    {
                        publish_rename(row.staged, row.target);
                    }
                    catch (...)
                    {
                        std::error_code ec;
                        fs::rename(row.old, row.target, ec);
                        throw;
                    }
            }
        }
        catch (...)
        {
            std::error_code ec;
            while (done--)
            {
                fs::remove(rows_[done].target, ec);
                fs::rename(rows_[done].old, rows_[done].target, ec);
            }
            throw;
        }
        std::error_code ec;
        for (const auto &row : rows_)
            fs::remove(row.old, ec);
    }

  private:
    struct Row
    {
        fs::path target, staged, old;
        bool written{};
    };
    static fs::path beside(const fs::path &target, const wchar_t *ending)
    {
        auto out = target;
        out += ending;
        need(!fs::exists(out), "An earlier package replacement was interrupted; its .rut-new or .rut-old file is "
                               "still beside the package");
        return out;
    }
    std::vector<Row> rows_;
};
}
StreamDedupReport deduplicate_stream_files(std::span<const fs::path> packages, const std::atomic_bool *cancel)
{
    StreamDedupReport total;
    load_trace("streams: started");
    const auto game = game_streams_for(packages);
    load_trace("streams: game read");
    struct Item
    {
        fs::path path;
        std::set<fs::path> banks;
    };
    std::vector<Item> items;
    std::set<fs::path> given;
    for (const auto &path : packages)
        given.insert(fs::canonical(path));
    std::map<fs::path, std::map<std::string, std::string>> others; // folder: STARPAK leaf to a package not given
    for (const auto &path : given)
    {
        const auto folder = path.parent_path();
        Item item{path, {}};
        for (const auto &set : declared_streams(path))
            for (const auto &declared : set)
            {
                const auto file = folder / checked_relative(declared).filename();
                std::error_code ec;
                if (!fs::is_regular_file(file, ec))
                    continue;
                const auto bank = fs::canonical(file);
                if (game && std::any_of(game->files().begin(), game->files().end(), [&](const auto &row) {
                        return fs::equivalent(row.file, bank, ec);
                    }))
                    continue; // never the game's own file
                const auto [other, fresh] = others.try_emplace(folder);
                if (fresh)
                    for (const auto &entry : fs::directory_iterator(folder))
                        if (entry.is_regular_file() && lower(path_text(entry.path().extension())) == ".rpak" &&
                            !given.contains(fs::canonical(entry.path())))
                            for (const auto &names : declared_streams(entry.path()))
                                for (const auto &name : names)
                                    other->second.emplace(leaf_text(name), path_text(entry.path().filename()));
                if (const auto user = other->second.find(leaf_text(declared)); user != other->second.end())
                {
                    total.notes.push_back(path_text(file.filename()) + " was left as it is: " + user->second +
                                          " streams from it too");
                    continue;
                }
                item.banks.insert(bank);
            }
        if (!item.banks.empty())
            items.push_back(std::move(item));
    }
    // Packages that share a STARPAK are changed together.
    while (!items.empty())
    {
        std::vector<Item> group{std::move(items.back())};
        items.pop_back();
        auto files = group.front().banks;
        for (bool grew = true; grew;)
        {
            grew = false;
            for (auto it = items.begin(); it != items.end();)
                if (std::any_of(it->banks.begin(), it->banks.end(), [&](const auto &f) { return files.contains(f); }))
                {
                    files.insert(it->banks.begin(), it->banks.end());
                    group.push_back(std::move(*it));
                    it = items.erase(it);
                    grew = true;
                }
                else
                    ++it;
        }
        std::vector<Bytes> images(group.size());
        std::vector<Bytes *> pointers;
        map::map_parallel_for(group.size(), parallel(cancel), [&](std::size_t i) { images[i] = read_file(group[i].path); });
        stop_if(cancel);
        for (auto &image : images)
            pointers.push_back(&image);
        std::vector<StoragePtr> views;
        std::vector<StreamBank> banks;
        const std::vector<fs::path> bank_files(files.begin(), files.end());
        load_trace("streams: packages read");
        for (const auto &file : bank_files)
        {
            views.push_back(file_view(file));
            StreamBank bank;
            bank.leaf = path_text(file.filename());
            bank.data = views.back()->span();
            banks.push_back(std::move(bank));
        }
        auto report = deduplicate_streams(pointers, banks, game.get(), cancel);
        load_trace("streams: compared");
        total.bytes_before += report.bytes_before;
        total.bytes_after += report.bytes_after;
        for (auto &note : report.notes)
            total.notes.push_back(path_text(group.front().path.filename()) + ": " + note);
        if (!report.changed)
            continue;
        FileSwap swap;
        for (std::size_t i = 0; i < group.size(); ++i)
            swap.add(group[i].path, std::array{Span{images[i]}}, cancel);
        for (std::size_t b = 0; b < banks.size(); ++b)
        {
            const auto &bank = banks[b];
            if (!bank.changed)
                continue;
            std::vector<Span> parts;
            const auto directory = stream_directory(bank);
            if (!bank.kept.empty())
            {
                parts.push_back(bank.data.first(stream_page));
                for (const auto &range : bank.kept)
                    parts.push_back(bank.data.subspan(std::size_t(range.from), std::size_t(range.bytes)));
                parts.push_back(directory);
            }
            swap.add(bank_files[b], parts, cancel);
        }
        load_trace("streams: written");
        for (auto &bank : banks)
            bank.data = {};
        views.clear(); // a mapped file cannot be replaced
        swap.replace();
        load_trace("streams: replaced");
        total.changed = true;
        for (auto &file : report.game_files)
            if (std::none_of(total.game_files.begin(), total.game_files.end(),
                             [&](const auto &row) { return row.file == file.file; }))
                total.game_files.push_back(std::move(file));
    }
    return total;
}
int run_stream_dedup_cli(std::span<const std::string> args)
{
    std::vector<fs::path> packages;
    for (const auto &arg : args)
        packages.push_back(path_utf8(arg));
    need(!packages.empty(), "dedupe-streams requires at least one package");
    sweep_scratch(); // an interrupted run may have left its new files beside these packages
    const auto report = deduplicate_stream_files(packages);
    std::cout << "{\"passed\":true,\"changed\":" << (report.changed ? "true" : "false")
              << ",\"bytes_before\":" << report.bytes_before << ",\"bytes_after\":" << report.bytes_after
              << ",\"game_files\":[";
    for (std::size_t i = 0; i < report.game_files.size(); ++i)
        std::cout << (i ? "," : "") << json_string(report.game_files[i].declared);
    std::cout << "],\"notes\":[";
    for (std::size_t i = 0; i < report.notes.size(); ++i)
        std::cout << (i ? "," : "") << json_string(report.notes[i]);
    std::cout << "]}\n";
    return 0;
}
}
