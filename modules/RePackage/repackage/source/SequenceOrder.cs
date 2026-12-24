using System.Buffers.Binary;
using System.Text.Json;

// The clips a rig or a model names, in the order the engine needs. It searches the names by halves, in ASCII without
// regard to case, and never sorts them itself: a name out of order is not found and another clip plays in its place.
internal static class SequenceOrder
{
    private const int NodeCount = 252;
    private const int NodeTable = 268;

    // Sorts the property's clips and renumbers the transitions of the studio data, which name a clip by its place.
    // A clip known by its GUID alone has no name to sort by and keeps its place.
    internal static ulong[] Read(AssetInput input, JsonElement[] values, ulong[] guids, byte[] studio)
    {
        var names = values.Select((value, index) => input.ReferenceName(value, guids[index])).ToArray();
        var named = Enumerable.Range(0, guids.Length).Where(index => names[index] is not null).ToArray();
        var sorted = named.OrderBy(index => Lower(names[index]!), StringComparer.Ordinal).ToArray(); // stable
        if (named.SequenceEqual(sorted))
            return guids;

        var result = (ulong[])guids.Clone();
        var places = Enumerable.Range(0, guids.Length).ToArray();
        for (var slot = 0; slot < named.Length; ++slot)
        {
            result[named[slot]] = guids[sorted[slot]];
            places[sorted[slot]] = named[slot];
        }
        Renumber(input, studio, places);
        return result;
    }

    private static string Lower(string name) =>
        string.Create(name.Length, name, static (target, source) =>
        {
            for (var index = 0; index < target.Length; ++index)
                target[index] = source[index] is >= 'A' and <= 'Z' ? (char)(source[index] + 32) : source[index];
        });

    private static void Renumber(AssetInput input, byte[] studio, int[] places)
    {
        var count = ReadI32(studio, NodeCount);
        if (count == 0)
            return;
        var table = ReadI32(studio, NodeTable);
        Require(input, studio, table, count, 4);
        var done = new HashSet<int>();
        for (var node = 0; node < count; ++node)
        {
            var row = ReadI32(studio, table + node * 4);
            Require(input, studio, row, 1, 4);
            if (!done.Add(row))
                continue;
            var length = ReadI32(studio, row);
            Require(input, studio, row + 4, length, 4);
            for (var index = 0; index < length; ++index)
            {
                var field = studio.AsSpan(row + 4 + index * 4 + 2, 2);
                var place = BinaryPrimitives.ReadUInt16LittleEndian(field);
                if (place >= places.Length)
                    throw new InvalidDataException($"{input.Path}: a transition names clip {place} of {places.Length}.");
                BinaryPrimitives.WriteUInt16LittleEndian(field, checked((ushort)places[place]));
            }
        }
    }

    private static void Require(AssetInput input, byte[] studio, int offset, int count, int width)
    {
        if (count < 0 || offset < 0 || offset + (long)count * width > studio.Length)
            throw new InvalidDataException($"{input.Path}: studio transition table lies outside the payload.");
    }

    private static int ReadI32(byte[] data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(offset));
}
