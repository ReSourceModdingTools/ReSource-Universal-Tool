sealed record StudioIkChain(string Name, int[] Links, Vector3 Knee, float Cosine = 0)
{
    public int LinkType { get; init; }
    public bool HasNativeCosine { get; init; }
    public Vector3[]? LinkKnees { get; init; }
}

sealed record StudioIkLock(int Chain, float PositionWeight, float RotationWeight, int Flags = 0);

static partial class StudioCompiler
{
    private static bool[] CollectIkBones(StudioBone[] bones, StudioIkChain[]? chains)
    {
        var affected = new bool[bones.Length];
        if (chains is null || chains.Length == 0)
            return affected;
        var roots = new HashSet<int>();
        foreach (var chain in chains)
        {
            if (chain.Links.Length == 0 || (uint)chain.Links[0] >= bones.Length)
                throw new FormatException("IK chain has an invalid first link.");
            roots.Add(chain.Links[0]);
        }
        for (int index = 0; index < bones.Length; index++)
        {
            int ancestor = index;
            for (int depth = 0; ancestor != -1; depth++)
            {
                if ((uint)ancestor >= bones.Length || depth >= bones.Length)
                    throw new FormatException("IK chain refers to an invalid skeleton hierarchy.");
                if (roots.Contains(ancestor))
                {
                    affected[index] = true;
                    break;
                }
                ancestor = bones[ancestor].Parent;
            }
        }
        return affected;
    }

