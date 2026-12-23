#pragma once
#include <cstdint>
#include <string_view>
namespace rsr
{
// Native byte-path hash. Embedded NUL rejected to avoid hidden suffix identity.
std::uint64_t string_to_guid(std::string_view path);
void test_guid();
}
