using System.Globalization;
using System.Text;

/// <summary>One block of the PHY property text that the compiler does not generate. Keys keep their order.</summary>
sealed record CollisionTextBlock(string Name, KeyValuePair<string, string>[] Fields);

/// <summary>Typed view of a break block. A null value means the key is absent and the engine default applies.</summary>
sealed record StudioBreakPiece(string? Model, bool Ragdoll, Vector3? Offset, string? PlacementBone,
    string? PlacementAttachment, float? FadeTime, float? FadeDistance, float? Health, float? Burst, int? Debris,
    int? MotionDisabled, string? Side);

static partial class StudioCompiler
{
    // Model and placement names are char[0x200] in the engine's break record, terminator included.
    private const int BreakNameBytes = 0x200;

    // Blocks the compiler writes from the collision mesh, joints and mass.
    private static bool IsGeneratedCollisionBlock(string name) => name.ToLowerInvariant()
        is "solid" or "editparams" or "ragdollconstraint" or "collisionrules" or "animatedfriction";

    private static List<CollisionTextBlock> ReadCollisionBlocks(IReadOnlyList<string> fields)
    {
        var blocks = new List<CollisionTextBlock>();
        for (int at = 0; at < fields.Count;)
        {
            string name = fields[at++];
            if (name is OpenBrace or CloseBrace || at == fields.Count || fields[at++] != OpenBrace)
                throw new FormatException("Malformed physics property block.");
            var values = new List<KeyValuePair<string, string>>();
            while (at < fields.Count && fields[at] != CloseBrace)
            {
                string key = fields[at++];
                if (key == OpenBrace || at == fields.Count || fields[at] is OpenBrace or CloseBrace)
                    throw new FormatException($"Malformed physics property entry in {name}.");
                values.Add(new(key, fields[at++]));
            }
            if (at++ >= fields.Count)
                throw new FormatException($"Unterminated physics property block {name}.");
            blocks.Add(new CollisionTextBlock(name, values.ToArray()));
        }
        return blocks;
    }

    /// <summary>Reads the tokens of a QC $collisiontext block, outer braces already removed.</summary>
    private static CollisionTextBlock[] ReadCollisionText(string[] fields, string source)
    {
        var blocks = ReadCollisionBlocks(fields);
        for (int i = 0; i < blocks.Count; i++)
        {
            var block = blocks[i];
            if (IsGeneratedCollisionBlock(block.Name))
            {
                if (!block.Name.Equals("animatedfriction", StringComparison.OrdinalIgnoreCase))
                    Note($"{source}: the {block.Name} block of $collisiontext is left out. "
                        + "$collisionmodel or $collisionjoints states it.");
                continue;
            }
            if (!block.Name.Equals("break", StringComparison.OrdinalIgnoreCase))
                continue;
            string label = $"{source}: break block {i + 1}";
            var piece = ReadBreakPiece(block, label);
            if (string.IsNullOrEmpty(piece.Model))
                Console.Error.WriteLine($"Warning: {label} names no model or ragdoll, so no piece is created.");
            if (piece.PlacementBone is not null && piece.PlacementAttachment is not null)
                Console.Error.WriteLine($"Warning: {label} has both placementbone and placementattachment. "
                    + "The engine keeps one placement name, the last one written.");
            if (piece.Side is not null && !piece.Side.Equals("server", StringComparison.OrdinalIgnoreCase)
                && !piece.Side.Equals("client", StringComparison.OrdinalIgnoreCase))
                Console.Error.WriteLine($"Warning: {label} has multiplayer_break {piece.Side}. "
                    + "The engine knows server and client.");
        }
        return blocks.ToArray();
    }

