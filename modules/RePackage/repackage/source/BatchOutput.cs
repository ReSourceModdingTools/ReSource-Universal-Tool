using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

internal static class BatchOutput
{
    private sealed record Entry(long Offset, long Size);
    private sealed record Pack(string Path, StarMap.WrittenArchive[] Streams, string? StarMapPath, StarMap? StreamCache,
        int Compression, int Workers);
    private const int Page = 4096;
    private const int PieceSize = 4 << 20;
    private const string StagingName = ".repackage-batch-";
    private const string InUse = FileLock.Suffix;
    private const string Journal = "publish.journal";

    internal static IReadOnlyList<string> Write(string directory,
        IReadOnlyList<(BuildManifest Manifest, PakBuilder Builder)> jobs)
    {
        var archiveNames = jobs.SelectMany(job => job.Builder.PotentialArchiveNames(job.Manifest.MandatoryStream,
            job.Manifest.OptionalStream)).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var job in jobs)
            job.Builder.ExcludedCacheArchiveNames = archiveNames;

        Directory.CreateDirectory(directory);
        Recover(directory);
        string staging = Path.Combine(directory, StagingName + Guid.NewGuid().ToString("N"));
        using var running = new FileStream(staging + InUse, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1,
            FileOptions.DeleteOnClose);
        Directory.CreateDirectory(staging);
        bool cleanup = true;
        try
        {
            var packs = new Pack[jobs.Count];
            void Stage(int i)
            {
                var job = jobs[i];
                string file = Path.Combine(staging, i.ToString(System.Globalization.CultureInfo.InvariantCulture),
                    Path.GetFileName(job.Manifest.OutputPath));
                var built = job.Builder.WriteStaged(file, job.Manifest.MandatoryStream, job.Manifest.OptionalStream);
                packs[i] = new Pack(file, built.Archives, built.StarMapPath, job.Builder.StreamCache,
                    job.Manifest.CompressLevel, job.Manifest.CompressWorkers);
            }
            SharedCores.For(jobs.Count, Stage);

            var publish = new List<(string Source, string Destination)>();
            var banks = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            var blocks = new Dictionary<string, Dictionary<long, StarMap.WrittenBlock>>(StringComparer.OrdinalIgnoreCase);
            var streamGroups = packs.SelectMany(pack => pack.Streams.Select(stream => (Pack: pack, Stream: stream)))
                .GroupBy(item => Path.GetFileName(item.Stream.Path), StringComparer.OrdinalIgnoreCase);
            foreach (var group in streamGroups)
            {
                string streamName = group.Key;
                var written = new Dictionary<long, StarMap.WrittenBlock>();
                string result = Path.Combine(staging, streamName);
                bool merged = MergeStreams(result, group.Select(item => item.Stream.Path).ToArray(), out var offsets);
                foreach (var item in group)
                {
                    if (merged)
                        UpdateStreamOffsets(item.Pack.Path, streamName, offsets[item.Stream.Path]);
                    foreach (var (offset, block) in item.Stream.Blocks ?? new Dictionary<long, StarMap.WrittenBlock>())
                        written[merged ? offsets[item.Stream.Path][offset] : offset] = block;
                }
                blocks.Add(streamName, written);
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
                    Path = banks[Path.GetFileName(archive.Path)],
                    Blocks = blocks[Path.GetFileName(archive.Path)]
                }).Distinct().ToArray();
                JobLog.Timed("write " + group.Key, () => StarMap.WriteCache(path, sources, archives, banks.Keys,
                    group.SelectMany(pack => StarMap.ReadPackageUses(pack.Path))));
                publish.Add((path, Path.Combine(directory, group.Key)));
            }
            foreach (Pack pack in packs)
            {
                if (pack.Compression != 0 && HasPayload(pack.Path))
                    PakCompression.Rewrite(pack.Path, true, pack.Compression, pack.Workers);
                publish.Add((pack.Path, Path.Combine(directory, Path.GetFileName(pack.Path))));
            }
            var (retired, notes) = RetiredStreams(directory, staging, jobs, publish);
            try
            {
                Publish(staging, publish, retired);
            }
            catch (AggregateException)
            {
                cleanup = false;
                throw;
            }
            foreach (string note in notes)
                Console.WriteLine("note: " + note);
            return publish.Select(item => item.Destination).ToArray();
        }
        finally
        {
            if (cleanup)
                Discard(staging);
        }
    }

    // Puts back what a build replaced when it was stopped while it published, and removes the staging it left.
    internal static void Recover(string directory)
    {
        foreach (string staging in Directory.GetDirectories(directory, StagingName + "*"))
        {
            if (File.Exists(staging + InUse))
                continue; // That build is still running.
            string journal = Path.Combine(staging, Journal);
            if (File.Exists(journal))
            {
                var moves = File.ReadAllLines(journal).Select(line => line.Split('\t')).ToArray();
                foreach (string[] move in moves.Where(move => move[0] == "new"))
                {
                    if (!File.Exists(Path.Combine(staging, move[1])))
                        File.Delete(Path.Combine(directory, move[2]));
                }
                foreach (string[] move in moves.Where(move => move[0] == "old"))
                {
                    string backup = Path.Combine(staging, move[1]);
                    if (File.Exists(backup))
                        File.Move(backup, Path.Combine(directory, move[2]), overwrite: true);
                }
                File.Delete(journal);
            }
            Discard(staging);
        }
    }

    // What another program still holds stays for the next build to remove; it says nothing about the package.
    private static void Discard(string staging)
    {
        try
        {
            Directory.Delete(staging, recursive: true);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            Console.WriteLine($"note: {staging} is still in use and is removed by the next build: {error.Message}");
        }
    }

    // The STARPAK files the replaced packages wrote under the names of these packages and nothing streams from any more.
    private static (List<string> Files, List<string> Notes) RetiredStreams(string directory, string staging,
        IReadOnlyList<(BuildManifest Manifest, PakBuilder Builder)> jobs, IReadOnlyList<(string Source, string Destination)> publish)
    {
        var files = new List<string>();
        var notes = new List<string>();
        var written = publish.ToDictionary(file => Path.GetFileName(file.Destination), file => file.Source,
            StringComparer.OrdinalIgnoreCase);
        var used = new Dictionary<string, string[]?>(StringComparer.OrdinalIgnoreCase);
        string[]? Uses(string package) => used.TryGetValue(package, out string[]? names) ? names
            : used[package] = StreamNames(package, staging);
        bool Names(string package, string stream) => Uses(package)!.Contains(stream, StringComparer.OrdinalIgnoreCase);

        foreach (var job in jobs)
        {
            string replaced = job.Manifest.OutputPath;
            string package = Path.GetFileName(replaced);
            if (!File.Exists(replaced) || Uses(replaced) is not string[] before)
                continue;
            foreach (string stream in job.Builder.PotentialArchiveNames(job.Manifest.MandatoryStream, job.Manifest.OptionalStream)
                .Where(name => !written.ContainsKey(name) && before.Contains(name, StringComparer.OrdinalIgnoreCase)))
            {
                string path = Path.Combine(directory, stream);
                if (!File.Exists(path) || files.Contains(path, StringComparer.OrdinalIgnoreCase))
                    continue;
                // The new packages, and those in the folder that stay as they are.
                string? user = Directory.EnumerateFiles(directory, "*.rpak")
                    .Where(file => !written.ContainsKey(Path.GetFileName(file)))
                    .Concat(jobs.Select(other => written[Path.GetFileName(other.Manifest.OutputPath)]))
                    .FirstOrDefault(file => Uses(file) is null || Names(file, stream));
                if (user is null)
                {
                    files.Add(path);
                    notes.Add($"Removed the old {stream}. {package} has no data for it any more.");
                }
                else
                    notes.Add(Uses(user) is null
                        ? $"The old {stream} stays. {package} no longer uses it, but {Path.GetFileName(user)} cannot be read and may use it."
                        : $"The old {stream} stays, because {Path.GetFileName(user)} uses it.");
            }
        }
        return (files, notes);
    }

    // The STARPAK files a package streams from, null when it cannot be read.
    private static string[]? StreamNames(string package, string staging)
    {
        string? expanded = null;
        try
        {
            byte[] header = Header(package);
            if ((header[7] & 0x80) != 0)
            {
                expanded = Path.Combine(staging, "read-" + Guid.NewGuid().ToString("N") + ".rpak");
                File.Copy(package, expanded);
                PakCompression.Rewrite(expanded, false);
            }
            else if ((header[7] & 0x03) != 0)
                return null;
            bool legacy = header[4] == 7;
            if (U16(header, legacy ? 62 : 80) != 0)
                return null; // A patch package keeps other tables in front of its names.
            using FileStream stream = File.OpenRead(expanded ?? package);
            stream.Position = header.Length;
            byte[] names = new byte[U16(header, legacy ? 56 : 72) + (legacy ? 0 : U16(header, 74))];
            stream.ReadExactly(names);
            return Encoding.UTF8.GetString(names).Split('\0', StringSplitOptions.RemoveEmptyEntries)
                .Select(name => Path.GetFileName(name.Replace('\\', '/'))).ToArray();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            return null;
        }
        finally
        {
            if (expanded is not null)
                File.Delete(expanded);
        }
    }

    private static byte[] Header(string package)
    {
        using FileStream stream = File.OpenRead(package);
        byte[] header = new byte[88];
        stream.ReadExactly(header);
        if (!header.AsSpan(0, 4).SequenceEqual("RPak"u8) || U16(header, 4) is not (7 or 8))
            throw new InvalidDataException($"{package} is not an RPak v7 or v8.");
        if (header[4] == 8)
        {
            Array.Resize(ref header, 128);
            stream.ReadExactly(header.AsSpan(88));
        }
        return header;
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
        var entries = new List<(int Input, Entry Entry)>();
        var sources = new List<FileStream>();
        try
        {
            byte[] first = new byte[Page];
            for (int input = 0; input < inputs.Count; input++)
            {
                // Windows lets only 1 read at a time use a handle that was not opened for side by side reads.
                var source = new FileStream(inputs[input], FileMode.Open, FileAccess.Read, FileShare.Read, 4096, FileOptions.Asynchronous);
                sources.Add(source);
                using var reader = new BinaryReader(source, Encoding.UTF8, leaveOpen: true);
                byte[] start = reader.ReadBytes(Page);
                if (start.Length != Page || !start.AsSpan(0, 4).SequenceEqual("SRPk"u8))
                    throw new InvalidDataException("Invalid STARPAK created in batch staging.");
                if (input == 0)
                    first = start;
                source.Position = source.Length - 8;
                long count = reader.ReadInt64();
                if (count < 0 || count > (source.Length - Page - 8) / 16)
                    throw new InvalidDataException("Invalid batch STARPAK footer.");
                long dataEnd = source.Length - 8 - count * 16;
                source.Position = dataEnd;
                for (long i = 0; i < count; i++)
                {
                    long offset = reader.ReadInt64();
                    long size = reader.ReadInt64();
                    if (offset < Page || size <= 0 || (offset | size) % Page != 0 || offset > dataEnd || size > dataEnd - offset)
                        throw new InvalidDataException("Invalid STARPAK payload range.");
                    entries.Add((input, new(offset, size)));
                }
            }
            string[] digests = new string[entries.Count];
            SharedCores.For(entries.Count, () => new byte[128 * 1024], (index, buffer) =>
            {
                using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                var (input, entry) = entries[index];
                for (long at = 0; at < entry.Size; at += buffer.Length)
                {
                    var part = buffer.AsSpan(0, (int)Math.Min(buffer.Length, entry.Size - at));
                    ReadAt(sources[input], part, entry.Offset + at);
                    hash.AppendData(part);
                }
                digests[index] = Convert.ToHexString(hash.GetHashAndReset());
            });
            var blocks = new Dictionary<(long Size, string Digest), long>();
            var placed = new List<(long Offset, long Size)>();
            var pieces = new List<PiecedFile.Piece>();
            PiecedFile.Add(pieces, 0, first);
            long end = Page;
            foreach (string input in inputs)
                offsets.Add(input, []);
            for (int index = 0; index < entries.Count; index++)
            {
                var (input, entry) = entries[index];
                if (!blocks.TryGetValue((entry.Size, digests[index]), out long location))
                {
                    location = end;
                    blocks.Add((entry.Size, digests[index]), location);
                    placed.Add((location, entry.Size));
                    FileStream source = sources[input];
                    for (long at = 0; at < entry.Size; at += PieceSize)
                    {
                        long from = entry.Offset + at;
                        pieces.Add(new(location + at, Math.Min(PieceSize, entry.Size - at), target => ReadAt(source, target, from)));
                    }
                    end += entry.Size;
                }
                offsets[inputs[input]].Add(entry.Offset, location);
            }
            byte[] footer = PakBuilder.StreamFooter(placed);
            PiecedFile.Add(pieces, end, footer);
            PiecedFile.Write(output, end + footer.Length, pieces);
            return true;
        }
        finally
        {
            sources.ForEach(source => source.Dispose());
        }
    }

    private static void ReadAt(FileStream source, Span<byte> target, long offset)
    {
        while (!target.IsEmpty)
        {
            int read = RandomAccess.Read(source.SafeFileHandle, target, offset);
            if (read == 0)
                throw new EndOfStreamException($"'{source.Name}' ends inside one of its blocks.");
            target = target[read..];
            offset += read;
        }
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

    private static void Publish(string staging, IReadOnlyList<(string Source, string Destination)> files,
        IReadOnlyList<string> retired)
    {
        var backups = new List<(string Backup, string Destination)>();
        var replaced = new List<string>();
        var locks = new List<FileStream>();
        try
        {
            foreach (string path in files.Select(file => file.Destination).Concat(retired).Order(StringComparer.OrdinalIgnoreCase))
                locks.Add(FileLock.Hold(path));
            var replacing = files.Select(file => file.Destination).Concat(retired).Where(File.Exists)
                .Select((path, index) => (Backup: Path.Combine(staging, $"backup-{index}"), Destination: path)).ToArray();
            // A move does not look at this attribute, so the file would be replaced against the user's wish.
            foreach (var file in replacing)
            {
                if (File.GetAttributes(file.Destination).HasFlag(FileAttributes.ReadOnly))
                    throw new UnauthorizedAccessException($"{file.Destination} is read-only and was not replaced.");
            }
            // Recover reads this when the build is stopped before the last move.
            string journal = Path.Combine(staging, Journal);
            using (var journalWriter = new StreamWriter(new OutputFile(journal + ".new")))
            {
                foreach (var file in files)
                    journalWriter.WriteLine($"new\t{Path.GetRelativePath(staging, file.Source)}\t{Path.GetFileName(file.Destination)}");
                foreach (var file in replacing)
                    journalWriter.WriteLine($"old\t{Path.GetFileName(file.Backup)}\t{Path.GetFileName(file.Destination)}");
            }
            File.Move(journal + ".new", journal);
            foreach (var file in replacing)
            {
                File.Move(file.Destination, file.Backup);
                backups.Add(file);
            }
            foreach (var file in files)
            {
                File.Move(file.Source, file.Destination);
                replaced.Add(file.Destination);
            }
            File.Delete(journal);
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