    private static StudioIkChain[] ReadIkChains(ModelInput input, int version, int boneCount)
    {
        var (header, headerSize, chainSize, linkSize) = IkTableLayout(version);
        int count = input.I32(header);
        int start = input.I32(header + 4);
        if (count == 0)
            return [];
        if (count < 0 || start < headerSize)
            throw new FormatException("Studio model has an invalid IK chain table.");
        input.Check(start, checked(count * chainSize));
        var chains = new StudioIkChain[count];
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int index = 0; index < count; index++)
        {
            int row = start + index * chainSize;
            string name = input.CString(checked(row + input.I32(row)));
            ValidateIkName(name, names);
            int linkCount = input.I32(row + 8);
            int linkStart = checked(row + input.I32(row + 12));
            if (linkCount < 1 || linkCount > boneCount || linkStart < headerSize)
                throw new FormatException("Studio model has an invalid IK link table.");
            input.Check(linkStart, checked(linkCount * linkSize));
            var links = new int[linkCount];
            var knees = new Vector3[linkCount];
            for (int link = 0; link < linkCount; link++)
            {
                int at = linkStart + link * linkSize;
                links[link] = input.I32(at);
                knees[link] = input.Vec3(at + 4);
            }
            float cosine = input.F32(row + 16);
            ValidateIkLinks(links, knees, cosine, boneCount);
            chains[index] = new StudioIkChain(name, links, knees[0], cosine)
            {
                LinkType = input.I32(row + 4),
                HasNativeCosine = true,
                LinkKnees = knees
            };
        }
        return chains;
    }

    private static void WriteIkChains(int version, StudioIkChain[]? chains, int boneCount,
        Func<int, int> reserve, Action<int, int> writeInt, Action<int, float> writeFloat,
        Func<string, int> writeString)
    {
        if (chains is null || chains.Length == 0)
            return;
        var (header, _, chainSize, linkSize) = IkTableLayout(version);
        int start = reserve(checked(chains.Length * chainSize));
        writeInt(header, chains.Length);
        writeInt(header + 4, start);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int index = 0; index < chains.Length; index++)
        {
            StudioIkChain chain = chains[index];
            ValidateIkName(chain.Name, names);
            if (chain.Links.Length == 0 || chain.Links.Length > boneCount)
                throw new FormatException("IK chain has an invalid link count.");
            var knees = chain.LinkKnees ?? new Vector3[chain.Links.Length];
            if (chain.LinkKnees is null)
                knees[0] = chain.Knee;
            float cosine = chain.HasNativeCosine || chain.Cosine != 0 ? chain.Cosine
                : version == 53 ? 0.707f : 0.866f;
            ValidateIkLinks(chain.Links, knees, cosine, boneCount);
            int row = start + index * chainSize;
            int links = reserve(checked(chain.Links.Length * linkSize));
            writeInt(row + 4, chain.LinkType);
            writeInt(row + 8, chain.Links.Length);
            writeInt(row + 12, links - row);
            writeFloat(row + 16, cosine);
            for (int link = 0; link < chain.Links.Length; link++)
            {
                int at = links + link * linkSize;
                writeInt(at, chain.Links[link]);
                writeFloat(at + 4, knees[link].X);
                writeFloat(at + 8, knees[link].Y);
                writeFloat(at + 12, knees[link].Z);
            }
        }
        for (int index = 0; index < chains.Length; index++)
        {
            int row = start + index * chainSize;
            writeInt(row, writeString(chains[index].Name) - row);
        }
    }

    private static StudioIkLock[] ReadIkLocks(ModelInput input, int version, int sequence, int chainCount)
    {
        int size = IkLockSize(version);
        int count = input.I32(checked(sequence + 0xa4));
        if (count == 0)
            return [];
        int relative = input.I32(checked(sequence + 0xa8));
        int start = checked(sequence + relative);
        if (count < 0 || relative == 0)
            throw new FormatException("Sequence has an invalid IK lock table.");
        input.Check(start, checked(count * size));
        var locks = new StudioIkLock[count];
        for (int index = 0; index < count; index++)
        {
            int at = start + index * size;
            var row = new StudioIkLock(input.I32(at), input.F32(at + 4), input.F32(at + 8), input.I32(at + 12));
            ValidateIkLock(row, chainCount);
            locks[index] = row;
        }
        return locks;
    }

    private static void WriteIkLocks(int version, int sequence, StudioIkLock[]? locks,
        Func<int, int> reserve, Action<int, int> writeInt, Action<int, float> writeFloat,
        int chainCount = int.MaxValue)
    {
        if (locks is null || locks.Length == 0)
            return;
        int size = IkLockSize(version);
        int start = reserve(checked(locks.Length * size));
        writeInt(sequence + 0xa4, locks.Length);
        writeInt(sequence + 0xa8, start - sequence);
        for (int index = 0; index < locks.Length; index++)
        {
            var row = locks[index];
            ValidateIkLock(row, chainCount);
            int at = start + index * size;
            writeInt(at, row.Chain);
            writeFloat(at + 4, row.PositionWeight);
            writeFloat(at + 8, row.RotationWeight);
            writeInt(at + 12, row.Flags);
        }
    }

    private static int IkLockSize(int version) => version switch
    {
        53 => 32,
        54 => 16,
        _ => throw new NotSupportedException("Unsupported studio IK lock version.")
    };

    private static void ValidateIkLock(StudioIkLock value, int chainCount)
    {
        if ((uint)value.Chain >= chainCount || !float.IsFinite(value.PositionWeight)
            || !float.IsFinite(value.RotationWeight))
            throw new FormatException("Sequence contains an invalid IK lock.");
    }

    private static (int Header, int HeaderSize, int ChainSize, int LinkSize) IkTableLayout(int version) =>
        version switch
        {
            53 => (0x120, 0x2cc, 32, 28),
            54 => (0x124, 0x224, 20, 16),
            _ => throw new NotSupportedException("Unsupported studio IK table version.")
        };

    private static void ValidateIkName(string name, HashSet<string> names)
    {
        if (name.Length < 1 || name.Any(ch => ch is < ' ' or > '~' or '"' or '\\')
            || !names.Add(name))
            throw new FormatException("IK chain name is invalid or repeated.");
    }

    private static void ValidateIkLinks(int[] links, Vector3[] knees, float cosine, int boneCount)
    {
        if (links.Length != knees.Length || !float.IsFinite(cosine) || MathF.Abs(cosine) > 1)
            throw new FormatException("IK chain contains invalid native parameters.");
        var seen = new HashSet<int>();
        for (int i = 0; i < links.Length; i++)
        {
            var knee = knees[i];
            if ((uint)links[i] >= boneCount || !seen.Add(links[i])
                || !float.IsFinite(knee.X) || !float.IsFinite(knee.Y) || !float.IsFinite(knee.Z))
                throw new FormatException("IK chain contains an invalid bone link or knee direction.");
        }
    }
}

