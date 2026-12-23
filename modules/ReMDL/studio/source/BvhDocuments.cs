using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

static partial class StudioCompiler
{
    private const string BvhJsonSchema = "studiomdl.apex-bvh.v1";
    private static readonly JsonSerializerOptions BvhJsonSettings = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        UnmappedMemberHandling = JsonUnmappedMemberHandling.Disallow,
        MaxDepth = 48,
        Converters = { new BvhByteArrayConverter() }
    };

    private sealed class BvhByteArrayConverter : JsonConverter<byte[]>
    {
        public override byte[] Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options)
        {
            if (reader.TokenType != JsonTokenType.StartArray)
                throw new JsonException("Expected a numeric BVH byte array.");
            var bytes = new List<byte>();
            while (reader.Read())
            {
                if (reader.TokenType == JsonTokenType.EndArray)
                    return bytes.ToArray();
                if (reader.TokenType != JsonTokenType.Number || !reader.TryGetByte(out byte value))
                    throw new JsonException("Invalid BVH byte array value.");
                bytes.Add(value);
            }
            throw new JsonException("Unterminated BVH byte array.");
        }

        public override void Write(Utf8JsonWriter writer, byte[] value, JsonSerializerOptions options)
        {
            writer.WriteStartArray();
            foreach (byte item in value)
                writer.WriteNumberValue(item);
            writer.WriteEndArray();
        }
    }

    private sealed record BvhDocument(string Schema, short MainGroup, short TraceGroup,
        StudioApexBvhNative? Native = null, BvhTriangleSurface? TriangleSurface = null);

    private sealed record BvhTriangleSurface(float[][] Positions, int Surface, int Contents,
        short SurfaceFlags, string SurfaceName, int[]? EdgeMasks);

    private static bool IsBvhDocument(string path) =>
        path.EndsWith(".bvh.json", StringComparison.OrdinalIgnoreCase)
        || path.EndsWith(".bvh-recipe.json", StringComparison.OrdinalIgnoreCase);

    private static StudioApexBvh ReadBvhFile(string path, StudioBone[] bones) =>
        path.EndsWith(".bvh-recipe.json", StringComparison.OrdinalIgnoreCase)
            ? ReadBvhRecipe(path, bones) : ReadBvhDocument(path);

    private static StudioApexBvh ReadBvhDocument(string input)
    {
        input = LocalPath(input);
        if (!input.EndsWith(".bvh.json", StringComparison.OrdinalIgnoreCase))
            throw new FormatException("Expected a .bvh.json document.");
        using var stream = new FileStream(input, FileMode.Open, FileAccess.Read, FileShare.Read);
        if (stream.Length <= 0)
            throw new FormatException("BVH document is empty.");
        BvhDocument document = JsonSerializer.Deserialize<BvhDocument>(stream, BvhJsonSettings)
            ?? throw new FormatException("BVH document is empty.");
        if (document.Schema != BvhJsonSchema || (document.Native is null) == (document.TriangleSurface is null))
            throw new FormatException(
                $"Expected a {BvhJsonSchema} document with exactly one of native or triangleSurface.");
        if (document.Native is { } native)
            return new StudioApexBvh([], MainGroup: document.MainGroup, TraceGroup: document.TraceGroup,
                Native: native);

        var surface = document.TriangleSurface!;
        if (surface.Positions is null || surface.Positions.Length < 3 || surface.Positions.Length > MaxDecodedCorners
            || surface.Positions.Length % 3 != 0 || surface.SurfaceName is null)
            throw new FormatException("Invalid float-triangle BVH document.");
        byte[]? masks = null;
        if (surface.EdgeMasks is { } edges)
        {
            if (edges.Length != surface.Positions.Length / 3 || edges.Any(value => value is < 0 or > 7))
                throw new FormatException("Triangle BVH edge mask must be in [0,7] for each triangle.");
            masks = edges.Select(value => (byte)value).ToArray();
        }
        var corners = surface.Positions.Select(point =>
        {
            if (point is not [var x, var y, var z] || !float.IsFinite(x) || !float.IsFinite(y) || !float.IsFinite(z))
                throw new FormatException("Each BVH position must have three finite components.");
            return new Corner(new Vector3(x, y, z), Vector3.UnitZ, Vector2.Zero, "bvh");
        }).ToArray();
        return new StudioApexBvh(corners, surface.Surface, surface.Contents, document.MainGroup, document.TraceGroup,
            surface.SurfaceFlags, surface.SurfaceName, masks);
    }

    private static BvhDocument BvhToDocument(StudioApexBvh tree)
    {
        if (tree.Native is { } native)
            return new BvhDocument(BvhJsonSchema, tree.MainGroup, tree.TraceGroup, Native: native);
        return new BvhDocument(BvhJsonSchema, tree.MainGroup, tree.TraceGroup, TriangleSurface: new BvhTriangleSurface(
            tree.Corners.Select(corner => new[] { corner.Position.X, corner.Position.Y, corner.Position.Z }).ToArray(),
            tree.Surface, tree.Contents, tree.SurfaceFlags, tree.SurfaceName,
            tree.EdgeMasks?.Select(mask => (int)mask).ToArray()));
    }

    private static StudioApexBvh ReadEmbeddedBvhFromFile(string input)
    {
        var (model, version, _, _) = ReadModel(input);
        if (version != 54)
            throw new FormatException("Embedded BVH inspection expects an Apex Season 3 RMDL.");
        return DecodeApexEmbeddedBvh(model) ?? throw new FormatException("The model has no embedded Apex BVH.");
    }

    private static void InspectBvh(string input)
    {
        var tree = ReadEmbeddedBvhFromFile(input);
        using Stream stdout = Console.OpenStandardOutput();
        JsonSerializer.Serialize(stdout, BvhToDocument(tree), BvhJsonSettings);
        stdout.WriteByte((byte)'\n');
    }

    private static void AppendNativeBvh(StringBuilder qc, Dictionary<string, byte[]> files, string stem,
        StudioApexBvh tree)
    {
        files.Add(".bvh.json", JsonSerializer.SerializeToUtf8Bytes(BvhToDocument(tree), BvhJsonSettings));
        qc.Append($"$apexbvh \"{stem}.bvh.json\"\n");
    }
}
