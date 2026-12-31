using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

public readonly record struct PakPtr(ushort Page, uint Offset);

public sealed class PakBuilder
{
    private const int Version7HeaderSize = 88;
    private const int Version8HeaderSize = 128;
    private const int Version7AssetSize = 72;
    private const int Version8AssetSize = 80;
    private const int StreamAlignment = 4096;
    private const uint SupportedPageFlags = 0xE3;
    private static readonly UTF8Encoding PathEncoding = new(false, true);

    // Data that already lies in a starpak: the path as packages write it, and the offset in it.
    internal readonly record struct StreamPlace(string Reference, long Offset);
    private sealed record Page(byte[] Data, uint Flags, uint Alignment);
    private sealed record Asset(ulong Guid, string Type, uint Version, PakPtr Header,
        uint HeaderSize, PakPtr? Cpu, byte[]? Stream, byte[]? OptionalStream, int FirstPage, int PageEnd,
        StreamPlace? StreamAt = null, StreamPlace? OptionalStreamAt = null);
    private sealed record Segment(uint Flags, uint Alignment, long Size);
    private sealed class DiskPage(int segment)
    {
        internal int Segment { get; } = segment;
        internal uint Alignment { get; set; } = 1;
        internal int Size { get; set; }
        internal List<int> Blocks { get; } = [];
    }
    private sealed record AssetLinks(uint FirstUse, uint UseCount, uint FirstDependent, int DependentCount,
        ushort PendingCount, ushort PageEnd);
    private sealed record PackageLayout(Segment[] Segments, List<DiskPage> Pages, PakPtr[] Placement,
        PakPtr[] Relocations, List<PakPtr> Uses, List<int> Dependents, AssetLinks[] Links);
    private sealed record StreamTarget(string Reference, string Destination, bool Optional, int Slot = 0);
    private sealed record StreamPlan(StreamTarget? NewArchive, IReadOnlyList<string> References, long[] Offsets);
    private sealed record OutputPlan(string Destination, string Directory, StreamTarget[] Streams,
        string? StarMapPath, byte[] MandatoryPaths, byte[] OptionalPaths, long[] MandatoryOffsets, long[] OptionalOffsets,
        PackageLayout Layout);
    private sealed record StagedFile(string Destination, string Temporary, string Backup);
    internal sealed record StagedPackage(IReadOnlyList<string> Files, StarMap.WrittenArchive[] Archives, string? StarMapPath);

    private readonly List<Page> pages = [];
    private readonly List<Asset> assets = [];
    private readonly Dictionary<ulong, int> assetIndices = [];
    internal bool ContainsAsset(ulong guid) => assetIndices.ContainsKey(guid);
    private readonly Dictionary<PakPtr, PakPtr> relocations = [];
    private readonly Dictionary<(ulong Base, ushort Mod), ulong> skinMods = [];
    private readonly Dictionary<PakPtr, ulong> references = [];

    public PakBuilder(int version = 8)
    {
        if (version is not (7 or 8))
            throw new ArgumentOutOfRangeException(nameof(version), "RPak package version must be 7 or 8.");
        Version = version;
    }

    public int Version { get; }
    public bool HasDynamicLibrary { get; init; }
    public StarMap? StreamCache { get; init; }
    internal IReadOnlyCollection<string>? ExcludedCacheArchiveNames { get; set; }

    /// <summary>Creation time in the package header. The engine prefers the newer package when 2 hold the same asset.
    /// Set a time of your own to get equal files from equal inputs.</summary>
    public DateTime TimestampUtc { get; set; } = PackageTime.Now;

    public bool HasAsset(ulong guid) => assetIndices.ContainsKey(guid);

    // The engine hangs while it loads a second material for the same base material and skin mod.
    internal void AddSkinMod(ulong material, ulong baseMaterial, ushort mod)
    {
        if (!skinMods.TryAdd((baseMaterial, mod), material))
            throw new InvalidDataException($"Materials 0x{skinMods[(baseMaterial, mod)]:X16} and 0x{material:X16} both replace 0x{baseMaterial:X16} for skin mod 0x{mod:X4}. The game hangs on that; give one of them another skin mod.");
    }

