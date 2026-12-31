using System.Globalization;

static partial class StudioCompiler
{
    private static ParsedSmd ReadMeshSmd(string path, int jobs) => ReadSmdSource(path, true, jobs);

    private static bool IsModelSource(string path) =>
        Path.GetExtension(path).ToLowerInvariant() is ".smd" or ".dmx";

    // Exporters write "nan" for values they could not compute. Such a value carries no data, so it counts as 0.
    private static float SmdNumber(string value)
    {
        if (!float.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out float result))
        {
            string word = value.TrimStart('+', '-');
            if (!word.StartsWith("nan", StringComparison.OrdinalIgnoreCase)
                && !word.StartsWith("inf", StringComparison.OrdinalIgnoreCase) && !word.StartsWith("1.#"))
                throw new FormatException($"Invalid SMD number: {value}");
            result = float.NaN;
        }
        if (float.IsFinite(result))
            return result;
        Note("the SMD has values that are not numbers. They count as 0.");
        return 0;
    }

    private static ParsedSmd ReadSmdSource(string path, bool mesh, int jobs)
    {
        if (!File.Exists(path))
            throw new FileNotFoundException($"Source file not found: {path}", path);
        if (Path.GetExtension(path).Equals(".dmx", StringComparison.OrdinalIgnoreCase))
            return ReadDmxSource(LocalPath(path), mesh, jobs);
        try
        {
            return ReadSmdSections(path, mesh, jobs);
        }
        catch (FormatException error)
        {
            throw new FormatException($"{path}: {error.Message}", error);
        }
    }

    private static ParsedSmd ReadSmdSections(string path, bool mesh, int jobs)
    {
        using var lines = ReadText(LocalPath(path)).Select(Tokenize)
            .Where(line => line.Length != 0 && line[0] is not ("#" or ";")).GetEnumerator();
        string[]? Next() => lines.MoveNext() ? lines.Current : null;
        var current = Next();
        if (current is not ["version", ..])
            throw new FormatException("The first line of an SMD is its version.");

        var byId = new Dictionary<int, int>();
        var hierarchy = new List<(string Name, int Parent)>();
        StudioPose[][]? frames = null;
        Corner[]? corners = null;
        while ((current = Next()) is not null)
        {
            switch (current[0].ToLowerInvariant())
            {
                case "nodes":
                    if (hierarchy.Count != 0)
                        throw new FormatException("The SMD has 2 bone tables.");
                    ReadNodes();
                    break;
                case "skeleton":
                    if (hierarchy.Count == 0)
                        throw new FormatException("The SMD skeleton comes before its bone table.");
                    frames = ReadSkeleton();
                    break;
                case "triangles":
                    if (frames is null)
                        throw new FormatException("The SMD triangles come before its skeleton.");
                    if (!mesh)
                        return new ParsedSmd(Bones(), [], frames, true);
                    corners = ReadTriangles();
                    break;
                case var section:
                    if (section != "vertexanimation" || mesh)
                        Note($"SMD section {current[0]} has no counterpart in the output and is not used.");
                    while ((current = Next()) is not (null or ["end"])) { }
                    break;
            }
        }
        if (frames is null)
            throw new FormatException("The SMD has no skeleton.");
        if (mesh && corners is null)
        {
            Note($"{Path.GetFileName(path)} has no triangles. That part of the model stays empty.");
            corners = [];
        }
        if (corners is not null && frames.Length > 1)
        {
            // The triangles belong to the first pose. An animation in the same file is read when a sequence names it.
            frames = [frames[0]];
        }
        return new ParsedSmd(Bones(), corners ?? [], frames, corners is not null);

        StudioBone[] Bones() => hierarchy.Select((bone, i) =>
            new StudioBone(bone.Name, bone.Parent, frames![0][i])).ToArray();

        void ReadNodes()
        {
            var nodes = new Dictionary<int, (string Name, int Parent)>();
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            while ((current = Next()) is not ["end"])
            {
                if (current is not [var id, var name, var parent, ..])
                    throw new FormatException("A bone needs a number, a name and a parent.");
                ValidateBoneName(name);
                if (!nodes.TryAdd(BoneId(id), (name, parent.StartsWith('-') ? -1 : BoneId(parent))) || !names.Add(name))
                    throw new FormatException($"Duplicate SMD bone ID or name: {name}");
            }
            var visiting = new HashSet<int>();
            foreach (int id in nodes.Keys)
                Visit(id);
            if (hierarchy.Count == 0)
                throw new FormatException("The SMD bone table is empty.");

            void Visit(int id)
            {
                if (byId.ContainsKey(id))
                    return;
                if (!nodes.TryGetValue(id, out var node) || !visiting.Add(id))
                    throw new FormatException("SMD bone hierarchy contains an unknown parent or a cycle.");
                if (node.Parent >= 0)
                    Visit(node.Parent);
                byId.Add(id, hierarchy.Count);
                hierarchy.Add((node.Name, node.Parent < 0 ? -1 : byId[node.Parent]));
                visiting.Remove(id);
            }
        }

        StudioPose[][] ReadSkeleton()
        {
            // Frame numbers may start anywhere and skip values. A bone left out of a frame keeps its last pose.
            var read = new List<(int Time, StudioPose[] Pose)>();
            var seen = new bool[hierarchy.Count];
            var pose = new StudioPose[hierarchy.Count];
            Array.Fill(pose, new StudioPose(Vector3.Zero, Quaternion.Identity));
            current = Next();
            while (current is not ["end"])
            {
                if (current is not ["time", var number, ..]
                    || !int.TryParse(number, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out int time))
                    throw new FormatException("An SMD skeleton is made of numbered time blocks.");
                if ((long)(read.Count + 1) * hierarchy.Count > MaxPoseSamples)
                    throw new FormatException("The SMD animation exceeds available memory.");
                if (read.Count != 0)
                    pose = (StudioPose[])pose.Clone();
                current = Next();
                while (current is { } row && row[0] is not ("end" or "time"))
                {
                    if (row.Length < 7 || !byId.TryGetValue(BoneId(row[0]), out int id))
                        throw new FormatException($"Time {time} has a pose for a bone that is not in the bone table.");
                    pose[id] = ReadPose(row, 1, false);
                    if (!seen[id])
                    {
                        // Frames before a bone first appears hold its first pose.
                        seen[id] = true;
                        foreach (var earlier in read)
                            earlier.Pose[id] = pose[id];
                    }
                    current = Next();
                }
                read.Add((time, pose));
            }
            if (read.Count == 0)
                throw new FormatException("The SMD skeleton has no frames.");
            int missing = Array.IndexOf(seen, false);
            if (missing >= 0)
                Note($"{path}: bone {hierarchy[missing].Name} has no pose and stays on its parent.");
            var ordered = read.Select((one, index) => (one.Time, index, one.Pose)).OrderBy(one => one.Time)
                .ThenBy(one => one.index).ToArray();
            long span = (long)ordered[^1].Time - ordered[0].Time + 1;
            if (span == ordered.Length && ordered.Skip(1).Zip(ordered, (b, a) => b.Time == a.Time + 1).All(one => one))
                return ordered.Select(one => one.Pose).ToArray();
            if (span * hierarchy.Count > MaxPoseSamples)
                throw new FormatException("The SMD animation exceeds available memory.");
            var result = new StudioPose[(int)span][];
            foreach (var one in ordered)
                result[one.Time - ordered[0].Time] = one.Pose;
            for (int i = 1; i < result.Length; i++)
                result[i] ??= result[i - 1];
            return result;
        }

        Corner[] ReadTriangles()
        {
            const int BatchTriangles = 4096;
            var blocks = new List<Corner[]>();
            var batch = new string[BatchTriangles * 4][];
            int total = 0;
            current = Next();
            while (current is not ["end"])
            {
                int count = 0;
                while (count < BatchTriangles && current is not ["end"])
                {
                    if ((long)total + 3L * (count + 1) > MaxDecodedCorners)
                        throw new FormatException("SMD exceeds available memory for decoded triangles.");
                    int row = 4 * count++;
                    batch[row] = current ?? throw new FormatException("SMD triangles are unterminated.");
                    for (int i = 1; i < 4; i++)
                        batch[row + i] = Next() ?? throw new FormatException("SMD triangle is incomplete.");
                    current = Next();
                }
                var block = new Corner[3 * count];
                if (jobs > 1)
                {
                    var errors = new FormatException?[count];
                    Parallel.For(0, count, new ParallelOptions { MaxDegreeOfParallelism = jobs }, index =>
                    {
                        try { ReadWeightedTriangle(batch, 4 * index, block, 3 * index, byId); }
                        catch (FormatException error) { errors[index] = error; }
                    });
                    if (errors.FirstOrDefault(error => error is not null) is { } first)
                        throw first;
                }
                else
                {
                    for (int i = 0; i < count; i++)
                        ReadWeightedTriangle(batch, 4 * i, block, 3 * i, byId);
                }
                blocks.Add(block);
                total += block.Length;
            }
            if (total == 0)
                Note("an SMD has an empty triangles section. That part of the model stays empty.");
            var combined = new Corner[total];
            int output = 0;
            foreach (var block in blocks)
            {
                block.CopyTo(combined, output);
                output += block.Length;
            }
            return combined;
        }
    }

    private static void ReadWeightedTriangle(string[][] lines, int start, Corner[] corners, int output,
        Dictionary<int, int> byId)
    {
        // The material is the whole line, spaces included.
        string material = NormalizeMaterial(string.Join(' ', lines[start]));
        var bones = new List<int>();
        var shares = new List<float>();
        bool flat = false;
        for (int i = 0; i < 3; i++)
        {
            string[] row = lines[start + 1 + i];
            if (row.Length < 9 || !byId.TryGetValue(BoneId(row[0]), out int primary))
                throw new FormatException("SMD corner refers to an unknown bone or lacks vertex fields.");
            int links = row.Length == 9 ? 0 : BoneId(row[9]);
            if (row.Length < 10 + 2L * links && row.Length != 9)
                throw new FormatException("SMD corner has fewer weights than it states.");
            BoneWeight[]? weights = primary == 0 ? null : [new BoneWeight(primary, 1)];
            if (links != 0)
            {
                bones.Clear();
                shares.Clear();
                float sum = 0;
                void Add(int bone, float weight)
                {
                    int slot = bones.IndexOf(bone);
                    if (slot >= 0)
                        shares[slot] += weight;
                    else
                    {
                        bones.Add(bone);
                        shares.Add(weight);
                    }
                }
                for (int j = 0; j < links; j++)
                {
                    if (!byId.TryGetValue(BoneId(row[10 + j * 2]), out int target))
                        throw new FormatException("SMD weight refers to an unknown bone.");
                    float weight = MathF.Max(0, SmdNumber(row[11 + j * 2]));
                    Add(target, weight);
                    sum += weight;
                }
                // Whatever the links leave open belongs to the first bone of the row.
                if (sum < 0.9999f)
                {
                    Add(primary, 1 - sum);
                    sum = 1;
                }
                var kept = bones.Zip(shares, (bone, weight) => new BoneWeight(bone, weight))
                    .Where(link => link.Weight > 0).ToArray();
                if (kept.Length > MaxVertexInfluences)
                {
                    // The vertex format holds this many bones. The strongest ones keep the shape.
                    kept = kept.OrderByDescending(link => link.Weight).Take(MaxVertexInfluences).ToArray();
                    sum = kept.Sum(link => link.Weight);
                }
                if (sum != 1)
                    kept = kept.Select(link => link with { Weight = link.Weight / sum }).ToArray();
                weights = kept is [BoneWeight { Bone: 0, Weight: 1 }] ? null : kept;
            }
            var position = new Vector3(SmdNumber(row[1]), SmdNumber(row[2]), SmdNumber(row[3]));
            var normal = new Vector3(SmdNumber(row[4]), SmdNumber(row[5]), SmdNumber(row[6]));
            float length = normal.Length();
            bool usable = float.IsFinite(length) && length >= 0.000001f;
            flat |= !usable;
            corners[output + i] = new Corner(RotateFromSmd(position),
                usable ? RotateFromSmd(normal / length) : Vector3.Zero,
                new Vector2(SmdNumber(row[7]), 1 - SmdNumber(row[8])), material, weights);
        }
        if (!flat)
            return;
        // A corner without a direction takes the one of its triangle.
        var face = FaceNormal(corners[output].Position, corners[output + 1].Position, corners[output + 2].Position);
        for (int i = output; i < output + 3; i++)
            if (corners[i].Normal == Vector3.Zero)
                corners[i] = corners[i] with { Normal = face };
    }

    private static Vector3 FaceNormal(Vector3 a, Vector3 b, Vector3 c)
    {
        var face = Vector3.Cross(b - a, c - a);
        return face.Length() is var size && size > 1e-12f && float.IsFinite(size) ? face / size : Vector3.UnitZ;
    }

    /// <summary>The frames on the model's skeleton. Bones are matched by name: one the animation lacks keeps its
    /// bind pose, one the model lacks is folded into the bones below it.</summary>
    private static StudioPose[][] RemapFrames(ParsedSmd animation, StudioBone[] reference)
    {
        var map = animation.Bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(row => row.Name, row => row.i, StringComparer.OrdinalIgnoreCase);
        var order = reference.Select(bone => map.GetValueOrDefault(bone.Name, -1)).ToArray();
        if (order.All(index => index < 0))
            throw new FormatException("The animation and the model have no bone in common.");
        bool SameParent(int index)
        {
            int parent = animation.Bones[order[index]].Parent, wanted = reference[index].Parent;
            return parent < 0 ? wanted < 0 : wanted >= 0
                && animation.Bones[parent].Name.Equals(reference[wanted].Name, StringComparison.OrdinalIgnoreCase);
        }
        var direct = order.Select((index, bone) => index < 0 || SameParent(bone)).ToArray();
        if (direct.All(one => one))
            return animation.Frames.Select(frame => order.Select((index, bone) =>
                index < 0 ? reference[bone].Bind : frame[index]).ToArray()).ToArray();
        return animation.Frames.Select(frame =>
        {
            var row = new StudioPose[reference.Length];
            for (int bone = 0; bone < row.Length; bone++)
            {
                if (order[bone] < 0 || direct[bone])
                {
                    row[bone] = order[bone] < 0 ? reference[bone].Bind : frame[order[bone]];
                    continue;
                }
                // The same place in the world, stated from the parent the model gives the bone.
                var (position, rotation) = WorldPose(frame, animation.Bones, order[bone]);
                var (origin, facing) = reference[bone].Parent < 0 ? (Vector3.Zero, Quaternion.Identity)
                    : WorldPose(row, reference, reference[bone].Parent);
                var inverse = Quaternion.Inverse(facing);
                row[bone] = new StudioPose(Vector3.Transform(position - origin, inverse),
                    Quaternion.Normalize(inverse * rotation), frame[order[bone]].Scale);
            }
            return row;
        }).ToArray();
    }
}