    private static StudioBreakPiece ReadBreakPiece(CollisionTextBlock block, string label)
    {
        // The engine applies keys in order, so the last value wins.
        string? Value(string key) =>
            block.Fields.LastOrDefault(pair => pair.Key.Equals(key, StringComparison.OrdinalIgnoreCase)).Value;
        string? Name(string key)
        {
            string? value = Value(key);
            if (value is not null && Encoding.UTF8.GetByteCount(value) >= BreakNameBytes)
                throw new FormatException($"{label}: {key} has {Encoding.UTF8.GetByteCount(value)} bytes. "
                    + $"The engine record holds {BreakNameBytes - 1}.");
            return value;
        }
        float? Real(string key) => Value(key) is { } value ? Number(value) : null;
        int? Whole(string key) => Value(key) is { } value ? ReadIntField(value, key) : null;

        string? model = Name("model"), ragdoll = Name("ragdoll");
        bool isRagdoll = ragdoll is not null && block.Fields.Last(pair =>
            pair.Key.Equals("model", StringComparison.OrdinalIgnoreCase)
            || pair.Key.Equals("ragdoll", StringComparison.OrdinalIgnoreCase))
            .Key.Equals("ragdoll", StringComparison.OrdinalIgnoreCase);
        Vector3? offset = null;
        if (Value("offset") is { } text)
        {
            var parts = text.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length != 3)
                throw new FormatException($"{label}: offset needs 3 numbers, found \"{text}\".");
            offset = new Vector3(Number(parts[0]), Number(parts[1]), Number(parts[2]));
        }
        return new StudioBreakPiece(isRagdoll ? ragdoll : model, isRagdoll, offset, Name("placementbone"),
            Name("placementattachment"), Real("fadetime"), Real("fadedist"), Real("health"), Real("burst"),
            Whole("debris"), Whole("motiondisabled"), Value("multiplayer_break"));
    }

    /// <summary>Applies the compiler's own output route to a piece model written for the other format.</summary>
    private static string BreakModelRoute(string path, bool apex)
    {
        string route = path.Replace('\\', '/');
        string from = apex ? ".mdl" : ".rmdl";
        if (!route.EndsWith(from, StringComparison.OrdinalIgnoreCase))
            return path;
        string fromRoot = apex ? "models/" : "mdl/";
        string stem = route[..^from.Length];
        if (stem.StartsWith(fromRoot, StringComparison.OrdinalIgnoreCase))
            stem = stem[fromRoot.Length..];
        string toRoot = apex ? "mdl/" : "models/";
        if (!stem.StartsWith(toRoot, StringComparison.OrdinalIgnoreCase))
            stem = toRoot + stem;
        return stem + (apex ? ".rmdl" : ".mdl");
    }

    /// <summary>The preserved blocks as PHY text, or an empty string when there are none.</summary>
    private static string WriteCollisionText(CollisionTextBlock[]? blocks, bool apex)
    {
        var text = new StringBuilder();
        foreach (var block in blocks ?? [])
        {
            bool isBreak = block.Name.Equals("break", StringComparison.OrdinalIgnoreCase);
            AppendCollisionBlock(text, isBreak ? block with
            {
                Fields = block.Fields.Select(pair => pair.Key.ToLowerInvariant() is "model" or "ragdoll"
                    ? new KeyValuePair<string, string>(pair.Key, BreakModelRoute(pair.Value, apex)) : pair).ToArray()
            } : block, "");
            if (isBreak)
                foreach (var pair in block.Fields.Where(pair => pair.Key.ToLowerInvariant() is "model" or "ragdoll"))
                {
                    string route = BreakModelRoute(pair.Value, apex);
                    if (Encoding.UTF8.GetByteCount(route) >= BreakNameBytes)
                        throw new FormatException($"Break piece model {route} does not fit the engine's "
                            + $"{BreakNameBytes - 1} bytes.");
                }
        }
        return text.ToString();
    }

    private static string CollisionTextQc(StudioCollision collision)
    {
        if (collision.TextBlocks is not { Length: > 0 } blocks)
            return "";
        var text = new StringBuilder("$collisiontext {\n");
        foreach (var block in blocks)
            AppendCollisionBlock(text, block, "  ");
        return text.Append("}\n").ToString();
    }

    private static void AppendCollisionBlock(StringBuilder text, CollisionTextBlock block, string indent)
    {
        static string Quoted(string value) => value.Any(ch => ch == '"' || char.IsControl(ch))
            ? throw new FormatException($"Physics property text cannot be quoted: {value}") : $"\"{value}\"";
        // A plain word stays plain, like the generated blocks; anything else needs quotes to stay one token.
        bool plain = block.Name.Length > 0 && block.Name.All(ch => char.IsAsciiLetterOrDigit(ch) || ch is '_' or '$');
        text.Append(indent).Append(plain ? block.Name : Quoted(block.Name)).Append(" {\n");
        foreach (var (key, value) in block.Fields)
            text.Append(indent).Append(Quoted(key)).Append(' ').Append(Quoted(value)).Append('\n');
        text.Append(indent).Append("}\n");
    }
}
