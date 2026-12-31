using System.Buffers.Binary;
using System.Numerics;

// Writes compressed Zstandard blocks (RFC 8878): matches in the window, Huffman literals and FSE sequences.
internal static class ZstdBlockEncoder
{
    private const int ShortestMatch = 4;
    private const int HashLog = 16;

    private readonly record struct Sequence(int Literals, int Match, int Offset);

    private readonly record struct Coded(byte Code, byte Width, uint Addition);

    // `data` starts with up to 1 window of the bytes before the block; the block begins at `start`.
    // Returns null when the block does not get smaller than `limit`.
    internal static byte[]? Encode(ReadOnlySpan<byte> data, int start, int limit, int level)
    {
        if (data.Length - start < 16)
            return null;
        List<Sequence> sequences = FindSequences(data, start, level, out byte[] literals);
        byte[] section = EncodeLiterals(literals);
        byte[] coded = EncodeSequences(sequences);
        int payload = section.Length + coded.Length;
        if (payload + 3 >= limit || payload >= data.Length - start)
            return null;
        byte[] result = new byte[payload + 3];
        Put(result, 0, (uint)payload << 3 | 4, 3);
        section.CopyTo(result, 3);
        coded.CopyTo(result, 3 + section.Length);
        return result;
    }

    private static List<Sequence> FindSequences(ReadOnlySpan<byte> data, int start, int level, out byte[] literals)
    {
        int attempts = level <= 2 ? 1 : 1 << Math.Min(level / 2, 10);
        int patience = level < 5 ? 0 : level < 13 ? 1 : 2;
        var heads = new int[1 << HashLog];
        var chain = new int[data.Length];
        int indexed = 0;
        var sequences = new List<Sequence>();
        byte[] rest = new byte[data.Length - start];
        int restLength = 0, anchor = start;
        // Distances of the last matches of this block; 0 while the block has not set them.
        Span<int> recent = stackalloc int[3];

        for (int cursor = start; cursor + ShortestMatch <= data.Length;)
        {
            var (length, distance, gain) = Search(data, cursor, recent[0]);
            if (length == 0)
            {
                // Levels below 0 look at fewer places the longer nothing matches.
                cursor += level < 0 ? 1 + (cursor - anchor) * -level / 64 : 1;
                continue;
            }
            for (int wait = 1; wait <= patience && cursor + wait + ShortestMatch <= data.Length; wait++)
            {
                var later = Search(data, cursor + wait, recent[0]);
                if (later.Gain <= gain + 4 * wait)
                    continue;
                cursor += wait;
                (length, distance, gain) = later;
                wait = 0;
            }
            while (cursor > anchor && cursor > distance && data[cursor - 1] == data[cursor - 1 - distance])
            {
                cursor--;
                length++;
            }

            int run = cursor - anchor;
            data.Slice(anchor, run).CopyTo(rest.AsSpan(restLength));
            restLength += run;
            sequences.Add(new(run, length, TakeOffset(recent, distance, run == 0)));
            cursor += length;
            anchor = cursor;
        }
        data[anchor..].CopyTo(rest.AsSpan(restLength));
        restLength += data.Length - anchor;
        literals = rest[..restLength];
        return sequences;

        (int Length, int Distance, int Gain) Search(ReadOnlySpan<byte> data, int at, int last)
        {
            uint word = BinaryPrimitives.ReadUInt32LittleEndian(data[at..]);
            for (; indexed < at; indexed++)
            {
                ref int head = ref heads[Hash(BinaryPrimitives.ReadUInt32LittleEndian(data[indexed..]))];
                chain[indexed] = head;
                head = indexed + 1;
            }
            (int Length, int Distance, int Gain) best = default;
            if (last != 0 && last <= at && BinaryPrimitives.ReadUInt32LittleEndian(data[(at - last)..]) == word)
            {
                int length = data[at..].CommonPrefixLength(data[(at - last)..]);
                best = (length, last, length * 4);
            }
            int candidate = heads[Hash(word)] - 1;
            for (int left = attempts; candidate >= 0 && at - candidate <= PakCompression.Window && left > 0; left--)
            {
                if (BinaryPrimitives.ReadUInt32LittleEndian(data[candidate..]) == word)
                {
                    int length = data[at..].CommonPrefixLength(data[candidate..]);
                    int gain = length * 4 - BitOperations.Log2((uint)(at - candidate + 3));
                    if (gain > best.Gain)
                        best = (length, at - candidate, gain);
                    if (at + length == data.Length)
                        break;
                }
                candidate = chain[candidate] - 1;
            }
            return best;
        }
    }

