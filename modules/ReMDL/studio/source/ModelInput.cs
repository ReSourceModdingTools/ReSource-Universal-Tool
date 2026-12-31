using System.Buffers.Binary;
using System.Text;

sealed class ModelInput
{
    private readonly ReadOnlyMemory<byte> data;
    public string Path { get; }
    public int Length => data.Length;

    private ModelInput(ReadOnlyMemory<byte> data, string path)
    {
        this.data = data;
        Path = path;
    }

    public static ModelInput FromBytes(byte[] bytes) => new(bytes, "native animation section");
    public byte[] CopyBytes(int at, int size) => Span(at, size).ToArray();

    public static ModelInput Open(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        // A managed byte[] is the only size bound; larger files cannot be addressed by int offsets.
        if (stream.Length == 0)
            throw new FormatException($"{System.IO.Path.GetFileName(path)} is empty.");
        if (stream.Length > Array.MaxLength)
            throw new FormatException($"{System.IO.Path.GetFileName(path)} is too large: {stream.Length} bytes, and "
                + $"ReMDL reads files up to {Array.MaxLength} bytes.");
        var bytes = new byte[(int)stream.Length];
        stream.ReadExactly(bytes);
        return new ModelInput(bytes, path);
    }

    public void Check(int at, int size)
    {
        if (at < 0 || size < 0 || at > Length || size > Length - at)
            throw new FormatException(at < 0 || size < 0
                ? $"{System.IO.Path.GetFileName(Path)} is damaged: it names data at byte {at} with {size} bytes."
                : $"{System.IO.Path.GetFileName(Path)} is cut off or damaged: it names data at bytes {at} to "
                    + $"{(long)at + size}, but the file has {Length} bytes.");
    }

    private ReadOnlySpan<byte> Span(int at, int size)
    {
        Check(at, size);
        return data.Span.Slice(at, size);
    }

    public ModelInput Slice(int at, int size)
    {
        Check(at, size);
        return new ModelInput(data.Slice(at, size), Path);
    }

    public byte U8(int at) => Span(at, 1)[0];
    public ushort U16(int at) => BinaryPrimitives.ReadUInt16LittleEndian(Span(at, 2));
    public uint U32(int at) => BinaryPrimitives.ReadUInt32LittleEndian(Span(at, 4));
    public ulong U64(int at) => BinaryPrimitives.ReadUInt64LittleEndian(Span(at, 8));
    public int I32(int at) => BinaryPrimitives.ReadInt32LittleEndian(Span(at, 4));
    public float F32(int at) => BitConverter.Int32BitsToSingle(I32(at));
    public Vector3 Vec3(int at) => new(F32(at), F32(checked(at + 4)), F32(checked(at + 8)));

    public string CStringLatin1(int at, int maxBytes)
    {
        ReadOnlySpan<byte> bytes = Span(at, maxBytes);
        int end = bytes.IndexOf((byte)0);
        if (end < 0)
            throw new FormatException("Unterminated fixed-width model string.");
        return Encoding.Latin1.GetString(bytes[..end]);
    }

    public string CString(int at)
    {
        Check(at, 1);
        var bytes = Span(at, Length - at);
        int end = bytes.IndexOf((byte)0);
        if (end < 0)
            throw new FormatException("Unterminated model string.");
        return Name(bytes[..end], at);
    }

    /// A name in a field of fixed width: it ends at the first zero byte or fills the field.
    public string FixedName(int at, int width)
    {
        var bytes = Span(at, width);
        int end = bytes.IndexOf((byte)0);
        if (end < 0)
        {
            // A field that was filled by bytes can end inside a letter, which has up to 4 of them.
            end = width;
            for (int cut = 1; cut < 4 && cut < width; cut++)
                if (!System.Text.Unicode.Utf8.IsValid(bytes[..end]) && System.Text.Unicode.Utf8.IsValid(bytes[..^cut]))
                    end = width - cut;
        }
        return Name(bytes[..end], at);
    }

    /// Text with no names to match may be of any age; bytes that are not UTF-8 stay 1 character each.
    public string Text(int at)
    {
        string text = CStringLatin1(at, Length - at);
        try
        {
            return StrictUtf8.GetString(Encoding.Latin1.GetBytes(text));
        }
        catch (DecoderFallbackException)
        {
            return text;
        }
    }

    private static readonly UTF8Encoding StrictUtf8 = new(false, true);

    private static string Name(ReadOnlySpan<byte> bytes, int at)
    {
        try
        {
            string text = StrictUtf8.GetString(bytes);
            if (!text.Any(char.IsControl))
                return text;
        }
        catch (DecoderFallbackException)
        {
        }
        throw new FormatException($"The text at byte {at} of the model is not a name (bytes "
            + $"{Convert.ToHexString(bytes[..Math.Min(bytes.Length, 32)])}{(bytes.Length > 32 ? " and more" : "")}). "
            + "The file is damaged or has another layout.");
    }
}
