#pragma once
#include <DirectXMath.h>
#include <imgui.h>
#include <array>
#include <vector>
#include <string>
#include <format>
#include <cstring>
#include <cmath>
#include <cstdint>
namespace rsr::alpha
{
using namespace DirectX;
// Small original adapters for our unchanged Alpha attachment diagnostics.
struct Vec3
{
    float x = 0, y = 0, z = 0;
    XMVECTOR AsXMVector() const { return XMVectorSet(x, y, z, 0); }
};
struct Quat
{
    float x = 0, y = 0, z = 0, w = 1;
};
struct DXAttachment_t
{
    std::string name;
    int bone = -1;
    unsigned flags = 0;
    std::array<float, 12> local{};
};
struct DXBone_t
{
    const char *name = nullptr;
    int parent = -1;
    Vec3 pos, scale{1, 1, 1};
    Quat quat;
};
struct CDXDrawData
{
    std::vector<DXAttachment_t> attachments;
    std::vector<DXBone_t> bones;
    bool attachmentsEnabled = false, showAttachments = true, attachmentLabels = true, showBones = false,
         boneAxes = false, boneLabels = false;
    float attachmentAxisLength = 5;
    int selectedAttachment = -1, selectedBone = -1, hoveredBone = -1;
    float jointRadius = 0, lineWidth = 0;
    Vec3 position, viewmodelOffset;
};
struct ModelParsedData_t
{
    struct Attachment
    {
        const float *localmatrix;
        const char *name;
        int localbone;
        unsigned flags;
    };
    std::vector<Attachment> attachments;
    int numAttachments = 0;
    const Attachment *pAttachment(int i) const { return &attachments.at(i); }
};
}
