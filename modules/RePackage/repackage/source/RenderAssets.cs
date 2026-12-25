using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Text.Json;

internal static partial class RenderAssets
{
    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        switch (input.Type)
        {
            case "txtr": EncodeTexture(input, builder); break;
            case "matl": EncodeMaterial(input, builder); break;
            case "shdr": EncodeShaderFile(input, builder); break;
            case "shds": EncodeShaderSet(input, builder); break;
            default: throw new InvalidDataException($"Unsupported render asset type '{input.Type}'.");
        }
    }

    private static void Put16(byte[] buffer, int offset, ushort value) =>
        BinaryPrimitives.WriteUInt16LittleEndian(buffer.AsSpan(offset), value);
    private static void Put32(byte[] buffer, int offset, uint value) =>
        BinaryPrimitives.WriteUInt32LittleEndian(buffer.AsSpan(offset), value);
    private static void Put64(byte[] buffer, int offset, ulong value) =>
        BinaryPrimitives.WriteUInt64LittleEndian(buffer.AsSpan(offset), value);
    private static ushort Get16(ReadOnlySpan<byte> buffer, int offset) =>
        BinaryPrimitives.ReadUInt16LittleEndian(buffer[offset..]);
    private static uint Get32(ReadOnlySpan<byte> buffer, int offset) =>
        BinaryPrimitives.ReadUInt32LittleEndian(buffer[offset..]);
    private static ulong Get64(ReadOnlySpan<byte> buffer, int offset) =>
        BinaryPrimitives.ReadUInt64LittleEndian(buffer[offset..]);
    private static PakPtr At(ushort page, int offset = 0) => new(page, checked((uint)offset));
    private static int Align(int value, int alignment) => checked((value + alignment - 1) & -alignment);

    internal static void PrepareMaterial(AssetInput input)
    {
        try
        {
            ReadSidecar(input, true);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or JsonException)
        {
            // Planning reads the file again and reports the problem with its place in the build.
        }
    }

    private static JsonElement ReadSidecar(AssetInput input, bool required)
    {
        if (input.Sidecar is JsonElement known)
            return known;
        string name = Path.ChangeExtension(input.Path, ".json");
        string path = input.Resolve(name);
        if (!required && !File.Exists(path))
            return default;
        using JsonDocument document = JsonDocument.Parse(File.ReadAllText(path), new()
        {
            AllowTrailingCommas = true,
            CommentHandling = JsonCommentHandling.Skip
        });
        if (document.RootElement.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException($"'{name}' must contain a JSON object.");
        JsonElement content = document.RootElement.Clone();
        input.Sidecar = content;
        return content;
    }

    private static JsonElement Field(JsonElement entry, string name) =>
        entry.ValueKind == JsonValueKind.Object && entry.TryGetProperty(name, out JsonElement field)
            ? field : default;

    private static JsonElement Option(AssetInput input, JsonElement sidecar, string name)
    {
        JsonElement value = Field(input.Entry, "$" + name);
        if (value.ValueKind == JsonValueKind.Undefined)
            value = Field(input.Entry, name);
        if (value.ValueKind == JsonValueKind.Undefined)
            value = Field(sidecar, "$" + name);
        return value.ValueKind == JsonValueKind.Undefined ? Field(sidecar, name) : value;
    }

    private static bool Missing(JsonElement value) =>
        value.ValueKind is JsonValueKind.Undefined or JsonValueKind.Null;

    private static string StringValue(JsonElement value, string label, string fallback = "")
    {
        if (Missing(value))
            return fallback;
        if (value.ValueKind == JsonValueKind.String && !value.GetString()!.Contains('\0'))
            return value.GetString()!;
        throw new InvalidDataException($"'{label}' requires a string without embedded NULs.");
    }

    private static ulong Unsigned(JsonElement value, string label, ulong maximum = uint.MaxValue, ulong fallback = 0)
    {
        if (Missing(value))
            return fallback;
        ulong number;
        if (value.ValueKind == JsonValueKind.Number && value.TryGetUInt64(out number) && number <= maximum)
            return number;
        if (value.ValueKind == JsonValueKind.String)
        {
            string text = value.GetString()!;
            bool hex = text.StartsWith("0x", StringComparison.OrdinalIgnoreCase);
            if (ulong.TryParse(hex ? text.AsSpan(2) : text.AsSpan(),
                hex ? NumberStyles.AllowHexSpecifier : NumberStyles.None, CultureInfo.InvariantCulture, out number)
                && number <= maximum)
                return number;
        }
        throw new InvalidDataException($"'{label}' requires a number between 0 and {maximum}.");
    }

    private static bool Boolean(JsonElement value, string label)
    {
        if (Missing(value) || value.ValueKind == JsonValueKind.False)
            return false;
        if (value.ValueKind == JsonValueKind.True)
            return true;
        throw new InvalidDataException($"'{label}' requires a boolean.");
    }

    private static byte[] NameBytes(string name)
    {
        if (name.Contains('\0'))
            throw new InvalidDataException("Asset names cannot contain embedded NULs.");
        return Encoding.UTF8.GetBytes(name + '\0');
    }

    private static string PartialName(string route, string prefix, string suffix = "")
    {
        string name = Path.ChangeExtension(route, null).Replace('\\', '/');
        if (name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
            name = name[prefix.Length..];
        if (suffix.Length != 0 && name.EndsWith(suffix, StringComparison.OrdinalIgnoreCase))
            name = name[..^suffix.Length];
        return name;
    }

    private static ulong OptionalReference(AssetInput input, JsonElement value) =>
        Missing(value) || (value.ValueKind == JsonValueKind.String && string.IsNullOrEmpty(value.GetString()))
            ? 0 : input.Reference(value);
}
