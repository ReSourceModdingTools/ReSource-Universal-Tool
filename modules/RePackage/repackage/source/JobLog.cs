using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Text;

// Writes the lines of RUT's job log (foundation/scripts/rut_job_log.py) when RUT started this program. Without its variable nothing happens.
internal static class JobLog
{
    private static readonly FileStream? Log = Open();
    private static readonly object Gate = new();

    internal static bool Active => Log is not null;

    private static FileStream? Open()
    {
        string? folder = Environment.GetEnvironmentVariable("RUT_JOB_LOG");
        if (string.IsNullOrEmpty(folder) || !OperatingSystem.IsWindows())
            return null;
        try
        {
            // The right to append only: Windows then puts each write at the end, whichever process it comes from.
            return new FileInfo(Path.Combine(folder, "job.log")).Create(FileMode.OpenOrCreate, FileSystemRights.AppendData | FileSystemRights.Synchronize,
                FileShare.ReadWrite | FileShare.Delete, 1, FileOptions.None, null);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            return null; // A log that cannot be written never stops a build.
        }
    }

    private static string Quoted(string text) => text.ReplaceLineEndings(" ").Replace('"', '\'');

    private static void Write(string mark, string text)
    {
        if (Log is null)
            return;
        string head = $"{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff}\t{mark}\t{Environment.ProcessId}\t";
        var lines = new StringBuilder();
        foreach (string line in text.ReplaceLineEndings("\n").Split('\n'))
            lines.Append(head).Append(line).Append('\n');
        try
        {
            lock (Gate)
                Log.Write(Encoding.UTF8.GetBytes(lines.ToString()));
        }
        catch (IOException)
        {
        }
    }

    internal static void Step(string name, int total) => Write("step", $"\"{Quoted(name)}\" {total}");

    internal static void Info(string text) => Write("info", text);

    // Runs 1 part of the work and tells how long it took and how many cores worked.
    internal static void Timed(string part, Action work)
    {
        if (Log is null)
        {
            work();
            return;
        }
        long start = Stopwatch.GetTimestamp();
        TimeSpan busy = Environment.CpuUsage.TotalTime;
        work();
        double wall = Stopwatch.GetElapsedTime(start).TotalSeconds, cpu = (Environment.CpuUsage.TotalTime - busy).TotalSeconds;
        Info(string.Create(System.Globalization.CultureInfo.InvariantCulture, $"{part}: {wall:0.00} s, {cpu / Math.Max(wall, 1e-6):0.0} cores"));
    }

    // Runs the work on 1 asset between its start and end line. note describes the asset once it is ready.
    internal static void Item(string kind, int number, int total, string name, Action work, Func<string?>? note = null)
    {
        if (Log is null)
        {
            work();
            return;
        }
        string head = $"{Quoted(kind)}{(total > 0 ? $" {number}/{total}" : "")} \"{Quoted(name)}\"";
        Write("start", head);
        long start = Stopwatch.GetTimestamp();
        string Took() => string.Create(System.Globalization.CultureInfo.InvariantCulture, $" ({Stopwatch.GetElapsedTime(start).TotalSeconds:0.00} s)");
        try
        {
            work();
        }
        catch (Exception error)
        {
            Write("fail", head + Took() + " " + error.Message.ReplaceLineEndings(" "));
            throw;
        }
        string? details = note?.Invoke();
        Write("done", head + Took() + (string.IsNullOrEmpty(details) ? "" : " " + details));
    }
}
