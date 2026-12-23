using System.Buffers.Binary;
using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private sealed class DmxBinaryReader(byte[] content, int version)
    {
        private static readonly UTF8Encoding DmxEncoding = new(false, true);
        private static readonly string[] DmxKinds =
        [
            "", "element", "int", "float", "bool", "string", "binary", "time", "color",
            "vector2", "vector3", "vector4", "angle", "quaternion", "matrix"
        ];

        private DmxElement[] elements = [];
        private string[] dictionary = [];
        private int cursor;
        private int IndexSize => version == 3 ? 2 : 4;

        public DmxElement[] Parse()
        {
            if (Byte() != 0)
                throw new FormatException("Binary DMX has no header terminator.");
            int strings = version == 3 ? I16() : I32();
            // Every dictionary entry needs at least its terminator byte.
            if (strings < 1 || strings > content.Length - cursor)
                throw new FormatException("Invalid binary DMX dictionary count.");
            dictionary = new string[strings];
            for (int i = 0; i < strings; i++)
                dictionary[i] = CString();

            // Kind index, name (inline terminator or index) and the 16-byte ID.
            int count = Count(IndexSize + (version == 3 ? 1 : 4) + 16);
            if (count == 0)
                throw new FormatException("Binary DMX has no elements.");
            elements = new DmxElement[count];
            var ids = new HashSet<Guid>();
            for (int i = 0; i < count; i++)
            {
                string kind = DictionaryText(required: true);
                string name = version == 3 ? CString() : DictionaryText();
                Guid id = new(Read(16));
                if (!ids.Add(id))
                    throw new FormatException("Binary DMX element has a repeated ID.");
                elements[i] = new DmxElement(kind, new Dictionary<string, DmxField>(StringComparer.Ordinal)
                {
                    ["name"] = new("string",name),
                    ["id"] = new("elementid",id.ToString("D"))
                });
            }

            foreach (DmxElement element in elements)
            {
                int attributes = Count(IndexSize + 1);
                for (int attribute = 0; attribute < attributes; attribute++)
                {
                    string name = DictionaryText(required: true);
                    int raw = Byte();
                    if (raw is < 1 or > 28)
                        throw new NotSupportedException("Unsupported binary DMX attribute type.");
                    bool array = raw > 14;
                    int type = array ? raw - 14 : raw;
                    object value;
                    if (array)
                    {
                        int items = Count(MinimumSize(type, true));
                        var values = new List<object>(items);
                        for (int j = 0; j < items; j++)
                            values.Add(Value(type, true));
                        value = values;
                    }
                    else
                        value = Value(type, false);
                    if (!element.Fields.TryAdd(name,new DmxField(DmxKinds[type] + (array ? "_array" : ""), value)))
                        throw new FormatException("Binary DMX element has a repeated attribute.");
                }
            }
            if (cursor != content.Length && content.AsSpan(cursor).IndexOfAnyExcept((byte)0) >= 0)
                throw new FormatException("Binary DMX has unexpected trailing bytes.");
            return elements;
        }

        private object Value(int type, bool inArray) => type switch
        {
            1 => Reference(),
            2 => I32().ToString(CultureInfo.InvariantCulture),
            3 => FloatText(),
            4 => Byte().ToString(CultureInfo.InvariantCulture),
            5 => version == 3 || inArray ? CString() : DictionaryText(),
            6 => SkipBinary(),
            7 => (I32() / 10_000d).ToString("R", CultureInfo.InvariantCulture),
            8 => $"{Byte()} {Byte()} {Byte()} {Byte()}",
            9 => FloatVector(2),
            10 or 12 => FloatVector(3),
            11 or 13 => FloatVector(4),
            14 => FloatVector(16),
            _ => throw new NotSupportedException("Unsupported binary DMX value type.")
        };

        private string SkipBinary()
        {
            Read(Count(1));
            return "";
        }

        private string FloatVector(int count)
        {
            var values = new string[count];
            for (int i = 0; i < values.Length; i++)
                values[i] = FloatText();
            return string.Join(' ', values);
        }

        private string FloatText() => BitConverter.Int32BitsToSingle(I32()).ToString("R", CultureInfo.InvariantCulture);

        private object Reference()
        {
            int index = I32();
            if (index == -1)
                return "";
            if (index == -2)
                return CString();
            if ((uint)index >= elements.Length)
                throw new FormatException("Binary DMX references a missing element.");
            return elements[index];
        }

        private string DictionaryText(bool required = false)
        {
            int index = version == 3 ? I16() : I32();
            if (index == -1 && !required)
                return "";
            if ((uint)index >= dictionary.Length)
                throw new FormatException("Binary DMX string index is invalid.");
            return dictionary[index];
        }

        private string CString()
        {
            int length = content.AsSpan(cursor).IndexOf((byte)0);
            if (length < 0)
                throw new FormatException("Binary DMX string is not terminated.");
            string result = DmxEncoding.GetString(Read(length));
            Byte();
            return result;
        }

        // Bounds a count by the bytes left: each record occupies at least minimumSize bytes,
        // so allocations never exceed what the file can actually hold.
        private int Count(int minimumSize)
        {
            int value = I32();
            if (value < 0 || value > (content.Length - cursor) / minimumSize)
                throw new FormatException("Binary DMX record or array count exceeds the remaining data.");
            return value;
        }

        private int MinimumSize(int type, bool inArray) => type switch
        {
            1 or 2 or 3 or 6 or 7 or 8 => 4,
            4 => 1,
            5 => version == 3 || inArray ? 1 : IndexSize,
            9 => 8,
            10 or 12 => 12,
            11 or 13 => 16,
            14 => 64,
            _ => 1
        };

        private ReadOnlySpan<byte> Read(int size)
        {
            if (size < 0 || size > content.Length - cursor)
                throw new FormatException("Binary DMX is truncated.");
            var result = content.AsSpan(cursor, size);
            cursor += size;
            return result;
        }

        private byte Byte() => Read(1)[0];
        private short I16() => BinaryPrimitives.ReadInt16LittleEndian(Read(2));
        private int I32() => BinaryPrimitives.ReadInt32LittleEndian(Read(4));
    }
}
