using System.Text.RegularExpressions;

namespace ReSource.StudioGui;

internal static class CliReference
{
    private sealed record Option(string Syntax, string Description);
    internal sealed record Command(string Name, string Example, string[] Flags, string? Tail = null);

    private static readonly Dictionary<string, Option> Options = new()
    {
        ["--target"] = new("--target tf2|apex-s3|both", "Choose Titanfall 2, Apex Season 3, or both formats."),
        ["--out"] = new("--out DIR", "Write files to this folder. Quote paths containing spaces."),
        ["--jobs"] = new("--jobs N",
            "Use a positive number of workers. The default is every logical processor."),
        ["--bvh"] = new("--bvh render|collision|bones|none",
            "What stops players and shots in Apex Season 3. Without this option it is the collision of the QC. render "
            + "and collision use the exact faces of a static model or of its collision mesh. bones makes collision "
            + "that moves with the animation from the render geometry of a rigged model. none builds a model that "
            + "nothing touches."),
        ["--bvh-file"] = new("--bvh-file FILE",
            "Load an Apex .bvh.json or .bvh-recipe.json. Use Apex Season 3 or Both. Mutually exclusive with --bvh "
            + "and a QC $apexbvh directive."),
        ["--vg"] = new("--vg FILE.vg",
            "Supply the vertex companion for an Apex RMDL. When omitted, ReMDL looks beside the RMDL for a matching"
            + " .vg."),
        ["--phy"] = new("--phy FILE.phy",
            "Supply the external physics companion for an Apex RMDL. When omitted, ReMDL looks beside the RMDL for "
            + "a matching .phy."),
        ["--modelname"] = new("--modelname PATH.mdl",
            "Set the generated QC’s model name to a relative model path such as props/example.mdl."),
        ["--definebone"] = new("--definebone", "Include $definebone declarations in the generated QC."),
        ["--mesh-only"] = new("--mesh-only",
            "Skip animation export. Use --no-collision and --no-bvh separately to skip physics data."),
        ["--no-collision"] = new("--no-collision", "Skip editable physics and collision export."),
        ["--no-bvh"] = new("--no-bvh", "Skip embedded Apex BVH export."),
        ["--rig"] = new("--rig FILE",
            "Supply a matching RRIG for loose Apex RSEQ files, or a separate skeleton for ragdoll creation."),
        ["--collision"] = new("--collision HULL.smd", "Add a static collision hull to the generated QC."),
        ["--collision-proxy"] = new("--collision-proxy box|kdop18|kdop26",
            "Generate one convex collision hull from the final render meshes of a rigid $staticprop, including "
            + "appended geometry. Choose this or --collision-file. Omit both to keep the QC’s collision."),
        ["--collision-padding"] = new("--collision-padding N",
            "Expand the generated hull by this nonnegative distance in model units. Requires --collision-proxy and "
            + "defaults to 0."),
        ["--collision-file"] = new("--collision-file HULL.smd",
            "Compile an existing collision SMD, such as one saved by Simplify collision mesh. Use a rigid "
            + "$staticprop QC with no authored collision."),
        ["--surface-list"] = new("--surface-list surfaceproperties_manifest.txt",
            "The surface list of the Season 3 game, in its platform/scripts folder. Collision surfaces that have a "
            + "name get their number from it. RUT finds the one of your game when this is empty."),
        ["--mass"] = new("--mass N", "Set the static collision mass. Requires --collision. The default is 1."),
        ["--shape"] = new("--shape box|kdop18|kdop26",
            "Choose an axis-aligned box, an 18-plane convex hull, or a more closely fitting 26-plane convex hull. "
            + "The default is kdop18."),
        ["--padding"] = new("--padding N",
            "Expand the hull by this nonnegative distance in model units. The default is 0."),
        ["--json"] = new("--json",
            "Export editable native BVH data as JSON. The default exports editable geometry when supported."),
        ["--name"] = new("--name NAME",
            "Set the output fragment or recipe name. Use a filename stem without a directory."),
        ["--packed"] = new("--packed FILE.smd|FILE.dmx",
            "Supply the geometry stored in packed coordinates in the mixed Apex BVH group."),
        ["--bone"] = new("--bone NAME", "Bind the mixed Apex BVH group to a skeleton bone by name."),
        ["--max-error"] = new("--max-error N",
            "Set the maximum allowed packed position error in model units. The default is 0.01."),
        ["--fps"] = new("--fps N", "Set the sequence playback rate in frames per second. The default is 30."),
        ["--loop"] = new("--loop", "Mark the sequence as looping."),
        ["--weightlist"] = new("--weightlist NAME", "Reference a named $weightlist in the model QC."),
        ["--activity"] = new("--activity NAME", "Assign an activity such as ACT_IDLE to the sequence."),
        ["--delta"] = new("--delta",
            "Mark input samples as post-additive deltas. Use --subtract to derive deltas from an absolute reference"
            + " pose."),
        ["--predelta"] = new("--predelta",
            "Mark input as pre-additive deltas. With --subtract, derive pre-additive deltas."),
        ["--subtract"] = new("--subtract FILE.smd",
            "Subtract an absolute reference pose. --subtract-frame selects its frame, default 0."),
        ["--subtract-frame"] = new("--subtract-frame N",
            "Reference frame used for subtraction, before output trimming or reversal."),
        ["--fadein"] = new("--fadein SECONDS", "Nonnegative sequence fade-in duration."),
        ["--fadeout"] = new("--fadeout SECONDS", "Nonnegative sequence fade-out duration."),
        ["--frames-start"] = new("--frames-start N",
            "First included source frame. Events are authored relative to the resulting output sequence."),
        ["--frames-end"] = new("--frames-end N", "Last included source frame, inclusive."),
        ["--snap"] = new("--snap", "Switch to this sequence at once, without blending from the previous one."),
        ["--autoplay"] = new("--autoplay", "Always play this sequence on top of the others."),
        ["--hidden"] = new("--hidden", "Leave this sequence out of default selection lists."),
        ["--realtime"] = new("--realtime", "Take the playback position from the clock instead of the animation cycle."),
        ["--cycle-pose"] = new("--cycle-pose NAME",
            "Take the playback position from this pose parameter instead of time."),
        ["--reverse"] = new("--reverse", "Reverse the selected frame range."),
        ["--events"] = new("--events FILE.json",
            "JSON array of events: frame or cycle, id, type, optional name, options."),
        ["--modifiers"] = new("--modifiers FILE.json",
            "JSON array of activity modifiers with name and negated fields."),
        ["--blend"] = new("--blend FILE.json",
            "JSON with width, additional sources, x and optional y. Axes have name, start, end, optional keys and "
            + "loop. Sources are relative to the JSON file."),
        ["--pose-parameters"] = new("--pose-parameters FILE.json",
            "JSON array of name, start, end and loop declarations. Preserves unused parameters and full declared "
            + "ranges."),
        ["--outputs"] = new("--outputs rmdl,rrig,rseq",
            "Select any nonempty combination. RMDL includes its required VG; unselected native asset types are not "
            + "emitted."),
        ["--animation-assets"] = new("--animation-assets",
            "Compile RMDL/VG, RRIG and one RSEQ per QC sequence in the same run. Reuses parsed sources; requires "
            + "Apex Season 3 or Both target."),
        ["--native"] = new("--native FILE.json",
            "Native sequence controls, sampled IK, movement records and S3 weight fixups. Uses the same JSON schema"
            + " exported beside extracted animations."),
        ["--layers"] = new("--layers FILE.json",
            "JSON array with sequence, optional pose, flags, start, peak, tail, end. Cycle envelopes use 0..1; pose"
            + " envelopes use the named parameter domain."),
        ["--activity-id"] = new("--activity-id N",
            "Preserve an explicit native activity ID alongside the activity name."),
        ["--activity-weight"] = new("--activity-weight N",
            "Set the sequence’s activity selection weight. Requires --activity. The default is 1.")
    };

