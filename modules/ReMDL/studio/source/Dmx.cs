using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.RegularExpressions;

static partial class StudioCompiler
{
    private sealed record DmxElement(string Type, Dictionary<string, DmxField> Fields);
    private sealed record DmxField(string Type, object Value);

    // Largest .NET string length; UTF-8 text never decodes to more chars than bytes.
    private const long MaxDmxTextChars = 0x3FFFFFDF;

    private static ParsedSmd ReadDmxSource(string path, bool mesh, int jobs)
    {
        using var input = new FileStream(LocalPath(path), FileMode.Open, FileAccess.Read, FileShare.Read);
        if (input.Length <= 0)
            throw new FormatException("DMX source is empty.");
        var head = new List<byte>();
        for (int value; (value = input.ReadByte()) != '\n';)
        {
            if (value == -1 || head.Count >= 256)
                throw new FormatException("Missing or oversized DMX header.");
            head.Add((byte)value);
        }
        var utf8 = new UTF8Encoding(false, true);
        string header = utf8.GetString(head.ToArray()).TrimStart('\uFEFF');
        var match = Regex.Match(header,
            @"^\s*<!--\s+dmx encoding (keyvalues2|binary) ([0-9]+) format model (18|22)\s+-->\s*$");
        if (!match.Success)
            throw UnsupportedDmx(header);
        bool modern = match.Groups[3].Value == "22";
        string encoding = match.Groups[1].Value;
        int encodingVersion = DmxInt(match.Groups[2].Value);
        DmxParser parser;
        DmxElement[] top;
        // The only size bounds are the runtime ones: one string for text, one array for binary.
        if (input.Length - input.Position > (encoding == "keyvalues2" ? MaxDmxTextChars : Array.MaxLength))
            throw new FormatException("DMX source is larger than one in-memory .NET string or array can hold.");
        if (encoding == "keyvalues2" && encodingVersion == 1)
        {
            using var reader = new StreamReader(input, utf8);
            parser = new DmxParser(reader.ReadToEnd());
            top = parser.Parse();
        }
        else if (encoding == "binary" && !modern && encodingVersion is 3 or 5)
        {
            var bytes = new byte[checked((int)(input.Length - input.Position))];
            input.ReadExactly(bytes);
            parser = new DmxParser("");
            top = new DmxBinaryReader(bytes, encodingVersion).Parse();
        }
        else
        {
            throw UnsupportedDmx(header);
        }
        var root = top.FirstOrDefault(x => x.Type == "DmElement"
                && (x.Fields.ContainsKey("skeleton") || x.Fields.ContainsKey("model")))
            ?? throw new FormatException("DMX model is missing a root.");
        DmxElement skeleton = DmxReferenced(parser, root, "skeleton", required: false)
            ?? DmxReferenced(parser, root, "model")!;
        DmxElement geometry = DmxReferenced(parser, root, "model", required: false) ?? skeleton;
        if (skeleton.Type != "DmeModel" || geometry.Type != "DmeModel")
            throw new FormatException("DMX does not reference a DmeModel skeleton/mesh.");
        ValidateDmxAxis(parser, skeleton);
        if (geometry != skeleton)
            ValidateDmxAxis(parser, geometry);

        var bones = new List<StudioBone>();
        var indices = new Dictionary<DmxElement, int>();
        var transforms = new Dictionary<DmxElement, int>();
        var seen = new HashSet<DmxElement>();
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        // Recursion depth follows the source hierarchy; the stack probe replaces a fixed depth cap.
        void Visit(DmxElement element, int parent)
        {
            RuntimeHelpers.EnsureSufficientExecutionStack();
            if (!seen.Add(element))
                throw new FormatException("DMX skeleton DAG has a cycle or shared joint branch.");
            if (element.Type == "DmeJoint")
            {
                string name = DmxString(element, "name");
                ValidateBoneName(name);
                if (!names.Add(name) || bones.Count >= MaxBones)
                    throw new FormatException("DMX skeleton has duplicate names or too many bones.");
                DmxElement transform = DmxReferenced(parser, element, "transform")!;
                int index = bones.Count;
                indices.Add(element, index);
                if (!transforms.TryAdd(transform, index))
                    throw new FormatException("Multiple DMX joints share a single animation target.");
                bones.Add(new StudioBone(name, parent, DmxEnginePose(DmxPose(transform))));
                parent = index;
            }
            else if (element != skeleton && element.Type != "DmeDag")
                throw new NotSupportedException($"Unsupported DMX skeleton node '{element.Type}'.");
            else if ((element == skeleton || DmxReferences(parser, element, "children", required: false).Length != 0)
                && DmxReferenced(parser, element, "transform", required: false) is { } transform
                && !DmxIsIdentity(DmxPose(transform)))
                throw new NotSupportedException("DMX transform offsets on model and DAG containers are unsupported.");
            foreach (DmxElement child in DmxReferences(parser, element, "children", required: false))
                Visit(child, parent);
        }
        Visit(skeleton, -1);
        if (bones.Count == 0)
            bones.Add(new StudioBone("root", -1, new StudioPose(Vector3.Zero, Quaternion.Identity)));

        StudioBone[] resultBones = bones.ToArray();
        StudioPose[] bind = resultBones.Select(bone => bone.Bind).ToArray();
        bool hasMesh = false;
        DmxElement[] jointList = DmxReferences(parser, geometry, "jointList", required: false);
        var corners = new List<Corner>();
        seen.Clear();
        void Meshes(DmxElement element, Matrix4x4 parentTransform, bool underJoint)
        {
            RuntimeHelpers.EnsureSufficientExecutionStack();
            if (!seen.Add(element))
                throw new FormatException("DMX mesh DAG has a cycle or shared branch.");
            underJoint |= element.Type == "DmeJoint";
            Matrix4x4 world = parentTransform;
            if (element.Type == "DmeDag"
                && DmxReferenced(parser, element, "transform", required: false) is { } transform)
            {
                StudioPose pose = DmxPose(transform);
                Matrix4x4 local = Matrix4x4.CreateFromQuaternion(pose.Rotation);
                local.Translation = pose.Position;
                world = local * world;
            }
            if (DmxReferenced(parser, element, "shape", required: false) is { } shape)
            {
                if (shape.Type == "DmeMesh")
                {
                    hasMesh |= DmxReferences(parser, shape, "faceSets")
                        .Any(set => DmxStrings(set, "faces").Length > 0);
                    if (mesh)
                    {
                        if (underJoint)
                            throw new NotSupportedException(
                                "DMX mesh shapes attached directly to joints are unsupported.");
                        ReadDmxMesh(parser, shape, modern, jointList, indices, corners, world);
                    }
                }
                else if (mesh)
                    throw new NotSupportedException($"Unsupported DMX shape '{shape.Type}'.");
            }
            foreach (DmxElement child in DmxReferences(parser, element, "children", required: false))
                Meshes(child, world, underJoint);
        }
        Meshes(geometry, Matrix4x4.Identity, false);
        if (!mesh)
        {
            var frames = ReadDmxAnimation(parser, root, transforms, bind, out float? fps);
            return new ParsedSmd(resultBones, [], frames, hasMesh, fps);
        }
        if (corners.Count == 0)
            throw new FormatException("DMX model contains no supported mesh faces.");
        return new ParsedSmd(resultBones, corners.ToArray(), [bind], hasMesh);
    }