    private static int Hash(uint word) => (int)(unchecked(word * 0x9E3779B1u) >> (32 - HashLog));

    // Offset values 1 to 3 repeat a recent distance; without literals before the match they mean the next one.
    private static int TakeOffset(Span<int> recent, int distance, bool adjacent)
    {
        int slot = recent.IndexOf(distance);
        int value = distance + 3;
        if (!adjacent && slot >= 0)
            value = slot + 1;
        else if (adjacent && slot > 0)
            value = slot;
        else if (adjacent && recent[0] > 1 && distance == recent[0] - 1)
            value = 3;
        if (value > 3 || slot < 0)
            slot = 2;
        for (; slot > 0; slot--)
            recent[slot] = recent[slot - 1];
        recent[0] = distance;
        return value;
    }

    private static byte[] EncodeLiterals(byte[] literals)
    {
        int size = literals.Length;
        if (size > 1 && literals.AsSpan().IndexOfAnyExcept(literals[0]) < 0)
            return [.. LiteralHeader(1, size), literals[0]];
        byte[] plain = [.. LiteralHeader(0, size), .. literals];
        if (size < 32)
            return plain;

        var counts = new int[256];
        foreach (byte value in literals)
            counts[value]++;
        int[] lengths = HuffmanLengths(counts, 11);
        byte[]? tree = EncodeTree(lengths, out uint[] codes);
        if (tree is null)
            return plain;

        bool split = size >= 1024;
        var body = new List<byte>(tree);
        if (split)
        {
            int part = (size + 3) / 4;
            byte[][] streams = [.. Enumerable.Range(0, 4).Select(i =>
                Stream(literals.AsSpan(i * part, Math.Min(part, size - i * part))))];
            byte[] jumps = new byte[6];
            for (int i = 0; i < 3; i++)
                Put(jumps, i * 2, (uint)streams[i].Length, 2);
            body.AddRange(jumps);
            foreach (byte[] stream in streams)
                body.AddRange(stream);
        }
        else
            body.AddRange(Stream(literals));
        if (body.Count >= size)
            return plain;

        int format = !split ? 0 : size < 1 << 14 ? 2 : 3;
        int width = format switch { 0 => 10, 2 => 14, _ => 18 };
        byte[] header = new byte[(4 + width * 2) / 8];
        Put(header, 0, 2u | (uint)format << 2 | (ulong)(uint)size << 4 | (ulong)(uint)body.Count << (4 + width), header.Length);
        return [.. header, .. body];

        byte[] Stream(ReadOnlySpan<byte> values)
        {
            var bits = new BitWriter(values.Length);
            for (int i = values.Length - 1; i >= 0; i--)
                bits.Add(codes[values[i]], lengths[values[i]]);
            return bits.Finish();
        }
    }

    private static byte[] LiteralHeader(int type, int size)
    {
        byte[] header = new byte[size < 32 ? 1 : size < 4096 ? 2 : 3];
        uint value = header.Length switch { 1 => (uint)size << 3, 2 => (uint)size << 4 | 4, _ => (uint)size << 4 | 12 };
        Put(header, 0, value | (uint)type, header.Length);
        return header;
    }

