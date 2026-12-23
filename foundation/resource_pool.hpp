#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <stop_token>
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
    explicit NativeResourceLease(const NativeResourceRequest &);
    ~NativeResourceLease();
    NativeResourceLease(const NativeResourceLease &) = delete;
    NativeResourceLease &operator=(const NativeResourceLease &) = delete;
    unsigned workers() const;
};
unsigned native_cpu_limit();
}
