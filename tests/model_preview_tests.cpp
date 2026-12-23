#include "formats/model_preview.hpp"
#include <bit>
#include <cmath>

namespace rsr
{
void test_model_preview()
{
    auto put = [](Bytes &b, std::size_t p, std::uint64_t x, int n = 4) {
        for (int i = 0; i < n; ++i)
            b.at(p + i) = static_cast<std::uint8_t>(x >> (i * 8));
    };
    auto pf = [&](Bytes &b, std::size_t p, float x) {
        put(b, p, std::bit_cast<std::uint32_t>(x));
    };
    Bytes r(1000), v(400);
    put(r, 0, 0x54534449);
    put(r, 4, 54);
    put(r, 80, r.size());
    put(r, 160, 1);
    put(r, 164, 548);
    put(r, 548 + 4, UINT32_MAX);
    pf(r, 548 + 56, 1);
    for (int k = 0; k < 3; ++k)
        pf(r, 548 + 72 + k * 4, 1);
    put(r, 208, 1);
    put(r, 212, 732);
    put(r, 736, 0x1234, 8);
    put(r, 224, 1);
    put(r, 228, 1);
    put(r, 232, 744);
    put(r, 236, 1);
    put(r, 240, 748);
    put(r, 752, 1);
    put(r, 760, 16);
    put(r, 764 + 76, 1);
    put(r, 764 + 80, 136);
    put(r, 900 + 8, 3);
    put(v, 0, 0x47567430);
    put(v, 4, 1);
    put(v, 12, v.size());
    put(v, 32, 224, 8);
    put(v, 40, 1, 8);
    put(v, 48, 296, 8);
    put(v, 56, 3, 8);
    put(v, 64, 302, 8);
    put(v, 72, 72, 8);
    put(v, 112, 374, 8);
    put(v, 120, 1, 8);
    put(v, 144, 382, 8);
    put(v, 224, 0x02000a02, 8);
    put(v, 236, 24);
    put(v, 240, 3);
    put(v, 260, 3);
    put(v, 296, 0, 2);
    put(v, 298, 1, 2);
    put(v, 300, 2, 2);
    put(v, 376, 1, 2);
    // Float3 position, packed normal, UV0; triangle XY with all normals +Z.
    put(v, 224, 0x02000a01, 8);
    for (int i = 0; i < 3; ++i)
    {
        auto p = 302 + i * 24;
        pf(v, p, i == 1 ? 1.f : 0.f);
        pf(v, p + 4, i == 2 ? 1.f : 0.f);
        put(v, p + 12, (256u << 10) | (256u << 19) | (2u << 29));
    }
    auto s = parse_studio_model_preview(r, v);
    if (s.vertices.size() != 3 || s.indices != std::vector<std::uint32_t>{0, 1, 2} || s.submeshes.size() != 1 ||
        s.materials[0].guid != 0x1234 || s.bounds_max != PreviewVec3{1, 1, 0})
        throw Error("model preview fixture mismatch");
    if (s.vertices[0].normal != PreviewVec3{0, 0, 1} || s.vertices[0].influences[0].bone != 0)
        throw Error("model preview attributes mismatch");
    {
        auto named = r;
        named.resize(1040);
        put(named, 80, named.size());
        put(named, 228, 2);
        put(named, 232, 1000);
        put(named, 1004, 1020);
        const std::string label = "Midnight";
        std::copy(label.begin(), label.end(), named.begin() + 1020);
        auto skins = parse_studio_model_preview(named, v);
        if (skins.skin_names != std::vector<std::string>{"Default", "Midnight"})
            throw Error("Native skin family names not preserved");
        put(named, 1004, UINT32_MAX);
        skins = parse_studio_model_preview(named, v);
        if (skins.skin_names[1] != "Skin 1")
            throw Error("Missing skin names must use a bounded fallback");
    }
    // Native float3 NORMAL + float4 TANGENT uses the measured0x900 frame
    // layout. Preserve exact zero/signed-zero source data, without repair.
    {
        auto frame = v;
        frame.resize(472);
        put(frame, 12, frame.size());
        put(frame, 224, 0x02000901, 8);
        put(frame, 236, 48);
        put(frame, 72, 144, 8);
        put(frame, 112, 446, 8);
        put(frame, 144, 454, 8);
        put(frame, 448, 1, 2);
        for (unsigned i = 0; i < 3; ++i)
        {
            auto q = 302 + i * 48;
            for (unsigned j = 0; j < 48; ++j)
                frame[q + j] = 0;
            pf(frame, q, i == 1 ? 1.f : 0.f);
            pf(frame, q + 4, i == 2 ? 1.f : 0.f);
            pf(frame, q + 16, -0.f);
            pf(frame, q + 32, 0.000000043706294f);
            pf(frame, q + 36, .0001165353f);
            pf(frame, q + 40, 1.f);
            pf(frame, q + 44, -1.f);
        }
        auto decoded = parse_studio_model_preview(r, frame);
        const auto &a = decoded.vertices.at(0);
        if (!a.native_float_frame || a.normal != PreviewVec3{0, 0, 0} || !std::signbit(a.normal[1]) ||
            a.native_float_tangent[2] != 1 || a.native_float_tangent[3] != -1 || decoded.indices != s.indices)
            throw Error("Native float TBN data not preserved");
        auto broken = frame;
        put(broken, 236, 24);
        bool rejected = false;
        try
        {
            (void)parse_studio_model_preview(r, broken);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        if (!rejected)
            throw Error("Float TBN accepted packed stride");
    }
    // Exact declared VG2 relative streams reuse the same native vertex decoder.
    auto later = r;
    put(later, 404, 520);
    put(later, 372, 960 - 372);
    put(later, 376, 1);
    put(later, 964, 230);
    put(later, 844, 112);
    put(later, 876, 0);
    Bytes group(230);
    put(group, 0, 0x47567430);
    put(group, 4, 1);
    put(group, 12, 1);
    put(group, 24, 8, 8);
    group[40] = 1;
    put(group, 48, 8, 8);
    put(group, 56, 0x02000a01, 8);
    put(group, 64, 72);
    put(group, 68, 3);
    put(group, 72, 80, 8);
    put(group, 80, 3, 8);
    put(group, 88, 70, 8);
    put(group, 96, 72, 8);
    put(group, 152, 0, 2);
    put(group, 154, 1, 2);
    put(group, 156, 2, 2);
    std::copy(v.begin() + 302, v.begin() + 374, group.begin() + 158);
    Asset native;
    native.version = 12;
    native.header.size = 104;
    auto layout = native_model_profile(native, later);
    auto ls = parse_studio_model_preview(later, group, layout);
    if (ls.indices != s.indices || ls.vertices.size() != 3 || ls.bounds_max != s.bounds_max ||
        ls.materials[0].guid != s.materials[0].guid)
        throw Error("Native VG2 model profile normalization mismatch");
    // Native compact metadata and VG4 streams share the same vertex decoder.
    Bytes compact(2048), compact_vg(142);
    put(compact, 8, 10, 2);
    put(compact, 116, 1, 2);
    put(compact, 118, 256, 2);
    put(compact, 120, 272, 2);
    put(compact, 256 + 10, 520 - 256, 2);
    put(compact, 272 + 116, 65535, 2);
    pf(compact, 272 + 76 + 12, 1);
    pf(compact, 272 + 64, 3);
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        const float scale = float(axis + 2);
        pf(compact, 272 + 104 + axis * 4, scale);
        pf(compact, 272 + axis * 20, 1 / scale);
    }
    pf(compact, 272 + 12, -1.5f);
    put(compact, 144, 1, 2);
    put(compact, 146, 416, 2);
    put(compact, 416, 0x1234, 8);
    put(compact, 148, 1, 2);
    put(compact, 150, 1, 2);
    put(compact, 152, 424, 2);
    put(compact, 154, 1, 2);
    put(compact, 156, 432, 2);
    put(compact, 432, 512 - 432, 2);
    put(compact, 434, 448 - 432, 2);
    put(compact, 436, 1);
    put(compact, 440, 1);
    put(compact, 448, 516 - 448, 2);
    put(compact, 450, 1, 2);
    put(compact, 452, 1, 2);
    put(compact, 456, 460 - 448, 2);
    compact[512] = 'b';
    compact[516] = 'm';
    compact[520] = 'r';
    put(compact, 600 + 4, compact_vg.size());
    put(compact, 600 + 8, compact_vg.size());
    pf(compact, 640, 100);
    compact_vg[1] = 1;
    put(compact_vg, 4, 4);
    compact_vg[8] = 1;
    put(compact_vg, 12, 4);
    put(compact_vg, 16, 0x02000a01, 8);
    put(compact_vg, 24, 3);
    put(compact_vg, 28, 24, 2);
    put(compact_vg, 32, 64 - 32);
    put(compact_vg, 36, 3);
    put(compact_vg, 40, 70 - 40);
    put(compact_vg, 44, 72);
    for (unsigned i = 0; i < 3; ++i)
        put(compact_vg, 64 + i * 2, i, 2);
    std::copy(v.begin() + 302, v.begin() + 374, compact_vg.begin() + 70);
    for (unsigned version = 16; version <= 21; ++version)
    {
        auto native = compact;
        std::fill(native.begin() + 180, native.begin() + 224, std::uint8_t(0));
        const bool wide = version >= 20;
        const unsigned field = wide ? 196 : 180;
        put(native, field, 600 - field, 2);
        put(native, field + 2, 1, 2);
        put(native, field + 4, 640 - (field + 4), 2);
        put(native, field + 6, 1, 2);
        if (version == 19)
            put(native, 200, 228, 2);
        if (wide)
        {
            put(native, 216, 244, 2);
            put(native, 176, 650 - 176, 2);
            put(native, 178, 1, 2);
            put(native, 650, 0, 2);
        }
        if (version >= 19)
        {
            put(native, 272, 65535, 2);
            put(native, wide ? 218 : 202, 700, 2);
            put(native, 700, 1, 2);
            put(native, 706, 24, 2);
            put(native, 708, 36, 2);
            put(native, 710, 52, 2);
            put(native, 712, 64, 2);
            put(native, 716, 112, 2);
            pf(native, 724, 3);
            pf(native, 748, 1);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                const float scale = float(axis + 2);
                pf(native, 812 + axis * 4, scale);
                pf(native, 764 + axis * 20, 1 / scale);
            }
            pf(native, 776, -1.5f);
        }
        Asset asset;
        asset.version = version;
        asset.header.size = 96;
        auto profile = native_model_profile(asset, native);
        auto decoded = parse_studio_model_preview(native, compact_vg, profile);
        if (decoded.indices != s.indices || decoded.bounds_max != s.bounds_max ||
            decoded.bones[0].scale != PreviewVec3{2, 3, 4} || decoded.bones[0].world[3] != 3 ||
            decoded.bones[0].inverse_bind[0] != .5f || decoded.materials[0].guid != 0x1234)
            throw Error("Compact16–21 native geometry/rest-transform profile mismatch");
    }
    {
        auto neutral = compact;
        put(neutral, 180, 600 - 180, 2);
        put(neutral, 182, 1, 2);
        put(neutral, 184, 640 - 184, 2);
        put(neutral, 186, 1, 2);
        put(neutral, 450, 2, 2);
        put(neutral, 454, 1, 2);
        put(neutral, 462, 1, 2);
        put(neutral, 482, 0, 2);
        Bytes shape(202);
        std::copy(compact_vg.begin(), compact_vg.begin() + 16, shape.begin());
        shape[8] = 2;
        std::copy(compact_vg.begin() + 16, compact_vg.begin() + 64, shape.begin() + 64);
        put(shape, 24, 17);
        put(shape, 56, 190 - 56);
        put(shape, 60, 12);
        put(shape, 80, 112 - 80);
        put(shape, 88, 118 - 88);
        put(shape, 104, 190 - 104);
        put(shape, 108, 12);
        std::copy(compact_vg.begin() + 64, compact_vg.begin() + 70, shape.begin() + 112);
        std::copy(compact_vg.begin() + 70, compact_vg.end(), shape.begin() + 118);
        put(neutral, 604, shape.size());
        put(neutral, 608, shape.size());
        Asset a;
        a.version = 16;
        a.header.size = 96;
        const auto profile = native_model_profile(a, neutral);
        auto decoded = parse_studio_model_preview(neutral, shape, profile);
        if (decoded.indices != s.indices || decoded.bounds_max != s.bounds_max || decoded.submeshes.size() != 1 ||
            decoded.warnings.empty())
            throw Error("Neutral compact base meshes must use explicit Studio IDs and ignore morph-only slots");
        bool rejected = false;
        put(shape, 108, 999999);
        try
        {
            (void)parse_studio_model_preview(neutral, shape, profile);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        if (!rejected)
            throw Error("Neutral morph payload still requires valid native extent");
    }
    auto weighted = v;
    weighted.resize(448);
    put(weighted, 12, 448);
    put(weighted, 16, 408, 8);
    put(weighted, 24, 3, 8);
    put(weighted, 64, 302, 8);
    put(weighted, 72, 96, 8);
    put(weighted, 80, 412, 8);
    put(weighted, 88, 4, 8);
    put(weighted, 112, 400, 8);
    put(weighted, 402, 1, 2);
    put(weighted, 144, 416, 8);
    put(weighted, 224, 0x02005a01, 8);
    put(weighted, 236, 32);
    for (int i = 0; i < 3; ++i)
    {
        auto p = 302 + i * 32;
        for (int k = 0; k < 32; ++k)
            weighted[p + k] = 0;
        pf(weighted, p, i == 1 ? 1.f : 0.f);
        pf(weighted, p + 4, i == 2 ? 1.f : 0.f);
        put(weighted, p + 12, 0x4ccd, 2);
        weighted[p + 16] = 0;
        weighted[p + 17] = 2;
        weighted[p + 19] = 2;
        put(weighted, p + 20, (256u << 10) | (256u << 19) | (2u << 29));
    }
    put(weighted, 412, 0x2665, 2);
    put(weighted, 414, 1, 2);
    auto ws = parse_studio_model_preview(r, weighted);
    const auto &influences = ws.vertices[0].influences;
    if (influences.size() != 3 || std::abs(influences[0].weight - 0.6000366211f) > 1e-7f ||
        std::abs(influences[1].weight - 0.299987793f) > 1e-7f || std::abs(influences[2].weight - 0.1000366211f) > 1e-7f)
        throw Error("model preview packed extra-weight quantization mismatch");
    auto empty = v;
    put(empty, 224, 0, 8);
    put(empty, 236, 0);
    put(empty, 240, 0);
    put(empty, 260, 0);
    auto es = parse_studio_model_preview(r, empty);
    if (!es.vertices.empty() || !es.indices.empty() || es.submeshes.size() != 1)
        throw Error("model preview lost empty bodygroup mesh");
    auto multi = r;
    multi.resize(1552);
    put(multi, 80, multi.size());
    put(multi, 160, 3);
    put(multi, 164, 1000);
    for (int i = 0; i < 3; ++i)
    {
        auto p = 1000 + i * 184;
        put(multi, p + 4, UINT32_MAX);
        pf(multi, p + 56, 1);
        for (int k = 0; k < 3; ++k)
            pf(multi, p + 72 + k * 4, 1);
    }
    // Native no-extra golden: two explicit inline weights, third inline bone.
    auto inlined = weighted;
    inlined.resize(464);
    put(inlined, 12, 464);
    put(inlined, 88, 0, 8);
    put(inlined, 128, 416, 8);
    put(inlined, 136, 3, 8);
    put(inlined, 268, 3);
    inlined[408] = 0;
    inlined[409] = 1;
    inlined[410] = 2;
    for (int i = 0; i < 3; ++i)
    {
        auto p = 302 + i * 32;
        put(inlined, p + 12, 0x6df2, 2);
        put(inlined, p + 14, 0x0d63, 2);
        inlined[p + 16] = 0;
        inlined[p + 17] = 1;
        inlined[p + 18] = 2;
        inlined[p + 19] = 2;
        auto l = 416 + i * 16;
        put(inlined, l, 0x3f5be7b9);
        put(inlined, l + 4, 0x3dd6273d);
        put(inlined, l + 8, 0x3d1535de);
        inlined[l + 12] = 0;
        inlined[l + 13] = 1;
        inlined[l + 14] = 2;
        inlined[l + 15] = 3;
    }
    auto is = parse_studio_model_preview(multi, inlined);
    const auto &iw = is.vertices[0].influences;
    if (iw.size() != 3 || iw[0].bone != 0 || iw[1].bone != 1 || iw[2].bone != 2 ||
        std::abs(iw[0].weight - 0.8589782715f) > 1e-7f || std::abs(iw[1].weight - 0.1046142578f) > 1e-7f ||
        std::abs(iw[2].weight - 0.0364685059f) > 1e-7f)
        throw Error("model preview inline weight golden mismatch");
    auto rigid = v;
    rigid.resize(464);
    put(rigid, 12, 464);
    put(rigid, 128, 416, 8);
    put(rigid, 136, 3, 8);
    put(rigid, 268, 3);
    for (int i = 0; i < 3; ++i)
    {
        auto p = 416 + i * 16;
        pf(rigid, p, 1);
        rigid[p + 12] = 2;
        rigid[p + 15] = 1;
    }
    auto rs = parse_studio_model_preview(multi, rigid);
    if (rs.vertices[0].influences.size() != 1 || rs.vertices[0].influences[0].bone != 2 ||
        rs.vertices[0].influences[0].weight != 1)
        throw Error("model preview rigid legacy bone mismatch");
    auto packed_multi = multi;
    put(packed_multi, 156, 0x4000);
    auto packed_rigid = rigid;
    for (int i = 0; i < 3; ++i)
        put(packed_rigid, 416 + i * 16, 32767);
    auto prs = parse_studio_model_preview(packed_multi, packed_rigid);
    if (prs.vertices[0].influences[0].bone != 2 || prs.vertices[0].influences[0].weight != 1)
        throw Error("model preview packed rigid golden mismatch");
    auto reject = [&](const Bytes &a, const Bytes &b) {
        bool failed = false;
        try
        {
            (void)parse_studio_model_preview(a, b);
        }
        catch (const Error &)
        {
            failed = true;
        }
        if (!failed)
            throw Error("model preview malformed fixture accepted");
    };
    auto bad = v;
    put(bad, 300, 3, 2);
    reject(r, bad);
    bad = v;
    put(bad, 236, UINT32_MAX);
    reject(r, bad);
    bad = v;
    put(bad, 224, 0x02000a03, 8);
    reject(r, bad);
    bad = v;
    put(bad, 376, 2, 2);
    reject(r, bad);
    bad = weighted;
    put(bad, 414, 3, 2);
    reject(r, bad);
    bad = weighted;
    put(bad, 88, 0, 8);
    reject(r, bad);
    bad = inlined;
    bad[416 + 12] = 2;
    reject(multi, bad);
    bad = inlined;
    put(bad, 136, 2, 8);
    reject(multi, bad);
    bad = rigid;
    bad[416 + 12] = 3;
    reject(multi, bad);
    bad = rigid;
    put(bad, 416, 0x7fc00000);
    reject(multi, bad);
    bad = packed_rigid;
    put(bad, 416, 32766);
    reject(packed_multi, bad);
    bad = packed_rigid;
    put(bad, 420, 1);
    reject(packed_multi, bad);
    auto br = r;
    put(br, 548 + 4, 0);
    reject(br, v);
    br = r;
    put(br, 744, 1, 2);
    reject(br, v);
    for (std::size_t n : {0u, 80u, 547u, 999u})
        reject(Bytes(r.begin(), r.begin() + n), v);
    for (std::size_t n : {0u, 223u, 295u, 399u})
        reject(r, Bytes(v.begin(), v.begin() + n));
}
}