    // Pages added between two AddAsset calls belong to the latter asset.
    public ushort AddPage(byte[] data, uint flags = 0, uint alignment = 8)
    {
        ArgumentNullException.ThrowIfNull(data);
        if (data.Length == 0)
            throw new InvalidDataException("A package page cannot be empty.");
        if ((flags & ~SupportedPageFlags) != 0 || (flags & 3) == 2)
            throw new InvalidDataException($"Unsupported package page flags 0x{flags:X}.");
        if (alignment == 0 || alignment > StreamAlignment || (alignment & (alignment - 1)) != 0)
            throw new InvalidDataException("Page alignment must be a power of two between 1 and 4096.");
        if (pages.Count == ushort.MaxValue)
            throw new InvalidDataException("A package can contain at most 65,535 pages.");
        ushort index = (ushort)pages.Count;
        pages.Add(new Page(data, flags, alignment));
        return index;
    }

    public void AddAsset(ulong guid, string type, uint version, PakPtr header, uint headerSize,
        PakPtr? cpu = null, byte[]? stream = null, byte[]? optionalStream = null)
    {
        if (guid == 0 || HasAsset(guid))
            throw new InvalidDataException($"Invalid or duplicate asset GUID 0x{guid:X16}.");
        if (type.Length is < 1 or > 4 || type.Any(c => c < 0x21 || c > 0x7E) ||
            version > (Version == 7 ? int.MaxValue : byte.MaxValue))
            throw new InvalidDataException($"Invalid asset type or version '{type}' v{version}.");
        int firstPage = assets.Count == 0 ? 0 : assets[^1].PageEnd;
        if (header.Page < firstPage || headerSize == 0 || (GetPage(header, headerSize).Flags & 3) != 0)
            throw new InvalidDataException($"Asset 0x{guid:X16} must have a nonempty header in one of its header pages.");
        if (cpu is PakPtr cpuPtr)
            GetPage(cpuPtr, 1);
        if (stream is { Length: 0 } || optionalStream is { Length: 0 })
            throw new InvalidDataException($"Asset 0x{guid:X16} has an empty streaming payload.");
        if (Version == 7 && optionalStream is not null)
            throw new InvalidDataException("RPak version 7 does not support optional streaming payloads.");

        assetIndices.Add(guid, assets.Count);
        assets.Add(new Asset(guid, type, version, header, headerSize, cpu, stream, optionalStream,
            firstPage, pages.Count));
    }

    // The latest asset streams data that is in a starpak already. Nothing is copied.
    internal void StreamFrom(StreamPlace? stream, StreamPlace? optionalStream)
    {
        if (Version == 7 && optionalStream is not null)
            throw new InvalidDataException("RPak version 7 does not support optional streaming payloads.");
        assets[^1] = assets[^1] with { StreamAt = stream, OptionalStreamAt = optionalStream };
    }

    public void Relocate(PakPtr location, PakPtr target)
    {
        Page page = GetPage(location, 8);
        GetPage(target, 1);
        if (references.ContainsKey(location) || !relocations.TryAdd(location, target))
            throw new InvalidDataException($"Duplicate relocation at page {location.Page} offset {location.Offset}.");
        Span<byte> value = page.Data.AsSpan((int)location.Offset, 8);
        BinaryPrimitives.WriteUInt32LittleEndian(value, target.Page);
        BinaryPrimitives.WriteUInt32LittleEndian(value[4..], target.Offset);
    }

    public void Reference(PakPtr location, ulong referencedGuid)
    {
        Page page = GetPage(location, 8);
        if (referencedGuid == 0)
            throw new InvalidDataException("A registered GUID reference cannot be null.");
        if (relocations.ContainsKey(location) || !references.TryAdd(location, referencedGuid))
            throw new InvalidDataException($"Duplicate GUID reference at page {location.Page} offset {location.Offset}.");
        BinaryPrimitives.WriteUInt64LittleEndian(page.Data.AsSpan((int)location.Offset, 8), referencedGuid);
    }

