#include "formats/parallel_open.hpp"
#include "foundation/demand_image.hpp"
#include "formats/asset_locator.hpp"
#include "formats/rpak_chain.hpp"
#include <bit>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <map>
#include <random>
#include <thread>

namespace rsr
{
namespace
{
void check(bool ok, std::string_view why)
{
    if (!ok)
        throw Error("RPak chain selftest: " + std::string(why));
}
template <class F> void rejects(F action, std::string_view why)
{
    bool failed = false;
    try
    {
        action();
    }
    catch (const std::exception &)
    {
        failed = true;
    }
    check(failed, why);
}
void put(Bytes &b, size_t at, uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = uint8_t(value >> (i * 8));
}
void write(const fs::path &path, const Bytes &b)
{
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
    out.flush();
    check(bool(out), "fixture write");
}
struct Temp
{
    fs::path base, path;
    Temp()
    {
        base = fs::weakly_canonical(fs::temp_directory_path());
        path =
            base / ("rsr-chain-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        check(path.parent_path() == base && fs::create_directory(path), "exclusive temporary test directory");
    }
    ~Temp()
    {
        std::error_code ec;
        if (path.parent_path() == base && path.filename().wstring().starts_with(L"rsr-chain-tests-"))
            fs::remove_all(path, ec);
    }
};
struct Bits
{
    Bytes bytes = Bytes(3, 0);
    size_t bit = 24;
    void append(uint64_t value, unsigned n)
    {
        for (unsigned i = 0; i < n; ++i)
        {
            if (bit / 8 == bytes.size())
                bytes.push_back(0);
            bytes[bit / 8] |= uint8_t(((value >> i) & 1) << (bit % 8));
            ++bit;
        }
    }
};
unsigned reverse(unsigned value, unsigned n)
{
    unsigned result = 0;
    for (unsigned i = 0; i < n; ++i)
    {
        result = (result << 1) | (value & 1);
        value >>= 1;
    }
    return result;
}
Bytes program(size_t metadata, size_t page)
{
    Bytes tables;
    for (unsigned i = 0; i < 8; ++i)
        tables.push_back(uint8_t(((i % 7) << 3) | 2));
    for (unsigned i = 0; i < 32; ++i)
        tables.push_back(uint8_t((i << 3) | 4));
    Bits bits;
    for (const auto [command, n] : std::vector<std::pair<unsigned, size_t>>{{1, metadata}, {0, page}})
    {
        bits.append(reverse(command, 3), 3);
        const auto e = unsigned(std::bit_width(n) - 1);
        bits.append(reverse(e, 5), 5);
        bits.append(n - (size_t(1) << e), e);
    }
    bits.bytes.resize(bits.bytes.size() + 8, 0);
    put(bits.bytes, 0, bits.bytes.size(), 3);
    tables.insert(tables.end(), bits.bytes.begin(), bits.bytes.end());
    return tables;
}
std::pair<Bytes, Bytes> fixture(bool streams = false)
{
    const std::string names = streams ? std::string("a.starpak\0b.starpak\0c.starpak\0", 30) : "";
    const auto metadata = names.size() + 108;
    Bytes base(128 + metadata + 64, 0);
    put(base, 0, 0x6b615052);
    put(base, 4, 8, 2);
    put(base, 16, 0x111, 8);
    put(base, 24, base.size(), 8);
    put(base, 48, base.size(), 8);
    put(base, 72, streams ? 20 : 0, 2);
    put(base, 74, streams ? 10 : 0, 2);
    put(base, 76, 1, 2);
    put(base, 78, 1, 2);
    put(base, 88, 1);
    std::copy(names.begin(), names.end(), base.begin() + 128);
    const auto seg = 128 + names.size();
    put(base, seg, 1);
    put(base, seg + 4, 8);
    put(base, seg + 8, 64, 8);
    put(base, seg + 20, 8);
    put(base, seg + 24, 64);
    const auto a = seg + 28;
    put(base, a, 0xabc, 8);
    put(base, a + 24, UINT32_MAX);
    put(base, a + 32, streams ? 4097 : UINT64_MAX, 8);
    put(base, a + 40, streams ? 4096 : UINT64_MAX, 8);
    put(base, a + 48, 1, 2);
    put(base, a + 50, 1, 2);
    put(base, a + 68, 8);
    put(base, a + 72, 1);
    put(base, a + 76, 0x74736574);
    std::fill(base.end() - 64, base.end(), uint8_t(0x5a));
    const auto patch = program(metadata, 64);
    Bytes top(base.begin(), base.begin() + 128);
    put(top, 80, 1, 2);
    put(top, 16, 0x222, 8);
    top.resize(154);
    put(top, 128, patch.size());
    put(top, 132, 1);
    put(top, 136, base.size(), 8);
    put(top, 144, base.size(), 8);
    put(top, 152, 0, 2);
    top.insert(top.end(), base.begin() + 128, base.end() - 64);
    top.insert(top.end(), patch.begin(), patch.end());
    put(top, 24, top.size(), 8);
    put(top, 48, top.size(), 8);
    return {base, top};
}
Bytes encoded_literal(const Bytes &raw)
{
    const auto total = raw.size(), length = total - 128;
    constexpr unsigned bases[]{74, 106, 138, 170, 202, 234, 266, 298, 330, 362, 394, 426, 938, 1450};
    constexpr unsigned widths[]{5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 9, 9, 13};
    unsigned index = 0;
    for (; index < 14; ++index)
        if (length >= 17 + bases[index] && length - (17 + bases[index]) < (size_t(1) << widths[index]))
            break;
    check(index < 14, "literal fixture length");
    uint64_t control = 0;
    unsigned used = 0;
    const auto add = [&](uint64_t value, unsigned n) {
        check(used + n <= 64, "literal fixture control size");
        control |= value << used;
        used += n;
    };
    const auto e = unsigned(std::bit_width(total) - 1);
    add(e, 6);
    add(total - (size_t(1) << e), e);
    add(22, 6);
    add(22, 6);
    add(0, 1);
    add(5, 4);
    add(0, 3);
    add(index, 4);
    add(length - 17 - bases[index], widths[index]);
    Bytes result(total + 14, 0);
    std::copy_n(raw.begin(), 128, result.begin());
    put(result, 6, 0x100, 2);
    put(result, 24, result.size(), 8);
    put(result, 128, control, 8);
    put(result, 139, result.size(), 3);
    std::copy(raw.begin() + 128, raw.end(), result.begin() + 142);
    return result;
}
// A normalized package with 1 asset on its first page and the given pages of data.
Bytes package(const std::vector<Bytes> &pages, uint64_t created)
{
    Bytes b(128 + 16 + 12 * pages.size() + 80, 0);
    put(b, 0, 0x6b615052);
    put(b, 4, 8, 2);
    put(b, 16, created, 8);
    put(b, 76, 1, 2);
    put(b, 78, pages.size(), 2);
    put(b, 88, 1);
    size_t size = 0;
    for (size_t i = 0; i < pages.size(); ++i)
    {
        size = (size + 7) / 8 * 8 + pages[i].size();
        put(b, 144 + 12 * i + 4, 8);
        put(b, 144 + 12 * i + 8, pages[i].size());
    }
    put(b, 128, 1);
    put(b, 132, 8);
    put(b, 136, size, 8);
    const auto a = 144 + 12 * pages.size();
    put(b, a, 0xabc, 8);
    put(b, a + 24, UINT32_MAX);
    put(b, a + 32, UINT64_MAX, 8);
    put(b, a + 40, UINT64_MAX, 8);
    put(b, a + 48, pages.size(), 2);
    put(b, a + 50, 1, 2);
    put(b, a + 68, 8);
    put(b, a + 72, 1);
    put(b, a + 76, 0x74736574);
    for (const auto &page : pages)
        b.insert(b.end(), page.begin(), page.end());
    put(b, 24, b.size(), 8);
    put(b, 48, b.size(), 8);
    return b;
}
// Patch after patch on 1 package: each file gives back the whole package and holds only what is new.
void test_next_patch(const fs::path &folder, unsigned version)
{
    fs::create_directory(folder);
    std::mt19937 random(version);
    const auto noise = [&](size_t count) {
        Bytes bytes(count);
        for (auto &byte : bytes)
            byte = uint8_t(random());
        return bytes;
    };
    std::vector<Bytes> pages{noise(40000), noise(70000), noise(5), noise(30000)};
    RpakChain first;
    first.image = package(pages, 1);
    ChainInputIdentity identity;
    identity.source_header[4] = uint8_t(version);
    first.inputs.push_back(identity);
    auto latest = folder / "chain.rpak";
    write(latest, serialize_flattened_rpak_chain(first));
    std::map<fs::path, Bytes> before{{latest, read_file(latest)}};
    size_t added = 0; // with all patches so far
    for (unsigned number = 1; number <= 24; ++number)
    {
        const auto base = open_rpak_family(latest);
        auto &page = pages[random() % pages.size()];
        switch (number % 6)
        {
        case 0: // a page that was not there
            pages.push_back(noise(900));
            added += 900;
            break;
        case 1: // data taken out of the middle
            page.erase(page.begin() + page.size() / 16 * 8, page.begin() + page.size() / 8 * 8);
            break;
        case 2: // and put in
        {
            const auto fresh = noise(800);
            added += 800;
            page.insert(page.begin() + page.size() / 16 * 8, fresh.begin(), fresh.end());
            break;
        }
        case 3: // a page that is empty now
            pages[2].clear();
            break;
        case 4: // nothing
            break;
        default:
            for (unsigned i = 0; i < 40 && page.size() > 8; ++i, added += 8)
                put(page, random() % (page.size() / 8) * 8, random(), 8);
        }
        const auto image = package(pages, number + 1);
        const auto next = next_rpak_patch(base, image);
        check(next.number == number && next.name == std::format("chain({:02}).rpak", number), "patch file name");
        check(View{next.file}.u16(4) == version, "patch file version");
        // The first file is never written again; what earlier patches brought may be, where the game reads it too late.
        check(next.written <= added + number * 64, std::format("patch {} holds {} bytes for {} new ones", number, next.written, added));
        latest = folder / next.name;
        write(latest, next.file);
        for (const auto &[path, bytes] : before)
            check(read_file(path) == bytes, "a file of the chain was changed");
        before.emplace(latest, next.file);
        const auto read = open_rpak_family(latest);
        check(read.image == image, "the patch file does not give the package back");
        check(read.inputs.size() <= 8, "more files than the game opens");
        rejects([&] { next_rpak_patch(base, image); }, "a patch beside a newer one");
    }
}
}
// The index of Titanfall 2 read its packages 7 times over, on 1 core, while the games left less memory free than the
// reserve. Each file is read once, for its own table and for all patches of its family, whatever is free.
void test_family_read_once(const fs::path &folder, std::vector<fs::path> roots)
{
    const auto paks = folder / "paks";
    fs::create_directories(paks);
    auto [base, top] = fixture();
    base = encoded_literal(base); // packed, or its own table would be read from a mapping
    put(top, 136, base.size(), 8);
    std::uint64_t stored = 0;
    for (const std::string family : {"one", "two", "three"})
    {
        write(paks / (family + ".rpak"), base);
        write(paks / (family + "(01).rpak"), top);
    }
    roots.push_back(paks);
    std::size_t files = 0;
    for (const auto &root : roots)
        for (const auto &entry : fs::directory_iterator(root))
        {
            stored += entry.file_size();
            ++files;
        }
    static constexpr auto reserve_name = "RESOURCE_UNIVERSAL_RAM_RESERVE_MIB";
    struct Reserve
    {
        std::string before;
        Reserve()
        {
            if (const auto value = std::getenv(reserve_name))
                before = value;
        }
        ~Reserve()
        {
            _putenv_s(reserve_name, before.c_str());
        }
    } reserve;
    for (const auto *mib : {"1", "1000000000"}) // nearly all of the memory for jobs, and nothing
    {
        _putenv_s(reserve_name, mib);
        LocatorScanOptions options;
        options.kept_tables = folder / (std::string("kept") + mib);
        fs::create_directories(options.kept_tables);
        const auto before = package_bytes_read();
        AssetLocator locator(folder / (std::string(mib) + ".cache"));
        const auto progress = locator.scan(roots, options);
        const auto bytes = package_bytes_read() - before;
        check(progress.indexed == files && progress.errors.empty(), "a package family is not indexed whole");
        check(bytes == stored, std::format("the packages were read {} times over, {} of {} bytes, reserve {} MiB",
                                           double(bytes) / double(stored), bytes, stored, mib)
                                   .c_str());
        check(progress.resident == 0, "the scan keeps memory reserved after its last package");
        check(locator.find_guid(0xabc).candidates.size() >= 6, "an asset of a package family is missing in the index");
    }
}
// Only the memory that is free holds packages back: a fixed 1 GiB let 2 of half that size run at once on any PC.
void test_open_side_by_side()
{
    const auto most = [](std::size_t count, std::uint64_t cost) {
        std::atomic_size_t now{0}, top{0};
        parallel_for_budgeted(count, [&](std::size_t) { return cost; }, parallel_package_budget, [&](std::size_t) {
            top = std::max(top.load(), ++now);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (top < count && std::chrono::steady_clock::now() < end && cost < (1ull << 33))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            --now;
        });
        return top.load();
    };
    const auto free = available_physical_memory();
    const std::size_t count = std::min<std::uint64_t>({map::map_available_cpus(), 8, free / (1ull << 31)});
    if (count > 2)
        check(most(count, 1ull << 29) == count, "packages wait for each other although memory is free");
    check(most(4, UINT64_MAX / 8) == 1, "packages larger than the free memory are open at once");
}
void test_rpak_chain()
{
    test_open_side_by_side();
    {
        Temp chains;
        test_next_patch(chains.path / "8", 8);
        test_next_patch(chains.path / "7", 7);
        test_family_read_once(chains.path, {chains.path / "8", chains.path / "7"});
    }
    Temp temp;
    const auto base_path = temp.path / "chain.rpak", top_path = temp.path / "chain(01).rpak";
    const auto [base, top] = fixture();
    write(base_path, base);
    write(top_path, top);
    auto chain = reconstruct_rpak_chain(top_path);
    auto expected = base;
    put(expected, 16, 0x222, 8);
    check(chain.image == expected && chain.inputs.size() == 2 && chain.inputs[0].path == fs::canonical(top_path) &&
              chain.inputs[1].path == fs::canonical(base_path),
          "in-memory reconstruction/dependency order");
    check(chain.operations == 2 && chain.inputs[0].source_header[80] == 1,
          "command accounting/source header retention");
    {
        // 612 patches of Titanfall 2 were built whole, 46 GB, to list their tables.
        PackageListScope lists;
        auto listed = reconstruct_rpak_chain(top_path, {}, false);
        check(listed.image.empty() && listed.listed, "who lists a patch does not build its image");
        check(std::ranges::equal(chain_storage(listed)->span(), expected), "a listed patch reads like the whole one");
        const Bytes one(1000 * 1000, 1), two(3000 * 1000, 2);
        const DemandImage parts(one.size() + two.size(), {{0, one.data(), one.size()}, {one.size(), two.data(), two.size()}}, {});
        const auto all = parts.span();
        const DemandImage inner(1000, {{0, all.data() + one.size() - 500, 1000}}, {});
        std::uint8_t few[2]{};
        ImageReader(inner.span()).copy(499, few, 2);
        check(few[0] == 1 && few[1] == 2 && !inner.filled_bytes() && !parts.filled_bytes(),
              "the check of the pointers makes no part, also of an image made from another");
        check(parts.filled_bytes() == 0 && all[one.size()] == 2 && parts.filled_bytes() == DemandImage::part,
              "only the part that is read is made");
        std::atomic_size_t wrong = 0;
        parallel_for_budgeted(64, {}, parallel_package_budget, [&](std::size_t) {
            for (std::size_t i = 0; i < all.size(); i += 4096)
                wrong += all[i] != (i < one.size() ? 1 : 2);
        });
        check(!wrong && parts.filled_bytes() == all.size(), "every thread reads complete parts, and each is made once");
    }
    const auto saved = save_flattened_rpak_chain(chain, temp.path / "output");
    check(read_file(saved) == expected && read_file(base_path) == base && read_file(top_path) == top,
          "fresh publication/source preservation");
    auto changed = base;
    changed.back() ^= 1;
    write(base_path, changed);
    rejects([&] { save_flattened_rpak_chain(chain, temp.path / "changed"); }, "changed source accepted");
    check(!fs::exists(temp.path / "changed"), "changed source published artifacts");
    write(base_path, base);
    {
        // A patch beside another version of its file: its own table is still there to list.
        auto newer = base;
        newer.resize(newer.size() + 8);
        put(newer, 24, newer.size(), 8);
        put(newer, 48, newer.size(), 8);
        write(base_path, newer);
        std::string cause;
        try
        {
            (void)reconstruct_rpak_chain(top_path);
        }
        catch (const ChainMismatch &error)
        {
            cause = error.what();
        }
        check(cause.find("chain.rpak") != cause.npos && cause.find(std::to_string(base.size())) != cause.npos &&
                  cause.find(std::to_string(newer.size())) != cause.npos,
              "a patch for another file says which and the sizes");
        const auto table = open_patch_table(top_path, cause);
        check(table.assets.size() == 1 && table.assets[0].guid == 0xabc && table.assets[0].type == "test" &&
                  table.assets[0].version == 1 && !table.assets[0].native_export && table.assets[0].blocker == cause &&
                  table.storage_encoding == patch_table_only,
              "the table of a patch for another file");
        write(base_path, base);
    }
    chain.image.back() ^= 1;
    rejects([&] { save_flattened_rpak_chain(chain, temp.path / "image-change"); },
            "modified reconstructed image accepted");
    {
        // A family's files are held while 1 of its packages is still to be read, and not after the last.
        const std::vector<fs::path> packages{base_path, temp.path / "other.rpak", top_path};
        check(package_memory_cost(base_path) == base.size(), "a plain package holds its own size");
        const std::vector<fs::path> several{"a/common.rpak",   "a/common(02).rpak", "a/common(11).rpak", "a/common(9).rpak",
                                            "b/common.rpak",   "a/Common_mp.rpak",  "a/common_mp(03).rpak",
                                            "a/name (x).rpak", "a/name.rpak"};
        check(newest_patches(several) == std::vector<fs::path>{"a/common(11).rpak", "b/common.rpak", "a/common_mp(03).rpak",
                                                              "a/name (x).rpak", "a/name.rpak"},
              "only the newest patch of each package is opened");
        check(package_memory_cost(top_path) == (base.size() + top.size()) * 2, "a patch holds its whole family");
        ChainDecodeCache family(1024 * 1024, packages);
        ChainDecodeScope family_scope(family);
        check(family.reading_order() == std::vector<std::size_t>{0, 2, 1}, "a patch family is read together");
        (void)reconstruct_rpak_chain(top_path);
        check(family.held_bytes() > 0, "a patch family is unpacked once for all of its packages");
        family.finished(packages[1]);
        family.finished(top_path);
        check(family.held_bytes() > 0, "a patch family was given back too early");
        family.finished(base_path);
        check(family.held_bytes() == 0, "a patch family was kept after its last package");
    }
    ChainDecodeCache cache(1024 * 1024);
    ChainDecodeScope cache_scope(cache);
    const std::vector<std::uint64_t> guids{0xabc};
    check(patch_asset_guids(top_path, top) == guids, "top asset GUID table");
    // The scope still knows the plain file under this path: a replaced one must be read again.
    const auto encoded_top = encoded_literal(top);
    write(top_path, encoded_top);
    check(patch_asset_guids(top_path, encoded_top) == guids, "compressed top asset GUID table");
    check(patch_asset_guids(top_path, encoded_top) == guids, "compressed top asset GUID table, read once");
    for (bool encode_top : {false, true})
    {
        auto b = base, t = top;
        if (encode_top)
            t = encoded_literal(t);
        else
        {
            b = encoded_literal(b);
            put(t, 136, b.size(), 8);
        }
        write(base_path, b);
        write(top_path, t);
        const auto result = reconstruct_rpak_chain(top_path);
        check(result.image == expected, "RTech chain normalized golden");
        check(result.inputs[encode_top ? 0 : 1].encoding == "rtech", "original encoding identity lost");
    }
    for (auto flag : {0x200, 0x8000})
    {
        auto t = top;
        put(t, 6, flag, 2);
        write(top_path, t);
        rejects([&] { reconstruct_rpak_chain(top_path); }, "unsupported package codec admitted");
    }
    const auto [stream_base, stream_top] = fixture(true);
    write(base_path, stream_base);
    write(top_path, stream_top);
    const auto references = reconstruct_rpak_chain(top_path);
    check(references.mandatory_streams.size() == 2 && references.optional_streams.size() == 1 &&
              references.streams.size() == 3,
          "stream handle tables collapsed");
    check(references.streams[1].handle == 1 && !references.streams[1].optional && references.streams[2].handle == 0 &&
              references.streams[2].optional,
          "mandatory/optional handle identity");
    rejects([&] { save_flattened_rpak_chain(references, temp.path / "missing-banks"); },
            "missing bank accepted for publication");
    check(!fs::exists(temp.path / "missing-banks"), "missing banks published output");
    std::map<fs::path, Bytes> banks;
    unsigned ordinal = 0;
    for (const auto &reference : references.streams)
    {
        Bytes bank(8216, uint8_t(++ordinal));
        put(bank, 0, 0x6b505253);
        put(bank, 4, 1);
        put(bank, 8192, 4096, 8);
        put(bank, 8200, 4096, 8);
        put(bank, 8208, 1, 8);
        write(reference.path, bank);
        banks.emplace(reference.path.filename(), std::move(bank));
    }
    const auto multiple = save_flattened_rpak_chain(references, temp.path / "multiple-banks");
    for (const auto &[name, bytes] : banks)
        check(read_file(multiple.parent_path() / name) == bytes, "multiple-bank identity collapsed during copy");
    check(View{read_file(multiple)}.u16(72) == 20 && View{read_file(multiple)}.u16(74) == 10,
          "declared mandatory/optional stream metadata changed");
    const auto bank_path = temp.path / "b.starpak";
    auto malformed = banks.at("b.starpak");
    put(malformed, 8208, UINT64_MAX, 8);
    write(bank_path, malformed);
    rejects([&] { save_flattened_rpak_chain(references, temp.path / "bad-footer"); }, "excessive bank footer admitted");
    malformed = banks.at("b.starpak");
    put(malformed, 8192, 4104, 8);
    put(malformed, 8200, 4088, 8);
    write(bank_path, malformed);
    rejects([&] { save_flattened_rpak_chain(references, temp.path / "missing-entry"); },
            "missing referenced entry admitted");
}
void test_rpak_chain_fixtures(const fs::path &root, const fs::path &output)
{
    for (const auto *name :
         {"simple", "all_contained", "all_commands_rotated", "cmd6_prefix_boundary", "header_gaps", "two_dependencies"})
    {
        const auto folder = root / name,
                   selected =
                       folder / (std::string_view(name) == "two_dependencies" ? "chain(02).rpak" : "chain(01).rpak");
        const auto chain = reconstruct_rpak_chain(selected);
        check(chain.image == read_file(folder / "expected.rpak"),
              std::string("complete-byte independent golden ") + name);
        const auto saved = save_flattened_rpak_chain(chain, output);
        check(read_file(saved) == chain.image &&
                  read_file(saved.parent_path() / "fixture.starpak") == read_file(folder / "fixture.starpak"),
              "golden publication/bank copy");
    }
    for (const auto *name : {"missing_dependency", "wrong_dependency_size", "invalid_table", "invalid_literal_offset",
                             "truncated_stream", "duplicate_dependency", "wrong_version"})
        rejects([&] { reconstruct_rpak_chain(root / name / "chain(01).rpak"); }, name);
    const auto missing = reconstruct_rpak_chain(root / "missing_stream/chain(01).rpak");
    check(!missing.streams.empty(), "missing bank prevented inventory metadata");
    rejects([&] { save_flattened_rpak_chain(missing, output); }, "missing bank publication");
    // Only this freshly generated 32 MiB synthetic family is mutated. The
    // source fingerprint must be rechecked after private staging has begun.
    const auto race_folder = root / "changed_source", race_source = race_folder / "chain.rpak";
    const auto original = read_file(race_source);
    check(original.size() > 32 * 1024 * 1024, "dedicated race fixture size");
    const auto race = reconstruct_rpak_chain(race_folder / "chain(01).rpak");
    const auto race_output =
        output / ("race-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::atomic<bool> done = false, mutated = false, thread_error = false;
    std::thread change([&] {
        try
        {
            while (!done)
            {
                std::error_code ec;
                if (fs::exists(race_output, ec))
                    for (const auto &item : fs::directory_iterator(race_output, ec))
                        if (item.is_directory(ec) && item.path().filename().wstring().starts_with(L".rsr-flatten-"))
                        {
                            for (const auto &file : fs::directory_iterator(item.path(), ec))
                                if (file.is_regular_file(ec))
                                {
                                    std::fstream source(race_source, std::ios::binary | std::ios::in | std::ios::out);
                                    source.seekp(-1, std::ios::end);
                                    source.put(char(original.back() ^ 1));
                                    source.flush();
                                    mutated = bool(source);
                                    return;
                                }
                        }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        catch (...)
        {
            thread_error = true;
        }
    });
    bool failed = false;
    try
    {
        save_flattened_rpak_chain(race, race_output);
    }
    catch (const std::exception &)
    {
        failed = true;
    }
    done = true;
    change.join();
    write(race_source, original);
    check(mutated && !thread_error && failed, "during-publication source mutation refusal");
    for (const auto &item : fs::directory_iterator(race_output))
        check(!item.is_directory(), "failed publication left a staging/published directory");
}
}
