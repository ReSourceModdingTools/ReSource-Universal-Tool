using System.Diagnostics;
using System.Drawing.Imaging;
using System.Globalization;
using System.Runtime.InteropServices;

namespace ReSource.StudioGui;

internal sealed partial class StudioWindow : Form
{
    private static Color Ink => AppearanceSettings.Current.Palette.Ink;
    private static Color Muted => AppearanceSettings.Current.Palette.Muted;
    private static Color Accent => AppearanceSettings.Current.Palette.Accent;
    private static Color AccentText => AppearanceSettings.Current.Palette.AccentText;
    private static Color Canvas => AppearanceSettings.Current.Palette.Canvas;
    private static Color PanelSurface => AppearanceSettings.Current.Palette.PanelSurface;
    private static Color FieldSurface => AppearanceSettings.Current.Palette.FieldSurface;
    private static Color Border => AppearanceSettings.Current.Palette.Border;
    private static Color Selection => AppearanceSettings.Current.Palette.Selection;
    private static Color Terminal => AppearanceSettings.Current.Palette.Terminal;
    private static Color OutputText => AppearanceSettings.Current.Palette.OutputText;
    private static Color ErrorText => AppearanceSettings.Current.Palette.ErrorText;
    private static int Ui(int pixels) => pixels * Math.Max(10, AppearanceSettings.Current.FontSize) / 10;

    private readonly TreeView nav = new();
    private readonly Label title = new();
    private readonly Label description = new();
    private readonly Label status = new();
    private readonly Label cliStatus = new();
    private readonly TableLayoutPanel fields = new();
    private readonly RichTextBox log = new();
    private readonly Button run = new();
    private readonly Button cancel = new();
    private readonly Button openOutput = new();
    private readonly Button appearanceButton = new();
    private readonly ToolTip tips = new()
    {
        AutoPopDelay = 10_000, InitialDelay = 500, ReshowDelay = 150, ShowAlways = true
    };
    private readonly Dictionary<string, TextBox> boxes = new();
    private readonly Dictionary<string, CheckBox> flags = new();
    private readonly Dictionary<string, Dictionary<string, string>> saved = new();
    private Button? target;
    private int targetIndex;
    private Profile? current;
    private Process? running;
    private string? cliOverride;
    private string? lastOutput;
    private bool cancelRequested;
    private bool closing;

    internal sealed record Session(Dictionary<string, Dictionary<string, string>> Values, string Command,
        string? Cli, string? Output, string Log, Rectangle Bounds, FormWindowState WindowState);

    internal (AppearanceSettings Appearance, Session Session)? Reopen { get; private set; }

