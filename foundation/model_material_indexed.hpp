#pragma once
// Probe-indexed variants of original game pixel shaders (DXBC rewrite, no recompilation).
// A retail model PS reads its per-instance lighting record (CBufModelInstance) from a constant
// buffer slot, so every distinct record needs its own draw. The variant reads the same 256-byte
// record from StructuredBuffer t<kIndexedRecordSlot>, indexed by a flat uint input
// (semantic kIndexedRecordSemantic0) that the generated VS fills from the instance stream.
// Every original instruction, swizzle, modifier and operand stays as it was: each used cb[N]
// vector is loaded bit-exactly into a fresh temp at entry and the cb operands become temps.
// Relative reads use an indexable temp array.
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rsr
{

constexpr unsigned kIndexedRecordSlot = 127;   // PS SRV slot of the record table
constexpr unsigned kIndexedRecordStride = 256; // bytes per record (map::ModelInstanceGpu)
constexpr const char *kIndexedRecordSemantic = "RSRREC";

struct IndexedPixelShader
{
    std::vector<std::uint8_t> code; // patched DXBC (valid checksum)
    unsigned record_register = 0;   // PS input register of RSRREC0 (.x, uint, constant interpolation)
    // Rasterizer-generated inputs (SV_IsFrontFace / SV_SampleIndex) moved one register up to make room:
    // {old,new}.
    std::vector<std::pair<unsigned, unsigned>> moved_inputs;
    unsigned record_vectors = 0; // cb vectors the shader reads (loads at entry)
};

// Rewrites `code` (ps_5_0 DXBC) so reads of constant buffer `cb_slot` come from the indexed record
// table. False (with a reason) for anything outside the verified subset: unsupported record layouts,
// index ranges over inputs, an occupied record slot, unknown signature/program layouts.
bool make_indexed_pixel_shader(const std::vector<std::uint8_t> &code, unsigned cb_slot, IndexedPixelShader &out,
                               std::string &why);

// DXBC container checksum (bytes 4..19) of `size` bytes at `data`.
void dxbc_checksum(const std::uint8_t *data, std::size_t size, std::uint32_t digest[4]);

}