    private static NotSupportedException UnsupportedDmx(string header)
    {
        var form = Regex.Match(header, @"dmx encoding (\S+ \S+) format (\S+ \S+)");
        return new((form.Success ? $"This DMX is {form.Groups[1].Value}, {form.Groups[2].Value}. " : "This is not a DMX model. ")
            + "ReMDL reads keyvalues2 1 with model 18 or 22, and binary 3 or 5 with model 18.");
    }

    private static void ValidateDmxAxis(DmxParser parser, DmxElement model)
    {
        if (DmxReferenced(parser, model, "axisSystem", required: false) is { } axes &&
            (DmxInt(DmxString(axes, "upAxis")) != 3 || DmxInt(DmxString(axes, "forwardParity")) != 1
             || DmxInt(DmxString(axes, "coordSys")) != 0))
            throw new NotSupportedException("DMX import expects the supported Z-up, right-handed model basis.");
    }

    private static void ReadDmxMesh(DmxParser parser, DmxElement mesh, bool modern, DmxElement[] jointList,
        Dictionary<DmxElement, int> jointIndices, List<Corner> corners, Matrix4x4 transform)
    {
        var data = DmxReferenced(parser, mesh, "bindState")!;
        if (data.Type != "DmeVertexData")
            throw new FormatException("DMX mesh bindState is not vertex data.");
        string positions = modern ? "position$0" : "positions";
        string normals = modern ? "normal$0" : "normals";
        string texcoords = modern ? "texcoord$0" : "textureCoordinates";
        string weightsKey = modern ? "blendweights$0" : "jointWeights";
        string jointsKey = modern ? "blendindices$0" : "jointIndices";
        Vector3[] points = DmxStrings(data, positions).Select(DmxVec3).ToArray();
        Vector3[] dirs = DmxStrings(data, normals).Select(DmxVec3).ToArray();
        Vector2[] uv = DmxStrings(data, texcoords).Select(DmxVec2).ToArray();
        int[] positionIndices = DmxStrings(data, positions + "Indices").Select(DmxInt).ToArray();
        int[] normalIndices = DmxStrings(data, normals + "Indices").Select(DmxInt).ToArray();
        int[] uvIndices = DmxStrings(data, texcoords + "Indices").Select(DmxInt).ToArray();
        if (positionIndices.Length != normalIndices.Length || positionIndices.Length != uvIndices.Length)
            throw new FormatException("DMX per-corner attribute indices have different lengths.");
        bool flip = DmxString(data, "flipVCoordinates", required: false) switch
        {
            null or "1" or "true" => true,
            "0" or "false" => false,
            _ => throw new FormatException("Invalid DMX V coordinate flip attribute.")
        };
        string[] vertexFields = DmxStrings(data, "vertexFormat");
        if (vertexFields.Any(name => name != positions && name != normals && name != texcoords
                && name != weightsKey && name != jointsKey)
            || DmxReferences(parser, mesh, "deltaStates", required: false).Length != 0)
            Console.Error.WriteLine("Warning: DMX import omits additional vertex channels and morph data.");

        var influences = new BoneWeight[]?[points.Length];
        int influenceCount = data.Fields.ContainsKey("jointCount") ? DmxInt(DmxString(data, "jointCount")) : 0;
        // The weight table length check below bounds the per-vertex joint count by the source data.
        if (influenceCount < 0)
            throw new FormatException("DMX joint count per vertex is negative.");
        if (influenceCount > 0)
        {
            float[] weights = DmxStrings(data, weightsKey).Select(Number).ToArray();
            int[] joints = DmxStrings(data, jointsKey).Select(DmxInt).ToArray();
            if (weights.Length != checked(points.Length * influenceCount) || joints.Length != weights.Length)
                throw new FormatException("DMX skin weights do not cover the position table.");
            var selected = new Dictionary<int, float>();
            for (int i = 0; i < points.Length; i++)
            {
                selected.Clear();
                for (int j = 0; j < influenceCount; j++)
                {
                    int at = i * influenceCount + j;
                    float weight = weights[at];
                    if (weight < 0 || weight > 1.0001f)
                        throw new FormatException("DMX mesh has an invalid skin weight.");
                    if (weight == 0)
                        continue;
                    if ((uint)joints[at] >= jointList.Length
                        || !jointIndices.TryGetValue(jointList[joints[at]], out int bone))
                        throw new NotSupportedException("DMX vertex weights reference an unsupported non-joint node.");
                    selected[bone] = selected.GetValueOrDefault(bone) + weight;
                }
                if (selected.Count == 0)
                    throw new FormatException("DMX position has no positive skin influence.");
                float sum = selected.Values.Sum();
                if (MathF.Abs(sum - 1) > 0.001f)
                    throw new FormatException("DMX vertex skin weights do not sum to one.");
                influences[i] = selected.Select(pair => new BoneWeight(pair.Key, pair.Value / sum)).ToArray();
            }
        }
        else if (jointIndices.Count > 1)
            throw new NotSupportedException("DMX meshes with a multi-bone skeleton need explicit skin weights.");

        foreach (DmxElement set in DmxReferences(parser, mesh, "faceSets"))
        {
            DmxElement material = DmxReferenced(parser, set, "material")!;
            string name = DmxString(material, "mtlName").Replace('\\', '/');
            if (name.EndsWith(".vmt", StringComparison.OrdinalIgnoreCase))
                name = name[..^4];
            if (!Regex.IsMatch(name, @"\A[a-zA-Z0-9_./-]{1,255}\z") || name.StartsWith("//", StringComparison.Ordinal))
                throw new FormatException("DMX material name is unsupported.");
            var polygon = new List<int>();
            foreach (string value in DmxStrings(set, "faces"))
            {
                int corner = DmxInt(value);
                if (corner != -1)
                {
                    if ((uint)corner >= positionIndices.Length)
                        throw new FormatException("DMX face refers to a missing corner.");
                    polygon.Add(corner);
                    continue;
                }
                if (polygon.Count < 3)
                    throw new FormatException("DMX polygon has fewer than three corners.");
                if (corners.Count + 3L * (polygon.Count - 2) > MaxDecodedCorners)
                    throw new FormatException("DMX mesh exceeds the triangle limit.");
                Corner Get(int slot)
                {
                    int p = positionIndices[slot], n = normalIndices[slot], t = uvIndices[slot];
                    if ((uint)p >= points.Length || (uint)n >= dirs.Length || (uint)t >= uv.Length)
                        throw new FormatException("DMX corner refers to a missing position, normal, or UV.");
                    if (dirs[n].LengthSquared() < 1e-12f || !float.IsFinite(dirs[n].LengthSquared()))
                        throw new FormatException("DMX mesh has an invalid normal.");
                    return new Corner(RotateFromSmd(Vector3.Transform(points[p], transform)),
                        RotateFromSmd(Vector3.Normalize(Vector3.TransformNormal(dirs[n], transform))),
                        new Vector2(uv[t].X, flip ? 1 - uv[t].Y : uv[t].Y), name, influences[p]);
                }
                Corner first = Get(polygon[0]), previous = Get(polygon[1]);
                for (int i = 2; i < polygon.Count; i++)
                {
                    Corner next = Get(polygon[i]);
                    corners.Add(first);
                    corners.Add(previous);
                    corners.Add(next);
                    previous = next;
                }
                polygon.Clear();
            }
            if (polygon.Count != 0)
                throw new FormatException("DMX polygon stream is missing its final delimiter.");
        }
    }

