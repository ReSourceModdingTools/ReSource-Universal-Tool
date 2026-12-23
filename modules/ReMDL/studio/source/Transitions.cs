static partial class StudioCompiler
{
    private const int TransitionNodeCount = 0xfc;
    private const int TransitionLegacyMatrix = 0x100;
    private const int TransitionNames = 0x104;
    private const int TransitionApexRows = 0x10c;
    private const int TransitionMaxNodes = 255;
    private const int TransitionMaxEdges = 65536;

    private static StudioTransitions? ReadTransitionTable(ModelInput model, int version)
    {
        int headerSize = TransitionHeaderSize(version);
        int count = model.I32(TransitionNodeCount);
        if (count == 0)
            return null;
        if (count is < 0 or > TransitionMaxNodes)
            throw new FormatException("Studio model has an invalid transition node count.");

        int namesOffset = model.I32(TransitionNames);
        CheckTransitionOffset(model, namesOffset, count * 4, headerSize);
        var names = new string[count];
        for (int i = 0; i < count; i++)
        {
            int at = model.I32(namesOffset + i * 4);
            CheckTransitionOffset(model, at, 1, headerSize);
            names[i] = model.CString(at);
        }
        ValidateTransitionNames(names);

        byte[] matrix = [];
        int matrixOffset = model.I32(TransitionLegacyMatrix);
        if (matrixOffset != 0 || version == 53)
        {
            CheckTransitionOffset(model, matrixOffset, count * count, headerSize);
            matrix = new byte[count * count];
            for (int i = 0; i < matrix.Length; i++)
            {
                matrix[i] = model.U8(matrixOffset + i);
                if (matrix[i] > count)
                    throw new FormatException("Transition matrix references a missing node.");
            }
        }

        StudioTransitionEdge[][]? rows = null;
        if (version == 54)
        {
            int rowsOffset = model.I32(TransitionApexRows);
            if (rowsOffset != 0)
            {
                CheckTransitionOffset(model, rowsOffset, count * 4, headerSize);
                rows = new StudioTransitionEdge[count][];
                int edgeTotal = 0;
                for (int i = 0; i < count; i++)
                {
                    int row = model.I32(rowsOffset + i * 4);
                    CheckTransitionOffset(model, row, 4, headerSize);
                    int edges = model.I32(row);
                    if (edges < 0 || edges > TransitionMaxEdges - edgeTotal)
                        throw new FormatException("Apex transition graph exceeds its edge limit.");
                    edgeTotal += edges;
                    CheckTransitionOffset(model, row + 4, edges * 4, headerSize);
                    rows[i] = new StudioTransitionEdge[edges];
                    for (int j = 0; j < edges; j++)
                    {
                        int entry = row + 4 + j * 4;
                        ushort destination = model.U16(entry);
                        if (destination == 0 || destination > count)
                            throw new FormatException("Apex transition references a missing destination node.");
                        rows[i][j] = new StudioTransitionEdge(destination, model.U16(entry + 2));
                    }
                }
            }
        }
        return new StudioTransitions(names, matrix, rows);
    }

    private static void WriteTransitionTable(int version, StudioTransitions? transitions, Func<int, int> reserve,
        Action<int, int> writeInt, Action<int, byte> writeByte, Func<string, int> writeString)
    {
        if (transitions is null)
            return;
        TransitionHeaderSize(version);
        string[] names = transitions.Nodes;
        ValidateTransitionNames(names);
        int count = names.Length;
        byte[] matrix = transitions.Matrix;
        if (matrix.Length != 0 && (matrix.Length != count * count || matrix.Any(node => node > count)))
            throw new FormatException("Transition matrix must reference only nodes in the graph.");

        int namesOffset = reserve(count * 4);
        writeInt(TransitionNodeCount, count);
        writeInt(TransitionNames, namesOffset);

        if (version == 53)
        {
            if (matrix.Length == 0)
                throw new FormatException("TF|2 transitions require a dense next-node matrix.");
            int matrixOffset = reserve(matrix.Length);
            writeInt(TransitionLegacyMatrix, matrixOffset);
            for (int i = 0; i < matrix.Length; i++)
                writeByte(matrixOffset + i, matrix[i]);
        }
        else
        {
            StudioTransitionEdge[][]? rows = transitions.ApexRows;
            if (rows is null && matrix.Any(node => node != 0))
                throw new FormatException("Apex transitions require sparse rows with sequence indices.");
            if (rows is not null && rows.Length != count)
                throw new FormatException("Apex transitions require one sparse row per node.");
            int table = reserve(count * 4);
            writeInt(TransitionApexRows, table);
            int edgeTotal = 0;
            for (int i = 0; i < count; i++)
            {
                StudioTransitionEdge[] edges = rows?[i] ?? [];
                if (edges.Length > TransitionMaxEdges - edgeTotal)
                    throw new FormatException("Apex transition graph exceeds its edge limit.");
                edgeTotal += edges.Length;
                int row = reserve(4 + edges.Length * 4);
                writeInt(table + i * 4, row);
                writeInt(row, edges.Length);
                for (int j = 0; j < edges.Length; j++)
                {
                    var edge = edges[j];
                    if (edge.Destination == 0 || edge.Destination > count)
                        throw new FormatException("Apex transition references a missing destination node.");
                    int entry = row + 4 + j * 4;
                    writeByte(entry, (byte)edge.Destination);
                    writeByte(entry + 1, (byte)(edge.Destination >> 8));
                    writeByte(entry + 2, (byte)edge.Sequence);
                    writeByte(entry + 3, (byte)(edge.Sequence >> 8));
                }
            }
        }

        for (int i = 0; i < count; i++)
            writeInt(namesOffset + i * 4, writeString(names[i]));
    }

    private static int TransitionNodeId(StudioTransitions? transitions, string? name)
    {
        if (name is null)
            return 0;
        if (transitions is not null)
        {
            int index = Array.FindIndex(transitions.Nodes,
                value => string.Equals(value, name, StringComparison.OrdinalIgnoreCase));
            if (index >= 0)
                return index + 1;
        }
        throw new FormatException($"Sequence transition references unknown node '{name}'.");
    }

    private static StudioSequenceTransition? ReadSequenceTransition(ModelInput input, int sequence,
        StudioTransitions? transitions)
    {
        int entry = input.I32(checked(sequence + 0x70));
        int exit = input.I32(checked(sequence + 0x74));
        int flags = input.I32(checked(sequence + 0x78));
        float entryPhase = input.F32(checked(sequence + 0x7c));
        float exitPhase = input.F32(checked(sequence + 0x80));
        if (!float.IsFinite(entryPhase) || !float.IsFinite(exitPhase))
            throw new FormatException("Sequence has a non-finite transition phase.");
        if (entry == 0 && exit == 0 && flags == 0 && entryPhase == 0 && exitPhase == 0)
            return null;
        string? GetNode(int id)
        {
            if (id == 0)
                return null;
            if (transitions is null || id < 1 || id > transitions.Nodes.Length)
                throw new FormatException("Sequence transition node ID is outside the local node table.");
            return transitions.Nodes[id - 1];
        }
        return new StudioSequenceTransition(GetNode(entry), GetNode(exit), flags, entryPhase, exitPhase);
    }

    private static int TransitionHeaderSize(int version) => version switch
    {
        53 => 0x2cc,
        54 => 0x224,
        _ => throw new NotSupportedException("Unsupported studio transition table version.")
    };

    private static void CheckTransitionOffset(ModelInput model, int offset, int size, int headerSize)
    {
        if (offset < headerSize)
            throw new FormatException("Studio transition data points into the model header.");
        model.Check(offset, size);
    }

    private static void ValidateTransitionNames(string[] names)
    {
        if (names.Length is < 1 or > TransitionMaxNodes)
            throw new FormatException("Transition graphs require between 1 and 255 names.");
        var unique = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string name in names)
            if (name.Length is < 1 or > 255
                || name.Any(ch => ch is < ' ' or > '~' or '"' or '\\') || !unique.Add(name))
                throw new FormatException("Transition node name is invalid or repeated.");
    }
}
