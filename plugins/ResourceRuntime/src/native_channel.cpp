#include "engine/net_chan.h"
#include "engine/client/client.h"
#include "engine/client/clientstate.h"
#include "native_channel.h"
#include "runtime_profiles.h"
#include "foundation/plugin_output.hpp"
#include "foundation/game_code.hpp"
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <detours.h>

// These member implementations intentionally match the reviewed SDK source.
// The compiled layout is enabled only by a matching runtime adapter profile.
INetMessage* CNetChan::FindMessage(const int type) {
    for (int i = 0; i < m_NetMessages.Count(); ++i)
        if (m_NetMessages[i]->GetType() == type) return m_NetMessages[i];
    return nullptr;
}
bool CNetChan::RegisterMessage(INetMessage* message) {
    if (!message || FindMessage(message->GetType())) return false;
    m_NetMessages.AddToTail(message); message->SetNetChannel(this); return true;
}
bool CNetChan::SendNetMsg(INetMessage& message, const bool, const bool) {
    if (remote_address.GetType() == netadrtype_t::NA_NULL) return false;
    AcquireSRWLockExclusive(&m_Lock);
    // Payload is bounded and GetSize includes the length prefix. Avoid partial writes.
    const auto bits = 7 + message.GetSize() * 8;
    bool result = false;
    if (!m_StreamReliable.IsOverflowed() && m_StreamReliable.GetNumBitsLeft() >= bits) {
        m_StreamReliable.WriteUBitLong(message.GetType(), 7);
        result = message.WriteToBuffer(&m_StreamReliable) && !m_StreamReliable.IsOverflowed();
    }
    ReleaseSRWLockExclusive(&m_Lock); return result;
}

