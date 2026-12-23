#include "ordinary_draw_adapter.h"
#include "material_contract_packets.h"

#include <utility>

namespace resource::materials
{

OrdinaryDrawAdapter::OrdinaryDrawAdapter(ID3D11DeviceContext *immediate, OrdinaryMaterial approval, bool bindEnabled)
    : owner_(std::this_thread::get_id()), immediate_(immediate), approval_(approval),
      approvedColorShader_(approval.colorShader), bindEnabled_(bindEnabled)
{
}

void OrdinaryDrawAdapter::SetApproval(OrdinaryMaterial approval) noexcept
{
    if (!OnOwnerThread())
        return;
    ClearCandidate();
    if (approval.guid != approval_.guid || approval.writeMask != approval_.writeMask ||
        approval.packet != approval_.packet || approval.colorPassGuid != approval_.colorPassGuid ||
        approval.colorShader != approval_.colorShader)
        DisableBinding();
    approval_ = approval;
}

bool OrdinaryDrawAdapter::EnableBinding(ID3D11PixelShader *approvedColorShader) noexcept
{
    if (!OnOwnerThread() || !approvedColorShader)
        return false;
    approvedColorShader_ = approvedColorShader;
    bindEnabled_ = true;
    return true;
}

void OrdinaryDrawAdapter::DisableBinding() noexcept
{
    if (OnOwnerThread())
    {
        bindEnabled_ = false;
        approvedColorShader_.Reset();
    }
}

bool OrdinaryDrawAdapter::OnOwnerThread() const noexcept
{
    return owner_ == std::this_thread::get_id();
}

void OrdinaryDrawAdapter::ClearCandidate() noexcept
{
    observedShader_.Reset();
}

void OrdinaryDrawAdapter::EnterModel(const void *modelRenderable, const DrawLease &lease,
                                     std::shared_ptr<const Snapshot> snapshot)
{
    if (!OnOwnerThread())
        return;
    ClearCandidate();
    if (++depth_ != 1)
        return;
    lease_ = {};
    snapshot_.reset();
    if (!modelRenderable || lease.renderable != modelRenderable || lease.session == 0 || lease.generation == 0 ||
        lease.entitySerial == 0)
        return;
    lease_ = lease;
    snapshot_ = std::move(snapshot);
}

void OrdinaryDrawAdapter::LeaveModel() noexcept
{
    if (!OnOwnerThread() || depth_ == 0)
        return;
    ClearCandidate();
    if (--depth_ == 0)
    {
        lease_ = {};
        snapshot_.reset();
    }
}

OrdinaryStatus OrdinaryDrawAdapter::ObserveSetup(std::uint32_t returnRva, std::uint64_t rawMaterialGuid)
{
    if (!OnOwnerThread())
        return OrdinaryStatus::OutsideModel;
    ClearCandidate();
    if (depth_ != 1 || lease_.session == 0 || !immediate_)
        return OrdinaryStatus::OutsideModel;
    if (returnRva != SetupReturn)
        return OrdinaryStatus::AwaitMaterial;
    if (!rawMaterialGuid || (rawMaterialGuid != approval_.guid && rawMaterialGuid != approval_.colorPassGuid))
        return OrdinaryStatus::RejectedMaterial;
    immediate_->PSGetShader(&observedShader_, nullptr, nullptr);
    return observedShader_ ? OrdinaryStatus::AwaitDraw : OrdinaryStatus::RejectedMaterial;
}

OrdinaryDrawResult OrdinaryDrawAdapter::BeforeDraw(ID3D11DeviceContext *context, std::uint32_t returnRva,
                                                   std::uint64_t currentSession, bool indexed, unsigned count)
{
    if (!OnOwnerThread())
        return {OrdinaryStatus::OutsideModel, nullptr};
    auto expected = std::move(observedShader_);
    if (depth_ != 1 || !expected || lease_.session == 0)
        return {OrdinaryStatus::AwaitMaterial, nullptr};
    if (!context || context != immediate_.Get() || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        currentSession != lease_.session || count == 0 || returnRva != (indexed ? DrawIndexedReturn : DrawReturn))
        return {OrdinaryStatus::RejectedDraw, nullptr};
    Microsoft::WRL::ComPtr<ID3D11PixelShader> active;
    context->PSGetShader(&active, nullptr, nullptr);
    if (active.Get() != expected.Get())
        return {OrdinaryStatus::RejectedDraw, nullptr};
    Microsoft::WRL::ComPtr<ID3D11Buffer> b13;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> t127;
    context->PSGetConstantBuffers(13, 1, &b13);
    context->PSGetShaderResources(127, 1, &t127);
    if (!bindEnabled_)
        return {OrdinaryStatus::Observed, nullptr, b13 != nullptr, t127 != nullptr};
    if (b13 || t127 || expected.Get() != approvedColorShader_.Get())
        return {OrdinaryStatus::BindRejected, nullptr, b13 != nullptr, t127 != nullptr};

    const MaterialKey key{approval_.guid, lease_.entityIndex, lease_.entitySerial};
    if (!snapshot_)
        return {OrdinaryStatus::NoPacket, nullptr};
    const auto bindOrdinary = [&](const auto &packet) -> OrdinaryDrawResult {
        if (!packet)
            return {OrdinaryStatus::NoPacket, nullptr};
        auto binding = resource_heat::ScopedBinding::BindOrdinary(context, expected.Get(), &*packet, sizeof(*packet));
        return {binding ? OrdinaryStatus::Bound : OrdinaryStatus::BindRejected, std::move(binding)};
    };
    switch (approval_.packet)
    {
    case OrdinaryMaterial::Packet::SonarTint:
        return bindOrdinary(BuildOrdinarySON1(*snapshot_, lease_.session, key, lease_.generation));
    case OrdinaryMaterial::Packet::BeaconPhase:
        return bindOrdinary(BuildOrdinaryHSP1(*snapshot_, lease_.session, key));
    case OrdinaryMaterial::Packet::ScriptUV:
        return bindOrdinary(BuildOrdinaryVUV1(
            *snapshot_, lease_.session, key, lease_.generation,
            approval_.writeMask == PropertyMask(Property::Scale) ? Property::Scale : Property::Translation));
    case OrdinaryMaterial::Packet::CameraMonitor: {
        const auto values = snapshot_->Find(lease_.session, key);
        if (!values || !approval_.cameraFeed)
            return {OrdinaryStatus::NoPacket, nullptr};
        const auto slot = values->find(Property::CameraSlot);
        if (slot == values->end())
            return {OrdinaryStatus::NoPacket, nullptr};
        const auto feed = approval_.cameraFeed(context, static_cast<unsigned>(slot->second[0]));
        if (!feed)
            return {OrdinaryStatus::NoPacket, nullptr};
        const std::array<std::uint32_t, 4> command{0x31544352, 0, 0, 0};
        auto binding = resource_heat::ScopedBinding::BindTexture(context, expected.Get(), command.data(),
                                                                 static_cast<UINT>(sizeof(command)), feed.Get());
        return {binding ? OrdinaryStatus::Bound : OrdinaryStatus::BindRejected, std::move(binding)};
    }
    case OrdinaryMaterial::Packet::RPT1:
        break;
    }
    constexpr auto damageArrowMask = PropertyMask(Property::Opacity) | PropertyMask(Property::Tint);
    const auto inputs =
        approval_.writeMask == damageArrowMask
            ? BuildOrdinaryDamageArrowRPT1(*snapshot_, lease_.session, key, lease_.generation)
            : BuildOrdinaryRPT1(*snapshot_, lease_.session, key, lease_.generation, approval_.writeMask);
    if (!inputs)
        return {OrdinaryStatus::NoPacket, nullptr};
    auto binding = resource_heat::ScopedBinding::Bind(context, expected.Get(), *inputs);
    return {binding ? OrdinaryStatus::Bound : OrdinaryStatus::BindRejected, std::move(binding)};
}

} // namespace resource::materials
