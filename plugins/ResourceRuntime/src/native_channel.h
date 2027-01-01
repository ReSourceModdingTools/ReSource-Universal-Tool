#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>
class CClient;
namespace resource::net::channel {
struct Packet { bool server; std::uint32_t peer; std::uint64_t connection; std::vector<std::uint8_t> bytes; };
bool Initialize(void* sdkModule);
const char* Profile();
// The connections that are open now.
std::size_t ConnectionCount();
bool AttachServer(CClient* client);
void AttachClient();
bool Pop(bool server, Packet& packet);
bool Send(bool server, std::uint32_t peer, std::uint64_t connection, std::span<const std::uint8_t> bytes);
std::uint64_t ClientConnection();
bool Alive(bool server, std::uint32_t peer, std::uint64_t connection);
void Stop();
#ifdef RESOURCE_CHANNEL_TEST_FIXTURE
unsigned TestWire();
#endif
}
