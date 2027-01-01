#include "foundation/guid.hpp"
#include "foundation/core.hpp"
#include "foundation/private_names.hpp"
#include <iostream>
namespace rsr
{
void test_guid()
{
    auto check = [](bool value) {
        if (!value)
            throw Error("GUID selftest failed");
    };
    check(string_to_guid("") == 0);
    constexpr std::string_view known = "material/particle/glows/glow_soft_linear_noz_ptcu.rpak";
    for (size_t offset = 0; offset < 64; ++offset)
    {
        std::string storage(offset, '!');
        storage += known;
        storage.append(64, '?');
        check(string_to_guid(std::string_view(storage).substr(offset, known.size())) == 0x6cd6880c384b4e06);
    }
    check(string_to_guid(std::string(1024 * 1024, 'a')) == string_to_guid(std::string(1024 * 1024, 'A')));
    check(string_to_guid("material/particle/glows/glow_soft_linear_noz_ptcu.rpak") == 0x6cd6880c384b4e06);
    check(string_to_guid("MATERIAL\\PARTICLE\\GLOWS\\GLOW_SOFT_LINEAR_NOZ_PTCU.RPAK") == 0x6cd6880c384b4e06);
    check(string_to_guid("a`[z") == string_to_guid("A@[Z"));
    check(string_to_guid(std::string("\xe9", 1)) == string_to_guid(std::string("\xc9", 1)));
    bool rejected = false;
    try
    {
        string_to_guid(std::string_view("a\0b", 3));
    }
    catch (const Error &)
    {
        rejected = true;
    }
    check(rejected);
    // No path-length cap: the native hash is defined for any length, so long paths hash case-insensitively too.
    check(string_to_guid(std::string(1024 * 1024 + 1, 'a')) == string_to_guid(std::string(1024 * 1024 + 1, 'A')));
    check(string_to_guid(std::string(1024 * 1024 + 1, 'a')) != string_to_guid(std::string(1024 * 1024, 'a')));

    // Private names: the same values as tests/private_names_tests.py.
    check(private_names::digest({"ab", "c"}) == "43ee655579de01ca739b3f95c1c2d3f46d353b2c0df818064ea594506cdb2617");
    check(private_names::digest({"a", "bc"}) == "9a8acca1b6c6c0befd3fbc756aed625da998c998f7252e738c4ef061906b9b21");
    check(private_names::digest({"", "\xff"}) == "13aa82a3cf689215e928731c016ee3cdc7d3a3768cc5b180947d4e3404d79bf9");
    Bytes package(64);
    for (std::size_t i = 0; i < package.size(); ++i)
        package[i] = std::uint8_t(i);
    const auto named = private_names::package_digest(package);
    check(named == "f7a25541c60b1ebfaf251d80a6b84677b9cfb5852d7f6fadc02db74c041ed63b");
    renew_package_time(package);
    check(private_names::package_digest(package) == named);
    package[16] ^= 1;
    check(private_names::package_digest(package) != named);
}
}
#ifdef RSR_GUID_TEST_MAIN
int main()
{
    try
    {
        rsr::test_guid();
        std::cout << "GUID native vector tests PASS\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
#endif
