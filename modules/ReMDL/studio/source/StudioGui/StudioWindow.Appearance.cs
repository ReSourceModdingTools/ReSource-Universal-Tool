using System.Drawing.Text;

namespace ReSource.StudioGui;

internal sealed partial class StudioWindow
{
    private void ShowAppearance()
    {
        AppearanceSettings initial = AppearanceSettings.Current;
        var themes = initial.Themes.ToList();
        using Form dialog = AppearanceDialog("Appearance", new Size(620, 362));
        var layout = Grid(1, 3);
        layout.Padding = new Padding(18);
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        dialog.Controls.Add(layout);

        var choices = Grid(4, 3);
        choices.AutoSize = true;
        choices.Dock = DockStyle.Top;
        choices.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 130));
        choices.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        choices.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        choices.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        layout.Controls.Add(choices, 0, 0);

        ComboBox themeList = AppearanceChoice("appearanceTheme", "Theme");
        themeList.DisplayMember = nameof(AppearanceTheme.Name);
        AddAppearanceField(choices, 0, "&Theme", themeList, "Choose a built-in or saved custom color theme.");

        Button create = AppearanceButton("New theme",
            "Create a named theme using the selected colors as a starting point.");
        Button edit = AppearanceButton("Edit theme",
            "Edit the selected custom theme. Use New theme to customize a built-in theme.");
        choices.Controls.Add(create, 2, 0);
        choices.Controls.Add(edit, 3, 0);

        ComboBox fontList = AppearanceChoice("appearanceFont", "Font");
        using (var installed = new InstalledFontCollection())
        {
            fontList.Items.AddRange(installed.Families.Select(family => family.Name)
                .Append(AppearanceSettings.DefaultFontFamily)
                .Distinct(StringComparer.CurrentCultureIgnoreCase)
                .Order(StringComparer.CurrentCultureIgnoreCase)
                .ToArray());
        }
        fontList.SelectedIndex = fontList.FindStringExact(initial.FontFamily);
        if (fontList.SelectedIndex < 0)
            fontList.SelectedIndex = fontList.FindStringExact(AppearanceSettings.DefaultFontFamily);
        AddAppearanceField(choices, 1, "&Font", fontList, "Choose an installed font for the interface.");
        choices.SetColumnSpan(fontList, 3);

        ComboBox sizeList = AppearanceChoice("appearanceFontSize", "Font size");
        sizeList.Items.AddRange(Enumerable.Range(AppearanceSettings.MinimumFontSize,
                AppearanceSettings.MaximumFontSize - AppearanceSettings.MinimumFontSize + 1)
            .Select(size => (object)size).ToArray());
        sizeList.SelectedItem = initial.FontSize;
        sizeList.Dock = DockStyle.None;
        sizeList.Anchor = AnchorStyles.Left;
        sizeList.Width = 86;
        AddAppearanceField(choices, 2, "Font &size (pt)", sizeList, "Choose the interface text size in points.");

        var preview = Grid(2, 3);
        preview.Margin = new Padding(0, 10, 0, 12);
        preview.Padding = new Padding(12);
        preview.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 70));
        preview.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 30));
        preview.RowStyles.Add(new RowStyle(SizeType.Percent, 32));
        preview.RowStyles.Add(new RowStyle(SizeType.Percent, 34));
        preview.RowStyles.Add(new RowStyle(SizeType.Percent, 34));
        layout.Controls.Add(preview, 0, 1);
        SetTip(preview, "Preview the selected theme, font, and size.");

        var heading = LabelOf("Preview", Ink, ContentAlignment.MiddleLeft);
        var selectionSample = LabelOf("Compile model", Ink, ContentAlignment.MiddleLeft);
        var actionSample = LabelOf("Run", AccentText, ContentAlignment.MiddleCenter);
        var logSample = LabelOf("ReMDL output", Ink, ContentAlignment.MiddleLeft);
        foreach (Label sample in new[] { heading, selectionSample, actionSample, logSample })
        {
            sample.AutoSize = false;
            sample.Dock = DockStyle.Fill;
            sample.Padding = new Padding(8, 0, 8, 0);
            SetTip(sample, "Preview the selected theme, font, and size.");
        }
        selectionSample.Margin = new Padding(0, 0, 8, 0);
        logSample.Margin = new Padding(0, 6, 0, 0);
        preview.Controls.Add(heading, 0, 0);
        preview.Controls.Add(selectionSample, 0, 1);
        preview.Controls.Add(actionSample, 1, 1);
        preview.Controls.Add(logSample, 0, 2);
        preview.SetColumnSpan(logSample, 2);

        Button apply = AppearanceButton("Apply", "Apply and save the selected appearance.", primary: true);
        Button cancelAppearance = AppearanceButton("Cancel", "Close without saving changes.");
        AddAppearanceActions(dialog, layout, 2, apply, cancelAppearance);

        Font? previewFont = null;
        dialog.Disposed += (_, _) => previewFont?.Dispose();

        void UpdatePreview()
        {
            if (themeList.SelectedItem is not AppearanceTheme theme
                || fontList.SelectedItem is not string family || sizeList.SelectedItem is not int size)
                return;
            ThemePalette palette = theme.Palette;
            var previousFont = previewFont;
            previewFont = new Font(family, size);
            preview.Font = previewFont;
            previousFont?.Dispose();
            preview.BackColor = palette.PanelSurface;
            heading.ForeColor = palette.Muted;
            selectionSample.BackColor = palette.Selection;
            selectionSample.ForeColor = palette.Ink;
            actionSample.BackColor = palette.Accent;
            actionSample.ForeColor = palette.AccentText;
            logSample.BackColor = palette.Terminal;
            logSample.ForeColor = palette.OutputText;
            edit.Enabled = !AppearanceSettings.Presets.Contains(theme);
        }

        void UpdateThemeList(string selectedName)
        {
            themeList.BeginUpdate();
            try
            {
                themeList.Items.Clear();
                themeList.Items.AddRange(themes.ToArray());
                themeList.SelectedIndex = Math.Max(0,
                    themes.FindIndex(theme => AppearanceSettings.SameName(theme.Name, selectedName)));
            }
            finally
            {
                themeList.EndUpdate();
            }
        }

        void DesignTheme(bool editing)
        {
            if (themeList.SelectedItem is not AppearanceTheme selected)
                return;
            AppearanceTheme? revised = EditAppearanceTheme(dialog, selected, themes, editing);
            if (revised is null)
                return;
            if (editing)
                themes[themes.IndexOf(selected)] = revised;
            else
                themes.Add(revised);
            UpdateThemeList(revised.Name);
        }

        create.Click += (_, _) => DesignTheme(editing: false);
        edit.Click += (_, _) => DesignTheme(editing: true);
        themeList.SelectedIndexChanged += (_, _) => UpdatePreview();
        fontList.SelectedIndexChanged += (_, _) => UpdatePreview();
        sizeList.SelectedIndexChanged += (_, _) => UpdatePreview();
        UpdateThemeList(initial.Theme);

        if (dialog.ShowDialog(this) == DialogResult.OK && themeList.SelectedItem is AppearanceTheme selected
            && fontList.SelectedItem is string fontFamily && sizeList.SelectedItem is int fontSize)
        {
            ApplyAppearance(new AppearanceSettings(selected.Name, fontFamily, fontSize,
                themes.Skip(AppearanceSettings.Presets.Length).ToArray()));
        }
    }

    private AppearanceTheme? EditAppearanceTheme(Form owner, AppearanceTheme source,
        List<AppearanceTheme> themes, bool editing)
    {
        using Form dialog = AppearanceDialog(editing ? "Edit theme" : "New theme", new Size(640, 412));
        var layout = Grid(1, 4);
        layout.Padding = new Padding(18);
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        dialog.Controls.Add(layout);

        var nameRow = Grid(2, 1);
        nameRow.AutoSize = true;
        nameRow.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 138));
        nameRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        var name = new TextBox
        {
            Name = "appearanceThemeName",
            AccessibleName = "Theme name",
            Dock = DockStyle.Fill,
            MaxLength = 40,
            Text = editing ? source.Name : "",
            BorderStyle = BorderStyle.FixedSingle,
            BackColor = FieldSurface,
            ForeColor = Ink
        };
        DarkControl(name);
        AddAppearanceField(nameRow, 0, "Theme &name", name, "Enter a unique name for this custom theme.");
        layout.Controls.Add(nameRow, 0, 0);

        var colors = Grid(4, 6);
        colors.Padding = new Padding(0, 8, 0, 0);
        colors.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33));
        colors.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 17));
        colors.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 33));
        colors.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 17));
        for (int row = 0; row < colors.RowCount; row++)
            colors.RowStyles.Add(new RowStyle(SizeType.Percent, 100f / colors.RowCount));
        layout.Controls.Add(colors, 0, 1);

        ThemePalette palette = source.Palette;
        void ColorField(int column, int row, string label, string tip, Color initialColor, Action<Color> update)
        {
            var description = LabelOf(label, Ink, ContentAlignment.MiddleLeft);
            description.Padding = new Padding(column == 0 ? 0 : 14, 0, 0, 0);
            description.Dock = DockStyle.Fill;
            SetTip(description, tip);
            colors.Controls.Add(description, column, row);

            var swatch = AppearanceButton("", tip);
            swatch.Name = "themeColor" + label.Replace(" ", "", StringComparison.Ordinal);
            swatch.AccessibleName = label;
            swatch.MinimumSize = new Size(70, 26);
            swatch.AutoSize = false;
            swatch.Anchor = AnchorStyles.Left | AnchorStyles.Right;
            Color color = initialColor;

            void ShowColor()
            {
                swatch.Text = $"#{color.ToArgb() & 0xFFFFFF:X6}";
                swatch.BackColor = color;
                swatch.ForeColor = color.GetBrightness() < 0.5 ? Color.White : Color.Black;
                swatch.FlatAppearance.MouseOverBackColor = color;
                swatch.FlatAppearance.MouseDownBackColor = color;
            }

            ShowColor();
            swatch.Click += (_, _) =>
            {
                using var picker = new ColorDialog { Color = color, FullOpen = true, AnyColor = true };
                if (picker.ShowDialog(dialog) == DialogResult.OK)
                {
                    color = picker.Color;
                    update(color);
                    ShowColor();
                }
            };
            colors.Controls.Add(swatch, column + 1, row);
        }

        ColorField(0, 0, "Main text", "Choose the color for labels and navigation text.", palette.Ink,
            color => palette = palette with { Ink = color });
        ColorField(0, 1, "Secondary text", "Choose the color for descriptions and supporting text.", palette.Muted,
            color => palette = palette with { Muted = color });
        ColorField(0, 2, "Window", "Choose the main window background.", palette.Canvas,
            color => palette = palette with { Canvas = color });
        ColorField(0, 3, "Panels", "Choose the background for navigation and form panels.", palette.PanelSurface,
            color => palette = palette with { PanelSurface = color });
        ColorField(0, 4, "Fields", "Choose the background for inputs and secondary buttons.", palette.FieldSurface,
            color => palette = palette with { FieldSurface = color });
        ColorField(0, 5, "Borders", "Choose the color for control outlines.", palette.Border,
            color => palette = palette with { Border = color });
        ColorField(2, 0, "Primary buttons", "Choose the fill color for primary action buttons.", palette.Accent,
            color => palette = palette with { Accent = color });
        ColorField(2, 1, "Primary button text", "Choose the text color for primary action buttons.",
            palette.AccentText,
            color => palette = palette with { AccentText = color });
        ColorField(2, 2, "Selection", "Choose the fill color for selected navigation items.", palette.Selection,
            color => palette = palette with { Selection = color });
        ColorField(2, 3, "Output background", "Choose the background for the header and command log.",
            palette.Terminal,
            color => palette = palette with { Terminal = color });
        ColorField(2, 4, "Output text", "Choose the text color for normal command output.", palette.OutputText,
            color => palette = palette with { OutputText = color });
        ColorField(2, 5, "Error text", "Choose the text color for errors in the command log.", palette.ErrorText,
            color => palette = palette with { ErrorText = color });

        var validation = LabelOf("", Ink, ContentAlignment.MiddleLeft);
        validation.Dock = DockStyle.Fill;
        layout.Controls.Add(validation, 0, 2);

        Button keep = AppearanceButton("Done", "Keep these colors in Appearance. Apply to save the theme.",
            primary: true);
        Button discard = AppearanceButton("Cancel", "Close the theme editor without keeping changes.");
        AddAppearanceActions(dialog, layout, 3, keep, discard);
        keep.DialogResult = DialogResult.None;
        keep.Click += (_, _) =>
        {
            string themeName = name.Text.Trim();
            if (themeName.Length == 0)
                validation.Text = "Enter a theme name.";
            else if (themes.Any(theme => (!editing || theme != source)
                && AppearanceSettings.SameName(theme.Name, themeName)))
                validation.Text = "That theme name is already in use.";
            else
                dialog.DialogResult = DialogResult.OK;
            if (dialog.DialogResult != DialogResult.OK)
                name.Focus();
        };

        return dialog.ShowDialog(owner) == DialogResult.OK ? new AppearanceTheme(name.Text.Trim(), palette) : null;
    }

    private Form AppearanceDialog(string title, Size size)
    {
        var dialog = new Form
        {
            Text = title,
            ClientSize = size,
            AutoScaleMode = AutoScaleMode.Dpi,
            StartPosition = FormStartPosition.CenterParent,
            FormBorderStyle = FormBorderStyle.FixedDialog,
            ShowInTaskbar = false,
            MinimizeBox = false,
            MaximizeBox = false,
            BackColor = Canvas,
            ForeColor = Ink,
            Font = Font
        };
        dialog.HandleCreated += (_, _) =>
        {
            if (AppearanceSettings.Current.Palette.IsDark && OperatingSystem.IsWindowsVersionAtLeast(10, 0, 17763))
            {
                int enabled = 1;
                if (Native.DwmSetWindowAttribute(dialog.Handle, 20, ref enabled, sizeof(int)) != 0)
                    Native.DwmSetWindowAttribute(dialog.Handle, 19, ref enabled, sizeof(int));
            }
        };
        return dialog;
    }

    private static ComboBox AppearanceChoice(string name, string accessibleName)
    {
        var control = new ComboBox
        {
            Name = name,
            AccessibleName = accessibleName,
            DropDownStyle = ComboBoxStyle.DropDownList,
            DrawMode = DrawMode.OwnerDrawFixed,
            FlatStyle = FlatStyle.Flat,
            BackColor = FieldSurface,
            ForeColor = Ink,
            Dock = DockStyle.Fill
        };
        control.ItemHeight = control.Font.Height + 4;
        control.FontChanged += (_, _) => control.ItemHeight = control.Font.Height + 4;
        control.DrawItem += (_, e) =>
        {
            bool selected = e.State.HasFlag(DrawItemState.Selected)
                && !e.State.HasFlag(DrawItemState.ComboBoxEdit);
            using var background = new SolidBrush(selected ? Selection : FieldSurface);
            e.Graphics.FillRectangle(background, e.Bounds);
            if (e.Index >= 0)
            {
                Rectangle textBounds = Rectangle.Inflate(e.Bounds, -4, 0);
                TextRenderer.DrawText(e.Graphics, control.GetItemText(control.Items[e.Index]), control.Font,
                    textBounds, Ink, TextFormatFlags.NoPadding | TextFormatFlags.VerticalCenter
                    | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
            }
            e.DrawFocusRectangle();
        };
        DarkControl(control);
        return control;
    }

    private void AddAppearanceField(TableLayoutPanel layout, int row, string label, Control control, string tip)
    {
        var caption = LabelOf(label, Ink, ContentAlignment.MiddleLeft);
        caption.Dock = DockStyle.Fill;
        SetTip(caption, tip);
        SetTip(control, tip);
        control.Margin = new Padding(0, 1, 8, 8);
        layout.Controls.Add(caption, 0, row);
        layout.Controls.Add(control, 1, row);
    }

    private Button AppearanceButton(string label, string tip, bool primary = false)
    {
        var button = new Button();
        ButtonStyle(button, label, primary);
        SetTip(button, tip);
        return button;
    }

    private static void AddAppearanceActions(Form dialog, TableLayoutPanel layout, int row, Button accept,
        Button cancel)
    {
        var actions = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            FlowDirection = FlowDirection.RightToLeft,
            AutoSize = true,
            Margin = Padding.Empty,
            WrapContents = false
        };
        accept.DialogResult = DialogResult.OK;
        cancel.DialogResult = DialogResult.Cancel;
        dialog.AcceptButton = accept;
        dialog.CancelButton = cancel;
        actions.Controls.AddRange([cancel, accept]);
        layout.Controls.Add(actions, 0, row);
    }
}
