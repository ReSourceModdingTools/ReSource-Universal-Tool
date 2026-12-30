#include "formats/native_blocks.hpp"
namespace rsr
{
void test_native_blocks()
{
    const auto need = [](bool ok, const char *why) {
        if (!ok)
            throw Error(std::string("native blocks self-test: ") + why);
    };
    // 2 segments with 1 page each: a 24-byte asset header, then 32 bytes of data that also hold another asset's header.
    constexpr std::size_t segments = 128, pages = segments + 32, relocations = pages + 24, assets = relocations + 24,
                          guids = assets + 160, head = guids + 8, data = head + 24, size = data + 32;
    Package p;
    p.format = "rpak";
    p.storage = fixture_storage(size);
    auto &bytes = fixture_bytes(p.storage);
    const auto put = [&](std::size_t at, std::uint64_t value, unsigned n = 4) {
        for (unsigned i = 0; i < n; ++i)
            bytes.at(at + i) = static_cast<std::uint8_t>(value >> (i * 8));
    };
    const auto pointer = [&](std::size_t at, std::uint32_t page, std::uint32_t offset) {
        put(at, page);
        put(at + 4, offset);
    };
    put(0, 0x6b615052);
    put(4, 8, 2);
    put(76, 2, 2);
    put(78, 2, 2);
    put(84, 3);
    put(88, 2);
    put(92, 1);
    put(segments + 4, 8);
    put(segments + 16, 1);
    put(segments + 20, 16);
    put(pages + 4, 8);
    put(pages + 12, 1);
    put(pages + 16, 16);
    pointer(relocations, 0, 0);
    pointer(relocations + 8, 0, 8);
    pointer(relocations + 16, 1, 0);
    pointer(guids, 0, 16);
    pointer(head, 1, 0);
    pointer(head + 8, 1, 24);
    put(head + 16, 0x1122334455667788, 8);
    pointer(data, 1, 8); // into the middle of the 16-byte table
    p.segments = {{head, 24}, {data, 32}};
    p.assets.resize(2);
    p.assets[0].header = {head, 24};
    p.assets[1].header = {data + 16, 8};
    need(*relocation_table(p) == std::vector<std::uint64_t>{head, head + 8, data}, "only listed fields are pointers");
    const std::vector<Range> table{{data, 16}};
    const auto out = native_blocks(p, p.assets[0], table);
    need(out.blocks.size() == 3, "block count");
    need(out.blocks[0].source.offset == head && out.blocks[0].source.size == 24 && out.blocks[0].flags == 0 &&
             out.blocks[0].alignment == 8,
         "header block");
    need(out.blocks[1].source.offset == data && out.blocks[1].source.size == 16 && out.blocks[1].flags == 1 &&
             out.blocks[1].alignment == 16,
         "a table stays in 1 block");
    need(out.blocks[2].source.offset == data + 24 && out.blocks[2].source.size == 8, "foreign data is left out");
    need(out.links.size() == 3 && out.links[2].source_block == 1 && out.links[2].target_block == 1 &&
             out.links[2].target_offset == 8,
         "pointers");
    need(out.references.size() == 1 && out.references[0].block == 0 && out.references[0].offset == 16 &&
             out.references[0].guid == 0x1122334455667788,
         "GUID reference");
    put(head, 9);
    bool rejected = false;
    try
    {
        (void)native_blocks(p, p.assets[0], table);
    }
    catch (const std::exception &)
    {
        rejected = true;
    }
    need(rejected, "a pointer to a missing page is refused");
}
}
