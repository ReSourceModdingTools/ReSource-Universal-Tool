using System.Buffers.Binary;

// The clip lists of a finished package. Puts them in the engine's order (SequenceOrder) without the sources the
// package was built from: only the lists and the transitions change, so every name, GUID and stream stays.
internal static class PackageClips
{
    private const int StudioLength = 80;

    // Where the header of a type names its studio data, its own name, the clip count and the clip list.
    private readonly record struct Layout(int Version, int Size, int Name, int Count, int List);
    private static readonly Dictionary<string, Layout> Layouts = new()
    {
        ["arig"] = new(4, 40, 8, 20, 24),
        ["mdl_"] = new(10, 120, 16, 100, 104)
    };

    // Returns whether every list was in order. Writes the package with ordered lists to output when one was not.
    internal static bool Sort(string package, string? output, IReadOnlyList<string> namePackages, TextWriter log)
    {
        if (output is not null && File.Exists(output))
            throw new InvalidDataException($"{output} exists already.");
        using var source = new FinishedPackage(package);
        var names = new Dictionary<ulong, string>();
        source.AddClipNames(names);
        foreach (string other in namePackages)
        {
            using var reader = new FinishedPackage(other);
            reader.AddClipNames(names);
        }

        var edits = new List<FinishedPackage.Edit>();
        int lists = 0, wrong = 0;
        foreach (FinishedPackage.Asset asset in source.Assets)
        {
            if (!Layouts.TryGetValue(asset.Type, out Layout layout) || asset.Version != layout.Version || asset.HeaderLength != layout.Size)
                continue;
            byte[] header = source.Read(asset.Header, layout.Size);
            int count = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(layout.Count));
            if (count == 0)
                continue;
            string label = source.Text(source.Target(header.AsSpan(layout.Name)));
            long listAt = source.Target(header.AsSpan(layout.List));
            byte[] list = source.Read(listAt, checked(count * 8));
            var guids = new ulong[count];
            for (int index = 0; index < count; ++index)
                guids[index] = BinaryPrimitives.ReadUInt64LittleEndian(list.AsSpan(index * 8));
            ulong[] unknown = guids.Where(guid => !names.ContainsKey(guid)).ToArray();
            if (unknown.Length > 0)
                throw new InvalidDataException($"{label}: clip 0x{unknown[0]:X16} (1 of {unknown.Length}) is in another " +
                    "package. Name that package with --names.");

            long studioAt = source.Target(header);
            byte[] start = source.Read(studioAt, StudioLength + 4);
            if (!start.AsSpan(0, 4).SequenceEqual("IDST"u8))
                throw new InvalidDataException($"{label}: studio data is not where the package says.");
            byte[] studio = source.Read(studioAt, BinaryPrimitives.ReadInt32LittleEndian(start.AsSpan(StudioLength)));
            byte[] before = (byte[])studio.Clone();
            ulong[] sorted = SequenceOrder.Sort(label, guids.Select(guid => (string?)names[guid]).ToArray(), guids, studio);
            ++lists;
            if (sorted.AsSpan().SequenceEqual(guids))
                continue;
            ++wrong;
            log.WriteLine($"out of order: {label} ({count} clips)");
            for (int index = 0; index < count; ++index)
                BinaryPrimitives.WriteUInt64LittleEndian(list.AsSpan(index * 8), sorted[index]);
            edits.Add(new(listAt, list));
            if (!studio.AsSpan().SequenceEqual(before))
                edits.Add(new(studioAt, studio));
        }
        log.WriteLine($"{lists} clip lists, {wrong} out of order.");
        if (wrong > 0 && output is not null)
            source.Write(output, edits);
        return wrong == 0;
    }
}
