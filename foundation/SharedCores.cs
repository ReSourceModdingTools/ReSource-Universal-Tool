using System.Collections.Generic;
using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;

// The parallel loops of RUT's .NET tools: 1 pool for the whole program, that takes jobs 1 by 1. Loops inside jobs use
// the same pool. It works on the cores that the account of this PC gives it (resource_model/core_account.py), asks
// again while it runs, and gives a core back as soon as no job is ready for it.
internal static class SharedCores
{
    private sealed class Loop(int count, Func<object?> local, Action<int, object?> body)
    {
        public readonly Func<object?> Local = local;
        public readonly Action<int, object?> Body = body;
        public int Next, Helpers, Coming; // helpers: threads that were sent to it; coming: those that have not arrived
        public long Done, Ticks;           // jobs that ended and the time they took together
        public int Count = count; // becomes smaller when a job fails: what has not begun is left out
        public readonly List<(int Index, Exception Error)> Errors = [];
        public bool Ready => Next < Count;
        public int Open => Math.Max(0, Count - Next - Coming);

        // 1 job at a time. Only jobs far shorter than handing 1 over go together, as many as last Turn.
        public int Take()
        {
            int many = Done > 0 ? (int)Math.Clamp(Turn * Done / Math.Max(1, Ticks), 1, 1 + (Count - Next) / (4 * SharedCores.Count)) : 1;
            Next += many;
            return many;
        }
    }

    private static readonly long Turn = Stopwatch.Frequency / 5000; // 0.2 ms
    private static readonly object Gate = new();
    private static readonly List<Loop> Loops = []; // with jobs that have not begun
    private static int atWork, held, peak;         // threads with a job; cores the account gave
    private static long jobsDone;
    private static bool watched;
    [ThreadStatic] private static bool inJob;

    // Cores this program may use.
    public static int Count { get; private set; } = Limit();
    // A smaller number that the user asked for.
    public static void AtMost(int cores) => Count = Math.Clamp(cores, 1, Count);
    // For tests: the most jobs at the same time so far, and how many have ended.
    public static (int Peak, long Jobs) Seen { get { lock (Gate) return (peak, jobsDone); } }

    private static int Limit()
    {
        int cores = Environment.ProcessorCount; // knows the affinity
        return int.TryParse(Environment.GetEnvironmentVariable("RESOURCE_UNIVERSAL_CPU_LIMIT"), out int own) && own > 0
            ? Math.Min(own, cores) : cores;
    }

    public static void For(int count, Action<int> body) => Run(new Loop(count, () => null, (index, _) => body(index)));

    // local: something each thread keeps for all its jobs of this loop, a buffer for example.
    public static void For<T>(int count, Func<T> local, Action<int, T> body) =>
        Run(new Loop(count, () => local(), (index, own) => body(index, (T)own!)));

    public static void ForEach<T>(IEnumerable<T> items, Action<T> body)
    {
        var all = items as IReadOnlyList<T> ?? items.ToArray();
        For(all.Count, index => body(all[index]));
    }

    // Different jobs side by side.
    public static void Together(params Action[] jobs) => For(jobs.Length, index => jobs[index]());

    private static void Run(Loop loop)
    {
        if (loop.Count <= 0)
            return;
        bool outer = !inJob;
        lock (Gate)
        {
            if (outer)
                atWork++; // the thread that asks always works; inside a job it is counted already
            if (loop.Count > 1)
                Loops.Add(loop);
            Share();
        }
        inJob = true;
        try
        {
            Work(loop, helper: false);
        }
        finally
        {
            inJob = !outer;
            lock (Gate)
            {
                Loops.Remove(loop);
                // Jobs that other threads still have: the core of this one is free for other work meanwhile.
                if (loop.Helpers > 0)
                {
                    atWork--;
                    Share();
                    while (loop.Helpers > 0)
                        Monitor.Wait(Gate);
                    atWork++;
                }
                if (outer)
                    atWork--;
                Share();
            }
        }
        if (loop.Errors.Count > 0)
            throw new AggregateException(loop.Errors.OrderBy(one => one.Index).Select(one => one.Error));
    }