    // Package-merge: the best code lengths that are not over `longest`.
    private static int[] HuffmanLengths(int[] counts, int longest)
    {
        var leaves = Enumerable.Range(0, counts.Length).Where(symbol => counts[symbol] != 0)
            .Select(symbol => (Weight: (long)counts[symbol], Symbols: new[] { symbol })).OrderBy(item => item.Weight).ToArray();
        var packages = leaves;
        for (int i = 1; i < longest; i++)
        {
            packages = [.. leaves.Concat(packages.Chunk(2).Where(pair => pair.Length == 2)
                .Select(pair => (pair[0].Weight + pair[1].Weight, (int[])[.. pair[0].Symbols, .. pair[1].Symbols])))
                .OrderBy(item => item.Item1)];
        }
        var lengths = new int[counts.Length];
        foreach (var package in packages.Take(2 * leaves.Length - 2))
        {
            foreach (int symbol in package.Symbols)
                lengths[symbol]++;
        }
        return lengths;
    }

    private static byte[]? EncodeTree(int[] lengths, out uint[] codes)
    {
        int longest = lengths.Max();
        byte[] weights = [.. lengths.Select(length => (byte)(length == 0 ? 0 : longest + 1 - length))];
        codes = new uint[lengths.Length];
        uint place = 0;
        for (int weight = 1; weight <= longest; weight++)
        {
            for (int symbol = 0; symbol < weights.Length; symbol++)
            {
                if (weights[symbol] != weight)
                    continue;
                codes[symbol] = place >> (weight - 1);
                place += 1u << (weight - 1);
            }
        }

        // The weight of the last symbol is not stored.
        weights = weights[..Array.FindLastIndex(weights, weight => weight != 0)];
        byte[]? coded = null;
        if (weights.Length > 2 && weights.Distinct().Count() > 1)
        {
            FseEncoder table = FseEncoder.For(weights, 6);
            var bits = new BitWriter(weights.Length);
            Span<int> states = stackalloc int[2];
            for (int i = weights.Length - 1; i >= 0; i--)
            {
                if (i >= weights.Length - 2)
                    states[i & 1] = table.Begin(weights[i]);
                else
                    table.Add(bits, ref states[i & 1], weights[i]);
            }
            bits.Add((uint)states[1], table.Log);
            bits.Add((uint)states[0], table.Log);
            coded = [.. table.Header, .. bits.Finish()];
            if (coded.Length > 127)
                coded = null;
        }
        if (weights.Length <= 128 && (coded is null || coded.Length > (weights.Length + 1) / 2))
        {
            byte[] direct = new byte[1 + (weights.Length + 1) / 2];
            direct[0] = (byte)(127 + weights.Length);
            for (int i = 0; i < weights.Length; i++)
                direct[1 + i / 2] |= (byte)(weights[i] << (i % 2 == 0 ? 4 : 0));
            return direct;
        }
        return coded is null ? null : [(byte)coded.Length, .. coded];
    }

    private static byte[] EncodeSequences(List<Sequence> sequences)
    {
        int count = sequences.Count;
        if (count == 0)
            return [0];
        byte[] header = count < 128 ? [(byte)count] : count < 0x7F00 ? [(byte)((count >> 8) + 128), (byte)count]
            : [255, (byte)(count - 0x7F00), (byte)((count - 0x7F00) >> 8)];
        var literals = new Coded[count];
        var offsets = new Coded[count];
        var matches = new Coded[count];
        for (int i = 0; i < count; i++)
        {
            literals[i] = Code(sequences[i].Literals, 0, ZstdCompressedBlocks.LiteralBase, ZstdCompressedBlocks.LiteralExtra);
            matches[i] = Code(sequences[i].Match, 3, ZstdCompressedBlocks.MatchBase, ZstdCompressedBlocks.MatchExtra);
            int log = BitOperations.Log2((uint)sequences[i].Offset);
            offsets[i] = new((byte)log, (byte)log, (uint)sequences[i].Offset - (1u << log));
        }

        FseEncoder literal = FseEncoder.Best(literals.Select(item => item.Code).ToArray(), 9, 6, ZstdCompressedBlocks.LiteralOdds);
        FseEncoder offset = FseEncoder.Best(offsets.Select(item => item.Code).ToArray(), 8, 5, ZstdCompressedBlocks.OffsetOdds);
        FseEncoder match = FseEncoder.Best(matches.Select(item => item.Code).ToArray(), 9, 6, ZstdCompressedBlocks.MatchOdds);
        var bits = new BitWriter(count * 4);
        int last = count - 1;
        int matchState = match.Begin(matches[last].Code);
        int offsetState = offset.Begin(offsets[last].Code);
        int literalState = literal.Begin(literals[last].Code);
        for (int i = last; i >= 0; i--)
        {
            if (i != last)
            {
                offset.Add(bits, ref offsetState, offsets[i].Code);
                match.Add(bits, ref matchState, matches[i].Code);
                literal.Add(bits, ref literalState, literals[i].Code);
            }
            bits.Add(literals[i].Addition, literals[i].Width);
            bits.Add(matches[i].Addition, matches[i].Width);
            bits.Add(offsets[i].Addition, offsets[i].Width);
        }
        bits.Add((uint)matchState, match.Log);
        bits.Add((uint)offsetState, offset.Log);
        bits.Add((uint)literalState, literal.Log);
        byte modes = (byte)(literal.Mode << 6 | offset.Mode << 4 | match.Mode << 2);
        return [.. header, modes, .. literal.Header, .. offset.Header, .. match.Header, .. bits.Finish()];
    }

