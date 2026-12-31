using System.Buffers.Binary;

internal static class PakCompression
{
    private const ushort Zstd = 0x8000;
    private const ushort OtherCompression = 0x0300;
    private const uint FrameMagic = 0xFD2FB528;
    private const int BlockLimit = 128 * 1024;
    internal const int Window = 128 * 1024;

    private readonly record struct Block(int Length, bool Repeated, byte Value);

    internal static void Rewrite(string name, bool encode, int level = 6, int workers = 0)
    {
        if (level is < -5 or > 22 || workers is < 0 or > 256)
            throw new InvalidDataException("Compression level requires -5 through 22 and worker count 0 through 256.");
        string path = Path.GetFullPath(name);
        using var guard = new FileStream(path + ".repackage-lock", FileMode.CreateNew, FileAccess.Write,
            FileShare.None, 1, FileOptions.DeleteOnClose);
        string temporary = path + ".repackage-" + Guid.NewGuid().ToString("N") + ".new";
        try
        {
            using (var input = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                byte[] header = ReadHeader(input);
                ushort flags = Read16(header, 6);
                if ((flags & OtherCompression) != 0 || encode == ((flags & Zstd) != 0))
                    throw new InvalidDataException(encode ? "RPak is already encoded." : "RPak is not Zstandard encoded.");
                int expandedAt = header.Length == 88 ? 40 : 48;
                long expanded = BinaryPrimitives.ReadInt64LittleEndian(header.AsSpan(expandedAt));
                if (expanded <= header.Length)
                    throw new InvalidDataException("RPak has no payload to encode.");
                if (encode && expanded != input.Length)
                    throw new InvalidDataException("Raw RPak expanded size does not match the file.");

                using var output = new FileStream(temporary, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None);
                output.Write(header);
                if (encode)
                    EncodeFrame(input, output, expanded - header.Length, level, workers);
                else
                    DecodeFrame(input, output, expanded - header.Length);
                BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(6),
                    encode ? (ushort)(flags | Zstd) : (ushort)(flags & ~Zstd));
                BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(24), output.Length);
                output.Position = 0;
                output.Write(header);
                output.Flush(true);
            }
            File.Move(temporary, path, true);
        }
        finally
        {
            if (File.Exists(temporary))
                File.Delete(temporary);
        }
    }

    private static byte[] ReadHeader(Stream input)
    {
        byte[] leading = new byte[8];
        input.ReadExactly(leading);
        if (!leading.AsSpan(0, 4).SequenceEqual("RPak"u8))
            throw new InvalidDataException("Expected RPak magic.");
        int length = Read16(leading, 4) switch
        {
            7 => 88,
            8 => 128,
            _ => throw new InvalidDataException("RPak version 7 or 8 is required.")
        };
        byte[] header = new byte[length];
        leading.CopyTo(header, 0);
        input.ReadExactly(header.AsSpan(8));
        if (BinaryPrimitives.ReadInt64LittleEndian(header.AsSpan(24)) != input.Length)
            throw new InvalidDataException("RPak physical size does not match the header.");
        return header;
    }

    private static void EncodeFrame(Stream input, Stream output, long contentSize, int level, int workers)
    {
        using var writer = new BinaryWriter(output, System.Text.Encoding.UTF8, leaveOpen: true);
        writer.Write(FrameMagic);
        // RFC 8878 single-frame, non-single-segment, 128 KiB window.
        writer.Write((byte)0xC0);
        writer.Write((byte)0x38);
        writer.Write((ulong)contentSize);
        int parallelism = workers == 0 ? Environment.ProcessorCount : Math.Min(workers, Environment.ProcessorCount);
        int runThreshold = level <= 0 ? 48 : Math.Max(12, 36 - level);
        byte[] history = [];
        while (contentSize != 0)
        {
            int count = (int)Math.Min(parallelism, (contentSize - 1) / BlockLimit + 1);
            byte[][] source = new byte[count][];
            for (int i = 0; i < count; i++)
            {
                source[i] = new byte[(int)Math.Min(contentSize, BlockLimit)];
                input.ReadExactly(source[i]);
                contentSize -= source[i].Length;
            }

            var result = new byte[count][];
            byte[] Before(int i) => i == 0 ? history : source[i - 1];
            if (count == 1)
                result[0] = EncodeChunk(history, source[0], runThreshold, level, contentSize == 0);
            else
                Parallel.For(0, count, new ParallelOptions { MaxDegreeOfParallelism = parallelism }, i =>
                    result[i] = EncodeChunk(Before(i), source[i], runThreshold, level, contentSize == 0 && i == count - 1));
            foreach (byte[] chunk in result)
                writer.Write(chunk);
            history = source[^1];
        }
    }

    private static byte[] EncodeChunk(byte[] history, byte[] data, int runThreshold, int level, bool final)
    {
        List<Block> blocks = FindBlocks(data, data.Length, runThreshold);
        int size = blocks.Sum(block => 3 + (block.Repeated ? 1 : block.Length));
        byte[]? match = ZstdBlockEncoder.Encode([.. history, .. data], history.Length, size, level);
        if (match is not null)
        {
            if (final)
                match[0] |= 1;
            return match;
        }

        byte[] chunk = new byte[size];
        int offset = 0;
        int target = 0;
        foreach (Block block in blocks)
        {
            int bits = block.Length << 3;
            if (block.Repeated)
                bits |= 2;
            if (final && offset + block.Length == data.Length)
                bits |= 1;
            chunk[target++] = (byte)bits;
            chunk[target++] = (byte)(bits >> 8);
            chunk[target++] = (byte)(bits >> 16);
            if (block.Repeated)
                chunk[target++] = block.Value;
            else
            {
                data.AsSpan(offset, block.Length).CopyTo(chunk.AsSpan(target));
                target += block.Length;
            }
            offset += block.Length;
        }
        return chunk;
    }

    private static List<Block> FindBlocks(byte[] data, int length, int threshold)
    {
        var result = new List<Block>();
        int rawStart = 0;
        for (int cursor = 0; cursor < length;)
        {
            int begin = cursor++;
            while (cursor < length && data[cursor] == data[begin])
                cursor++;
            int size = cursor - begin;
            if (size < threshold)
                continue;
            if (rawStart < begin)
                result.Add(new(begin - rawStart, false, 0));
            result.Add(new(size, true, data[begin]));
            rawStart = cursor;
        }
        if (rawStart < length)
            result.Add(new(length - rawStart, false, 0));
        return result;
    }

    private static void DecodeFrame(Stream input, Stream output, long contentSize)
    {
        using var reader = new BinaryReader(input, System.Text.Encoding.UTF8, leaveOpen: true);
        if (reader.ReadUInt32() != FrameMagic)
            throw new InvalidDataException("Invalid Zstandard frame magic.");
        byte descriptor = reader.ReadByte();
        bool singleSegment = (descriptor & 0x20) != 0;
        bool checksummed = (descriptor & 4) != 0;
        if ((descriptor & 8) != 0)
            throw new InvalidDataException("The Zstandard frame uses a reserved flag.");
        long windowSize = contentSize;
        if (!singleSegment)
        {
            byte window = reader.ReadByte();
            long windowBase = 1L << (10 + (window >> 3));
            windowSize = windowBase + windowBase / 8 * (window & 7);
        }

        uint dictionary = (descriptor & 3) switch
        {
            0 => 0u,
            1 => reader.ReadByte(),
            2 => reader.ReadUInt16(),
            _ => reader.ReadUInt32()
        };
        if (dictionary != 0)
            throw new InvalidDataException("The Zstandard frame requires a dictionary.");

        ulong? advertised = (descriptor >> 6) switch
        {
            0 => singleSegment ? reader.ReadByte() : null,
            1 => (ulong)reader.ReadUInt16() + 256,
            2 => reader.ReadUInt32(),
            _ => reader.ReadUInt64()
        };
        if (advertised.HasValue && advertised != (ulong)contentSize)
            throw new InvalidDataException("Zstandard frame and RPak expanded sizes differ.");

        int blockLimit = (int)Math.Min(windowSize, BlockLimit);
        long retained = Math.Min(windowSize, contentSize);
        if (retained > 512L * 1024 * 1024)
            throw new InvalidDataException("The Zstandard frame exceeds the 512 MiB match window limit.");
        int historyLimit = checked((int)retained);
        byte[] history = new byte[historyLimit + blockLimit];
        byte[] compressed = new byte[blockLimit];
        int position = 0;
        var blocks = new ZstdCompressedBlocks(historyLimit, blockLimit);
        long outputStart = output.Position;
        long remaining = contentSize;
        bool last;
        do
        {
            if (position > history.Length - blockLimit)
            {
                history.AsSpan(position - historyLimit, historyLimit).CopyTo(history);
                position = historyLimit;
            }

            int bits = reader.ReadUInt16() | (reader.ReadByte() << 16);
            last = (bits & 1) != 0;
            int kind = (bits >> 1) & 3;
            int length = bits >> 3;
            if (length > blockLimit || kind is 1 or 2 && length == 0)
                throw new InvalidDataException("Invalid Zstandard block size.");

            if (kind == 2)
            {
                input.ReadExactly(compressed.AsSpan(0, length));
                length = blocks.Decode(compressed.AsSpan(0, length), history, position);
            }
            else if (kind == 0)
                input.ReadExactly(history.AsSpan(position, length));
            else if (kind == 1)
                history.AsSpan(position, length).Fill(reader.ReadByte());
            else
                throw new InvalidDataException("Reserved Zstandard block type.");

            if (length < 0 || length > blockLimit || length > remaining)
                throw new InvalidDataException("Zstandard block exceeds the RPak's expanded size.");
            output.Write(history.AsSpan(position, length));
            position += length;
            remaining -= length;
        } while (!last);
        if (checksummed)
        {
            uint expected = reader.ReadUInt32();
            output.Position = outputStart;
            if ((uint)XxHash64(output, contentSize) != expected)
                throw new InvalidDataException("Zstandard content checksum does not match.");
        }
        if (remaining != 0 || input.Position != input.Length)
            throw new InvalidDataException("Zstandard frame extent does not match its RPak header.");
    }

    private static ulong XxHash64(Stream stream, long length)
    {
        const ulong p1 = 11400714785074694791UL, p2 = 14029467366897019727UL;
        const ulong p3 = 1609587929392839161UL, p4 = 9650029242287828579UL, p5 = 2870177450012600261UL;
        byte[] buffer = new byte[64 * 1024];
        ulong a = unchecked(p1 + p2), b = p2, c = 0, d = unchecked(0UL - p1);
        long remaining = length;
        while (remaining >= 32)
        {
            int amount = (int)Math.Min(buffer.Length, remaining & ~31L);
            stream.ReadExactly(buffer.AsSpan(0, amount));
            for (int i = 0; i < amount; i += 32)
            {
                a = Mix(a, BinaryPrimitives.ReadUInt64LittleEndian(buffer.AsSpan(i)));
                b = Mix(b, BinaryPrimitives.ReadUInt64LittleEndian(buffer.AsSpan(i + 8)));
                c = Mix(c, BinaryPrimitives.ReadUInt64LittleEndian(buffer.AsSpan(i + 16)));
                d = Mix(d, BinaryPrimitives.ReadUInt64LittleEndian(buffer.AsSpan(i + 24)));
            }
            remaining -= amount;
        }
        ulong hash = p5;
        if (length >= 32)
        {
            hash = Rol(a, 1) + Rol(b, 7) + Rol(c, 12) + Rol(d, 18);
            hash = (hash ^ Mix(0, a)) * p1 + p4;
            hash = (hash ^ Mix(0, b)) * p1 + p4;
            hash = (hash ^ Mix(0, c)) * p1 + p4;
            hash = (hash ^ Mix(0, d)) * p1 + p4;
        }
        hash += (ulong)length;
        int tail = (int)remaining;
        stream.ReadExactly(buffer.AsSpan(0, tail));
        int at = 0;
        while (tail - at >= 8)
        {
            hash ^= Mix(0, BinaryPrimitives.ReadUInt64LittleEndian(buffer.AsSpan(at)));
            hash = Rol(hash, 27) * p1 + p4;
            at += 8;
        }
        if (tail - at >= 4)
        {
            hash ^= BinaryPrimitives.ReadUInt32LittleEndian(buffer.AsSpan(at)) * p1;
            hash = Rol(hash, 23) * p2 + p3;
            at += 4;
        }
        while (at < tail)
        {
            hash ^= buffer[at++] * p5;
            hash = Rol(hash, 11) * p1;
        }
        hash = (hash ^ (hash >> 33)) * p2;
        hash = (hash ^ (hash >> 29)) * p3;
        return hash ^ (hash >> 32);

        static ulong Mix(ulong acc, ulong item) => Rol(acc + item * p2, 31) * p1;
        static ulong Rol(ulong value, int bits) => System.Numerics.BitOperations.RotateLeft(value, bits);
    }

    private static ushort Read16(byte[] bytes, int offset) =>
        BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(offset));
}
