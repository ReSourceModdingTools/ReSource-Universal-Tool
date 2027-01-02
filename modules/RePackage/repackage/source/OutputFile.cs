// A file RePackage writes. A write that fails because the drive is full says which drive and file.
internal sealed class OutputFile(string path, FileAccess access = FileAccess.ReadWrite)
    : FileStream(path, FileMode.CreateNew, access, FileShare.None)
{
    private const int DiskFull = unchecked((int)0x80070070), HandleDiskFull = unchecked((int)0x80070027);

    // For tests: the bytes that still fit on the drive. Every write after that fails as on a full drive.
    private static long room = long.TryParse(Environment.GetEnvironmentVariable("REPACKAGE_TEST_DISK_BYTES"), out long bytes)
        ? bytes : long.MaxValue;

    private static bool Full(IOException error) => error.HResult is DiskFull or HandleDiskFull;

    private IOException Named(IOException error) => new(
        $"Drive {Path.GetPathRoot(Name)?.TrimEnd('\\')} is full. '{Path.GetFileName(Name)}' was not written.", error.HResult);

    // A FileStream that is inherited from sends every other kind of Write through this one.
    public override void Write(byte[] buffer, int offset, int count)
    {
        try
        {
            if (room != long.MaxValue && Interlocked.Add(ref room, -count) < 0)
                throw new IOException("There is not enough space on the disk.", DiskFull);
            base.Write(buffer, offset, count);
        }
        catch (IOException error) when (Full(error))
        {
            throw Named(error);
        }
    }

    public override void SetLength(long value)
    {
        try
        {
            if (room != long.MaxValue && Interlocked.Add(ref room, Length - value) < 0)
                throw new IOException("There is not enough space on the disk.", DiskFull);
            base.SetLength(value);
        }
        catch (IOException error) when (Full(error))
        {
            throw Named(error);
        }
    }

    public override void WriteByte(byte value) => Write([value], 0, 1);

    public override void Flush(bool flushToDisk)
    {
        try
        {
            base.Flush(flushToDisk);
        }
        catch (IOException error) when (Full(error))
        {
            throw Named(error);
        }
    }

    protected override void Dispose(bool disposing)
    {
        try
        {
            base.Dispose(disposing);
        }
        catch (IOException error) when (Full(error))
        {
            throw Named(error);
        }
    }
}