    private static void Work(Loop loop, bool helper)
    {
        object? own = null;
        bool made = false;
        for (;;)
        {
            int index, end;
            lock (Gate)
            {
                if (!loop.Ready || (helper && atWork > Math.Max(1, held)))
                    return;
                index = loop.Next;
                end = index + loop.Take();
                if (!loop.Ready)
                    Loops.Remove(loop);
                peak = Math.Max(peak, atWork);
            }
            long began = Stopwatch.GetTimestamp();
            int first = index;
            try
            {
                if (!made)
                {
                    own = loop.Local();
                    made = true;
                }
                for (; index < end; index++)
                    loop.Body(index, own);
            }
            catch (Exception error)
            {
                lock (Gate)
                {
                    loop.Errors.Add((index, error));
                    loop.Count = Math.Min(loop.Count, loop.Next);
                    Loops.Remove(loop);
                }
            }
            lock (Gate)
            {
                jobsDone += index - first;
                loop.Done += end - first;
                loop.Ticks += Stopwatch.GetTimestamp() - began;
            }
        }
    }

    // A thread of the pool: the newest loop first, because the job that made it waits for it.
    private static void Help(Loop loop)
    {
        inJob = true;
        lock (Gate)
            loop.Coming--;
        for (;;)
        {
            Work(loop, helper: true);
            lock (Gate)
            {
                if (--loop.Helpers == 0)
                    Monitor.PulseAll(Gate);
                if (Loops.Count == 0 || atWork > Math.Max(1, held))
                {
                    atWork--;
                    Share();
                    inJob = false;
                    return;
                }
                loop = Loops[^1];
                loop.Helpers++;
            }
        }
    }

    // Asks for the cores that the waiting jobs could use and gives back the others. With the gate held.
    private static void Share()
    {
        long waiting = 0;
        foreach (var loop in Loops)
            waiting += loop.Open;
        int wanted = (int)Math.Min(Count, atWork + waiting);
        if (wanted != held || wanted > atWork)
            held = CoreAccount.Hold(wanted);
        for (int free = Math.Min(held, wanted) - atWork; free > 0; free--)
        {
            if (Loops.FindLast(one => one.Open > 0) is not { } loop)
                break;
            loop.Helpers++;
            loop.Coming++;
            atWork++;
            ThreadPool.UnsafeQueueUserWorkItem(static one => Help(one), loop, preferLocal: false);
        }
        if (Loops.Count > 0 && !watched && Count > 1)
        {
            watched = true;
            ThreadPool.GetMinThreads(out int workers, out int others);
            if (workers < Count)
                ThreadPool.SetMinThreads(Count, others);
            new Thread(Watch) { IsBackground = true, Name = "rut-cores" }.Start();
        }
    }

    // Cores that come free, or that others are entitled to, while jobs run that take long.
    private static void Watch()
    {
        for (;;)
        {
            Thread.Sleep(50);
            lock (Gate)
            {
                if (Loops.Count == 0)
                {
                    watched = false;
                    return;
                }
                Share();
            }
        }
    }
}

// The .NET half of core_account.py and of CoreAccount in engine/resource_pool.cpp: the same shared memory, the same rules.
internal static unsafe class CoreAccount
{
    private const int Words = 8192, Ring = 1024, Row = 5, Starts = 11, First = Starts + Ring,
        End = First + (Words - First) / Row * Row;
    // Milliseconds: what a measurement covers at least, how long the latest is used, and how long a holder is waited for.
    private const ulong Version = 1, Window = 500, Fresh = 100;
    private const int Patience = 10000;
    private static readonly ulong Own = (ulong)Environment.ProcessId;
    private static ulong* words;
    private static Mutex? mutex;
    private static bool opened, warned, listed;
    private static int had;
    private static readonly List<IDisposable> Kept = [];

    private static bool Open()
    {
        if (!opened)
        {
            opened = true;
            if (!OperatingSystem.IsWindows())
                return false;
            string name = @"Local\rut-cores-1" + Environment.GetEnvironmentVariable("RUT_ACCOUNT");
            try
            {
                var memory = MemoryMappedFile.CreateOrOpen(name, Words * sizeof(ulong));
                var view = memory.CreateViewAccessor(0, Words * sizeof(ulong));
                Kept.AddRange([memory, view]);
                mutex = new Mutex(false, name + "-lock");
                words = (ulong*)view.SafeMemoryMappedViewHandle.DangerousGetHandle();
                AppDomain.CurrentDomain.ProcessExit += (_, _) => Hold(0);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or WaitHandleCannotBeOpenedException)
            {
                Warn("The account of cores cannot be opened (" + error.Message + ")");
            }
        }
        return words != null;
    }

