static partial class StudioCompiler
{
    private const int ActivityModifierBytes = 8;
    private const int EventOptionsOffset = 12;

    private static void WriteActivityModifiers(int seq, StudioActivityModifier[]? modifiers,
        Func<int, int> reserve, Action<int, int> writeInt, Action<int, byte> writeByte,
        Func<string, int> writeString)
    {
        if (modifiers is not { Length: > 0 })
            return;
        int table = reserve(modifiers.Length * ActivityModifierBytes);
        writeInt(seq + 0xb8, table - seq);
        writeInt(seq + 0xbc, modifiers.Length);
        for (int i = 0; i < modifiers.Length; i++)
        {
            StudioActivityModifier modifier = modifiers[i];
            ValidateBoneName(modifier.Name);
            int row = table + i * ActivityModifierBytes;
            writeInt(row, writeString(modifier.Name) - row);
            writeByte(row + 4, modifier.Negated ? (byte)1 : (byte)0);
        }
    }

    private static void WriteSequenceLabels(int version, int seq, StudioClip clip,
        Func<int, int> reserve, Action<int, int> writeInt, Action<int, byte> writeByte,
        Func<string, int> writeString)
    {
        int eventOptionsBytes = SequenceEventOptionCapacity(version);
        int eventBytes = EventOptionsOffset + eventOptionsBytes + 4;
        if (clip.Activity is { } activity)
        {
            if (activity.Name is not null)
            {
                ValidateBoneName(activity.Name);
                writeInt(seq + 0x08, writeString(activity.Name) - seq);
            }
            writeInt(seq + 0x10, activity.Id);
            writeInt(seq + 0x14, activity.Weight);
        }

        // Apex clips have their modifiers right after the bone weights, see WriteActivityModifiers.
        if (version != 54)
            WriteActivityModifiers(seq, clip.Modifiers, reserve, writeInt, writeByte, writeString);

        if (clip.Events is not { Length: > 0 } events)
            return;
        int eventsLength = events.Length * eventBytes;
        int eventTable = reserve(eventsLength);
        writeInt(seq + 0x18, events.Length);
        writeInt(seq + 0x1c, eventTable - seq);
        // V8 consumers can use this boundary to identify the event row stride.
        if (version == 54 && (clip.Layers?.Length ?? 0) == 0)
            writeInt(seq + 0x98, eventTable + eventsLength - seq);
        for (int i = 0; i < events.Length; i++)
        {
            StudioAnimEvent item = events[i];
            ValidateEventCycle(item.Cycle);
            if (item.Options.Any(ch => ch is '\0' or > '\u00ff'))
                throw new FormatException($"Event {item.Name ?? item.Id.ToString()} of {clip.Name} has characters "
                    + "the game cannot store.");
            if (item.Options.Length >= eventOptionsBytes)
                throw new FormatException($"The text of event {item.Name ?? item.Id.ToString()} of {clip.Name} has "
                    + $"{item.Options.Length} characters. The game stores up to {eventOptionsBytes - 1}.");
            int row = eventTable + i * eventBytes;
            writeInt(row, BitConverter.SingleToInt32Bits(item.Cycle));
            writeInt(row + 4, item.Id);
            writeInt(row + 8, item.Type);
            for (int b = 0; b < item.Options.Length; b++)
                writeByte(row + EventOptionsOffset + b, (byte)item.Options[b]);
            if (item.Name is not null)
            {
                ValidateBoneName(item.Name);
                writeInt(row + EventOptionsOffset + eventOptionsBytes, writeString(item.Name) - row);
            }
        }
    }

    private static (StudioSequenceActivity? Activity, StudioActivityModifier[] Modifiers, StudioAnimEvent[] Events)
        ReadSequenceLabels(ModelInput model, int version, int seq)
    {
        int eventOptionsBytes = SequenceEventOptionCapacity(version);
        int eventBytes = EventOptionsOffset + eventOptionsBytes + 4;
        model.Check(seq, 0xc0);
        int activityNameOffset = model.I32(seq + 0x08);
        string? activityName = activityNameOffset == 0 ? null : model.CString(checked(seq + activityNameOffset));
        int activityId = model.I32(seq + 0x10);
        int activityWeight = model.I32(seq + 0x14);
        if (string.IsNullOrEmpty(activityName))
            activityName = null;
        StudioSequenceActivity? activity = activityName is null && activityId == -1 && activityWeight == 0
            ? null
            : new StudioSequenceActivity(activityName, activityId, activityWeight);

        int modifierCount = model.I32(seq + 0xbc);
        int eventCount = model.I32(seq + 0x18);
        // Every record occupies table bytes in this file, so the file length bounds both counts.
        if (modifierCount < 0 || eventCount < 0 || (long)modifierCount * ActivityModifierBytes > model.Length
            || (long)eventCount * eventBytes > model.Length)
            throw new FormatException("Invalid sequence event or activity modifier count.");

        var modifiers = new StudioActivityModifier[modifierCount];
        if (modifierCount != 0)
        {
            int offset = model.I32(seq + 0xb8);
            if (offset == 0)
                throw new FormatException("Missing activity modifier table.");
            int table = checked(seq + offset);
            model.Check(table, modifierCount * ActivityModifierBytes);
            for (int i = 0; i < modifierCount; i++)
            {
                int row = table + i * ActivityModifierBytes;
                int name = model.I32(row);
                if (name == 0)
                    throw new FormatException("Missing activity modifier name.");
                byte negated = model.U8(row + 4);
                if (negated > 1)
                    throw new FormatException("Invalid activity modifier negate flag.");
                modifiers[i] = new StudioActivityModifier(model.CString(checked(row + name)), negated != 0);
            }
        }

        var events = new List<StudioAnimEvent>();
        if (eventCount != 0)
        {
            int offset = model.I32(seq + 0x1c);
            if (offset == 0)
                throw new FormatException("Missing animation event table.");
            int table = checked(seq + offset);
            model.Check(table, eventCount * eventBytes);
            for (int i = 0; i < eventCount; i++)
            {
                int row = table + i * eventBytes;
                float cycle = model.F32(row);
                // Respawn's compiler divided by 0 for an event on a 1 frame animation. No time ever matches such an
                // event, so the game never fires it.
                if (float.IsNaN(cycle))
                {
                    Note("an animation event without a time never fires and is left out.");
                    continue;
                }
                ValidateEventCycle(cycle);
                int label = model.I32(row + EventOptionsOffset + eventOptionsBytes);
                string? name = label == 0 ? null : model.CString(checked(row + label));
                string options = model.CStringLatin1(row + EventOptionsOffset, eventOptionsBytes);
                events.Add(new StudioAnimEvent(cycle, model.I32(row + 4), model.I32(row + 8),
                    string.IsNullOrEmpty(name) ? null : name, options));
            }
        }
        return (activity, modifiers, events.ToArray());
    }

    private static int SequenceEventOptionCapacity(int version) => version switch
    {
        53 => 64,
        54 => 256,
        _ => throw new NotSupportedException("Unsupported studio animation event layout.")
    };

    private static void ValidateEventCycle(float cycle)
    {
        if (!float.IsFinite(cycle))
            throw new FormatException("An animation event has a time that is not a number.");
    }
}