    private static readonly string[] BuildFlags =
        ["--target", "--out", "--jobs", "--collision-proxy", "--collision-padding", "--collision-file", "--bvh",
         "--bvh-file", "--surface-list", "--animation-assets", "--outputs"];

    internal static readonly Command[] Commands =
    [
        new("CLI basics", "remdl --help", []),
        new("compile",
            "remdl compile --target both --out build --collision-proxy kdop18 --collision-padding 0.1 "
            + "\"crate model.qc\"",
            BuildFlags),
        new("append", """remdl append --target tf2 --out build base.qc -- "extra mesh.smd" rig.rrig""",
            BuildFlags,
            "After --, supply one or more QC, QCI, SMD, supported DMX, MDL, RMDL, or RRIG files. "
            + "In the GUI, enter only the files in Sources to append."),
        new("decompile", "remdl decompile --out edit --vg custom.vg --definebone model.rmdl",
            ["--out", "--jobs", "--vg", "--phy", "--modelname", "--definebone", "--mesh-only", "--no-collision",
             "--no-bvh"]),
        new("compile-rig", "remdl compile-rig --out build model.qc", ["--out", "--jobs"]),
        new("compile-animation", "remdl compile-animation --out build model.qc", ["--out", "--jobs"]),
        new("decompile-animation", "remdl decompile-animation --out edit --rig model.rrig idle.rseq",
            ["--out", "--rig"]),
        new("collision-export", "remdl collision-export --out edit --phy model.phy model.rmdl", ["--out", "--phy"]),
        new("collision-simplify",
            "remdl collision-simplify --out edit --name crate-hull --shape kdop18 --padding 0.1 crate.rmdl",
            ["--out", "--name", "--shape", "--padding", "--vg"]),
        new("bvh-mixed-create",
            """remdl bvh-mixed-create --out fragments --name mixed --packed packed.smd --bone "root bone" """
            + "--max-error 0.02 float.smd",
            ["--out", "--name", "--packed", "--bone", "--max-error"]),
        new("bvh-export", "remdl bvh-export --out edit --json model.rmdl", ["--out", "--json"]),
        new("bvh-inspect", "remdl bvh-inspect model.rmdl", []),
        new("ragdoll-create",
            "remdl ragdoll-create --out fragments --name ragdoll --rig skeleton.dmx hulls.smd -- '$mass' 40 "
            + "'$rootbone' pelvis",
            ["--out", "--name", "--rig"],
            "After --, pass $collisionjoints tokens such as $mass 40, $rootbone pelvis, or "
            + "$jointconstrain forearm x limit -20 70 1. In the GUI, enter the tokens in QC joint options."),
        new("qc", "remdl qc --out edit --modelname props/crate.mdl --collision hull.smd --mass 12 mesh.smd",
            ["--out", "--modelname", "--definebone", "--collision", "--mass"]),
        new("sequence-create",
            "remdl sequence-create --out fragments --name idle --fps 24 --loop --activity ACT_IDLE "
            + "--activity-weight 2 idle.smd -- activitymodifier relaxed event 5004 4 step",
            ["--out", "--name", "--fps", "--loop", "--weightlist", "--activity", "--activity-weight",
             "--activity-id", "--delta", "--predelta", "--subtract", "--subtract-frame", "--fadein", "--fadeout",
             "--frames-start", "--frames-end", "--reverse", "--snap", "--autoplay", "--hidden", "--realtime",
             "--cycle-pose", "--events", "--modifiers", "--blend", "--pose-parameters", "--layers", "--native"],
            "After --, pass QC sequence tokens such as activitymodifier relaxed, event 5004 4 \"step\", "
            + "or rootmotion walk.motion.json. In the GUI, enter the tokens in QC sequence options."),
        new("weightlist-create",
            "remdl weightlist-create --out fragments --name upper skeleton.smd -- spine 1 pelvis 0",
            ["--out", "--name"],
            "After --, supply bone and weight pairs. Quote bone names with spaces. "
            + "In the GUI, enter the pairs in Bone and weight pairs."),
        new("bodygroup-create",
            """remdl bodygroup-create --out fragments --name gear default.smd -- "alternate gear.dmx" blank""",
            ["--out", "--name"],
            "After --, list alternative source files or use blank for an empty choice. "
            + "In the GUI, use Alternatives or blank."),
        new("texturegroup-create", "remdl texturegroup-create --out fragments --name skins skins.json",
            ["--out", "--name"]),
        new("materials-create", "remdl materials-create --out fragments --name materials materials.json",
            ["--out", "--name"]),
        new("model-metadata", "remdl model-metadata --vg custom.vg model.rmdl", ["--vg"]),
        new("sequence-metadata", "remdl sequence-metadata --rig model.rrig idle.rseq", ["--rig"]),
        new("-definebones", "remdl -definebones model.qc", []),
        new("gui", "remdl gui", [])
    ];

