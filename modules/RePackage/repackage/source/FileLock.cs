// Keeps other RePackage builds from writing a file until it is disposed. Windows removes the lock file with its last
// handle; one that a power cut left behind holds nothing and is taken over.
internal static class FileLock
{
    internal const string Suffix = ".repackage-lock";
    private const int SharingViolation = unchecked((int)0x80070020);

    internal static FileStream Hold(string file)
    {
        try
        {
            return new FileStream(file + Suffix, FileMode.OpenOrCreate, FileAccess.Write, FileShare.None, 1,
                FileOptions.DeleteOnClose);
        }
        catch (IOException error) when (error.HResult == SharingViolation)
        {
            throw new IOException($"Another build is writing {file}. Wait until it has finished, then build again.",
                error.HResult);
        }
        catch (UnauthorizedAccessException error)
        {
            throw new UnauthorizedAccessException(
                $"Windows does not allow writing in {Path.GetDirectoryName(file)}. Choose another output folder, or allow writing there.",
                error);
        }
    }
}
