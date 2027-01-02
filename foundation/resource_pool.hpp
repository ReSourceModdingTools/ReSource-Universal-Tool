#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <source_location>
#include <stop_token>
#include <string>
struct ID3D11Device;
namespace rsr
{
struct NativeResourceRequest
{
    unsigned workers{1}; // zero selects the affinity-bound available CPU pool
    std::uint64_t memory_bytes{64ull * 1024 * 1024}, vram_bytes{};
    ID3D11Device *device{}; // actual GPU task only; shader compilation is CPU work
    std::stop_token cancel;
    std::chrono::milliseconds wait{86400000};
};
// Shares the Python worker's cooperative leases.json protocol. No device calls
// or filesystem work occur in continuous viewport draw loops.
class NativeResourceLease
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    explicit NativeResourceLease(const NativeResourceRequest &,
                                 const std::source_location &where = std::source_location::current());
    ~NativeResourceLease();
    NativeResourceLease(const NativeResourceLease &) = delete;
    NativeResourceLease &operator=(const NativeResourceLease &) = delete;
    unsigned workers() const;

    // Puts another thread of this run under the same lease, so the threads of 1 job claim resources once together
    // instead of queueing for the shared state one by one.
    class Member
    {
        std::string previous_;

      public:
        explicit Member(const NativeResourceLease &);
        ~Member();
        Member(const Member &) = delete;
        Member &operator=(const Member &) = delete;
    };
};
// Memory that no job takes, for everything else on the PC: RESOURCE_UNIVERSAL_RAM_RESERVE_MIB, else the share from the settings.
std::uint64_t memory_reserve();
// What is free now without that reserve.
std::uint64_t memory_for_jobs();
unsigned native_cpu_limit();
// The cores of this PC, shared by the jobs of all RUT programs (layout and rules: resource_model/core_account.py).
// Sets how many cores this process works on and returns how many it may have now, at least 1: every core up to
// native_cpu_limit(), whatever other programs have, and beyond that cores measured to be idle. Ask again after about
// cores_ask_again to get more. 0 wanted: this process leaves the account.
unsigned hold_cores(unsigned wanted);
void test_core_account();
// The name of that account in shared memory. RUT_ACCOUNT names another one, for tests.
std::wstring core_account_name();
inline constexpr std::chrono::milliseconds cores_ask_again{50};
}
