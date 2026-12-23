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
        if (stream.Length <= 0 || stream.Length > Array.MaxLength)
            throw new FormatException($"Unsupported file size: {path}");
        var bytes = new byte[(int)stream.Length];
        stream.ReadExactly(bytes);
        return new ModelInput(bytes, path);
    }

    public void Check(int at, int size)
    {
        if (at < 0 || size < 0 || at > Length || size > Length - at)
            throw new FormatException($"Invalid binary range in {System.IO.Path.GetFileName(Path)}.");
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
        foreach (byte value in bytes[..end])
            if (value is < 32 or > 126)
                throw new FormatException("Unsupported non-ASCII model string.");
        return Encoding.ASCII.GetString(bytes[..end]);
    }
}
