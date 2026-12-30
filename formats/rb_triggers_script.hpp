#pragma once
#include "formats/map_trigger_designer.hpp"
#include "formats/rb_triggers_profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace rsr::map::rb_triggers
{
// Arguments from profile script_geometry. The map's server script passes them; no entity file holds them.
inline const std::span<const std::string_view> gravity_args = trigger_profile().shape_arguments("point_gravity");
inline void geometry_fields(std::vector<TriggerFieldSpec> &fields, std::string_view classname)
{
    const auto &p = trigger_profile();
    const auto *geometry = p.geometry(classname);
    if (!geometry)
        return;
    for (auto label : geometry->arguments)
        fields.push_back({label, label, p.script_argument_description, "0", TriggerFieldKind::Real,
                          p.minimum(TriggerFieldKind::Real), p.maximum(TriggerFieldKind::Real)});
}

// The largest box of the shape the class can have (equal X and Y, for a sphere Z too), in the middle of the given floor.
inline void fit_shape(std::string_view classname, Vec3 &minimum, Vec3 &maximum)
{
    const auto *geometry = trigger_profile().geometry(classname);
    if (!geometry)
        return;
    const bool sphere = geometry->shape == "point_gravity";
    const auto size = maximum - minimum;
    const double side = sphere ? std::min({size.x, size.y, size.z}) : std::min(size.x, size.y);
    const auto middle = (minimum + maximum) * 0.5;
    minimum = {middle.x - side * 0.5, middle.y - side * 0.5, minimum.z};
    maximum = {minimum.x + side, minimum.y + side, sphere ? minimum.z + side : maximum.z};
}
// Matches _utility.gnut CreateTriggerCylinderNoCylinderRadius.
// SetParams copies outer radius to all three dimensions.
inline bool server_script(const TriggerDraft &draft, std::string &output)
{
    if (!validate_trigger_draft(draft, output))
        return false;
    const auto *geometry = trigger_profile().geometry(draft.classname);
    if (!geometry || (geometry->shape != "point_gravity" && geometry->shape != "cylinder"))
        return false;
    const bool gravity = geometry->shape == "point_gravity";
    const auto cylinder_z = geometry->arguments.empty() ? std::string_view{} : geometry->arguments.front();
    if (!draft.outputs.empty())
    {
        output = "The map's script creates this trigger, so it cannot fire map outputs. Remove its connections.";
        return false;
    }
    const auto size = draft.maximum - draft.minimum;
    auto center = (draft.maximum + draft.minimum) * 0.5;
    if (size.x != size.y || (gravity && size.z != size.x))
    {
        output = gravity ? "SetParams requires equal X, Y and Z extents." : "Cylinder X and Y extents must match.";
        return false;
    }
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(9) << std::showpoint;
    s << "{\n    entity trigger = CreateEntity( \"" << draft.classname << "\" )\n";
    if (gravity)
    {
        s << "    trigger.SetParams( ";
        const auto &args = geometry->arguments;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            auto it = draft.properties.find(std::string(args[i]));
            if (it == draft.properties.end())
            {
                output = "Supply every gravity argument. Half the X extent supplies the outer radius.";
                return false;
            }
            if (i)
                s << ", ";
            std::istringstream input(it->second);
            input.imbue(std::locale::classic());
            double value{};
            if (!(input >> value))
            {
                output = "Invalid gravity argument.";
                return false;
            }
            s << value;
            if (i == 0)
                s << ", " << size.x * 0.5;
        }
        s << " )\n";
    }
    else
    {
        if (auto it = draft.properties.find(std::string(cylinder_z));
            !cylinder_z.empty() && it != draft.properties.end())
        {
            std::istringstream input(it->second);
            input.imbue(std::locale::classic());
            if (!(input >> center.z) || center.z < draft.minimum.z || center.z > draft.maximum.z)
            {
                output = "Cylinder origin Z must lie within the vertical bounds.";
                return false;
            }
        }
        s << "    trigger.SetRadius( " << size.x * 0.5 << " )\n"
          << "    trigger.SetAboveHeight( " << draft.maximum.z - center.z << " )\n"
          << "    trigger.SetBelowHeight( " << center.z - draft.minimum.z << " )\n";
    }
    s << "    trigger.SetOrigin( <" << center.x << ", " << center.y << ", " << center.z << "> )\n";
    for (const auto &[key, value] : draft.properties)
    {
        // Draft argument labels contain spaces. Only catalogued native identifiers
        // and printable, quote/backslash-free values pass draft validation.
        if (key.find(' ') != std::string::npos)
            continue;
        if (key == "targetname")
            s << "    SetTargetName( trigger, \"" << value << "\" )\n";
        else
            s << "    trigger.kv[\"" << key << "\"] = \"" << value << "\"\n";
    }
    s << "    DispatchSpawn( trigger )\n}\n";
    output = s.str();
    return true;
}
}
