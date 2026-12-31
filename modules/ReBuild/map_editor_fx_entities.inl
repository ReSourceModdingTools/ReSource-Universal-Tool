#include "map_editor_fx_fields.inl"
// Included in map_editor_right.inl after the shared authoring catalog helpers.

// Plays the effect of an entity whose class names one. Its keys are in the list of Properties.
bool effect_preview(const Entity &e, ID3D11Device *device)
{
    const std::string key(rb_class_role_key_s3(lower(e.property("classname")), "particle_effect"));
    if (key.empty() || !rsr::ui::section_header("Effect preview", -1, false))
        return false;
    draw_map_particle_preview(device, e.property(key));
    return false;
}
