#include "formats/native_blocks.hpp"
#include <algorithm>
#include <map>
#include <mutex>
#include <set>
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Pages
{
    const Package &p;
    View v;
    U segments = 0, pages = 0, relocations = 0, guids = 0, relocation_count = 0, guid_count = 0;
    explicit Pages(const Package &package) : p(package), v(p.view())
    {
        // Every RPAK version is normalized to the version 8 image when it is loaded (formats/rpak.cpp).
        v.require(0, 128);
        if (p.format != package_format::rpak || v.u32(0) != 0x6b615052 || v.u16(4) != 8 || v.u16(78) != p.segments.size())
            throw Error("Native blocks need a loaded RPAK");
        segments = 128 + U(v.u16(72)) + v.u16(74);
        pages = segments + U(v.u16(76)) * 16;
        relocations = pages + U(v.u16(78)) * 12;
        relocation_count = v.u32(84);
        guid_count = v.u32(92);
        guids = relocations + relocation_count * 8 + U(v.u32(88)) * 80;
        v.require(segments, guids + guid_count * 8 - segments);
    }
    U address(U at) const
    {
        const U page = v.u32(at), offset = v.u32(at + 4);
        if (page >= p.segments.size() || offset > p.segments[page].size)
            throw Error("Native block pointer is outside its page");
        return p.segments[page].file_offset + offset;
    }
    std::size_t page_of(U at) const
    {
        for (std::size_t i = 0; i < p.segments.size(); ++i)
            if (at >= p.segments[i].file_offset && at - p.segments[i].file_offset < p.segments[i].size)
                return i;
        throw Error("Native block address is outside the package pages");
    }
};
std::vector<U> read_relocations(const Package &p)
{
    const Pages t(p);
    std::vector<U> out(static_cast<std::size_t>(t.relocation_count));
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        out[i] = t.address(t.relocations + i * 8);
        t.v.require(out[i], 8);
    }
    std::sort(out.begin(), out.end());
    return out;
}
}
std::shared_ptr<const std::vector<U>> relocation_table(const Package &p)
{
    using Table = std::shared_ptr<const std::vector<U>>;
    // A test may still change these bytes.
    if (p.storage && p.storage->fixture())
        return std::make_shared<const std::vector<U>>(read_relocations(p));
    struct Entry
    {
        std::once_flag once;
        Table table;
    };
    // Sorted once for all assets read from a package. Entries go when their storage is released.
    using Key = std::weak_ptr<const ByteStorage>;
    static std::mutex mutex;
    static std::map<Key, std::shared_ptr<Entry>, std::owner_less<>> tables;
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard lock(mutex);
        auto it = tables.find(p.storage);
        if (it == tables.end())
        {
            std::erase_if(tables, [](const auto &row) { return row.first.expired(); });
            it = tables.emplace(Key(p.storage), std::make_shared<Entry>()).first;
        }
        entry = it->second;
    }
    std::call_once(entry->once, [&] { entry->table = std::make_shared<const std::vector<U>>(read_relocations(p)); });
    return entry->table;
}
NativeBlocks native_blocks(const Package &p, const Asset &a, std::span<const Range> extents)
{
    const Pages t(p);
    const auto &v = t.v;
    const U header = a.header.offset, header_end = header + a.header.size;
    if (!a.header.size)
        throw Error("Native blocks need an asset header");
    // Pointer locations in address order, and the addresses where some object starts: a slice runs to the next one.
    std::map<U, U> links;
    std::set<U> starts{header, header_end};
    for (const auto &page : p.segments)
        if (page.size)
            starts.insert({page.file_offset, page.file_offset + page.size});
    for (const auto &asset : p.assets)
        starts.insert({asset.header.offset, asset.header.offset + asset.header.size});
    for (U i = 0; i < t.relocation_count; ++i)
    {
        const U source = t.address(t.relocations + i * 8);
        v.require(source, 8);
        if (v.u64(source) == ~U(0))
            continue;
        const U target = t.address(source);
        links.emplace(source, target);
        starts.insert(target);
    }
    std::map<U, U> spans; // merged reachable ranges, start to end
    std::vector<std::pair<U, U>> pending;
    const auto reach = [&](U begin, U end) {
        if (begin >= end)
            return;
        const auto page = p.segments[t.page_of(begin)];
        if (end > page.file_offset + page.size)
            throw Error("Native block crosses its page");
        if (begin < header_end && end > header)
            throw Error("Native block data overlaps the asset header");
        auto at = spans.upper_bound(begin);
        if (at != spans.begin() && std::prev(at)->second >= begin && t.page_of(std::prev(at)->first) == t.page_of(begin))
            --at;
        if (at != spans.end() && at->first <= begin && at->second >= end)
            return;
        U low = begin, high = end;
        while (at != spans.end() && at->first <= high && t.page_of(at->first) == t.page_of(begin))
        {
            low = std::min(low, at->first);
            high = std::max(high, at->second);
            at = spans.erase(at);
        }
        spans.emplace(low, high);
        pending.push_back({low, high});
    };
    for (const auto &extent : extents)
        if (!(extent.offset >= header && extent.offset + extent.size <= header_end))
            reach(extent.offset, extent.offset + extent.size);
    pending.push_back({header, header_end});
    while (!pending.empty())
    {
        const auto [begin, end] = pending.back();
        pending.pop_back();
        for (auto link = links.lower_bound(begin); link != links.end() && link->first < end; ++link)
        {
            const U target = link->second;
            if (target >= header && target < header_end)
                continue;
            const auto next = starts.upper_bound(target);
            const auto &page = p.segments[v.u32(link->first)];
            if (target < page.file_offset + page.size)
                reach(target, next == starts.end() ? page.file_offset + page.size : *next);
        }
    }
    NativeBlocks out;
    const auto add = [&](U begin, U end) {
        const U page = t.pages + t.page_of(begin) * 12;
        out.blocks.push_back({{begin, end - begin}, v.u32(t.segments + U(v.u32(page)) * 16), v.u32(page + 4)});
    };
    add(header, header_end);
    std::map<U, std::size_t> index{{header, 0}};
    for (const auto &[begin, end] : spans)
    {
        index.emplace(begin, out.blocks.size());
        add(begin, end);
    }
    const auto locate = [&](U at, U size) -> std::pair<bool, std::size_t> {
        auto found = index.upper_bound(at);
        if (found == index.begin())
            return {};
        const auto &block = out.blocks[std::prev(found)->second].source;
        return {at - block.offset < block.size && size <= block.size - (at - block.offset), std::prev(found)->second};
    };
    for (const auto &[source, target] : links)
    {
        const auto from = locate(source, 8);
        if (!from.first)
            continue;
        const auto to = locate(target, 1);
        if (!to.first)
            throw Error("Native block pointer has no target data");
        out.links.push_back({from.second, to.second, source - out.blocks[from.second].source.offset,
                             target - out.blocks[to.second].source.offset});
    }
    for (U i = 0; i < t.guid_count; ++i)
    {
        const U source = t.address(t.guids + i * 8);
        if (const auto from = locate(source, 8); from.first)
            out.references.push_back({from.second, source - out.blocks[from.second].source.offset, v.u64(source)});
    }
    return out;
}
}
