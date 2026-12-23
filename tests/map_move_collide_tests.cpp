#include "modules/ReBuild/map_move_collide.hpp"
#include <cmath>
#include <initializer_list>
#include <utility>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void collide_need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
bool brush_bounds(const Document &d, ObjectId id, MoveSnapBounds &out)
{
    for (const auto &e : d.entities)
        for (const auto &b : e.brushes)
            if (b.id == id)
            {
                MoveConvex c;
                std::string error;
                if (!move_convex_from_brush(b, c, error))
                    return false;
                out = {id, c.vertices.front(), c.vertices.front()};
                for (auto p : c.vertices)
                {
                    out.minimum = {std::min(out.minimum.x, p.x), std::min(out.minimum.y, p.y),
                                   std::min(out.minimum.z, p.z)};
                    out.maximum = {std::max(out.maximum.x, p.x), std::max(out.maximum.y, p.y),
                                   std::max(out.maximum.z, p.z)};
                }
                return true;
            }
    return false;
}
bool near(double a, double b)
{
    return std::abs(a - b) < 1e-5;
}
}
void test_map_move_collide()
{
    // Kept universe: edits followed through the editor journal (in place or by rebuild) resolve exactly like a fresh
    // reset of the same document, and moving objects never block themselves.
    {
        const Vec3 kx[] = {{1, 0, 0}}, knone[1]{};
        Editor kept_editor;
        const auto mover = kept_editor.add_box({0, 0, 0}, {16, 16, 16});
        const auto wall = kept_editor.add_box({32, -64, -64}, {48, 64, 64});
        kept_editor.add_box({48, -64, -64}, {64, 64, 64});
        const auto kept_sources = [&] {
            MoveSources s;
            s.brush_bounds = [&](ObjectId id, MoveSnapBounds &out) {
                return brush_bounds(kept_editor.document(), id, out);
            };
            return s;
        };
        const ObjectId moved[] = {mover};
        MoveCollider kept;
        auto same_as_fresh = [&](const char *why) {
            kept.reset(kept_editor, moved, 1, kept_sources);
            MoveCollider fresh;
            fresh.reset(kept_editor.document(), moved, kept_sources());
            collide_need(kept.active() == fresh.active(), why);
            for (double at : {10., 20., 24., 30., 40., 48., 56., 60., 80.})
                for (const auto *span : {kx, knone})
                {
                    const std::span<const Vec3> allowed(span, span == kx ? 1 : 0);
                    const auto p = kept.resolve(kept_editor.document(), {at, 0, 0}, allowed, {});
                    const auto q = fresh.resolve(kept_editor.document(), {at, 0, 0}, allowed, {});
                    collide_need(near(p.x, q.x) && near(p.y, q.y) && near(p.z, q.z), why);
                }
            kept.clear();
        };
        same_as_fresh("A first kept-universe move must match a fresh collider");
        kept_editor.select(wall);
        collide_need(kept_editor.translate_selection({8, 0, 0}), "Test wall move must apply");
        collide_need(kept.current(kept_editor, 1), "A journaled brush move must keep the universe");
        same_as_fresh("An in-place updated universe must match a fresh collider");
        kept.reset(kept_editor, moved, 1, kept_sources);
        const auto pushed = kept.resolve(kept_editor.document(), {30, 0, 0}, kx, {});
        collide_need(near(pushed.x, 24), "The moved wall must block at its new place");
        kept.clear();
        collide_need(kept_editor.erase_selection(), "Test erase must apply");
        same_as_fresh("A universe after an erase must match a fresh collider");
        collide_need(!kept.current(kept_editor, 2), "Another sources key must not reuse the universe");
        // An insert updates the kept universe in place (only the inserted owner is built); the inserted object moves
        // on it and is blocked by what the universe holds.
        const auto added = kept_editor.add_box({0, 32, 0}, {16, 48, 16});
        collide_need(kept.current(kept_editor, 1), "A journaled insert must keep the universe");
        const ObjectId inserted[] = {added};
        kept.reset(kept_editor, inserted, 1, kept_sources);
        collide_need(kept.active() && kept.current(kept_editor, 1), "An inserted object must move on the kept universe");
        const auto stopped = kept.resolve(kept_editor.document(), {40, 0, 0}, kx, {});
        collide_need(near(stopped.x, 32), "The kept universe must block the inserted object");
        kept.clear();
        same_as_fresh("A universe after an insert must match a fresh collider");
        // Undo of the insert removes it again; the old mover still matches a fresh collider.
        collide_need(kept_editor.undo(), "Test undo must apply");
        same_as_fresh("A universe after an undone insert must match a fresh collider");
    }
    Editor editor;
    const auto a = editor.add_box({0, 0, 0}, {16, 16, 16});
    editor.add_box({32, -64, -64}, {48, 64, 64});
    editor.add_box({48, -64, -64}, {64, 64, 64});
    const auto &doc = editor.document();
    MoveSources sources;
    sources.brush_bounds = [&](ObjectId id, MoveSnapBounds &out) { return brush_bounds(doc, id, out); };
    const ObjectId selection[] = {a};
    MoveCollider c;
    c.reset(doc, selection, sources);
    collide_need(c.active(), "Collider must activate for a moving brush beside other brushes");
    const Vec3 x[] = {{1, 0, 0}}, none[1]{};
    collide_need(!c.penetrates(doc, {16, 0, 0}), "Face contact must not count as overlap");
    collide_need(c.penetrates(doc, {20, 0, 0}), "Brush overlap must be found");
    auto r = c.resolve(doc, {10, 0, 0}, x, {});
    collide_need(near(r.x, 10), "A free position must pass through unchanged");
    bool blocked = false;
    r = c.resolve(doc, {24, 0, 0}, x, {}, &blocked);
    collide_need(blocked && near(r.x, 16) && near(r.y, 0) && near(r.z, 0), "Push must stop at the near face");
    r = c.resolve(doc, {40, 0, 0}, x, {});
    collide_need(near(r.x, 16), "Push must clear every overlapped brush, not just one");
    r = c.resolve(doc, {60, 0, 0}, x, {});
    collide_need(near(r.x, 64), "Deep candidate must exit through the nearest clear face");
    r = c.resolve(doc, {40, 0, 0}, std::span<const Vec3>(none, 0), {});
    collide_need(near(r.x, 16), "Locked motion must stop at the first contact on its path");
    const Vec3 slope[] = {{0, 1, 0}};
    r = c.resolve(doc, {24, 0, 0}, slope, {});
    collide_need(near(r.x, 24) && (r.y >= 64 - 1e-6 || r.y <= -80 + 1e-6), "Push must stay inside the allowed span");

    // Terrain blocks as a surface: a box pushed through it stops on top; brush sources without cached bounds work.
    Document ground = doc;
    TerrainMesh mesh;
    mesh.id = 9000;
    for (auto [px, py] : std::initializer_list<std::pair<double, double>>{{-100, -100}, {20, -100}, {20, 100}, {-100, 100}})
        mesh.vertices.push_back({TerrainPoint{px, py, -8}});
    mesh.triangles.push_back({{0, 1, 2}});
    mesh.triangles.push_back({{0, 2, 3}});
    ground.terrains.push_back(mesh);
    MoveCollider t;
    t.reset(ground, selection, {});
    const Vec3 z[] = {{0, 0, 1}};
    collide_need(!t.penetrates(ground, {0, 0, -8}), "Resting on terrain must not count as overlap");
    collide_need(t.penetrates(ground, {0, 0, -12}), "Crossing terrain must count as overlap");
    r = t.resolve(ground, {0, 0, -12}, z, {});
    collide_need(near(r.z, -8), "Push must stop on the terrain surface");
    r = t.resolve(ground, {0, 0, -40}, std::span<const Vec3>(none, 0), {});
    collide_need(near(r.z, -8), "A move through terrain must stop at contact");

    // Brushless entities collide through their volume (model or marker box).
    Document props = doc;
    Entity prop;
    prop.id = 9100;
    prop.set_property("classname", "prop_static");
    prop.set_property("origin", "0 40 0");
    props.entities.push_back(prop);
    MoveSources shaped = sources;
    shaped.entity_shape = [](const Entity &e, MoveConvex &out) {
        const Vec3 o = e.origin();
        std::array<Vec3, 8> corners;
        for (int i = 0; i < 8; ++i)
            corners[i] = o + Vec3{i & 1 ? 8. : -8., i & 2 ? 8. : -8., i & 4 ? 8. : -8.};
        out = move_convex_box(corners);
        return true;
    };
    MoveCollider e;
    e.reset(props, selection, shaped);
    const Vec3 y[] = {{0, 1, 0}};
    r = e.resolve(props, {0, 20, 0}, y, {});
    collide_need(near(r.y, 16), "A moved brush must stop at a point entity volume");
    const ObjectId moving_prop[] = {prop.id};
    MoveCollider pe;
    pe.reset(props, moving_prop, shaped);
    r = pe.resolve(props, {0, -24, 0}, y, {});
    collide_need(near(r.y, -16), "A moved point entity must stop at a brush");

    // Placement payload: nothing is passable, the whole payload is tested against every document object.
    MoveCollider place;
    const auto give = [&] { return sources; };
    place.reset(editor, {}, 1, give); // the kept universe the payload is tested against
    collide_need(place.begin_external(editor, 1, {doc.entities.front().brushes.front()}, {}, {}, give),
                 "A payload must begin against the kept universe");
    collide_need(place.penetrates(doc, {}), "A placed copy over its source must count as overlap");
    collide_need(!place.penetrates(doc, {0, 0, 16}), "A placed copy on top of its source must be free");

    // An object overlapped when the move starts never blocks that move.
    Editor overlap;
    const auto b = overlap.add_box({0, 0, 0}, {16, 16, 16});
    overlap.add_box({8, 0, 0}, {24, 16, 16});
    const ObjectId moving[] = {b};
    MoveCollider o;
    o.reset(overlap.document(), moving, {});
    collide_need(!o.penetrates(overlap.document(), {4, 0, 0}), "Start overlap must stay passable");

}
}
