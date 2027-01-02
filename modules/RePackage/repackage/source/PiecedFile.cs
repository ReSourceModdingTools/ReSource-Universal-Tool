using System.IO.MemoryMappedFiles;

// Writes a file whose size is known beforehand from pieces that each have their place in it, on every core.
// Writes that make a file longer go one after the other in Windows, copies into a mapped view do not.
internal static class PiecedFile
{
    internal delegate void Fill(Span<byte> target);
    internal readonly record struct Piece(long Offset, long Length, Fill Write);

    private const int Share = 4 << 20; // small pieces are written together, large ones in shares of this size

    internal static void Add(List<Piece> pieces, long offset, byte[] bytes)
    {
        for (int at = 0; at < bytes.Length; at += Share)
        {
            int start = at, count = Math.Min(Share, bytes.Length - at);
            pieces.Add(new(offset + start, count, target => bytes.AsSpan(start, count).CopyTo(target)));
        }
    }

    // What no piece covers is zero.
    internal static void Write(string path, long size, IReadOnlyList<Piece> pieces)
    {
        using var output = new OutputFile(path);
        output.SetLength(size);
        if (size == 0)
            return;
        var shares = new List<(int First, int End)>();
        long room = 0;
        for (int i = 0; i < pieces.Count; i++)
        {
            Piece piece = pieces[i];
            if (piece.Offset < 0 || piece.Length < 0 || piece.Length > int.MaxValue || piece.Offset > size - piece.Length)
                throw new IOException($"A part of '{Path.GetFileName(path)}' lies outside the file.");
            if (shares.Count == 0 || room < piece.Length)
            {
                shares.Add((i, i));
                room = Share;
            }
            shares[^1] = shares[^1] with { End = i + 1 };
            room -= piece.Length;
        }
        using (var map = MemoryMappedFile.CreateFromFile(output, null, size, MemoryMappedFileAccess.ReadWrite, HandleInheritability.None, leaveOpen: true))
        using (var view = map.CreateViewAccessor(0, size))
        {
            nint start = view.SafeMemoryMappedViewHandle.DangerousGetHandle() + (nint)view.PointerOffset;
            SharedCores.ForEach(shares, share =>
            {
                for (int i = share.First; i < share.End; i++)
                    pieces[i].Write(Target(start, pieces[i]));
            });
            view.Flush();
        }
        output.Flush(flushToDisk: true);
    }

    private static unsafe Span<byte> Target(nint start, Piece piece) => new((byte*)start + piece.Offset, (int)piece.Length);
}
