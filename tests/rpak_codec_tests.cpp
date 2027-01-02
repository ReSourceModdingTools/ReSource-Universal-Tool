#include "formats/rpak.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/rpak_chain.hpp"
#include <fstream>
#include <iostream>
#include <chrono>
#include <filesystem>
namespace rsr
{
void test_rpak_codec()
{
    auto check = [](bool condition) {
        if (!condition)
            throw Error("RPAK codec selftest failed");
    };
    auto rejected = [&](Bytes input) {
        try
        {
            decode_rpak_storage(input);
        }
        catch (const Error &)
        {
            return;
        }
        throw Error("RPAK malformed fixture accepted");
    };
    Bytes input(143, 0);
    auto put = [&](size_t at, uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            input[at + i] = uint8_t(value >> (8 * i));
    };
    put(0, 0x6b615052, 4);
    put(4, 8, 2);
    put(6, 0x100, 2);
    put(24, 143, 8);
    put(48, 129, 8);
    uint64_t control = 7 | (uint64_t{1} << 6) | (uint64_t{22} << 13) | (uint64_t{22} << 19) | (uint64_t{14} << 26);
    put(128, control, 8);
    put(139, 143, 3);
    input[142] = 'A';
    auto output = decode_rpak_storage(input);
    check(output.size() == 129 && output.back() == 'A');
    check(std::equal(input.begin(), input.begin() + 128, output.begin()));
    for (size_t n = 0; n < input.size(); ++n)
    {
        auto copy = input;
        copy.resize(n);
        rejected(copy);
        // Repair the stored-size field so truncations also exercise codec bounds.
        if (n >= 128)
        {
            for (unsigned i = 0; i < 8; ++i)
                copy[24 + i] = uint8_t(uint64_t(n) >> (8 * i));
            rejected(copy);
        }
    }
    auto copy = input;
    copy[139] = 142;
    rejected(copy);
    copy = input;
    copy[142] = 0;
    check(decode_rpak_storage(copy).back() == 0);
    copy = input;
    copy[7] = 0;
    rejected(copy);
    copy = input;
    copy[7] = 2;
    rejected(copy);
    copy = input;
    copy[128] ^= 1;
    rejected(copy);
    copy = input;
    copy[131] = 0;
    rejected(copy);
    copy = input;
    put(48, (uint64_t{1} << 30) + 1, 8);
    rejected(input);

    // The IDs come from the table of an uncompressed package with 1 patch: nothing behind the table is read. The files
    // that the patch needs do not exist, so a reader that opens the package fails.
    struct Layout
    {
        unsigned version, header, stride, unpacked, patches, assets;
    };
    for (const auto &layout : {Layout{8, 128, 80, 48, 80, 88}, Layout{7, 88, 72, 40, 62, 68}})
    {
        const size_t table = layout.header + 8 + 18, stride = layout.stride;
        input.assign(table + 2 * stride + 5, 0xff);
        std::fill(input.begin(), input.begin() + table + 2 * stride, uint8_t{0});
        put(0, 0x6b615052, 4);
        put(4, layout.version, 2);
        put(24, input.size(), 8);
        put(layout.unpacked, input.size(), 8);
        put(layout.patches, 1, 2);
        put(layout.assets, 2, 4);
        put(table, 0x1122334455667788, 8);
        put(table + stride, 7, 8);
        std::copy_n("aseq", 4, input.begin() + table + stride - 4);
        std::copy_n("rui", 3, input.begin() + table + 2 * stride - 4);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = fs::temp_directory_path() / ("rut-rpak-ids-" + std::to_string(stamp) + ".rpak");
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(input.data()), input.size());
        std::vector<RpakAssetId> ids;
        bool other = true;
        const auto read_before = package_bytes_read();
        try
        {
            ids = rpak_asset_ids(path);
            other = rpak_may_contain_type(path, "locl");
        }
        catch (const Error &)
        {
        }
        std::error_code ignored;
        fs::remove(path, ignored);
        check(ids.size() == 2 && ids[0].guid == 0x1122334455667788 && ids[0].type == "aseq");
        check(ids[1].guid == 7 && ids[1].type == "rui");
        check(!other && package_bytes_read() == read_before);
    }
}
}
#ifdef RSR_RPAK_CODEC_TEST_MAIN
int main(int argc, char **argv)
{
    try
    {
        rsr::test_rpak_codec();
        if (argc < 3)
        {
            std::cout << "RPAK codec synthetic tests PASS\n";
            return 0;
        }
        std::ifstream paths(rsr::path_utf8(argv[1]));
        std::ofstream report(rsr::path_utf8(argv[2]));
        std::string path;
        unsigned passed = 0, failed = 0;
        uint64_t stored = 0, expanded = 0;
        auto start = std::chrono::steady_clock::now();
        report << "{\"fixtures\":[";
        bool first = true;
        while (std::getline(paths, path))
        {
            if (path.empty())
                continue;
            if (!first)
                report << ",";
            first = false;
            report << "\n{\"path\":" << rsr::json_string(path);
            try
            {
                auto input = rsr::read_file(rsr::path_utf8(path));
                auto output = rsr::decode_rpak_storage(input);
                stored += input.size();
                expanded += output.size();
                ++passed;
                report << ",\"stored\":" << input.size() << ",\"expanded\":" << output.size()
                       << ",\"source_sha256\":" << rsr::json_string(rsr::sha256_hex(input))
                       << ",\"decoded_sha256\":" << rsr::json_string(rsr::sha256_hex(output))
                       << ",\"status\":\"decoded_exact_endpoints\"";
            }
            catch (const std::exception &e)
            {
                ++failed;
                report << ",\"error\":" << rsr::json_string(e.what());
            }
            report << "}";
        }
        report << "],\"passed\":" << passed << ",\"failed\":" << failed << ",\"stored_bytes\":" << stored
               << ",\"expanded_bytes\":" << expanded
               << ",\"seconds\":" << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
               << "}\n";
        std::cout << passed << " decoded, " << failed << " failed\n";
        return failed ? 1 : 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
#endif