    // Adds everything another builder holds, as if its pages and assets had been added here one by one.
    internal void Append(PakBuilder part)
    {
        if (part.Version != Version)
            throw new InvalidDataException("Package parts need the same RPak version.");
        if (pages.Count + part.pages.Count > ushort.MaxValue)
            throw new InvalidDataException("A package can contain at most 65,535 pages.");
        foreach (Asset asset in part.assets)
            if (HasAsset(asset.Guid))
                throw new InvalidDataException($"Invalid or duplicate asset GUID 0x{asset.Guid:X16}.");
        int firstPage = pages.Count;
        PakPtr Move(PakPtr pointer) => pointer with { Page = (ushort)(pointer.Page + firstPage) };
        pages.AddRange(part.pages);
        foreach (var ((baseMaterial, mod), material) in part.skinMods)
            AddSkinMod(material, baseMaterial, mod);
        foreach (var (location, target) in part.relocations)
            Relocate(Move(location), Move(target));
        foreach (var (location, guid) in part.references)
            references.Add(Move(location), guid);
        foreach (Asset asset in part.assets)
        {
            assetIndices.Add(asset.Guid, assets.Count);
            assets.Add(asset with
            {
                Header = Move(asset.Header),
                Cpu = asset.Cpu is PakPtr cpu ? Move(cpu) : null,
                FirstPage = assets.Count == 0 ? 0 : assets[^1].PageEnd,
                PageEnd = asset.PageEnd + firstPage
            });
        }
    }

    public void Validate(string rpakPath, string? streamName = null, string? optionalStreamName = null) =>
        _ = PlanOutput(rpakPath, streamName, optionalStreamName);

