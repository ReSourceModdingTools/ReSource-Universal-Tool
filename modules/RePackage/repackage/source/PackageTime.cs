using System.Buffers.Binary;
using System.Globalization;
using System.Text.Json;

// Creation time of a package. When 2 loaded packages hold the same asset GUID, the engine uses the newer package.
internal static class PackageTime
{
    private const int TimeOffset = 8;

    // "now", an ISO 8601 time, a Windows file time number, or {"newerThan": [packages]}. Without a value the
    // package keeps the fixed default time, so equal inputs give equal files.
    internal static DateTime? Parse(JsonElement document, string basePath)
    {
        if (!document.TryGetProperty("createdTime", out JsonElement value))
            return null;
        switch (value.ValueKind)
        {
            case JsonValueKind.String:
                return Parse(value.GetString()!);
            case JsonValueKind.Number when value.TryGetInt64(out long ticks):
                return FromFileTime(ticks);
            case JsonValueKind.Object when value.TryGetProperty("newerThan", out JsonElement packages) &&
                packages.ValueKind == JsonValueKind.Array && packages.GetArrayLength() > 0:
                return packages.EnumerateArray().Max(package => Read(Path.GetFullPath(package.GetString() ??
                    throw new InvalidDataException("'newerThan' entries must be package paths."), basePath))).AddTicks(1);
            default:
                throw new InvalidDataException(
                    "'createdTime' requires \"now\", an ISO 8601 time, a Windows file time or {\"newerThan\": [packages]}.");
        }
    }

    internal static DateTime Parse(string text)
    {
        if (text.Equals("now", StringComparison.OrdinalIgnoreCase))
            return DateTime.UtcNow;
        if (long.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out long ticks))
            return FromFileTime(ticks);
        if (!DateTimeOffset.TryParse(text, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out DateTimeOffset time))
            throw new InvalidDataException($"'{text}' is not a creation time.");
        _ = time.UtcDateTime.ToFileTimeUtc();
        return time.UtcDateTime;
    }

    internal static DateTime Read(string package)
    {
        using var stream = File.OpenRead(package);
        return FromFileTime(BinaryPrimitives.ReadInt64LittleEndian(Header(stream, package).AsSpan(TimeOffset)));
    }

    internal static void Write(string package, DateTime time)
    {
        using var stream = new FileStream(package, FileMode.Open, FileAccess.ReadWrite, FileShare.None);
        _ = Header(stream, package);
        byte[] value = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(value, time.ToFileTimeUtc());
        stream.Position = TimeOffset;
        stream.Write(value);
    }

    private static byte[] Header(Stream stream, string package)
    {
        byte[] header = new byte[TimeOffset + 8];
        if (stream.ReadAtLeast(header, header.Length, throwOnEndOfStream: false) != header.Length ||
            !header.AsSpan(0, 4).SequenceEqual("RPak"u8) || BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(4)) is not (7 or 8))
            throw new InvalidDataException($"'{package}' is not an RPak v7 or v8 package.");
        return header;
    }

    private static DateTime FromFileTime(long ticks) => ticks >= 0 ? DateTime.FromFileTimeUtc(ticks)
        : throw new InvalidDataException("A creation time cannot be negative.");
}
