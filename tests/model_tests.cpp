#include "foundation/core.hpp"
namespace rsr
{
ExportResult export_model(const Package &, const Asset &);
std::string model_blocker(const Package &, const Asset &);
namespace
{
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void text_at(Bytes &b, std::size_t at, std::string_view text)
{
    std::copy(text.begin(), text.end(), b.begin() + static_cast<std::ptrdiff_t>(at));
    b.at(at + text.size()) = 0;
}
void require(bool condition, const char *why)
{
    if (!condition)
        throw Error(std::string("Model selftest: ") + why);
}
Package fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(2048);
    p.segments.push_back({0, 2048});
    auto &b = rsr::fixture_bytes(p.storage);
    Asset rig;
    rig.type = "arig";
    rig.version = 4;
    rig.guid = 0xaaa;
    rig.header = {16, 40};
    p.assets.push_back(rig);
    Asset one;
    one.type = "aseq";
    one.version = 7;
    one.guid = 0x111;
    one.index = 1;
    one.name = "animseq/example/idle.rseq";
    p.assets.push_back(one);
    one.guid = 0x222;
    one.index = 2;
    one.name = "animseq/example/attack.rseq";
    p.assets.push_back(one);
    put(b, 20, 256);
    put(b, 28, 1536);
    put(b, 36, 2);
    put(b, 44, 1600);
    text_at(b, 1536, "animrig/example.rrig");
    put(b, 1600, 0x111, 8);
    put(b, 1608, 0x222, 8);
    const std::size_t s = 256;
    put(b, s, 0x54534449);
    put(b, s + 4, 54);
    put(b, s + 80, 1024);
    put(b, s + 160, 2);
    put(b, s + 164, 548);
    put(b, s + 548, 960 - 548);
    put(b, s + 552, UINT32_MAX);
    put(b, s + 732, 968 - 732);
    put(b, s + 736, 0);
    text_at(b, s + 960, "root");
    text_at(b, s + 968, "child");
    b[s + 1001] = 0xab;
    return p;
}
}
void test_model()
{
    auto p = fixture();
    require(model_blocker(p, p.assets[0]).empty(), "rig eligibility");
    auto output = export_model(p, p.assets[0]);
    require(output.files.size() == 3, "rig, RSON and GUID manifest products");
    require(output.files[0].path == "animrig/example.rrig" &&
                output.files[0].bytes ==
                    Bytes(rsr::fixture_bytes(p.storage).begin() + 256, rsr::fixture_bytes(p.storage).begin() + 1280),
            "entire Studio buffer including unknown bytes retained");
    const std::string rson(output.files[1].bytes.begin(), output.files[1].bytes.end());
    require(output.files[1].path == "animrig/example.rson" &&
                rson == "seqs:\n[\n\tanimseq\\example\\idle.rseq\n\tanimseq\\example\\attack.rseq\n]\n",
            "ordered source animation names");
    const std::string manifest(output.files[2].bytes.begin(), output.files[2].bytes.end());
    require(manifest.find("resource-rig-references-v1") != std::string::npos &&
                manifest.find("0x0000000000000aaa") != std::string::npos &&
                manifest.find("0x0000000000000111") < manifest.find("0x0000000000000222") &&
                manifest.find("\"animation_clips_exported\":false") != std::string::npos,
            "exact GUID graph and truthful clip status");
    auto rejects = [&](Package q) {
        require(!model_blocker(q, q.assets[0]).empty(), "invalid rig eligibility");
        bool failed = false;
        try
        {
            (void)export_model(q, q.assets[0]);
        }
        catch (const Error &)
        {
            failed = true;
        }
        require(failed, "invalid native rig accepted");
    };
    auto alter = [&](std::size_t at, std::uint64_t value) {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), at, value);
        rejects(std::move(q));
    };
    alter(256, 0);
    alter(260, 55);
    alter(336, 547);
    alter(336, 2048);
    alter(416, UINT32_MAX);
    alter(420, 547);
    alter(420, 1000);
    alter(804, UINT32_MAX);
    alter(808, 2);
    alter(808, 0);
    alter(992, 1);
    alter(36, UINT32_MAX);
    alter(44, 2040);
    auto q = fixture();
    q.assets.pop_back();
    require(model_blocker(q, q.assets[0]).empty(), "unresolved declared sequence GUID remains exportable");
    auto unresolved = export_model(q, q.assets[0]);
    require(
        std::string(unresolved.files[2].bytes.begin(), unresolved.files[2].bytes.end()).find("0x0000000000000222") !=
            std::string::npos,
        "unresolved reference identity preserved");
    q = fixture();
    q.assets.push_back(q.assets[1]);
    rejects(std::move(q));
    q = fixture();
    q.assets[1].name = "animseq/example/bad name.rseq";
    rejects(std::move(q));
    q = fixture();
    text_at(rsr::fixture_bytes(q.storage), 1536, "../outside.rrig");
    rejects(std::move(q));
    q = fixture();
    q.assets[0].version = 5;
    rejects(std::move(q));
    q = fixture();
    q.assets[0].type = "mdl_";
    rejects(std::move(q));
    q = fixture();
    put(rsr::fixture_bytes(q.storage), 36, 0);
    auto empty = export_model(q, q.assets[0]);
    require(std::string(empty.files[1].bytes.begin(), empty.files[1].bytes.end()) == "seqs:\n[\n]\n",
            "empty reference list retained");
}
}
