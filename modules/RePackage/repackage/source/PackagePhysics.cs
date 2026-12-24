using System.Buffers.Binary;

// Gives the models of a finished package the physics they were packed without, such as ragdolls. A PHY names its
// model by checksum. Every name, GUID, stream and other asset stays.
internal static class PackagePhysics
{
    private const int ModelVersion = 10;
    private const int ModelHeaderSize = 120;
    private const int NameField = 16;
    private const int PhysicsField = 32;
    private const uint TemporaryCpu = 3;

    private const int StudioChecksum = 8;
    private const int StudioLength = 80;
    private const int StudioPhysics = 460;
    private const int StudioPhysicsSize = 476;
    // The engine reads the PHY of a model only when this field is not 0. Its own models hold this value.
    private const int PhysicsIsExternal = -123456;

    internal static void Bind(string package, IReadOnlyList<string> physicsFiles, string output, TextWriter log)
    {
        if (File.Exists(output))
            throw new InvalidDataException($"{output} exists already.");
        var physics = new Dictionary<uint, (string Path, byte[] Bytes)>();
        foreach (string path in physicsFiles)
        {
            byte[] bytes = File.ReadAllBytes(path);
            uint checksum = Checksum(path, bytes);
            if (physics.TryGetValue(checksum, out var other) && !other.Bytes.AsSpan().SequenceEqual(bytes))
                throw new InvalidDataException($"{path} and {other.Path} are for the same model but differ.");
            physics[checksum] = (path, bytes);
        }

        using var source = new FinishedPackage(package);
        var edits = new List<FinishedPackage.Edit>();
        var additions = new List<FinishedPackage.Addition>();
        var used = new HashSet<uint>();
        foreach (FinishedPackage.Asset asset in source.Assets)
        {
            if (asset.Type != "mdl_" || asset.Version != ModelVersion || asset.HeaderLength != ModelHeaderSize)
                continue;
            byte[] header = source.Read(asset.Header, ModelHeaderSize);
            string label = source.Text(source.Target(header.AsSpan(NameField)));
            long studioAt = source.Target(header);
            byte[] studio = source.Read(studioAt, StudioPhysicsSize + 4);
            if (!studio.AsSpan(0, 4).SequenceEqual("IDST"u8) || ReadI32(studio, StudioLength) < studio.Length)
                throw new InvalidDataException($"{label}: studio data is not where the package says.");
            uint checksum = BinaryPrimitives.ReadUInt32LittleEndian(studio.AsSpan(StudioChecksum));
            if (!physics.TryGetValue(checksum, out var found))
                continue;
            used.Add(checksum);
            int size = ReadI32(studio, StudioPhysicsSize);
            if (size != 0)
            {
                if (size != found.Bytes.Length ||
                    !source.Read(source.Target(header.AsSpan(PhysicsField)), size).AsSpan().SequenceEqual(found.Bytes))
                    throw new InvalidDataException($"{label} has other physics already.");
                log.WriteLine($"has it already: {label}");
                continue;
            }
            if (ReadI32(studio, StudioPhysics) is not (0 or PhysicsIsExternal) || header.AsSpan(PhysicsField, 8).ContainsAnyExcept((byte)0))
                throw new InvalidDataException($"{label}: its physics fields disagree.");
            BinaryPrimitives.WriteInt32LittleEndian(studio.AsSpan(StudioPhysics), PhysicsIsExternal);
            BinaryPrimitives.WriteInt32LittleEndian(studio.AsSpan(StudioPhysicsSize), found.Bytes.Length);
            edits.Add(new(studioAt + StudioPhysics, studio[StudioPhysics..]));
            additions.Add(new(asset, PhysicsField, TemporaryCpu, 1, found.Bytes));
            log.WriteLine($"physics added: {label} ({found.Bytes.Length} bytes)");
        }
        foreach (var (checksum, file) in physics)
            if (!used.Contains(checksum))
                throw new InvalidDataException($"{file.Path}: no model of the package has checksum {checksum:X8}.");
        if (additions.Count > 0)
            source.Write(output, edits, additions);
    }

    // Apex Season 3 PHY has a header of 20 bytes and id 1, the older form 16 bytes and id 0. Season 3 loads both.
    private static uint Checksum(string path, byte[] bytes)
    {
        if (bytes.Length < 20 || (ReadI32(bytes, 0), ReadI32(bytes, 4)) is not ((20, 1) or (16, 0)))
            throw new InvalidDataException($"{path} is not a PHY file that Season 3 loads.");
        return BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(12));
    }

    private static int ReadI32(byte[] bytes, int offset) => BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(offset));
}
