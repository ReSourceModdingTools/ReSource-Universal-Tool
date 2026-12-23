#include "formats/wrap.hpp"
#include "foundation/guid.hpp"
#include <fstream>
#include <windows.h>
namespace rsr
{
void test_wrap()
{
    const auto need = [](bool ok, const char *why) {
        if (!ok)
            throw Error(std::string("WRAP self-test: ") + why);
    };
    Bytes binary(70001);
    for (std::size_t i = 0; i < binary.size(); ++i)
        binary[i] = std::uint8_t(i * 31 + (i >> 8));
    const std::string text = "echo packed\n";
    const std::vector<WrapSource> sources{
        {"cfg/first.cfg", Bytes(text.begin(), text.end())}, {"maps\\Second.bin", binary}, {"empty.txt", {}}};
    const auto pak = write_wrap_pak(sources, 1);
    struct Remove
    {
        fs::path path;
        ~Remove()
        {
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    } file{fs::temp_directory_path() / ("resource_wrap_test_" + std::to_string(GetCurrentProcessId()) + ".rpak")};
    {
        std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(pak.data()), std::streamsize(pak.size()));
        need(bool(out), "the package is written");
    }
    const auto package = open_rpak(file.path);
    need(package.assets.size() == sources.size(), "1 asset per file");
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        const auto &asset = package.assets[i];
        need(asset.type == "wrap" && asset.version == 1 && asset.header.size == 16, "version 1 with a 16-byte header");
        need(asset.guid == string_to_guid(sources[i].path), "the GUID is the hash of the path");
        need(read_wrap(package, asset) == sources[i].data, "the payload reads back byte for byte");
    }
    bool rejected = false;
    try
    {
        write_wrap_pak(std::vector<WrapSource>{{"a/b.txt", {}}, {"A\\B.TXT", {}}}, 1);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    need(rejected, "2 files with the same game path are rejected");
}
}
