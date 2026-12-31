using System.Buffers.Binary;
using System.Numerics;

// Original decoder of Zstandard compressed blocks. Bitstream fields, normalized
// distributions and symbol lengths are from RFC 8878 sections 3.1.1 and 4.
internal sealed class ZstdCompressedBlocks(int windowSize = int.MaxValue, int blockLimit = 128 * 1024)
{
    private const int MaxBlockSize = 128 * 1024;
    private const int MaxHuffmanDepth = 11;

    internal static readonly short[] LiteralOdds =
        [4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1];
    internal static readonly short[] OffsetOdds =
        [1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1];
    internal static readonly short[] MatchOdds =
        [1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
         1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1];
    private static readonly FseTable DefaultLiterals = FseTable.Create(6, LiteralOdds);
    private static readonly FseTable DefaultOffsets = FseTable.Create(5, OffsetOdds);
    private static readonly FseTable DefaultMatches = FseTable.Create(6, MatchOdds);
    internal static readonly byte[] LiteralExtra = [1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
    internal static readonly byte[] MatchExtra = [1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
    internal static readonly int[] LiteralBase = Bases(16, LiteralExtra);
    internal static readonly int[] MatchBase = Bases(35, MatchExtra);

    private readonly byte[] literals = new byte[MaxBlockSize];
    private readonly int[] repeat = [1, 4, 8];
    private FseTable? literalLengths;
    private FseTable? offsets;
    private FseTable? matchLengths;
    private HuffmanTable? huffman;

    internal int Decode(ReadOnlySpan<byte> block, Span<byte> frameOutput, int outputPosition)
    {
        if ((uint)outputPosition > (uint)frameOutput.Length || blockLimit is < 1 or > MaxBlockSize ||
            windowSize < 1 || block.IsEmpty || block.Length > blockLimit)
            throw Invalid("compressed block extent");
        int outputLimit = outputPosition + Math.Min(blockLimit, frameOutput.Length - outputPosition);
        int read = 0;
        int literalCount = DecodeLiterals(block, ref read);
        int sequenceCount = ReadByte(block, ref read);
        if (sequenceCount == 255)
        {
            int low = ReadByte(block, ref read);
            sequenceCount = 0x7f00 + low + (ReadByte(block, ref read) << 8);
        }
        else if (sequenceCount >= 128)
            sequenceCount = ((sequenceCount - 128) << 8) | ReadByte(block, ref read);

        int output = outputPosition;
        int usedLiterals = 0;
        if (sequenceCount != 0)
        {
            if (sequenceCount > (outputLimit - output) / 3)
                throw Invalid("sequence count cannot fit the decoded block");
            int modes = ReadByte(block, ref read);
            if ((modes & 3) != 0)
                throw Invalid("reserved sequence mode bits");
            literalLengths = DecodeFseMode(modes >> 6, block, ref read, literalLengths, DefaultLiterals, 35, 9);
            offsets = DecodeFseMode((modes >> 4) & 3, block, ref read, offsets, DefaultOffsets, 31, 8);
            matchLengths = DecodeFseMode((modes >> 2) & 3, block, ref read, matchLengths, DefaultMatches, 52, 9);

            var bits = new ReverseBits(block[read..]);
            int lState = (int)bits.Read(literalLengths.Log);
            int oState = (int)bits.Read(offsets.Log);
            int mState = (int)bits.Read(matchLengths.Log);
            for (int i = 0; i < sequenceCount; i++)
            {
                FseEntry l = literalLengths.Entries[lState];
                FseEntry o = offsets.Entries[oState];
                FseEntry m = matchLengths.Entries[mState];
                uint offsetValue = (1u << o.Symbol) + bits.Read(o.Symbol);
                int matched = m.Symbol < 32 ? m.Symbol + 3 : MatchBase[m.Symbol - 32] + (int)bits.Read(MatchExtra[m.Symbol - 32]);
                int literalLength = l.Symbol < 16 ? l.Symbol : LiteralBase[l.Symbol - 16] + (int)bits.Read(LiteralExtra[l.Symbol - 16]);
                if (literalLength > literalCount - usedLiterals || literalLength > outputLimit - output)
                    throw Invalid("sequence literal extent");
                literals.AsSpan(usedLiterals, literalLength).CopyTo(frameOutput[output..]);
                usedLiterals += literalLength;
                output += literalLength;
                int distance = ResolveOffset(offsetValue, literalLength == 0);
                if (distance <= 0 || distance > output || distance > windowSize || matched > outputLimit - output)
                    throw Invalid("match exceeds history, window or decoded block");
                CopyMatch(frameOutput, output, distance, matched);
                output += matched;

                if (i + 1 == sequenceCount)
                    break;
                lState = l.Next + (int)bits.Read(l.Bits);
                mState = m.Next + (int)bits.Read(m.Bits);
                oState = o.Next + (int)bits.Read(o.Bits);
            }
            if (bits.Available != 0)
                throw Invalid("unused sequence bits");
        }
        else if (read != block.Length)
            throw Invalid("bytes after a zero sequence count");

        int lastLiterals = literalCount - usedLiterals;
        if (lastLiterals > outputLimit - output)
            throw Invalid("trailing literals exceed the decoded block");
        literals.AsSpan(usedLiterals, lastLiterals).CopyTo(frameOutput[output..]);
        return output + lastLiterals - outputPosition;
    }

    private int DecodeLiterals(ReadOnlySpan<byte> block, ref int position)
    {
        int first = ReadByte(block, ref position);
        int kind = first & 3;
        int sizeFormat = (first >> 2) & 3;
        int size;
        if (kind < 2)
        {
            if ((sizeFormat & 1) == 0)
                size = first >> 3;
            else
            {
                size = (first >> 4) | (ReadByte(block, ref position) << 4);
                if (sizeFormat == 3)
                    size |= ReadByte(block, ref position) << 12;
            }
            CheckLiteralSize(size);
            if (kind == 1)
                literals.AsSpan(0, size).Fill((byte)ReadByte(block, ref position));
            else
                ReadBytes(block, ref position, size).CopyTo(literals);
            return size;
        }

        int fieldBits = sizeFormat switch { 0 or 1 => 10, 2 => 14, _ => 18 };
        int headerBytes = (4 + fieldBits * 2) / 8;
        ulong header = (uint)first;
        for (int i = 1; i < headerBytes; i++)
            header |= (ulong)ReadByte(block, ref position) << (8 * i);
        int mask = (1 << fieldBits) - 1;
        size = (int)(header >> 4) & mask;
        CheckLiteralSize(size);
        int compressedSize = (int)(header >> (4 + fieldBits));
        ReadOnlySpan<byte> encoded = ReadBytes(block, ref position, compressedSize);
        int start = 0;
        if (kind == 2)
            huffman = HuffmanTable.Read(encoded, ref start);
        HuffmanTable table = huffman ?? throw Invalid("missing previous Huffman tree");
        encoded = encoded[start..];
        if (sizeFormat == 0)
            table.Decode(encoded, literals.AsSpan(0, size));
        else
        {
            int segment = (size + 3) / 4;
            if (encoded.Length < 6 || segment * 3 > size)
                throw Invalid("four-stream literal sizes");
            int streamStart = 6;
            for (int i = 0; i < 3; i++)
            {
                int length = BinaryPrimitives.ReadUInt16LittleEndian(encoded[(2 * i)..]);
                table.Decode(ReadBytes(encoded, ref streamStart, length), literals.AsSpan(i * segment, segment));
            }
            table.Decode(encoded[streamStart..], literals.AsSpan(3 * segment, size - 3 * segment));
        }
        return size;
    }

    private void CheckLiteralSize(int size)
    {
        if (size > blockLimit)
            throw Invalid("literal stream exceeds the decoded block maximum");
    }

    private int ResolveOffset(uint value, bool noLiterals)
    {
        // Non-repeat offsets and the zero-literal rep1-1 special both enter
        // the repeat history as new offsets. Existing ones rotate to front.
        if (value > 3 || (value == 3 && noLiterals))
        {
            uint distance = value > 3 ? value - 3 : (uint)(repeat[0] - 1);
            if (distance == 0 || distance > int.MaxValue)
                throw Invalid("match offset outside supported range");
            repeat[2] = repeat[1];
            repeat[1] = repeat[0];
            return repeat[0] = (int)distance;
        }
        int index = (int)value - 1 + (noLiterals ? 1 : 0);
        int selected = repeat[index];
        for (; index > 0; index--)
            repeat[index] = repeat[index - 1];
        return repeat[0] = selected;
    }

    private static void CopyMatch(Span<byte> output, int at, int distance, int length)
    {
        int copied = Math.Min(distance, length);
        output.Slice(at - distance, copied).CopyTo(output[at..]);
        // A short backward distance can refer to bytes produced by this match.
        while (copied < length)
        {
            int batch = Math.Min(copied, length - copied);
            output.Slice(at, batch).CopyTo(output[(at + copied)..]);
            copied += batch;
        }
    }

    private static int[] Bases(int first, ReadOnlySpan<byte> widths)
    {
        var values = new int[widths.Length];
        for (int i = 0; i < widths.Length; i++)
        {
            values[i] = first;
            first += 1 << widths[i];
        }
        return values;
    }

    private static FseTable DecodeFseMode(int mode, ReadOnlySpan<byte> data, ref int position,
        FseTable? previous, FseTable predefined, int largestSymbol, int maxLog)
    {
        if (mode == 0)
            return predefined;
        if (mode == 3)
            return previous ?? throw Invalid("missing previous FSE table");
        if (mode == 2)
            return FseTable.Read(data, ref position, largestSymbol, maxLog);
        int symbol = ReadByte(data, ref position);
        if (symbol > largestSymbol)
            throw Invalid("RLE symbol outside its alphabet");
        return new FseTable(0, [new((byte)symbol, 0, 0)]);
    }

    private readonly record struct FseEntry(byte Symbol, byte Bits, ushort Next);

    private sealed record FseTable(int Log, FseEntry[] Entries)
    {
        internal static FseTable Read(ReadOnlySpan<byte> source, ref int position, int largestSymbol, int maxLog)
        {
            var bits = new ForwardBits(source[position..]);
            int log = (int)bits.Read(4) + 5;
            if (log > maxLog)
                throw Invalid("unsupported FSE table accuracy");
            Span<short> probabilities = stackalloc short[largestSymbol + 1];
            probabilities.Clear();
            int remaining = 1 << log;
            int symbol = 0;
            while (remaining > 0)
            {
                if (symbol > largestSymbol)
                    throw Invalid("FSE distribution exceeds symbol alphabet");
                int lowBits = BitOperations.Log2((uint)(remaining + 1));
                int pivot = 1 << lowBits;
                int shortValues = 2 * pivot - remaining - 2;
                int value = (int)bits.Peek(lowBits);
                if (value < shortValues)
                    bits.Skip(lowBits);
                else
                {
                    value = (int)bits.Read(lowBits + 1);
                    if (value >= pivot)
                        value -= shortValues;
                }
                int frequency = value - 1;
                probabilities[symbol++] = (short)frequency;
                remaining -= Math.Abs(frequency);
                if (remaining < 0)
                    throw Invalid("FSE probabilities exceed the table size");
                if (frequency == 0)
                {
                    int zeroRun;
                    do
                    {
                        zeroRun = (int)bits.Read(2);
                        symbol += zeroRun;
                        if (symbol > largestSymbol)
                            throw Invalid("FSE zero run exceeds symbol alphabet");
                    } while (zeroRun == 3);
                }
            }
            position += bits.BytesUsed;
            return Create(log, probabilities);
        }

        internal static FseTable Create(int log, ReadOnlySpan<short> probabilities)
        {
            int size = 1 << log;
            int total = 0;
            int present = 0;
            int unreserved = size;
            var symbols = new byte[size];
            Span<int> occurrence = stackalloc int[probabilities.Length];
            for (int symbol = 0; symbol < probabilities.Length; symbol++)
            {
                int count = probabilities[symbol];
                occurrence[symbol] = Math.Abs(count);
                total += occurrence[symbol];
                if (count != 0)
                    present++;
                if (count == -1)
                    symbols[--unreserved] = (byte)symbol;
            }
            if (total != size || present < 2)
                throw Invalid("incomplete or degenerate FSE distribution");
            int position = 0;
            int step = size / 2 + size / 8 + 3;
            for (int symbol = 0; symbol < probabilities.Length; symbol++)
            {
                for (int i = 0; i < probabilities[symbol]; i++)
                {
                    symbols[position] = (byte)symbol;
                    do
                        position = (position + step) & (size - 1);
                    while (position >= unreserved);
                }
            }
            if (position != 0)
                throw Invalid("FSE state spread does not cover its table");

            var entries = new FseEntry[size];
            for (int i = 0; i < size; i++)
            {
                byte symbol = symbols[i];
                int rank = occurrence[symbol]++;
                int bits = log - BitOperations.Log2((uint)rank);
                entries[i] = new(symbol, (byte)bits, (ushort)((rank << bits) - size));
            }
            return new(log, entries);
        }
    }

    private readonly record struct HuffmanEntry(byte Symbol, byte Bits);

    private sealed record HuffmanTable(int Depth, HuffmanEntry[] Entries)
    {
        internal static HuffmanTable Read(ReadOnlySpan<byte> input, ref int position)
        {
            int mode = ReadByte(input, ref position);
            Span<byte> weights = stackalloc byte[256];
            int count;
            if (mode >= 128)
            {
                count = mode - 127;
                ReadOnlySpan<byte> packed = ReadBytes(input, ref position, (count + 1) / 2);
                for (int i = 0; i < count; i++)
                    weights[i] = (byte)((packed[i / 2] >> ((i & 1) == 0 ? 4 : 0)) & 15);
            }
            else
                count = DecodeWeights(ReadBytes(input, ref position, mode), weights);

            int total = 0;
            for (int i = 0; i < count; i++)
            {
                if (weights[i] > MaxHuffmanDepth)
                    throw Invalid("Huffman weight exceeds maximum tree depth");
                if (weights[i] != 0)
                    total += 1 << (weights[i] - 1);
            }
            if (total == 0 || total >= (1 << MaxHuffmanDepth))
                throw Invalid("empty or overfull Huffman tree");
            int depth = BitOperations.Log2((uint)total) + 1;
            int remainder = (1 << depth) - total;
            if (!BitOperations.IsPow2(remainder))
                throw Invalid("Huffman weights do not complete a binary tree");
            weights[count++] = (byte)(BitOperations.Log2((uint)remainder) + 1);

            var entries = new HuffmanEntry[1 << depth];
            int start = 0;
            for (int weight = 1; weight <= depth; weight++)
            {
                int run = 1 << (weight - 1);
                for (int symbol = 0; symbol < count; symbol++)
                {
                    if (weights[symbol] != weight)
                        continue;
                    entries.AsSpan(start, run).Fill(new((byte)symbol, (byte)(depth + 1 - weight)));
                    start += run;
                }
            }
            if (start != entries.Length)
                throw Invalid("incomplete Huffman decoding table");
            return new(depth, entries);
        }

        private static int DecodeWeights(ReadOnlySpan<byte> source, Span<byte> destination)
        {
            int position = 0;
            FseTable table = FseTable.Read(source, ref position, MaxHuffmanDepth, 6);
            var bits = new ReverseBits(source[position..]);
            int state = (int)bits.Read(table.Log);
            int alternate = (int)bits.Read(table.Log);
            int count = 0;
            while (count < destination.Length - 2)
            {
                FseEntry entry = table.Entries[state];
                destination[count++] = entry.Symbol;
                if (entry.Bits > bits.Available)
                {
                    destination[count++] = table.Entries[alternate].Symbol;
                    return count;
                }
                (state, alternate) = (alternate, entry.Next + (int)bits.Read(entry.Bits));
            }
            throw Invalid("too many Huffman weights");
        }

        internal void Decode(ReadOnlySpan<byte> source, Span<byte> destination)
        {
            var bits = new ReverseBits(source);
            for (int i = 0; i < destination.Length; i++)
            {
                int available = Math.Min(Depth, bits.Available);
                int prefix = (int)bits.Peek(available) << (Depth - available);
                HuffmanEntry entry = Entries[prefix];
                bits.Skip(entry.Bits);
                destination[i] = entry.Symbol;
            }
            if (bits.Available != 0)
                throw Invalid("unused Huffman bits");
        }
    }

    private ref struct ForwardBits
    {
        private readonly ReadOnlySpan<byte> source;
        private int consumed;
        internal readonly int BytesUsed => (consumed + 7) / 8;

        internal ForwardBits(ReadOnlySpan<byte> source)
        {
            this.source = source;
        }

        internal readonly uint Peek(int count)
        {
            if (count > source.Length * 8 - consumed)
                throw Invalid("truncated FSE distribution");
            return BitsAt(source, consumed, count);
        }

        internal void Skip(int count) => consumed += count;

        internal uint Read(int count)
        {
            uint result = Peek(count);
            Skip(count);
            return result;
        }
    }

    private ref struct ReverseBits
    {
        private readonly ReadOnlySpan<byte> source;
        internal int Available { get; private set; }

        internal ReverseBits(ReadOnlySpan<byte> bytes)
        {
            if (bytes.IsEmpty || bytes[^1] == 0)
                throw Invalid("missing backward bitstream end mark");
            source = bytes;
            Available = (bytes.Length - 1) * 8 + BitOperations.Log2(bytes[^1]);
        }

        internal readonly uint Peek(int count)
        {
            if (count > Available)
                throw Invalid("backward bitstream exhausted");
            return BitsAt(source, Available - count, count);
        }

        internal void Skip(int count)
        {
            if (count > Available)
                throw Invalid("backward bitstream exhausted");
            Available -= count;
        }

        internal uint Read(int count)
        {
            uint value = Peek(count);
            Available -= count;
            return value;
        }
    }

    private static uint BitsAt(ReadOnlySpan<byte> data, int firstBit, int count)
    {
        if (count == 0)
            return 0;
        int start = firstBit / 8;
        int shift = firstBit & 7;
        int bytes = (shift + count + 7) / 8;
        ulong chunk = 0;
        for (int i = 0; i < bytes; i++)
            chunk |= (ulong)data[start + i] << (8 * i);
        return (uint)(chunk >> shift) & ((1u << count) - 1);
    }

    private static int ReadByte(ReadOnlySpan<byte> data, ref int position) => ReadBytes(data, ref position, 1)[0];

    private static ReadOnlySpan<byte> ReadBytes(ReadOnlySpan<byte> data, ref int position, int length)
    {
        if (length < 0 || length > data.Length - position)
            throw Invalid("truncated compressed block field");
        ReadOnlySpan<byte> result = data.Slice(position, length);
        position += length;
        return result;
    }

    private static InvalidDataException Invalid(string detail) => new($"Invalid Zstandard {detail}.");
}