    internal StudioWindow(Session? session = null)
    {
        Text = "ReMDL · ReSource";
        MinimumSize = new Size(868 + Ui(230) - 230, 670 + Ui(200) - 200);
        Size = new Size(1140, 810);
        StartPosition = session is null ? FormStartPosition.CenterScreen : FormStartPosition.Manual;
        if (session is not null)
        {
            Bounds = session.Bounds;
            WindowState = session.WindowState;
            foreach (var item in session.Values)
                saved.Add(item.Key, item.Value);
            cliOverride = session.Cli;
            lastOutput = session.Output;
        }
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = new Font(AppearanceSettings.Current.FontFamily, AppearanceSettings.Current.FontSize);
        ForeColor = Ink;
        BackColor = Canvas;

        var shell = Grid(1, 3);
        shell.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        shell.RowStyles.Add(new RowStyle(SizeType.Absolute, 70));
        shell.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        shell.RowStyles.Add(new RowStyle(SizeType.Absolute, Math.Max(36, Font.Height + 20)));
        Controls.Add(shell);

        var header = Grid(2, 1);
        header.Padding = new Padding(21, 0, 18, 0);
        header.BackColor = Terminal;
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        var brand = LabelOf("ReMDL   /   ReSource", OutputText, ContentAlignment.MiddleLeft);
        SetTip(brand, "ReMDL compiler, decompiler, and model authoring tools for ReSource.");
        brand.Font = new Font(Font.FontFamily, Ui(20), FontStyle.Bold);
        brand.Dock = DockStyle.Fill;
        var game = LabelOf("TITANFALL 2   ·   APEX SEASON 3", OutputText, ContentAlignment.MiddleRight);
        SetTip(game, "Supported game formats are Titanfall 2 MDL and Apex Legends Season 3 RMDL.");
        game.Font = new Font(Font.FontFamily, Ui(9), FontStyle.Bold);
        game.Anchor = AnchorStyles.Right;
        header.Controls.Add(brand, 0, 0);
        header.Controls.Add(game, 1, 0);
        shell.Controls.Add(header, 0, 0);

        var work = Grid(2, 1);
        work.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, Ui(205)));
        work.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        shell.Controls.Add(work, 0, 1);
        nav.Dock = DockStyle.Fill;
        nav.Margin = Padding.Empty;
        nav.BorderStyle = BorderStyle.None;
        nav.BackColor = PanelSurface;
        nav.ForeColor = Ink;
        nav.HideSelection = false;
        nav.ShowNodeToolTips = true;
        nav.ShowLines = false;
        nav.FullRowSelect = true;
        nav.ItemHeight = Ui(24);
        nav.DrawMode = TreeViewDrawMode.OwnerDrawAll;
        nav.DrawNode += DrawNavigationNode;
        DarkControl(nav);
        nav.AfterSelect += (_, e) => { if (e.Node?.Tag is Profile profile) Choose(profile); };
        work.Controls.Add(nav, 0, 0);

        var pane = Grid(1, 4);
        pane.Padding = new Padding(23, 15, 23, 13);
        pane.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        pane.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(35) + Math.Max(28, Font.Height + 7)));
        pane.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        pane.RowStyles.Add(new RowStyle(SizeType.Absolute, Math.Max(45, Font.Height + 27)));
        pane.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        work.Controls.Add(pane, 1, 0);

        var headings = Grid(1, 2);
        headings.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(35)));
        headings.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        title.Font = new Font(Font.FontFamily, Ui(18), FontStyle.Bold);
        title.Dock = description.Dock = DockStyle.Fill;
        title.Margin = description.Margin = Padding.Empty;
        description.ForeColor = Muted;
        headings.Controls.Add(title, 0, 0);
        headings.Controls.Add(description, 0, 1);
        pane.Controls.Add(headings, 0, 0);

        fields.ColumnCount = 2;
        fields.Dock = DockStyle.Fill;
        fields.Margin = Padding.Empty;
        fields.Padding = new Padding(13, 10, 13, 5);
        fields.AutoSize = true;
        fields.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        fields.BackColor = PanelSurface;
        pane.Controls.Add(fields, 0, 1);

        var actions = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill, Margin = Padding.Empty, Padding = new Padding(0, 8, 0, 0), WrapContents = false
        };
        ButtonStyle(run, "Run", true);
        ButtonStyle(cancel, "Cancel");
        ButtonStyle(openOutput, "Open output");
        SetTip(cancel, "Stop the running ReMDL command.");
        SetTip(openOutput, "Open the output folder from the most recent completed command.");
        cancel.Enabled = openOutput.Enabled = false;
        run.Click += async (_, _) => await Run();
        AcceptButton = run;
        cancel.Click += (_, _) => Stop();
        openOutput.Click += (_, _) => OpenOutput();
        var clear = new Button();
        ButtonStyle(clear, "Clear log");
        SetTip(clear, "Clear the text in the ReMDL output pane.");
        clear.Click += (_, _) => log.Clear();
        var options = new Button();
        ButtonStyle(options, "CLI options…");
        SetTip(options, "Open the CLI reference for this command. Browse other commands and see their examples.");
        options.Click += (_, _) => ShowCliReference();
        actions.Controls.AddRange([run, cancel, openOutput, clear, options]);
        pane.Controls.Add(actions, 0, 2);

        log.Dock = DockStyle.Fill;
        log.Margin = Padding.Empty;
        log.BorderStyle = BorderStyle.None;
        log.BackColor = Terminal;
        log.ForeColor = OutputText;
        log.Font = new Font(Font.Name == "Segoe UI" ? "Consolas" : Font.Name, Font.Size);
        log.ReadOnly = true;
        log.DetectUrls = false;
        log.WordWrap = false;
        log.AccessibleName = "ReMDL output";
        if (session is not null)
        {
            log.Text = session.Log;
            log.SelectionStart = log.TextLength;
            log.ScrollToCaret();
        }
        SetTip(log, "View the command line, progress, and errors. You can select and copy this text.");
        pane.Controls.Add(log, 0, 3);

        var footer = Grid(4, 1);
        footer.Padding = new Padding(11, 0, 9, 0);
        footer.BackColor = PanelSurface;
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        SetStatus(session is null ? "Ready" : "Appearance updated");
        status.Dock = DockStyle.Fill;
        status.TextAlign = ContentAlignment.MiddleLeft;
        cliStatus.ForeColor = Muted;
        cliStatus.AutoSize = true;
        cliStatus.Anchor = AnchorStyles.Right;
        var locate = new Button();
        ButtonStyle(locate, "Locate CLI");
        SetTip(locate, "Select a different remdl.exe to use for GUI commands.");
        ButtonStyle(appearanceButton, "Appearance…");
        appearanceButton.Margin = new Padding(9, 3, 0, 2);
        appearanceButton.Click += (_, _) => ShowAppearance();
        SetTip(appearanceButton, "Choose or create a theme and set the GUI font and size.");
        SetTip(status, "Shows the status of the most recent GUI action.");
        SetTip(cliStatus, "Shows whether the GUI can find the ReMDL command-line executable.");
        locate.Margin = new Padding(9, 3, 0, 2);
        locate.Click += (_, _) =>
        {
            string? exe = PickFiles("remdl.exe", false).FirstOrDefault();
            if (exe is not null)
            {
                cliOverride = exe;
                RefreshCli();
            }
        };
        footer.Controls.Add(status, 0, 0);
        footer.Controls.Add(cliStatus, 1, 0);
        footer.Controls.Add(locate, 2, 0);
        footer.Controls.Add(appearanceButton, 3, 0);
        shell.Controls.Add(footer, 0, 2);

        foreach (var category in Profiles.All.GroupBy(profile => profile.Group))
        {
            var branch = new TreeNode(category.Key) { NodeFont = new Font(Font, FontStyle.Bold),
                ToolTipText = $"Expand or collapse the {category.Key} commands." };
            foreach (Profile profile in category)
                branch.Nodes.Add(new TreeNode(profile.Label) { Tag = profile, ToolTipText = profile.Summary });
            nav.Nodes.Add(branch);
        }
        nav.ExpandAll();
        nav.SelectedNode = nav.Nodes.Cast<TreeNode>().SelectMany(branch => branch.Nodes.Cast<TreeNode>())
            .FirstOrDefault(node => ((Profile)node.Tag!).Command == session?.Command) ?? nav.Nodes[0].Nodes[0];
        Choose((Profile)nav.SelectedNode.Tag!);
        RefreshCli();
        SetRunning(false);
    }

    private void ApplyAppearance(AppearanceSettings appearance)
    {
        try
        {
            appearance.Save();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            SetStatus("Could not save appearance. " + error.Message, true);
            return;
        }
        if (current is not { } profile)
            return;
        saved[profile.Command] = Values();
        Reopen = (appearance, new Session(saved, profile.Command, cliOverride, lastOutput, log.Text,
            WindowState == FormWindowState.Normal ? Bounds : RestoreBounds, WindowState));
        Close();
    }

    private static TableLayoutPanel Grid(int columns, int rows) =>
        new() { Dock = DockStyle.Fill, Margin = Padding.Empty, ColumnCount = columns, RowCount = rows };

    private static Label LabelOf(string text, Color color, ContentAlignment align) =>
        new() { Text = text, ForeColor = color, TextAlign = align, AutoSize = true, Margin = Padding.Empty };

    private void SetTip(Control control, string text)
    {
        if (string.IsNullOrEmpty(tips.GetToolTip(control)))
            control.Disposed += (_, _) =>
            {
                if (!IsDisposed && !Disposing)
                    tips.SetToolTip(control, null);
            };
        tips.SetToolTip(control, text);
    }

    protected override void Dispose(bool disposing)
    {
        base.Dispose(disposing);
        if (disposing)
            tips.Dispose();
    }

    private void DrawNavigationNode(object? sender, DrawTreeNodeEventArgs e)
    {
        if (e.Node is not { } node)
            return;
        bool selected = (e.State & TreeNodeStates.Selected) != 0;
        var region = new Rectangle(0, e.Bounds.Y, Math.Max(1, nav.ClientSize.Width), e.Bounds.Height);
        using var background = new SolidBrush(selected ? Selection : PanelSurface);
        e.Graphics.FillRectangle(background, region);
        if (node.Nodes.Count != 0)
        {
            var marker = new Rectangle(5, region.Y, 14, region.Height);
            TextRenderer.DrawText(e.Graphics, node.IsExpanded ? "▾" : "▸", nav.Font, marker, Muted,
                TextFormatFlags.NoPadding | TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        }
        int left = node.Level == 0 ? 23 : 39;
        var text = new Rectangle(left, region.Y, Math.Max(1, region.Width - left), region.Height);
        TextRenderer.DrawText(e.Graphics, node.Text, node.NodeFont ?? nav.Font, text,
            node.Tag is Profile ? Ink : Muted, TextFormatFlags.NoPadding | TextFormatFlags.VerticalCenter);
        if (selected && nav.Focused)
            ControlPaint.DrawFocusRectangle(e.Graphics, region, Ink, Selection);
    }

    private static void DarkControl(Control control)
    {
        control.HandleCreated += (_, _) =>
        {
            if (AppearanceSettings.Current.Palette.IsDark && OperatingSystem.IsWindowsVersionAtLeast(10, 0, 17763))
                Native.SetWindowTheme(control.Handle, "DarkMode_Explorer", null);
        };
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        if (OperatingSystem.IsWindowsVersionAtLeast(10, 0, 17763))
        {
            int enabled = AppearanceSettings.Current.Palette.IsDark ? 1 : 0;
            if (Native.DwmSetWindowAttribute(Handle, 20, ref enabled, sizeof(int)) != 0)
                Native.DwmSetWindowAttribute(Handle, 19, ref enabled, sizeof(int));
        }
    }

    private static class Native
    {
        [DllImport("dwmapi.dll")]
        internal static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

        [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
        internal static extern int SetWindowTheme(IntPtr window, string application, string? identifier);
    }

    private static void ButtonStyle(Button button, string text, bool primary = false)
    {
        button.Text = text;
        button.AutoSize = true;
        button.MinimumSize = new Size(primary ? 115 : 76, primary ? 34 : 28);
        button.Margin = new Padding(0, 0, 8, 0);
        button.FlatStyle = FlatStyle.Flat;
        button.UseVisualStyleBackColor = false;
        button.BackColor = primary ? Accent : FieldSurface;
        button.ForeColor = primary ? AccentText : Ink;
        button.FlatAppearance.BorderColor = primary ? Accent : Border;
        button.FlatAppearance.MouseOverBackColor = primary ? Accent : Selection;
        button.Paint += (_, e) =>
        {
            if (button.Enabled)
                return;
            using var fill = new SolidBrush(PanelSurface);
            using var border = new Pen(Border);
            e.Graphics.FillRectangle(fill, button.ClientRectangle);
            e.Graphics.DrawRectangle(border, 0, 0, button.ClientSize.Width - 1, button.ClientSize.Height - 1);
            TextRenderer.DrawText(e.Graphics, button.Text, button.Font, button.ClientRectangle,
                Muted, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        };
    }

    private void Choose(Profile profile)
    {
        if (current == profile)
            return;
        if (current is not null)
            saved[current.Command] = Values();
        string inheritedFolder = TextOf("working");
        current = profile;
        title.Text = profile.Label;
        description.Text = profile.Summary;
        run.Text = profile.Command == "custom" ? "Run ReMDL" : profile.Label;
        SetTip(title, profile.Summary);
        SetTip(description, profile.Summary);
        SetTip(run, profile.Command == "custom" ? "Run the command in CLI arguments."
            : $"Run {profile.Label.ToLowerInvariant()} with these settings.");

        fields.SuspendLayout();
        foreach (Control control in fields.Controls.Cast<Control>().ToArray())
            control.Dispose();
        fields.RowStyles.Clear();
        fields.ColumnStyles.Clear();
        if (UsesPairedFields)
        {
            fields.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
            fields.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        }
        else
        {
            fields.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, Ui(230)));
            fields.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        }
        fields.RowCount = 0;
        boxes.Clear();
        flags.Clear();
        target = null;
        targetIndex = 0;
        if (profile.Command != "custom")
        {
            AddPath("input", profile.InputLabel, profile.Input);
            if (profile.Target)
                AddTarget();
            if (profile.Output)
                AddPath("output", "Output folder", null, directory: true, optional: true,
                    placeholder: "remdl-output by default");
            if (profile.Jobs)
            {
                AddText("jobs", "Workers", "Positive integer", optional: true);
                boxes["jobs"].Text = Math.Max(1, Environment.ProcessorCount)
                    .ToString(CultureInfo.InvariantCulture);
            }
            if (profile.Named)
                AddText("name", "Name", optional: profile.NameOptional);
            if (profile.Command is "compile" or "append")
            {
                AddText("--collision-proxy", "Generate collision", "box, kdop18, or kdop26", optional: true);
                AddText("--collision-padding", "Collision padding", "0 by default", optional: true);
            }
            foreach (var companion in Companions(profile.Command))
                AddPath(companion.Flag, companion.Label, companion.Pattern, optional: companion.Optional);
            if (profile.Command == "collision-simplify")
            {
                AddText("--shape", "Hull shape", "box, kdop18, or kdop26", optional: true);
                AddText("--padding", "Padding", "0 by default", optional: true);
            }
            if (profile.Command == "bvh-mixed-create")
            {
                AddText("--bone", "Bound bone", optional: true);
                AddText("--max-error", "Maximum error", "0.01 by default", optional: true);
            }
            if (profile.Command == "decompile")
                AddFlags(("Include bone declarations", "--definebone"), ("Mesh only", "--mesh-only"),
                    ("Skip collision", "--no-collision"), ("Skip BVH", "--no-bvh"));
            if (profile.Command == "bvh-export")
                AddFlags(("Export JSON", "--json"));
            if (profile.Command == "qc")
                AddFlags(("Include bone declarations", "--definebone"));
            if (profile.Tail is { } tailLabel)
                AddTail(tailLabel, profile.Command, optional: !profile.TailRequired);
        }

        AddText("extra", profile.Command == "custom" ? "CLI arguments" : "Extra CLI options", profile.Hint,
            optional: profile.Command != "custom");
        AddPath("working", "Working folder", null, directory: true, optional: true,
            placeholder: profile.Command == "custom" ? "Current folder by default" : "Input folder by default");
        boxes["working"].Text = inheritedFolder;
        if (profile.Command == "custom")
            boxes["extra"].Text = "--help";
        if (saved.TryGetValue(profile.Command, out var values))
        {
            foreach (var (key, box) in boxes)
                box.Text = values.GetValueOrDefault(key, "");
            foreach (var (key, check) in flags)
                check.Checked = values.ContainsKey(key);
            if (target is not null && int.TryParse(values.GetValueOrDefault("target"), out int t))
                SelectTarget(t);
        }

        fields.ResumeLayout(true);
    }

    private bool UsesPairedFields => current?.Command is "compile" or "append" or "decompile";

    private static readonly string[] TargetLabels = ["Titanfall 2", "Apex Season 3", "Both"];

    private void AddTarget()
    {
        var button = new Button { TextAlign = ContentAlignment.MiddleLeft };
        ButtonStyle(button, "");
        var menu = new ContextMenuStrip
        {
            BackColor = FieldSurface, ForeColor = Ink, ShowImageMargin = false,
            ShowItemToolTips = true,
            Renderer = new ToolStripProfessionalRenderer(new DarkMenuColors())
        };
        for (int i = 0; i < TargetLabels.Length; i++)
        {
            int index = i;
            var option = new ToolStripMenuItem(TargetLabels[i]) { ForeColor = Ink,
                ToolTipText = $"Build output for {TargetLabels[i]}." };
            option.Click += (_, _) => SelectTarget(index);
            menu.Items.Add(option);
        }
        button.Click += (_, _) => menu.Show(button, new Point(0, button.Height));
        button.Disposed += (_, _) => menu.Dispose();
        target = button;
        SelectTarget(0);
        AddRow("Target", button, tip: CliReference.Describe("--target", current!.Command));
    }

    private void SelectTarget(int index)
    {
        targetIndex = Math.Clamp(index, 0, TargetLabels.Length - 1);
        if (target is not null)
            target.Text = TargetLabels[targetIndex] + "   ▾";
    }

    private sealed class DarkMenuColors : ProfessionalColorTable
    {
        public override Color ToolStripDropDownBackground => FieldSurface;
        public override Color MenuItemSelected => Selection;
        public override Color MenuItemBorder => Border;
        public override Color MenuBorder => Border;
    }

    private static (string Flag, string Label, string Pattern, bool Optional)[] Companions(string command)
    {
        return command switch
        {
            "compile" or "append" => [("--collision-file", "Collision SMD", "*.smd", true),
                ("--bvh-file", "Apex BVH recipe", "*.bvh-recipe.json;*.bvh.json;*.json", true),
                ("--surface-list", "Season 3 surface list", "*.txt", true)],
            "bvh-mixed-create" => [("--packed", "Packed positions", "*.smd;*.dmx", false)],
            "decompile" => [("--vg", "VG companion", "*.vg", true), ("--phy", "PHY companion", "*.phy", true)],
            "model-metadata" => [("--vg", "VG companion", "*.vg", true)],
            "collision-simplify" => [("--vg", "VG companion", "*.vg", true)],
            "decompile-animation" => [("--rig", "Matching RRIG", "*.rrig", false)],
            "sequence-metadata" => [("--rig", "RRIG for loose RSEQ", "*.rrig", true)],
            "ragdoll-create" => [("--rig", "Rig", "*.rrig;*.dmx;*.smd", true)],
            "collision-export" => [("--phy", "PHY companion", "*.phy", true)],
            "qc" => [("--collision", "Collision SMD", "*.smd", true)],
            _ => []
        };
    }

    private static string FieldTip(Profile profile, string key) => key switch
    {
        "input" => profile.Summary + " Supported files: " + profile.Input.Replace("*", "").Replace(";", ", ") + ".",
        "output" => "Choose where to write files. A blank field uses remdl-output inside the working folder.",
        "working" when profile.Command == "custom" =>
            "Resolve relative paths from this folder. Defaults to the GUI’s current folder.",
        "working" => "Resolve relative paths from this folder. Defaults to the input file’s folder.",
        "extra" when profile.Command == "custom" =>
            "Enter a subcommand and its arguments, or --help. Double-quote values containing spaces.",
        "extra" => "Enter switches not already set elsewhere in the form. Open CLI options for syntax and examples.",
        "tail" when profile.Command == "append" =>
            "Add at least one QC, QCI, SMD, supported DMX, MDL, RMDL, or RRIG. Double-quote paths with spaces.",
        "tail" when profile.Command == "bodygroup-create" =>
            "List alternative meshes. Use blank for an empty bodygroup choice.",
        "tail" when profile.Command == "weightlist-create" => "List bone and weight pairs such as spine 1 pelvis 0.",
        "tail" => "Enter QC tokens here without a leading --. Open CLI options for examples.",
        "jobs" => CliReference.Describe("--jobs", profile.Command),
        "name" => CliReference.Describe("--name", profile.Command),
        _ => CliReference.Describe(key, profile.Command)
    };

    private void AddRow(string name, Control value, bool optional = false, string? tip = null)
    {
        if (optional)
            name += " (optional)";
        var label = LabelOf(name, Ink, ContentAlignment.MiddleLeft);
        label.Dock = DockStyle.Fill;
        value.Dock = DockStyle.Top;
        value.AccessibleName = name;
        if (UsesPairedFields)
        {
            int index = fields.Controls.Count / 2;
            int column = index % 2;
            int row = index / 2 * 2;
            if (column == 0)
            {
                fields.RowCount += 2;
                fields.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                fields.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            }
            int gutter = column == 0 ? 14 : 0;
            label.Margin = new Padding(0, 0, gutter, 2);
            value.Margin = new Padding(0, 0, gutter, 4);
            fields.Controls.Add(label, column, row);
            fields.Controls.Add(value, column, row + 1);
        }
        else
        {
            int row = fields.RowCount++;
            fields.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            label.Margin = new Padding(0, 0, 9, 5);
            value.Margin = new Padding(0, 0, 0, 5);
            fields.Controls.Add(label, 0, row);
            fields.Controls.Add(value, 1, row);
        }
        if (tip is not null)
        {
            SetTip(label, tip);
            SetTip(value, tip);
        }
    }

    private TextBox MakeBox(string key, string placeholder = "")
    {
        var box = new TextBox { PlaceholderText = placeholder, BackColor = FieldSurface, ForeColor = Ink,
            BorderStyle = BorderStyle.FixedSingle };
        DarkControl(box);
        boxes.Add(key, box);
        return box;
    }

    private void AddText(string key, string label, string placeholder = "", bool optional = false) =>
        AddRow(label, MakeBox(key, placeholder), optional, FieldTip(current!, key));

    private void AddPath(string key, string label, string? filter, bool directory = false,
        bool optional = false, string placeholder = "")
    {
        var box = MakeBox(key, placeholder);
        box.AllowDrop = true;
        Func<string, bool> exists = directory ? Directory.Exists : File.Exists;
        box.DragEnter += (_, e) => e.Effect = e.Data?.GetData(DataFormats.FileDrop) is string[] { Length: 1 } paths
            && exists(paths[0]) ? DragDropEffects.Copy : DragDropEffects.None;
        box.DragDrop += (_, e) =>
        {
            if (e.Data?.GetData(DataFormats.FileDrop) is string[] { Length: 1 } paths && exists(paths[0]))
                box.Text = paths[0];
        };
        AddPickerRow(label, box, "Browse", () =>
        {
            if (directory)
            {
                using var dialog = new FolderBrowserDialog { Description = label, UseDescriptionForTitle = true };
                if (Directory.Exists(box.Text))
                    dialog.SelectedPath = box.Text;
                if (dialog.ShowDialog(this) == DialogResult.OK)
                    box.Text = dialog.SelectedPath;
                return;
            }
            string? path = PickFiles(filter!, false).FirstOrDefault();
            if (path is null)
                return;
            box.Text = path;
            if (key == "input" && boxes.TryGetValue("output", out var output) && output.TextLength == 0)
                output.Text = Path.Combine(Path.GetDirectoryName(path)!, "remdl-output");
        }, optional, FieldTip(current!, key));
    }

    private void AddPickerRow(string label, TextBox box, string buttonText, Action choose, bool optional, string tip)
    {
        var line = Grid(2, 1);
        line.AutoSize = true;
        line.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        line.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        box.Dock = DockStyle.Fill;
        box.Margin = new Padding(0, 1, 7, 0);
        var browse = new Button();
        ButtonStyle(browse, buttonText);
        browse.Margin = Padding.Empty;
        browse.Click += (_, _) => choose();
        line.Controls.Add(box, 0, 0);
        line.Controls.Add(browse, 1, 0);
        AddRow(label, line, optional, tip);
        box.AccessibleName = line.AccessibleName;
        SetTip(box, tip);
        SetTip(browse, tip);
    }

    private void AddTail(string label, string command, bool optional)
    {
        TextBox tail = MakeBox("tail", "Values passed after --");
        if (command is "append" or "bodygroup-create")
        {
            string filter = command == "append" ? "*.qc;*.qci;*.smd;*.dmx;*.mdl;*.rmdl;*.rrig" : "*.smd;*.dmx";
            AddPickerRow(label, tail, "Add files", () =>
            {
                string[] paths = PickFiles(filter, true);
                if (paths.Length != 0)
                    tail.Text = string.Join(" ", new[] { tail.Text }.Where(x => x.Length != 0)
                        .Concat(paths.Select(Launcher.Quote)));
            }, optional, FieldTip(current!, "tail"));
        }
        else
        {
            AddRow(label, tail, optional, FieldTip(current!, "tail"));
        }
    }

    private void AddFlags(params (string Label, string Flag)[] items)
    {
        var panel = new FlowLayoutPanel { AutoSize = true, WrapContents = true, Margin = Padding.Empty };
        foreach (var item in items)
        {
            var box = new CheckBox { Text = item.Label, BackColor = FieldSurface, ForeColor = Ink,
                Appearance = Appearance.Button, FlatStyle = FlatStyle.Flat,
                AutoSize = true, Margin = new Padding(0, 2, 8, 3) };
            box.FlatAppearance.BorderColor = Border;
            box.FlatAppearance.CheckedBackColor = Selection;
            box.FlatAppearance.MouseOverBackColor = Selection;
            DarkControl(box);
            SetTip(box, CliReference.Describe(item.Flag, current!.Command));
            flags.Add(item.Flag, box);
            panel.Controls.Add(box);
        }
        AddRow("Options", panel, optional: true, tip: "Toggle any of these switches to include it in the command.");
    }

    private string[] PickFiles(string filter, bool multi)
    {
        using var dialog = new OpenFileDialog
        {
            Filter = $"Supported files|{filter}|All files|*.*",
            CheckFileExists = true, Multiselect = multi, RestoreDirectory = true
        };
        return dialog.ShowDialog(this) == DialogResult.OK ? dialog.FileNames : [];
    }

    private string TextOf(string key) => boxes.TryGetValue(key, out TextBox? box) ? box.Text : "";

    private Dictionary<string, string> Values()
    {
        var values = boxes.ToDictionary(pair => pair.Key, pair => pair.Value.Text);
        if (target is not null)
            values["target"] = targetIndex.ToString(CultureInfo.InvariantCulture);
        foreach (var flag in flags.Where(flag => flag.Value.Checked))
            values.Add(flag.Key, "");
        return values;
    }

    private string? LocateCli()
    {
        string dir = AppContext.BaseDirectory;
        string? parent = Directory.GetParent(Path.TrimEndingDirectorySeparator(dir))?.FullName;
        // A build made before the rename still has the legacy CLI name; the current name wins when both exist.
        string?[] folders = { dir, Path.Combine(dir, "bin"), parent is null ? null : Path.Combine(parent, "bin") };
        return new[] { cliOverride }
            .Concat(folders.Select(folder => folder is null ? null : Path.Combine(folder, "remdl.exe")))
            .Concat(folders.Select(folder =>
                folder is null ? null : Path.Combine(folder, /*kRenamed*/ "studiomdl.exe")))
            .FirstOrDefault(path => path is not null && File.Exists(path));
    }

    private void RefreshCli()
    {
        bool found = LocateCli() is not null;
        cliStatus.Text = found ? "ReMDL CLI ready" : "ReMDL CLI missing";
        cliStatus.ForeColor = found ? Muted : ErrorText;
    }

    private sealed record Invocation(string WorkingFolder, string? OutputFolder, string[] Arguments);

    private static Invocation Compose(Profile operation, Dictionary<string, string> values)
    {
        string Field(string key) => values.GetValueOrDefault(key, "").Trim();
        string PathValue(string key)
        {
            string value = Field(key);
            return value.Length >= 2 && value[0] == '"' && value[^1] == '"' ? value[1..^1] : value;
        }
        string working = PathValue("working");
        string input = PathValue("input");
        string cwd = working.Length != 0 ? Path.GetFullPath(working)
            : input.Length == 0 ? Environment.CurrentDirectory : Path.GetDirectoryName(Path.GetFullPath(input))!;
        string[] extra = Launcher.Split(Field("extra"));
        if (operation.Command == "custom")
        {
            if (extra.Length == 0)
                throw new FormatException("Enter a ReMDL subcommand or --help.");
            int outIndex = Array.IndexOf(extra, "--out");
            string? explicitOutput = outIndex >= 0 && outIndex + 1 < extra.Length
                ? Path.GetFullPath(extra[outIndex + 1], cwd) : null;
            return new Invocation(cwd, explicitOutput, extra);
        }

        if (input.Length == 0)
            throw new FormatException("Select an input file.");
        input = Path.GetFullPath(input, working.Length == 0 ? Environment.CurrentDirectory : cwd);
        var args = new List<string> { operation.Command };
        if (operation.Target)
            args.AddRange(["--target", Field("target") switch { "1" => "apex-s3", "2" => "both", _ => "tf2" }]);
        string? output = null;
        if (operation.Output)
        {
            string requested = PathValue("output");
            output = Path.GetFullPath(requested.Length == 0 ? "remdl-output" : requested, cwd);
            args.AddRange(["--out", output]);
        }
        if (operation.Jobs && Field("jobs") is { Length: > 0 } workers)
        {
            if (!int.TryParse(workers, NumberStyles.None, CultureInfo.InvariantCulture, out int count)
                || count < 1)
                throw new FormatException("Workers must be a positive integer.");
            args.AddRange(["--jobs", count.ToString(CultureInfo.InvariantCulture)]);
        }
        if (operation.Named)
        {
            string name = Field("name");
            if (name.Length != 0)
                args.AddRange(["--name", name]);
            else if (!operation.NameOptional)
                throw new FormatException("Specify a QC fragment name.");
        }
        var companions = Companions(operation.Command);
        foreach (var companion in companions)
            if (PathValue(companion.Flag) is { Length: > 0 } path)
                args.AddRange([companion.Flag, Path.GetFullPath(path, cwd)]);
        string[] valueOptions = operation.Command switch
        {
            "bvh-mixed-create" => ["--bone", "--max-error"],
            "collision-simplify" => ["--shape", "--padding"],
            "compile" or "append" => ["--collision-proxy", "--collision-padding"],
            _ => []
        };
        foreach (string field in valueOptions)
            if (Field(field) is { Length: > 0 } value)
                args.AddRange([field, value]);
        foreach (string option in values.Keys.Where(key => key.StartsWith("--", StringComparison.Ordinal)
            && !valueOptions.Contains(key)
            && !companions.Any(companion => companion.Flag == key)))
            args.Add(option);
        if (extra.Contains("--", StringComparer.Ordinal))
            throw new FormatException("Enter values after -- in the trailing arguments field.");
        args.AddRange(extra);
        if (operation.Command == "decompile-animation" && !args.Contains("--rig", StringComparer.Ordinal))
            throw new FormatException("Select the matching RRIG.");
        if (operation.Command == "bvh-mixed-create" && !args.Contains("--packed", StringComparer.Ordinal))
            throw new FormatException("Select the packed-position source.");
        args.Add(input);
        if (operation.Tail is not null)
        {
            string[] tail = Launcher.Split(Field("tail"));
            if (tail.Length > 0)
            {
                args.Add("--");
                args.AddRange(tail);
            }
            else if (operation.TailRequired)
            {
                throw new FormatException("Add at least one compiled source to append.");
            }
        }
        return new Invocation(cwd, output, args.ToArray());
    }

    private async Task Run()
    {
        if (running is not null || current is null)
            return;
        try
        {
            string exe = LocateCli() ?? throw new FileNotFoundException("Locate remdl.exe to run the tool.");
            Invocation invocation = Compose(current, Values());
            if (!Directory.Exists(invocation.WorkingFolder))
                throw new DirectoryNotFoundException($"Working folder does not exist: {invocation.WorkingFolder}");
            using var process = Launcher.MakeProcess(exe, invocation.WorkingFolder, invocation.Arguments);
            cancelRequested = false;
            running = process;
            SetRunning(true);
            SetStatus("Running ReMDL…");
            Append("Working folder   " + invocation.WorkingFolder);
            Append("> remdl " + string.Join(" ", invocation.Arguments.Select(Launcher.Quote)));
            if (!process.Start())
                throw new InvalidOperationException("ReMDL could not start.");
            await Task.WhenAll(process.WaitForExitAsync(), Pump(process.StandardOutput, false),
                Pump(process.StandardError, true));
            lastOutput = invocation.OutputFolder;
            bool failed = !cancelRequested && process.ExitCode != 0;
            string outcome = cancelRequested ? "Cancelled"
                : failed ? $"ReMDL exited with code {process.ExitCode}" : "Completed";
            SetStatus(outcome, failed);
            Append(outcome, failed);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or ArgumentException
            or InvalidOperationException or FormatException or System.ComponentModel.Win32Exception)
        {
            SetStatus(error.Message, true);
            Append(error.Message, true);
        }
        finally
        {
            running = null;
            if (!closing)
                SetRunning(false);
        }
    }

    private async Task Pump(StreamReader reader, bool error)
    {
        while (await reader.ReadLineAsync() is { } line)
            Append(line, error);
    }

    private void SetRunning(bool state)
    {
        run.Enabled = nav.Enabled = fields.Enabled = !state;
        appearanceButton.Enabled = !state;
        cancel.Enabled = state;
        openOutput.Enabled = !state && lastOutput is not null && Directory.Exists(lastOutput);
    }

    private void SetStatus(string message, bool error = false)
    {
        if (closing || IsDisposed)
            return;
        status.Text = message;
        status.ForeColor = error ? ErrorText : Muted;
    }

    private void Append(string line, bool error = false)
    {
        if (closing || IsDisposed)
            return;
        if (log.TextLength > 224_000)
        {
            log.Select(0, 32_000);
            log.SelectedText = "";
        }
        log.SelectionStart = log.TextLength;
        log.SelectionLength = 0;
        log.SelectionColor = error ? ErrorText : OutputText;
        log.AppendText(line + Environment.NewLine);
        log.ScrollToCaret();
    }

    private void Stop()
    {
        try
        {
            if (running is { HasExited: false })
            {
                cancelRequested = true;
                running.Kill(entireProcessTree: true);
                SetStatus("Cancelling…");
            }
        }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            SetStatus(e.Message, true);
        }
    }

    private void OpenOutput()
    {
        if (lastOutput is not { } folder || !Directory.Exists(folder))
            return;
        try
        {
            using Process? opened = Process.Start(new ProcessStartInfo(folder) { UseShellExecute = true });
        }
        catch (Exception error) when (error is InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            SetStatus(error.Message, true);
        }
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        closing = true;
        Stop();
        base.OnFormClosing(e);
    }

    internal void VerifyProfiles()
    {
        foreach (Profile profile in Profiles.All)
        {
            Choose(profile);
            string[] additionalOptional = profile.Command switch
            {
                "compile" or "append" =>
                    ["Generate collision", "Collision padding", "Collision SMD", "Apex BVH recipe",
                     "Season 3 surface list"],
                "decompile" => ["VG companion", "PHY companion", "Options"],
                "collision-export" => ["PHY companion"],
                "collision-simplify" => ["Name", "VG companion", "Hull shape", "Padding"],
                "bvh-mixed-create" => ["Bound bone", "Maximum error"],
                "bvh-export" => ["Options"],
                "ragdoll-create" => ["Rig", "QC joint options"],
                "qc" => ["Collision SMD", "Options"],
                "sequence-create" => ["Name", "QC sequence options"],
                "weightlist-create" => ["Bone and weight pairs"],
                "bodygroup-create" => ["Alternatives or blank"],
                "model-metadata" => ["VG companion"],
                "sequence-metadata" => ["RRIG for loose RSEQ"],
                _ => []
            };
            var optionalLabels = additionalOptional.Append("Working folder").ToHashSet();
            if (profile.Jobs)
                optionalLabels.Add("Workers");
            if (profile.Output)
                optionalLabels.Add("Output folder");
            if (profile.Command != "custom")
                optionalLabels.Add("Extra CLI options");
            const string suffix = " (optional)";
            if (!optionalLabels.SetEquals(fields.Controls.OfType<Label>()
                    .Select(label => label.Text)
                    .Where(label => label.EndsWith(suffix, StringComparison.Ordinal))
                    .Select(label => label[..^suffix.Length])))
                throw new InvalidOperationException($"Invalid optional field labels for {profile.Command}.");
            if (fields.Controls.OfType<Label>().Any(label => string.IsNullOrEmpty(tips.GetToolTip(label)))
                || boxes.Values.Any(box => string.IsNullOrEmpty(tips.GetToolTip(box)))
                || flags.Values.Any(box => string.IsNullOrEmpty(tips.GetToolTip(box))))
                throw new InvalidOperationException($"Missing tooltip for {profile.Command}.");

            string work = Path.GetFullPath(Environment.CurrentDirectory);
            var values = new Dictionary<string, string>
            {
                ["input"] = "source with spaces.qc", ["working"] = work, ["output"] = "out folder",
                ["target"] = "2", ["jobs"] = "3", ["name"] = "fragment"
            };
            if (profile.Tail is not null)
                values.Add("tail", "\"child with spaces.mdl\" literal&argument");
            if (profile.Command == "decompile-animation")
                values.Add("--rig", "reference with spaces.rrig");
            if (profile.Command == "bvh-mixed-create")
            {
                values["input"] = "float positions.smd";
                values.Add("--packed", "packed positions.dmx");
                values.Add("--bone", "main root");
                values.Add("--max-error", "0.125");
            }
            if (profile.Command == "custom")
                values.Add("extra", "--help");
            if (profile.Command == "compile")
            {
                values.Add("--collision-proxy", "kdop18");
                values.Add("--collision-padding", "0.125");
            }
            if (profile.Command == "append")
                values.Add("--collision-file", "prebuilt hull.smd");
            if (profile.Command == "collision-simplify")
            {
                values.Add("--shape", "kdop26");
                values.Add("--padding", "0.1");
            }
            Invocation call = Compose(profile, values);
            using var process = Launcher.MakeProcess("remdl.exe", call.WorkingFolder, call.Arguments);
            if (call.WorkingFolder != work || !process.StartInfo.ArgumentList.SequenceEqual(call.Arguments)
                || process.StartInfo.UseShellExecute
                || profile.Command != "custom" && call.Arguments[0] != profile.Command
                || profile.Output && call.OutputFolder != Path.Combine(work, "out folder")
                || profile.Tail is not null && !call.Arguments.TakeLast(3)
                    .SequenceEqual(["--", "child with spaces.mdl", "literal&argument"])
                || profile.Command == "bvh-mixed-create" && !call.Arguments.TakeLast(7).SequenceEqual(
                    ["--packed", Path.Combine(work, "packed positions.dmx"), "--bone", "main root",
                        "--max-error", "0.125", Path.Combine(work, "float positions.smd")])
                || profile.Command == "collision-simplify" && !call.Arguments.TakeLast(5).SequenceEqual(
                    ["--shape", "kdop26", "--padding", "0.1", Path.Combine(work, "source with spaces.qc")])
                || profile.Command == "compile" && !call.Arguments.TakeLast(5).SequenceEqual(
                    ["--collision-proxy", "kdop18", "--collision-padding", "0.125",
                        Path.Combine(work, "source with spaces.qc")])
                || profile.Command == "append" && !call.Arguments.TakeLast(6).Take(2).SequenceEqual(
                    ["--collision-file", Path.Combine(work, "prebuilt hull.smd")]))
                throw new InvalidOperationException($"Invalid argument plan for {profile.Command}.");
        }
        Choose(Profiles.All[0]);
    }

    internal void VerifyReference()
    {
        using var dialog = CreateCliReference("qc");
        var commandList = (ListBox)dialog.Controls.Find("cliReferenceCommands", true).Single();
        var optionText = (RichTextBox)dialog.Controls.Find("cliReferenceOptions", true).Single();
        var exampleText = (RichTextBox)dialog.Controls.Find("cliReferenceExample", true).Single();
        if (commandList.SelectedItem as string != "qc"
            || !optionText.Text.Contains("--mass N", StringComparison.Ordinal))
            throw new InvalidOperationException("CLI reference did not open at the requested command.");
        for (int i = 0; i < CliReference.Commands.Length; i++)
        {
            commandList.SelectedIndex = i;
            var command = CliReference.Commands[i];
            if (!command.Flags.All(flag => optionText.Text.Contains(CliReference.Detail(flag, command.Name).Syntax,
                    StringComparison.Ordinal)) || !exampleText.Text.Contains(command.Example["remdl".Length..],
                    StringComparison.Ordinal) || string.IsNullOrEmpty(tips.GetToolTip(optionText)))
                throw new InvalidOperationException($"Missing CLI reference content for {command.Name}.");
        }
    }

    internal void VerifyFieldLayout()
    {
        Size initialSize = Size;
        Size = MinimumSize;
        ShowOffscreen();
        foreach (Profile profile in Profiles.All)
        {
            Choose(profile);
            Application.DoEvents();
            Rectangle visible = fields.RectangleToScreen(fields.ClientRectangle);
            var controls = fields.Controls.Cast<Control>().Concat(boxes.Values).Concat(flags.Values);
            var clipped = controls.FirstOrDefault(control =>
                control.Width == 0 || control.Height == 0
                || !visible.Contains(control.RectangleToScreen(control.ClientRectangle))
                || !control.Parent!.ClientRectangle.Contains(control.Bounds));
            if (clipped is not null || log.Height < Font.Height * 2 || fields.Bottom > log.Top
                || !RectangleToScreen(ClientRectangle).Contains(visible))
                throw new InvalidOperationException(
                    $"Command form clips {clipped?.AccessibleName ?? clipped?.Text ?? "the log"} for {profile.Command} "
                    + $"at {Font.Size} pt (form {ClientSize}, fields {fields.Bounds}, log {log.Bounds}).");
        }
        Hide();
        Size = initialSize;
        Choose(Profiles.All[0]);
    }

    private void ShowOffscreen()
    {
        StartPosition = FormStartPosition.Manual;
        Location = new Point(-24_000, -24_000);
        ShowInTaskbar = false;
        Opacity = 0;
        Show();
        Application.DoEvents();
        PerformLayout();
    }

    internal void SavePreview(string path)
    {
        ShowOffscreen();
        using var bitmap = new Bitmap(ClientSize.Width, ClientSize.Height);
        Controls[0].DrawToBitmap(bitmap, new Rectangle(Point.Empty, ClientSize));
        bitmap.Save(path, ImageFormat.Png);
        Hide();
    }

    internal bool VerifyAdjacentCli()
    {
        if (LocateCli() is not { } exe)
            return false;
        using var test = Launcher.MakeProcess(exe, Environment.CurrentDirectory, ["--help"]);
        if (!test.Start())
            throw new InvalidOperationException("Adjacent ReMDL could not start.");
        Task<string> stdout = test.StandardOutput.ReadToEndAsync();
        Task<string> stderr = test.StandardError.ReadToEndAsync();
        if (!test.WaitForExit(30_000))
        {
            test.Kill(entireProcessTree: true);
            throw new InvalidOperationException("Adjacent ReMDL did not return help.");
        }
        string output = stdout.GetAwaiter().GetResult();
        if (test.ExitCode != 0 || !output.Contains("remdl compile", StringComparison.Ordinal)
            || stderr.GetAwaiter().GetResult().Length != 0)
            throw new InvalidOperationException("Adjacent ReMDL returned unexpected help output.");
        CliReference.VerifyCoverage(output);
        return true;
    }
}
