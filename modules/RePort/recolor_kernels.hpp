#pragma once
// The heavy steps of texture_recolor.py and bc7_blocks.py on every texel, with the same results as the Python code.
namespace rsr::recolor
{
// Answers requests from standard input on standard output until the input ends (texture recolor-kernels).
// Request: operation, number of parts (u32 each), the size of each part (u64), the parts. Reply: 0 or 1 for an error,
// number of parts, sizes, parts; the part of an error is its text. Little endian, no padding.
int serve();
} // namespace rsr::recolor