    internal static string Describe(string flag, string command) => (flag, command) switch
    {
        ("--rig", "decompile-animation") => "Required. Select the matching Apex Season 3 RRIG for the loose RSEQ.",
        ("--rig", "sequence-metadata") =>
            "Supply the matching RRIG to resolve bone names and weights for a loose RSEQ.",
        ("--rig", "ragdoll-create") =>
            "Use a separate RRIG, SMD, or supported DMX skeleton. The collision input’s skeleton is used by default.",
        ("--name", "sequence-create") =>
            "Set the sequence and fragment name. The input filename stem is used by default.",
        ("--name", "collision-simplify") =>
            "Set the collision SMD filename stem. The default is the input stem followed by .collision.",
        _ => Options[flag].Description
    };

    internal static (string Syntax, string Description) Detail(string flag, string command)
    {
        string syntax = (flag, command) switch
        {
            ("--rig", "decompile-animation" or "sequence-metadata") => "--rig FILE.rrig",
            ("--rig", "ragdoll-create") => "--rig FILE.rrig|FILE.smd|FILE.dmx",
            _ => Options[flag].Syntax
        };
        return (syntax, Describe(flag, command));
    }

    internal static void VerifyCoverage(string helpText)
    {
        var remaining = Commands.Where(command => command.Name != "CLI basics").ToDictionary(command => command.Name);
        const string prefix = "remdl ";
        // A command that needs more than 1 line goes on in lines with a deeper indent.
        string usage = Regex.Replace(helpText, @"\r?\n[ \t]+", " ");
        foreach (string line in usage.Split('\n').Select(line => line.Trim())
            .Where(line => line.StartsWith(prefix, StringComparison.Ordinal)))
        {
            string name = line[prefix.Length..].Split(' ', 2)[0];
            if (!remaining.Remove(name, out Command? command)
                || !command.Flags.ToHashSet()
                    .SetEquals(Regex.Matches(line, @"--[a-z][a-z-]*").Select(match => match.Value))
                || (command.Tail is not null) != Regex.IsMatch(line, @"(?: |\[)-- "))
                throw new InvalidOperationException($"CLI reference differs from --help for {name}.");
        }
        if (remaining.Count != 0)
            throw new InvalidOperationException("CLI reference includes commands missing from --help.");
    }
}
