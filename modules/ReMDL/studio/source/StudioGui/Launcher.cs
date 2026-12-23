using System.Diagnostics;
using System.Text;

namespace ReSource.StudioGui;

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        ApplicationConfiguration.Initialize();
        if (args.Length is 2 or 3 && args[0] == "--self-test")
        {
            string receipt = args[1];
            try
            {
                string[] sample =
                [
                    "compile", "", @"C:\path with spaces\test.qc", @"C:\spaced folder\", "literal&argument", "a\"b"
                ];
                if (!Launcher.Split(string.Join(" ", sample.Select(Launcher.Quote))).SequenceEqual(sample))
                    throw new InvalidOperationException("Argument round-trip failed.");
                using var window = new StudioWindow();
                window.VerifyProfiles();
                window.VerifyFieldLayout();
                window.VerifyReference();
                bool launched = window.VerifyAdjacentCli();
                if (args.Length == 3)
                    window.SavePreview(args[2]);
                AppearanceSettings initial = AppearanceSettings.Current;
                try
                {
                    AppearanceSettings.Current = initial with
                    {
                        FontFamily = "Arial", FontSize = AppearanceSettings.MaximumFontSize
                    };
                    using var largeFontWindow = new StudioWindow();
                    largeFontWindow.VerifyFieldLayout();
                }
                finally
                {
                    AppearanceSettings.Current = initial;
                }
                File.WriteAllText(receipt, "All command fields fit at the default and maximum tested font sizes.\n"
                    + "GUI profiles, optional labels, tooltips, CLI reference, and argument tokenization passed.\n"
                    + (launched
                        ? "CLI reference matches the switches reported by the adjacent ReMDL executable.\n"
                        : "No adjacent CLI available for launch test.\n"));
                return 0;
            }
            catch (Exception error)
            {
                File.WriteAllText(receipt, error.ToString());
                return 1;
            }
        }
        if (args.Length != 0)
            return 1;
        AppearanceSettings.Current = AppearanceSettings.Load();
        StudioWindow.Session? session = null;
        while (true)
        {
            using var window = new StudioWindow(session);
            Application.Run(window);
            if (window.Reopen is not { } next)
                break;
            AppearanceSettings.Current = next.Appearance;
            session = next.Session;
        }
        return 0;
    }
}

internal static class Launcher
{
    internal static Process MakeProcess(string exe, string workingFolder, IEnumerable<string> args)
    {
        var start = new ProcessStartInfo(exe)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true,
            RedirectStandardError = true, WorkingDirectory = workingFolder,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        foreach (string arg in args)
            start.ArgumentList.Add(arg);
        return new Process { StartInfo = start };
    }

    internal static string[] Split(string input)
    {
        var result = new List<string>();
        int cursor = 0;
        while (cursor < input.Length)
        {
            while (cursor < input.Length && char.IsWhiteSpace(input[cursor]))
                cursor++;
            if (cursor == input.Length)
                break;
            var value = new StringBuilder();
            bool inQuotes = false;
            while (cursor < input.Length && (inQuotes || !char.IsWhiteSpace(input[cursor])))
            {
                int slashes = 0;
                while (cursor < input.Length && input[cursor] == '\\')
                {
                    slashes++;
                    cursor++;
                }
                if (cursor < input.Length && input[cursor] == '"')
                {
                    value.Append('\\', slashes / 2);
                    if ((slashes & 1) != 0)
                        value.Append('"');
                    else
                        inQuotes = !inQuotes;
                    cursor++;
                }
                else
                {
                    value.Append('\\', slashes);
                    if (cursor < input.Length && (inQuotes || !char.IsWhiteSpace(input[cursor])))
                        value.Append(input[cursor++]);
                }
            }
            if (inQuotes)
                throw new FormatException("An argument has an unmatched double quote.");
            result.Add(value.ToString());
        }
        return result.ToArray();
    }

    internal static string Quote(string value)
    {
        if (value.Length != 0 && !value.Any(ch => char.IsWhiteSpace(ch) || ch == '"'))
            return value;
        var result = new StringBuilder("\"");
        int slashes = 0;
        foreach (char ch in value)
        {
            if (ch == '\\')
            {
                slashes++;
                continue;
            }
            result.Append('\\', ch == '"' ? slashes * 2 + 1 : slashes).Append(ch);
            slashes = 0;
        }
        return result.Append('\\', slashes * 2).Append('"').ToString();
    }
}
