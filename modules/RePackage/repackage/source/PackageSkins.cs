using System.Buffers.Binary;

// Gives the models of a finished package the skin names they were packed without. Every other byte of the package stays.
internal static class PackageSkins
{
    private const int NameField = 16;
    private const int StudioLength = 80;

    // Without an output it only checks. False: skins have no names and nothing was written.
    internal static bool Name(string package, string? output, TextWriter log)
    {
        if (output is not null && File.Exists(output))
            throw new InvalidDataException($"{output} exists already.");
        using var source = new FinishedPackage(package);
        var edits = new List<FinishedPackage.Edit>();
        var insertions = new List<FinishedPackage.Insertion>();
        var seen = new HashSet<long>();
        foreach (FinishedPackage.Asset asset in source.Assets)
        {
            if (asset.Type != "mdl_")
                continue;
            byte[] pointer = source.Read(asset.Header, 8);
            long start = source.Target(pointer);
            if (!seen.Add(start))
                continue;
            string label = source.Text(source.Target(source.Read(asset.Header + NameField, 8)));
            byte[] leading = source.Read(start, StudioLength + 4);
            if (!leading.AsSpan(0, 4).SequenceEqual("IDST"u8) || BinaryPrimitives.ReadInt32LittleEndian(leading.AsSpan(4)) != 54)
                throw new InvalidDataException($"{label}: an IDST 54 studio payload is required.");
            byte[] studio = source.Read(start, BinaryPrimitives.ReadInt32LittleEndian(leading.AsSpan(StudioLength)));
            if (StudioSkins.Complete(studio, label) is not byte[] complete)
                continue;
            for (int index = 0; index < studio.Length; ++index)
                if (studio[index] != complete[index])
                    edits.Add(new(start + index, [complete[index]]));
            insertions.Add(new(BinaryPrimitives.ReadInt32LittleEndian(pointer),
                BinaryPrimitives.ReadUInt32LittleEndian(pointer.AsSpan(4)) + (uint)studio.Length, complete[studio.Length..]));
            log.WriteLine($"{(output is null ? "skins without names" : "skins named")}: {label}");
        }
        if (insertions.Count > 0 && output is not null)
            source.Write(output, edits, insertions);
        return insertions.Count == 0 || output is not null;
    }
}