    private static StudioPose[][] ReadDmxAnimation(DmxParser parser, DmxElement root,
        Dictionary<DmxElement, int> transforms, StudioPose[] bind, out float? sourceFps)
    {
        sourceFps = null;
        var list = DmxReferenced(parser, root, "animationList", required: false);
        if (list is null)
            return [bind];
        DmxElement[] clips = DmxReferences(parser, list, "animations");
        if (clips.Length != 1 || clips[0].Type != "DmeChannelsClip")
            throw new NotSupportedException("DMX animation source must contain exactly one channels clip.");
        DmxElement clip = clips[0];
        var time = DmxReferenced(parser, clip, "timeFrame")!;
        float fps = Number(DmxString(clip, "frameRate", required: false) ?? "30");
        sourceFps = fps;
        float scale = Number(DmxString(time, "scale", required: false) ?? "1");
        float start = Number(DmxString(time, "start", required: false) ?? "0");
        float offset = Number(DmxString(time, "offset", required: false) ?? "0");
        float duration = Number(DmxString(time, "duration"));
        if (fps <= 0 || scale != 1 || start != 0 || offset != 0 || duration < 0)
            throw new NotSupportedException("Unsupported DMX clip timing, scale, or offset.");
        float last = duration * fps;
        // Frame count is bounded by the shared pose budget below, not by a fixed rate or length cap.
        if (!(last < MaxPoseSamples))
            throw new FormatException("DMX animation exceeds the pose limit.");
        int lastFrame = (int)MathF.Round(last);
        if (MathF.Abs(last - lastFrame) > MathF.Max(0.005f, fps * 0.00011f))
            throw new NotSupportedException("DMX duration must end on its declared sample grid.");
        int count = lastFrame + 1;
        if ((long)count * bind.Length > MaxPoseSamples)
            throw new FormatException("DMX animation exceeds the pose limit.");
        var frames = new StudioPose[count][];
        for (int i = 0; i < count; i++)
            frames[i] = (StudioPose[])bind.Clone();
        var properties = new HashSet<(int, string)>();
        foreach (DmxElement channel in DmxReferences(parser, clip, "channels"))
        {
            if (channel.Type != "DmeChannel" || DmxInt(DmxString(channel, "mode")) != 1)
                throw new NotSupportedException("DMX animation requires recorded channels.");
            var transform = DmxReferenced(parser, channel, "toElement")!;
            string attribute = DmxString(channel, "toAttribute");
            if (!transforms.TryGetValue(transform, out int bone) || attribute is not ("position" or "orientation")
                || !properties.Add((bone, attribute)))
                throw new NotSupportedException("DMX animation target is missing, unsupported, or repeated.");
            var log = DmxReferenced(parser, channel, "log")!;
            DmxElement[] layers = DmxReferences(parser, log, "layers");
            if (layers.Length != 1 || layers[0].Fields.ContainsKey("curveTypes"))
                throw new NotSupportedException("DMX animation interpolation requires one uncurved log layer.");
            var layer = layers[0];
            float[] times = DmxStrings(layer, "times").Select(Number).ToArray();
            string[] data = DmxStrings(layer, "values");
            if (times.Length == 0 || data.Length != times.Length)
                throw new FormatException("DMX channel has invalid times or keys.");
            for (int i = 0; i < times.Length; i++)
            {
                float sample = times[i] * fps;
                float nearest = MathF.Round(sample);
                if (MathF.Abs(sample - nearest) <= MathF.Max(0.005f, fps * 0.00011f))
                    sample = nearest;
                if (sample < 0 || sample > lastFrame || (i != 0 && sample <= times[i - 1]))
                    throw new FormatException("DMX channel keys are unordered or outside the clip.");
                times[i] = sample;
            }
            Vector3[] positions = attribute == "position" ? data.Select(DmxVec3).ToArray() : [];
            Quaternion[] rotations = attribute == "orientation" ? data.Select(DmxQuaternion).ToArray() : [];
            int next = 0;
            for (int i = 0; i < count; i++)
            {
                while (next + 1 < times.Length && times[next] < i)
                    next++;
                int before = Math.Max(0, next - 1);
                float fraction = before == next
                    ? 0 : Math.Clamp((i - times[before]) / (times[next] - times[before]), 0, 1);
                ref StudioPose pose = ref frames[i][bone];
                if (attribute == "position")
                    pose = pose with
                    {
                        Position = RotateFromSmd(Vector3.Lerp(positions[before], positions[next], fraction))
                    };
                else
                    pose = pose with
                    {
                        Rotation = DmxEngineRotation(Quaternion.Slerp(rotations[before], rotations[next], fraction))
                    };
            }
        }
        return frames;
    }

