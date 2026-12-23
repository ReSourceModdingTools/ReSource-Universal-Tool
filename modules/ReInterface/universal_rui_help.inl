// Shared explanations for ReInterface actions, including disabled buttons.
// Only hovered items look their text up, so unhovered buttons cost one hover test per frame.
void rui_action_help(const char *label)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    static constexpr std::pair<std::string_view, const char *> descriptions[] = {
        {"New", "Create an empty standalone widget layout. Unsaved changes require confirmation."},
        {"Open Project...", "Open a saved widget layout or a decompiled native control.json project."},
        {"Save", "Validate and save the current widget layout to its existing project file."},
        {"Save As...", "Validate and save the widget layout to a new project file."},
        {"Canvas Settings...", "Set the logical canvas size and preview background color."},
        {"Export Apex Images...",
         "Export visible widget images as an Apex Season 3 atlas recipe and client HUD script."},
        {"Add...", "Define a named argument that text layers can reference and preview with different values."},
        {"Add Shape...", "Add an editable rectangle or ellipse to the standalone widget layout."},
        {"Add Text...",
         "Insert sample text immediately at the canvas center. A blinking caret highlights the selected text. "
         "Use Edit to change it."},
        {"Add Image...",
         "Widget Editor: import PNG, JPEG, BMP, TGA, DDS or TIFF. Native Components: PNG only. "
         "Use PNG for transparency."},
        {"Edit...", "Edit the selected layer or argument properties."},
        {"Remove", "Remove the selected layer or argument from this project."},
        {"Preview...", "Override the selected argument for preview without changing its saved default."},
        {"Up", "Move the selected layer earlier in draw order, behind later layers."},
        {"Down", "Move the selected layer later in draw order, in front of earlier layers."},
        {"Reset", "Clear preview argument overrides and restore the saved defaults."},
        {"Open control.json...",
         "Open a decompiled native RUI project, including its original render jobs and sections."},
        {"Decompile RPAK...", "Extract a native RUI from a game RPAK into an editable control.json project."},
        {"Browse RPAK Widgets...", "List the native RUI widgets available in the selected RPAK packages."},
        {"Build UI RPAK Bundle...", "Package the native UI and its supporting assets for use in the game."},
        {"Squirrel controls", "Show generated VScript commands for loading and controlling this bundle."},
        {"Open bundle folder", "Open the generated UI bundle folder."},
        {"Copy commands", "Copy all generated Squirrel commands to the clipboard."},
        {"Save project...", "Save the decompiled native project and authored PNG image layers."},
        {"Recompile...", "Rebuild the native RUI project into a game package."},
        {"Export Placement Script...", "Generate a VScript template that positions the authored native UI."},
        {"Export Callback Template...", "Generate the script callback template for this native UI."},
        {"Render draft preview", "Refresh the native preview using the current draft properties."},
        {"Add Image Layer...",
         "Add a PNG overlay to the decompiled native RUI. Original native render jobs are preserved."},
        {"Export atlas for local image...", "Build a game texture atlas from the chosen local image."},
        {"Apply Image", "Apply the selected image settings to the current native component."},
        {"Run operation", "Run the selected native RUI operation with the entered settings."},
        {"Cancel", "Close this dialog without applying its pending changes."},
        {"Close", "Close this window."},
        {"Discard changes", "Discard unsaved edits and continue the requested action."},
        {"Keep editing", "Cancel the pending action and keep the unsaved project open."},
        {"Browse...", "Choose the source file. Widget images support PNG, JPEG, BMP, TGA, DDS and TIFF."},
        {"Apply", "Apply these properties to the current project and refresh its preview."},
        {"Move back", "Move this PNG overlay behind the preceding image layer."},
        {"Move forward", "Move this PNG overlay in front of the next image layer."},
        {"Remove image", "Remove the selected native PNG overlay."},
        {"Play", "Play the image-layer animation preview."},
        {"Pause", "Pause the image-layer animation preview."},
        {"Edit pose at time", "Load the pose at the current preview time for editing."},
        {"Update keyframe", "Replace the existing keyframe at this time with the edited pose."},
        {"Add keyframe", "Record the edited position, size, rotation and opacity at this time."},
        {"Delete keyframe", "Remove the selected animation keyframe."},
        {"Capture native world pass", "Capture the native world-render pass for the preview."},
        {"Restore stock default", "Discard this override and restore the original native value."},
        {"Preview job", "Preview this native render job."},
        {"Restore target default", "Restore the original target value for this native component."},
        {"Add linear curve", "Add an animation curve with straight interpolation between keys."},
        {"Add Hermite curve", "Add a smoothly interpolated Hermite animation curve."},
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
