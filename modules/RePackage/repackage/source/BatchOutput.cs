using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

internal static class BatchOutput
{
    private sealed record Entry(long Offset, long Size);
    private sealed record Pack(string Path, StarMap.WrittenArchive[] Streams, string? StarMapPath, StarMap? StreamCache,
        int Compression, int Workers);
    private const int Page = 4096;

    internal static IReadOnlyList<string> Write(string directory,
        IReadOnlyList<(BuildManifest Manifest, PakBuilder Builder)> jobs)
    {
        var archiveNames = jobs.SelectMany(job => job.Builder.PotentialArchiveNames(job.Manifest.MandatoryStream,
            job.Manifest.OptionalStream)).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var job in jobs)
            job.Builder.ExcludedCacheArchiveNames = archiveNames;

        Directory.CreateDirectory(directory);
        string staging = Path.Combine(directory, ".repackage-batch-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(staging);
        bool cleanup = true;
        try
        {
            var packs = new List<Pack>();
            for (int i = 0; i < jobs.Count; i++)
            {
                var job = jobs[i];
                string file = Path.Combine(staging, i.ToString(System.Globalization.CultureInfo.InvariantCulture),
                    Path.GetFileName(job.Manifest.OutputPath));
                var built = job.Builder.WriteStaged(file, job.Manifest.MandatoryStream, job.Manifest.OptionalStream);
                packs.Add(new Pack(file, built.Archives, built.StarMapPath, job.Builder.StreamCache,
                    job.Manifest.CompressLevel, job.Manifest.CompressWorkers));
            }

            var publish = new List<(string Source, string Destination)>();
            var banks = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            var streamGroups = packs.SelectMany(pack => pack.Streams.Select(stream => (Pack: pack, Stream: stream)))
                .GroupBy(item => Path.GetFileName(item.Stream.Path), StringComparer.OrdinalIgnoreCase);
            foreach (var group in streamGroups)
            {
                string streamName = group.Key;
                string result = Path.Combine(staging, streamName);
                bool merged = MergeStreams(result, group.Select(item => item.Stream.Path).ToArray(), out var offsets);
                foreach (var item in group)
                {
                    if (merged)
                        UpdateStreamOffsets(item.Pack.Path, streamName, offsets[item.Stream.Path]);
                }
                banks.Add(streamName, result);
                publish.Add((result, Path.Combine(directory, streamName)));
            }
            var mapGroups = packs.Where(pack => pack.StarMapPath is not null)
                .GroupBy(pack => Path.GetFileName(pack.StarMapPath!), StringComparer.OrdinalIgnoreCase);
            foreach (var group in mapGroups)
            {
                string path = Path.Combine(staging, group.Key);
                StarMap[] sources = group.Select(pack => pack.StreamCache).OfType<StarMap>().Distinct().ToArray();
                StarMap.WrittenArchive[] archives = group.SelectMany(pack => pack.Streams).Select(archive => archive with
                {
                    Path = banks[Path.GetFileName(archive.Path)]
                }).Distinct().ToArray();
                StarMap.WriteCache(path, sources, archives, banks.Keys,
                    group.SelectMany(pack => StarMap.ReadPackageUses(pack.Path)));
                publish.Add((path, Path.Combine(directory, group.Key)));
            }
            foreach (Pack pack in packs)
            {
                if (pack.Compression > 0 && HasPayload(pack.Path))
                    PakCompression.Rewrite(pack.Path, true, pack.Compression, pack.Workers);
                publish.Add((pack.Path, Path.Combine(directory, Path.GetFileName(pack.Path))));
            }
            try
            {
                Publish(staging, publish);
            }
            catch (AggregateException)
            {
                cleanup = false;
                throw;
            }
            return publish.Select(item => item.Destination).ToArray();
        }
        finally
        {
            if (cleanup)
                Directory.Delete(staging, recursive: true);
        }
    }

    private static bool HasPayload(string path)
    {
        using var stream = File.OpenRead(path);
        stream.Position = 4;
        return stream.Length > (stream.ReadByte() == 7 ? 88 : 128);
    }