    private static StudioPose DmxPose(DmxElement transform) =>
        new(DmxVec3(DmxString(transform, "position")), DmxQuaternion(DmxString(transform, "orientation")));

    private static StudioPose DmxEnginePose(StudioPose pose) =>
        new(RotateFromSmd(pose.Position), DmxEngineRotation(pose.Rotation));

    private static Quaternion DmxEngineRotation(Quaternion q) =>
        Quaternion.Normalize(SourceBasis * q * Quaternion.Conjugate(SourceBasis));

    private static bool DmxIsIdentity(StudioPose pose) =>
        pose.Position.LengthSquared() <= 1e-10f && MathF.Abs(pose.Rotation.W) >= 0.9999999f;

    private static int DmxInt(string token) =>
        int.TryParse(token, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out int value)
            ? value : throw new FormatException("Invalid DMX integer.");

    private static float[] DmxVector(string value, int width)
    {
        var components = value.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        if (components.Length != width)
            throw new FormatException("Invalid DMX vector length.");
        return components.Select(Number).ToArray();
    }

    private static Vector2 DmxVec2(string s)
    {
        var v = DmxVector(s, 2);
        return new Vector2(v[0], v[1]);
    }

    private static Vector3 DmxVec3(string s)
    {
        var v = DmxVector(s, 3);
        var point = new Vector3(v[0], v[1], v[2]);
        if (Vector3.Abs(point).LengthSquared() > 3e12f)
            throw new FormatException("DMX vector is outside the supported range.");
        return point;
    }

