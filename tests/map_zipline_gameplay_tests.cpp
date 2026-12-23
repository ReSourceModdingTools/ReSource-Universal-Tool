#include "formats/map_zipline_gameplay.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include <stdexcept>

namespace rsr::map
{
void test_zipline_gameplay()
{
    using Kind = GameplayKind;
    Editor editor;
    ZiplineGameplayState d;
    std::string error;
    auto check = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    auto place = [&](Kind kind) {
        d.kind = kind;
        if (!place_zipline_gameplay(editor, d, error))
            throw std::runtime_error(error);
    };
    place(Kind::JumpPad);
    check(editor.document().entities.back().property("editorclass") == "script_survival_jumppad",
          "Jump pad callback key");
    place(Kind::Bin);
    check(editor.document().entities.back().property("script_name") == "survival_lootbin", "Loot marker key");
    place(Kind::PlainDoor);
    check(editor.document().entities.back().property("script_name") == "survival_door_plain", "Door callback key");
    place(Kind::Rope);
    check(editor.selection().size() == 2 && zipline_rope_lines(editor.document()).size() == 1,
          "Rope target resolution");
    {
        const auto &rope_end = editor.document().entities.back();
        const auto &rope_start = editor.document().entities[editor.document().entities.size() - 2];
        const double sag = std::stod(rope_end.property("ZiplineSagHeight"));
        check(rope_start.origin().z - sag > d.origin.z && rope_end.origin().z - sag > d.end.z,
              "A rope hangs above the ground it was placed on");
    }
    check(editor.undo() && zipline_rope_lines(editor.document()).empty() && editor.redo(), "Atomic rope history");
    place(Kind::Rope);
    check(zipline_rope_lines(editor.document()).size() == 2, "Rope target collision");
    const auto revision = editor.revision();
    d.end = d.origin;
    check(!place_zipline_gameplay(editor, d, error), "Coincident rope accepted");
    check(editor.revision() == revision, "Draft validation mutated document");
    for (const auto kind : {Kind::Bin, Kind::SupportBin})
    {
        place(kind);
        const auto *bin = identify_zipline_gameplay(editor.document().entities.back());
        check(bin && bin->kind == kind, "Loot bins with 1 model keep their own preset");
    }
    place(Kind::Lift);
    const auto &lift = editor.document().entities.back();
    check(lift.property("classname") == "info_target" && lift.property("script_name") == "rut_gravity_lift" &&
              identify_zipline_gameplay(lift)->kind == Kind::Lift,
          "SDK lift marker");
    {
        // A hover tank: 1 undo step, its ground points under it, its interior linked from its mover.
        Editor tanks;
        d.kind = Kind::HoverTank;
        const auto kept = d.angles;
        d.angles = {0, 90, 0};
        const auto before = tanks.document().entities.size();
        if (!place_zipline_gameplay(tanks, d, error))
            throw std::runtime_error(error);
        const Entity *mover = nullptr;
        std::size_t ground = 0, linked = 0;
        for (const auto &e : tanks.document().entities)
            if (!e.property(hover_tank_ground_key).empty())
                mover = &e;
        check(mover && identify_zipline_gameplay(*mover)->kind == Kind::HoverTank && mover->origin().z > d.origin.z,
              "Hover tank mover");
        for (const auto &e : tanks.document().entities)
        {
            check(e.property("parentBrushModel").empty(), "Assembly part names a brush model of its source map");
            check(!e.property("classname").starts_with("func_brush") || !e.property("*coll0").empty(),
                  "Hover tank brush part without its collision");
            if (e.property("script_name") == mover->property(hover_tank_ground_key))
                ground += e.origin().z == d.origin.z && e.property("instance_name") == mover->property("instance_name");
            if (e.property("script_name") == "_hover_tank_interior")
                for (const auto &[key, value] : mover->properties)
                    linked += key.starts_with("link_to_guid_") && value == e.property("link_guid");
        }
        check(ground == 3 && linked == 1, "Hover tank ground points and interior");
        check(tanks.undo() && tanks.document().entities.size() == before, "Atomic hover tank history");
        d.angles = kept;
    }
    d.angles.y = 90;
    place(Kind::VaultSet);
    {
        const auto &items = editor.document().entities;
        const auto &panel = items.back();
        const auto &a = items[items.size() - 3];
        const auto &b = items[items.size() - 2];
        check(editor.selection().size() == 3 && length(panel.origin() - Vec3{6, 1, 54}) < 1e-6, "Vault placement");
        check(a.property("classname") == "prop_door" && a.property("script_name") == "LootVaultDoor" &&
                  b.property("script_name") == "LootVaultDoorRight" &&
                  b.property("link_to_guid_0") == a.property("link_guid") &&
                  panel.property("script_name") == "LootVaultPanel",
              "Vault callback identities");
    }
    check(editor.undo() && editor.document().entities.back().property("script_name") == "rut_gravity_lift" &&
              editor.redo(),
          "Atomic vault history");
    ObjectId a{}, b{};
    ZiplineDraft path;
    path.bends.resize(14);
    path.bends[3].z = -8;
    path.end_detach_distance = 100;
    if (!place_zipline(editor, path, a, b, error))
        throw std::runtime_error(error);
    check(editor.set_entity_property(a, "DetachEndOnSpawn", "0") &&
              editor.set_entity_property(a, "ZiplineFadeDistance", "20000") &&
              editor.set_entity_property(b, "ZiplineBreakableBasePosition", "1 2 3"),
          "Optional endpoint fields");
    Document cable;
    if (!prepare_zipline_runtime(editor.document(), cable, error))
        throw std::runtime_error(error);
    const auto &start = cable.entities[cable.entities.size() - 2];
    check(start.property("_zipline_rest_point_15") == "128 0 64" && start.property("ZiplineFadeDistance") == "20000" &&
              cable.entities.back().property("ZiplineAutoDetachDistance") == "100",
          "Rest samples and endpoint settings");
    cable.entities[cable.entities.size() - 2].set_property("_zipline_rest_point_16", "1 2 3");
    check(!validate_runtime_ziplines(cable, error), "Out-of-profile rest path accepted");
    d.angles.y = 90;
    place(Kind::DoubleDoor);
    place(Kind::DoubleDoor);
    const auto &entities = editor.document().entities;
    const auto &left = entities[entities.size() - 2];
    const auto &right = entities.back();
    check(length(left.origin() - Vec3{0, -60, 0}) < 1e-6 && length(right.origin() - Vec3{0, 60, 0}) < 1e-6,
          "Rotated door pivots");
    check(!left.property("link_guid").empty() && left.property("link_guid") == right.property("link_to_guid_0") &&
              right.property("link_guid") == left.property("link_to_guid_0"),
          "Reciprocal door links");
    Document runtime, parsed;
    std::string text;
    if (!prepare_zipline_runtime(editor.document(), runtime, error) || !serialize(runtime, text, error) ||
        !parse(text, parsed, error) || !validate_runtime_ziplines(parsed, error))
        throw std::runtime_error(error);
    check(zipline_rope_lines(parsed).size() == 2, "Rope links changed during serialization");
}
}
