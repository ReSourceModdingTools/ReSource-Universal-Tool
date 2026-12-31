// Shared explanations for ReInterface actions, including disabled buttons.
// Only hovered items look their text up, so unhovered buttons cost one hover test per frame.
void rui_action_help(const char *label)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    static constexpr std::pair<std::string_view, const char *> descriptions[] = {
        {"New", "Create an empty standalone widget layout. Unsaved changes require confirmation."},
        {"Open Project...", "Open a saved widget layout or a saved game RUI."},
        {"Save", "Validate and save the current widget layout to its existing project file."},
        {"Save As...", "Validate and save the widget layout to a new project file."},
        {"Canvas Settings...", "Set the logical canvas size and preview background color."},
        {"Export Apex Images...",
         "Export the visible pictures with a script that shows them in Apex Season 3."},
        {"Add...", "Define a named argument that text layers can reference and preview with different values."},
        {"Add Shape...", "Add an editable rectangle or ellipse to the standalone widget layout."},
        {"Add Text...",
         "Insert sample text immediately at the canvas center. A blinking caret highlights the selected text. "
         "Use Edit to change it."},
        {"Add Image...",
         "Import PNG, JPEG, BMP, TGA, DDS or TIFF. A game RUI takes PNG only. "
         "Use PNG for transparency."},
        {"Edit...", "Edit the selected layer or argument properties."},
        {"Remove", "Remove the selected layer or argument from this project."},
        {"Preview...", "Override the selected argument for preview without changing its saved default."},
        {"Up", "Move the selected layer earlier in draw order, behind later layers."},
        {"Down", "Move the selected layer later in draw order, in front of earlier layers."},
        {"Reset", "Clear preview argument overrides and restore the saved defaults."},
        {"Open the folder", "Open the folder with everything the build made."},
        {"Copy commands", "Copy all commands to the clipboard."},
        {"Use my own picture...", "Choose a picture and a folder. It is made ready for the game there."},
        {"Apply image", "Use this picture for the chosen input."},
        {"Start", "Start with these settings."},
        {"Cancel", "Close this dialog without applying its pending changes."},
        {"Close", "Close this window."},
        {"Discard changes", "Discard unsaved edits and continue the requested action."},
        {"Keep editing", "Cancel the pending action and keep the unsaved project open."},
        {"Browse...", "Choose the source file. Widget images support PNG, JPEG, BMP, TGA, DDS and TIFF."},
        {"Apply", "Apply these properties to the current project and refresh its preview."},
        {"Move back", "Move this PNG overlay behind the preceding image layer."},
        {"Move forward", "Move this PNG overlay in front of the next image layer."},
        {"Remove image", "Remove the selected picture."},
        {"Play", "Play the image-layer animation preview."},
        {"Pause", "Pause the image-layer animation preview."},
        {"Edit pose at time", "Load the pose at the current preview time for editing."},
        {"Update keyframe", "Replace the existing keyframe at this time with the edited pose."},
        {"Add keyframe", "Record the edited position, size, rotation and opacity at this time."},
        {"Delete keyframe", "Remove the selected animation keyframe."},
        {"Compare with the running game", "Show how the running game draws this RUI in the world."},
        {"Restore the original", "Put back the value that came with the RUI."},
        {"Show only this", "Show only this layer in the preview."},
        {"Restore the original picture", "Put back the live picture that came with the RUI."},
        {"Add linear curve", "Add an animation curve with straight lines between keys."},
        {"Add Hermite curve", "Add a smooth animation curve."},
        {"Remove curve", "Remove this animation curve."},
    };
    for (const auto &[name, help] : descriptions)
        if (name == label)
        {
            ImGui::SetTooltip("%s", help);
            return;
        }
}
bool rui_button(const char *label, ImVec2 size = {})
{
    const bool pressed = ImGui::Button(label, size);
    rui_action_help(label);
    return pressed;
}
bool rui_aligned_button(const char *label, ImVec2 size = {})
{
    const bool pressed = rsr::aligned_button(label, size);
    rui_action_help(label);
    return pressed;
}
bool rui_primary_button(const char *label, ImVec2 size = {})
{
    const bool pressed = rsr::primary_button(label, size);
    rui_action_help(label);
    return pressed;
}
// Plain names for the settings of the RUI tools, whose own names are command line options.
void rui_name_field(V &field, std::string_view action, J::AllocatorType &alloc)
{
    struct Name
    {
        std::string_view action, key;
        const char *label, *help;
    };
    static constexpr Name names[] = {
        {"inspect", "path", "Layout text file", "A layout that RSX saved as text."},
        {"jobs", "path", "Layer data file", "A file with the layers of 1 RUI."},
        {"decompile-batch", "path", "Game package", "The .rpak file with the RUI."},
        {"validate-batch", "path", "Game package", "The .rpak file with the RUI."},
        {"recompile-batch", "path", "Folder of RUI projects", "Every project in this folder is built."},
        {"bundle", "path", "RUI project or package", "A saved RUI project, or an Apex Season 3 package with a RUI."},
        {"", "path", "RUI project", "The saved project. Its file is named control.json."},
        {"", "count", "Number of layers", "Leave empty to count them."},
        {"", "dependency", "Other packages it needs", "They load in this order, before the RUI."},
        {"", "callback", "Code of the RUI (.dll)", "Found beside its package. Choose it only when it is somewhere else."},
        {"", "callback_source", "Your own code (.cpp)", "Used instead of the code that came with the RUI."},
        {"", "private_name", "Name for a separate copy", "The RUI of the game stays as it is and yours gets this name."},
        {"", "image", "Pictures to add", "PNG files. Later ones are drawn on top."},
        {"", "anchor_job", "Layer the pictures follow", "-1 chooses it for you."},
        {"", "image_canvas", "Pictures cover the whole RUI", "Empty space in the PNG then sets the position."},
        {"", "image_style", "Picture style", "How the game draws the added pictures."},
        {"", "opacity", "Picture opacity", "More than 0, up to 1."},
        {"", "animate_first_image", "Show the first picture moving", "Plays a ready made motion."},
    };
    const auto put = [&](const char *member, const char *words) {
        if (field.HasMember(member))
            field[member].SetString(words, alloc);
        else
            field.AddMember(rapidjson::StringRef(member), V(words, alloc), alloc);
    };
    const auto key = str(field, "key");
    for (const auto &name : names)
        if (name.key == key && (name.action.empty() || name.action == action))
        {
            put("label", name.label);
            put("help", name.help);
            return;
        }
}
// Settings that a normal build never needs, because RUT finds or chooses them.
bool rui_rare_field(std::string_view key)
{
    static constexpr std::string_view rare[] = {"count",        "dependency", "callback",   "callback_source",
                                                "private_name", "anchor_job", "image_style"};
    return std::find(std::begin(rare), std::end(rare), key) != std::end(rare);
}
