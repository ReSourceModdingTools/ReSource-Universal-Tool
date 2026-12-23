using System.Buffers.Binary;
using System.Numerics;

internal static class ZstdMatchEncoder
{
    private static readonly int[] LiteralBases =
        [16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536];
    private static readonly int[] MatchBases =
        [35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539];

    // Emit one LZ sequence with three single-symbol tables (RFC 8878).
    // Compare its complete representation with the raw/run-length alternative.
    internal static byte[]? Encode(ReadOnlySpan<byte> data, int limit, int level)
    {
        if (data.Length < 16 || limit < 16 || level < 0)
            return null;

        var mostRecent = new int[1 << (level < 3 ? 14 : 16)];
        int indexShift = 32 - BitOperations.Log2((uint)mostRecent.Length);
        int start = 0, distance = 0, length = 0;
        for (int cursor = 0; cursor + 4 <= data.Length; cursor++)
        {
            uint word = BinaryPrimitives.ReadUInt32LittleEndian(data[cursor..]);
            int bucket = (int)(unchecked(word * 0x9E3779B1u) >> indexShift);
            int previous = mostRecent[bucket] - 1;
            mostRecent[bucket] = cursor + 1;
            if (previous < 0 || BinaryPrimitives.ReadUInt32LittleEndian(data[previous..]) != word)
                continue;
            int run = 4;
            int remaining = data.Length - cursor;
            while (run + 8 <= remaining && BinaryPrimitives.ReadUInt64LittleEndian(data[(previous + run)..]) ==
                BinaryPrimitives.ReadUInt64LittleEndian(data[(cursor + run)..]))
                run += 8;
            while (run < remaining && data[previous + run] == data[cursor + run])
                run++;
            if (run > length)
                (start, distance, length) = (cursor, cursor - previous, run);
            if (run >= 16)
                cursor += run - 4;
        }
        if (length < 12)
            return null;

        int literals = data.Length - length;
        int offsetCode = BitOperations.Log2((uint)(distance + 3));
        var literal = Describe(start, 0, 16, LiteralBases);
        var match = Describe(length, 3, 32, MatchBases);
        int bitCount = literal.Width + match.Width + offsetCode;
        ulong encodedBits = (uint)literal.Addition |
            (ulong)(uint)match.Addition << literal.Width |
            (ulong)(uint)(distance + 3 - (1 << offsetCode)) << (literal.Width + match.Width);
        encodedBits |= 1UL << bitCount;
        int bitBytes = bitCount / 8 + 1;
        int payload = 3 + literals + 5 + bitBytes;
        if (payload + 3 >= limit || payload > 128 * 1024)
            return null;

        byte[] result = new byte[payload + 3];
        Put24(result, 0, payload << 3 | 4);
        Put24(result, 3, literals << 4 | 12);
        data[..start].CopyTo(result.AsSpan(6));
        data[(start + length)..].CopyTo(result.AsSpan(6 + start));
        int at = 6 + literals;
        result[at++] = 1;
        result[at++] = 0x54;
        result[at++] = (byte)literal.Code;
        result[at++] = (byte)offsetCode;
        result[at++] = (byte)match.Code;
        for (int i = 0; i < bitBytes; i++)
            result[at + i] = (byte)(encodedBits >> (i * 8));
        return result;
    }

    private static (int Code, int Width, int Addition) Describe(int value, int firstValue, int firstCode, int[] bases)
    {
        if (value < bases[0])
            return (value - firstValue, 0, 0);
        int index = Array.BinarySearch(bases, value);
        if (index < 0)
            index = ~index - 1;
        int limit = index + 1 == bases.Length ? 65536 : bases[index + 1] - bases[index];
        return (firstCode + index, BitOperations.Log2((uint)limit), value - bases[index]);
    }

    private static void Put24(byte[] data, int at, int value)
    {
        data[at] = (byte)value;
        data[at + 1] = (byte)(value >> 8);
        data[at + 2] = (byte)(value >> 16);
    }
}