    private static void Warn(string why)
    {
        if (!warned)
            Console.Error.WriteLine("warning: " + why + ": this process works without it.");
        warned = true;
    }

    // Takes up to this many cores and returns how many this process has now. 1 caller at a time (SharedCores.Gate).
    public static int Hold(int wanted)
    {
        if (wanted == 0 && had == 0)
            return 0;
        if (!Open())
            return wanted;
        try
        {
            if (!mutex!.WaitOne(Patience))
            {
                Warn($"Another program held the account of cores for {Patience / 1000} s");
                return wanted;
            }
        }
        catch (AbandonedMutexException)
        {
            // A holder that died gives it over as well; each change is complete in 1 number.
        }
        try
        {
            if (words[0] == 0)
                words[0] = Version;
            if (words[0] != Version)
                return wanted;
            ulong* own = OwnRow();
            if (own == null)
            {
                Warn($"The account of cores has no place left for process {Own}");
                return wanted;
            }
            ulong cores = Math.Max(1, GetActiveProcessorCount(0xFFFF)), want = (ulong)wanted;
            if (want > own[4])
            {
                double? busy = null;
                ulong groups = Others().Groups;
                if (want > Math.Max(1, cores / groups))
                {
                    busy = Measure(cores); // it also removes the programs that ended
                    groups = Others().Groups;
                }
                ulong part = Math.Max(1, cores / groups);
                while (own[4] < want && (own[4] == 0 || own[4] < part || busy + 1 <= cores))
                {
                    if (own[4] >= part)
                    {
                        words[Starts + (int)(words[10] % Ring)] = (ulong)Environment.TickCount64;
                        beyond.Enqueue(words[10]);
                        words[10]++;
                        busy++;
                    }
                    own[4]++;
                }
            }
            else
            {
                // Jobs that have ended use no core any more. Left in, short jobs made a PC with free cores look full.
                for (ulong ended = want == 0 ? (ulong)beyond.Count : own[4] - want; ended > 0 && beyond.TryDequeue(out ulong number); ended--)
                    if (number + Ring > words[10])
                        words[Starts + (int)(number % Ring)] = 0;
                own[4] = want;
            }
            if (own[4] != 0)
            {
                // Others took the parts they are entitled to: what this process has beyond its own goes back for them.
                var (groups, all) = Others();
                ulong part = Math.Max(1, cores / groups);
                if (own[4] > part && all > cores)
                    own[4] -= Math.Min(own[4] - part, all - cores);
            }
            had = (int)own[4];
            if (had == 0)
                own[0] = 0;
            return had;
        }
        finally
        {
            mutex!.ReleaseMutex();
        }
    }

    private static readonly Queue<ulong> beyond = new(); // the numbers of this program's starts beyond its part, whose jobs are at work

    private static ulong* OwnRow()
    {
        for (bool again = true; ; again = false)
        {
            ulong* free = null;
            for (int at = First; at < End; at += Row)
            {
                if (words[at] == Own)
                {
                    if (listed)
                        return words + at;
                    words[at] = 0; // of an ended process that had the same number
                }
                if (words[at] == 0 && free == null)
                    free = words + at;
            }
            if (free != null)
            {
                free[1] = Born(Own, out _) ?? 0;
                free[2] = Own;
                free[3] = Above();
                free[4] = 0;
                free[0] = Own; // last: the row counts from here on
                listed = true;
                return free;
            }
            if (!again)
                return null;
            RemoveEnded();
        }
    }

    // Cores in use from the older to the latest measurement, with the part of the newest starts it could not see yet.
    private static double? Measure(ulong cores)
    {
        ulong* older = words + 1, newer = words + 4, latest = words + 7;
        ulong now = (ulong)Environment.TickCount64;
        if (now - latest[0] >= Fresh)
        {
            if (!GetSystemTimes(out ulong idle, out ulong kernel, out ulong user))
                return null;
            (latest[0], latest[1], latest[2]) = (now, idle, kernel + user);
            if (now - newer[0] > 4 * Window) // nobody looked for a while: what was then says nothing about now
            {
                Copy(latest, older);
                Copy(latest, newer);
            }
            else if (now - newer[0] >= Window)
            {
                Copy(newer, older);
                Copy(latest, newer);
                RemoveEnded();
            }
        }
        ulong began = older[0];
        if (began == 0 || latest[0] < began + Window || latest[2] <= older[2])
            return null;
        double used = cores * (1 - ((double)latest[1] - older[1]) / (latest[2] - older[2]));
        for (int n = 0; n < Ring; n++)
            if (words[Starts + n] is var at && at > began)
                used += Math.Min(1, (double)(at - began) / (latest[0] - began));
        return used;
    }

