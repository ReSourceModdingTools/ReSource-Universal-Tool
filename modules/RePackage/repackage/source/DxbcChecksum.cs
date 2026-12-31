using System.Buffers.Binary;
using System.Numerics;

// The checksum in bytes 4 to 19 of a compiled Direct3D shader: MD5 over the bytes after it, with the length and the
// end mark placed the way the shader compiler does. Direct3D refuses a shader whose checksum is wrong.
internal static class DxbcChecksum
{
    private const int Start = 20;
    private static readonly int[] Turns = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
    private static readonly uint[] Sines = Enumerable.Range(1, 64).Select(i => (uint)(Math.Abs(Math.Sin(i)) * 4294967296.0)).ToArray();

    public static bool Fits(ReadOnlySpan<byte> code)
    {
        Span<uint> state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476];
        ReadOnlySpan<byte> rest = code[Start..];
        uint bits = (uint)rest.Length * 8;
        for (; rest.Length >= 64; rest = rest[64..])
            Mix(state, rest);
        Span<byte> block = stackalloc byte[64];
        block.Clear();
        if (rest.Length >= 56)
        {
            rest.CopyTo(block);
            block[rest.Length] = 0x80;
            Mix(state, block);
            block.Clear();
        }
        else
        {
            rest.CopyTo(block[4..]);
            block[4 + rest.Length] = 0x80;
        }
        BinaryPrimitives.WriteUInt32LittleEndian(block, bits);
        BinaryPrimitives.WriteUInt32LittleEndian(block[60..], (bits >> 2) | 1);
        Mix(state, block);
        for (int i = 0; i < 4; i++)
            if (BinaryPrimitives.ReadUInt32LittleEndian(code[(4 + i * 4)..]) != state[i])
                return false;
        return true;
    }

    private static void Mix(Span<uint> state, ReadOnlySpan<byte> block)
    {
        uint a = state[0], b = state[1], c = state[2], d = state[3];
        for (int i = 0; i < 64; i++)
        {
            var (value, word) = (i / 16) switch
            {
                0 => ((b & c) | (~b & d), i),
                1 => ((d & b) | (~d & c), (5 * i + 1) % 16),
                2 => (b ^ c ^ d, (3 * i + 5) % 16),
                _ => (c ^ (b | ~d), 7 * i % 16),
            };
            value += a + Sines[i] + BinaryPrimitives.ReadUInt32LittleEndian(block[(word * 4)..]);
            (a, d, c, b) = (d, c, b, b + BitOperations.RotateLeft(value, Turns[i / 16 * 4 + i % 4]));
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
    }
}
