using System.Globalization;
using System.Text;

// The text layer of a QC: comments, variables, conditions, macros, folders, and braces. Every command reaches its
// parser in the same shape, so no command needs its own rule about where a block may open or how large it may be.
static partial class StudioCompiler
{
    /// <summary>One command. Rows holds the source line of each field, for options that end with their line.</summary>
    private sealed record QcLine(string[] Fields, string Path, int[] Rows)
    {
        public QcLine(string[] fields, string path) : this(fields, path, new int[fields.Length]) { }
    }

    private sealed class QcScope
    {
        public readonly Dictionary<string, string> Variables = new(StringComparer.OrdinalIgnoreCase);
        public readonly Dictionary<string, QcMacro> Macros = new(StringComparer.OrdinalIgnoreCase);
        public readonly HashSet<string> Files = new(StringComparer.OrdinalIgnoreCase);
        public readonly HashSet<string> ActiveMacros = new(StringComparer.OrdinalIgnoreCase);
    }

    private sealed record QcMacro(string[] Parameters, string[] Body);

    // Folders a QC may name its sources from, besides the folder of the file that holds the command.
    private static readonly List<string> SourceFolders = [];

    private static readonly HashSet<string> Notes = new(StringComparer.Ordinal);

    /// <summary>Reports something the output does not carry. Each distinct message prints once.</summary>
    private static void Note(string message)
    {
        lock (Notes)
            if (Notes.Add(message))
                Console.Error.WriteLine($"Warning: {message}");
    }

    private static string[] ReadQcText(string path)
    {
        // Block comments may span lines. Quoted text keeps its slashes.
        var lines = new List<string>();
        bool comment = false;
        foreach (string source in ReadText(path))
        {
            if (!comment && !source.Contains("/*", StringComparison.Ordinal))
            {
                lines.Add(source);
                continue;
            }
            var kept = new StringBuilder();
            bool quoted = false;
            for (int i = 0; i < source.Length; i++)
            {
                bool pair = i + 1 < source.Length;
                if (comment)
                {
                    if (pair && source[i] == '*' && source[i + 1] == '/')
                    {
                        comment = false;
                        kept.Append(' ');
                        i++;
                    }
                    continue;
                }
                if (!quoted && pair && source[i] == '/' && source[i + 1] == '/')
                    break;
                if (!quoted && pair && source[i] == '/' && source[i + 1] == '*')
                {
                    comment = true;
                    i++;
                    continue;
                }
                if (source[i] == '"')
                    quoted = !quoted;
                kept.Append(source[i]);
            }
            lines.Add(kept.ToString());
        }
        return lines.ToArray();
    }

    private static IEnumerable<QcLine> ReadQcLines(string path, QcScope scope)
    {
        path = LocalPath(path);
        if (!scope.Files.Add(path))
            throw new FormatException($"{path} includes itself.");
        try
        {
            foreach (var line in ReadQcStatements(path, ReadQcText(path), 1, scope))
                yield return line;
        }
        finally
        {
            scope.Files.Remove(path);
        }
    }

    private static string ExpandQcVariables(string text, Dictionary<string, string> variables)
    {
        if (variables.Count == 0 || !text.Contains('$'))
            return text;
        var result = new StringBuilder();
        for (int i = 0; i < text.Length;)
        {
            int close = text[i] == '$' ? text.IndexOf('$', i + 1) : -1;
            if (close > i + 1 && variables.TryGetValue(text[(i + 1)..close], out string? value))
            {
                result.Append(value);
                i = close + 1;
            }
            else
            {
                result.Append(text[i++]);
            }
        }
        return result.ToString();
    }

