
// axes: optional X, Y, Z colours. Move, Rotate and Scale then draw their parts per axis (horizontal arm X,
// vertical arm Y; 3 rotation arcs; scale handle X and source box Y); other glyphs ignore it.
void studio_icon_on(ImDrawList *d, SI icon, ImVec2 center, float size, ImU32 color, const ImU32 *axes /* = nullptr */)
{
    const float u = size / 24, stroke = 1.6f * u;
    auto p = [&](float x, float y) {
        return ImVec2{center.x + (x - 12) * u, center.y + (y - 12) * u};
    };
    ImU32 c = color;
    auto axis = [&](int i) { return axes ? axes[i] : color; };
    switch (icon)
    {
    case SI::New:
        d->PathLineTo(p(6, 3));
        d->PathLineTo(p(14, 3));
        d->PathLineTo(p(18, 7));
        d->PathLineTo(p(18, 21));
        d->PathLineTo(p(6, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(14, 3));
        d->PathLineTo(p(14, 7));
        d->PathLineTo(p(18, 7));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Open:
        d->PathLineTo(p(3, 6));
        d->PathLineTo(p(10, 6));
        d->PathLineTo(p(12, 8));
        d->PathLineTo(p(21, 8));
        d->PathLineTo(p(21, 19));
        d->PathLineTo(p(3, 19));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Save:
        d->PathLineTo(p(5, 3));
        d->PathLineTo(p(17, 3));
        d->PathLineTo(p(20, 6));
        d->PathLineTo(p(20, 21));
        d->PathLineTo(p(5, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(8, 3));
        d->PathLineTo(p(8, 9));
        d->PathLineTo(p(16, 9));
        d->PathLineTo(p(16, 3));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 21));
        d->PathLineTo(p(8, 14));
        d->PathLineTo(p(16, 14));
        d->PathLineTo(p(16, 21));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Undo:
        d->PathLineTo(p(9, 14));
        d->PathLineTo(p(4, 9));
        d->PathLineTo(p(9, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(4, 9));
        d->PathLineTo(p(15, 9));
        d->PathArcTo(p(15, 14), 5 * u, -1.571f, 1.571f, 14);
        d->PathLineTo(p(12, 19));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Redo:
        d->PathLineTo(p(15, 14));
        d->PathLineTo(p(20, 9));
        d->PathLineTo(p(15, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(20, 9));
        d->PathLineTo(p(9, 9));
        d->PathArcTo(p(9, 14), 5 * u, -1.571f, -4.712f, 14);
        d->PathLineTo(p(12, 19));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Search:
        d->AddCircle(p(11, 11), 7.f * u, c, 0, stroke);
        d->PathLineTo(p(21, 21));
        d->PathLineTo(p(16, 16));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Left:
        d->AddRect(p(3, 4), p(21, 20), c, 2 * u, 0, stroke);
        d->PathLineTo(p(9, 4));
        d->PathLineTo(p(9, 20));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .35f);
        d->AddRectFilled(p(3, 4), p(9, 20), c, 0 * u);
        c = color;
        break;
    case SI::Down:
        d->PathLineTo(p(6, 9));
        d->PathLineTo(p(12, 15));
        d->PathLineTo(p(18, 9));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Layout: // the Left, Right and Bottom panel glyphs combined: a docked panel layout
        d->AddRect(p(3, 4), p(21, 20), c, 2 * u, 0, stroke);
        d->PathLineTo(p(9, 4));
        d->PathLineTo(p(9, 15));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(15, 4));
        d->PathLineTo(p(15, 15));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(3, 15));
        d->PathLineTo(p(21, 15));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .35f);
        d->AddRectFilled(p(3, 4), p(9, 15), c, 0 * u);
        d->AddRectFilled(p(15, 4), p(21, 15), c, 0 * u);
        d->AddRectFilled(p(3, 15), p(21, 20), c, 0 * u);
        c = color;
        break;
    case SI::Bottom:
        d->AddRect(p(3, 4), p(21, 20), c, 2 * u, 0, stroke);
        d->PathLineTo(p(3, 15));
        d->PathLineTo(p(21, 15));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .35f);
        d->AddRectFilled(p(3, 15), p(21, 20), c, 0 * u);
        c = color;
        break;
    case SI::Right:
        d->AddRect(p(3, 4), p(21, 20), c, 2 * u, 0, stroke);
        d->PathLineTo(p(15, 4));
        d->PathLineTo(p(15, 20));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .35f);
        d->AddRectFilled(p(15, 4), p(21, 20), c, 0 * u);
        c = color;
        break;
    case SI::Full:
        d->PathLineTo(p(4, 9));
        d->PathLineTo(p(4, 4));
        d->PathLineTo(p(9, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(20, 9));
        d->PathLineTo(p(20, 4));
        d->PathLineTo(p(15, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(4, 15));
        d->PathLineTo(p(4, 20));
        d->PathLineTo(p(9, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(20, 15));
        d->PathLineTo(p(20, 20));
        d->PathLineTo(p(15, 20));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Compile:
        d->AddRect(p(3, 3), p(11, 11), c, 0 * u, 0, stroke);
        c = ui::with_alpha(color, .5f);
        d->AddRect(p(13, 13), p(21, 21), c, 0 * u, 0, stroke);
        c = color;
        d->PathLineTo(p(17, 4));
        d->PathLineTo(p(17, 10));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(14, 7));
        d->PathLineTo(p(20, 7));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Play:
        d->PathLineTo(p(7, 4));
        d->PathLineTo(p(20, 12));
        d->PathLineTo(p(7, 20));
        d->PathFillConvex(c);
        break;
    case SI::Geometry:
        d->PathLineTo(p(4, 8));
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(20, 8));
        d->PathLineTo(p(20, 16));
        d->PathLineTo(p(12, 20));
        d->PathLineTo(p(4, 16));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(4, 8));
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(20, 8));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(12, 20));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Entity:
        d->AddCircle(p(12, 7), 3.f * u, c, 0, stroke);
        d->PathLineTo(p(12, 10));
        d->PathLineTo(p(12, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 21));
        d->PathLineTo(p(16, 21));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Prop:
        d->PathLineTo(p(12, 3));
        d->PathLineTo(p(15, 8));
        d->PathLineTo(p(9, 8));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(7, 21));
        d->PathLineTo(p(12, 8));
        d->PathLineTo(p(17, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Light:
        d->AddCircle(p(12, 12), 6.f * u, c, 0, stroke);
        d->AddCircle(p(12, 12), 2.f * u, c, 0, stroke);
        break;
    case SI::Gameplay:
        d->AddRect(p(4, 4), p(20, 20), c, 1 * u, 0, stroke);
        d->PathLineTo(p(10, 9));
        d->PathLineTo(p(15, 12));
        d->PathLineTo(p(10, 15));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Nav:
        d->PathLineTo(p(3, 17));
        d->PathLineTo(p(9, 7));
        d->PathLineTo(p(15, 11));
        d->PathLineTo(p(21, 5));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(3, 21));
        d->PathLineTo(p(21, 21));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Sky:
        d->AddCircle(p(12, 10), 4.f * u, c, 0, stroke);
        d->PathLineTo(p(4, 20));
        d->PathLineTo(p(20, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 2));
        d->PathLineTo(p(12, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(4, 10));
        d->PathLineTo(p(2, 10));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(22, 10));
        d->PathLineTo(p(20, 10));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Decal:
        d->AddRect(p(4, 4), p(20, 20), c, 2 * u, 0, stroke);
        d->PathLineTo(p(8, 15));
        d->PathLineTo(p(11, 12));
        d->PathLineTo(p(13, 14));
        d->PathLineTo(p(16, 10));
        d->PathLineTo(p(18, 15));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Pin:
        d->PathLineTo(p(9, 3));
        d->PathLineTo(p(15, 3));
        d->PathLineTo(p(14, 9));
        d->PathLineTo(p(18, 13));
        d->PathLineTo(p(6, 13));
        d->PathLineTo(p(10, 9));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(12, 13));
        d->PathLineTo(p(12, 21));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Box:
        d->PathLineTo(p(12, 2));
        d->PathLineTo(p(21, 7));
        d->PathLineTo(p(21, 17));
        d->PathLineTo(p(12, 22));
        d->PathLineTo(p(3, 17));
        d->PathLineTo(p(3, 7));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(3, 7));
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(21, 7));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(12, 22));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Zipline:
        d->PathLineTo(p(3, 5));
        d->PathLineTo(p(21, 15));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(14, 11));
        d->PathLineTo(p(14, 17));
        d->PathLineTo(p(12, 19));
        d->PathStroke(c, 0, stroke);
        d->AddCircle(p(3, 5), 1.5f * u, c, 0, stroke);
        d->AddCircle(p(21, 15), 1.5f * u, c, 0, stroke);
        break;
    case SI::World:
        d->AddCircle(p(12, 12), 8.f * u, c, 0, stroke);
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(12, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(4, 12));
        d->PathLineTo(p(20, 12));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Snap:
        d->PathLineTo(p(6, 3));
        d->PathLineTo(p(6, 11));
        d->PathArcTo(p(12, 11), 6 * u, 3.142f, 0, 14);
        d->PathLineTo(p(18, 3));
        d->PathLineTo(p(14, 3));
        d->PathLineTo(p(14, 11));
        d->PathArcTo(p(12, 11), 2 * u, 0, 3.142f, 14);
        d->PathLineTo(p(10, 3));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Grid:
        d->PathLineTo(p(3, 3));
        d->PathLineTo(p(21, 3));
        d->PathLineTo(p(21, 21));
        d->PathLineTo(p(3, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(9, 3));
        d->PathLineTo(p(9, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(15, 3));
        d->PathLineTo(p(15, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(3, 9));
        d->PathLineTo(p(21, 9));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(3, 15));
        d->PathLineTo(p(21, 15));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Objects:
        d->PathLineTo(p(2, 12));
        d->PathBezierCubicCurveTo(p(2, 12), p(6, 5), p(12, 5));
        d->PathBezierCubicCurveTo(p(18, 5), p(22, 12), p(22, 12));
        d->PathBezierCubicCurveTo(p(22, 12), p(18, 19), p(12, 19));
        d->PathBezierCubicCurveTo(p(6, 19), p(2, 12), p(2, 12));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->AddCircle(p(12, 12), 3.f * u, c, 0, stroke);
        break;
    case SI::Overlay:
        d->AddCircle(p(9, 12), 6.f * u, c, 0, stroke);
        d->AddCircle(p(15, 12), 6.f * u, c, 0, stroke);
        break;
    case SI::Axis:
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(12, 3));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(20, 17));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(4, 17));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Xray:
        d->AddRect(p(3, 3), p(15, 15), c, 0 * u, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->AddRect(p(9, 9), p(21, 21), c, 0 * u, 0, stroke);
        c = color;
        break;
    case SI::Wire:
        d->AddCircle(p(12, 12), 8.f * u, c, 0, stroke);
        d->AddEllipse(center, {3 * u, 8 * u}, c, 0, 0, stroke);
        d->PathLineTo(p(4, 12));
        d->PathLineTo(p(20, 12));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Solid:
        d->AddCircleFilled(p(12, 12), 8.f * u, c);
        break;
    case SI::Textured:
        d->AddCircle(p(12, 12), 8.f * u, c, 0, stroke);
        d->PathLineTo(p(12, 4));
        d->PathArcTo(p(12, 12), 8 * u, -1.571f, 1.571f, 14);
        d->PathFillConvex(c);
        break;
    case SI::Lit:
        d->AddCircle(p(12, 12), 8.f * u, c, 0, stroke);
        d->AddCircleFilled(p(9, 9), 3.f * u, c);
        break;
    case SI::Select:
        d->PathLineTo(p(5, 3));
        d->PathLineTo(p(17, 11));
        d->PathLineTo(p(12, 12));
        d->PathLineTo(p(15, 18));
        d->PathLineTo(p(13, 19));
        d->PathLineTo(p(10, 13));
        d->PathLineTo(p(6, 17));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Move:
        d->PathLineTo(p(12, 2));
        d->PathLineTo(p(12, 22));
        d->PathStroke(axis(1), 0, stroke);
        d->PathLineTo(p(2, 12));
        d->PathLineTo(p(22, 12));
        d->PathStroke(axis(0), 0, stroke);
        d->PathLineTo(p(12, 2));
        d->PathLineTo(p(9, 5));
        d->PathStroke(axis(1), 0, stroke);
        d->PathLineTo(p(12, 2));
        d->PathLineTo(p(15, 5));
        d->PathStroke(axis(1), 0, stroke);
        d->PathLineTo(p(12, 22));
        d->PathLineTo(p(9, 19));
        d->PathStroke(axis(1), 0, stroke);
        d->PathLineTo(p(12, 22));
        d->PathLineTo(p(15, 19));
        d->PathStroke(axis(1), 0, stroke);
        d->PathLineTo(p(2, 12));
        d->PathLineTo(p(5, 9));
        d->PathStroke(axis(0), 0, stroke);
        d->PathLineTo(p(2, 12));
        d->PathLineTo(p(5, 15));
        d->PathStroke(axis(0), 0, stroke);
        d->PathLineTo(p(22, 12));
        d->PathLineTo(p(19, 9));
        d->PathStroke(axis(0), 0, stroke);
        d->PathLineTo(p(22, 12));
        d->PathLineTo(p(19, 15));
        d->PathStroke(axis(0), 0, stroke);
        break;
    case SI::Rotate:
        // One arc split into 3 equal sweeps, one per axis; the arrow head continues the last sweep.
        for (int i = 0; i < 3; ++i)
        {
            d->PathArcTo(center, 8 * u, 5.39f * float(i) / 3, 5.39f * float(i + 1) / 3, 8);
            d->PathStroke(axis(i), 0, stroke);
        }
        d->PathLineTo(p(20, 3));
        d->PathLineTo(p(20, 8));
        d->PathLineTo(p(15, 8));
        d->PathStroke(axis(2), 0, stroke);
        break;
    case SI::Scale:
        // Nested boxes: the source box (full), the scaled box (half alpha) and a 45 degree corner handle drag.
        d->AddRect(p(3, 11), p(13, 21), axis(1), 1 * u, 0, stroke);
        d->AddRect(p(3, 3), p(21, 21), ui::with_alpha(color, .5f), 1 * u, 0, stroke);
        d->PathLineTo(p(13, 11));
        d->PathLineTo(p(18, 6));
        d->PathStroke(axis(0), 0, stroke);
        d->PathLineTo(p(14, 6));
        d->PathLineTo(p(18, 6));
        d->PathLineTo(p(18, 10));
        d->PathStroke(axis(0), 0, stroke);
        break;
    case SI::Face:
        d->PathLineTo(p(4, 7));
        d->PathLineTo(p(12, 3));
        d->PathLineTo(p(20, 7));
        d->PathLineTo(p(20, 17));
        d->PathLineTo(p(12, 21));
        d->PathLineTo(p(4, 17));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(4, 7));
        d->PathLineTo(p(12, 11));
        d->PathLineTo(p(20, 7));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 11));
        d->PathLineTo(p(12, 21));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Paint:
        d->PathLineTo(p(14, 4));
        d->PathLineTo(p(20, 10));
        d->PathLineTo(p(12, 18));
        d->PathLineTo(p(6, 18));
        d->PathLineTo(p(6, 12));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(4, 21));
        d->PathLineTo(p(20, 21));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Clip:
        d->PathLineTo(p(3, 20));
        d->PathLineTo(p(20, 3));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(5, 5));
        d->PathLineTo(p(13, 5));
        d->PathLineTo(p(13, 13));
        d->PathLineTo(p(5, 13));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = color;
        break;
    case SI::Vertex:
        d->PathLineTo(p(5, 19));
        d->PathLineTo(p(12, 5));
        d->PathLineTo(p(19, 19));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->AddCircle(p(12, 5), 2.f * u, c, 0, stroke);
        d->AddCircle(p(5, 19), 2.f * u, c, 0, stroke);
        d->AddCircle(p(19, 19), 2.f * u, c, 0, stroke);
        break;
    case SI::Extrude: // base slab, raised face, up arrow
        d->PathLineTo(p(4, 14));
        d->PathLineTo(p(4, 20));
        d->PathLineTo(p(20, 20));
        d->PathLineTo(p(20, 14));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 16));
        d->PathLineTo(p(12, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 8));
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(16, 8));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Inset: // face, smaller face, mitred corners
        d->PathLineTo(p(4, 4));
        d->PathLineTo(p(20, 4));
        d->PathLineTo(p(20, 20));
        d->PathLineTo(p(4, 20));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(9, 9));
        d->PathLineTo(p(15, 9));
        d->PathLineTo(p(15, 15));
        d->PathLineTo(p(9, 15));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .5f);
        d->AddLine(p(4, 4), p(9, 9), c, stroke);
        d->AddLine(p(20, 4), p(15, 9), c, stroke);
        d->AddLine(p(20, 20), p(15, 15), c, stroke);
        d->AddLine(p(4, 20), p(9, 15), c, stroke);
        c = color;
        break;
    case SI::Bevel: // square with 1 corner cut at 45 degrees, the removed corner dimmed
        d->PathLineTo(p(4, 4));
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(20, 12));
        d->PathLineTo(p(20, 20));
        d->PathLineTo(p(4, 20));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(15, 4));
        d->PathLineTo(p(20, 4));
        d->PathLineTo(p(20, 9));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Measure:
        d->PathLineTo(p(3, 17));
        d->PathLineTo(p(17, 3));
        d->PathLineTo(p(21, 7));
        d->PathLineTo(p(7, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(7, 13));
        d->PathLineTo(p(9, 15));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(10, 10));
        d->PathLineTo(p(12, 12));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(13, 7));
        d->PathLineTo(p(15, 9));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Angle:
        d->PathLineTo(p(18, 4));
        d->PathLineTo(p(4, 20));
        d->PathLineTo(p(21, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(11, 12));
        d->PathBezierQuadraticCurveTo(p(15, 15), p(15, 20));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Annotate:
        d->PathLineTo(p(4, 20));
        d->PathBezierCubicCurveTo(p(8, 12), p(12, 22), p(20, 8));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(16, 4));
        d->PathLineTo(p(20, 8));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Comment:
        // Chamfered speech bubble (45 degree corners and tail) with 2 text lines.
        d->PathLineTo(p(5, 4));
        d->PathLineTo(p(19, 4));
        d->PathLineTo(p(21, 6));
        d->PathLineTo(p(21, 14));
        d->PathLineTo(p(19, 16));
        d->PathLineTo(p(13, 16));
        d->PathLineTo(p(8, 21));
        d->PathLineTo(p(8, 16));
        d->PathLineTo(p(5, 16));
        d->PathLineTo(p(3, 14));
        d->PathLineTo(p(3, 6));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->AddLine(p(7, 8), p(17, 8), c, stroke);
        d->AddLine(p(7, 12), p(13, 12), c, stroke);
        break;
    case SI::Filter:
        d->PathLineTo(p(3, 5));
        d->PathLineTo(p(21, 5));
        d->PathLineTo(p(14, 13));
        d->PathLineTo(p(14, 19));
        d->PathLineTo(p(10, 21));
        d->PathLineTo(p(10, 13));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Sculpt:
        d->PathLineTo(p(2, 18));
        d->PathBezierCubicCurveTo(p(6, 8), p(10, 8), p(12, 18));
        d->PathBezierCubicCurveTo(p(14, 28), p(18, 18), p(22, 10));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(12, 10));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(9, 7));
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(15, 7));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Up:
        d->PathLineTo(p(6, 15));
        d->PathLineTo(p(12, 9));
        d->PathLineTo(p(18, 15));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Smooth:
        d->PathLineTo(p(2, 16));
        d->PathBezierCubicCurveTo(p(7, 10), p(17, 10), p(22, 16));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(2, 20));
        d->PathLineTo(p(22, 20));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Flatten:
        d->PathLineTo(p(2, 14));
        d->PathLineTo(p(22, 14));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .5f);
        d->PathLineTo(p(2, 19));
        d->PathBezierCubicCurveTo(p(6, 15), p(8, 21), p(12, 19));
        d->PathBezierCubicCurveTo(p(16, 17), p(18, 15), p(22, 19));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Erode:
        d->PathLineTo(p(3, 18));
        d->PathLineTo(p(8, 9));
        d->PathLineTo(p(12, 14));
        d->PathLineTo(p(15, 11));
        d->PathLineTo(p(21, 18));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(9, 4));
        d->PathLineTo(p(9, 7));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(13, 3));
        d->PathLineTo(p(13, 6));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(17, 5));
        d->PathLineTo(p(17, 8));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Noise:
        d->PathLineTo(p(2, 14));
        d->PathLineTo(p(5, 9));
        d->PathLineTo(p(8, 16));
        d->PathLineTo(p(11, 7));
        d->PathLineTo(p(14, 15));
        d->PathLineTo(p(17, 11));
        d->PathLineTo(p(20, 17));
        d->PathLineTo(p(22, 14));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Terrace:
        d->PathLineTo(p(2, 20));
        d->PathLineTo(p(8, 20));
        d->PathLineTo(p(8, 16));
        d->PathLineTo(p(14, 16));
        d->PathLineTo(p(14, 12));
        d->PathLineTo(p(20, 12));
        d->PathLineTo(p(20, 8));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::BuildUp:
        // Mound with 45 degree sides; arrows push out along the surface normals (opposite of Erode's falling grit).
        d->PathLineTo(p(3, 20));
        d->PathLineTo(p(9, 14));
        d->PathLineTo(p(15, 14));
        d->PathLineTo(p(21, 20));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(12, 11));
        d->PathLineTo(p(12, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(9, 7));
        d->PathLineTo(p(12, 4));
        d->PathLineTo(p(15, 7));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(5, 15));
        d->PathLineTo(p(3, 13));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(19, 15));
        d->PathLineTo(p(21, 13));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Layer:
        d->PathLineTo(p(12, 3));
        d->PathLineTo(p(21, 8));
        d->PathLineTo(p(12, 13));
        d->PathLineTo(p(3, 8));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(3, 13));
        d->PathLineTo(p(12, 18));
        d->PathLineTo(p(21, 13));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::BlendPaint:
        d->AddCircle(p(9, 12), 6 * u, c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->AddCircle(p(15, 12), 6 * u, c, 0, stroke);
        c = color;
        break;
    case SI::Vegetation:
        d->PathLineTo(p(12, 21));
        d->PathLineTo(p(12, 11));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 13));
        d->PathBezierCubicCurveTo(p(6, 13), p(4, 9), p(4, 5));
        d->PathBezierCubicCurveTo(p(9, 5), p(12, 8), p(12, 13));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(12, 16));
        d->PathBezierCubicCurveTo(p(12, 12), p(15, 9), p(20, 9));
        d->PathBezierCubicCurveTo(p(20, 13), p(17, 16), p(12, 16));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Scatter:
        d->AddCircleFilled(p(6, 7), 2 * u, c);
        d->AddCircleFilled(p(17, 5), 1.5 * u, c);
        d->AddCircleFilled(p(12, 12), 2 * u, c);
        d->AddCircleFilled(p(5, 17), 1.5 * u, c);
        d->AddCircleFilled(p(18, 17), 2 * u, c);
        c = ui::with_alpha(color, .6f);
        d->AddCircleFilled(p(11, 4), 1 * u, c);
        d->AddCircleFilled(p(19, 11), 1 * u, c);
        d->AddCircleFilled(p(11, 19), 1 * u, c);
        d->AddCircleFilled(p(4, 12), 1 * u, c);
        c = color;
        break;
    case SI::Water:
        d->PathLineTo(p(3, 8));
        d->PathBezierCubicCurveTo(p(6, 4), p(9, 4), p(12, 8));
        d->PathBezierCubicCurveTo(p(15, 12), p(18, 12), p(21, 8));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(3, 13));
        d->PathBezierCubicCurveTo(p(6, 9), p(9, 9), p(12, 13));
        d->PathBezierCubicCurveTo(p(15, 17), p(18, 17), p(21, 13));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(3, 18));
        d->PathBezierCubicCurveTo(p(6, 14), p(9, 14), p(12, 18));
        d->PathBezierCubicCurveTo(p(15, 22), p(18, 22), p(21, 18));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Generators:
        d->PathLineTo(p(4, 21));
        d->PathLineTo(p(4, 9));
        d->PathLineTo(p(12, 9));
        d->PathLineTo(p(12, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(12, 21));
        d->PathLineTo(p(12, 3));
        d->PathLineTo(p(20, 3));
        d->PathLineTo(p(20, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(2, 21));
        d->PathLineTo(p(22, 21));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(7, 13));
        d->PathLineTo(p(9, 13));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(7, 17));
        d->PathLineTo(p(9, 17));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(15, 7));
        d->PathLineTo(p(17, 7));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(15, 12));
        d->PathLineTo(p(17, 12));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(15, 17));
        d->PathLineTo(p(17, 17));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Spawn:
        d->PathLineTo(p(6, 21));
        d->PathLineTo(p(6, 3));
        d->PathLineTo(p(18, 3));
        d->PathLineTo(p(15, 7));
        d->PathLineTo(p(18, 11));
        d->PathLineTo(p(6, 11));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(3, 21));
        d->PathLineTo(p(12, 21));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Trigger:
        d->PathLineTo(p(4, 8));
        d->PathLineTo(p(4, 4));
        d->PathLineTo(p(8, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(16, 4));
        d->PathLineTo(p(20, 4));
        d->PathLineTo(p(20, 8));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(20, 16));
        d->PathLineTo(p(20, 20));
        d->PathLineTo(p(16, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 20));
        d->PathLineTo(p(4, 20));
        d->PathLineTo(p(4, 16));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(11, 4));
        d->PathLineTo(p(13, 4));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(11, 20));
        d->PathLineTo(p(13, 20));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(4, 11));
        d->PathLineTo(p(4, 13));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(20, 11));
        d->PathLineTo(p(20, 13));
        d->PathStroke(c, 0, stroke);
        c = color;
        d->AddCircleFilled(p(12, 12), 2.5 * u, c);
        break;
    case SI::Particles:
        d->PathLineTo(p(10, 4));
        d->PathLineTo(p(12, 10));
        d->PathLineTo(p(18, 12));
        d->PathLineTo(p(12, 14));
        d->PathLineTo(p(10, 20));
        d->PathLineTo(p(8, 14));
        d->PathLineTo(p(2, 12));
        d->PathLineTo(p(8, 10));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(19, 3));
        d->PathLineTo(p(19, 7));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(17, 5));
        d->PathLineTo(p(21, 5));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(19, 17));
        d->PathLineTo(p(19, 21));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(17, 19));
        d->PathLineTo(p(21, 19));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Sound:
        d->PathLineTo(p(3, 9));
        d->PathLineTo(p(7, 9));
        d->PathLineTo(p(12, 5));
        d->PathLineTo(p(12, 19));
        d->PathLineTo(p(7, 15));
        d->PathLineTo(p(3, 15));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(15, 9));
        d->PathBezierCubicCurveTo(p(17, 11), p(17, 13), p(15, 15));
        d->PathStroke(c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(18, 6));
        d->PathBezierCubicCurveTo(p(22, 10), p(22, 14), p(18, 18));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Npc:
        d->AddCircle(p(12, 7), 4 * u, c, 0, stroke);
        d->PathLineTo(p(4, 21));
        d->PathBezierCubicCurveTo(p(4, 15), p(8, 13), p(12, 13));
        d->PathBezierCubicCurveTo(p(16, 13), p(20, 15), p(20, 21));
        d->PathStroke(c, 0, stroke);
        break;
    case SI::Path:
        d->AddCircle(p(5, 18), 2 * u, c, 0, stroke);
        d->AddCircle(p(19, 6), 2 * u, c, 0, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(7, 18));
        d->PathBezierCubicCurveTo(p(18, 18), p(6, 6), p(17, 6));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    case SI::Presets:
        d->PathLineTo(p(6, 3));
        d->PathLineTo(p(18, 3));
        d->PathLineTo(p(18, 21));
        d->PathLineTo(p(12, 16));
        d->PathLineTo(p(6, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        break;
    case SI::Problems:
        d->PathLineTo(p(12, 3));
        d->PathLineTo(p(22, 20));
        d->PathLineTo(p(2, 20));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        d->PathLineTo(p(12, 9));
        d->PathLineTo(p(12, 14));
        d->PathStroke(c, 0, stroke);
        d->AddCircleFilled(p(12, 17), 1 * u, c);
        break;
    case SI::Log:
        d->PathLineTo(p(5, 3));
        d->PathLineTo(p(19, 3));
        d->PathLineTo(p(19, 21));
        d->PathLineTo(p(5, 21));
        d->PathStroke(c, ImDrawFlags_Closed, stroke);
        c = ui::with_alpha(color, .6f);
        d->PathLineTo(p(8, 8));
        d->PathLineTo(p(16, 8));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 12));
        d->PathLineTo(p(16, 12));
        d->PathStroke(c, 0, stroke);
        d->PathLineTo(p(8, 16));
        d->PathLineTo(p(13, 16));
        d->PathStroke(c, 0, stroke);
        c = color;
        break;
    default:
        break;
    }
}
// Same glyph into the current window's draw list.
void studio_icon(SI icon, ImVec2 center, float size, ImU32 color, const ImU32 *axes /* = nullptr */)
{
    studio_icon_on(ImGui::GetWindowDrawList(), icon, center, size, color, axes);
}
