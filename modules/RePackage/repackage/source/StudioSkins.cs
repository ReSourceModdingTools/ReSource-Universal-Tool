using System.Buffers.Binary;
using System.Text;

// The skin names of a studio model. The engine reads one offset for every skin but the first right behind the skins and
// follows it without a check, so a model with several skins and no names stops the game when a script looks for a skin.
internal static class StudioSkins
{
    private const int LengthField = 80;
    private const int SkinField = 224; // materials of a skin, skins, offset of the skins
    private const int HeaderSize = 548;

    // The model with its skins and a name for each at the end, or null when every skin has a name. What the model holds stays.
    internal static byte[]? Complete(ReadOnlySpan<byte> studio, string label)
    {
        int width = ReadI32(studio, SkinField), count = ReadI32(studio, SkinField + 4), table = ReadI32(studio, SkinField + 8);
        if (count <= 1)
            return null;
        long size = 2L * width * count;
        if (width < 0 || table < HeaderSize || table + size > studio.Length)
            throw new InvalidDataException($"{label}: the skins lie outside the model.");
        if (Named(studio, Align(table + size), count - 1))
            return null;

        using var output = new MemoryStream();
        output.Write(studio);
        Pad(output);
        int skins = checked((int)output.Position);
        output.Write(studio.Slice(table, (int)size));
        Pad(output);
        int names = checked((int)output.Position);
        output.Write(new byte[4 * (count - 1)]);
        var offsets = new int[count - 1];
        for (int skin = 1; skin < count; ++skin)
        {
            offsets[skin - 1] = checked((int)output.Position);
            output.Write(Encoding.ASCII.GetBytes($"skin{skin}\0"));
        }
        Pad(output);
        byte[] result = output.ToArray();
        for (int index = 0; index < offsets.Length; ++index)
            BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(names + 4 * index), offsets[index]);
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(SkinField + 8), skins);
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(LengthField), result.Length);
        return result;
    }

    // A name can be empty, as many of Titanfall 2 are.
    private static bool Named(ReadOnlySpan<byte> studio, long table, int count)
    {
        if (table + 4L * count > studio.Length)
            return false;
        for (int index = 0; index < count; ++index)
        {
            int offset = ReadI32(studio, (int)table + 4 * index);
            if (offset < HeaderSize || offset >= studio.Length)
                return false;
            var text = studio[offset..];
            int length = text.IndexOf((byte)0);
            if (length < 0 || text[..length].IndexOfAnyInRange((byte)1, (byte)31) >= 0)
                return false;
        }
        return true;
    }

    private static long Align(long value) => (value + 3) & ~3L;

    private static void Pad(MemoryStream output) => output.Write(new byte[Align(output.Position) - output.Position]);

    private static int ReadI32(ReadOnlySpan<byte> bytes, int offset) => BinaryPrimitives.ReadInt32LittleEndian(bytes[offset..]);
}
