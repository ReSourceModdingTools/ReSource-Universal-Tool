using System.Globalization;
using System.Text;

/// <summary>The surfaces of a Season 3 game: scripts/surfaceproperties_manifest.txt and the files it names.</summary>
static partial class StudioCompiler
{
    // Season 3 takes a higher surface number for number 0.
    private const int SurfaceNumbers = 128;

    private sealed record SurfaceRow(string Name, int Id);

    /// <summary>
    /// Gives the surfaces of the collision that have a name their number in the list. A name is the same in every
    /// game, a number is not.
    /// </summary>
    private static StudioApexBvh ResolveSurfaces(StudioApexBvh tree, string? list)
    {
        StudioApexBvhSurface[] rows = tree.Native?.Surfaces
            ?? [new StudioApexBvhSurface(tree.SurfaceFlags, checked((byte)tree.Surface), 0, tree.SurfaceName)];
        if (rows.Any(row => row?.Name is null))
            throw new FormatException("Invalid authored Apex BVH surface metadata.");
        if (list is null)
        {
            string[] kept = rows.Where(row => row.Name.Length != 0
                    && !(row.Id == 0 && row.Name.Equals("default", StringComparison.OrdinalIgnoreCase)))
                .Select(row => $"{row.Name} {row.Id}").Distinct().ToArray();
            if (kept.Length != 0)
                Console.WriteLine("The surface list of Season 3 is not known, so surfaces keep the number in the "
                    + $"file: {string.Join(", ", kept)}. Select it with --surface-list.");
            return tree;
        }
        var known = ReadSurfaceList(LocalPath(list));
        var first = known.Values.FirstOrDefault(row => row.Id == 0) ?? new SurfaceRow("default", 0);
        var told = new HashSet<string>();
        var resolved = rows.Select(row =>
        {
            if (row.Name.Length == 0)
            {
                if (known.Values.All(item => item.Id != row.Id))
                    Tell($"Surface number {row.Id} is not in the list of Season 3 and has no name. It stays as it is.");
                return row;
            }
            if (known.TryGetValue(row.Name, out var found))
            {
                if (row.Id != 0 && row.Id != found.Id)
                    Tell($"Surface {row.Name} is number {found.Id} in Season 3. The file has {row.Id}.");
                return row with { Id = (byte)found.Id, Bases = null };
            }
            // The surfaces it is made from come from the game that has it, the nearest one first.
            var used = (row.Bases ?? []).Select(name => name is null ? null : known.GetValueOrDefault(name))
                .FirstOrDefault(item => item is not null);
            Tell($"Season 3 has no surface {row.Name}. "
                + (used is null ? $"{first.Name} is used." : $"{used.Name}, which it is based on, is used."));
            used ??= first;
            return row with { Id = (byte)used.Id, Name = used.Name, Bases = null };
        }).ToArray();
        return tree.Native is { } native ? tree with { Native = native with { Surfaces = resolved } }
            : tree with { Surface = resolved[0].Id, SurfaceName = resolved[0].Name };

        void Tell(string text)
        {
            if (told.Add(text))
                Console.WriteLine(text);
        }
    }

    private static Dictionary<string, SurfaceRow> ReadSurfaceList(string manifest)
    {
        string root = Path.GetDirectoryName(Path.GetDirectoryName(manifest))
            ?? throw new FormatException($"The surface list is not in the scripts folder of a game: {manifest}");
        var known = new Dictionary<string, SurfaceRow>(StringComparer.OrdinalIgnoreCase);
        var rows = ReadRson(manifest);
        if (rows is [{ Rows: { } inner }])
            rows = inner;
        foreach (var file in rows)
        {
            if (!file.Key.Equals("file", StringComparison.OrdinalIgnoreCase) || file.Value is null)
                throw new FormatException($"Not a surface list: {manifest}");
            string path = Path.GetFullPath(file.Value, root);
            if (!path.StartsWith(Path.TrimEndingDirectorySeparator(root) + Path.DirectorySeparatorChar,
                    StringComparison.OrdinalIgnoreCase))
                throw new FormatException($"The surface list names a file outside of its game: {file.Value}");
            foreach (var surface in ReadRson(path))
            {
                string? text = surface.Rows?.FirstOrDefault(row =>
                    row.Key.Equals("id", StringComparison.OrdinalIgnoreCase))?.Value;
                if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out double id)
                    || id < 0 || id > byte.MaxValue || id != Math.Floor(id))
                    throw new FormatException(
                        $"Surface {surface.Key} in {path} has no number. This is not the list of a Season 3 game.");
                known[surface.Key] = new SurfaceRow(surface.Key, id < SurfaceNumbers ? (int)id : 0);
            }
        }
        if (known.Count == 0)
            throw new FormatException($"The surface list has no surfaces: {manifest}");
        return known;
    }

    private sealed record RsonRow(string Key, string? Value, List<RsonRow>? Rows);

    /// <summary>Keys with a text or a block, as Respawn writes them: the colon, the comma and quotes are optional.</summary>
    private static List<RsonRow> ReadRson(string path)
    {
        var tokens = new List<(string Text, bool Quoted)>();
        string text = string.Join('\n', ReadText(path));
        for (int i = 0; i < text.Length;)
        {
            char c = text[i];
            if (char.IsWhiteSpace(c) || c is ':' or ',')
                i++;
            else if (StartsAt("//", i))
                i = End("\n", i);
            else if (StartsAt("/*", i))
                i = End("*/", i + 2);
            else if (c is '{' or '}')
            {
                tokens.Add((c.ToString(), false));
                i++;
            }
            else if (c == '"')
            {
                var value = new StringBuilder();
                for (i++; ; i++)
                {
                    if (i >= text.Length)
                        throw new FormatException($"A quoted text has no end: {path}");
                    if (text[i] == '"')
                        break;
                    if (text[i] == '\\' && i + 1 < text.Length)
                        i++;
                    value.Append(text[i]);
                }
                i++;
                tokens.Add((value.ToString(), true));
            }
            else
            {
                int start = i;
                while (i < text.Length && !char.IsWhiteSpace(text[i]) && !"{}:,\"".Contains(text[i])
                    && !StartsAt("//", i) && !StartsAt("/*", i))
                    i++;
                tokens.Add((text[start..i], false));
            }
        }

        var root = new List<RsonRow>();
        var open = new Stack<List<RsonRow>>([root]);
        for (int i = 0; i < tokens.Count; i++)
        {
            if (tokens[i] == ("}", false))
            {
                open.Pop();
                if (open.Count == 0)
                    throw new FormatException($"A block ends that did not start: {path}");
                continue;
            }
            if (tokens[i] == ("{", false) || i + 1 == tokens.Count || tokens[i + 1] == ("}", false))
                throw new FormatException($"A name or a value is missing near {tokens[i].Text}: {path}");
            string key = tokens[i++].Text;
            if (tokens[i] == ("{", false))
            {
                var rows = new List<RsonRow>();
                open.Peek().Add(new RsonRow(key, null, rows));
                open.Push(rows);
            }
            else
                open.Peek().Add(new RsonRow(key, tokens[i].Text, null));
        }
        if (open.Count != 1)
            throw new FormatException($"A block has no end: {path}");
        return root;

        bool StartsAt(string mark, int at) => string.CompareOrdinal(text, at, mark, 0, mark.Length) == 0;

        int End(string mark, int from)
        {
            int end = text.IndexOf(mark, from, StringComparison.Ordinal);
            return end < 0 ? text.Length : end + mark.Length;
        }
    }
}