    private static IEnumerable<QcLine> ReadQcStatements(string path, string[] source, int firstRow, QcScope scope)
    {
        string folder = Path.GetDirectoryName(path)!;
        var folders = new Stack<string>();
        // Each open condition: whether its branch is read, and whether the text around it is read.
        var conditions = new Stack<(bool Active, bool Outer)>();
        var pending = new Queue<(string[] Fields, int Row)>();
        int next = 0;

        bool Read(out string[] fields, out int row)
        {
            while (pending.Count == 0)
            {
                if (next >= source.Length)
                {
                    fields = [];
                    row = 0;
                    return false;
                }
                int at = next++;
                string text = source[at];
                string start = text.TrimStart();
                if (start.StartsWith("$definemacro", StringComparison.OrdinalIgnoreCase))
                {
                    // A macro keeps its text until it is used. A line ending in \\ continues it.
                    var body = new List<string>();
                    string head = text;
                    for (string line = text; line.TrimEnd().EndsWith(@"\\", StringComparison.Ordinal)
                        && next < source.Length;)
                    {
                        line = source[next++];
                        body.Add(line.TrimEnd().EndsWith(@"\\", StringComparison.Ordinal)
                            ? line.TrimEnd()[..^2] : line);
                    }
                    string[] words = Tokenize(head.TrimEnd().EndsWith(@"\\", StringComparison.Ordinal)
                        ? head.TrimEnd()[..^2] : head);
                    if (words.Length < 2)
                        throw new FormatException($"{path}({firstRow + at}): $definemacro needs a name.");
                    if (conditions.All(one => one.Active))
                        scope.Macros[words[1].TrimStart('$')] = new QcMacro(words[2..], body.ToArray());
                    continue;
                }
                string[] tokens = Tokenize(text);
                if (tokens.Length != 0)
                    pending.Enqueue((tokens.Select(token => ExpandQcVariables(token, scope.Variables)).ToArray(),
                        firstRow + at));
            }
            (fields, row) = pending.Dequeue();
            return true;
        }

        while (Read(out string[] fields, out int row))
        {
            string command = fields[0].ToLowerInvariant();
            string Argument() => fields.Length > 1 ? fields[1]
                : throw new FormatException($"{path}({row}): {fields[0]} needs a value.");
            switch (command)
            {
                case "$ifdef" or "$ifndef":
                    bool outer = conditions.All(one => one.Active);
                    conditions.Push((outer && scope.Variables.ContainsKey(Argument().Trim('$')) == (command == "$ifdef"),
                        outer));
                    continue;
                case "$else" when conditions.Count != 0:
                    var open = conditions.Pop();
                    conditions.Push((open.Outer && !open.Active, open.Outer));
                    continue;
                case "$endif" when conditions.Count != 0:
                    conditions.Pop();
                    continue;
            }
            if (conditions.Any(one => !one.Active))
                continue;
            string location = Path.Combine(folder, Path.GetFileName(path));
            switch (command)
            {
                case "$definevariable" or "$redefinevariable" when fields.Length >= 3:
                    scope.Variables[fields[1].Trim('$')] = fields[2];
                    continue;
                case "$undefinevariable" when fields.Length >= 2:
                    scope.Variables.Remove(fields[1].Trim('$'));
                    continue;
                case "$pushd":
                    folders.Push(folder);
                    folder = LocalPath(Path.GetFullPath(Argument(), folder));
                    continue;
                case "$popd":
                    if (folders.Count != 0)
                        folder = folders.Pop();
                    continue;
                case "$cd":
                    folder = LocalPath(Path.GetFullPath(Argument(), folder));
                    continue;
                case "$addsearchdir":
                    SourceFolders.Add(LocalPath(Path.GetFullPath(Argument(), folder)));
                    continue;
                case "$include" when fields.Length == 2:
                case "$append" when fields.Length == 2
                    && Path.GetExtension(fields[1]).Equals(".qci", StringComparison.OrdinalIgnoreCase):
                    string include = FindSource(location, fields[1], [""]);
                    foreach (var line in ReadQcLines(include, scope))
                        yield return line;
                    continue;
            }
            if (command.StartsWith('$') && scope.Macros.TryGetValue(command[1..], out var macro))
            {
                if (!scope.ActiveMacros.Add(command))
                    throw new FormatException($"{path}({row}): macro {fields[0]} uses itself.");
                var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                for (int i = 0; i < macro.Parameters.Length; i++)
                    values[macro.Parameters[i].Trim('$')] = i + 1 < fields.Length ? fields[i + 1]
                        : throw new FormatException($"{path}({row}): {fields[0]} needs a value for "
                            + $"{macro.Parameters[i]}.");
                string[] body = macro.Body.Select(line => ExpandQcVariables(line, values)).ToArray();
                foreach (var line in ReadQcStatements(location, body, row, scope))
                    yield return line;
                scope.ActiveMacros.Remove(command);
                continue;
            }

            // A block belongs to the command before it, on the same line or on a later one.
            var words = new List<string>();
            var rows = new List<int>();
            int depth = 0;
            bool closed = false;
            string[] part = fields;
            int partRow = row;
            while (true)
            {
                int used = part.Length;
                for (int i = 0; i < part.Length; i++)
                {
                    if (depth == 0 && closed && part[i].StartsWith('$'))
                    {
                        used = i;
                        break;
                    }
                    if (part[i] == OpenBrace)
                        depth++;
                    else if (part[i] == CloseBrace)
                    {
                        if (--depth < 0)
                            throw new FormatException($"{path}({partRow}): this closing brace has no block.");
                        closed |= depth == 0;
                    }
                    words.Add(part[i]);
                    rows.Add(partRow);
                }
                if (used < part.Length)
                {
                    var rest = pending.ToArray();
                    pending.Clear();
                    pending.Enqueue((part[used..], partRow));
                    foreach (var item in rest)
                        pending.Enqueue(item);
                    break;
                }
                if (!Read(out part, out partRow))
                {
                    if (depth != 0)
                        throw new FormatException($"{path}({row}): the {fields[0]} block is never closed.");
                    break;
                }
                if (depth == 0 && part[0] != OpenBrace)
                {
                    var rest = pending.ToArray();
                    pending.Clear();
                    pending.Enqueue((part, partRow));
                    foreach (var item in rest)
                        pending.Enqueue(item);
                    break;
                }
            }
            // The outer braces only mark where the options are, except those of a keyvalues option.
            depth = 0;
            bool ownBlock = false;
            var keptWords = new List<string>(words.Count);
            var keptRows = new List<int>(words.Count);
            for (int i = 0; i < words.Count; i++)
            {
                bool marker = words[i] == OpenBrace ? depth++ == 0 : words[i] == CloseBrace && --depth == 0;
                if (marker && words[i] == OpenBrace)
                    ownBlock = i > 1 && words[i - 1].Equals("keyvalues", StringComparison.OrdinalIgnoreCase);
                if (marker && !ownBlock)
                    continue;
                keptWords.Add(words[i]);
                keptRows.Add(rows[i]);
            }
            if (keptWords.Count != 0)
                yield return new QcLine(keptWords.ToArray(), location, keptRows.ToArray());
        }
        if (conditions.Count != 0)
            throw new FormatException($"{path}: a condition has no $endif.");
    }

