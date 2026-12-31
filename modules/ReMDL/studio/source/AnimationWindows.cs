using System.Globalization;
using System.Text.Json;

/// <summary>A script animation window: a view of one begin event and its end event, if there is one.</summary>
sealed record StudioAnimWindow(bool Server, string Name, string Identifier, string Settings, float Begin, float End,
    int BeginEvent, int? EndEvent);

static partial class StudioCompiler
{
    // Per-entity storage of the engine.
    private const int ActiveWindows = 8;
    private const int WindowIdentifierBytes = 64;

    /// <summary>The window events by engine ID, from the event list that RUT shows
    /// (foundation/profiles/remdl/animation-events.json).</summary>
    private static readonly Lazy<Dictionary<int, (bool Server, bool Begin)>> WindowEventIds = new(() =>
    {
        const string name = "animation-events.json";
        using Stream file = typeof(StudioCompiler).Assembly.GetManifestResourceStream(name)
            ?? throw new InvalidDataException($"{name} is missing from the ReMDL program.");
        using var document = JsonDocument.Parse(file);
        return document.RootElement.GetProperty("events").EnumerateArray()
            .Where(item => item.TryGetProperty("window", out _))
            .ToDictionary(item => item.GetProperty("id").GetInt32(),
                item => (item.GetProperty("side").GetString() == "server",
                    item.GetProperty("window").GetString() == "begin"));
    });

    /// <summary>Side and kind of a window event, by engine ID or by the name that the engine maps to that ID.</summary>
    private static (bool Server, bool Begin)? WindowEventKind(StudioAnimEvent item)
    {
        if (!string.IsNullOrEmpty(item.Name))
        {
            const string stem = "_SCRIPT_ANIM_WINDOW_";
            int at = item.Name.IndexOf(stem, StringComparison.OrdinalIgnoreCase);
            if (at < 0)
                return null;
            string kind = item.Name[(at + stem.Length)..];
            bool begin = kind.Equals("BEGIN", StringComparison.OrdinalIgnoreCase);
            if (!begin && !kind.Equals("END", StringComparison.OrdinalIgnoreCase))
                return null;
            return (!item.Name[..at].EndsWith("_CL", StringComparison.OrdinalIgnoreCase), begin);
        }
        return WindowEventIds.Value.TryGetValue(item.Id, out var known) ? known : null;
    }

