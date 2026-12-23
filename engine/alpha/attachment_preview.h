#pragma once
#include "engine/alpha/preview_facade.hpp"
#include <algorithm>

namespace rsr::alpha
{

// Read-only visual diagnostics. Never alter model/rig/attachment data.
inline void Preview_InitAttachments(CDXDrawData &draw, const ModelParsedData_t &parsed)
{
    draw.attachments.clear();
    for (int i = 0; i < parsed.numAttachments; ++i)
    {
        const auto *a = parsed.pAttachment(i);
        if (!a->localmatrix)
            continue;
        DXAttachment_t item;
        item.name = a->name ? a->name : "Unnamed attachment";
        item.bone = a->localbone;
        item.flags = a->flags;
        memcpy(item.local.data(), a->localmatrix, sizeof(float) * 12);
        draw.attachments.push_back(std::move(item));
    }
}

inline void Preview_AttachmentControls(CDXDrawData &draw)
{
    ImGui::Checkbox("Enable attachment points", &draw.attachmentsEnabled);
    if (!draw.attachmentsEnabled)
        return;
    if (!ImGui::CollapsingHeader(
            std::format("Attachment points ({})###AttachmentPoints", draw.attachments.size()).c_str()))
        return;
    if (draw.attachments.empty())
    {
        ImGui::TextDisabled("No attachment points stored in this asset.");
        return;
    }
    ImGui::Checkbox("Show attachment axes", &draw.showAttachments);
    ImGui::SameLine();
    ImGui::Checkbox("Names", &draw.attachmentLabels);
    ImGui::DragFloat("Axis length", &draw.attachmentAxisLength, 0.1f, 0.1f, 1000.0f, "%.1f");
    ImGui::TextDisabled("X red / Y green / Z blue. Axes follow the posed parent bone.");
    const char *selected = draw.selectedAttachment >= 0 && size_t(draw.selectedAttachment) < draw.attachments.size()
                               ? draw.attachments[draw.selectedAttachment].name.c_str()
                               : "All attachment points";
    if (ImGui::BeginCombo("Attachment", selected))
    {
        if (ImGui::Selectable("All attachment points", draw.selectedAttachment == -1))
            draw.selectedAttachment = -1;
        for (size_t i = 0; i < draw.attachments.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(draw.attachments[i].name.c_str(), draw.selectedAttachment == int(i)))
            {
                draw.selectedAttachment = int(i);
                draw.showAttachments = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (draw.selectedAttachment >= 0 && size_t(draw.selectedAttachment) < draw.attachments.size())
    {
        const auto &a = draw.attachments[draw.selectedAttachment];
        if (a.bone < 0 || size_t(a.bone) >= draw.bones.size())
            ImGui::TextColored(ImVec4(1, .2f, .2f, 1), "Invalid parent bone: %d", a.bone);
        else
            ImGui::Text("Parent: %s (%d)", draw.bones[a.bone].name, a.bone);
        ImGui::Text("Bone-local position: %.3f, %.3f, %.3f", a.local[3], a.local[7], a.local[11]);
        ImGui::Text("Flags: 0x%X", a.flags);
    }
}

namespace PreviewDebug
{
inline XMMATRIX AttachmentLocal(const DXAttachment_t &a)
{
    const auto &m = a.local;
    return XMMATRIX(m[0], m[4], m[8], 0, m[1], m[5], m[9], 0, m[2], m[6], m[10], 0, m[3], m[7], m[11], 1);
}

// Iterative parent traversal tolerates unsorted parents; invalid/cyclic branches
// are omitted rather than recursed indefinitely or read out of bounds.
inline std::vector<XMMATRIX> BoneWorld(const std::vector<DXBone_t> &bones, std::vector<bool> &valid)
{
    std::vector<XMMATRIX> world(bones.size(), XMMatrixIdentity());
    valid.assign(bones.size(), false);
    std::vector<uint8_t> state(bones.size());
    for (size_t start = 0; start < bones.size(); ++start)
    {
        if (state[start])
            continue;
        std::vector<size_t> chain;
        int at = int(start);
        while (at >= 0 && size_t(at) < bones.size() && !state[at])
        {
            state[at] = 1;
            chain.push_back(size_t(at));
            at = bones[at].parent;
        }
        bool good = at == -1 || (at >= 0 && size_t(at) < bones.size() && state[at] == 2 && valid[at]);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        {
            const auto i = *it;
            const auto &b = bones[i];
            XMMATRIX local = XMMatrixScaling(b.scale.x, b.scale.y, b.scale.z) *
                             XMMatrixRotationQuaternion(XMVectorSet(b.quat.x, b.quat.y, b.quat.z, b.quat.w)) *
                             XMMatrixTranslation(b.pos.x, b.pos.y, b.pos.z);
            world[i] = b.parent == -1 ? local : good ? local * world[b.parent] : local;
            for (int row = 0; row < 4; ++row)
                good = good && !XMVector4IsNaN(world[i].r[row]) && !XMVector4IsInfinite(world[i].r[row]);
            valid[i] = good;
            state[i] = 2;
        }
    }
    return world;
}

inline void Overlay(const CDXDrawData &draw, ImVec2 minimum, ImVec2 maximum, ImVec2 viewportOffset, ImVec2 viewportSize,
                    FXMMATRIX view, CXMMATRIX projection)
{
    const bool boneLayer =
        draw.showBones || draw.boneAxes || draw.boneLabels || draw.selectedBone >= 0 || draw.hoveredBone >= 0;
    if (!boneLayer && !(draw.attachmentsEnabled && (draw.showAttachments || draw.attachmentLabels)))
        return;
    std::vector<bool> valid;
    const auto bones = BoneWorld(draw.bones, valid);
    const auto offset = XMVectorAdd(draw.position.AsXMVector(), draw.viewmodelOffset.AsXMVector());
    const XMMATRIX vp = XMMatrixTranslationFromVector(offset) * view * projection;
    auto project = [&](FXMVECTOR point, ImVec2 &result) {
        XMFLOAT4 clip;
        XMStoreFloat4(&clip, XMVector4Transform(XMVectorSetW(point, 1), vp));
        if (!std::isfinite(clip.w) || clip.w <= 0.00001f || clip.z < 0 || clip.z > clip.w)
            return false;
        result = ImVec2(minimum.x + viewportOffset.x + (clip.x / clip.w + 1) * .5f * viewportSize.x,
                        minimum.y + viewportOffset.y + (1 - clip.y / clip.w) * .5f * viewportSize.y);
        return std::isfinite(result.x) && std::isfinite(result.y);
    };
    auto *painter = ImGui::GetWindowDrawList();
    painter->PushClipRect(minimum, maximum, true);
    // Marker sizes are caller-supplied screen pixels (DPI-scaled UI metrics), so joints stay
    // readable and clickable at any zoom. Selected and hovered bones are enlarged by half.
    const auto stateColour = [&](int bone) {
        return draw.selectedBone == bone  ? IM_COL32(255, 210, 40, 255)
               : draw.hoveredBone == bone ? IM_COL32(255, 255, 255, 255)
                                          : IM_COL32(120, 220, 255, 255);
    };
    const float textSize = ImGui::GetTextLineHeight();
    if (boneLayer)
        for (int pass = 0; pass < 2; ++pass)
            for (size_t i = 0; i < bones.size(); ++i)
            {
                // Pass 0 draws every bone, pass 1 redraws the selected and hovered bones on top.
                const bool focus = draw.selectedBone == int(i) || draw.hoveredBone == int(i);
                if (!valid[i] || (pass == 1 && !focus))
                    continue;
                ImVec2 point;
                if (!project(bones[i].r[3], point))
                    continue;
                const auto colour = stateColour(int(i));
                const int parent = draw.bones[i].parent;
                ImVec2 parentPoint;
                // A link leaves its parent joint, so it takes the parent's state colour.
                const bool parentFocus = parent == draw.selectedBone || parent == draw.hoveredBone;
                if (draw.showBones && parent >= 0 && valid[parent] && (pass == 0 || parentFocus) &&
                    project(bones[parent].r[3], parentPoint))
                    painter->AddLine(parentPoint, point, stateColour(parent),
                                     parentFocus ? draw.lineWidth * 1.5f : draw.lineWidth);
                if (pass == 0 && focus)
                    continue;
                if (draw.showBones || focus)
                {
                    const float jointRadius = focus ? draw.jointRadius * 1.5f : draw.jointRadius;
                    painter->AddCircleFilled(point, jointRadius, colour);
                    painter->AddCircle(point, jointRadius, IM_COL32(0, 0, 0, 170), 0, draw.lineWidth * .5f);
                }
                if (draw.boneAxes || focus)
                {
                    // Screen-sized gizmo: one world unit per axis is projected, then all three share one
                    // scale so the relative foreshortening still shows the bone's orientation.
                    ImVec2 ends[3];
                    bool ok[3]{};
                    float longest = 0;
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (!project(XMVectorAdd(bones[i].r[3], XMVector3Normalize(bones[i].r[axis])), ends[axis]))
                            continue;
                        ends[axis] = ImVec2(ends[axis].x - point.x, ends[axis].y - point.y);
                        longest = std::max(longest, std::hypot(ends[axis].x, ends[axis].y));
                        ok[axis] = true;
                    }
                    if (longest > 0)
                    {
                        const float scale = textSize * (focus ? 2.5f : 1.25f) / longest;
                        const ImU32 colours[] = {IM_COL32(255, 70, 70, 255), IM_COL32(80, 235, 90, 255),
                                                 IM_COL32(90, 150, 255, 255)};
                        for (int axis = 0; axis < 3; ++axis)
                            if (ok[axis])
                                painter->AddLine(point,
                                                 ImVec2(point.x + ends[axis].x * scale, point.y + ends[axis].y * scale),
                                                 colours[axis], focus ? draw.lineWidth * 1.5f : draw.lineWidth);
                    }
                }
                if ((draw.boneLabels || focus) && draw.bones[i].name)
                {
                    const ImVec2 at(point.x + textSize * .5f, point.y - textSize * .5f);
                    painter->AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), draw.bones[i].name);
                    painter->AddText(at, focus ? colour : IM_COL32(230, 236, 242, 255), draw.bones[i].name);
                }
            }
    if (draw.attachmentsEnabled && (draw.showAttachments || draw.attachmentLabels))
        for (size_t i = 0; i < draw.attachments.size(); ++i)
        {
            if (draw.selectedAttachment >= 0 && draw.selectedAttachment != int(i))
                continue;
            const auto &a = draw.attachments[i];
            if (a.bone < 0 || size_t(a.bone) >= bones.size() || !valid[a.bone])
                continue;
            const XMMATRIX matrix = AttachmentLocal(a) * bones[a.bone];
            ImVec2 origin;
            if (!project(matrix.r[3], origin))
                continue;
            const ImU32 colours[] = {IM_COL32(255, 70, 70, 255), IM_COL32(80, 235, 90, 255),
                                     IM_COL32(90, 150, 255, 255)};
            const char *names[] = {"X", "Y", "Z"};
            if (draw.showAttachments)
                for (int axis = 0; axis < 3; ++axis)
                {
                    const XMVECTOR direction = XMVector3Normalize(matrix.r[axis]);
                    ImVec2 end;
                    if (project(
                            XMVectorMultiplyAdd(direction, XMVectorReplicate(draw.attachmentAxisLength), matrix.r[3]),
                            end))
                    {
                        painter->AddLine(origin, end, colours[axis], draw.lineWidth);
                        painter->AddText(end, colours[axis], names[axis]);
                    }
                }
            // Same caller-supplied DPI-scaled marker metrics as the bone joints.
            if (draw.showAttachments)
                painter->AddCircleFilled(origin, draw.jointRadius, IM_COL32_WHITE);
            if (draw.attachmentLabels)
                painter->AddText(ImVec2(origin.x + textSize * .25f, origin.y + textSize * .25f), IM_COL32_WHITE,
                                 a.name.c_str());
        }
    painter->PopClipRect();
}

// Nearest projected bone joint to a screen point within radius pixels; -1 when none.
inline int PickBone(const CDXDrawData &draw, ImVec2 minimum, ImVec2 maximum, ImVec2 viewportOffset, ImVec2 viewportSize,
                    FXMMATRIX view, CXMMATRIX projection, ImVec2 mouse, float radius)
{
    if (mouse.x < minimum.x || mouse.y < minimum.y || mouse.x >= maximum.x || mouse.y >= maximum.y)
        return -1;
    std::vector<bool> valid;
    const auto bones = BoneWorld(draw.bones, valid);
    const auto offset = XMVectorAdd(draw.position.AsXMVector(), draw.viewmodelOffset.AsXMVector());
    const XMMATRIX vp = XMMatrixTranslationFromVector(offset) * view * projection;
    if (!std::isfinite(radius) || radius <= 0)
        return -1;
    std::vector<ImVec2> points(bones.size());
    std::vector<bool> shown(bones.size());
    int best = -1;
    float bestDistance = radius * radius;
    for (size_t i = 0; i < bones.size(); ++i)
    {
        if (!valid[i])
            continue;
        XMFLOAT4 clip;
        XMStoreFloat4(&clip, XMVector4Transform(XMVectorSetW(bones[i].r[3], 1), vp));
        if (!std::isfinite(clip.w) || clip.w <= 0.00001f || clip.z < 0 || clip.z > clip.w)
            continue;
        points[i] = ImVec2(minimum.x + viewportOffset.x + (clip.x / clip.w + 1) * .5f * viewportSize.x,
                           minimum.y + viewportOffset.y + (1 - clip.y / clip.w) * .5f * viewportSize.y);
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y))
            continue;
        shown[i] = true;
        const float x = points[i].x - mouse.x, y = points[i].y - mouse.y, distance = x * x + y * y;
        if (distance <= bestDistance)
        {
            bestDistance = distance;
            best = int(i);
        }
    }
    if (best >= 0)
        return best;
    // No joint in range: the nearest visible link picks the bone it leaves (its parent).
    for (size_t i = 0; i < bones.size(); ++i)
    {
        const int parent = draw.bones[i].parent;
        if (!shown[i] || parent < 0 || size_t(parent) >= bones.size() || !shown[size_t(parent)])
            continue;
        const ImVec2 a = points[size_t(parent)], b = points[i];
        const float dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
        if (!(length > 0))
            continue;
        const float t = std::clamp(((mouse.x - a.x) * dx + (mouse.y - a.y) * dy) / length, 0.f, 1.f);
        const float x = a.x + dx * t - mouse.x, y = a.y + dy * t - mouse.y, distance = x * x + y * y;
        if (distance <= bestDistance)
        {
            bestDistance = distance;
            best = parent;
        }
    }
    return best;
}
}

} // namespace rsr::alpha