    private static Coded Code(int value, int smallest, int[] bases, byte[] widths)
    {
        if (value < bases[0])
            return new((byte)(value - smallest), 0, 0);
        int index = Array.BinarySearch(bases, value);
        if (index < 0)
            index = ~index - 1;
        return new((byte)(bases[0] - smallest + index), widths[index], (uint)(value - bases[index]));
    }

    private static void Put(Span<byte> data, int at, ulong value, int bytes)
    {
        for (int i = 0; i < bytes; i++)
            data[at + i] = (byte)(value >> (i * 8));
    }

    private sealed class BitWriter(int expected)
    {
        private readonly List<byte> bytes = new(expected);
        private ulong pending;
        private int width;

        internal void Add(uint value, int bits)
        {
            pending |= (value & ((1UL << bits) - 1)) << width;
            for (width += bits; width >= 8; width -= 8)
            {
                bytes.Add((byte)pending);
                pending >>= 8;
            }
        }

        // The reader starts at the end and looks for the highest set bit.
        internal byte[] Finish()
        {
            Add(1, 1);
            return Flush();
        }

        internal byte[] Flush()
        {
            if (width != 0)
                bytes.Add((byte)pending);
            return [.. bytes];
        }
    }

    private sealed class FseEncoder
    {
        private readonly short[] odds;
        private readonly int[] states;
        private readonly int[] widths;
        private readonly int[] finds;

        internal int Log { get; }
        internal int Mode { get; }
        internal byte[] Header { get; }

        private FseEncoder(short[] odds, int log, int mode, byte[] header)
        {
            (this.odds, Log, Mode, Header) = (odds, log, mode, header);
            int size = 1 << log;
            states = new int[size];
            widths = new int[odds.Length];
            finds = new int[odds.Length];
            var cells = new int[size];
            int high = size - 1;
            for (int symbol = 0; symbol < odds.Length; symbol++)
            {
                if (odds[symbol] == -1)
                    cells[high--] = symbol;
            }
            int at = 0;
            for (int symbol = 0; symbol < odds.Length; symbol++)
            {
                for (int i = 0; i < odds[symbol]; i++)
                {
                    cells[at] = symbol;
                    do
                        at = (at + (size >> 1) + (size >> 3) + 3) & (size - 1);
                    while (at > high);
                }
            }

            var next = new int[odds.Length];
            int total = 0;
            for (int symbol = 0; symbol < odds.Length; symbol++)
            {
                int share = Math.Abs((int)odds[symbol]);
                next[symbol] = total;
                if (share == 1)
                    (widths[symbol], finds[symbol]) = ((log << 16) - size, total - 1);
                else if (share > 1)
                {
                    int bits = log - BitOperations.Log2((uint)share - 1);
                    (widths[symbol], finds[symbol]) = ((bits << 16) - (share << bits), total - share);
                }
                total += share;
            }
            for (int cell = 0; cell < size; cell++)
                states[next[cells[cell]]++] = size + cell;
        }