namespace resource::net::channel {
namespace {
constexpr int MessageType = 127;
struct Connection {
    CNetChan* channel{};
    bool server{};
    std::uint32_t peer{};
    std::uint64_t serial{};
    std::atomic_bool alive{true};
};
std::recursive_mutex mutex;
std::deque<Packet> incoming;
std::map<CNetChan*, std::shared_ptr<Connection>> connections;
std::uint64_t nextSerial = 0;
std::atomic_bool active{false};
CClientState* clientState{};
const char* profile = "uninitialized";
using StartConnection = bool (*)(CClientState*, CNetChan*);
StartConnection originalStart{};
bool startHook = false;
bool Attach(CNetChan* channel, bool server, std::uint32_t peer);
bool ConnectionStarted(CClientState* state, CNetChan* channel) {
    const bool result = originalStart(state, channel);
    if (result && active) {
        const bool attached = Attach(channel, false, 0);
        plugin_output::event("client_connection_started", {{"attached", attached}});
    }
    return result;
}
bool ChangeStartHook(bool enable) {
    if (!originalStart || DetourTransactionBegin() != NO_ERROR) return false;
    if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
        (enable ? DetourAttach(reinterpret_cast<PVOID*>(&originalStart), reinterpret_cast<PVOID>(ConnectionStarted)) :
                  DetourDetach(reinterpret_cast<PVOID*>(&originalStart), reinterpret_cast<PVOID>(ConnectionStarted))) != NO_ERROR) {
        DetourTransactionAbort(); return false;
    }
    return DetourTransactionCommit() == NO_ERROR;
}

std::string HashModule(HMODULE module) {
    wchar_t file[32768]{};
    if (!GetModuleFileNameW(module, file, 32768)) return {};
    BCRYPT_ALG_HANDLE algorithm{}; BCRYPT_HASH_HANDLE hash{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    DWORD size{}, copied{};
    BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size), sizeof(size), &copied, 0);
    std::vector<unsigned char> storage(size);
    std::array<unsigned char, 32> digest{};
    bool ok = BCryptCreateHash(algorithm, &hash, storage.data(), size, nullptr, 0, 0) >= 0;
    std::ifstream input(file, std::ios::binary);
    std::array<char, 65536> buffer{};
    while (ok && input) {
        input.read(buffer.data(), buffer.size());
        if (input.gcount()) ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), static_cast<ULONG>(input.gcount()), 0) >= 0;
    }
    ok = ok && input.eof() && BCryptFinishHash(hash, digest.data(), digest.size(), 0) >= 0;
    if (hash) BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result; for (auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; } return result;
}
// VClientState::GetVar anchor from the installed SDK. Search only the
// reviewed image's executable sections; no arbitrary script-provided addresses.
CClientState* LocateClient(HMODULE image) {
    auto* base = reinterpret_cast<unsigned char*>(image);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto* sections = IMAGE_FIRST_SECTION(nt);
    unsigned char* found{};
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        if (!(sections[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        auto* start = base + sections[s].VirtualAddress;
        const auto size = sections[s].Misc.VirtualSize;
        for (std::size_t i = 0; i + 17 <= size; ++i) {
            auto* p = start + i;
            if (p[0] == 0x0f && p[1] == 0x84 && p[6] == 0x48 && p[7] == 0x8d && p[8] == 0x0d &&
                p[13] == 0x48 && p[14] == 0x83 && p[15] == 0xc4 && p[16] == 0x28) {
                if (found) return nullptr; found = p;
            }
        }
    }
    if (!found) return nullptr;
    std::int32_t displacement{}; std::memcpy(&displacement, found + 9, 4);
    auto* address = found + 13 + displacement;
    if (address < base || address + sizeof(CClientState) > base + nt->OptionalHeader.SizeOfImage) return nullptr;
    return reinterpret_cast<CClientState*>(address);
}
class Message final : public INetMessage {
    std::shared_ptr<Connection> connection_;
    std::vector<std::uint8_t> bytes_;
public:
    explicit Message(std::shared_ptr<Connection> connection) : connection_(std::move(connection)) {}
    Message(std::shared_ptr<Connection> connection, std::span<const std::uint8_t> bytes) : connection_(std::move(connection)), bytes_(bytes.begin(), bytes.end()) {}
    ~Message() override { if (registered_) connection_->alive = false; }
    bool registered_ = false;
    void SetNetChannel(CNetChan* channel) override { connection_->channel = channel; }
    void SetReliable(bool) override {}
    bool Process() override {
        std::lock_guard lock(mutex);
        if (!active || !connection_->alive) return true;
        if (incoming.size() >= 256) {
            plugin_output::event("message_refused", {{"from_server", !connection_->server}, {"waiting", incoming.size()}});
            return false;
        }
        incoming.push_back({connection_->server, connection_->peer, connection_->serial, bytes_}); return true;
    }
    bool ReadFromBuffer(bf_read* input) override {
        if (input->IsOverflowed() || input->GetNumBitsLeft() < 16) return false;
        const auto size = input->ReadUBitLong(16);
        if (!size || size > 512 || input->GetNumBitsLeft() < size * 8) return false;
        bytes_.resize(size);
        for (auto& byte : bytes_) byte = static_cast<std::uint8_t>(input->ReadUBitLong(8));
        return !input->IsOverflowed();
    }
    bool WriteToBuffer(bf_write* output) override {
        if (output->IsOverflowed() || bytes_.empty() || bytes_.size() > 512 || output->GetNumBitsLeft() < GetSize() * 8) return false;
        output->WriteUBitLong(static_cast<unsigned>(bytes_.size()), 16);
        for (auto byte : bytes_) output->WriteUBitLong(byte, 8);
        return !output->IsOverflowed();
    }
    bool IsReliable() const override { return true; }
    int GetGroup() const override { return 0; }
    int GetType() const override { return MessageType; }
    const char* GetName() const override { return "ResourceNativeState"; }
    CNetChan* GetNetChannel() const override { return connection_->channel; }
    const char* ToString() const override { return "ReSource bounded native state message"; }
    std::size_t GetSize() const override { return bytes_.size() + 2; }
};
bool Attach(CNetChan* channel, bool server, std::uint32_t peer) {
    if (!active || !channel) return false;
    std::lock_guard lock(mutex);
    for (auto it = connections.begin(); it != connections.end();) {
        if (!it->second->alive) it = connections.erase(it); else ++it;
    }
    const auto old = connections.find(channel);
    if (old != connections.end() && old->second->alive) return old->second->server == server;
    if (channel->FindMessage(MessageType)) return false; // Never replace another plugin's message.
    auto connection = std::make_shared<Connection>();
    connection->channel = channel; connection->server = server; connection->peer = peer; connection->serial = ++nextSerial;
    auto* message = new Message(connection); message->registered_ = true;
    if (!channel->RegisterMessage(message)) { delete message; return false; }
    connections[channel] = connection; return true;
}
}
bool Initialize(void* sdkModule) {
    const void* entryPoint{};
    const auto off = [&](const char* reason) {
        profile = reason; plugin_output::hook_failed("connection_start", entryPoint, reason); return false;
    };
    // A dedicated server has no client, so its client state is never made: it only answers the connections of its players.
    if (!game_code::draws()) {
        profile = "s3-native-channel-v1 (dedicated server)";
        plugin_output::line("channel", {{"profile", profile}, {"client", "not needed"}});
        active = true; return true;
    }
    // Runs on every build: activation depends only on structural discovery succeeding, never on file hashes.
    const auto executable = GetModuleHandleW(nullptr);
    const auto sdk = static_cast<HMODULE>(sdkModule);
    const bool tested = profiles::IsTestedBuild(HashModule(executable), sdk ? HashModule(sdk) : std::string());
    clientState = LocateClient(executable);
    if (!clientState && sdk) clientState = LocateClient(sdk);
    if (!clientState) return off("inactive: client-state pattern not found (or not unique) on this build");
    // Attach during connection startup, before ordinary packet processing;
    // never grow a live channel's message vector from a VScript frame.
    void** table{}; void* entry{}; SIZE_T copied{};
    if (!ReadProcessMemory(GetCurrentProcess(), clientState, &table, sizeof(table), &copied) || copied != sizeof(table) || !table ||
        !ReadProcessMemory(GetCurrentProcess(), table + 1, &entry, sizeof(entry), &copied) || copied != sizeof(entry) || !entry)
        return off("inactive: client-state function table unreadable on this build");
    entryPoint = entry;
    HMODULE owner{};
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<LPCSTR>(entry), &owner) || (owner != executable && owner != sdk))
        return off("inactive: connection-start function is outside the game and SDK modules");
    originalStart = reinterpret_cast<StartConnection>(entry);
    if (!ChangeStartHook(true)) return off("inactive: connection-start hook could not be installed");
    startHook = true;
    profile = tested ? "s3-native-channel-v1" : "s3-native-channel-v1 (untested build; structure matched)";
    plugin_output::hook_set("connection_start", entry);
    plugin_output::line("channel", {{"profile", profile}, {"tested_build", tested}});
    active = true; return true;
}
const char* Profile() { return profile; }
std::size_t ConnectionCount() {
    std::lock_guard lock(mutex);
    return static_cast<std::size_t>(std::count_if(connections.begin(), connections.end(), [](const auto& item) { return item.second->alive.load(); }));
}
bool AttachServer(CClient* client) { return active && client && client->GetHandle() && Attach(client->GetNetChan(), true, client->GetHandle()); }
void AttachClient() { /* ConnectionStarted installs the handler before traffic. */ }
bool Pop(bool server, Packet& packet) {
    std::lock_guard lock(mutex);
    for (auto it = incoming.begin(); it != incoming.end(); ++it) if (it->server == server) {
        packet = std::move(*it); incoming.erase(it); return true;
    }
    return false;
}
bool Send(bool server, std::uint32_t peer, std::uint64_t serial, std::span<const std::uint8_t> bytes) {
    if (!active || bytes.empty() || bytes.size() > 512) return false;
    std::lock_guard lock(mutex);
    for (const auto& [pointer, connection] : connections) {
        if (connection->alive && connection->server == server && connection->peer == peer && connection->serial == serial) {
            Message message(connection, bytes); return pointer->SendNetMsg(message, true, false);
        }
    }
    return false;
}
std::uint64_t ClientConnection() {
    std::lock_guard lock(mutex);
    for (const auto& [_, connection] : connections) if (connection->alive && !connection->server) return connection->serial;
    return 0;
}
bool Alive(bool server, std::uint32_t peer, std::uint64_t serial) {
    std::lock_guard lock(mutex);
    for (const auto& [_, connection] : connections)
        if (connection->alive && connection->server == server && connection->peer == peer && connection->serial == serial) return true;
    return false;
}
void Stop() {
    active = false;
    if (startHook && ChangeStartHook(false)) { startHook = false; plugin_output::hook_removed("connection_start"); }
    else if (startHook) plugin_output::warn("The connection start hook could not be taken back");
}
#ifdef RESOURCE_CHANNEL_TEST_FIXTURE
unsigned TestWire() {
    unsigned checks = 0;
    auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("SDK bit-buffer wire check failed"); };
    auto connection = std::make_shared<Connection>(); connection->peer = 41; connection->serial = 9;
    active = true;
    for (unsigned size : {1u, 12u, 31u, 335u, 512u}) {
        std::vector<std::uint8_t> payload(size);
        for (unsigned i = 0; i < size; ++i) payload[i] = std::uint8_t(i * 17);
        alignas(16) std::array<std::uint8_t, 1024> storage{};
        bf_write output(storage.data(), storage.size());
        output.WriteUBitLong(MessageType, 7);
        Message outgoing(connection, payload); check(outgoing.WriteToBuffer(&output));
        check(output.GetNumBitsWritten() == 7 + 16 + size * 8);
        bf_read input(storage.data(), output.GetNumBytesWritten(), output.GetNumBitsWritten());
        check(input.ReadUBitLong(7) == MessageType);
        Message received(connection); check(received.ReadFromBuffer(&input)); check(received.Process());
        Packet packet; check(Pop(false, packet)); check(packet.bytes == payload && packet.peer == 41 && packet.connection == 9);
        bf_read truncated(storage.data(), output.GetNumBytesWritten(), output.GetNumBitsWritten() - 1);
        truncated.ReadUBitLong(7); check(!received.ReadFromBuffer(&truncated));
    }
    for (unsigned length : {0u, 513u, 65535u}) {
        alignas(16) std::array<std::uint8_t, 32> storage{};
        bf_write output(storage.data(), storage.size()); output.WriteUBitLong(length, 16);
        bf_read input(storage.data(), 2, 16); Message message(connection); check(!message.ReadFromBuffer(&input));
    }
    active = false; return checks;
}
#endif
}
