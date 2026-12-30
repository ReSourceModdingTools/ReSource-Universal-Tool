using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private readonly record struct ProxyPoint(double X, double Y, double Z)
    {
        public static ProxyPoint operator +(ProxyPoint a, ProxyPoint b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
        public static ProxyPoint operator -(ProxyPoint a, ProxyPoint b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
        public static ProxyPoint operator *(ProxyPoint point, double scale) =>
            new(point.X * scale, point.Y * scale, point.Z * scale);

        public double Dot(ProxyPoint other) => X * other.X + Y * other.Y + Z * other.Z;
        public ProxyPoint Cross(ProxyPoint other) => new(Y * other.Z - Z * other.Y,
            Z * other.X - X * other.Z, X * other.Y - Y * other.X);
        public double BoxSupport() => Math.Abs(X) + Math.Abs(Y) + Math.Abs(Z);
        public ProxyPoint Unit() => this * (1 / Math.Sqrt(Dot(this)));
        public Vector3 ToVector3() => new((float)X, (float)Y, (float)Z);
    }

    private static void GenerateCollisionProxy(string input, string output, string? name, string? shape,
        string? padding, string? vgPath)
    {
        var settings = ParseCollisionProxySettings(shape, padding, "--shape", "--padding");
        string stem = name ?? AuthoringFileStem(Path.GetFileNameWithoutExtension(input)) + ".collision";
        if (stem.Contains('/') || stem.Contains('\\') || stem.EndsWith('.'))
            throw new FormatException("The collision output name must be a filename stem without directories.");
        ValidateModelName(stem + ".mdl");
        if (vgPath is not null && !Path.GetExtension(input).Equals(".rmdl", StringComparison.OrdinalIgnoreCase))
            throw new FormatException("--vg is valid only for Apex Season 3 RMDL.");

        StudioBone[] bones = [new("root", -1, new StudioPose(Vector3.Zero, Quaternion.Identity))];
        var hull = BuildCollisionProxy(ReadCollisionProxyCorners(input, vgPath), bones, settings.DirectionCount,
            settings.Padding);
        string smd = WriteCollisionSmd(bones, new StudioCollision([hull]));
        WriteOutputs(output, stem, new Dictionary<string, byte[]> { [".smd"] = Encoding.ASCII.GetBytes(smd) });
    }

    private static StudioAsset AddCompileCollision(StudioAsset asset, string? shape, string? padding, string? file)
    {
        if (padding is not null && shape is null)
            throw new FormatException("--collision-padding requires --collision-proxy.");
        if (shape is null && file is null)
            return asset;
        if (shape is not null && file is not null)
            throw new FormatException("Choose either --collision-proxy or --collision-file.");
        if (asset.Collision is not null)
            throw new FormatException(
                "The QC or an appended source already supplies collision. Choose one collision source.");
        if (!asset.StaticProp || asset.Bones is not [{ Parent: -1 }] || asset.Clips.Length != 0
            || asset.Corners.Any(corner => corner.Weights is not null))
            throw new FormatException("Compile-time simplified collision requires a $staticprop QC with one rigid "
                + "root bone and no animation.");

        if (file is not null)
            return asset with { Collision = ReadCollisionSmd(LocalPath(file), asset.Bones, 1, asset.StaticProp) };

        var settings = ParseCollisionProxySettings(shape, padding, "--collision-proxy", "--collision-padding");
        var hull = BuildCollisionProxy(asset.Corners, asset.Bones, settings.DirectionCount, settings.Padding);
        return asset with { Collision = new StudioCollision([hull]) };
    }

    private static (int DirectionCount, double Padding) ParseCollisionProxySettings(string? shape, string? padding,
        string shapeFlag, string paddingFlag)
    {
        int directionCount = shape?.ToLowerInvariant() switch
        {
            "box" => 3,
            null or "kdop18" => 9,
            "kdop26" => 13,
            _ => throw new FormatException($"{shapeFlag} must be box, kdop18, or kdop26.")
        };
        double margin = 0;
        if (padding is not null
            && (!double.TryParse(padding, NumberStyles.Float, CultureInfo.InvariantCulture, out margin)
                || !double.IsFinite(margin) || margin < 0))
            throw new FormatException($"{paddingFlag} must be a finite, nonnegative number of model units.");
        return (directionCount, margin);
    }

    private static StudioCollisionHull BuildCollisionProxy(IEnumerable<Corner> corners, StudioBone[] bones,
        int directionCount, double margin, int bone = 0)
    {
        // Opposite directions share one projection per input point.
        ProxyPoint[] directions =
        [
            new(1, 0, 0), new(0, 1, 0), new(0, 0, 1),
            new(1, 1, 0), new(1, -1, 0), new(1, 0, 1), new(1, 0, -1), new(0, 1, 1), new(0, 1, -1),
            new(1, 1, 1), new(1, 1, -1), new(1, -1, 1), new(1, -1, -1)
        ];
        directions = directions[..directionCount].Select(direction => direction.Unit()).ToArray();
        var minimum = Enumerable.Repeat(double.PositiveInfinity, directionCount).ToArray();
        var maximum = Enumerable.Repeat(double.NegativeInfinity, directionCount).ToArray();
        using var positions = corners.GetEnumerator();
        if (!positions.MoveNext())
            throw new FormatException("The model contains no supported render triangles.");
        Vector3 first = positions.Current.Position;
        var origin = new ProxyPoint(first.X, first.Y, first.Z);
        do
        {
            Vector3 position = positions.Current.Position;
            CheckCollisionVertex(position);
            var local = new ProxyPoint(position.X - origin.X, position.Y - origin.Y, position.Z - origin.Z);
            for (int i = 0; i < directionCount; i++)
            {
                double projection = directions[i].Dot(local);
                minimum[i] = Math.Min(minimum[i], projection);
                maximum[i] = Math.Max(maximum[i], projection);
            }
        } while (positions.MoveNext());

        var normals = new ProxyPoint[directionCount * 2];
        var distances = new double[normals.Length];
        for (int i = 0; i < directionCount; i++)
        {
            normals[i * 2] = directions[i];
            normals[i * 2 + 1] = directions[i] * -1;
            distances[i * 2] = maximum[i];
            distances[i * 2 + 1] = -minimum[i];
        }

        double widest = Enumerable.Range(0, 3).Max(i => maximum[i] - minimum[i]);
        if (!Matrix4x4.Invert(CollisionBoneToModel(bones, bone), out Matrix4x4 modelToBone))
            throw new FormatException("The collision root bind matrix is singular.");
        double clearance = 0;
        for (int attempt = 0; ; attempt++)
        {
            bool snapToGrid = attempt % 2 != 0;
            try
            {
                return CreateCollisionProxyHull(normals, distances, origin, widest, margin, clearance, snapToGrid,
                    bones, modelToBone) with { Bone = bone };
            }
            catch (Exception failure) when (failure is FormatException or NotSupportedException)
            {
                if ((margin != 0 && snapToGrid) || attempt == 9)
                    throw new FormatException(
                        $"Could not generate a collision hull for both targets. {failure.Message} "
                        + "Try another padding value or the box shape.", failure);
                if (!snapToGrid)
                    continue;

                // Box-shaped clearance thickens flat inputs without introducing small bevels at their axis bounds.
                double minimumClearance = 4 * Math.Sqrt(Math.Max(1e-5, widest * 1e-6));
                clearance = attempt == 1 ? Math.ScaleB(1, Math.ILogB(minimumClearance) + 1) : clearance * 2;
            }
        }
    }

    private static IEnumerable<Corner> ReadCollisionProxyCorners(string input, string? vgPath)
    {
        if (IsModelSource(input))
            return ReadMeshSmd(input, 1).Corners;
        var (model, version, bones, _) = ReadModel(input);
        if (model.I32(0xec) == 0)
            return [];
        StudioBodyGroup[] bodies = version == 53
            ? DecodeTfBodyGroups(model, bones)
            : DecodeApexBodyGroups(model, ModelInput.Open(LocalPath(vgPath ?? Path.ChangeExtension(input, ".vg"))),
                bones);
        return bodies.SelectMany(body => body.Options).SelectMany(option => option.Corners);
    }

    private static StudioCollisionHull CreateCollisionProxyHull(ProxyPoint[] normals, double[] distances,
        ProxyPoint origin, double span, double margin, double clearance, bool snapToGrid, StudioBone[] bones,
        Matrix4x4 modelToBone)
    {
        double extent = span + margin + clearance;
        double tolerance = Math.Max(1e-10, extent * 1e-10);
        double[] supports = distances
            .Select((distance, i) => distance + margin + clearance * normals[i].BoxSupport()).ToArray();
        if (snapToGrid)
        {
            // Integer plane coefficients give intersection denominators of 1, 2, 3, or 4.
            // Rounding world-space supports outward on this grid keeps the output vertices coplanar in float.
            float magnitude =
                (float)(Math.Max(Math.Abs(origin.X), Math.Max(Math.Abs(origin.Y), Math.Abs(origin.Z))) + extent);
            if (!float.IsFinite(magnitude))
                throw new FormatException("The collision hull exceeds the supported coordinate range.");
            double spacing = 12.0 * Math.Max(float.BitIncrement(magnitude) - magnitude, 1e-10);
            for (int i = 0; i < normals.Length; i++)
            {
                double offset = normals[i].Dot(origin);
                double scale = normals[i].BoxSupport();
                supports[i] = Math.Ceiling((supports[i] + offset) * scale / spacing) * spacing / scale - offset;
            }
        }
        var vertices = new List<ProxyPoint>();

        // Every vertex is the intersection of at least three independent support planes.
        for (int a = 0; a < normals.Length - 2; a++)
        for (int b = a + 1; b < normals.Length - 1; b++)
        for (int c = b + 1; c < normals.Length; c++)
        {
            ProxyPoint bc = normals[b].Cross(normals[c]);
            double determinant = normals[a].Dot(bc);
            if (Math.Abs(determinant) < 1e-10)
                continue;
            ProxyPoint point = (bc * supports[a] + normals[c].Cross(normals[a]) * supports[b]
                + normals[a].Cross(normals[b]) * supports[c]) * (1 / determinant);
            if (Enumerable.Range(0, normals.Length).Any(i => normals[i].Dot(point) > supports[i] + tolerance))
                continue;
            if (vertices.Any(other => (other - point).Dot(other - point) <= tolerance * tolerance))
                continue;
            vertices.Add(point);
        }
        if (vertices.Count < 4)
            throw new FormatException("The render geometry needs a positive-volume collision hull.");

        Vector3[] modelPoints = vertices.Select(point => (point + origin).ToVector3()).ToArray();
        foreach (Vector3 point in modelPoints)
            CheckCollisionVertex(point);
        Vector3[] tfPoints = modelPoints.Select(point => TfIvpPoint(Vector3.Transform(point, modelToBone))).ToArray();
        float modelTolerance = ProxyPlaneTolerance(modelPoints, 1e-5f);
        float tfTolerance = ProxyPlaneTolerance(tfPoints, 1e-6f);
        var triangles = new List<int>();
        for (int plane = 0; plane < normals.Length; plane++)
        {
            ProxyPoint normal = normals[plane];
            int[] boundary = Enumerable.Range(0, vertices.Count)
                .Where(index => Math.Abs(normal.Dot(vertices[index]) - supports[plane]) <= tolerance).ToArray();
            if (boundary.Length < 3)
                continue;

            ProxyPoint center = boundary.Aggregate(default(ProxyPoint), (sum, index) => sum + vertices[index])
                * (1.0 / boundary.Length);
            ProxyPoint axis = Math.Abs(normal.Z) < 0.9 ? new(0, 0, 1) : new(0, 1, 0);
            ProxyPoint horizontal = axis.Cross(normal).Unit();
            ProxyPoint vertical = normal.Cross(horizontal);
            boundary = boundary.OrderBy(index => Math.Atan2(vertical.Dot(vertices[index] - center),
                horizontal.Dot(vertices[index] - center))).ToArray();

            // Select a fan whose triangles best preserve the supporting face after native float conversion.
            int start = 0;
            double bestArea = 0;
            float bestError = float.PositiveInfinity;
            for (int i = 0; i < boundary.Length; i++)
            {
                ProxyPoint anchor = vertices[boundary[i]];
                double smallest = double.PositiveInfinity;
                float error = 0;
                for (int j = 1; j < boundary.Length - 1; j++)
                {
                    int b = boundary[(i + j) % boundary.Length];
                    int c = boundary[(i + j + 1) % boundary.Length];
                    ProxyPoint next = vertices[b] - anchor;
                    ProxyPoint last = vertices[c] - anchor;
                    smallest = Math.Min(smallest, normal.Dot(next.Cross(last)));
                    float modelError = ProxyTriangleError(modelPoints, boundary[i], b, c, modelTolerance);
                    float tfError = ProxyTriangleError(tfPoints, boundary[i], b, c, tfTolerance);
                    error = Math.Max(error, Math.Max(modelError, tfError));
                }
                if (smallest > tolerance * tolerance
                    && (error < bestError || (error == bestError && smallest > bestArea)))
                    (start, bestArea, bestError) = (i, smallest, error);
            }
            if (bestArea <= tolerance * tolerance)
                continue;
            for (int i = 1; i < boundary.Length - 1; i++)
            {
                triangles.Add(boundary[start]);
                triangles.Add(boundary[(start + i) % boundary.Length]);
                triangles.Add(boundary[(start + i + 1) % boundary.Length]);
            }
        }

        var hull = new StudioCollisionHull(modelPoints, triangles.ToArray());
        // Validate the final single-precision geometry using the same rules as native emission.
        BuildApexCollisionShape(hull);
        using var buffer = new TfBuffer();
        TfWriteCollisionSolid(buffer, [hull], bones, articulated: false);
        return hull;
    }

    private static float ProxyPlaneTolerance(Vector3[] vertices, float minimum)
    {
        Vector3 min = vertices[0], max = min;
        foreach (Vector3 vertex in vertices)
        {
            min = Vector3.Min(min, vertex);
            max = Vector3.Max(max, vertex);
        }
        return MathF.Max(minimum, (max - min).Length() * 1e-6f);
    }

    private static float ProxyTriangleError(Vector3[] vertices, int a, int b, int c, float tolerance)
    {
        Vector3 origin = vertices[a];
        Vector3 normal = Vector3.Cross(vertices[b] - origin, vertices[c] - origin);
        float length = normal.Length();
        if (length == 0)
            return float.PositiveInfinity;
        normal /= length;
        float error = 0;
        foreach (Vector3 vertex in vertices)
            error = MathF.Max(error, Vector3.Dot(normal, vertex - origin));
        return error / tolerance;
    }
}