        internal int Begin(int symbol)
        {
            if (Log == 0)
                return 0;
            int bits = (widths[symbol] + (1 << 15)) >> 16;
            return states[(((bits << 16) - widths[symbol]) >> bits) + finds[symbol]];
        }

        internal void Add(BitWriter output, ref int state, int symbol)
        {
            if (Log == 0)
                return;
            int bits = (state + widths[symbol]) >> 16;
            output.Add((uint)state, bits);
            state = states[(state >> bits) + finds[symbol]];
        }

        internal static FseEncoder For(ReadOnlySpan<byte> symbols, int longest)
        {
            var counts = new int[Largest(symbols) + 1];
            foreach (byte symbol in symbols)
                counts[symbol]++;
            int needed = BitOperations.Log2((uint)counts.Count(count => count != 0)) + 1;
            int log = Math.Clamp(BitOperations.Log2((uint)symbols.Length) - 1, Math.Max(5, needed), longest);
            short[] odds = Normalize(counts, symbols.Length, log);
            return new FseEncoder(odds, log, 2, Describe(odds, log));
        }

        // The smallest of: 1 symbol only, the table of the format, a table of its own.
        internal static FseEncoder Best(byte[] symbols, int longest, int defaultLog, short[] defaults)
        {
            if (symbols.AsSpan().IndexOfAnyExcept(symbols[0]) < 0)
                return new FseEncoder([1], 0, 1, [symbols[0]]);
            FseEncoder own = For(symbols, longest);
            if (Largest(symbols) >= defaults.Length)
                return own;
            var shared = new FseEncoder(defaults, defaultLog, 0, []);
            return shared.Cost(symbols) <= own.Cost(symbols) + own.Header.Length * 8 ? shared : own;
        }

        private static int Largest(ReadOnlySpan<byte> symbols)
        {
            int largest = 0;
            foreach (byte symbol in symbols)
                largest = Math.Max(largest, symbol);
            return largest;
        }

        private double Cost(byte[] symbols) => symbols.Sum(symbol => Log - Math.Log2(Math.Abs((int)odds[symbol])));

        private static short[] Normalize(int[] counts, int total, int log)
        {
            int size = 1 << log;
            short[] odds = [.. counts.Select(count => (short)(count == 0 ? 0
                : Math.Max(1, (int)Math.Round((double)count * size / total))))];
            for (int left = size - odds.Sum(value => value); left != 0; left -= Math.Sign(left))
            {
                int step = Math.Sign(left);
                int best = Enumerable.Range(0, odds.Length).Where(i => odds[i] > (step > 0 ? 0 : 1))
                    .MaxBy(i => counts[i] * Math.Log2((double)(odds[i] + step) / odds[i]));
                odds[best] += (short)step;
            }
            return odds;
        }

        private static byte[] Describe(short[] odds, int log)
        {
            var bits = new BitWriter(odds.Length);
            bits.Add((uint)log - 5, 4);
            int remaining = (1 << log) + 1, threshold = 1 << log, width = log + 1;
            for (int symbol = 0; remaining > 1;)
            {
                int share = odds[symbol++];
                int spare = 2 * threshold - 1 - remaining;
                remaining -= Math.Abs(share);
                int value = share + 1;
                if (value >= threshold)
                    value += spare;
                bits.Add((uint)value, width - (value < spare ? 1 : 0));
                while (remaining < threshold)
                {
                    width--;
                    threshold >>= 1;
                }
                if (share != 0 || remaining <= 1)
                    continue;
                int zeros = 0;
                for (; odds[symbol] == 0; symbol++)
                    zeros++;
                for (; zeros >= 3; zeros -= 3)
                    bits.Add(3, 2);
                bits.Add((uint)zeros, 2);
            }
            return bits.Flush();
        }
    }
}