    /// <summary>Finds a file named by a QC, beside the command first and then in the folders the QC gives.</summary>
    private static string FindSource(string qc, string reference, string[] endings)
    {
        reference = reference.Trim();
        string? first = null;
        foreach (string folder in SourceFolders.Prepend(Path.GetDirectoryName(qc)!))
            foreach (string ending in endings)
            {
                string candidate = LocalPath(Path.GetFullPath(reference + ending, folder));
                if (File.Exists(candidate))
                    return candidate;
                first ??= candidate;
            }
        // Exporters and moved folders leave the file beside the QC, or below one of its folders, under a shorter path.
        string[] parts = reference.Replace('\\', '/').Split('/', StringSplitOptions.RemoveEmptyEntries);
        for (int skip = 1; skip < parts.Length; skip++)
            foreach (string folder in SourceFolders.Prepend(Path.GetDirectoryName(qc)!))
                foreach (string ending in endings)
                {
                    string candidate = LocalPath(Path.GetFullPath(string.Join('/', parts[skip..]) + ending, folder));
                    if (!File.Exists(candidate))
                        continue;
                    Note("some files are not at the path the QC states. The ones of the same name near the QC are used.");
                    return candidate;
                }
        return first!;
    }

    private static string ResolveSmd(string qc, string reference) =>
        FindSource(qc, reference, IsModelSource(reference) ? [""] : [".smd", ".dmx"]);
}
