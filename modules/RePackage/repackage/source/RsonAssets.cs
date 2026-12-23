using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Text.Json;

// RSON v1: the engine's own parsed form of a .rson file (values of 16 bytes, linked object fields of 40 bytes).
internal static class RsonAssets
{
    private const uint ResidentData = 1;
    private const uint Null = 1, Text = 2, Object = 8, Bool = 0x10, Integer = 0x20, Negative = 0x40, Large = 0x80,
        Double = 0x100, Array = 0x1000, Mixed = 0x1004;
    private const int ValueSize = 16, FieldSize = 40;
    private static readonly UTF8Encoding Utf8 = new(false, true);

    // Bits holds a scalar; Content holds text, Field[] or Node[]. Pair marks the "name: value" form without braces.
    private sealed record Node(uint Tag, ulong Bits = 0, object? Content = null, bool Pair = false);
    private sealed record Field(string Name, Node Value);

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        string text = Path.ChangeExtension(input.Path, ".rson");
        Node root;
        if (File.Exists(input.Resolve(text)))
            root = new Parser(Utf8.GetString(EngineAssets.StripMark(input.Read(text)))).Document();
        else
        {
            using JsonDocument document = JsonDocument.Parse(input.Read(Path.ChangeExtension(input.Path, ".json")));
            JsonElement export = document.RootElement;
            if (export.RequiredString("schema") != "resource-structured-asset-v1" || export.RequiredString("asset_type") != "rson")
                throw new InvalidDataException("Expected RSON text or a ReSearch RSON export.");
            root = FromJson(export.GetProperty("data"));
        }
        if (root.Tag != Object && (root.Tag & Array) == 0)
            throw new InvalidDataException("An RSON file holds an object or an array.");