    private static Quaternion DmxQuaternion(string s)
    {
        var v = DmxVector(s, 4);
        var q = new Quaternion(v[0], v[1], v[2], v[3]);
        if (!float.IsFinite(q.LengthSquared()) || q.LengthSquared() < 1e-12f)
            throw new FormatException("DMX rotation has invalid length.");
        return Quaternion.Normalize(q);
    }

    private static string DmxString(DmxElement element, string name, bool required = true)
    {
        if (!element.Fields.TryGetValue(name, out var field))
            return !required ? null! : throw new FormatException($"DMX {element.Type} is missing {name}.");
        return field.Value as string ?? throw new FormatException($"DMX {element.Type}.{name} must be scalar.");
    }

    private static string[] DmxStrings(DmxElement element, string name)
    {
        if (!element.Fields.TryGetValue(name, out var field) || field.Value is not List<object> values
            || values.Any(value => value is not string))
            throw new FormatException($"DMX {element.Type}.{name} must be an array of scalar values.");
        return values.Cast<string>().ToArray();
    }

    private static DmxElement? DmxReferenced(DmxParser parser, DmxElement element, string name, bool required = true)
    {
        if (!element.Fields.TryGetValue(name, out var field))
            return !required ? null : throw new FormatException($"DMX {element.Type} is missing {name}.");
        if (field.Value is string reference && reference.Length == 0 && !required)
            return null;
        return parser.Resolve(field.Value);
    }

