// Adjust last operation: the operators beyond move and transform. Each one runs its action through the same Rerun the
// box uses, so what the box shows is exactly what the action did, and editing a row redoes it from the start as one
// undo step. Strokes (sculpt, material paint, terrain paint) record their dabs and replay them with the edited brush
// values. Fields show only what the operator really reads; text options (materials, effect names) stay as they were.
// Included by map_editor_panels.cpp after map_editor_redo_box.inl; declared in map_editor_internal.hpp.

bool thicken_selected_terrain(State &s); // map_editor_right.inl
std::vector<ScatterSurfaceTriangle> scatter_brush_surfaces(const Geometry &geometry, std::span<const TerrainPoint> stroke,
                                                           double radius); // map_editor_panels.cpp

namespace redo_box
{
namespace ops
{
inline const char *degrees()
{
    return "\xC2\xB0";
}
inline double step(const State &s)
{
    return (s.grid > 0 ? s.grid : 1) / 8;
}
inline std::vector<std::string> falloffs()
{
    return {"Smooth", "Linear", "Sharp", "Soft", "Constant"};
}
inline bool same(double a, double b)
{
    return a == b || std::abs(a - b) <= 1e-12 * std::max(1., std::max(std::abs(a), std::abs(b)));
}
// A stroke's dabs can differ (invert held part way, flatten height picked per dab). A row the user did not change
// leaves every dab's own value; a changed row sets it on all of them.
template <class T> void override_value(T &dab, double shown, double edited, T value)
{
    if (!same(shown, edited))
        dab = value;
}
} // namespace ops

bool act(State &s, std::string name, std::vector<Field> fields, Rerun run, std::string &error)
{
    const auto token = begin(s);
    error.clear();
    bool ok = false;
    try
    {
        ok = run(s, fields, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        ok = false;
    }
    if (!ok)
    {
        undo_to(s, token.revision); // a refused action leaves nothing behind
        return false;
    }
    offer(s, token, std::move(name), std::move(fields), std::move(run));
    return true;
}

bool snap(State &s, double grid)
{
    std::string error;
    // snap_selection's own bound: a grid must be positive; 0 changes nothing.
    return act(s, "Snap to grid", {number("Grid", grid, "u", ops::step(s), 0)},
               [](State &st, const std::vector<Field> &f, std::string &) {
                   return f[0].value > 0 && st.editor.snap_selection(f[0].value);
               },
               error);
}

bool clip(State &s, const BrushClipOptions &options, std::string &error)
{
    return act(s, "Clip brushes",
               {number("Normal X", options.normal.x, {}, .01), number("Y", options.normal.y, {}, .01),
                number("Z", options.normal.z, {}, .01), number("Distance", options.distance, "u", ops::step(s)),
                toggle("Keep negative side", options.keep_negative)},
               [options](State &st, const std::vector<Field> &f, std::string &err) {
                   auto o = options;
                   o.normal = {f[0].value, f[1].value, f[2].value};
                   o.distance = f[3].value;
                   o.keep_negative = f[4].on;
                   st.brush_clip.normal = o.normal;
                   st.brush_clip.distance = o.distance;
                   st.brush_clip.keep_negative = o.keep_negative;
                   return clip_selected_brushes(st.editor, o, err);
               },
               error);
}

bool primitive(State &s, const BrushPrimitiveOptions &options, std::vector<ObjectId> &created, std::string &error)
{
    using K = BrushPrimitiveKind;
    const bool ring = options.kind == K::CurvedWall || options.kind == K::Arch;
    const bool cone = options.kind == K::Cone;
    const double u = ops::step(s);
    std::vector<Field> f{number("Pivot X", options.pivot.x, "u", u),
                         number("Y", options.pivot.y, "u", u),
                         number("Z", options.pivot.z, "u", u),
                         choice("Axis", {"X", "Y", "Z"}, int(options.axis)),
                         number("Radius", options.radius, "u", u, 0)};
    if (cone)
        f.push_back(number("Top radius", options.top_radius, "u", u, 0));
    f.push_back(number("Height", options.height, "u", u, 0));
    if (ring)
    {
        f.push_back(number("Thickness", options.thickness, "u", u, 0));
        f.push_back(number("Start angle", options.start_angle, ops::degrees(), 1));
        f.push_back(number("End angle", options.end_angle, ops::degrees(), 1));
    }
    f.push_back(number("Segments", options.segments, {}, 1, ring ? 1 : 3,
                       unbounded));
    const auto read = [options, ring, cone](const std::vector<Field> &v) {
        auto o = options;
        std::size_t i = 0;
        o.pivot = {v[0].value, v[1].value, v[2].value};
        o.axis = BrushPrimitiveAxis(v[3].choice);
        i = 4;
        o.radius = v[i++].value;
        if (cone)
            o.top_radius = v[i++].value;
        o.height = v[i++].value;
        if (ring)
        {
            o.thickness = v[i++].value;
            o.start_angle = v[i++].value;
            o.end_angle = v[i++].value;
        }
        o.segments = unsigned(std::llround(std::max(0., v[i++].value)));
        return o;
    };
    const auto token = begin(s);
    if (!apply_brush_primitive(s.editor, options, created, error))
        return false;
    offer(s, token, "Add shape", std::move(f), [read](State &st, const std::vector<Field> &v, std::string &err) {
        const auto o = read(v);
        std::vector<ObjectId> made;
        if (!apply_brush_primitive(st.editor, o, made, err))
            return false;
        st.primitives.options = o;
        return true;
    });
    return true;
}

bool particle(State &s, Vec3 position, ObjectId &id, std::string &error)
{
    const auto options = s.particle;
    const auto token = begin(s);
    if (!place_particle(s.editor, position, options, id, error))
        return false;
    const double u = ops::step(s);
    offer(s, token, "Add particle",
          {number("Location X", position.x, "u", u), number("Y", position.y, "u", u), number("Z", position.z, "u", u),
           number("Scale", options.scale, {}, .01, 0), toggle("Start active", options.start_active)},
          [options](State &st, const std::vector<Field> &f, std::string &err) {
              auto o = options;
              o.scale = f[3].value;
              o.start_active = f[4].on;
              ObjectId made{};
              return place_particle(st.editor, {f[0].value, f[1].value, f[2].value}, o, made, err);
          });
    return true;
}

bool vegetation(State &s, std::span<const TerrainPoint> stroke, VegetationScatterResult &result, std::string &error)
{
    const auto points = std::make_shared<const std::vector<TerrainPoint>>(stroke.begin(), stroke.end());
    const auto run = [points](State &st, const VegetationScatterOptions &o, VegetationScatterResult &out,
                              std::string &err) {
        auto surfaces = scatter_brush_surfaces(st.geometry(), *points, o.radius);
        std::vector<Vec3> centers;
        centers.reserve(points->size());
        for (auto p : *points)
            centers.push_back({p.x, p.y, p.z});
        // Slopes and bumps: the models' own bases seat them, on ground that reaches past the brush by their width.
        auto seated = o;
        auto seating = std::make_shared<PropSeating>();
        double reach = 0;
        for (const auto &name : o.model_paths)
        {
            map_assets_request_model_visible(name);
            const auto model = map_assets_get_model(name);
            if (!model && map_assets_status(name, MapAssetKind::Model).pending)
            {
                err = "The plant models are still loading. Paint again in a moment.";
                return false;
            }
            if (!model)
                continue; // no preview of it: placed by its origin
            auto footprint = prop_footprint(*model);
            reach = std::max(reach, footprint.reach * o.max_scale);
            seating->footprints[rsr::lower(name)] = std::move(footprint);
        }
        seating->ground = prop_ground_of(scatter_brush_surfaces(st.geometry(), *points, o.radius + reach));
        seated.seating = std::move(seating);
        return commit_vegetation_stroke(st.editor, surfaces, centers, seated, out, err);
    };
    const auto options = s.vegetation;
    const auto token = begin(s);
    if (!run(s, options, result, error))
        return false;
    const double u = ops::step(s);
    const auto *deg = ops::degrees();
    offer(s, token, "Scatter vegetation",
          {number("Radius", options.radius, "u", u, 0), number("Count", options.count, {}, 1, 0, vegetation_max_per_stroke),
           number("Density", options.density_per_10000_units2, {}, .1, 0, vegetation_max_density),
           number("Min spacing", options.min_spacing, "u", u, 0), number("Max slope", options.max_slope_degrees, deg, 1, 0, 90),
           number("Min scale", options.min_scale, {}, .01, 0), number("Max scale", options.max_scale, {}, .01, 0),
           number("Min yaw", options.min_yaw_degrees, deg, 1), number("Max yaw", options.max_yaw_degrees, deg, 1),
           number("Max tilt", options.max_tilt_degrees, deg, 1, 0, 90),
           number("Surface offset", options.surface_offset, "u", u), number("Seed", double(options.seed), {}, 1, 0)},
          [run, options](State &st, const std::vector<Field> &f, std::string &err) {
              auto o = options;
              o.radius = f[0].value;
              o.count = std::uint32_t(std::llround(f[1].value));
              o.density_per_10000_units2 = f[2].value;
              o.min_spacing = f[3].value;
              o.max_slope_degrees = f[4].value;
              o.min_scale = f[5].value;
              o.max_scale = f[6].value;
              o.min_yaw_degrees = f[7].value;
              o.max_yaw_degrees = f[8].value;
              o.max_tilt_degrees = f[9].value;
              o.surface_offset = f[10].value;
              o.seed = std::uint64_t(std::llround(std::max(0., f[11].value)));
              VegetationScatterResult out;
              if (!run(st, o, out, err))
                  return false;
              st.vegetation = o;
              return true;
          });
    return true;
}

// ------------------------------------------------------------------ strokes
struct StrokeRecord
{
    bool open = false;
    Token token;
    ObjectId paint_layer{};
    std::uint64_t last{}; // revision after the last recorded dab: anything newer means the stroke was interrupted
    std::vector<std::pair<ObjectId, TerrainBrushOptions>> sculpt;
    std::vector<std::pair<ObjectId, TerrainMaterialPaintOptions>> material;
};
inline StrokeRecord &stroke_record()
{
    static StrokeRecord record;
    return record;
}
void stroke_begin(State &s)
{
    auto &r = stroke_record();
    r = {};
    if (rerunning())
        return;
    r.open = true;
    r.token = begin(s);
    r.paint_layer = s.paint_layer;
}
bool sculpt_dab(State &s, ObjectId target, const TerrainBrushOptions &options, std::string &error)
{
    const bool ok = s.editor.terrain_brush(target, options, error);
    auto &r = stroke_record();
    if (r.open && !rerunning() && (ok || error.empty()))
    {
        auto kept = options;
        kept.cancel = nullptr;
        r.sculpt.emplace_back(target, kept);
        r.last = s.editor.revision();
    }
    return ok;
}
bool material_dab(State &s, ObjectId target, const TerrainMaterialPaintOptions &options, std::string &error)
{
    const bool ok = s.editor.terrain_material_brush(target, options, error);
    auto &r = stroke_record();
    if (r.open && !rerunning() && (ok || error.empty()))
    {
        auto kept = options;
        kept.cancel = nullptr;
        r.material.emplace_back(target, kept);
        r.last = s.editor.revision();
    }
    return ok;
}
namespace ops
{
// Replays dabs inside one transaction: the same merging the live stroke had, so it stays one undo step.
template <class Dab, class Brush>
bool replay(State &st, const std::vector<std::pair<ObjectId, Dab>> &dabs, Brush &&brush, std::string &err)
{
    st.editor.begin_transaction();
    for (const auto &[id, dab] : dabs)
        if (!brush(id, dab, err) && !err.empty())
        {
            st.editor.end_transaction();
            return false;
        }
    st.editor.end_transaction();
    err.clear();
    return true;
}
inline void offer_sculpt(State &s, const Token &token, std::vector<std::pair<ObjectId, TerrainBrushOptions>> recorded)
{
    using M = TerrainBrushMode;
    const auto dabs = std::make_shared<const decltype(recorded)>(std::move(recorded));
    const auto &first = dabs->front().second;
    const M mode = first.mode;
    std::string name = "Sculpt";
    for (const auto &entry : terrain_brushes)
        if (entry.mode == mode)
            name = entry.label;
    const double u = step(s);
    // TerrainBrush's own bounds (map_terrain_brush.cpp validation).
    std::vector<Field> f{number("Radius", first.radius, "u", u, .001, terrain_brush_extent()),
                         number("Strength", first.strength, {}, 1, 0, terrain_brush_extent()),
                         number("Hardness", first.hardness, {}, .01, 0, .95),
                         choice("Falloff", falloffs(), int(first.falloff))};
    const bool signed_mode = mode == M::RaiseLower || mode == M::Noise || mode == M::Build;
    if (signed_mode)
        f.push_back(toggle("Invert", first.inverse));
    if (mode == M::Flatten)
        f.push_back(number("Target height", first.target_height, "u", u));
    if (mode == M::Erode)
        f.push_back(number("Talus angle", first.talus_degrees, degrees(), 1, 0, 89));
    if (mode == M::Noise)
    {
        f.push_back(number("Noise scale", first.noise_scale, "u", u, .001, terrain_brush_extent()));
        f.push_back(number("Octaves", first.noise_octaves, {}, 1, 1, terrain_noise_max_octaves(first.noise_scale)));
        f.push_back(number("Seed", double(first.noise_seed), {}, 1, 0));
    }
    if (mode == M::Terrace)
    {
        f.push_back(number("Step", first.terrace_step, "u", u, .001, 1e7));
        f.push_back(number("Offset", first.terrace_offset, "u", u));
    }
    const auto shown = f;
    offer(s, token, name, std::move(f),
          [dabs, shown, mode, signed_mode](State &st, const std::vector<Field> &v, std::string &err) {
              return replay(
                  st, *dabs,
                  [&](ObjectId id, TerrainBrushOptions o, std::string &e) {
                      std::size_t i = 0;
                      override_value(o.radius, shown[i].value, v[i].value, v[i].value), ++i;
                      override_value(o.strength, shown[i].value, v[i].value, v[i].value), ++i;
                      override_value(o.hardness, shown[i].value, v[i].value, v[i].value), ++i;
                      if (v[i].choice != shown[i].choice)
                          o.falloff = TerrainFalloff(v[i].choice);
                      ++i;
                      if (signed_mode)
                      {
                          if (v[i].on != shown[i].on)
                              o.inverse = v[i].on;
                          ++i;
                      }
                      if (mode == M::Flatten)
                          override_value(o.target_height, shown[i].value, v[i].value, v[i].value), ++i;
                      if (mode == M::Erode)
                          override_value(o.talus_degrees, shown[i].value, v[i].value, v[i].value), ++i;
                      if (mode == M::Noise)
                      {
                          override_value(o.noise_scale, shown[i].value, v[i].value, v[i].value), ++i;
                          override_value(o.noise_octaves, shown[i].value, v[i].value,
                                         unsigned(std::llround(v[i].value))),
                              ++i;
                          override_value(o.noise_seed, shown[i].value, v[i].value,
                                         std::uint64_t(std::llround(std::max(0., v[i].value)))),
                              ++i;
                      }
                      if (mode == M::Terrace)
                      {
                          override_value(o.terrace_step, shown[i].value, v[i].value, v[i].value), ++i;
                          override_value(o.terrace_offset, shown[i].value, v[i].value, v[i].value), ++i;
                      }
                      return st.editor.terrain_brush(id, o, e);
                  },
                  err);
          });
}
inline void offer_material(State &s, const Token &token,
                           std::vector<std::pair<ObjectId, TerrainMaterialPaintOptions>> recorded)
{
    const auto dabs = std::make_shared<const decltype(recorded)>(std::move(recorded));
    const auto &first = dabs->front().second;
    const double u = step(s);
    // TerrainMaterialPainter's own bounds (map_terrain_material_paint.cpp validation).
    std::vector<Field> f{choice("Mode", {"Paint", "Erase", "Smooth"}, int(first.mode)),
                         number("Radius", first.radius, "u", u, 0, 1e7),
                         number("Strength", first.strength, {}, .1, 0, 1e4),
                         number("Hardness", first.hardness, {}, .01, 0, 1),
                         choice("Falloff", falloffs(), int(first.falloff))};
    const auto shown = f;
    offer(s, token, "Paint material", std::move(f),
          [dabs, shown](State &st, const std::vector<Field> &v, std::string &err) {
              return replay(
                  st, *dabs,
                  [&](ObjectId id, TerrainMaterialPaintOptions o, std::string &e) {
                      if (v[0].choice != shown[0].choice)
                          o.mode = TerrainMaterialPaintMode(v[0].choice);
                      override_value(o.radius, shown[1].value, v[1].value, v[1].value);
                      override_value(o.strength, shown[2].value, v[2].value, v[2].value);
                      override_value(o.hardness, shown[3].value, v[3].value, v[3].value);
                      if (v[4].choice != shown[4].choice)
                          o.falloff = TerrainFalloff(v[4].choice);
                      return st.editor.terrain_material_brush(id, o, e);
                  },
                  err);
          });
}
} // namespace ops
void stroke_end(State &s)
{
    auto &r = stroke_record();
    if (!r.open)
        return;
    r.open = false;
    if (s.editor.revision() != r.last)
        r = {}; // another edit came after the stroke: it can no longer be redone on its own
    if (!r.sculpt.empty())
        ops::offer_sculpt(s, r.token, std::move(r.sculpt));
    else if (!r.material.empty())
        ops::offer_material(s, r.token, std::move(r.material));
    r = {};
}
void paint_stroke_end(State &s, std::span<const TerrainPoint> stroke, const TerrainPaintOptions &options,
                      std::vector<FaceRef> faces)
{
    auto &r = stroke_record();
    if (!r.open || stroke.empty())
    {
        r = {};
        return;
    }
    const auto token = r.token;
    const ObjectId layer = r.paint_layer;
    r = {};
    const auto points = std::make_shared<const std::vector<TerrainPoint>>(stroke.begin(), stroke.end());
    auto o = options;
    o.occupied.clear(); // borrowed document pointers end with the stroke; commit_terrain_paint fills its own
    const auto surface_brush = s.material_brush;
    const double u = ops::step(s);
    // TerrainPaint's own bounds: positive radius and cell size.
    offer(s, token, "Paint terrain",
          {number("Radius", o.radius, "u", u, 0), number("Cell size", o.cell_size, "u", u, 0),
           number("Height", o.height, "u", u)},
          [points, o, layer, surface_brush, faces = std::move(faces)](State &st, const std::vector<Field> &f,
                                                                      std::string &err) {
              for (const auto &face : faces)
                  if (!lay_terrain_on_face(st, face, f[1].value, err))
                      return false;
              auto again = o;
              again.radius = f[0].value;
              again.cell_size = f[1].value;
              again.height = f[2].value;
              ObjectId made = layer;
              TerrainPaintStats stats;
              // A face that already had the material only became terrain: nothing was left to paint.
              if (!commit_terrain_paint(st.editor, *points, again, layer, made, stats, err, &surface_brush) &&
                  (faces.empty() || !err.empty()))
                  return false;
              st.paint_layer = made;
              return true;
          });
}

// ------------------------------------------------------------------ capture check
// Runs an action on the open map, adjusts it through the box, checks the result is one undo step from the start and
// that refused values leave no partial edit. Leaves the box open on the adjusted result for the screenshot.
bool capture_action(State &s, const std::string &action, std::string &report)
{
    std::string error;
    const auto line = [&](const std::string &text) {
        report += text + "\n";
    };
    const auto fail = [&](const std::string &text) {
        line("FAIL " + text);
        return false;
    };
    auto &slot = current();
    // Undo and redo close the box, as they do for the user; one more edit of a row, the way the user adjusts,
    // leaves a live box for the captured frame.
    const auto leave_open = [&](std::size_t row, double value) {
        if (!slot)
            return fail("the box closed before the last adjustment");
        slot->fields[row].value = value;
        apply(s, *slot);
        if (!slot || !slot->error.empty() || s.editor.revision() != slot->after)
            return fail("the last adjustment was not applied");
        expanded() = true;
        line("ok box left open: " + slot->name);
        return true;
    };
    const auto check_one_step = [&](const char *what) {
        auto &op = *slot;
        const auto after = s.editor.revision();
        if (!s.editor.undo() || s.editor.revision() != op.before.revision)
            return fail(std::string(what) + ": one undo did not return to the start");
        if (!s.editor.redo() || s.editor.revision() != after)
            return fail(std::string(what) + ": redo did not return to the adjusted result");
        op.after = s.editor.revision();
        line(std::string("ok ") + what + ": one undo returns to the start, redo restores it");
        return true;
    };
    if (action == "start-menu" || action == "start-offer")
    {
        (action == "start-menu" ? s.show_start_menu : s.offer_reference_map) = true;
        return true;
    }
    if (action == "sculpt" || action == "material")
    {
        const TerrainMesh *mesh = nullptr;
        for (const auto &t : s.editor.document().terrains)
            if (t.kind == TerrainMeshKind::Surface && !t.vertices.empty())
                mesh = &t;
        if (!mesh)
            return fail("no terrain surface in the map");
        const auto id = mesh->id;
        if (action != "sculpt" && mesh->material_layers.size() < 2)
        {
            // Material paint needs 2 layers; set them as the layer panel does, from materials the map already uses.
            std::vector<std::string> layers = mesh->material_layers;
            const auto add = [&](const std::string &name) {
                if (!name.empty() && layers.size() < 2 && std::find(layers.begin(), layers.end(), name) == layers.end())
                    layers.push_back(name);
            };
            for (const auto &name : mesh->materials)
                add(name);
            for (const auto &e : s.editor.document().entities)
                for (const auto &brush : e.brushes)
                    for (const auto &face : brush.faces)
                        add(face.material);
            if (layers.size() < 2)
                return fail("the map uses fewer than 2 materials to make terrain layers from");
            if (!s.editor.set_terrain_material_layers(id, layers, error))
                return fail("terrain layers: " + error);
            line("ok terrain layers set: " + layers[0] + ", " + layers[1]);
            mesh = nullptr;
        }
        for (const auto &t : s.editor.document().terrains)
            if (t.id == id)
                mesh = &t;
        const auto &v = mesh->vertices[mesh->vertices.size() / 2].position;
        const TerrainPoint centre{v.x, v.y, v.z};
        s.editor.select(id);
        const auto start = s.editor.revision();
        stroke_begin(s);
        s.editor.begin_transaction();
        for (int i = 0; i < 6; ++i)
        {
            const TerrainPoint at{centre.x + i * 8.0, centre.y, centre.z};
            if (action == "sculpt")
            {
                TerrainBrushOptions o;
                o.mode = TerrainBrushMode::RaiseLower;
                o.center = at;
                o.radius = 96;
                o.strength = 400;
                o.seconds = .05;
                if (!sculpt_dab(s, id, o, error) && !error.empty())
                    return fail("sculpt dab: " + error);
            }
            else
            {
                auto o = s.material_brush;
                o.center = at;
                o.radius = 96;
                o.seconds = .05;
                if (!material_dab(s, id, o, error) && !error.empty())
                    return fail("material dab: " + error);
            }
        }
        s.editor.end_transaction();
        stroke_end(s);
        if (!slot)
            return fail("the stroke offered no box (nothing changed?)");
        line("ok stroke box: " + slot->name + ", " + std::to_string(slot->fields.size()) + " rows");
        const auto field = std::size_t(action == "sculpt" ? 0 : 1);
        slot->fields[field].value *= 2;
        apply(s, *slot);
        if (!slot || !slot->error.empty() || s.editor.revision() == start)
            return fail("radius x2 was not applied: " + (slot ? slot->error : std::string("box closed")));
        line("ok radius x2 replayed");
        if (!check_one_step("stroke"))
            return false;
        // Refused values: the brush rejects a negative strength. No partial edit, last good result back.
        const auto good = s.editor.revision();
        const auto good_doc = s.editor.document().terrains.size();
        slot->fields[field + 1].lo = -unbounded;
        slot->fields[field + 1].value = -5;
        apply(s, *slot);
        if (!slot || slot->error.empty())
            return fail("a negative strength was not refused");
        if (s.editor.revision() == start || s.editor.document().terrains.size() != good_doc)
            return fail("refused values left the document at the start or partly edited");
        line("ok refused strength: '" + slot->error + "', last good result restored (revision " +
             std::to_string(good) + " -> " + std::to_string(s.editor.revision()) + ")");
        slot->fields[field + 1].lo = 0;
        if (!check_one_step("after refusal"))
            return false;
        return leave_open(field, slot->fields[field].value * 1.5);
    }
    if (action == "thicken" || action == "particle")
    {
        // The generic act path: the action runs once, a row edit runs it again from the start.
        const TerrainMesh *mesh = nullptr;
        for (const auto &t : s.editor.document().terrains)
            if (t.kind == TerrainMeshKind::Surface && !t.vertices.empty())
                mesh = &t;
        if (!mesh)
            return fail("no terrain surface in the map");
        const auto start = s.editor.revision();
        const double g = s.grid > 0 ? s.grid : 16;
        if (action == "thicken")
        {
            s.editor.select(mesh->id);
            s.terrain_thickness = float(2 * g);
            if (!thicken_selected_terrain(s))
                return fail("thicken: " + s.status);
        }
        else
        {
            const auto &v = mesh->vertices[mesh->vertices.size() / 2].position;
            ObjectId id{};
            if (!particle(s, {v.x, v.y, v.z + 8}, id, error))
                return fail("particle: " + error);
        }
        if (!slot || s.editor.revision() == start)
            return fail(action + " offered no box");
        line("ok " + action + " box: " + slot->name + ", " + std::to_string(slot->fields.size()) + " rows");
        slot->fields[0].value += action == "thicken" ? 2 * g : 4 * g;
        apply(s, *slot);
        if (!slot || !slot->error.empty())
            return fail(action + " adjustment failed: " + (slot ? slot->error : std::string("box closed")));
        if (action == "thicken" && std::abs(s.terrain_thickness - 4 * g) > 1e-3)
            return fail("thicken adjustment did not use the new thickness");
        line("ok " + action + " adjusted");
        if (!check_one_step(action.c_str()))
            return false;
        return leave_open(0, slot->fields[0].value + g);
    }
    // move (default): moves the selection, or the first brush when nothing is selected.
    if (s.editor.selection().empty())
        for (const auto &e : s.editor.document().entities)
            if (!e.brushes.empty())
            {
                s.editor.select(e.brushes.front().id);
                break;
            }
    if (s.editor.selection().empty())
        return fail("nothing to move");
    Vec3 lo0, hi0, lo1, hi1;
    if (!selection_extent(s.editor, s.editor.selection(), lo0, hi0))
        return fail("selection has no extent");
    const double g = s.grid > 0 ? s.grid : 16;
    if (!move(s, {4 * g, 0, 0}))
        return fail("move refused");
    if (!slot || slot->name != "Move")
        return fail("move offered no box");
    line("ok move box: " + std::to_string(slot->fields.size()) + " rows");
    slot->fields[0].value = 8 * g;
    slot->fields[2].value = 2 * g;
    apply(s, *slot);
    if (!slot || !slot->error.empty())
        return fail("adjusting the move failed");
    selection_extent(s.editor, s.editor.selection(), lo1, hi1);
    const Vec3 d = lo1 - lo0;
    if (std::abs(d.x - 8 * g) > 1e-6 || std::abs(d.y) > 1e-6 || std::abs(d.z - 2 * g) > 1e-6)
        return fail("adjusted move ended at the wrong offset");
    line("ok adjusted move: X " + std::to_string(d.x) + " Z " + std::to_string(d.z) + " from the start");
    if (!check_one_step("move"))
        return false;
    if (action == "snap")
    {
        if (!snap(s, g / 2) && !slot)
            line("note snap changed nothing (already on the grid)");
        else if (slot && slot->name == "Snap to grid")
            line("ok snap box offered");
    }
    return leave_open(0, 6 * g);
}
} // namespace redo_box