        var writer = new Writer();
        byte[] header = new byte[ValueSize];
        uint? target = writer.Value(header, root);
        ushort head = builder.AddPage(header, alignment: 16);
        if (target is uint first)
        {
            ushort body = builder.AddPage(writer.Data(), ResidentData);
            builder.Relocate(new(head, 8), new(body, first));
            foreach (var (location, destination) in writer.Links)
                builder.Relocate(new(body, location), new(body, destination));
        }
        builder.AddAsset(input.Guid, "rson", 1, new(head, 0), ValueSize);
    }

    private static bool IsInteger(uint tag) => tag is Integer or Negative or Large;

    // The engine's choice: 1 shared type, signed or unsigned integers with nonnegative ones, numbers with doubles, else mixed.
    private static uint ArrayTag(Node[] items)
    {
        if (items.Length == 0 || items.Any(item => item.Pair))
            return Mixed;
        uint all = items.Aggregate(0u, (tags, item) => tags | item.Tag);
        if (items.All(item => item.Tag == all))
            return all is Null || (all & Array) != 0 ? Mixed : Array | all;
        if (items.All(item => IsInteger(item.Tag)) && all != (Integer | Negative | Large) && all != (Negative | Large))
            return Array | (all & ~Integer);
        return items.All(item => IsInteger(item.Tag) || item.Tag == Double) ? Array | Double : Mixed;
    }

    private static Node List(Node[] items) => new(ArrayTag(items), Content: items);

    private static Node Number(double value) => new(Double, BitConverter.DoubleToUInt64Bits(value));

    private static double AsDouble(Node item) => item.Tag switch
    {
        Double => BitConverter.UInt64BitsToDouble(item.Bits),
        Large => item.Bits,
        _ => unchecked((long)item.Bits)
    };

    private static Node FromJson(JsonElement value)
    {
        switch (value.ValueKind)
        {
            case JsonValueKind.Null:
                return new(Null);
            case JsonValueKind.True or JsonValueKind.False:
                return new(Bool, value.GetBoolean() ? 1u : 0u);
            case JsonValueKind.String:
                return new(Text, Content: value.GetString()!);
            case JsonValueKind.Number:
                return Integral(value.GetRawText()) ?? Number(value.GetDouble());
            case JsonValueKind.Array:
                return List([.. value.EnumerateArray().Select(FromJson)]);
            case JsonValueKind.Object:
                JsonProperty[] members = [.. value.EnumerateObject()];
                // Export form of an array whose stored type is not the one its values give.
                if (members is [{ Name: "$tag" }, { Name: "$values" }])
                    return Tagged(members[0].Value.GetUInt32(), [.. members[1].Value.EnumerateArray().Select(FromJson)]);
                return new(Object, Content: members.Select(member => new Field(member.Name, FromJson(member.Value))).ToArray());
            default:
                throw new InvalidDataException($"RSON cannot hold a JSON {value.ValueKind} value.");
        }
    }

    private static Node Tagged(uint tag, Node[] items)
    {
        bool fits = tag == Mixed || tag == ArrayTag(items) || items.All(item => tag switch
        {
            Array | Negative => item.Tag is Integer or Negative,
            Array | Large => item.Tag is Integer or Large,
            Array | Double => IsInteger(item.Tag) || item.Tag == Double,
            _ => (tag & Array) != 0 && tag != (Array | Null) && item.Tag == (tag & ~Array)
        });
        return fits ? new Node(tag, Content: items)
            : throw new InvalidDataException($"RSON array type 0x{tag:x} does not match its values.");
    }

    private static Node? Integral(string text)
    {
        if (long.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out long signed))
            return new(signed < 0 ? Negative : Integer, unchecked((ulong)signed));
        return ulong.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out ulong large) ? new Node(Large, large) : null;
    }

    private sealed class Writer
    {
        private readonly MemoryStream data = new();
        internal List<(uint Location, uint Target)> Links { get; } = [];

        internal byte[] Data() => data.ToArray();

        private uint Reserve(long size, int alignment)
        {
            long start = (data.Length + alignment - 1) & -alignment;
            data.SetLength(checked((int)(start + size)));
            return (uint)start;
        }

        private void Put(uint offset, ReadOnlySpan<byte> bytes)
        {
            data.Position = offset;
            data.Write(bytes);
        }

        private void Put(uint offset, ulong value)
        {
            Span<byte> bytes = stackalloc byte[8];
            BinaryPrimitives.WriteUInt64LittleEndian(bytes, value);
            Put(offset, bytes);
        }

        // Fills a 16-byte value and returns where its pointer goes, or null when it has none.
        internal uint? Value(Span<byte> value, Node node)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(value, node.Tag);
            BinaryPrimitives.WriteUInt32LittleEndian(value[4..], node.Tag >= Array ? (uint)((Node[])node.Content!).Length : 1);
            if (node.Tag >= Array)
                return Items(node.Tag, (Node[])node.Content!);
            if (node.Tag == Text)
                return String((string)node.Content!);
            if (node.Tag == Object)
                return Fields((Field[])node.Content!);
            BinaryPrimitives.WriteUInt64LittleEndian(value[8..], node.Bits);
            return null;
        }

        private void Store(uint offset, Node node)
        {
            Span<byte> value = stackalloc byte[ValueSize];
            value.Clear();
            uint? target = Value(value, node);
            Put(offset, value);
            if (target is uint destination)
                Links.Add((offset + 8, destination));
        }

        private uint? Items(uint tag, Node[] items)
        {
            if (items.Length == 0)
                return null;
            uint start = Reserve(items.Length * (tag == Mixed ? 16L : 8L), 8);
            for (int index = 0; index < items.Length; ++index)
            {
                Node item = items[index];
                uint offset = start + (uint)index * (tag == Mixed ? 16u : 8u);
                if (tag == Mixed)
                    Store(offset, item);
                else if (tag == (Array | Text))
                    Links.Add((offset, String((string)item.Content!)));
                else if (tag == (Array | Object))
                {
                    if (Fields((Field[])item.Content!) is uint first)
                        Links.Add((offset, first));
                }
                else
                    Put(offset, tag == (Array | Double) ? BitConverter.DoubleToUInt64Bits(AsDouble(item)) : item.Bits);
            }
            return start;
        }

        // Fields form a list: name, value, next and previous. The owner points to the first field.
        private uint? Fields(Field[] fields)
        {
            if (fields.Length == 0)
                return null;
            uint start = Reserve((long)fields.Length * FieldSize, 8);
            for (int index = 0; index < fields.Length; ++index)
            {
                uint offset = start + (uint)index * FieldSize;
                Links.Add((offset, String(fields[index].Name)));
                Store(offset + 8, fields[index].Value);
                if (index + 1 < fields.Length)
                    Links.Add((offset + 24, offset + FieldSize));
                if (index > 0)
                    Links.Add((offset + 32, offset - FieldSize));
            }
            return start;
        }

        // The pointer goes to the characters; the reference count and length are the 8 bytes in front of them.
        // Every use gets its own copy, because the engine changes the count of each string it holds.
        private uint String(string text)
        {
            byte[] bytes = Utf8.GetBytes(text);
            if (bytes.AsSpan().Contains((byte)0))
                throw new InvalidDataException("RSON text cannot contain NUL.");
            uint start = Reserve(bytes.Length + 9L, 4);
            Span<byte> prefix = stackalloc byte[8];
            BinaryPrimitives.WriteUInt32LittleEndian(prefix, 1);
            BinaryPrimitives.WriteUInt32LittleEndian(prefix[4..], (uint)bytes.Length);
            Put(start, prefix);
            Put(start + 8, bytes);
            return start + 8;
        }
    }

    private sealed class Parser(string text)
    {
        private int position;

        private InvalidDataException Error(string message)
        {
            int line = 1 + text.AsSpan(0, Math.Min(position, text.Length)).Count('\n');
            return new($"RSON line {line}: {message}");
        }

        private char Peek()
        {
            while (position < text.Length)
            {
                if (text[position] is ' ' or '\t' or '\r' or '\n')
                    ++position;
                else if (string.CompareOrdinal(text, position, "//", 0, 2) == 0)
                {
                    int end = text.IndexOf('\n', position);
                    position = end < 0 ? text.Length : end;
                }
                else if (string.CompareOrdinal(text, position, "/*", 0, 2) == 0)
                {
                    int end = text.IndexOf("*/", position + 2, StringComparison.Ordinal);
                    if (end < 0)
                        throw Error("A comment is not closed.");
                    position = end + 2;
                }
                else
                    return text[position];
            }
            return '\0';
        }

        internal Node Document()
        {
            char first = Peek();
            Node root;
            if (first is '{' or '[')
                root = Value();
            else
                root = Fields('\0');
            if (Peek() != '\0' || position < text.Length)
                throw Error("Unexpected text after the end of the document.");
            return root;
        }

        private Node Fields(char close)
        {
            var fields = new List<Field>();
            while (Peek() != close)
            {
                if (position >= text.Length)
                    throw Error("An object is not closed.");
                Node name = Scalar();
                if (name.Tag != Text)
                    throw Error("A field name must be text.");
                if (Peek() is not (':' or '='))
                    throw Error($"Expected ':' or '=' after '{name.Content}'.");
                ++position;
                fields.Add(new((string)name.Content!, Value()));
                if (Peek() == ',')
                    ++position;
            }
            if (close != '\0')
                ++position;
            return new(Object, Content: fields.ToArray());
        }

        private Node Value()
        {
            switch (Peek())
            {
                case '{':
                    ++position;
                    return Fields('}');
                case '[':
                    ++position;
                    var items = new List<Node>();
                    while (Peek() != ']')
                    {
                        if (position >= text.Length)
                            throw Error("An array is not closed.");
                        items.Add(Value());
                        if (Peek() == ',')
                            ++position;
                    }
                    ++position;
                    return List([.. items]);
            }
            Node value = Scalar();
            if (value.Tag != Text || Peek() is not (':' or '='))
                return value;
            ++position;
            return new(Object, Content: new[] { new Field((string)value.Content!, Value()) }, Pair: true);
        }

        private Node Scalar()
        {
            char first = Peek();
            if (first == '"')
                return new(Text, Content: Quoted());
            int start = position;
            while (position < text.Length && !char.IsWhiteSpace(text[position]) && !":=,{}[]\"".Contains(text[position]) &&
                string.CompareOrdinal(text, position, "//", 0, 2) != 0 && string.CompareOrdinal(text, position, "/*", 0, 2) != 0)
                ++position;
            string word = text[start..position];
            if (word.Length == 0)
                throw Error(first == '\0' ? "The file ends where a value is expected." : $"Unexpected '{first}'.");
            switch (word)
            {
                case "null":
                    return new(Null);
                case "true":
                    return new(Bool, 1);
                case "false":
                    return new(Bool);
            }
            if (first == '`')
                return ulong.TryParse(word.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ulong bits)
                    ? new Node(Double, bits) : throw Error($"'{word}' is not a hexadecimal double.");
            if (!char.IsAsciiDigit(first) && first is not ('-' or '+' or '.'))
                return new(Text, Content: word);
            bool minus = first == '-';
            string digits = first is '-' or '+' ? word[1..] : word;
            if (digits.StartsWith("0x", StringComparison.OrdinalIgnoreCase) &&
                ulong.TryParse(digits.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ulong hex))
            {
                if (!minus)
                    return new(hex > long.MaxValue ? Large : Integer, hex);
                if (hex <= 1ul << 63)
                    return new(hex == 0 ? Integer : Negative, unchecked(0 - hex));
            }
            if (Integral(minus ? word : digits) is Node whole)
                return whole;
            if (digits.All(letter => char.IsAsciiDigit(letter) || letter is '.' or 'e' or 'E' or '+' or '-') &&
                double.TryParse(word, NumberStyles.Float, CultureInfo.InvariantCulture, out double real) && double.IsFinite(real))
                return Number(real);
            throw Error($"'{word}' is not a number. Put text that starts with a digit or sign in quotes.");
        }

        private string Quoted()
        {
            var result = new StringBuilder();
            for (++position; position < text.Length; ++position)
            {
                char letter = text[position];
                if (letter == '"')
                {
                    ++position;
                    return result.ToString();
                }
                if (letter != '\\')
                {
                    result.Append(letter);
                    continue;
                }
                if (++position >= text.Length)
                    break;
                letter = text[position];
                if (letter == 'u')
                {
                    if (position + 4 >= text.Length || !ushort.TryParse(text.AsSpan(position + 1, 4),
                        NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ushort unit))
                        throw Error("A \\u escape needs 4 hexadecimal digits.");
                    result.Append((char)unit);
                    position += 4;
                    continue;
                }
                result.Append(letter switch { 'n' => '\n', 't' => '\t', 'r' => '\r', 'b' => '\b', 'f' => '\f', _ => letter });
            }
            throw Error("A quoted text is not closed.");
        }
    }
}