    private static DmxElement[] DmxReferences(DmxParser parser, DmxElement element, string name, bool required = true)
    {
        if (!element.Fields.TryGetValue(name, out var field))
            return !required ? [] : throw new FormatException($"DMX {element.Type} is missing {name}.");
        if (field.Type != "element_array" || field.Value is not List<object> values)
            throw new FormatException($"DMX {element.Type}.{name} must be an element array.");
        return values.Select(parser.Resolve).ToArray();
    }

    private sealed class DmxParser(string text)
    {
        private readonly Dictionary<Guid, DmxElement> elements = [];
        private int cursor;

        public DmxElement[] Parse()
        {
            var roots = new List<DmxElement>();
            SkipSpace();
            while (cursor < text.Length)
            {
                roots.Add(Element(Quoted()));
                SkipSpace();
            }
            return roots.ToArray();
        }

        public DmxElement Resolve(object value)
        {
            if (value is DmxElement element)
                return element;
            if (value is string raw && Guid.TryParseExact(raw, "D", out Guid id)
                && elements.TryGetValue(id, out DmxElement? result))
                return result;
            throw new FormatException("DMX references a missing or invalid element ID.");
        }

        // Element, array and token counts are bounded by the source text; nesting by the stack probe.
        private DmxElement Element(string type)
        {
            RuntimeHelpers.EnsureSufficientExecutionStack();
            Expect('{');
            var fields = new Dictionary<string, DmxField>(StringComparer.Ordinal);
            while (!Take('}'))
            {
                string name = Quoted(), kind = Quoted();
                object value;
                if (kind.EndsWith("_array", StringComparison.Ordinal))
                {
                    Expect('[');
                    var list = new List<object>();
                    while (!Take(']'))
                    {
                        string item = Quoted();
                        list.Add(kind == "element_array"
                            ? item == "element" ? Quoted() : Element(item)
                            : item);
                        Take(',');
                    }
                    value = list;
                }
                else
                    value = kind.StartsWith("Dme", StringComparison.Ordinal) || kind == "DmElement"
                        ? Element(kind) : Quoted();
                if (!fields.TryAdd(name, new DmxField(kind, value)))
                    throw new FormatException("DMX element contains a repeated attribute.");
            }
            var result = new DmxElement(type, fields);
            if (!Guid.TryParseExact(DmxString(result, "id"), "D", out Guid id) || !elements.TryAdd(id, result))
                throw new FormatException("DMX element ID is invalid or repeated.");
            return result;
        }

        private string Quoted()
        {
            Expect('"');
            // Fast path: nearly every token has no escapes, so slice it directly.
            int start = cursor;
            while (cursor < text.Length)
            {
                char ch = text[cursor];
                if (ch == '"')
                {
                    cursor++;
                    return text.Substring(start, cursor - 1 - start);
                }
                if (ch == '\\')
                    return Escaped(new StringBuilder(text, start, cursor - start, cursor - start + 16));
                if (ch < ' ')
                    throw new FormatException("DMX quoted token contains a control character.");
                cursor++;
            }
            throw new FormatException("DMX source has an unterminated string.");
        }

        private string Escaped(StringBuilder result)
        {
            while (cursor < text.Length)
            {
                char ch = text[cursor++];
                if (ch == '"')
                    return result.ToString();
                if (ch == '\\' && cursor < text.Length && text[cursor] is '"' or '\\')
                    ch = text[cursor++];
                if (ch < ' ')
                    throw new FormatException("DMX quoted token contains a control character.");
                result.Append(ch);
            }
            throw new FormatException("DMX source has an unterminated string.");
        }

        private bool Take(char ch)
        {
            SkipSpace();
            if (cursor >= text.Length || text[cursor] != ch)
                return false;
            cursor++;
            return true;
        }

        private void Expect(char ch)
        {
            if (!Take(ch))
                throw new FormatException($"Expected '{ch}' in DMX source near character {cursor}.");
        }

        private void SkipSpace()
        {
            while (cursor < text.Length && char.IsWhiteSpace(text[cursor]))
                cursor++;
        }
    }
}