    private static void Copy(ulong* from, ulong* to) => (to[0], to[1], to[2]) = (from[0], from[1], from[2]);

    private static void RemoveEnded()
    {
        for (int at = First; at < End; at += Row)
            if (words[at] != 0 && Born(words[at], out _) is ulong time && time != words[at + 1])
                words[at] = 0;
    }

    // The groups of programs that share the cores, with this one, and the jobs they all have at work.
    private static (ulong Groups, ulong Jobs) Others()
    {
        HashSet<ulong> waitedFor = [], groups = [], waiting = [];
        for (int at = First; at < End; at += Row)
            if (words[at] != 0 && words[at + 4] != 0)
            {
                waitedFor.Add(words[at + 3]);
                groups.Add(words[at + 2]);
            }
        ulong jobs = 0;
        for (int at = First; at < End; at += Row)
            if (words[at] != 0 && words[at + 4] != 0)
            {
                // A group that only waits for the programs it started needs no part of its own.
                if (waitedFor.Contains(words[at]))
                    waiting.Add(words[at + 2]);
                jobs += words[at + 4] - (words[at + 3] != 0 ? 1ul : 0); // the program above counts the 1 job that this program is
            }
        groups.ExceptWith(waiting);
        groups.Add(Own);
        return ((ulong)groups.Count, jobs);
    }

    // The nearest program above this one that is at work.
    private static ulong Above()
    {
        var working = new HashSet<ulong>();
        for (int at = First; at < End; at += Row)
            if (words[at] != 0 && words[at + 4] != 0 && words[at + 2] != Own)
                working.Add(words[at]);
        ulong? time = Born(Own, out ulong parent);
        for (var seen = new HashSet<ulong> { Own }; working.Count > 0 && parent != 0 && seen.Add(parent);)
        {
            ulong pid = parent;
            ulong? own = Born(pid, out parent);
            if (own is null || time is null || own == 0 || own > time)
                break; // gone, and the number belongs to another program now
            if (working.Contains(pid))
                return pid;
            time = own;
        }
        return 0;
    }

    // Creation time of a running process, 0 when it is gone, null when the system does not tell.
    private static ulong? Born(ulong pid, out ulong parent)
    {
        parent = 0;
        nint process = OpenProcess(0x101000, false, (uint)pid); // limited query and wait
        if (process == 0)
            return Marshal.GetLastWin32Error() == 87 ? 0 : null;
        try
        {
            nint* basic = stackalloc nint[6]; // PROCESS_BASIC_INFORMATION: the last one is the process that started it
            if (NtQueryInformationProcess(process, 0, basic, (uint)(6 * sizeof(nint)), null) >= 0)
                parent = (ulong)basic[5];
            if (WaitForSingleObject(process, 0) == 0)
                return 0;
            return GetProcessTimes(process, out ulong created, out _, out _, out _) ? created : null;
        }
        finally
        {
            CloseHandle(process);
        }
    }

    [DllImport("kernel32")]
    private static extern uint GetActiveProcessorCount(ushort group);
    [DllImport("kernel32")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetSystemTimes(out ulong idle, out ulong kernel, out ulong user);
    [DllImport("kernel32", SetLastError = true)]
    private static extern nint OpenProcess(uint access, [MarshalAs(UnmanagedType.Bool)] bool inherit, uint pid);
    [DllImport("kernel32")]
    private static extern uint WaitForSingleObject(nint handle, uint milliseconds);
    [DllImport("kernel32")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetProcessTimes(nint process, out ulong created, out ulong exited, out ulong kernel, out ulong user);
    [DllImport("kernel32")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseHandle(nint handle);
    [DllImport("ntdll")]
    private static extern int NtQueryInformationProcess(nint process, int kind, void* data, uint size, uint* needed);
}
