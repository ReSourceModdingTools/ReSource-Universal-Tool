using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Text.Json;
using Microsoft.VisualBasic.FileIO;

internal static class SettingsAssets
{
    private enum FieldKind : ushort { Bool, Int, Float, Float2, Float3, String, Asset, AssetNoPrecache, Fixed, Dynamic }
    private sealed record Field(string Name, string Help, FieldKind Kind, int Child, int Offset);
    private sealed record Layout(Field[] Fields, Layout[] Children, int Count, int Stride, int Alignment, uint Extra);
    private readonly record struct Fixup(int Header, int Slot, int Target);
    private static readonly string[] Types =
        ["bool", "int", "float", "float2", "float3", "string", "asset", "asset_noprecache", "array", "array_dynamic"];
    private static readonly string[] ModTypes =
        ["int_add", "int_multipy", "float_add", "float_multipy", "bool", "number", "string"];
    private const int DataLimit = 128 * 1024 * 1024;
    private static readonly JsonDocumentOptions JsonOptions = new()
    {
        AllowTrailingCommas = true,
        CommentHandling = JsonCommentHandling.Skip
    };

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        if (input.Type == "stlt")
            WriteLayout(input, builder);
        else
            WriteSettings(input, builder);
    }

    private static Layout ReadLayout(AssetInput input, string path, HashSet<string> active, int depth)
    {
        if (depth > 24 || !active.Add(input.Resolve(Path.ChangeExtension(path, ".csv"))))
            throw new InvalidDataException($"Cyclic or too deeply nested settings layout '{path}'.");
        using var document = JsonDocument.Parse(input.Read(Path.ChangeExtension(path, ".json")), JsonOptions);
        var meta = document.RootElement;
        int count = Math.Max(1, meta.IntOr("elementCount", 1));
        uint extra = Number(meta, "extraDataSizeIndex", UInt);
        Layout[] children = meta.TryGetProperty("subLayouts", out JsonElement nested)
            ? nested.EnumerateArray().Select(child => ReadLayout(input, child.GetString()!, active, depth + 1)).ToArray()
            : [];
        if (children.Length > 256)
            throw new InvalidDataException("A settings layout can have at most 256 child layouts.");

        using var csv = new TextFieldParser(input.Resolve(Path.ChangeExtension(path, ".csv")), new UTF8Encoding(false, true));
        csv.SetDelimiters(",");
        csv.HasFieldsEnclosedInQuotes = true;
        csv.TrimWhiteSpace = false;
        if (csv.ReadFields() is not { Length: 4 })
            throw new InvalidDataException("The settings layout CSV needs four columns.");
        var fields = new List<Field>();
        var childRoles = new FieldKind?[children.Length];
        int bytes = 0;
        int maxAlignment = 1;
        while (!csv.EndOfData)
        {
            string[] row = csv.ReadFields() ?? throw new InvalidDataException("Incomplete settings layout CSV row.");
            if (row.Length != 4 || row[0].Length == 0 || !int.TryParse(row[2], NumberStyles.None, CultureInfo.InvariantCulture, out int index) ||
                index > 255 || fields.Count >= 32767)
                throw new InvalidDataException("Invalid settings layout CSV field or child index.");
            int kindId = Array.IndexOf(Types, row[1]);
            if (kindId < 0)
                throw new InvalidDataException($"Unknown settings field type '{row[1]}'.");
            var kind = (FieldKind)kindId;
            Layout? child = null;
            if (kind is FieldKind.Fixed or FieldKind.Dynamic)
            {
                if (index >= children.Length || childRoles[index] is FieldKind previous && previous != kind)
                    throw new InvalidDataException($"Invalid layout index for settings field '{row[0]}'.");
                childRoles[index] = kind;
                child = children[index] with
                {
                    Stride = Align(children[index].Stride, children[index].Alignment),
                    Count = kind == FieldKind.Dynamic ? -1 : children[index].Count
                };
                children[index] = child;
            }

            int alignment = kind == FieldKind.Fixed ? child!.Alignment : Alignment(kind);
            int size = kind == FieldKind.Fixed ? checked(child!.Count * child.Stride) : Size(kind);
            maxAlignment = Math.Max(maxAlignment, alignment);
            bytes = kind == FieldKind.Fixed ? bytes : Align(bytes, alignment);
            if ((uint)bytes > 0xFFFFFF)
                throw new InvalidDataException("Settings field offset exceeds 24 bits.");
            fields.Add(new Field(row[0], row[3], kind, index, bytes));
            bytes = checked(bytes + size);
        }

        if (fields.Count == 0 || childRoles.Any(role => role is null))
            throw new InvalidDataException("Settings layout has no fields or lists unused child layouts.");
        active.Remove(input.Resolve(Path.ChangeExtension(path, ".csv")));
        return new Layout(fields.ToArray(), children, count, bytes, maxAlignment, extra);
    }

    private static int Size(FieldKind kind) => kind switch
    {
        FieldKind.Bool => 1,
        FieldKind.Int or FieldKind.Float => 4,
        FieldKind.Float3 => 12,
        _ => 8
    };

    private static int Alignment(FieldKind kind) => kind switch
    {
        FieldKind.Bool => 1,
        FieldKind.String or FieldKind.Asset or FieldKind.AssetNoPrecache => 8,
        _ => 4
    };

    private static Layout NativeLayout(JsonElement data)
    {
        int count = unchecked((int)Number(data, "array_count", value => value.GetUInt32()));
        int stride = Number(data, "stride", value => value.GetInt32());
        if (count < -1 || stride <= 0 || stride > DataLimit)
            throw new InvalidDataException("Invalid native settings stride or count.");
        var children = new SortedDictionary<int,Layout>();
        var fields = new List<Field>();
        int alignment = 1;
        foreach (var member in data.GetProperty("fields").EnumerateArray())
        {
            string tag = member.RequiredString("type");
            int type = Array.IndexOf(Types,tag switch {
                "int32"=>"int", "asset_path"=>"asset", "string7"=>"asset_noprecache",
                "fixed_array"=>"array", "dynamic_array"=>"array_dynamic", _=>tag });
            if (type<0) throw new InvalidDataException($"Unsupported settings field type {tag}.");
            var kind=(FieldKind)type;
            int index=0, size, align;
            if (kind is FieldKind.Fixed or FieldKind.Dynamic)
            {
                index=Number(member, "child_index", value => value.GetByte());
                var child=NativeLayout(member.GetProperty("layout"));
                if (kind==FieldKind.Fixed && child.Count<=0) throw new InvalidDataException("Invalid fixed array count.");
                children[index]=child;
                size=kind==FieldKind.Fixed?checked(child.Count*child.Stride):Size(kind);
                align=kind==FieldKind.Fixed?child.Alignment:Alignment(kind);
            }
            else { size=Size(kind); align=Alignment(kind); }
            int offset=Number(member, "offset", value => value.GetInt32());
            if(offset<0 || offset>0xffffff || offset>stride-size)
                throw new InvalidDataException("Native settings field extends outside layout.");
            fields.Add(new Field(member.RequiredString("name"),"",kind,index,offset));
            alignment=Math.Max(alignment,align);
        }
        if(!children.Keys.SequenceEqual(Enumerable.Range(0,children.Count)) || fields.Count>ushort.MaxValue)
            throw new InvalidDataException("Invalid native settings table extent.");
        return new Layout(fields.ToArray(),children.Values.ToArray(),count,stride,alignment,Number(data, "extra_index", value => value.GetUInt32()));
    }

    private static void WriteLayout(AssetInput input, PakBuilder builder)
    {
        using var document=JsonDocument.Parse(input.Read(Path.ChangeExtension(input.Path,".json")),JsonOptions);
        var root=document.RootElement;
        if(root.TryGetProperty("asset_type",out var type) && type.GetString()=="stlt"){
            var data=root.GetProperty("data");
            EmitLayout(input.Guid,root.RequiredString("name"),NativeLayout(data),builder);
        } else EmitLayout(input.Guid,input.Path,ReadLayout(input,input.Path,new(StringComparer.OrdinalIgnoreCase),0),builder);
    }

    private static void EmitLayout(ulong guid,string name,Layout layout,PakBuilder builder)
    {
        byte[] header = new byte[72];
        using var data = new MemoryStream();
        var pointers = new List<Fixup>();
        pointers.Add(new(-1, 0, AppendString(data, name)));
        AddLayout(layout, -1, header, data, pointers);
        ushort h = builder.AddPage(header);
        ushort d = builder.AddPage(data.ToArray(), 1);
        foreach (Fixup fix in pointers)
            builder.Relocate(fix.Header < 0 ? new(h, (uint)fix.Slot) : new(d, (uint)(fix.Header + fix.Slot)),
                new(d, (uint)fix.Target));
        builder.AddAsset(guid, "stlt", 0, new(h, 0), 72);
    }

    private static void AddLayout(Layout layout, int where, byte[] header, MemoryStream data, List<Fixup> pointers)
    {
        int count = layout.Fields.Length;
        int buckets = 2;
        while (buckets <= count)
            buckets *= 2;

        int best = int.MaxValue;
        uint seed = 0, step = 1;
        int[] placement = new int[count];
        for (uint attempt = 0; attempt < 128; attempt++)
        {
            var occupied = new bool[buckets];
            var candidate = new int[count];
            int collisions = 0;
            uint multiplier = 2 * attempt + 1;
            for (int i = 0; i < count; i++)
            {
                uint state = 0;
                foreach (byte value in Encoding.UTF8.GetBytes(layout.Fields[i].Name))
                    state = unchecked(state * multiplier + attempt + (uint)(sbyte)value);
                int bucket = (int)((state ^ (state >> 4)) & (uint)(buckets - 1));
                if (occupied[bucket])
                    collisions++;
                while (occupied[bucket])
                    bucket = (bucket + 1) & (buckets - 1);
                candidate[i] = bucket;
                occupied[bucket] = true;
            }
            if (collisions < best)
            {
                (best, seed, step, placement) = (collisions, attempt, multiplier, candidate);
                if (best == 0)
                    break;
            }
        }

        int table = Reserve(data, buckets * 8, 4);
        int map = Reserve(data, count * 4, 2);
        int pool = Reserve(data, 1, 1);
        for (int i = 0; i < count; i++)
        {
            Field field = layout.Fields[i];
            int name = AppendString(data, field.Name) - pool;
            int help = AppendString(data, field.Help) - pool;
            if (help > ushort.MaxValue || data.Length - pool > 65536)
                throw new InvalidDataException("Settings layout field names and descriptions exceed 64 KiB.");
            Span<byte> bytes = data.GetBuffer();
            int slot = table + placement[i] * 8;
            U16(bytes, slot, (ushort)field.Kind);
            U16(bytes, slot + 2, (ushort)name);
            U32(bytes, slot + 4, (uint)field.Offset | ((uint)field.Child << 24));
            U16(bytes, map + i * 4, (ushort)placement[i]);
            U16(bytes, map + i * 4 + 2, (ushort)help);
        }

        Span<byte> h = where < 0 ? header : data.GetBuffer().AsSpan(where, 72);
        U32(h, 24, (uint)buckets);
        U32(h, 28, (uint)count);
        U32(h, 32, layout.Extra);
        U32(h, 36, step);
        U32(h, 40, seed);
        U32(h, 44, unchecked((uint)layout.Count));
        U32(h, 48, (uint)layout.Stride);
        pointers.Add(new(where, 8, table));
        pointers.Add(new(where, 16, map));
        pointers.Add(new(where, 56, pool));

        if (layout.Children.Length == 0)
            return;
        int sub = Reserve(data, layout.Children.Length * 72, 8);
        pointers.Add(new(where, 64, sub));
        for (int i = 0; i < layout.Children.Length; i++)
            AddLayout(layout.Children[i], sub + i * 72, header, data, pointers);
    }

    private static void WriteSettings(AssetInput input, PakBuilder builder)
    {
        using var document = JsonDocument.Parse(input.Read(Path.ChangeExtension(input.Path, ".json")), JsonOptions);
        var root = document.RootElement;
        ulong layoutGuid;
        Layout layout;
        string assetPath=input.Path;
        JsonElement settings;
        if(root.TryGetProperty("asset_type",out var type) && type.GetString()=="stgs"){
            assetPath=root.RequiredString("name");
            root=root.GetProperty("data");
            var schema=root.GetProperty("layout");
            layoutGuid=ulong.Parse(root.RequiredString("layout_guid"),NumberStyles.HexNumber,CultureInfo.InvariantCulture);
            layout=NativeLayout(schema);
            if(Number(root, "mod_name_count", value => value.GetUInt32())!=0 || Number(root, "mod_value_count", value => value.GetUInt32())!=0)
                throw new InvalidDataException("Original modifier records are required for modified settings.");
            if(input.FindAsset(layoutGuid) is { } known && known.Type!="stlt")
                throw new InvalidDataException("Layout identity belongs to a non-layout asset.");
            if(input.FindAsset(layoutGuid)==null && !builder.ContainsAsset(layoutGuid))
                EmitLayout(layoutGuid,schema.RequiredString("name"),layout,builder);
            settings=root.GetProperty("fields");
        }else{
            string route=root.RequiredString("layoutAsset");
            layoutGuid=input.Reference(route);
            layout=ReadLayout(input,route,new(StringComparer.OrdinalIgnoreCase),0);
            settings=root.GetProperty("settings");
        }

        byte[] header = new byte[72];
        using var values = new MemoryStream();
        using var strings = new MemoryStream();
        var stringPointers = new List<(int Location, int Target)>();
        var assetGuids = new List<ulong>();
        Reserve(values, layout.Stride, 1);
        WriteValues(input, layout, settings, 0, values, strings, stringPointers, assetGuids);
        int[] modNames = [];
        byte[] mods = [];
        bool hasNames = root.TryGetProperty("$modNames", out JsonElement nameList);
        bool hasMods = root.TryGetProperty("$modValues", out JsonElement modList);
        if (hasNames != hasMods)
            throw new InvalidDataException("Settings modifiers require both $modNames and $modValues.");
        if (hasMods)
        {
            int names = nameList.GetArrayLength();
            int count = modList.GetArrayLength();
            if (names > ushort.MaxValue || count > ushort.MaxValue)
                throw new InvalidDataException("Too many settings modifiers.");
            modNames = nameList.EnumerateArray().Select(name => AppendString(strings, name.GetString()!)).ToArray();
            mods = new byte[count * 12];
            int at = 0;
            foreach (JsonElement mod in modList.EnumerateArray())
            {
                WriteModifier(layout, mod, mods.AsSpan(at, 12), strings, names);
                at += 12;
            }
        }

        int assetName = AppendString(strings, assetPath);
        U32(header, 32, root.TryGetProperty("uniqueId", out var id) ? Number(root, "uniqueId", UInt) : 0);
        U32(header, 56, (uint)values.Length);
        U32(header, 60, root.TryGetProperty("$modFlags", out var flags) ? Number(root, "$modFlags", UInt) : 0);
        U32(header, 64, (uint)modNames.Length);
        U32(header, 68, (uint)(mods.Length / 12));
        ushort h = builder.AddPage(header);
        ushort v = builder.AddPage(values.ToArray(), 1, 8);
        ushort s = builder.AddPage(strings.ToArray(), 1, 1);
        builder.Relocate(new(h, 8), new(v, 0));
        builder.Relocate(new(h, 16), new(s, (uint)assetName));
        builder.Relocate(new(h, 24), new(s, 0));
        builder.Reference(new(h, 0), layoutGuid);
        foreach (var pointer in stringPointers)
            builder.Relocate(new(v, (uint)pointer.Location), new(s, (uint)pointer.Target));
        if (assetGuids.Count != 0)
        {
            ushort page = builder.AddPage(new byte[checked(assetGuids.Count * 8)], 1, 8);
            for (int i = 0; i < assetGuids.Count; i++)
                builder.Reference(new(page, (uint)(i * 8)), assetGuids[i]);
        }
        if (modNames.Length != 0)
        {
            ushort page = builder.AddPage(new byte[modNames.Length * 8], 1, 8);
            builder.Relocate(new(h, 40), new(page, 0));
            for (int i = 0; i < modNames.Length; i++)
                builder.Relocate(new(page, (uint)(i * 8)), new(s, (uint)modNames[i]));
        }
        if (mods.Length != 0)
            builder.Relocate(new(h, 48), new(builder.AddPage(mods, 1, 4), 0));
        builder.AddAsset(input.Guid, "stgs", 1, new(h, 0), 72);
    }

    private static void WriteValues(AssetInput input, Layout layout, JsonElement entries, int owner, MemoryStream values,
        MemoryStream strings, List<(int Location, int Target)> pointers, List<ulong> ids)
    {
        var named = layout.Fields.ToLookup(field => field.Name, StringComparer.Ordinal);
        var visited = new Dictionary<string, int>(StringComparer.Ordinal);
        var valuesByName=entries.ValueKind==JsonValueKind.Array
            ? entries.EnumerateArray().Select(e=>(Name:e.RequiredString("name"),Value:e.GetProperty("value")))
            : entries.EnumerateObject().Select(e=>(e.Name,e.Value));
        foreach (var entry in valuesByName)
        {
            int occurrence = visited.GetValueOrDefault(entry.Name);
            visited[entry.Name] = occurrence + 1;
            Field field = named[entry.Name].ElementAtOrDefault(occurrence) ??
                throw new InvalidDataException($"Settings layout has no matching field '{entry.Name}'.");
            int offset = checked(owner + field.Offset);
            var value = entry.Value;
            Span<byte> target = values.GetBuffer().AsSpan(offset);
            switch (field.Kind)
            {
                case FieldKind.Bool:
                    target[0] = Read(entry.Name, value, flag => flag.GetBoolean()) ? (byte)1 : (byte)0;
                    break;
                case FieldKind.Int:
                    U32(target, 0, unchecked((uint)Read(entry.Name, value, number => number.GetInt32())));
                    break;
                case FieldKind.Float:
                    U32(target, 0, Read(entry.Name, value, FloatBits));
                    break;
                case FieldKind.Float2 or FieldKind.Float3:
                    int axes = field.Kind == FieldKind.Float2 ? 2 : 3;
                    uint[] coordinates = Read(entry.Name, value, vector => vector.ValueKind == JsonValueKind.Array
                        ? vector.EnumerateArray().Select(FloatBits).ToArray()
                        : vector.GetString()!.Trim('<', '>', '(', ')', '[', ']').Split([' ', ',', '\t'], StringSplitOptions.RemoveEmptyEntries)
                            .Select(text => FloatBits(float.Parse(text, CultureInfo.InvariantCulture))).ToArray());
                    if (axes != coordinates.Length)
                        throw new InvalidDataException($"'{entry.Name}' requires {axes} coordinates.");
                    for (int i = 0; i < axes; i++)
                        U32(target, i * 4, coordinates[i]);
                    break;
                case FieldKind.String or FieldKind.Asset or FieldKind.AssetNoPrecache:
                    string text = Read(entry.Name, value, line => line.GetString()) ?? throw new InvalidDataException($"'{entry.Name}' requires a string.");
                    pointers.Add((offset, AppendString(strings, text)));
                    if (field.Kind == FieldKind.Asset && text.Length != 0)
                        ids.Add(input.Reference(text));
                    break;
                case FieldKind.Fixed or FieldKind.Dynamic:
                    Layout child = layout.Children[field.Child];
                    int count = Read(entry.Name, value, list => list.GetArrayLength());
                    if (count > 100000 || field.Kind == FieldKind.Fixed && count != child.Count)
                        throw new InvalidDataException($"Invalid array size for '{entry.Name}'.");
                    int start = offset;
                    if (field.Kind == FieldKind.Dynamic)
                    {
                        if (count == 0)
                            break;
                        start = Reserve(values, checked(count * child.Stride), 1);
                        Span<byte> descriptor = values.GetBuffer().AsSpan(offset, 8);
                        U32(descriptor, 0, (uint)count);
                        U32(descriptor, 4, (uint)(start - owner));
                    }
                    int iChild = 0;
                    foreach (var item in value.EnumerateArray())
                        WriteValues(input, child, item, start + iChild++ * child.Stride, values, strings, pointers, ids);
                    break;
            }
        }
    }

    private static void WriteModifier(Layout layout, JsonElement mod, Span<byte> target, MemoryStream strings, int names)
    {
        uint index = Number(mod, "index", UInt);
        if (index >= names)
            throw new InvalidDataException("Settings modifier name index is out of bounds.");
        string name = mod.RequiredString("type").Replace("multiply", "multipy", StringComparison.Ordinal);
        int type = Array.IndexOf(ModTypes, name);
        if (type < 0)
            throw new InvalidDataException($"Unknown settings modifier type '{name}'.");
        var fields = FixedFields(layout, "", 0).ToArray();
        var selected = mod.TryGetProperty("offset", out var raw)
            ? fields.FirstOrDefault(field => field.Offset == UInt(raw))
            : fields.FirstOrDefault(field => field.Name == mod.RequiredString("field"));
        if (selected.Name is null ||
            !(type switch { 0 or 1 => selected.Kind == FieldKind.Int, 2 or 3 => selected.Kind == FieldKind.Float,
                4 => selected.Kind == FieldKind.Bool, 5 => selected.Kind is FieldKind.Int or FieldKind.Float,
                _ => selected.Kind is FieldKind.String or FieldKind.Asset or FieldKind.AssetNoPrecache }))
            throw new InvalidDataException("Settings modifier requires a matching fixed field and compatible value type.");

        var value = mod.GetProperty("value");
        uint bits = type switch
        {
            0 or 1 => unchecked((uint)Read(selected.Name, value, number => number.GetInt32())),
            2 or 3 => Read(selected.Name, value, FloatBits),
            4 => Read(selected.Name, value, flag => flag.GetBoolean()) ? 1u : 0u,
            5 => selected.Kind == FieldKind.Int ? unchecked((uint)Read(selected.Name, value, number => number.GetInt32())) : Read(selected.Name, value, FloatBits),
            _ => (uint)AppendString(strings, Read(selected.Name, value, text => text.GetString()!))
        };
        U16(target, 0, (ushort)index);
        U16(target, 2, (ushort)type);
        U32(target, 4, (uint)selected.Offset);
        U32(target, 8, bits);
    }

    private static IEnumerable<(string Name, int Offset, FieldKind Kind)> FixedFields(Layout layout, string prefix, int start)
    {
        foreach (Field field in layout.Fields)
        {
            int offset = start + field.Offset;
            if (field.Kind == FieldKind.Fixed)
            {
                Layout child = layout.Children[field.Child];
                for (int i = 0; i < child.Count; i++)
                    foreach (var nested in FixedFields(child, $"{prefix}{field.Name}[{i}].", offset + i * child.Stride))
                        yield return nested;
            }
            else if (field.Kind != FieldKind.Dynamic)
                yield return (prefix + field.Name, offset, field.Kind);
        }
    }

    private static T Number<T>(JsonElement owner, string name, Func<JsonElement, T> read) =>
        owner.TryGetProperty(name, out var value) ? Read(name, value, read) : throw new InvalidDataException($"Missing '{name}'.");

    /* The JSON reader says only that a value has another type or is too large, not which field it was. */
    private static T Read<T>(string name, JsonElement value, Func<JsonElement, T> read)
    {
        try
        {
            return read(value);
        }
        catch (Exception error) when (error is InvalidOperationException or FormatException or OverflowException)
        {
            throw new InvalidDataException($"'{name}' cannot have the value {(value.ValueKind is JsonValueKind.Array or JsonValueKind.Object ? "of a list" : value.GetRawText())}.", error);
        }
    }

    private static uint UInt(JsonElement element)
    {
        if (element.ValueKind == JsonValueKind.Number)
            return element.GetUInt32();
        string text = element.GetString()!;
        return text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            ? uint.Parse(text.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture)
            : uint.Parse(text, CultureInfo.InvariantCulture);
    }

    private static int AppendString(MemoryStream data, string text)
    {
        if (text.Contains('\0'))
            throw new InvalidDataException("Settings strings cannot contain NUL.");
        byte[] encoded = Encoding.UTF8.GetBytes(text);
        int at = Reserve(data, checked(encoded.Length + 1), 1);
        encoded.CopyTo(data.GetBuffer(), at);
        return at;
    }

    private static int Reserve(MemoryStream buffer, int bytes, int alignment)
    {
        int position = Align((int)buffer.Length, alignment);
        int end = checked(position + bytes);
        if (end > DataLimit)
            throw new InvalidDataException("Settings data exceeds 128 MiB.");
        buffer.SetLength(end);
        return position;
    }

    private static int Align(int value, int alignment) => checked((value + alignment - 1) & -alignment);
    private static uint FloatBits(JsonElement value) => FloatBits(value.GetSingle());
    private static uint FloatBits(float value) => float.IsFinite(value)
        ? BitConverter.SingleToUInt32Bits(value) : throw new InvalidDataException("Settings floats must be finite.");
    private static void U16(Span<byte> b, int p, ushort v) => BinaryPrimitives.WriteUInt16LittleEndian(b[p..], v);
    private static void U32(Span<byte> b, int p, uint v) => BinaryPrimitives.WriteUInt32LittleEndian(b[p..], v);
}
