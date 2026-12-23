using System.Runtime.InteropServices;

namespace ReSource.StudioGui;

internal sealed partial class StudioWindow
{
    private void ShowCliReference()
    {
        using Form dialog = CreateCliReference(current?.Command);
        dialog.ShowDialog(this);
    }

    private Form CreateCliReference(string? selectedCommand)
    {
        var dialog = new Form
        {
            Text = "ReMDL CLI reference",
            ClientSize = new Size(996, 642),
            MinimumSize = new Size(620 + Ui(200), 380 + Ui(156)),
            AutoScaleMode = AutoScaleMode.Dpi,
            StartPosition = FormStartPosition.CenterParent,
            ShowInTaskbar = false,
            MinimizeBox = false,
            MaximizeBox = false,
            BackColor = Canvas,
            ForeColor = Ink,
            Font = Font
        };
        dialog.HandleCreated += (_, _) =>
        {
            if (OperatingSystem.IsWindowsVersionAtLeast(10, 0, 17763))
            {
                int enabled = AppearanceSettings.Current.Palette.IsDark ? 1 : 0;
                if (Native.DwmSetWindowAttribute(dialog.Handle, 20, ref enabled, sizeof(int)) != 0)
                    Native.DwmSetWindowAttribute(dialog.Handle, 19, ref enabled, sizeof(int));
            }
        };

        var mono = new Font("Consolas", Font.SizeInPoints);
        var bold = new Font(Font, FontStyle.Bold);
        dialog.Disposed += (_, _) =>
        {
            mono.Dispose();
            bold.Dispose();
        };

        var layout = Grid(1, 3);
        layout.Padding = new Padding(18, 12, 18, 12);
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(108)));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(38)));
        dialog.Controls.Add(layout);

        var guidance = Grid(1, 2);
        guidance.Padding = new Padding(12, 2, 12, 2);
        guidance.Margin = new Padding(0, 0, 0, 8);
        guidance.BackColor = PanelSurface;
        guidance.RowStyles.Add(new RowStyle(SizeType.Percent, 50));
        guidance.RowStyles.Add(new RowStyle(SizeType.Percent, 50));
        var extraGuide = CliReferenceLabel(
            "In Extra CLI options, enter switches you haven’t set elsewhere on the form. "
            + "For example, enter --mass 12 on Generate QC after choosing a Collision SMD.");
        SetTip(extraGuide, "Supply options in the form --switch value. Switches such as --loop take no value.");
        guidance.Controls.Add(extraGuide, 0, 0);
        var customGuide = CliReferenceLabel(
            "In Custom CLI, enter everything after the executable. Quote paths with spaces. "
            + "In a command form, enter tail arguments in their dedicated field and the GUI adds the -- separator.");
        SetTip(customGuide, "In Custom CLI, include the command, its options and input paths, "
            + "and the -- separator when the command requires it.");
        guidance.Controls.Add(customGuide, 0, 1);
        layout.Controls.Add(guidance, 0, 0);

        var content = Grid(2, 1);
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, Ui(188)));
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        layout.Controls.Add(content, 0, 1);

        var commandPanel = Grid(1, 2);
        commandPanel.Margin = new Padding(0, 0, 12, 0);
        commandPanel.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(28)));
        commandPanel.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        var commandLabel = CliReferenceLabel("&Commands");
        SetTip(commandLabel, "Select a ReMDL command to see its available options.");
        commandPanel.Controls.Add(commandLabel, 0, 0);
        var commands = new ListBox
        {
            Name = "cliReferenceCommands",
            AccessibleName = "CLI commands",
            Dock = DockStyle.Fill,
            Margin = Padding.Empty,
            IntegralHeight = false,
            BackColor = PanelSurface,
            ForeColor = Ink,
            BorderStyle = BorderStyle.FixedSingle
        };
        DarkControl(commands);
        SetTip(commands, "Choose a command. Use the Up and Down arrow keys to browse the list.");
        commands.Items.AddRange(CliReference.Commands.Select(command => command.Name).ToArray());
        commandPanel.Controls.Add(commands, 0, 1);
        content.Controls.Add(commandPanel, 0, 0);

        var details = Grid(1, 4);
        details.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(28)));
        details.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        details.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(30)));
        details.RowStyles.Add(new RowStyle(SizeType.Absolute, Ui(72)));
        var optionLabel = CliReferenceLabel("&Options and usage");
        SetTip(optionLabel, "Each switch is shown with its accepted value, followed by a description.");
        details.Controls.Add(optionLabel, 0, 0);
        var options = CliReferenceText("cliReferenceOptions", "Options and usage", PanelSurface);
        SetTip(options, "Read the accepted switches, their values, and any arguments that come after --.");
        details.Controls.Add(options, 0, 1);
        var exampleLabel = CliReferenceLabel("PowerShell &example from the package folder");
        SetTip(exampleLabel, "Change to the folder containing bin, then replace the example paths and values.");
        details.Controls.Add(exampleLabel, 0, 2);
        var example = CliReferenceText("cliReferenceExample", "PowerShell example", Terminal);
        example.Font = mono;
        example.ForeColor = OutputText;
        SetTip(example, "Run the example from the package folder with your own input paths and values.");
        details.Controls.Add(example, 0, 3);
        content.Controls.Add(details, 1, 0);

        var actions = Grid(3, 1);
        actions.Padding = new Padding(0, 8, 0, 0);
        actions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        actions.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        actions.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        var copyStatus = CliReferenceLabel("");
        copyStatus.AccessibleName = "Clipboard status";
        SetTip(copyStatus, "Shows whether the example was copied to the clipboard.");
        actions.Controls.Add(copyStatus, 0, 0);
        var copy = new Button();
        ButtonStyle(copy, "Co&py example");
        SetTip(copy, "Copy the current command example to the clipboard.");
        copy.Click += (_, _) =>
        {
            try
            {
                Clipboard.SetText(example.Text);
                copyStatus.Text = "Example copied.";
            }
            catch (ExternalException)
            {
                copyStatus.Text = "Clipboard is busy. Try copying again.";
            }
        };
        actions.Controls.Add(copy, 1, 0);
        var close = new Button { DialogResult = DialogResult.Cancel };
        ButtonStyle(close, "&Close");
        close.Margin = Padding.Empty;
        SetTip(close, "Close the CLI reference and return to the command form.");
        dialog.CancelButton = close;
        actions.Controls.Add(close, 2, 0);
        layout.Controls.Add(actions, 0, 2);

        commands.SelectedIndexChanged += (_, _) =>
        {
            if (commands.SelectedIndex < 0)
                return;

            var command = CliReference.Commands[commands.SelectedIndex];
            options.Clear();
            if (commands.SelectedIndex == 0)
            {
                AppendOption("--help | -h",
                    "Print the command list and available switches. In Custom CLI, enter --help in CLI arguments.");
                AppendOption("Arguments", "Replace sample names and paths with your own. Use one space between "
                    + "arguments and double quotes around values that contain spaces.", bold);
            }
            else if (command.Flags.Length == 0)
            {
                options.AppendText("There are no extra switches for this command.");
            }

            foreach (string flag in command.Flags)
            {
                var (syntax, description) = CliReference.Detail(flag, command.Name);
                AppendOption(syntax, description);
            }

            if (command.Tail is { } tail)
                AppendOption("Arguments after --", tail, bold);

            example.Text = @".\bin\remdl.exe" + command.Example["remdl".Length..];
            ResetTextView(options);
            ResetTextView(example);
            copyStatus.Text = "";
        };
        commands.SelectedIndex = Math.Max(0,
            Array.FindIndex(CliReference.Commands, command => command.Name == selectedCommand));
        dialog.ActiveControl = commands;
        return dialog;

        void AppendOption(string syntax, string description, Font? headingFont = null)
        {
            options.SelectionFont = headingFont ?? mono;
            options.AppendText(syntax + "\n");
            options.SelectionFont = dialog.Font;
            options.AppendText(description + "\n\n");
        }
    }

    private static Label CliReferenceLabel(string text)
    {
        var label = LabelOf(text, Ink, ContentAlignment.MiddleLeft);
        label.AutoSize = false;
        label.Dock = DockStyle.Fill;
        return label;
    }

    private static RichTextBox CliReferenceText(string name, string accessibleName, Color backColor)
    {
        var box = new RichTextBox
        {
            Name = name,
            AccessibleName = accessibleName,
            Dock = DockStyle.Fill,
            Margin = Padding.Empty,
            BackColor = backColor,
            ForeColor = Ink,
            BorderStyle = BorderStyle.FixedSingle,
            DetectUrls = false,
            ReadOnly = true,
            ScrollBars = RichTextBoxScrollBars.Vertical
        };
        DarkControl(box);
        return box;
    }

    private static void ResetTextView(RichTextBox box)
    {
        box.SelectAll();
        box.SelectionIndent = 7;
        box.SelectionRightIndent = 7;
        box.Select(0, 0);
        box.ScrollToCaret();
    }
}
