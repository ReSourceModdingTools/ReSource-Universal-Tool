#pragma once
#include <string_view>
namespace resource::net::profiles {
// The adapter activates on any build where its structural discovery succeeds (see native_channel.cpp):
// a unique client-state instruction pattern, an in-image address, and a connection-start entry inside the
// game or SDK module. These hashes only identify the build it was first tested on, for status reporting;
// they never enable or disable anything.
inline constexpr std::string_view TestedExecutable = "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f";
inline constexpr std::string_view TestedSdk = "0b2c4f8000b6a9fcbe6f23760dec5e4cd2b25ce53e1434c0c21676e307cbdc3e";
inline constexpr bool IsTestedBuild(std::string_view executable, std::string_view sdk) {
    return executable == TestedExecutable && sdk == TestedSdk;
}
}
