using System.Buffers.Binary;
using System.Globalization;
using System.Text;

internal static class DataTable
{
    private const int LegacyHeaderSize = 32;
    private const int ModernHeaderSize = 40;
    private const int ColumnSize = 16;
    private const int MaximumColumns = 65_536;
    private const int MaximumCells = 4 * 1024 * 1024;
    private const int MaximumString = 1024 * 1024;
    private const int MaximumCsvBytes = 64 * 1024 * 1024;
    private const uint Cpu = 1;
    private static readonly UTF8Encoding Utf8 = new(false, true);

    private enum CellType : uint { Bool, Int, Float, Vector, String, Asset, AssetNoPrecache }

    private sealed record Column(string Name, CellType Type, int RowOffset);

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        if (!input.Path.EndsWith(".rpak", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("A datatable manifest entry needs its logical .rpak path.");

        var source = Path.ChangeExtension(input.Path, ".csv");
        var csv = new CsvReader(ReadCsv(input.Resolve(source)));
        var headings = csv.ReadRecord(MaximumColumns);
        var current = csv.ReadRecord(headings.Count);
        var records = new List<IReadOnlyList<string>>();
        var assetReferences = new List<ulong>();

        while (!csv.AtEnd)
        {
            RequireWidth(current, headings.Count, records.Count + 2);
            if ((long)(records.Count + 1) * headings.Count > MaximumCells)
                throw new InvalidDataException($"Datatable exceeds the {MaximumCells:N0}-cell limit.");
            records.Add(current);
            current = csv.ReadRecord(headings.Count);
        }
        RequireWidth(current, headings.Count, records.Count + 2);

        int stride = 0;
        var columns = new Column[headings.Count];
        using var strings = new MemoryStream();
        var nameOffsets = new uint[headings.Count];
        for (int col = 0; col < columns.Length; ++col)
        {
            CellType type = ParseType(current[col], col + 1);
            columns[col] = new Column(headings[col], type, stride);
            nameOffsets[col] = AppendString(strings, headings[col]);
            stride = checked(stride + CellWidth(type));
        }

        var rows = new byte[checked(stride * records.Count)];
        var textCells = new List<(uint Offset, uint Text)>();
        for (int row = 0; row < records.Count; ++row)
            for (int col = 0; col < columns.Length; ++col)
            {
                Column column = columns[col];
                int offset = row * stride + column.RowOffset;
                string text = records[row][col];
                if (column.Type < CellType.String)
                {
                    if (!WriteNumber(rows.AsSpan(offset), column.Type, text))
                        throw new InvalidDataException($"CSV record {row + 2}, column {col + 1} ('{column.Name}') has an invalid {current[col]} value.");
                    continue;
                }

                textCells.Add(((uint)offset, AppendString(strings, text)));
                if (column.Type == CellType.Asset && text.Length != 0)
                {
                    if (assetReferences.Count == ushort.MaxValue)
                        throw new InvalidDataException("Datatable exceeds the RPak per-asset precache reference limit.");
                    assetReferences.Add(AssetGuid.Hash(text));
                }
            }

        bool legacy = input.Version == 7;
        var header = new byte[legacy ? LegacyHeaderSize : ModernHeaderSize];
        Write32(header, 0, (uint)columns.Length);
        Write32(header, 4, (uint)records.Count);
        Write32(header, legacy ? 24 : 32, (uint)stride);

        int precacheOffset = columns.Length * ColumnSize;
        var descriptors = new byte[precacheOffset + assetReferences.Count * 8];
        for (int col = 0; col < columns.Length; ++col)
        {
            Write32(descriptors, col * ColumnSize + 8, (uint)columns[col].Type);
            Write32(descriptors, col * ColumnSize + 12, (uint)columns[col].RowOffset);
        }

        ushort headerPage = builder.AddPage(header);
        ushort columnPage = builder.AddPage(descriptors, Cpu);
        ushort stringPage = builder.AddPage(strings.ToArray(), Cpu, 1);
        builder.Relocate(new(headerPage, 8), new(columnPage, 0));
        for (int col = 0; col < columns.Length; ++col)
            builder.Relocate(new(columnPage, (uint)col * ColumnSize), new(stringPage, nameOffsets[col]));
        for (int index = 0; index < assetReferences.Count; ++index)
            builder.Reference(new(columnPage, (uint)precacheOffset + (uint)index * 8), assetReferences[index]);

        PakPtr? rowStart = null;
        if (rows.Length > 0)
        {
            ushort rowPage = builder.AddPage(rows, Cpu);
            rowStart = new(rowPage, 0);
            builder.Relocate(new(headerPage, 16), rowStart.Value);
            foreach (var (offset, text) in textCells)
                builder.Relocate(new(rowPage, offset), new(stringPage, text));
        }
        builder.AddAsset(input.Guid, input.Type, legacy ? 0u : 1u, new(headerPage, 0), (uint)header.Length, cpu: rowStart);
    }

    private static string ReadCsv(string path)
    {
        using var stream = File.OpenRead(path);
        if (stream.Length > MaximumCsvBytes)
            throw new InvalidDataException($"Datatable CSV exceeds {MaximumCsvBytes:N0} bytes.");
        var data = new byte[checked((int)stream.Length)];
        stream.ReadExactly(data);
        ReadOnlySpan<byte> bom = [0xef, 0xbb, 0xbf];
        string text = Utf8.GetString(data.AsSpan().StartsWith(bom) ? data.AsSpan(3) : data);
        if (text.Contains('\0'))
            throw new InvalidDataException("Datatable CSV cannot contain NUL.");
        return text;
    }

    private static void RequireWidth(IReadOnlyCollection<string> record, int columns, int line)
    {
        if (record.Count != columns)
            throw new InvalidDataException($"CSV record {line} has {record.Count} columns, expected {columns}.");
    }

    private static CellType ParseType(string value, int column) => value.Trim().ToLowerInvariant() switch
    {
        "bool" => CellType.Bool,
        "int" => CellType.Int,
        "float" => CellType.Float,
        "vector" => CellType.Vector,
        "string" => CellType.String,
        "asset" => CellType.Asset,
        "asset_noprecache" => CellType.AssetNoPrecache,
        _ => throw new InvalidDataException($"Unknown datatable type '{value}' for column {column}.")
    };

    private static int CellWidth(CellType type) => type switch
    {
        CellType.Vector => 12,
        CellType.String or CellType.Asset or CellType.AssetNoPrecache => 8,
        _ => 4
    };

    private static bool WriteNumber(Span<byte> destination, CellType type, string text)
    {
        var value = text.AsSpan().Trim();
        switch (type)
        {
            case CellType.Bool:
                if (value.SequenceEqual("0") || value.Equals("false", StringComparison.OrdinalIgnoreCase))
                    return true;
                if (!value.SequenceEqual("1") && !value.Equals("true", StringComparison.OrdinalIgnoreCase))
                    return false;
                BinaryPrimitives.WriteUInt32LittleEndian(destination, 1);
                return true;
            case CellType.Int:
                if (!int.TryParse(value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out int integer))
                    return false;
                BinaryPrimitives.WriteInt32LittleEndian(destination, integer);
                return true;
            case CellType.Float:
                return WriteFloat(destination, value);
            case CellType.Vector:
                if (value.Length < 2 || value[0] != '<' || value[^1] != '>')
                    return false;
                var axisText = value[1..^1];
                Span<Range> parts = stackalloc Range[4];
                if (axisText.Split(parts, ',', StringSplitOptions.TrimEntries) != 3)
                    return false;
                for (int axis = 0; axis < 3; ++axis)
                    if (!WriteFloat(destination[(axis * 4)..], axisText[parts[axis]]))
                        return false;
                return true;
            default:
                throw new InvalidOperationException("Text cell sent to the number encoder.");
        }
    }

    private static bool WriteFloat(Span<byte> destination, ReadOnlySpan<char> text)
    {
        if (!float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out float value) || !float.IsFinite(value))
            return false;
        BinaryPrimitives.WriteSingleLittleEndian(destination, value);
        return true;
    }

