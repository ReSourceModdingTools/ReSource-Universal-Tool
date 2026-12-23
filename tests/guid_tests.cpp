#include "foundation/guid.hpp"
#include "foundation/core.hpp"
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
