#include "formats/tf2_model_preview.hpp"
#include <bit>
namespace rsr
{
namespace
{
void ensure_tf2(bool value, const char *why)
{
    if (!value)
        throw Error(std::string("TF2 model test: ") + why);
}
void put_tf2(Bytes &b, std::size_t at, std::uint64_t value, unsigned width = 4)
{
    for (unsigned i = 0; i < width; ++i)
        b.at(at + i) = std::uint8_t(value >> (8 * i));
}
void float_tf2(Bytes &b, std::size_t at, float value)
{
    put_tf2(b, at, std::bit_cast<std::uint32_t>(value));
}
void text_tf2(Bytes &b, std::size_t at, std::string_view text)
{
    std::copy(text.begin(), text.end(), b.begin() + at);
}
Bytes tf2_fixture()
{
    Bytes mdl(1536);
    put_tf2(mdl, 0, 0x54534449);
    put_tf2(mdl, 4, 53);
    put_tf2(mdl, 8, 0x12345678);
    text_tf2(mdl, 16, "models/test.mdl");
    put_tf2(mdl, 160, 1);
    put_tf2(mdl, 164, 768);
    put_tf2(mdl, 768, 244);
    put_tf2(mdl, 772, UINT32_MAX);
    float_tf2(mdl, 768 + 56, 1);
    for (unsigned i = 0; i < 3; ++i)
    {
        float_tf2(mdl, 768 + 72 + i * 4, 1);
        float_tf2(mdl, 768 + 120 + i * 20, 1);
    }
    text_tf2(mdl, 1012, "root");
    put_tf2(mdl, 208, 1);
    put_tf2(mdl, 212, 1024);
    put_tf2(mdl, 1024, 44);
    text_tf2(mdl, 1068, "surface");
    put_tf2(mdl, 216, 1);
    put_tf2(mdl, 220, 1408);
    put_tf2(mdl, 1408, 1412);
    text_tf2(mdl, 1412, "models/test/");
    put_tf2(mdl, 224, 1);
    put_tf2(mdl, 228, 1);
    put_tf2(mdl, 232, 1472);
    put_tf2(mdl, 236, 1);
    put_tf2(mdl, 240, 1088);
    put_tf2(mdl, 1088, 280);
    put_tf2(mdl, 1092, 1);
    put_tf2(mdl, 1096, 1);
    put_tf2(mdl, 1100, 16);
    text_tf2(mdl, 1104, "mesh");
    put_tf2(mdl, 1104 + 72, 1);
    put_tf2(mdl, 1104 + 76, 148);
    put_tf2(mdl, 1104 + 80, 3);
    put_tf2(mdl, 1252 + 8, 3);
    text_tf2(mdl, 1368, "body");
    Bytes vvd(208);
    put_tf2(vvd, 0, 0x56534449);
    put_tf2(vvd, 4, 4);
    put_tf2(vvd, 8, 0x12345678);
    put_tf2(vvd, 12, 1);
    put_tf2(vvd, 16, 3);
    put_tf2(vvd, 56, 64);
    put_tf2(vvd, 60, 208);
    const float positions[3][3] = {{1, 2, 3}, {4, 5, 6}, {-1, -2, -3}};
    for (unsigned v = 0; v < 3; ++v)
    {
        const auto at = 64 + v * 48;
        float_tf2(vvd, at, 1);
        vvd[at + 15] = 1;
        for (unsigned k = 0; k < 3; ++k)
            float_tf2(vvd, at + 16 + k * 4, positions[v][k]);
        float_tf2(vvd, at + 36, 1);
        float_tf2(vvd, at + 40, float(v == 1));
        float_tf2(vvd, at + 44, float(v == 2));
    }
    Bytes vtx(182);
    put_tf2(vtx, 0, 7);
    put_tf2(vtx, 16, 0x12345678);
    put_tf2(vtx, 20, 1);
    put_tf2(vtx, 24, 36);
    put_tf2(vtx, 28, 1);
    put_tf2(vtx, 32, 44);
    put_tf2(vtx, 44, 1);
    put_tf2(vtx, 48, 8);
    put_tf2(vtx, 52, 1);
    put_tf2(vtx, 56, 8);
    put_tf2(vtx, 60, 1);
    put_tf2(vtx, 64, 12);
    put_tf2(vtx, 72, 1);
    put_tf2(vtx, 76, 9);
    put_tf2(vtx, 81, 3);
    put_tf2(vtx, 85, 33);
    put_tf2(vtx, 89, 3);
    put_tf2(vtx, 93, 60);
    put_tf2(vtx, 97, 1);
    put_tf2(vtx, 101, 66);
    for (unsigned i = 0; i < 3; ++i)
    {
        put_tf2(vtx, 114 + i * 9 + 4, i, 2);
        put_tf2(vtx, 141 + i * 2, i, 2);
    }
    put_tf2(vtx, 147, 3);
    put_tf2(vtx, 155, 3);
    put_tf2(vtx, 163, 1, 2);
    vtx[165] = 1;
    put_tf2(mdl, 432, mdl.size());
    put_tf2(mdl, 448, vvd.size());
    mdl.insert(mdl.end(), vvd.begin(), vvd.end());
    put_tf2(mdl, 428, mdl.size());
    put_tf2(mdl, 444, vtx.size());
    mdl.insert(mdl.end(), vtx.begin(), vtx.end());
    put_tf2(mdl, 80, mdl.size());
    return mdl;
}
Bytes tf1_fixture()
{
    Bytes mdl(2048);
    put_tf2(mdl, 0, 0x54534449);
    put_tf2(mdl, 4, 52);
    put_tf2(mdl, 8, 0x12345678);
    text_tf2(mdl, 12, "models/tf1_test.mdl");
    put_tf2(mdl, 76, mdl.size());
    put_tf2(mdl, 156, 2);
    put_tf2(mdl, 160, 512);
    for (unsigned i = 0; i < 2; ++i)
    {
        const unsigned at = 512 + i * 216;
        put_tf2(mdl, at, (i ? 968 : 960) - at);
        put_tf2(mdl, at + 4, i ? 0 : UINT32_MAX);
        float_tf2(mdl, at + 56, 1);
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const float scale = i ? float(axis + 2) : 1;
            float_tf2(mdl, at + 188 + axis * 4, scale);
            float_tf2(mdl, at + 96 + axis * 20, 1 / scale);
            if (i)
            {
                float_tf2(mdl, at + 32 + axis * 4, float(axis + 7));
                float_tf2(mdl, at + 108 + axis * 16, -float(axis + 7) / scale);
            }
        }
    }
    text_tf2(mdl, 960, "root");
    text_tf2(mdl, 968, "child");
    put_tf2(mdl, 204, 2);
    put_tf2(mdl, 208, 1000);
    put_tf2(mdl, 1000, 128);
    put_tf2(mdl, 1064, 128);
    text_tf2(mdl, 1128, "first");
    text_tf2(mdl, 1192, "second");
    put_tf2(mdl, 212, 1);
    put_tf2(mdl, 216, 1860);
    put_tf2(mdl, 1860, 1870);
    text_tf2(mdl, 1870, "models/tf1/");
    put_tf2(mdl, 220, 2);
    put_tf2(mdl, 224, 1);
    put_tf2(mdl, 228, 1950);
    put_tf2(mdl, 1950, 1, 2);
    put_tf2(mdl, 1952, 0, 2);
    put_tf2(mdl, 232, 1);
    put_tf2(mdl, 236, 1408);
    put_tf2(mdl, 1408, 1800 - 1408);
    put_tf2(mdl, 1412, 1);
    put_tf2(mdl, 1416, 1);
    put_tf2(mdl, 1420, 16);
    text_tf2(mdl, 1424, "tf1_body");
    put_tf2(mdl, 1424 + 72, 1);
    put_tf2(mdl, 1424 + 76, 148);
    put_tf2(mdl, 1424 + 80, 3);
    put_tf2(mdl, 1572 + 8, 3);
    text_tf2(mdl, 1800, "body");
    return mdl;
}
}
void test_tf1_model_preview()
{
    auto mdl = tf1_fixture(), donor = tf2_fixture();
    const View v{donor};
    auto vd = v.slice(v.u32(432), v.u32(448)), xt = v.slice(v.u32(428), v.u32(444));
    Bytes vvd(vd.bytes.begin(), vd.bytes.end()), vtx(xt.bytes.begin(), xt.bytes.end());
    float_tf2(vvd, 64 + 48, .5f);
    float_tf2(vvd, 64 + 48 + 4, .5f);
    vvd[64 + 48 + 13] = 1;
    vvd[64 + 48 + 15] = 2;
    auto result = parse_tf2_model_preview(mdl, {vtx, vvd, {}});
    ensure_tf2(result.name == "models/tf1_test.mdl" && result.bones.size() == 2 && result.bones[1].name == "child",
               "native IDST52 name/bone216 profile");
    ensure_tf2(result.bones[1].scale == PreviewVec3{2, 3, 4} && result.bones[1].world[3] == 7 &&
                   result.bones[1].inverse_bind[0] == .5f,
               "native TF1 scale188 and inverse96");
    ensure_tf2(result.materials.size() == 2 && result.materials[1].name == "second" &&
                   result.skin_families[0] == std::vector<std::uint16_t>{1, 0},
               "native TF1 texture64 and skin headers");
    ensure_tf2(result.material_search_paths == std::vector<std::string>{"models/tf1/"} && result.vertices.size() == 3 &&
                   result.indices == std::vector<std::uint32_t>{0, 1, 2},
               "TF1 companions and shared vertex/index contracts");
    ensure_tf2(result.vertices[1].influences.size() == 2 && result.vertices[1].influences[1].bone == 1 &&
                   result.vertices[1].influences[1].weight == .5f,
               "TF1 all native VVD influences retained");
    ensure_tf2(!tf2_model_preview_blocker(mdl).empty(), "TF1 missing exact companions diagnostic");
    vvd[8] ^= 1;
    ensure_tf2(!tf2_model_preview_blocker(mdl, {vtx, vvd, {}}).empty(), "TF1 companion checksum guard");
}
void test_tf2_model_preview()
{
    test_tf1_model_preview();
    auto bytes = tf2_fixture();
    {
        const View original{bytes};
        Bytes mdl(bytes.begin(), bytes.begin() + 1536);
        const auto vd = original.slice(original.u32(432), original.u32(448)).bytes,
                   xt = original.slice(original.u32(428), original.u32(444)).bytes;
        Bytes vvd(vd.begin(), vd.end()), vtx(xt.begin(), xt.end());
        put_tf2(mdl, 4, 54);
        put_tf2(mdl, 80, mdl.size());
        std::copy(bytes.begin() + 768 + 120, bytes.begin() + 768 + 168, mdl.begin() + 768 + 84);
        put_tf2(mdl, 1028, 0xabcdef, 8);
        put_tf2(mdl, 1104 + 76, 1);
        put_tf2(mdl, 1104 + 80, 136);
        put_tf2(mdl, 1104 + 84, 3);
        put_tf2(mdl, 1104 + 88, 0);
        put_tf2(mdl, 1104 + 128, 0);
        put_tf2(mdl, 1104 + 132, 0);
        std::fill(mdl.begin() + 1240, mdl.begin() + 1332, std::uint8_t(0));
        put_tf2(mdl, 1240 + 8, 3);
        const auto native = parse_rpak_mdl8_components(mdl, {vtx, vvd, {}});
        ensure_tf2(native.indices == std::vector<std::uint32_t>{0, 1, 2} &&
                       native.vertices[1].position == PreviewVec3{4, 5, 6} && native.materials[0].guid == 0xabcdef,
                   "MDL8 exact in-memory components reuse native VTX/VVD decoder");
        ensure_tf2(native.bones[0].inverse_bind[0] == 1 && native.bones[0].inverse_bind[10] == 1,
                   "MDL8 bone184 inverse84 facade");
        mdl.resize(2400);
        put_tf2(mdl, 80, mdl.size());
        put_tf2(mdl, 156, 0x4000);
        put_tf2(mdl, 160, 4);
        put_tf2(mdl, 164, 1536);
        for (unsigned i = 0; i < 4; ++i)
        {
            const unsigned at = 1536 + i * 184;
            put_tf2(mdl, at, 2300 + i * 8 - at);
            put_tf2(mdl, at + 4, UINT32_MAX);
            float_tf2(mdl, at + 56, 1);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                float_tf2(mdl, at + 72 + axis * 4, 1);
                float_tf2(mdl, at + 84 + axis * 20, 1);
            }
            text_tf2(mdl, 2300 + i * 8, "b" + std::to_string(i));
        }
        Bytes vvw(48);
        put_tf2(vvw, 0, 0x12345678);
        put_tf2(vvw, 4, 1);
        put_tf2(vvw, 8, 3);
        put_tf2(vvw, 40, 44);
        put_tf2(vvw, 44, 8192, 2);
        put_tf2(vvw, 46, 3, 2);
        for (unsigned i = 0; i < 3; ++i)
        {
            const auto at = 64 + i * 48;
            std::fill(vvd.begin() + at, vvd.begin() + at + 16, std::uint8_t(0));
            for (unsigned j = 0; j < 3; ++j)
            {
                put_tf2(vvd, at + j * 2, 8192, 2);
                vvd[at + 12 + j] = std::uint8_t(j);
            }
            vvd[at + 15] = 4;
        }
        const auto weighted = parse_rpak_mdl8_components(mdl, {vtx, vvd, {}, vvw});
        ensure_tf2(weighted.vertices[0].influences.size() == 4 && weighted.vertices[0].influences[3].bone == 3 &&
                       weighted.vertices[0].influences[3].weight == 8192.f / 32767.f,
                   "MDL8 packed VVD/VVW retains every native influence");
        bool rejected = false;
        try
        {
            (void)parse_rpak_mdl8_components(mdl, {vtx, vvd, {}});
        }
        catch (const Error &)
        {
            rejected = true;
        }
        ensure_tf2(rejected, "MDL8 missing declared extra-weight companion guarded");
    }
    auto out = parse_tf2_model_preview(bytes);
    ensure_tf2(out.vertices.size() == 3 && out.indices == std::vector<std::uint32_t>{0, 1, 2},
               "native VTX original mesh remap");
    ensure_tf2(out.vertices[1].position == PreviewVec3{4, 5, 6} && out.vertices[1].uv == std::array<float, 2>{1, 0},
               "VVD positions and UV");
    ensure_tf2(out.bones.size() == 1 && out.bones[0].name == "root" && out.bones[0].world[0] == 1 &&
                   out.bones[0].inverse_bind[10] == 1,
               "native skeleton matrices");
    ensure_tf2(out.materials[0].name == "surface" &&
                   out.material_search_paths == std::vector<std::string>{"models/test/"},
               "material identity and search order");
    View view{bytes};
    Bytes vvd(view.slice(view.u32(432), view.u32(448)).bytes.begin(),
              view.slice(view.u32(432), view.u32(448)).bytes.end()),
        vtx(view.slice(view.u32(428), view.u32(444)).bytes.begin(),
            view.slice(view.u32(428), view.u32(444)).bytes.end());
    put_tf2(bytes, 448, 0);
    put_tf2(bytes, 444, 0);
    ensure_tf2(!tf2_model_preview_blocker(bytes).empty(), "missing companion diagnostic");
    auto external = parse_tf2_model_preview(bytes, {vtx, vvd, {}});
    ensure_tf2(external.indices == out.indices && external.vertices[2].position == out.vertices[2].position,
               "external companion geometry equality");
    vvd[8] ^= 1;
    ensure_tf2(!tf2_model_preview_blocker(bytes, {vtx, vvd, {}}).empty(), "companion checksum guard");
    vvd[8] ^= 1;
    put_tf2(vtx, 118, 65535, 2);
    ensure_tf2(!tf2_model_preview_blocker(bytes, {vtx, vvd, {}}).empty(), "out of range original vertex guard");
    auto bad = tf2_fixture();
    put_tf2(bad, 772, 1);
    ensure_tf2(!tf2_model_preview_blocker(bad).empty(), "invalid bone parent guard");
}
}