    private static uint AppendString(MemoryStream output, string text)
    {
        byte[] bytes = Utf8.GetBytes(text);
        if (bytes.Length >= MaximumString)
            throw new InvalidDataException("Datatable text cell exceeds the 1 MiB native string limit.");
        if (output.Length + bytes.Length + 1 > MaximumCsvBytes)
            throw new InvalidDataException("Datatable string data exceeds 64 MiB.");
        uint at = (uint)output.Position;
        output.Write(bytes);
        output.WriteByte(0);
        return at;
    }

    private static void Write32(byte[] buffer, int offset, uint value) =>
        BinaryPrimitives.WriteUInt32LittleEndian(buffer.AsSpan(offset), value);

    internal sealed class CsvReader(string text)
    {
        private int position;
        private int record;
        internal bool AtEnd => position == text.Length;

        internal IReadOnlyList<string> ReadRecord(int maximumFields)
        {
            if (AtEnd)
                throw new InvalidDataException("The CSV ends before its required rows; a datatable needs a header and a final row declaring the column types.");
            record++;
            var fields = new List<string>();
            while (true)
            {
                if (fields.Count == maximumFields)
                    throw new InvalidDataException($"CSV record {record} exceeds {maximumFields} columns.");
                fields.Add(!AtEnd && text[position] == '"' ? ReadQuoted() : ReadPlain());
                if (AtEnd)
                    return fields;
                var delimiter = text[position++];
                if (delimiter == ',')
                    continue;
                if (delimiter == '\n')
                    return fields;
                if (delimiter == '\r')
                {
                    if (!AtEnd && text[position] == '\n')
                        position++;
                    return fields;
                }
                throw new InvalidDataException($"CSV record {record} has unexpected text after a closing quote.");
            }
        }

        private string ReadPlain()
        {
            int begin = position;
            while (!AtEnd && text[position] is not (',' or '\r' or '\n'))
            {
                if (text[position] == '"')
                    throw new InvalidDataException($"CSV record {record} contains an unescaped quote.");
                position++;
            }
            return text[begin..position];
        }

        private string ReadQuoted()
        {
            position++;
            int begin = position;
            StringBuilder? unescaped = null;
            while (!AtEnd)
            {
                if (text[position++] != '"')
                    continue;
                int quote = position - 1;
                if (AtEnd || text[position] != '"')
                {
                    if (unescaped is null)
                        return text[begin..quote];
                    return unescaped.Append(text, begin, quote - begin).ToString();
                }
                unescaped ??= new StringBuilder();
                unescaped.Append(text, begin, quote - begin).Append('"');
                position++;
                begin = position;
            }
            throw new InvalidDataException($"CSV record {record} has an unterminated quoted field.");
        }
    }
}
