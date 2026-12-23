using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace ReSource.StudioGui;

internal sealed record ThemePalette(
    Color Ink, Color Muted, Color Accent, Color Canvas, Color PanelSurface, Color FieldSurface,
    Color Border, Color Selection, Color Terminal, Color OutputText, Color ErrorText, Color AccentText)
{
    internal bool IsDark => Canvas.GetBrightness() < 0.5;
}

internal sealed record AppearanceTheme(string Name, ThemePalette Palette);

internal sealed record AppearanceSettings(string Theme, string FontFamily, int FontSize, AppearanceTheme[] CustomThemes)
{
    internal const string DefaultFontFamily = "Segoe UI";
    internal const int DefaultFontSize = 10;
    internal const int MinimumFontSize = 9;
    internal const int MaximumFontSize = 14;

    internal static readonly AppearanceTheme[] Presets =
    [
        new("Dark", new ThemePalette(
            Color.FromArgb(232, 239, 251), Color.FromArgb(172, 187, 210), Color.FromArgb(62, 91, 211),
            Color.FromArgb(21, 26, 37), Color.FromArgb(29, 36, 51), Color.FromArgb(39, 49, 68),
            Color.FromArgb(84, 101, 132), Color.FromArgb(52, 73, 121), Color.FromArgb(13, 19, 31),
            Color.FromArgb(212, 227, 250), Color.FromArgb(255, 188, 164), Color.White)),
        new("Light", new ThemePalette(
            Color.FromArgb(27, 38, 54), Color.FromArgb(68, 86, 109), Color.FromArgb(45, 72, 183),
            Color.FromArgb(245, 247, 251), Color.FromArgb(232, 238, 248), Color.White,
            Color.FromArgb(133, 153, 183), Color.FromArgb(199, 216, 251), Color.FromArgb(225, 232, 245),
            Color.FromArgb(33, 50, 75), Color.FromArgb(143, 35, 16), Color.White)),
        new("Slate", new ThemePalette(
            Color.FromArgb(232, 245, 242), Color.FromArgb(174, 202, 195), Color.FromArgb(94, 205, 173),
            Color.FromArgb(24, 33, 36), Color.FromArgb(32, 45, 50), Color.FromArgb(40, 56, 61),
            Color.FromArgb(91, 124, 126), Color.FromArgb(49, 90, 85), Color.FromArgb(15, 25, 27),
            Color.FromArgb(204, 230, 222), Color.FromArgb(255, 188, 164), Color.FromArgb(18, 43, 36)))
    ];

    private static readonly AppearanceSettings Defaults = new(Presets[0].Name, DefaultFontFamily, DefaultFontSize, []);
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true,
        Converters = { new ThemeColorConverter() }
    };

    internal static AppearanceSettings Current { get; set; } = Defaults;
    internal IEnumerable<AppearanceTheme> Themes => Presets.Concat(CustomThemes);
    internal ThemePalette Palette =>
        (Themes.FirstOrDefault(theme => SameName(theme.Name, Theme)) ?? Presets[0]).Palette;

    private static string SettingsPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "ReSource", "ReMDL", "appearance.json");

    // Settings saved before the ReMDL rename keep loading until the next save writes SettingsPath.
    private static string LegacySettingsPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "ReSource", /*kRenamed*/"StudioMDL", "appearance.json");

    internal static bool SameName(string? first, string? second) =>
        string.Equals(first, second, StringComparison.OrdinalIgnoreCase);

    internal static AppearanceSettings Load()
    {
        try
        {
            string path = File.Exists(SettingsPath) || !File.Exists(LegacySettingsPath)
                ? SettingsPath : LegacySettingsPath;
            var settings = JsonSerializer.Deserialize<AppearanceSettings>(File.ReadAllText(path), JsonOptions);
            if (settings is null)
                return Defaults;

            var names = new HashSet<string>(Presets.Select(theme => theme.Name), StringComparer.OrdinalIgnoreCase);
            AppearanceTheme[] themes = (settings.CustomThemes ?? [])
                .Where(theme => theme is { Palette: not null } && !string.IsNullOrWhiteSpace(theme.Name)
                    && names.Add(theme.Name))
                .ToArray();
            return settings with
            {
                Theme = settings.Theme is not null && names.Contains(settings.Theme) ? settings.Theme : Defaults.Theme,
                FontFamily = string.IsNullOrWhiteSpace(settings.FontFamily) ? DefaultFontFamily : settings.FontFamily,
                FontSize = settings.FontSize == 0 ? DefaultFontSize
                    : Math.Clamp(settings.FontSize, MinimumFontSize, MaximumFontSize),
                CustomThemes = themes
            };
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            return Defaults;
        }
    }

    internal void Save()
    {
        string path = SettingsPath;
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        string temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllText(temporary, JsonSerializer.Serialize(this, JsonOptions));
            File.Move(temporary, path, overwrite: true);
        }
        finally
        {
            try { File.Delete(temporary); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        }
    }

    private sealed class ThemeColorConverter : JsonConverter<Color>
    {
        public override Color Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options)
        {
            if (reader.TokenType != JsonTokenType.Number || !reader.TryGetInt32(out int rgb)
                || rgb is < 0 or > 0xFFFFFF)
                throw new JsonException("Expected an RGB color.");

            return Color.FromArgb(rgb | unchecked((int)0xFF000000));
        }

        public override void Write(Utf8JsonWriter writer, Color color, JsonSerializerOptions options) =>
            writer.WriteNumberValue(color.ToArgb() & 0xFFFFFF);
    }
}
