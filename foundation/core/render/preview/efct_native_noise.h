// Shared native EFCT noise / atan2 data and kernels (single copy for every operator family).
// Static S3 data:
//   permutations, vector bits, scalar noise,
// atan2 table (241 doubles). Kernels: scalar noise core, turbulent vector
//   noise, finite-input atan2. SSE scalar ops keep float results bit-identical.
#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <xmmintrin.h>
namespace EfctNative::Noise
{
inline constexpr std::array<uint8_t, 256> permX{
    66,  147, 106, 213, 89,  115, 239, 25,  171, 175, 9,   114, 141, 226, 118, 128, 41,  208, 4,   56,  180, 248,
    43,  82,  246, 219, 94,  245, 133, 131, 222, 103, 160, 130, 168, 145, 238, 38,  23,  6,   236, 67,  99,  2,
    70,  232, 80,  209, 1,   3,   68,  65,  102, 210, 13,  73,  55,  252, 187, 170, 22,  36,  52,  181, 117, 163,
    46,  79,  166, 224, 148, 75,  113, 95,  156, 185, 220, 164, 51,  142, 161, 35,  206, 251, 45,  136, 197, 190,
    132, 32,  218, 127, 63,  27,  137, 93,  242, 20,  189, 108, 183, 122, 139, 191, 249, 253, 87,  98,  69,  0,
    144, 64,  24,  214, 97,  116, 158, 42,  107, 15,  53,  212, 83,  111, 152, 240, 74,  237, 62,  77,  205, 149,
    26,  151, 178, 204, 91,  176, 234, 49,  154, 203, 33,  221, 125, 134, 165, 124, 86,  39,  37,  60,  150, 157,
    179, 109, 110, 44,  159, 153, 5,   100, 10,  207, 40,  186, 96,  215, 143, 162, 230, 184, 101, 54,  174, 247,
    76,  59,  241, 223, 192, 84,  104, 78,  169, 146, 138, 30,  48,  85,  233, 19,  29,  92,  126, 17,  199, 250,
    31,  81,  188, 225, 28,  112, 88,  11,  182, 173, 211, 129, 194, 172, 14,  120, 200, 167, 135, 12,  177, 227,
    229, 155, 201, 61,  105, 195, 193, 244, 235, 58,  8,   196, 123, 254, 16,  18,  50,  121, 71,  243, 90,  57,
    202, 119, 255, 47,  7,   198, 228, 21,  217, 216, 231, 140, 72,  34};
inline constexpr std::array<uint8_t, 256> permY{
    123, 108, 201, 64,  40,  75,  24,  221, 137, 110, 191, 142, 9,   69,  230, 83,  7,   247, 51,  54,  115, 133,
    180, 248, 109, 116, 62,  99,  251, 55,  89,  253, 65,  106, 228, 167, 131, 132, 58,  143, 97,  102, 163, 202,
    149, 234, 12,  117, 174, 94,  121, 74,  32,  113, 20,  60,  159, 182, 204, 29,  244, 118, 3,   178, 255, 38,
    6,   114, 36,  93,  30,  134, 213, 90,  245, 209, 88,  232, 162, 125, 84,  166, 70,  136, 208, 231, 27,  71,
    157, 80,  76,  0,   170, 225, 203, 176, 33,  161, 196, 128, 252, 236, 246, 2,   138, 1,   250, 197, 77,  243,
    218, 242, 19,  164, 68,  212, 14,  237, 144, 63,  46,  103, 177, 188, 85,  223, 8,   160, 222, 4,   216, 219,
    35,  15,  44,  23,  126, 127, 100, 226, 235, 37,  168, 101, 49,  22,  11,  73,  61,  135, 111, 183, 72,  96,
    185, 239, 82,  18,  50,  155, 186, 153, 17,  233, 146, 156, 107, 5,   254, 10,  192, 198, 148, 207, 104, 13,
    124, 48,  95,  129, 120, 206, 199, 81,  249, 91,  150, 210, 119, 240, 122, 194, 92,  34,  28,  205, 175, 227,
    179, 220, 140, 152, 79,  26,  195, 47,  66,  173, 169, 241, 53,  184, 187, 145, 112, 238, 214, 147, 98,  171,
    229, 200, 151, 25,  67,  78,  189, 217, 130, 224, 57,  172, 59,  41,  43,  16,  105, 158, 165, 21,  45,  56,
    141, 139, 215, 190, 86,  42,  52,  39,  87,  181, 31,  154, 193, 211};
inline constexpr std::array<uint8_t, 256> permZ{
    97,  65,  96,  25,  122, 26,  219, 85,  148, 251, 102, 0,   140, 130, 136, 213, 138, 60,  236, 52,  178, 131,
    115, 183, 144, 78,  147, 168, 39,  45,  169, 70,  57,  146, 67,  142, 252, 216, 28,  54,  86,  222, 194, 200,
    48,  5,   205, 125, 214, 56,  181, 255, 196, 155, 37,  218, 153, 208, 66,  242, 73,  248, 206, 61,  62,  246,
    177, 2,   197, 107, 162, 152, 89,  41,  6,   160, 94,  8,   201, 38,  235, 228, 165, 93,  111, 239, 74,  231,
    121, 47,  166, 221, 157, 64,  77,  244, 29,  105, 150, 123, 190, 191, 225, 118, 133, 42,  10,  84,  185, 159,
    124, 132, 240, 180, 44,  1,   9,   19,  99,  254, 12,  207, 186, 71,  234, 184, 11,  20,  16,  193, 139, 175,
    98,  59,  113, 27,  170, 230, 91,  187, 46,  156, 249, 108, 195, 171, 114, 14,  188, 82,  192, 233, 24,  32,
    241, 87,  164, 90,  43,  163, 245, 92,  40,  215, 55,  226, 15,  3,   112, 158, 250, 172, 22,  227, 137, 35,
    128, 145, 247, 161, 119, 80,  217, 189, 81,  7,   63,  202, 120, 223, 83,  179, 4,   106, 199, 229, 95,  53,
    50,  33,  182, 72,  143, 23,  243, 75,  18,  173, 141, 167, 198, 204, 58,  174, 237, 17,  129, 238, 127, 31,
    101, 176, 36,  30,  110, 209, 34,  203, 135, 232, 68,  149, 49,  134, 126, 212, 79,  76,  117, 104, 210, 211,
    224, 253, 100, 220, 109, 116, 88,  13,  151, 154, 69,  21,  51,  103};
inline constexpr std::array<uint32_t, 768> vectorBits{
    0xbeeb9086u, 0xbf6330c6u, 0xbd700043u, 0xbeea92c5u, 0x3f5c94d5u, 0xbedc4007u, 0xbf6e311fu, 0x3ea1d10bu, 0xbe48301au,
    0xbf6230dbu, 0xbec95ceau, 0xbe8d97f6u, 0x3e2f212du, 0xbf7bc3b5u, 0xbea8d003u, 0xbd0983d8u, 0xbf711e32u, 0xbf7eb7feu,
    0xbef3f6c2u, 0x3c71e4b4u, 0x3f610ff9u, 0x3f55b489u, 0xbee8bd88u, 0x3eb29004u, 0xbf15f70eu, 0xbf4853f4u, 0xbead6ffcu,
    0x3f795769u, 0xbcc2c1b1u, 0x3e66d00bu, 0xbf7d5a4bu, 0xbc395a29u, 0xbe126fe7u, 0x3f01d1e5u, 0xbf568837u, 0xbebd000du,
    0xbf1c28a2u, 0xbf442abbu, 0x3ea0d003u, 0x3edc2742u, 0x3f198fc5u, 0xbf57e404u, 0x3db77964u, 0xbf677132u, 0xbf7a4ffdu,
    0xbe9d2eb6u, 0xbf66c43fu, 0x3f347ffeu, 0x3d01754bu, 0x3f7eaa08u, 0xbf736806u, 0x3f4c33a4u, 0xbe25625au, 0xbf16bbfdu,
    0x3f4fc2fcu, 0xbf015f46u, 0x3eadf80au, 0x3f6fa637u, 0xbde9edc0u, 0x3eab6806u, 0x3e5e7ea6u, 0xbf786339u, 0x3ee1a006u,
    0x3f19d990u, 0xbf365e35u, 0xbf0433f8u, 0x3e4aaf79u, 0x3f7ab0c9u, 0x3e5aa002u, 0x3b41b973u, 0x3f7fffacu, 0xbe8947f1u,
    0xbf69aad6u, 0x3dad5d81u, 0xbecd5800u, 0xbe45e8d5u, 0xbf72134du, 0xbf4debfbu, 0x3f29984au, 0x3f23e143u, 0xbf01a006u,
    0x3eba174cu, 0xbf626a98u, 0x3f208ffcu, 0xbedde892u, 0x3f2f73f3u, 0x3f4db802u, 0xbf38be2fu, 0x3ed57abcu, 0xbf1ba3fdu,
    0x3f25ce18u, 0x3e97e910u, 0x3f3c1ffbu, 0x3f391926u, 0xbee37a81u, 0x3f1727feu, 0xbf37609eu, 0xbed74342u, 0xbf1d2008u,
    0xbd200e28u, 0xbf7f17f0u, 0x3f62ac00u, 0x3e336e2fu, 0xbf78166au, 0x3f3433f8u, 0x3def8488u, 0xbf7de8b4u, 0xbecc5005u,
    0xbf013251u, 0xbc6553acu, 0x3f5cfffcu, 0xbedf6b1au, 0xbf5162f1u, 0x3f26d7f9u, 0x3dc8c3f4u, 0xbf7ebe38u, 0x3e0cdff0u,
    0x3f231cb9u, 0xbf441a9cu, 0xbe076ff4u, 0xbf183f70u, 0x3f154984u, 0xbf2e63fau, 0xbf20296bu, 0x3ed6fed6u, 0xbf3973fbu,
    0xbf1b7ab3u, 0xbec9fea8u, 0x3f401bfcu, 0xbe9fd391u, 0x3f32ecc0u, 0x3f6653fcu, 0x3dcf50a0u, 0xbf6d67a9u, 0xbf767408u,
    0xbf6f2a6bu, 0x3d28d003u, 0xbeb587f9u, 0xbf537510u, 0xbe91ce07u, 0xbf01e7fbu, 0xbeba3d92u, 0xbf6de5c1u, 0xbe31c001u,
    0xbe10a809u, 0x3f7bded7u, 0xbf1d0ff9u, 0xbedf4d9cu, 0xbd9839ceu, 0x3f663800u, 0xbf601744u, 0xbef63088u, 0x3d6bbfd7u,
    0x3e805d96u, 0x3d91f601u, 0x3f77c808u, 0x3e3a808du, 0x3f4fbc4du, 0x3f733ffbu, 0xbf300cd8u, 0xbf2b2767u, 0xbec2d7f9u,
    0x3f49013bu, 0xbf0a48a6u, 0xbeb83ff7u, 0x3eccaf2du, 0x3f593900u, 0x3f27b7fau, 0xbed31184u, 0xbb96cc60u, 0x3f693c04u,
    0xbe075c07u, 0xbf7d906du, 0x3e8e6ff8u, 0x3e5984e4u, 0x3f43a13cu, 0x3f71b802u, 0xbf31e386u, 0x3e6fa8b5u, 0xbf330c02u,
    0x3ecefcdfu, 0x3f6796c0u, 0xbea1fff8u, 0x3eb77f4au, 0x3db273d6u, 0x3f6edbf9u, 0xbef26139u, 0x3f521e3fu, 0xbf0f47fau,
    0x3d36f4bfu, 0xbf7f78ddu, 0x3f37dc05u, 0x3f1a98eeu, 0xbd3dff3fu, 0x3f4bec03u, 0xbf7804b8u, 0x3e394f27u, 0x3e302ff9u,
    0xbeea99fau, 0x3f630dfau, 0xbe014014u, 0xbf281e15u, 0xbed21555u, 0x3f31a006u, 0x3f7fdee8u, 0xbc93a4f8u, 0x3cd67fd4u,
    0xbef8de09u, 0xbf3d7c4eu, 0xbf30e400u, 0x3f714110u, 0xbeaaea53u, 0x3cb80022u, 0xbe96ce9au, 0x3f5e1c47u, 0x3f4e3fffu,
    0x3f6304bcu, 0xbed50892u, 0xbe628fe2u, 0xbf4c1472u, 0x3f1670f4u, 0xbe2f2021u, 0xbf1e221du, 0xbf4347fau, 0xbe975ff6u,
    0x3ee61156u, 0xbf5a8976u, 0xbf016ffcu, 0x3d856ef0u, 0xbf7edb62u, 0x3f393c04u, 0x3f7f1bceu, 0x00000000u, 0x3daabffdu,
    0x3e86d549u, 0x3db594f2u, 0xbf76e408u, 0xbe62a0a9u, 0xbf788a8bu, 0x3ec45005u, 0xbf033722u, 0x3f38038au, 0x3f2cf3feu,
    0x3f16bf77u, 0x3ed005a3u, 0xbf43bff9u, 0xbf4dc886u, 0xbf17bfb6u, 0xbd7c8084u, 0x3f5c3600u, 0x3efc5d20u, 0xbe19f01cu,
    0xbeb42870u, 0x3f5ba776u, 0x3f3a7c07u, 0x3f04067du, 0xbf50ad9bu, 0x3ee91ff7u, 0xbdfa83f5u, 0xbf75e248u, 0x3f65f3f9u,
    0xbf076ddbu, 0x3f582d6bu, 0xbe208febu, 0x3f07da0eu, 0xbf39ad86u, 0x3f231401u, 0xbf3fb8e5u, 0xbe7ee6fbu, 0xbf2253fcu,
    0xbe409d06u, 0x3f1586bau, 0x3f7907fbu, 0x3f7962e1u, 0x3e636c9cu, 0xbd2bffceu, 0x3f186749u, 0xbf33a030u, 0xbf0ca7f8u,
    0xbd76e71du, 0xbf7f8002u, 0xbe865ffau, 0xbe444849u, 0xbf48444au, 0xbf7393ffu, 0x3f0762c7u, 0xbf18a81au, 0x3f4097fau,
    0x3f1cb4d0u, 0x3f23baaau, 0xbf1adbf9u, 0x3f61ff61u, 0x3e4d5a9fu, 0x3ede0008u, 0xbf6fafeau, 0xbd21c044u, 0x3eb2d7f9u,
    0x3f70db6au, 0xbdf9231cu, 0x3ea32010u, 0xbdeb90a8u, 0x3d4769ecu, 0xbf7e4bfdu, 0xbea5f890u, 0xbf6f8bbdu, 0xbec9d7feu,
    0xbf6ffd2fu, 0xbe96e0f4u, 0x3e469015u, 0x3f64fb87u, 0xbedfdd87u, 0x3dd52008u, 0xbf5ca255u, 0xbe291080u, 0xbef8effeu,
    0xbf7b00bdu, 0xbe0f41afu, 0x3e0edfe7u, 0xbcc8abd6u, 0x3f75f3b6u, 0xbf7f0004u, 0xbf332379u, 0x3f36d97bu, 0xbc9a8049u,
    0x3f09e00du, 0xbf4ac786u, 0x3ef0effeu, 0x3e9eae9fu, 0xbf7197a2u, 0x3eb2c7fcu, 0x3f069260u, 0xbf45b424u, 0x3f0fbff9u,
    0xbf4b073au, 0x3e8998f2u, 0x3f114802u, 0x3f328f9fu, 0xbed79e7cu, 0x3f23a3fdu, 0xbf3ce51du, 0x3f2c2c6fu, 0xbd9cffebu,
    0xbec812e0u, 0xbf651aebu, 0xbef71fffu, 0xbf17ed96u, 0x3e447f56u, 0x3f4be404u, 0x3ee0f649u, 0xbf658a98u, 0x3dfc200cu,
    0x3eace6c1u, 0xbf342646u, 0xbf613c04u, 0xbf279991u, 0x3f3fe059u, 0x3e179fedu, 0xbef6d1e1u, 0xbf33587du, 0x3f3cc005u,
    0x3f20812cu, 0x3f430f06u, 0xbe804ff4u, 0x3f1dd884u, 0x3c7b506eu, 0xbf4987f9u, 0xbe34191au, 0xbf7b645au, 0x3ebaafffu,
    0x3f64383bu, 0xbea63001u, 0xbeab17f0u, 0x3f5ba7cau, 0x3ee06530u, 0xbe98880eu, 0x3f7309d9u, 0x3e847bccu, 0x3e3cdff0u,
    0x3dd8fb44u, 0xbf66b3eeu, 0x3f783c08u, 0xbe85edf2u, 0x3f717a89u, 0xbf1da805u, 0xbf2e9baeu, 0xbf07413au, 0xbf187400u,
    0xbf4f9442u, 0x3f039c41u, 0xbea6f007u, 0xbe27afeau, 0x3f7c723bu, 0x3e297fe9u, 0xbf188eacu, 0xbe633b97u, 0x3f4aa002u,
    0xbe243915u, 0xbf7a33dfu, 0x3f270404u, 0xbedb9086u, 0x3f2441bcu, 0xbf544007u, 0xbf225797u, 0xbef9068au, 0xbf301bfcu,
    0xbdbf04deu, 0xbf7ec6deu, 0xbe975ff6u, 0x3f7d18c2u, 0xbe19bf59u, 0xbb5c011du, 0x3f3b1716u, 0xbefeaab0u, 0xbf09effau,
    0xbf482b73u, 0xbf1f0ae5u, 0xbd868017u, 0xbf27e804u, 0xbf40d91fu, 0xbd967fd4u, 0x3f587571u, 0xbed174c5u, 0x3ec0800fu,
    0xbf214a5eu, 0xbf03d220u, 0xbf2d9807u, 0x3e528134u, 0x3f7a87c2u, 0xbc9fff7au, 0x3f153511u, 0x3f4380cbu, 0xbedc300au,
    0x3f2f61aau, 0xbf3a7c9eu, 0x00000000u, 0xbe773b43u, 0xbf755babu, 0xbf086c01u, 0x3f3dec1cu, 0x3cab3461u, 0xbf2b9bfeu,
    0x3f3d8288u, 0xbea306e6u, 0x3f1fe804u, 0xbf3cf206u, 0xbf09fe97u, 0x3ef6b010u, 0xbf773e8au, 0xbd0d5843u, 0xbe83a7fcu,
    0x3efd88c2u, 0x3f4e2cdcu, 0x3f0cb806u, 0xbf1290efu, 0x3f4f3f31u, 0xbe624fecu, 0xbf0984b2u, 0x3f55abc1u, 0x3e621ff3u,
    0xbf66556du, 0x3dc858ffu, 0xbedacffau, 0xbebd840au, 0x3efcf638u, 0x3f67a3fdu, 0x3f361d75u, 0x3f13e35cu, 0x3efb0ff1u,
    0x3e3bb949u, 0xbf3908d5u, 0xbf76d3fau, 0x3f0d8549u, 0xbf4ec8e7u, 0xbeb1d7feu, 0xbdc4b5ddu, 0x3f7e9bd0u, 0xbec5a7f4u,
    0xbf628944u, 0x3ebd33d3u, 0x3e9c3809u, 0xbf553deau, 0xbf0d4930u, 0x3d41ffb5u, 0x3ead8213u, 0x3f245500u, 0x3f65a405u,
    0x3f4e2baeu, 0x3f019579u, 0x3eb727feu, 0xbd245d42u, 0x3f7fb1afu, 0xbf122802u, 0x3eef0fe0u, 0xbf1a3a7eu, 0x3f4f9ffdu,
    0x3e0e8188u, 0xbf7bd391u, 0x3f222403u, 0xbe81ed7cu, 0xbeae55c1u, 0xbf768006u, 0xbee5c9e6u, 0x3f580bbbu, 0x3f0c3c08u,
    0xbf5bed20u, 0xbede8a50u, 0xbe99a805u, 0x3e933c60u, 0x3f752945u, 0x3d437f7cu, 0x3ec21965u, 0x3f4b86a1u, 0x3f47d806u,
    0x3e1df267u, 0xbf7ce736u, 0xbdd31fcdu, 0xbf09bec2u, 0x3f4b776cu, 0xbeeccff2u, 0xbeeed331u, 0xbe394f27u, 0x3f615ffeu,
    0xbe33f423u, 0xbf7bd817u, 0x3e4f7015u, 0xbf644381u, 0x3e44b09fu, 0xbed5e00du, 0xbf304fb1u, 0xbf1e770cu, 0x3ef61805u,
    0x3df760bfu, 0xbf7ce358u, 0xbf212407u, 0xbd99c38bu, 0x3f7bbf1fu, 0x3f6913f9u, 0x3e168f8eu, 0xbf75deceu, 0xbf596bfdu,
    0x3f3b789au, 0x3f2beb4au, 0x3e1bf013u, 0x3f4dfe00u, 0x3e8c3e53u, 0xbf0c37f8u, 0x3ec86db5u, 0xbf69fa55u, 0x3e86c00eu,
    0xbf113a93u, 0x3f487b14u, 0x3ed1b802u, 0x3e5c1334u, 0x3e2b31c2u, 0xbf79d7feu, 0x3ebc1f86u, 0xbf4a3d1du, 0xbf4ceffeu,
    0xbea3e5b8u, 0x3f69a87au, 0xbf1f1401u, 0x3f28c469u, 0xbf25b878u, 0xbf007bfeu, 0x3e6430b1u, 0xbf324aaeu, 0xbf735808u,
    0xbf329036u, 0xbf1386f4u, 0x3f0567fdu, 0x3f1a2db6u, 0xbf418e86u, 0x3ec867f1u, 0xbdeda7f4u, 0x3f7e3172u, 0x3e539ffdu,
    0x3e61fd59u, 0xbf7806e2u, 0xbee837f8u, 0x3f3cecfau, 0x3f2b8e19u, 0x3ddac040u, 0x3e4b2e5au, 0xbf3253b9u, 0x3f760408u,
    0xbec8a2a9u, 0xbf622fe0u, 0x3f0c33f8u, 0x3da812beu, 0xbf7f07d1u, 0x3ea90ff9u, 0xbf4e59e2u, 0x3efbd9ecu, 0xbec18809u,
    0xbf7e0514u, 0x3df73083u, 0x3cef8056u, 0x3ed030c2u, 0xbf5e160eu, 0x3f137004u, 0x3f4a39d6u, 0x3f1bc07fu, 0x3dc4ffc9u,
    0xbf082adcu, 0xbb8a3726u, 0xbf58c804u, 0x3f0eec9eu, 0xbdb72581u, 0x3f540000u, 0xbf487cd9u, 0x3eba47aau, 0xbf0a9803u,
    0x3f7b5116u, 0xbe3ba01fu, 0x3d57bfa5u, 0xbec6fc16u, 0x3f6bad9fu, 0xbdc5a038u, 0xbf01a3a1u, 0xbd36ef80u, 0xbf5cac08u,
    0xbf032e06u, 0xbf5a208au, 0xbe51101bu, 0x3f0f3e25u, 0x3eadf740u, 0x3f4dc400u, 0x3f070a5fu, 0xbf58acf3u, 0x3e0cdff0u,
    0xbe3cbd12u, 0xbf73e5c9u, 0x3f4b8402u, 0x3e00064bu, 0xbf7a23e2u, 0xbf4f1fffu, 0xbf24bce0u, 0x3f2dbad4u, 0x3ef6d00bu,
    0xbe8e1112u, 0x3f743d04u, 0x3ec137f4u, 0xbf1f5137u, 0xbf37b4d5u, 0x3ee5d80eu, 0x3ebbd33du, 0xbde2e7f7u, 0xbf6debfbu,
    0x3df69553u, 0x3f7e1ac5u, 0x3e06d00bu, 0xbf7ba0b6u, 0x3dd41206u, 0xbe1c9ff9u, 0xbd6eee95u, 0xbf7f773au, 0xbedb97ffu,
    0x3e07d06cu, 0x3f7ab357u, 0x3f4163feu, 0x3ea71da3u, 0x3f70140eu, 0x3eae67f9u, 0x3e58cd21u, 0x3f7a0653u, 0x3e2caff7u,
    0x3f752275u, 0xbc9d12cbu, 0xbe93480au, 0xbc879c41u, 0x3f7fe910u, 0x3f47b3fau, 0xbe8add9cu, 0x3f53c969u, 0xbf602ff9u,
    0x3f59cd60u, 0xbee5694du, 0x3e9d4003u, 0x3ded76abu, 0x3f1999ccu, 0xbf7d4c01u, 0x3e925e78u, 0xbf70de8fu, 0xbf094802u,
    0xbea483a9u, 0xbe8e820eu, 0xbf714003u, 0xbed821d1u, 0x3f412370u, 0x3f4407ffu, 0x3f2b6fc1u, 0xbf3dea03u, 0xbd530058u,
    0x3e5abb02u, 0xbf732bdcu, 0x3f3ae808u, 0x3f1ea36au, 0xbf4075d5u, 0xbeaf0004u, 0xbe6521deu, 0x3ee09247u, 0xbf77f002u,
    0xbe9b18fcu, 0xbf721b7eu, 0x3eb947f1u, 0x3df7ff9bu, 0xbf7a2691u, 0xbf5263fau, 0x3e022d0eu, 0x3f423ad2u, 0xbf7b1401u,
    0x3f311212u, 0x3f32148cu, 0x3e8a580cu, 0x3e76e697u, 0x3f77aba8u, 0xbe9b280fu, 0xbf54678cu, 0x3ed88249u, 0x3ecde00du,
    0xbef7e521u, 0xbf3de18fu, 0x3f312807u, 0xbedccdfbu, 0xbf4709b7u, 0xbf3a53fcu, 0x3f55f41bu, 0xbe5912dcu, 0x3f04b008u,
    0x3e986f48u, 0x3f6ed8a1u, 0x3f0fd406u, 0x3f222b6bu, 0xbf43d1ccu, 0xbe396febu, 0xbf557721u, 0xbee8372eu, 0xbeb4bff4u,
    0xbebd2652u, 0x3f56eec8u, 0xbf3baffbu, 0x3f0e4bfdu, 0x3ec92ea5u, 0xbf4bf002u, 0xbf5b2713u, 0x3ce872b0u, 0x3f042bfau,
    0x3d898bb5u, 0x3f7f606bu, 0x3e89effau, 0xbf7657ebu, 0xbd53f6c2u, 0x3e88effeu, 0xbf3d2817u, 0x3da3f91eu, 0xbf2bd406u,
    0xbf43aaceu, 0x3eecaab9u, 0x3f01cbffu, 0x3e185404u, 0x3f406541u, 0x3f7967fdu, 0xbe1d1cc1u, 0xbea2ef0bu, 0x3f7c9ff9u,
    0xbee0f55eu, 0x3f46c27au, 0x3f378801u};
inline constexpr std::array<uint32_t, 256> scalarBits{
    0x3f49c9c5u, 0x3f0a8a83u, 0x3f78f8f9u, 0x3da8a8b1u, 0x3eb4b4afu, 0x3f4fcfd5u, 0x3e9292a3u, 0x3f40c0beu, 0x3e50d0eeu,
    0x3f34b4afu, 0x3f09898bu, 0x3f62e2ebu, 0x3f149492u, 0x3e0c8c93u, 0x3f4ccccdu, 0x3f088883u, 0x3df0f0e9u, 0x3ee4e4ebu,
    0x3e048494u, 0x3f6ceceau, 0x3db0b0f2u, 0x3ef4f4e8u, 0x3f2aaab0u, 0x3f11918au, 0x3f2dada7u, 0x3ea0a090u, 0x3ea4a4b1u,
    0x3eb2b2c0u, 0x3f7cfcf8u, 0x3ed6d6dcu, 0x3f65e5e2u, 0x3e60e0ebu, 0x3e78f8e8u, 0x3f1f9f99u, 0x3f008084u, 0x3f45c5c5u,
    0x3f73f3f1u, 0x3f048484u, 0x3f72f2fau, 0x3f33b3b7u, 0x3ee8e8eau, 0x3f01817cu, 0x3f109093u, 0x3f75f5f1u, 0x3e54d4ccu,
    0x3c007fedu, 0x3f54d4dcu, 0x3e3cbccfu, 0x3f13939au, 0x3eececeau, 0x3f129292u, 0x3e7cfd09u, 0x3e868683u, 0x3f31b1b8u,
    0x3f1d9d99u, 0x3df8f92bu, 0x3ec4c4ceu, 0x3f3fbfc6u, 0x3e149492u, 0x3f37b7b7u, 0x3ed4d4ccu, 0x3f1b9b99u, 0x3dd8d8a9u,
    0x3dd0d0eeu, 0x3e4ccccdu, 0x3f4ececdu, 0x3f05858cu, 0x3f47c7c5u, 0x3eeeeefau, 0x3f0d8d8bu, 0x3f7efef8u, 0x3f20a0a1u,
    0x3f7dfe00u, 0x3f07878bu, 0x3ed0d0ccu, 0x3c40c1fdu, 0x3f35b5b7u, 0x3eeaeafbu, 0x3d70f16fu, 0x3f51d1d4u, 0x3e34b4d0u,
    0x3ea2a2a1u, 0x3ec8c8cdu, 0x3e64e4c9u, 0x3e20a0b2u, 0x3efafaf8u, 0x3ea6a6a0u, 0x3d9898b3u, 0x3e74f50au, 0x3e28a8b1u,
    0x3f63e3e3u, 0x3f1a9aa2u, 0x3f6bebf2u, 0x3f56d6dcu, 0x3f5adadcu, 0x3dc8c8acu, 0x3f2fafb8u, 0x3f57d7d4u, 0x3e1c9c91u,
    0x3ebebebeu, 0x3d808073u, 0x3ef2f2fau, 0x3ef8f909u, 0x3e68e8eau, 0x3ecccccdu, 0x3e989891u, 0x3e9e9ea1u, 0x3e8c8c93u,
    0x3d60e0ebu, 0x3f50d0ccu, 0x3f25a5a9u, 0x3f22a2a1u, 0x3f29a9a8u, 0x3f79fa01u, 0x3dc0c0f0u, 0x3f028284u, 0x3f26a6a0u,
    0x3e58d8edu, 0x3e38b8aeu, 0x3b80841fu, 0x3f53d3d4u, 0x3e8e8e82u, 0x3cc0bfe4u, 0x3f068683u, 0x3ee6e6dau, 0x3f39b9b6u,
    0x3f30b0afu, 0x3f70f0e9u, 0x3f23a3a9u, 0x3f0f8f8au, 0x3e48c8acu, 0x3ebababfu, 0x3d30b06cu, 0x3efcfd09u, 0x3f4bcbc5u,
    0x3de8e8a7u, 0x3f42c2bdu, 0x3f3ababfu, 0x3e848494u, 0x3e949492u, 0x3f15959au, 0x3f2cacb0u, 0x3f52d2ccu, 0x3f67e7e2u,
    0x3f6aeaeau, 0x3d909071u, 0x3f5cdcdbu, 0x3eb0b0afu, 0x3f69e9e2u, 0x3f6feff2u, 0x3d0080fau, 0x3e5cdccau, 0x3f44c4bdu,
    0x3eaaaa9fu, 0x3ed2d2ddu, 0x3ed8d8cbu, 0x3f71f1f1u, 0x3f38b8bfu, 0x3d20a0f5u, 0x3f4acacdu, 0x3f74f4f9u, 0x3e888894u,
    0x3e828284u, 0x3d40c0f0u, 0x3e9696a2u, 0x3f28a8b1u, 0x3e808073u, 0x3f800000u, 0x3f7bfc01u, 0x3f41c1c6u, 0x3ce0e0ebu,
    0x3e9c9c91u, 0x3f55d5d4u, 0x3f03837bu, 0x3eb8b8aeu, 0x3f46c6ceu, 0x3f1c9ca2u, 0x3e44c4ceu, 0x3f5ddde3u, 0x3f5bdbe4u,
    0x3f17979au, 0x3f4dcdd5u, 0x3e109071u, 0x3edededbu, 0x3f169692u, 0x3f1e9ea1u, 0x3eaeae9fu, 0x3de0e0ebu, 0x3eb6b6bfu,
    0x3e8a8a83u, 0x3f3cbcbeu, 0x3f58d8dcu, 0x3d50d068u, 0x3f43c3c6u, 0x3ca0a0f5u, 0x3f5ededbu, 0x3f6eeee9u, 0x3f48c8cdu,
    0x3f0c8c93u, 0x3eacacb0u, 0x3f21a1a9u, 0x3f6dedf2u, 0x3e6ced0bu, 0x3edadadcu, 0x3da0a06fu, 0x3efefef8u, 0x3f77f7f0u,
    0x3f27a7a8u, 0x3e008073u, 0x3f32b2afu, 0x3c807fedu, 0x3f60e0dbu, 0x3f36b6aeu, 0x3ebcbcaeu, 0x3edcdcecu, 0x3f5fdfe3u,
    0x3ececeddu, 0x3f0e8e93u, 0x3ee2e2dau, 0x3f76f6f9u, 0x3f68e8eau, 0x3e9a9aa2u, 0x3d109071u, 0x3f59d9d3u, 0x3f61e1e3u,
    0x3f3dbdb6u, 0x3ec2c2bdu, 0x3e088872u, 0x3ef0f0e9u, 0x3f24a4a0u, 0x3e909093u, 0x3ecacabcu, 0x3f7afaf8u, 0x3e2cac8eu,
    0x3e1898b3u, 0x3e70f0e9u, 0x3f2baba8u, 0x3f189891u, 0x3f3bbbb6u, 0x3e24a490u, 0x3ec0c0cfu, 0x3f2eaeb0u, 0x3f0b8b8bu,
    0x3ef6f6f9u, 0x3f3ebebeu, 0x3f64e4ebu, 0x3e40c0adu, 0x3ea8a8b1u, 0x3ee0e0ebu, 0x3f66e6ebu, 0x0u,        0x3f19999au,
    0x3ec6c6bdu, 0x3e30b0afu, 0x3db8b8aeu, 0x3d8888b5u};
inline constexpr std::array<uint64_t, 241> AtanTableBits = {
    0x3faff55bb72cfde9ull, 0x3fb0f99ea71d52a6ull, 0x3fb1f86dbf082d58ull, 0x3fb2f719318a4a9aull, 0x3fb3f59f0e7c559dull,
    0x3fb4f3fd677292fbull, 0x3fb5f2324fd2d7b2ull, 0x3fb6f03bdcea4b0cull, 0x3fb7ee182602f10eull, 0x3fb8ebc54478fb28ull,
    0x3fb9e94153cfdcf1ull, 0x3fbae68a71c722b8ull, 0x3fbbe39ebe6f07c3ull, 0x3fbce07c5c3cca32ull, 0x3fbddd21701eba6eull,
    0x3fbed98c2190043aull, 0x3fbfd5ba9aac2f6dull, 0x3fc068d584212b3dull, 0x3fc0e6adccf40881ull, 0x3fc1646541060850ull,
    0x3fc1e1fafb043726ull, 0x3fc25f6e171a535cull, 0x3fc2dcbdb2fba1ffull, 0x3fc359e8edeb99a3ull, 0x3fc3d6eee8c6626cull,
    0x3fc453cec6092a9eull, 0x3fc4d087a9da4f17ull, 0x3fc54d18ba11570aull, 0x3fc5c9811e3ec269ull, 0x3fc645bfffb3aa73ull,
    0x3fc6c1d4898933d8ull, 0x3fc73dbde8a7d201ull, 0x3fc7b97b4bce5b02ull, 0x3fc8350be398ebc7ull, 0x3fc8b06ee2879c28ull,
    0x3fc92ba37d050271ull, 0x3fc9a6a8e96c8626ull, 0x3fca217e601081a5ull, 0x3fca9c231b403279ull, 0x3fcb1696574d780bull,
    0x3fcb90d7529260a2ull, 0x3fcc0ae54d768466ull, 0x3fcc84bf8a742e6dull, 0x3fccfe654e1d5395ull, 0x3fcd77d5df205736ull,
    0x3fcdf110864c9d9dull, 0x3fce6a148e96ec4dull, 0x3fcee2e1451d980cull, 0x3fcf5b75f92c80ddull, 0x3fcfd3d1fc40dbe4ull,
    0x3fd025fa510665b5ull, 0x3fd061eea03d6290ull, 0x3fd09dc597d86362ull, 0x3fd0d97ee509acb3ull, 0x3fd1151a362431c9ull,
    0x3fd150973a9ce546ull, 0x3fd18bf5a30bf178ull, 0x3fd1c735212dd883ull, 0x3fd2025567e47c95ull, 0x3fd23d562b381041ull,
    0x3fd278372057ef45ull, 0x3fd2b2f7fd9b5fe2ull, 0x3fd2ed987a823cfeull, 0x3fd328184fb58951ull, 0x3fd362773707ebcbull,
    0x3fd39cb4eb76157bull, 0x3fd3d6d129271134ull, 0x3fd410cbad6c7d32ull, 0x3fd44aa436c2af09ull, 0x3fd4845a84d0c21bull,
    0x3fd4bdee586890e6ull, 0x3fd4f75f73869978ull, 0x3fd530ad9951cd49ull, 0x3fd569d88e1b4cd7ull, 0x3fd5a2e0175e0f4eull,
    0x3fd5dbc3fbbe768dull, 0x3fd614840309cfe1ull, 0x3fd64d1ff635c1c5ull, 0x3fd685979f5fa6fdull, 0x3fd6bdeac9cbd76cull,
    0x3fd6f61941e4def0ull, 0x3fd72e22d53aa2a9ull, 0x3fd7660752817501ull, 0x3fd79dc6899118d1ull, 0x3fd7d5604b63b3f7ull,
    0x3fd80cd46a14b1d0ull, 0x3fd84422b8df95d7ull, 0x3fd87b4b0c1ebedbull, 0x3fd8b24d394a1b25ull, 0x3fd8e92916f5cde8ull,
    0x3fd91fde7cd0c662ull, 0x3fd9566d43a34907ull, 0x3fd98cd5454d6b18ull, 0x3fd9c3165cc58107ull, 0x3fd9f93066168001ull,
    0x3fda2f233e5e530bull, 0x3fda64eec3cc23fcull, 0x3fda9a92d59e98cfull, 0x3fdad00f5422058bull, 0x3fdb056420ae9343ull,
    0x3fdb3a911da65c6cull, 0x3fdb6f962e737efbull, 0x3fdba473378624a5ull, 0x3fdbd9281e528191ull, 0x3fdc0db4c94ec9efull,
    0x3fdc42191ff11eb6ull, 0x3fdc76550aad71f8ull, 0x3fdcaa6872f3631bull, 0x3fdcde53432c1350ull, 0x3fdd121566b7f2adull,
    0x3fdd45aec9ec862bull, 0x3fdd791f5a1226f4ull, 0x3fddac670561bb4full, 0x3fdddf85bb026974ull, 0x3fde127b6b0744afull,
    0x3fde4548066cf51aull, 0x3fde77eb7f175a34ull, 0x3fdeaa65c7cf28c4ull, 0x3fdedcb6d43f8434ull, 0x3fdf0ede98f393cfull,
    0x3fdf40dd0b541417ull, 0x3fdf72b221a4e495ull, 0x3fdfa45dd3029258ull, 0x3fdfd5e0175fdf83ull, 0x3fe0039c73c1a40bull,
    0x3fe01c341e82422dull, 0x3fe034b709250488ull, 0x3fe04d25314342e5ull, 0x3fe0657e94db30cfull, 0x3fe07dc3324e9b38ull,
    0x3fe095f30861a58full, 0x3fe0ae0e1639866cull, 0x3fe0c6145b5b43daull, 0x3fe0de05d7aa6f7cull, 0x3fe0f5e28b67e295ull,
    0x3fe10daa77307a0dull, 0x3fe1255d9bfbd2a8ull, 0x3fe13cfbfb1b056eull, 0x3fe1548596376469ull, 0x3fe16bfa6f5137e1ull,
    0x3fe1835a88be7c13ull, 0x3fe19aa5e5299f99ull, 0x3fe1b1dc87904284ull, 0x3fe1c8fe7341f64full, 0x3fe1e00babdefeb3ull,
    0x3fe1f7043557138aull, 0x3fe20de813e823b1ull, 0x3fe224b74c1d192aull, 0x3fe23b71e2cc9e6aull, 0x3fe25217dd17e501ull,
    0x3fe268a940696da6ull, 0x3fe27f261273d1b3ull, 0x3fe2958e59308e30ull, 0x3fe2abe21aded073ull, 0x3fe2c2215e024465ull,
    0x3fe2d84c2961e48bull, 0x3fe2ee628406cbcaull, 0x3fe30464753b090aull, 0x3fe31a52048874beull, 0x3fe3302b39b78856ull,
    0x3fe345f01cce37bbull, 0x3fe35ba0b60eccceull, 0x3fe3713d0df6c503ull, 0x3fe386c52d3db11eull, 0x3fe39c391cd41719ull,
    0x3fe3b198e5e2564aull, 0x3fe3c6e491c78dc4ull, 0x3fe3dc1c2a188504ull, 0x3fe3f13fb89e96f4ull, 0x3fe4064f47569f48ull,
    0x3fe41b4ae06fea41ull, 0x3fe430328e4b26d5ull, 0x3fe445065b795b55ull, 0x3fe459c652badc7full, 0x3fe46e727efe4715ull,
    0x3fe4830aeb5f7bfdull, 0x3fe4978fa3269ee1ull, 0x3fe4ac00b1c71762ull, 0x3fe4c05e22de94e4ull, 0x3fe4d4a8023414e8ull,
    0x3fe4e8de5bb6ec04ull, 0x3fe4fd013b7dd17eull, 0x3fe51110adc5ed81ull, 0x3fe5250cbef1e9faull, 0x3fe538f57b89061eull,
    0x3fe54ccaf0362c8full, 0x3fe5608d29c70c34ull, 0x3fe5743c352b33b9ull, 0x3fe587d81f732fbaull, 0x3fe59b60f5cfab9dull,
    0x3fe5aed6c5909517ull, 0x3fe5c2399c244260ull, 0x3fe5d58987169b18ull, 0x3fe5e8c6941043cfull, 0x3fe5fbf0d0d5cc49ull,
    0x3fe60f084b46e05eull, 0x3fe6220d115d7b8dull, 0x3fe634ff312d1f3bull, 0x3fe647deb8e20b8full, 0x3fe65aabb6c07b02ull,
    0x3fe66d663923e086ull, 0x3fe6800e4e7e2857ull, 0x3fe692a40556fb6aull, 0x3fe6a5276c4b0575ull, 0x3fe6b798920b3d98ull,
    0x3fe6c9f7855c3198ull, 0x3fe6dc44551553aeull, 0x3fe6ee7f10204aefull, 0x3fe700a7c5784633ull, 0x3fe712be84295198ull,
    0x3fe724c35b4fae7bull, 0x3fe736b65a172dffull, 0x3fe748978fba8e0full, 0x3fe75a670b82d8d8ull, 0x3fe76c24dcc6c6c0ull,
    0x3fe77dd112ea22c7ull, 0x3fe78f6bbd5d315eull, 0x3fe7a0f4eb9c19a2ull, 0x3fe7b26cad2e50fdull, 0x3fe7c3d311a6092bull,
    0x3fe7d528289fa093ull, 0x3fe7e66c01c114fdull, 0x3fe7f79eacb97898ull, 0x3fe808c03940694aull, 0x3fe819d0b7158a4cull,
    0x3fe82ad036000005ull, 0x3fe83bbec5cdee22ull, 0x3fe84c9c7653f7eaull, 0x3fe85d69576cc2c5ull, 0x3fe86e2578f87ae5ull,
    0x3fe87ed0eadc5a2aull, 0x3fe88f6bbd023118ull, 0x3fe89ff5ff57f1f7ull, 0x3fe8b06fc1cf3dfeull, 0x3fe8c0d9145cf49dull,
    0x3fe8d13206f8c4caull, 0x3fe8e17aa99cc05dull, 0x3fe8f1b30c44f167ull, 0x3fe901db3eeef187ull, 0x3fe911f35199833bull,
    0x3fe921fb54442d18ull};
inline constexpr float Vector(uint32_t index, uint32_t axis)
{
    return std::bit_cast<float>(vectorBits[index * 3 + axis]);
}
inline float SseAdd(float a, float b)
{
    return _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SseSub(float a, float b)
{
    return _mm_cvtss_f32(_mm_sub_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SseMul(float a, float b)
{
    return _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SseLerp(float a, float b, float t)
{
    return SseAdd(SseMul(SseSub(b, a), t), a);
}
inline uint32_t Hash(uint32_t x, uint32_t y, uint32_t z)
{
    return permZ[(uint32_t(permY[(uint32_t(permX[x & 255u]) + y) & 255u]) + z) & 255u];
}
// Scalar lattice noise core (lane 0), range ~[-1,1]. The shipped kernel has no
// non-finite guard (legacy port threw); the preview treats a non-finite component as 0.
inline float ScalarNoise(const std::array<float, 3> &p)
{
    std::array<uint32_t, 3> cell{};
    std::array<float, 3> f{};
    for (size_t i = 0; i < 3; ++i)
    {
        const float v = std::isfinite(p[i]) ? p[i] : 0.f;
        const uint32_t key = std::bit_cast<uint32_t>(SseAdd(v, 32768.f)) & 0xffffu;
        cell[i] = key >> 8;
        f[i] = SseMul(float(key & 255u), 1.f / 256.f);
    }
    const auto corner = [](uint32_t x, uint32_t y, uint32_t z) {
        return std::bit_cast<float>(scalarBits[Hash(x, y, z)]);
    };
    const auto plane = [&](uint32_t z) {
        return SseLerp(SseLerp(corner(cell[0], cell[1], z), corner(cell[0] + 1, cell[1], z), f[0]),
                       SseLerp(corner(cell[0], cell[1] + 1, z), corner(cell[0] + 1, cell[1] + 1, z), f[0]), f[1]);
    };
    return SseMul(SseSub(SseLerp(plane(cell[2]), plane(cell[2] + 1), f[2]), .5f), 2.f);
}
// Same core; any non-finite component yields 0 for the whole sample.
inline float ScalarNoiseOrZero(const std::array<float, 3> &p)
{
    for (float v : p)
        if (!std::isfinite(v))
            return 0.f;
    return ScalarNoise(p);
}
// Turbulent vector lattice noise. Coordinates are encoded as float bits of (p+32768):
// high byte = cell, low byte = fraction (native ADDPS/ANDPS/MOVD). Non-finite component -> 0.
inline std::array<float, 3> VectorNoise(const std::array<float, 3> &position)
{
    std::array<uint32_t, 3> cell{};
    std::array<float, 3> fraction{};
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const float p = std::isfinite(position[axis]) ? position[axis] : 0.f;
        const uint32_t key = std::bit_cast<uint32_t>(p + 32768.f) & 0xffffu;
        cell[axis] = key >> 8;
        fraction[axis] = float(key & 255u) * (1.f / 256.f);
    }
    std::array<float, 3> result{};
    const auto corner = [&](uint32_t x, uint32_t y, uint32_t z, size_t axis) {
        return Vector(Hash(x, y, z), uint32_t(axis));
    };
    const auto lerp = [](float a, float b, float t) {
        return (b - a) * t + a;
    };
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const auto plane = [&](uint32_t z) {
            const float a = lerp(corner(cell[0], cell[1], z, axis), corner(cell[0] + 1, cell[1], z, axis), fraction[0]);
            const float b =
                lerp(corner(cell[0], cell[1] + 1, z, axis), corner(cell[0] + 1, cell[1] + 1, z, axis), fraction[0]);
            return lerp(a, b, fraction[1]);
        };
        const float low = plane(cell[2]), high = plane(cell[2] + 1);
        result[axis] = lerp(low, high, fraction[2]);
    }
    return result;
}
// Native atan2, finite-input path (callers guarantee finite y/x).
inline float Atan2Finite(float y, float x)
{
    const double a = double(y), b = double(x), ay = std::abs(a), ax = std::abs(b);
    const bool sy = std::signbit(a), sx = std::signbit(b);
    if (ay == 0)
    {
        if (!sx)
            return y;
        return std::bit_cast<float>(sy ? 0xc0490fdbu : 0x40490fdbu);
    }
    if (ax == 0)
        return std::bit_cast<float>(sy ? 0xbfc90fdbu : 0x3fc90fdbu);
    const int ey = int((std::bit_cast<uint64_t>(a) >> 52) & 0x7ff),
              ex = int((std::bit_cast<uint64_t>(b) >> 52) & 0x7ff), diff = ey - ex;
    if (diff >= 27)
        return std::bit_cast<float>(sy ? 0xbfc90fdbu : 0x3fc90fdbu);
    if (diff < -26 && sx)
        return std::bit_cast<float>(sy ? 0xc0490fdbu : 0x40490fdbu);
    if (diff < -13 && !sx)
    {
        if (diff <= -151)
            return std::bit_cast<float>(sy ? 0x80000000u : 0u);
        return float(a / b);
    }
    const double large = std::max(ax, ay), small = std::min(ax, ay);
    double ratio = small / large, rem = 0;
    if (ratio <= .0625)
    {
        if (ratio >= .0001)
        {
            const double sq = ratio * ratio;
            rem = (.3333333333333317 - (.19999999999393223 - sq * .1428571356180717) * sq) * sq * ratio;
        }
    }
    else
    {
        const uint32_t idx = uint32_t(ratio * 256. + .5);
        const double in = double(idx);
        const double delta = (small * 256. - in * large) / (in * small + large * 256.);
        ratio = delta + std::bit_cast<double>(AtanTableBits[idx - 16]);
        rem = delta * delta * delta * .33333333333224097;
    }
    double r = ratio - rem;
    if (ax < ay)
        r = 1.5707963267948966 - r;
    if (sx)
        r = 3.141592653589793 - r;
    if (sy)
        r = -r;
    return float(r);
}
// Preview guard: non-finite input yields 0 (the shipped kernel would propagate NaN).
inline float Atan2(float y, float x)
{
    if (!std::isfinite(y) || !std::isfinite(x))
        return 0.f;
    return Atan2Finite(y, x);
}
}
