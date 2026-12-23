#pragma once

#include "script_proxy_packet.h"
#include "lstar_d3d11_binding.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <thread>

namespace resource::materials
{

struct DrawLease
{
    std::uint64_t session{};
    std::uint32_t generation{};
    std::uint32_t entityIndex{};
    std::uint32_t entitySerial{};
    const void *renderable{};
    std::uint64_t model{};
};

struct OrdinaryMaterial
{
    std::uint64_t guid{};
    std::uint32_t writeMask{};
    ID3D11PixelShader *colorShader{};
    enum class Packet
    {
        RPT1,
        SonarTint,
        BeaconPhase,
        ScriptUV,
        CameraMonitor
    };
    Packet packet{};
    std::uint64_t colorPassGuid{};
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> (*cameraFeed)(ID3D11DeviceContext *, unsigned) noexcept {};
};

enum class OrdinaryStatus
{
    OutsideModel,
    AwaitMaterial,
    RejectedMaterial,
    AwaitDraw,
    RejectedDraw,
    NoPacket,
    Observed,
    BindRejected,
    Bound
};

struct OrdinaryDrawResult
{
    OrdinaryStatus status;
    // Keep alive only across the original synchronous draw.
    std::unique_ptr<resource_heat::ScopedBinding> binding;
    bool b13Occupied{};
    bool t127Occupied{};
};

// Client-render thread state for explicitly approved ordinary materials.
// This adapter receives stock observations. It does not install native hooks.
class OrdinaryDrawAdapter
{
  public:
    static constexpr std::uint32_t SetupReturn = 0x40da44;
    static constexpr std::uint32_t DrawIndexedReturn = 0x40dc74;
    static constexpr std::uint32_t DrawReturn = 0x40dc7c;

    OrdinaryDrawAdapter(ID3D11DeviceContext *immediate, OrdinaryMaterial approval, bool bindEnabled);
    void SetApproval(OrdinaryMaterial approval) noexcept;
    bool EnableBinding(ID3D11PixelShader *approvedColorShader) noexcept;
    void DisableBinding() noexcept;

    // Call around stock replay on this render thread with the exact token
    // consumed from the queue. A stale or uncertain owner passes an empty lease.
    void EnterModel(const void *modelRenderable, const DrawLease &lease, std::shared_ptr<const Snapshot> snapshot);
    void LeaveModel() noexcept;
    // Call after the original material/shader setup. The raw material GUID is
    // from MaterialGlue_s. Unknown setups invalidate any previous candidate.
    OrdinaryStatus ObserveSetup(std::uint32_t returnRva, std::uint64_t rawMaterialGuid);
    OrdinaryDrawResult BeforeDraw(ID3D11DeviceContext *context, std::uint32_t returnRva, std::uint64_t currentSession,
                                  bool indexed, unsigned indexOrVertexCount);

  private:
    bool OnOwnerThread() const noexcept;
    void ClearCandidate() noexcept;

    std::thread::id owner_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate_;
    OrdinaryMaterial approval_{};
    Microsoft::WRL::ComPtr<ID3D11PixelShader> approvedColorShader_;
    bool bindEnabled_{};
    unsigned depth_{};
    DrawLease lease_{};
    std::shared_ptr<const Snapshot> snapshot_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> observedShader_;
};

} // namespace resource::materials