    private OutputPlan PlanOutput(string rpakPath, string? streamName, string? optionalStreamName)
    {
        int consumedPages = assets.Count == 0 ? 0 : assets[^1].PageEnd;
        if (consumedPages != pages.Count)
            throw new InvalidDataException("Each package page must belong to an asset.");
        string destination = Path.GetFullPath(rpakPath);
        if (!string.Equals(Path.GetExtension(destination), ".rpak", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("The package output must have an .rpak extension.");
        string directory = Path.GetDirectoryName(destination)!;
        PackageLayout layout = PlanLayout();
        StreamTarget? mandatoryTarget = streamName is null ? null : GetStreamTarget(directory, streamName, false);
        StreamTarget? optionalTarget = optionalStreamName is null || Version == 7 ? null :
            GetStreamTarget(directory, optionalStreamName, true);
        if (mandatoryTarget is not null && optionalTarget is not null &&
            StringComparer.OrdinalIgnoreCase.Equals(mandatoryTarget.Destination, optionalTarget.Destination))
            throw new InvalidDataException("Mandatory and optional streaming archives need distinct filenames.");

        StreamPlan mandatory = PlanStreams(false, mandatoryTarget, optionalTarget);
        StreamPlan optional = PlanStreams(true, optionalTarget, mandatoryTarget);
        StreamTarget[] newArchives = new[] { mandatory.NewArchive, optional.NewArchive }.OfType<StreamTarget>().ToArray();
        string? primaryArchive = (mandatoryTarget ?? optionalTarget)?.Destination;
        string? mapPath = primaryArchive is null ? null : Path.ChangeExtension(primaryArchive, ".starmap");
        var (mandatoryPaths, optionalPaths) = BuildStreamPaths(mandatory.References, optional.References);
        return new OutputPlan(destination, directory, newArchives, mapPath, mandatoryPaths, optionalPaths,
            mandatory.Offsets, optional.Offsets, layout);
    }

    internal IReadOnlyList<string> PotentialArchiveNames(string? streamName, string? optionalStreamName)
    {
        var names = new List<string>(2);
        if (streamName is not null)
            names.Add(ArchiveName(StarMap.NormalizeReference(streamName)));
        if (optionalStreamName is not null && Version == 8)
            names.Add(ArchiveName(StarMap.NormalizeReference(optionalStreamName)));
        return names;
    }

    public IReadOnlyList<string> Write(string rpakPath, string? streamName = null, string? optionalStreamName = null) =>
        WriteCore(rpakPath, streamName, optionalStreamName, includeStarMap: true).Files;

    internal StagedPackage WriteStaged(string rpakPath, string? streamName, string? optionalStreamName) =>
        WriteCore(rpakPath, streamName, optionalStreamName, includeStarMap: false);

    private StagedPackage WriteCore(string rpakPath, string? streamName, string? optionalStreamName, bool includeStarMap)
    {
        OutputPlan plan = PlanOutput(rpakPath, streamName, optionalStreamName);
        Directory.CreateDirectory(plan.Directory);
        string? map = includeStarMap ? plan.StarMapPath : null;
        var outputs = plan.Streams.Select(s => s.Destination)
            .Concat(map is null ? [] : new[] { map }).Append(plan.Destination).ToArray();
        StarMap.WrittenArchive[] archives = plan.Streams.Select(stream =>
            new StarMap.WrittenArchive(stream.Reference, stream.Destination, stream.Optional)).ToArray();
        string operation = Guid.NewGuid().ToString("N");
        var staged = outputs.Select((output, index) => new StagedFile(output,
            Path.Combine(plan.Directory, $".repackage-{operation}-{index}.new"),
            Path.Combine(plan.Directory, $".repackage-{operation}-{index}.backup"))).ToArray();
        var locks = new List<FileStream>(outputs.Length);
        try
        {
            foreach (string output in outputs.OrderBy(path => path, StringComparer.OrdinalIgnoreCase))
            {
                locks.Add(FileLock.Hold(output));
            }

            Parallel.For(0, plan.Streams.Length, i =>
            {
                StreamTarget target = plan.Streams[i];
                long[] offsets = target.Optional ? plan.OptionalOffsets : plan.MandatoryOffsets;
                WriteStream(staged[i].Temporary, target, offsets);
            });
            WritePackage(staged[^1].Temporary, plan.Layout, plan.MandatoryPaths, plan.OptionalPaths,
                plan.MandatoryOffsets, plan.OptionalOffsets);
            if (map is not null)
            {
                StarMap.WrittenArchive[] bankInputs = archives.Select((archive, index) => archive with
                {
                    Path = staged[index].Temporary
                }).ToArray();
                StarMap.WriteCache(staged[^2].Temporary, StreamCache is null ? [] : [StreamCache], bankInputs,
                    uses: StarMap.ReadPackageUses(staged[^1].Temporary));
            }
            Publish(staged);
            return new StagedPackage(outputs, archives, plan.StarMapPath);
        }
        finally
        {
            foreach (StagedFile file in staged)
                TryDelete(file.Temporary);
            foreach (FileStream held in locks)
                held.Dispose();
        }
    }

    private Page GetPage(PakPtr ptr, uint bytes)
    {
        if (ptr.Page >= pages.Count || (ulong)ptr.Offset + bytes > (ulong)pages[ptr.Page].Data.Length)
            throw new InvalidDataException($"Package range is out of bounds at page {ptr.Page} offset {ptr.Offset}.");
        return pages[ptr.Page];
    }

    private static long Align(long offset, uint alignment) => checked((offset + alignment - 1) & -(long)alignment);

    private PackageLayout PlanLayout()
    {
        var segments = new List<Segment>();
        var segmentIndices = new Dictionary<uint, int>();
        var physical = new List<DiskPage>();
        var segmentPages = new List<List<int>>();
        var placement = new PakPtr[pages.Count];
        var frontiers = new int[pages.Count + 1];
        for (int i = 0; i < pages.Count; i++)
        {
            Page page = pages[i];
            if (!segmentIndices.TryGetValue(page.Flags, out int index))
            {
                index = segments.Count;
                if (index == 20)
                    throw new InvalidDataException("A package can contain at most 20 segments.");
                segmentIndices.Add(page.Flags, index);
                segments.Add(new Segment(page.Flags, 1, 0));
                segmentPages.Add([]);
            }
            int physicalIndex = -1;
            uint alignmentDistance = uint.MaxValue;
            int allocated = checked((int)Align(page.Data.Length, page.Alignment));
            foreach (int candidate in segmentPages[index])
            {
                DiskPage stored = physical[candidate];
                uint upperAlignment = Math.Max(stored.Alignment, page.Alignment);
                if (Align(stored.Size, upperAlignment) + allocated > ushort.MaxValue)
                    continue;
                uint distance = upperAlignment - Math.Min(stored.Alignment, page.Alignment);
                if (distance >= alignmentDistance)
                    continue;
                alignmentDistance = distance;
                physicalIndex = candidate;
                if (distance == 0)
                    break;
            }
            if (physicalIndex < 0)
            {
                physicalIndex = physical.Count;
                physical.Add(new DiskPage(index));
                segmentPages[index].Add(physicalIndex);
            }
            DiskPage current = physical[physicalIndex];
            int offset = (int)Align(current.Size, page.Alignment);
            current.Alignment = Math.Max(current.Alignment, page.Alignment);
            current.Size = checked(offset + allocated);
            current.Blocks.Add(i);
            placement[i] = new PakPtr((ushort)physicalIndex, (uint)offset);
            frontiers[i + 1] = physical.Count;
        }
        foreach (DiskPage page in physical)
        {
            Segment prior = segments[page.Segment];
            segments[page.Segment] = new Segment(prior.Flags, Math.Max(prior.Alignment, page.Alignment),
                checked(Align(prior.Size, page.Alignment) + page.Size));
        }

        var locations = relocations.Keys.Concat(references.Keys).OrderBy(p => p.Page).ThenBy(p => p.Offset).ToArray();
        for (int i = 1; i < locations.Length; i++)
        {
            PakPtr a = locations[i - 1];
            PakPtr b = locations[i];
            if (a.Page == b.Page && (ulong)a.Offset + 8 > b.Offset)
                throw new InvalidDataException($"Overlapping pointer fields at page {b.Page} offset {b.Offset}.");
        }

        var fixups = new List<PakPtr>(relocations.Count);
        var uses = new List<PakPtr>(references.Count);
        var reverse = new List<int>[assets.Count];
        var internalTargets = new HashSet<int>();
        var links = new AssetLinks[assets.Count];
        int locationIndex = 0;
        int requiredPageEnd = 0;
        for (int assetIndex = 0; assetIndex < assets.Count; assetIndex++)
        {
            Asset asset = assets[assetIndex];
            int useStart = uses.Count;
            internalTargets.Clear();
            requiredPageEnd = Math.Max(requiredPageEnd, frontiers[asset.PageEnd]);
            while (locationIndex < locations.Length && locations[locationIndex].Page < asset.PageEnd)
            {
                PakPtr location = locations[locationIndex++];
                if (relocations.TryGetValue(location, out PakPtr target))
                {
                    requiredPageEnd = Math.Max(requiredPageEnd, placement[target.Page].Page + 1);
                    fixups.Add(Place(location, placement));
                    continue;
                }
                uses.Add(Place(location, placement));
                if (assetIndices.TryGetValue(references[location], out int provider) && provider != assetIndex &&
                    internalTargets.Add(provider))
                {
                    (reverse[provider] ??= []).Add(assetIndex);
                }
            }
            if ((Version == 8 && uses.Count - useStart > ushort.MaxValue) || internalTargets.Count >= ushort.MaxValue)
                throw new InvalidDataException($"Asset 0x{asset.Guid:X16} exceeds the version {Version} GUID dependency limits.");
            uses.Sort(useStart, uses.Count - useStart, Comparer<PakPtr>.Create(ComparePointers));
            uint useCount = (uint)(uses.Count - useStart);
            links[assetIndex] = new AssetLinks(useCount == 0 ? 0 : (uint)useStart, useCount, 0, 0,
                (ushort)(internalTargets.Count + 1), (ushort)requiredPageEnd);
        }

        var dependents = new List<int>();
        for (int assetIndex = 0; assetIndex < assets.Count; assetIndex++)
        {
            List<int>? list = reverse[assetIndex];
            links[assetIndex] = links[assetIndex] with
            {
                FirstDependent = list is null ? 0 : (uint)dependents.Count,
                DependentCount = list?.Count ?? 0,
            };
            if (list is not null)
                dependents.AddRange(list);
        }
        fixups.Sort(ComparePointers);
        return new PackageLayout(segments.ToArray(), physical, placement, fixups.ToArray(), uses, dependents, links);
    }

    private static PakPtr Place(PakPtr pointer, PakPtr[] locations)
    {
        PakPtr block = locations[pointer.Page];
        return new PakPtr(block.Page, checked(block.Offset + pointer.Offset));
    }

    private static int ComparePointers(PakPtr left, PakPtr right)
    {
        int page = left.Page.CompareTo(right.Page);
        return page != 0 ? page : left.Offset.CompareTo(right.Offset);
    }

    private static StreamTarget GetStreamTarget(string directory, string value, bool optional)
    {
        string normalized = StarMap.NormalizeReference(value);
        return new StreamTarget(normalized, Path.Combine(directory, ArchiveName(normalized)), optional);
    }

    private static string ArchiveName(string path) => path[(path.LastIndexOf('\\') + 1)..];

    private StreamPlan PlanStreams(bool optional, StreamTarget? target, StreamTarget? otherTarget)
    {
        var offsets = new long[assets.Count];
        Array.Fill(offsets, -1L);
        int maximumPaths = Version == 7 ? 13 : 4;
        StringComparer nameComparer = StringComparer.OrdinalIgnoreCase;
        var archiveSlots = new Dictionary<string, int>(nameComparer);
        var archivePaths = new List<string>(maximumPaths);
        var outputNames = new HashSet<string>(nameComparer);
        if (target is not null)
            outputNames.Add(ArchiveName(target.Reference));
        if (ExcludedCacheArchiveNames is not null)
            outputNames.UnionWith(ExcludedCacheArchiveNames);
        if (otherTarget is not null)
            outputNames.Add(ArchiveName(otherTarget.Reference));

        for (int i = 0; i < assets.Count; i++)
        {
            if ((optional ? assets[i].OptionalStreamAt : assets[i].StreamAt) is not StreamPlace place)
                continue;
            if (!archiveSlots.TryGetValue(place.Reference, out int slot))
            {
                if ((slot = archivePaths.Count) == maximumPaths)
                    throw new InvalidDataException($"A version {Version} package can name at most {maximumPaths} starpaks of a kind.");
                archiveSlots.Add(place.Reference, slot);
                archivePaths.Add(place.Reference);
            }
            offsets[i] = place.Offset | (uint)slot;
        }

        int localSlot = -1;
        for (int i = 0; i < assets.Count; i++)
        {
            byte[]? payload = optional ? assets[i].OptionalStream : assets[i].Stream;
            if (payload is null)
                continue;
            StarMap.Hit? hit = StreamCache?.Find(payload, optional, reference =>
                !outputNames.Contains(ArchiveName(reference)) &&
                (archiveSlots.ContainsKey(reference) || archivePaths.Count < maximumPaths));
            if (hit is StarMap.Hit match)
            {
                if (!archiveSlots.TryGetValue(match.Reference, out int slot))
                {
                    slot = archivePaths.Count;
                    archiveSlots.Add(match.Reference, slot);
                    archivePaths.Add(match.Reference);
                }
                offsets[i] = match.Offset | (uint)slot;
                continue;
            }
            if (target is null)
                throw new InvalidDataException($"Asset 0x{assets[i].Guid:X16} requires a configured " +
                    (optional ? "streamFileOptional." : "streamFileMandatory."));
            if (localSlot >= 0)
                continue;
            localSlot = archivePaths.Count;
            if (localSlot == maximumPaths)
            {
                localSlot--;
                archiveSlots.Remove(archivePaths[localSlot]);
                archivePaths.RemoveAt(localSlot);
                for (int prior = 0; prior < i; prior++)
                    if ((offsets[prior] & (StreamAlignment - 1)) == localSlot)
                        offsets[prior] = -1;
            }
            archivePaths.Add(target.Reference);
        }
        // A configured archive that receives no payload is not written: no RPak would reference it.
        return new StreamPlan(target is null || localSlot < 0 ? null : target with { Slot = localSlot }, archivePaths, offsets);
    }

    internal static (byte[] Mandatory, byte[] Optional) BuildStreamPaths(IReadOnlyList<string> mandatoryPaths,
        IReadOnlyList<string> optionalPaths)
    {
        byte[] mandatory = mandatoryPaths.Count == 0 ? [] : PathEncoding.GetBytes(string.Join('\0', mandatoryPaths) + '\0');
        byte[] optional = optionalPaths.Count == 0 ? [] : PathEncoding.GetBytes(string.Join('\0', optionalPaths) + '\0');
        int padding = (int)Align(mandatory.Length + optional.Length, 8) - mandatory.Length - optional.Length;
        if (optional.Length != 0)
            Array.Resize(ref optional, checked(optional.Length + padding));
        else if (mandatory.Length != 0)
            Array.Resize(ref mandatory, checked(mandatory.Length + padding));
        if (mandatory.Length > short.MaxValue || optional.Length > short.MaxValue)
            throw new InvalidDataException("Streaming archive paths exceed the signed 16-bit path-table limits.");
        return (mandatory, optional);
    }

    private void WriteStream(string path, StreamTarget target, long[] offsets)
    {
        using var output = new OutputFile(path, FileAccess.Write);
        using var writer = new BinaryWriter(output, Encoding.UTF8, leaveOpen: true);
        writer.Write("SRPk"u8);
        writer.Write(1);
        byte[] headerPadding = new byte[StreamAlignment - 8];
        Array.Fill(headerPadding, (byte)0xCB);
        writer.Write(headerPadding);

        var footer = new List<(long Offset, long Size)>();
        var priorBlocks = new Dictionary<string, List<(long Offset, byte[] Bytes)>>();
        byte[] padding = new byte[StreamAlignment];
        var keys = new string?[assets.Count];
        Parallel.For(0, assets.Count, index =>
        {
            byte[]? payload = target.Optional ? assets[index].OptionalStream : assets[index].Stream;
            if (payload is not null && offsets[index] < 0)
                keys[index] = Convert.ToHexString(SHA256.HashData(payload));
        });
        for (int index = 0; index < assets.Count; index++)
        {
            byte[]? payload = target.Optional ? assets[index].OptionalStream : assets[index].Stream;
            if (payload is null || offsets[index] >= 0)
                continue;
            string key = keys[index]!;
            if (!priorBlocks.TryGetValue(key, out var matches))
            {
                matches = [];
                priorBlocks.Add(key, matches);
            }
            long reusedOffset = -1;
            foreach (var match in matches)
            {
                if (payload.AsSpan().SequenceEqual(match.Bytes))
                {
                    reusedOffset = match.Offset;
                    break;
                }
            }
            if (reusedOffset >= 0)
            {
                offsets[index] = reusedOffset | (uint)target.Slot;
                continue;
            }
            long offset = output.Position;
            long paddedLength = Align(payload.Length, StreamAlignment);
            writer.Write(payload);
            writer.Write(padding.AsSpan(0, (int)(paddedLength - payload.Length)));
            footer.Add((offset, paddedLength));
            matches.Add((offset, payload));
            offsets[index] = offset | (uint)target.Slot;
        }
        foreach (var entry in footer)
        {
            writer.Write(entry.Offset);
            writer.Write(entry.Size);
        }
        writer.Write((long)footer.Count);
        writer.Flush();
        output.Flush(flushToDisk: true);
    }

    private void WritePackage(string path, PackageLayout layout, byte[] mandatoryPaths, byte[] optionalPaths,
        long[] mandatoryOffsets, long[] optionalOffsets)
    {
        bool singleStream = Version == 7;
        int headerSize = singleStream ? Version7HeaderSize : Version8HeaderSize;
        int assetSize = singleStream ? Version7AssetSize : Version8AssetSize;
        long size = headerSize + (long)mandatoryPaths.Length + optionalPaths.Length + 16L * layout.Segments.Length +
            12L * layout.Pages.Count + 8L * layout.Relocations.Length + (long)assetSize * assets.Count + 8L * layout.Uses.Count +
            4L * layout.Dependents.Count + layout.Pages.Sum(page => (long)page.Size);
        using var output = new OutputFile(path, FileAccess.Write);
        using var writer = new BinaryWriter(output, Encoding.UTF8, leaveOpen: true);
        var header = new byte[headerSize];
        "RPak"u8.CopyTo(header);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(4), (ushort)Version);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(6), HasDynamicLibrary ? (ushort)1 : (ushort)0);
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(8), TimestampUtc.ToFileTimeUtc());
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(24), size);
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(singleStream ? 40 : 48), size);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(singleStream ? 56 : 72), (ushort)mandatoryPaths.Length);
        if (!singleStream)
            BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(74), (ushort)optionalPaths.Length);
        int countsOffset = singleStream ? 58 : 76;
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(countsOffset), (ushort)layout.Segments.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(countsOffset + 2), (ushort)layout.Pages.Count);
        int tableOffset = singleStream ? 64 : 84;
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(tableOffset), layout.Relocations.Length);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(tableOffset + 4), assets.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(tableOffset + 8), layout.Uses.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(tableOffset + 12), layout.Dependents.Count);
        writer.Write(header);
        writer.Write(mandatoryPaths);
        writer.Write(optionalPaths);
        foreach (Segment segment in layout.Segments)
        {
            writer.Write(segment.Flags);
            writer.Write(segment.Alignment);
            writer.Write(segment.Size);
        }
        foreach (DiskPage page in layout.Pages)
        {
            writer.Write(page.Segment);
            writer.Write(page.Alignment);
            writer.Write(page.Size);
        }
        foreach (PakPtr ptr in layout.Relocations)
            WritePointer(writer, ptr);
        for (int i = 0; i < assets.Count; i++)
        {
            Asset asset = assets[i];
            AssetLinks links = layout.Links[i];
            writer.Write(asset.Guid);
            writer.Write(0L);
            WritePointer(writer, Place(asset.Header, layout.Placement));
            WritePointer(writer, asset.Cpu is PakPtr cpu ? Place(cpu, layout.Placement) : null);
            writer.Write(mandatoryOffsets[i]);
            if (!singleStream)
                writer.Write(optionalOffsets[i]);
            writer.Write(links.PageEnd);
            writer.Write(links.PendingCount);
            writer.Write(links.FirstDependent);
            writer.Write(links.FirstUse);
            writer.Write(links.DependentCount);
            if (singleStream)
                writer.Write(links.UseCount);
            else
            {
                writer.Write((ushort)links.UseCount);
                writer.Write((ushort)0);
            }
            writer.Write(asset.HeaderSize);
            writer.Write(asset.Version);
            writer.Write(Encoding.ASCII.GetBytes(asset.Type.PadRight(4, '\0')));
        }
        foreach (PakPtr ptr in layout.Uses)
            WritePointer(writer, ptr);
        foreach (int dependent in layout.Dependents)
            writer.Write(dependent);
        WritePayload(writer, layout);
        if (output.Position != size)
            throw new IOException("Package length differs from its serialized size.");
        writer.Flush();
        output.Flush(flushToDisk: true);
    }

    private void WritePayload(BinaryWriter writer, PackageLayout layout)
    {
        var pageFixups = relocations.OrderBy(entry => entry.Key.Offset).ToLookup(entry => (int)entry.Key.Page);
        byte[] zeros = new byte[StreamAlignment];
        foreach (DiskPage page in layout.Pages)
        {
            uint end = 0;
            foreach (int block in page.Blocks)
            {
                uint start = layout.Placement[block].Offset;
                writer.Write(zeros.AsSpan(0, (int)(start - end)));
                byte[] data = pages[block].Data;
                int cursor = 0;
                foreach (var item in pageFixups[block])
                {
                    int offset = (int)item.Key.Offset;
                    writer.Write(data.AsSpan(cursor, offset - cursor));
                    WritePointer(writer, Place(item.Value, layout.Placement));
                    cursor = offset + 8;
                }
                writer.Write(data.AsSpan(cursor));
                end = start + (uint)data.Length;
            }
            writer.Write(zeros.AsSpan(0, page.Size - (int)end));
        }
    }

    private static void WritePointer(BinaryWriter writer, PakPtr? ptr)
    {
        writer.Write(ptr is PakPtr value ? (int)value.Page : -1);
        writer.Write(ptr?.Offset ?? 0);
    }

    private static void Publish(StagedFile[] staged)
    {
        var committed = new List<(StagedFile File, bool Existed)>();
        try
        {
            foreach (StagedFile file in staged)
            {
                bool existed = File.Exists(file.Destination);
                if (existed)
                    File.Replace(file.Temporary, file.Destination, file.Backup, ignoreMetadataErrors: true);
                else
                    File.Move(file.Temporary, file.Destination);
                committed.Add((file, existed));
            }
        }
        catch (Exception failure)
        {
            var recoveryFailures = new List<Exception>();
            for (int i = committed.Count - 1; i >= 0; i--)
            {
                var (file, existed) = committed[i];
                try
                {
                    if (existed)
                        File.Move(file.Backup, file.Destination, overwrite: true);
                    else
                        File.Delete(file.Destination);
                }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException)
                {
                    recoveryFailures.Add(new IOException($"Could not restore '{file.Destination}'. Backup path: '{file.Backup}'.", error));
                }
            }
            if (recoveryFailures.Count > 0)
                throw new AggregateException("The package write failed and output recovery was incomplete.", recoveryFailures.Prepend(failure));
            throw;
        }
        foreach (StagedFile file in staged)
            TryDelete(file.Backup);
    }

    private static void TryDelete(string path)
    {
        try
        {
            File.Delete(path);
        }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException)
        {
            // Staging cleanup must not prevent release of output locks or hide the original write failure.
        }
    }
}