    private static string[] WindowWords(string options) =>
        options.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);

    /// <summary>Pairs begin and end events by side and window name. Events that form no window are left out.</summary>
    private static StudioAnimWindow[] ReadAnimationWindows(IReadOnlyList<StudioAnimEvent> events)
    {
        var windows = new List<StudioAnimWindow>();
        var open = new Dictionary<(bool Server, string Name), int>();
        // Ends come first at an equal cycle: one window may close where the next with the same name opens.
        foreach (int index in Enumerable.Range(0, events.Count).Where(i => WindowEventKind(events[i]) is not null)
            .OrderBy(i => events[i].Cycle).ThenBy(i => WindowEventKind(events[i])!.Value.Begin))
        {
            var item = events[index];
            var (server, begin) = WindowEventKind(item)!.Value;
            string[] words = WindowWords(item.Options);
            if (words.Length == 0)
                continue;
            var key = (server, words[0]);
            if (begin)
            {
                if (words.Length < 3)
                    continue;
                open[key] = windows.Count;
                windows.Add(new StudioAnimWindow(server, words[0], words[1], string.Join(' ', words[2..]),
                    item.Cycle, 1, index, null));
            }
            else if (open.Remove(key, out int window))
                windows[window] = windows[window] with { End = item.Cycle, EndEvent = index };
        }
        return windows.ToArray();
    }

    /// <summary>Writes edited windows back into the events they came from; all other events stay as they are.</summary>
    private static StudioAnimEvent[] WriteAnimationWindows(IReadOnlyList<StudioAnimEvent> events,
        IEnumerable<StudioAnimWindow> windows)
    {
        var result = events.ToArray();
        foreach (var window in windows)
        {
            string begin = $"{window.Name} {window.Identifier} {window.Settings}";
            ValidateEventOptions(begin);
            var first = result[window.BeginEvent];
            // Unchanged words keep the original text, including its spacing.
            result[window.BeginEvent] = first with
            {
                Cycle = window.Begin,
                Options = WindowWords(first.Options).SequenceEqual(WindowWords(begin)) ? first.Options : begin
            };
            if (window.EndEvent is not int end)
                continue;
            string[] words = WindowWords(result[end].Options);
            result[end] = result[end] with
            {
                Cycle = window.End,
                Options = words[0] == window.Name ? result[end].Options
                    : string.Join(' ', words[1..].Prepend(window.Name))
            };
        }
        return result;
    }

    /// <summary>Checks the engine's window storage and reports events that open or close nothing.</summary>
    private static void CheckAnimationWindows(string sequence, IReadOnlyList<StudioAnimEvent> events, int frames)
    {
        var windows = ReadAnimationWindows(events);
        string Frame(float cycle) =>
            (cycle * Math.Max(0, frames - 1)).ToString("0.###", CultureInfo.InvariantCulture);
        foreach (var window in windows)
        {
            if (window.Identifier.Length >= WindowIdentifierBytes)
                throw new FormatException($"{sequence}: window {window.Name} has a {window.Identifier.Length}-byte "
                    + $"identifier. The engine holds {WindowIdentifierBytes - 1}.");
            // Opening a name that is already active is a transition and takes no second slot.
            int active = windows.Where(other => other.Server == window.Server && other.Begin <= window.Begin
                && (other.End > window.Begin || other == window)).Select(other => other.Name).Distinct().Count();
            if (active > ActiveWindows)
                throw new FormatException($"{sequence}: {active} {(window.Server ? "server" : "client")} animation "
                    + $"windows are active at frame {Frame(window.Begin)}. The engine holds {ActiveWindows}.");
        }
        var paired = windows.Select(window => window.BeginEvent)
            .Concat(windows.Where(window => window.EndEvent is not null).Select(window => window.EndEvent!.Value))
            .ToHashSet();
        for (int i = 0; i < events.Count; i++)
            if (!paired.Contains(i) && WindowEventKind(events[i]) is { } kind)
                Console.Error.WriteLine($"Warning: {sequence}: the animation window "
                    + (kind.Begin ? "begin event needs a name, an identifier and a settings asset"
                        : "end event has no matching begin")
                    + $" at frame {Frame(events[i].Cycle)}: \"{events[i].Options}\". It is kept as a raw event.");
    }

    /// <summary>
    /// Removes script animation windows for a target without them and lists each loss. A numeric ID counts only as
    /// part of a complete window, because the same number can be another event on that target.
    /// </summary>
    private static StudioAsset OmitAnimationWindows(StudioAsset asset) => asset with
    {
        Clips = asset.Clips.Select(clip =>
        {
            if (clip.Events is not { Length: > 0 } events)
                return clip;
            var windows = ReadAnimationWindows(events);
            var removed = windows.Select(window => window.BeginEvent)
                .Concat(windows.Where(window => window.EndEvent is not null).Select(window => window.EndEvent!.Value))
                .Concat(Enumerable.Range(0, events.Length).Where(i => !string.IsNullOrEmpty(events[i].Name)
                    && WindowEventKind(events[i]) is not null))
                .ToHashSet();
            // Apex events can be longer than TF|2 stores. They mean nothing to TF|2 and must not stop the model.
            int[] tooLong = Enumerable.Range(0, events.Length).Where(i => !removed.Contains(i)
                && events[i].Options.Length >= SequenceEventOptionCapacity(53)).ToArray();
            if (tooLong.Length != 0)
                Note($"{clip.Name} loses {tooLong.Length} events with a text longer than TF|2 stores.");
            if (removed.Count + tooLong.Length == 0)
                return clip;
            foreach (int i in removed.Order())
                Console.Error.WriteLine(FormattableString.Invariant(
                    $"Warning: {clip.Name}: animation window event omitted at cycle {events[i].Cycle:R}: ")
                    + $"\"{events[i].Options}\". The target has no script animation windows.");
            removed.UnionWith(tooLong);
            return clip with { Events = events.Where((_, i) => !removed.Contains(i)).ToArray() };
        }).ToArray()
    };
}
