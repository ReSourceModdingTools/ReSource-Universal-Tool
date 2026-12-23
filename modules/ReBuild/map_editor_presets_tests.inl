namespace brush_presets
{
void test_templates()
{
    std::string err;
    auto check = [&](bool ok, const char *why) {
        if (!ok)
            throw std::runtime_error(std::string(why) + " " + err);
    };
    Panel p;
    for (int k = Block; k < Custom; ++k)
    {
        if (k == Building)
            continue;
        p.origin = {};
        p.options = defaults(Kind(k));
        check(generate(p, "common/caulk"), names[k]);
        Editor e;
        check(insert(e, p, err), "Cannot insert preset");
        const auto n = p.preview.brushes.size();
        check(n > 0 && e.selection().size() == n, "Incomplete selection");
        std::string bytes;
        Document saved;
        check(serialize_project(e.document(), bytes, err) && parse_project(bytes, saved, err), "Preset round trip");
        check(saved.entities[0].brushes == e.document().entities[0].brushes, "Brush data changed");
        check(e.undo() && !e.can_undo() && e.document().entities[0].brushes.empty() && e.redo(), "Preset undo");
        check(capture(p, std::move(saved.entities[0].brushes), true, err), "Capture");
        p.options.count = 2;
        p.options.pitch = 256;
        check(generate(p, "other/material") && p.preview.brushes.size() == n * 2, "Repeat");
        auto &a = p.preview.brushes[0].faces[0];
        auto &b = p.preview.brushes[n].faces[0];
        check(a.material == "common/caulk" && b.points[0] == a.points[0] + Vec3{0, 0, 256}, "Stack pitch or material");
    }
    // Stairs: the ramp is 1 more brush of the clip surface, touches the front edge of every step, and is optional.
    p = {};
    p.options = defaults(Steps);
    check(generate(p, "common/caulk"), "Stairs");
    const auto with_ramp = p.preview.brushes.size();
    const auto low = p.preview.low, high = p.preview.high;
    p.options.ramp = false;
    check(generate(p, "common/caulk") && p.preview.brushes.size() == std::size_t(p.options.steps), "Stairs without ramp");
    check(with_ramp == std::size_t(p.options.steps) + 1 && p.preview.low == low && p.preview.high == high, "Stair ramp");
    // Buildings: assets come from a stand-in catalog; a model stacks by its own bounds height.
    Assets assets;
    assets.model = [](const std::string &name) {
        Resolved r;
        if (name == "loading")
            r.state = Resolved::Pending;
        else if (!name.empty())
        {
            r.state = Resolved::Ready;
            r.low = {-100, -50, -8};
            r.high = {100, 50, 312};
        }
        return r;
    };
    assets.material = [](const std::string &name) {
        Resolved r;
        if (name.starts_with("visible/"))
        {
            r.state = Resolved::Ready;
            r.high = {512, 256, 0};
        }
        else
            r.why = "not a visible game material.";
        return r;
    };
    p = Panel{};
    p.options = defaults(Building);
    check(!generate(p, "common/caulk", &assets), "Building without models accepted");
    for (auto &t : p.options.building.tiers)
        t.asset = "tier/model";
    p.options.building.tiers[1].repeat = 5;
    check(generate(p, "common/caulk", &assets) && p.preview.brushes.empty() && p.preview.props.size() == 7,
          "Model stack");
    check(p.preview.props[1].position.z == 320 + 8 && p.preview.high.z == 7 * 320, "Model spacing from bounds");
    {
        Editor e;
        const auto before = e.document().entities.size();
        check(insert(e, p, err) && e.selection().size() == 7 && e.document().entities.size() == before + 7,
              "Insert stacked models");
        check(e.document().entities.back().property("classname") == "prop_static" &&
                  e.document().entities.back().property("model") == "tier/model",
              "Stacked prop keys");
        check(e.undo() && e.document().entities.size() == before, "Building undo");
    }
    p.options.building.tiers[0].asset = "loading";
    check(!generate(p, "common/caulk", &assets) && p.pending, "Pending model");
    // Brush floors never use the tool material; non-visible materials are refused.
    auto &b = p.options.building;
    b.tiers = {b.tiers[1]};
    b.tiers[0].model = false;
    b.tiers[0].repeat = 4;
    b.tiers[0].height = 200;
    b.facade = "common/caulk";
    b.band_material = "visible/band";
    check(!generate(p, "visible/tool", &assets), "Tool facade accepted");
    b.facade = "visible/facade";
    b.roof = 16;
    b.roof_material = "visible/roof";
    Tier setback = b.tiers[0];
    setback.inset = 64;
    setback.repeat = 2;
    b.tiers.push_back(setback);
    check(generate(p, "common/caulk", &assets) && p.preview.brushes.size() == 2 * 6 + 1, "Brush floors");
    for (auto &brush : p.preview.brushes)
        for (auto &f : brush.faces)
            check(f.material.starts_with("visible/"), "Face without visible material");
    check(p.preview.high.z == 6 * 200 + 16, "Floor stack height");
    p.origin = {32, -16, 64};
    {
        Editor e;
        check(insert(e, p, err), "Insert brush floors");
        // The facade block's side faces carry one texture height per floor block.
        auto &floor = e.document().entities[0].brushes[0];
        bool fitted = false;
        for (auto &f : floor.faces)
        {
            auto n = cross(f.points[2] - f.points[0], f.points[1] - f.points[0]);
            if (std::abs(n.z) < std::max(std::abs(n.x), std::abs(n.y)))
                fitted |= std::abs(f.uv.scale_v * 256 - (200 - 16)) < 1e-9 &&
                          std::abs(-(64 + 200 - 16) / f.uv.scale_v + f.uv.shift_v) < 1e-6;
        }
        check(fitted, "Facade texture fit");
        check(e.undo(), "Brush floor undo");
    }
    // Parameter sets round-trip through the preset text.
    Options loaded;
    check(parse_building(serialize_building(p.options), loaded, err) && loaded.building == p.options.building &&
              loaded.width == p.options.width,
          "Building preset round trip");
    check(!parse_building("tier model 1 0 0 1 x\n", loaded, err), "Headerless building preset accepted");
    // Group presets (brushes plus entities) round-trip through the preset library format, local to their base centre.
    {
        Panel g;
        g.options = defaults(Block);
        check(generate(g, "common/caulk"), "Group source");
        auto brushes = g.preview.brushes;
        for (auto &b : brushes)
            shift(b, {1000, 2000, 300});
        Entity prop;
        prop.set_property("classname", "prop_dynamic");
        prop.set_property("model", "mdl/test.rmdl");
        prop.set_property("origin", "1000 2000 300");
        std::string raw;
        check(group_raw(brushes, {prop}, raw, err), "Group save");
        rsr::map::quick_presets::Preset preset;
        preset.name = "Group";
        preset.category = "Test";
        preset.kind = group_kind;
        preset.raw = raw;
        std::vector<rsr::map::quick_presets::Preset> parsed;
        check(rsr::map::quick_presets::parse(rsr::map::quick_presets::serialize(std::span(&preset, 1)), "test.json",
                                             parsed, err) &&
                  parsed.size() == 1 && parsed[0].kind == group_kind,
              "Group preset file round trip");
        std::vector<Brush> back;
        std::vector<Entity> entities;
        check(group_payload(parsed[0].raw, back, entities, err) && back.size() == brushes.size() &&
                  entities.size() == 1 && entities[0].property("model") == "mdl/test.rmdl",
              "Group payload");
        Geometry local;
        local.brushes = back;
        check(measure(local, err) && std::abs(local.low.z) < 1e-6 &&
                  std::abs(local.low.x + local.high.x) < 1e-6 && std::abs(local.low.y + local.high.y) < 1e-6,
              "Group not at its base centre");
        // A legacy .rbrush file (a project document) reads as the same group content.
        Document doc = Editor{}.document();
        for (auto b : brushes)
        {
            b.id = doc.next_id++;
            doc.entities.front().brushes.push_back(std::move(b));
        }
        std::string bytes, legacy;
        check(serialize_project(doc, bytes, err) && group_from_project(bytes, legacy, err) &&
                  group_payload(legacy, back, entities, err) && back.size() == brushes.size() && entities.empty(),
              "Legacy brush preset import");
        check(raw_member_text(raw_text("building", "rbuilding 1\n"), "building") == "rbuilding 1\n",
              "Building preset member");
    }
}
}
