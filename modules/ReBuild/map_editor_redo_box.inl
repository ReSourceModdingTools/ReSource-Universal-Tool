// Adjust last operation (the Blender redo panel). After an action finishes, a small bar in the viewport's lower left
// names it; opened, it lists the action's parameters as labelled rows. Editing a row undoes the action and runs it
// again from the same starting document and selection with the new values, so the result is still one undo step.
// Any other edit, undo, redo or selection change supersedes the action and closes the box.
//
// Actions register by taking a Token before they edit and calling offer() after a successful edit with their fields
// and a Rerun that performs the same action from the restored starting state, as one undo step.
namespace redo_box
{
inline Field toggle(std::string label, bool on)
{
    Field f;
    f.kind = Field::Kind::Toggle;
    f.label = std::move(label);
    f.on = on;
    return f;
}
}
#include "map_editor_redo_ops.inl" // act, snap, clip, primitive, particle, vegetation, strokes