    private static bool MergeStreams(string output, IReadOnlyList<string> inputs,
        out Dictionary<string, Dictionary<long, long>> offsets)
    {
        offsets = new(StringComparer.OrdinalIgnoreCase);
        if (inputs.Count == 1)
        {
            File.Move(inputs[0], output);
            return false;
        }
        using var shared = new FileStream(output, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None);
        using var writer = new BinaryWriter(shared, Encoding.UTF8, leaveOpen: true);
        var newEntries = new List<Entry>();
        byte[] buffer = new byte[128 * 1024];
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        var blocks = new Dictionary<(long Size, string Digest), long>();
        foreach (string input in inputs)
        {
            using var source = new FileStream(input, FileMode.Open, FileAccess.Read);
            using var reader = new BinaryReader(source, Encoding.UTF8, leaveOpen: true);
            source.ReadExactly(buffer.AsSpan(0, Page));
            if (!buffer.AsSpan(0, 4).SequenceEqual("SRPk"u8))
                throw new InvalidDataException("Invalid STARPAK created in batch staging.");
            if (shared.Position == 0)
                shared.Write(buffer.AsSpan(0, Page));
            source.Position = source.Length - 8;
            long count = reader.ReadInt64();
            if (count < 0 || count > (source.Length - Page - 8) / 16)
                throw new InvalidDataException("Invalid batch STARPAK footer.");
            long dataEnd = source.Length - 8 - count * 16;
            source.Position = dataEnd;
            var ranges = new List<Entry>();
            for (long i = 0; i < count; i++)
            {
                long offset = reader.ReadInt64();
                long size = reader.ReadInt64();
                if (offset < Page || size <= 0 || (offset | size) % Page != 0 || offset > dataEnd || size > dataEnd - offset)
                    throw new InvalidDataException("Invalid STARPAK payload range.");
                ranges.Add(new(offset, size));
            }

            var remapped = new Dictionary<long, long>();
            offsets.Add(input, remapped);
            foreach (Entry entry in ranges)
            {
                source.Position = entry.Offset;
                long left = entry.Size;
                while (left != 0)
                {
                    int take = (int)Math.Min(left, buffer.Length);
                    source.ReadExactly(buffer.AsSpan(0, take));
                    hash.AppendData(buffer.AsSpan(0, take));
                    left -= take;
                }
                var key = (entry.Size, Convert.ToHexString(hash.GetHashAndReset()));
                if (!blocks.TryGetValue(key, out long location))
                {
                    location = shared.Position;
                    blocks.Add(key, location);
                    newEntries.Add(new(location, entry.Size));
                    source.Position = entry.Offset;
                    left = entry.Size;
                    while (left != 0)
                    {
                        int take = (int)Math.Min(left, buffer.Length);
                        source.ReadExactly(buffer.AsSpan(0, take));
                        shared.Write(buffer.AsSpan(0, take));
                        left -= take;
                    }
                }
                remapped.Add(entry.Offset, location);
            }
        }
        foreach (Entry entry in newEntries)
        {
            writer.Write(entry.Offset);
            writer.Write(entry.Size);
        }
        writer.Write((long)newEntries.Count);
        writer.Flush();
        shared.Flush(true);
        return true;
    }

    private static void UpdateStreamOffsets(string file, string name, Dictionary<long, long> offsets)
    {
        using var stream = new FileStream(file, FileMode.Open, FileAccess.ReadWrite);
        using var reader = new BinaryReader(stream, Encoding.UTF8, leaveOpen: true);
        using var writer = new BinaryWriter(stream, Encoding.UTF8, leaveOpen: true);
        byte[] header = reader.ReadBytes(88);
        bool legacy = BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(4)) == 7;
        if (!legacy)
            header = [.. header, .. reader.ReadBytes(40)];
        int streamsA = U16(header, legacy ? 56 : 72);
        int streamsB = legacy ? 0 : U16(header, 74);
        string[] mandatory = Names(reader.ReadBytes(streamsA));
        string[] optional = Names(reader.ReadBytes(streamsB));
        int a = Array.FindIndex(mandatory, path => StringComparer.OrdinalIgnoreCase.Equals(path, name));
        int b = Array.FindIndex(optional, path => StringComparer.OrdinalIgnoreCase.Equals(path, name));
        int table = legacy ? 64 : 84;
        long assetOffset = stream.Position + 16L * U16(header, legacy ? 58 : 76) +
            12L * U16(header, legacy ? 60 : 78) + 8L * I32(header, table);
        int assets = I32(header, table + 4);
        for (int i = 0; i < assets; i++)
        {
            long record = assetOffset + i * (legacy ? 72L : 80L);
            if (a >= 0)
                MoveOffset(record + 32, a);
            if (b >= 0)
                MoveOffset(record + 40, b);
        }
        stream.Flush(true);

        void MoveOffset(long at, int index)
        {
            stream.Position = at;
            long current = reader.ReadInt64();
            if (current < 0 || (current & 4095) != index)
                return;
            stream.Position = at;
            writer.Write(offsets[current & ~4095L] | (uint)index);
        }

        static string[] Names(byte[] text) => Encoding.UTF8.GetString(text)
            .Split('\0', StringSplitOptions.RemoveEmptyEntries)
            .Select(name => Path.GetFileName(name.Replace('\\', '/'))).ToArray();
    }

    private static void Publish(string staging, IReadOnlyList<(string Source, string Destination)> files)
    {
        var backups = new List<(string Backup, string Destination)>();
        var replaced = new List<string>();
        var locks = new List<FileStream>();
        try
        {
            foreach (string path in files.Select(file => file.Destination).Order(StringComparer.OrdinalIgnoreCase))
                locks.Add(new FileStream(path + ".repackage-lock", FileMode.CreateNew, FileAccess.Write,
                    FileShare.None, 1, FileOptions.DeleteOnClose));
            foreach (var file in files)
            {
                if (!File.Exists(file.Destination))
                    continue;
                string backup = Path.Combine(staging, $"backup-{backups.Count}");
                File.Move(file.Destination, backup);
                backups.Add((backup, file.Destination));
            }
            foreach (var file in files)
            {
                File.Move(file.Source, file.Destination);
                replaced.Add(file.Destination);
            }
        }
        catch (Exception failure)
        {
            var errors = new List<Exception>();
            foreach (string destination in replaced)
                Try(() => File.Delete(destination));
            foreach (var backup in backups)
                Try(() => File.Move(backup.Backup, backup.Destination));
            if (errors.Count != 0)
                throw new AggregateException($"Batch publication recovery files are in {staging}.", [failure, .. errors]);
            throw;

            void Try(Action action)
            {
                try { action(); }
                catch (Exception error) { errors.Add(error); }
            }
        }
        finally
        {
            foreach (FileStream held in locks)
                held.Dispose();
        }
    }

    private static int U16(byte[] bytes, int at) => BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(at));
    private static int I32(byte[] bytes, int at) => BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(at));
}
