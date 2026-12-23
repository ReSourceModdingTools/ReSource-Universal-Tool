// Included by map_reference_npc.cpp after its exhibit specs. Sizes every NPC exhibit from what stands in it: the profile
// gives the order of the objects and the parts of a course, the game's hulls, traverse types and traverse motions give
// the distances. Nothing here is a chosen size.
struct NpcMeasures
{
    double radius{}, height{}, climb{}, voxel{}; // the human hull
    double passage{};                            // 2 people side by side
    double edge{};                               // from a drop or a wall to where an NPC stands: its body and as much again
    double lane{};                               // 2 NPCs pass each other clear of both edges of the NavMesh
};
double hull_radius(std::string_view name)
{
    for (const auto &hull : map_navmesh_hull_specs())
        if (hull.name == name)
            return hull.radius;
    throw std::runtime_error("no NavMesh hull is named " + std::string(name));
}
const NpcMeasures &npc_measures()
{
    static const NpcMeasures m = [] {
        NpcMeasures out;
        for (const auto &hull : map_navmesh_hull_specs())
            if (hull.hull == NavHull::Small)
                out.radius = hull.radius, out.height = hull.height, out.climb = hull.climb;
        if (!(out.radius > 0 && out.height > 0 && out.climb > 0))
            throw std::runtime_error("the NavMesh has no human hull");
        out.voxel = out.radius / 2; // the human NavMesh has 2 cells per body radius
        out.passage = reference_passage();
        out.edge = 2 * out.radius;
        out.lane = out.passage + 2 * out.radius;
        return out;
    }();
    return m;
}
double up_to(double value, double step)
{
    return std::ceil(value / step - 1e-9) * step;
}

// ---------------------------------------------------------------- courses
const AiNavigationProfile::TraverseType *traverse_named(unsigned type)
{
    for (const auto &t : ai_navigation_profile().traverse_types)
        if (t.type == type)
            return &t;
    return nullptr;
}
// Height an NPC of the table climbs or drops with this traverse type, from the motion of its own animation.
double traverse_rise(unsigned type, unsigned table)
{
    double rise = 0;
    for (const auto &m : ai_navigation_profile().traverse_motions)
        if (m.type == type && (m.tables >> table & 1u) && (m.hulls & 1u << unsigned(NavHull::Small)))
            if (const double own = std::abs(m.path.back().z - m.path.front().z); !rise || own < rise)
                rise = own;
    if (!(rise > 0))
        throw std::runtime_error("NPCs of this course have no animation that climbs or drops with traverse type " +
                                 std::to_string(type));
    const double step = npc_measures().voxel / 2;
    return std::round(rise / step) * step;
}
// Ground the animations of the type cover on its lower side, and how far they swing to a side.
Vec3 traverse_room(unsigned type)
{
    Vec3 room;
    for (const auto &m : ai_navigation_profile().traverse_motions)
    {
        if (m.type != type || !(m.hulls & 1u << unsigned(NavHull::Small)))
            continue;
        bool plays = false;
        for (std::size_t table = 0; table < 32 && !plays; ++table)
            plays = (m.tables >> table & 1u) && nav_table_crosses(std::size_t(NavHull::Small), table, type);
        for (std::size_t i = 0; plays && i < m.path.size(); ++i)
            room.x = std::max(room.x, m.path[i].x), room.y = std::max(room.y, std::abs(m.path[i].y));
    }
    return room;
}
// Turns the parts of a course into brushes, route points and jumps. The first lane runs along +x, the second one back.
void build_course(ExhibitSpec &spec)
{
    const auto &m = npc_measures();
    const auto &course = spec.course;
    const double rise = std::floor(m.climb / (m.voxel / 2)) * (m.voxel / 2), tread = m.radius + m.voxel;
    struct Built
    {
        std::vector<BoxSpec> boxes;
        std::vector<ObjectSpec> objects;
        double length{};
    };
    std::vector<Built> lanes;
    double swing = 0, top = 0;
    for (const auto &lane : course.lanes)
        for (const auto &part : lane)
            if (part.part == "climb" || part.part == "drop" || part.part == "zipline")
                swing = std::max(swing, traverse_room(part.traverse).y);
    // Animations that swing to a side stay clear of the lane beside them.
    const double apart = up_to(std::max(m.edge, swing + m.radius - m.lane / 2), m.voxel);
    std::size_t points = 0, jumps = 0;
    for (const auto &lane : course.lanes)
    {
        Built out;
        double x = 0, level = 0, landing = 0;
        const auto box = [&](double x0, double x1, double y0, double y1, double z, std::size_t wall, const char *down = "") {
            out.boxes.push_back({{x0, y0, 0}, {x1, y1, z}, down, wall});
        };
        const auto point = [&](double at, const std::string &note) {
            ObjectSpec o;
            o.name = course.prefix + "_loop_" + std::to_string(++points);
            o.cls = "info_move_target";
            o.note = note;
            o.at = {at, m.lane / 2, level};
            out.objects.push_back(std::move(o));
        };
        const auto jump = [&](Vec3 from, Vec3 to, const CoursePart &part, bool both) {
            ObjectSpec o;
            o.name = course.prefix + "_jump_" + std::to_string(++jumps);
            o.cls = "rb_nav_jump";
            o.note = part.note;
            o.at = from;
            // A type the stock maps never place has to be named; the others follow from the size.
            const auto type = traverse_named(part.traverse) ? 0u : part.traverse;
            o.fields = {{"end", vector_text(to)}, {"bidirectional", both ? "1" : "0"},
                        {"hull_mask", std::to_string(1u << unsigned(NavHull::Small))},
                        {"traverse_type", std::to_string(type)}};
            out.objects.push_back(std::move(o));
        };
        const auto platform = [&](const CoursePart &part) {
            box(x, x + m.lane, 0, m.lane, level, part.wall);
            point(x + m.lane / 2, part.point);
            x += m.lane;
        };
        for (std::size_t n = 0; n < lane.size(); ++n)
        {
            const auto &part = lane[n];
            const auto stairs = [&](double height) { return std::round(height / rise); };
            if (part.part == "floor")
            {
                // Long enough to land from the drop before it and to run up to the climb after it.
                double length = std::max(m.lane, landing ? landing + m.radius : 0.);
                if (n + 1 < lane.size() && lane[n + 1].part == "climb")
                    length = std::max(length, traverse_room(lane[n + 1].traverse).x + m.radius);
                length = up_to(length, m.voxel);
                landing = 0;
                point(x + length / 2, part.point);
                x += length;
            }
            else if (part.part == "stairs")
            {
                const double height = traverse_rise(part.traverse, course.table), steps = stairs(height);
                for (double i = 1; i < steps; ++i, x += tread)
                    box(x, x + tread, 0, m.lane, height * i / steps, part.wall);
                level = height;
                platform(part);
            }
            else if (part.part == "gap")
            {
                const auto *type = traverse_named(part.traverse);
                if (!type)
                    throw std::runtime_error("a gap needs a traverse type with stock lengths");
                // The shortest stock jump of the type, with a body's radius to spare.
                const double gap = type->distance[0] + m.radius - 2 * m.edge;
                if (!(gap > 0))
                    throw std::runtime_error("traverse type " + std::to_string(part.traverse) + " is too short for a gap");
                jump({x - m.edge, m.lane / 2, level}, {x + gap + m.edge, m.lane / 2, level}, part, true);
                x += gap;
                platform(part);
            }
            else if (part.part == "ramp")
            {
                const double length = stairs(level) * tread; // as steep as the stairs
                box(x, x + length, 0, m.lane, level, part.wall, "+x");
                x += length, level = 0;
            }
            else if (part.part == "walls")
            {
                const double open = m.edge + 2 * m.voxel; // 1 body and a NavMesh cell on each side
                const double tall = m.height + m.climb;   // nobody steps over it
                // They close the ground between 2 lanes too, so nothing walks around them.
                const bool first = lanes.empty(), last = lanes.size() + 1 == course.lanes.size();
                box(x, x + m.radius, first ? 0 : -apart, m.lane - open, tall, part.wall);
                x += m.radius + m.lane;
                box(x, x + m.radius, open, last ? m.lane : m.lane + apart, tall, part.wall);
                x += m.radius;
            }
            else if (part.part == "climb" || part.part == "zipline")
            {
                const double from = level, height = traverse_rise(part.traverse, course.table);
                const double start = x;
                level = height;
                if (part.part == "climb")
                    jump({start - m.edge, m.lane / 2, from}, {start + m.edge, m.lane / 2, level}, part, true);
                else
                {
                    if (!(level > from && from > 0))
                        throw std::runtime_error("a zipline of a course goes from a ledge to a higher one");
                    // Room to land from the drop the tower needs on this side too, and a cable no steeper than 45 degrees.
                    const double over = m.edge + m.radius; // the rider's body is past the tower's edge here
                    const double run = up_to(std::max(traverse_room(part.traverse).x + m.radius,
                                                      level - from + over - 2 * m.edge), m.voxel);
                    const double hang = m.height + m.climb, slope = (level - from) / (run + 2 * m.edge - over);
                    CourseCable cable;
                    cable.start = {start - m.edge, m.lane / 2, from + hang};
                    cable.end = {start + run + m.edge, m.lane / 2, level + hang + slope * over};
                    cable.note = part.note;
                    spec.cables.push_back(cable);
                    out.objects.push_back({}); // its place in the lane, so it turns with it
                    out.objects.back().cls = "cable";
                    top = std::max(top, cable.end.z);
                    x += run;
                }
                platform(part);
            }
            else if (part.part == "drop")
            {
                const auto room = traverse_room(part.traverse);
                landing = room.x;
                jump({x - m.edge, m.lane / 2, level}, {x + m.edge, m.lane / 2, 0}, part, false);
                level = 0;
            }
            else
                throw std::runtime_error("a course has no part named " + part.part);
            top = std::max(top, level + 2 * m.height);
        }
        out.length = x;
        lanes.push_back(std::move(out));
    }
    if (lanes.empty() || !points)
        throw std::runtime_error("a course needs lanes with route points");
    spec.width = 0;
    for (const auto &lane : lanes)
        spec.width = std::max(spec.width, lane.length);
    spec.depth = double(lanes.size()) * m.lane + double(lanes.size() - 1) * apart;
    const double half = spec.width / 2;
    std::vector<ObjectSpec> route, rest;
    std::size_t cable = 0;
    for (std::size_t n = 0; n < lanes.size(); ++n)
    {
        const double y = double(n) * (m.lane + apart) - spec.depth / 2;
        const bool back = n % 2;
        const auto place = [&](Vec3 v) { return Vec3{back ? half - v.x : v.x - half, y + v.y, v.z}; };
        for (auto b : lanes[n].boxes)
        {
            const auto low = place(b.low), high = place(b.high);
            b.low = {std::min(low.x, high.x), low.y, low.z}, b.high = {std::max(low.x, high.x), high.y, high.z};
            if (back && !b.down.empty())
                b.down = "-x";
            spec.boxes.push_back(std::move(b));
        }
        for (auto &o : lanes[n].objects)
        {
            if (o.cls == "cable")
            {
                auto &c = spec.cables[cable++];
                c.start = place(c.start), c.end = place(c.end);
                continue;
            }
            o.at = place(o.at);
            for (auto &[key, value] : o.fields)
                if (key == "end")
                {
                    Vec3 v;
                    if (!nav_position(value, v))
                        throw std::runtime_error(o.name + " has no end");
                    value = vector_text(place(v));
                }
            (o.cls == "info_move_target" ? route : rest).push_back(std::move(o));
        }
    }
    for (std::size_t n = 0; n < route.size(); ++n)
    {
        route[n].links = {route[(n + 1) % route.size()].name};
        route[n].note = "Route point " + std::to_string(n + 1) + " of " + std::to_string(route.size()) + ". " + route[n].note;
    }
    for (auto &o : spec.objects)
    {
        const auto loop = std::find_if(o.fields.begin(), o.fields.end(), [](const auto &f) { return f.first == "rb_npc_loop"; });
        if (loop != o.fields.end()) // it starts where its route does
        {
            const auto first = std::find_if(route.begin(), route.end(), [&](const auto &p) { return p.name == loop->second; });
            if (first == route.end())
                throw std::runtime_error(o.name + " starts at a route point the course does not have");
            o.at = first->at;
        }
        if (o.cls == ai_navigation_profile().area_class)
            o.fields = {{"mins", vector_text({-half, -spec.depth / 2, -m.radius})},
                        {"maxs", vector_text({half, spec.depth / 2, top})}};
    }
    spec.objects.insert(spec.objects.end(), std::make_move_iterator(route.begin()), std::make_move_iterator(route.end()));
    spec.objects.insert(spec.objects.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
}

// ---------------------------------------------------------------- open floors
std::string *field_of(ObjectSpec &o, std::string_view key)
{
    for (auto &[name, value] : o.fields)
        if (name == key)
            return &value;
    return nullptr;
}
// Moves the objects of an exhibit as close together as their footprints allow. The authored positions only say what is
// left of, right of, before and behind what. Objects in 1 place stay together, and `with` keeps 2 at a fixed offset.
void compact_exhibit(ExhibitSpec &spec)
{
    const auto &m = npc_measures();
    const auto &nav = ai_navigation_profile();
    const CoverCandidateOptions cover;
    struct Anchor
    {
        Vec3 at;
        double half{};  // of the ground it needs, or of the NPC that comes here
        bool walked{};  // an NPC walks here
    };
    struct Item
    {
        std::size_t a{}, b{}; // the 2 ends of a leg, the same anchor for an object
        Vec3 low, high;       // around its anchors
        std::string squad;
        bool ring{}; // the ground a squad stands on around its objective: its members start in it
    };
    std::vector<Anchor> anchors(spec.objects.size());
    std::map<std::string, std::size_t> index;
    for (std::size_t i = 0; i < spec.objects.size(); ++i)
        index[spec.objects[i].name] = i;
    const auto find = [&](const std::string &name) {
        const auto at = index.find(name);
        return at == index.end() ? spec.objects.size() : at->second;
    };
    const auto lead = [&](std::size_t i) {
        for (std::size_t n = 0; n < spec.objects.size() && !spec.objects[i].with.empty(); ++n)
            if (i = find(spec.objects[i].with); i == spec.objects.size())
                throw std::runtime_error("an object stands with one that is not in the exhibit");
        return i;
    };
    std::vector<std::vector<std::size_t>> next(spec.objects.size());
    for (std::size_t i = 0; i < spec.objects.size(); ++i)
    {
        auto &o = spec.objects[i];
        anchors[i].at = o.at;
        const auto npc = npc_class_of(o);
        anchors[i].half = !npc.empty() && !o.hull.empty() ? 2 * hull_radius(o.hull) : m.passage / 2;
        if (const auto *model = field_of(o, "model"); model && model->starts_with("@"))
            anchors[i].half = std::max(anchors[i].half, cover.spacing); // a cover prop is at most 2 cover spacings wide
        for (const auto &link : o.links)
            if (const auto to = find(link); to != spec.objects.size())
                next[i].push_back(to);
    }
    // What walks or moves along a chain needs its own room at every point of it.
    for (std::size_t i = 0; i < spec.objects.size(); ++i)
    {
        auto &o = spec.objects[i];
        const bool walks = !npc_class_of(o).empty();
        const auto *route = field_of(o, "route"), *loop = field_of(o, "rb_npc_loop");
        std::vector<std::size_t> open;
        if (walks || field_of(o, "path_speed"))
            open = next[i];
        for (const auto *start : {route, loop})
            if (start && find(*start) != spec.objects.size())
                open.push_back(find(*start));
        const bool walked = walks || route;
        std::set<std::size_t> seen{i};
        anchors[i].walked |= walks && !next[i].empty();
        while (!open.empty())
        {
            const auto n = open.back();
            open.pop_back();
            if (!seen.insert(n).second)
                continue;
            anchors[n].half = std::max(anchors[n].half, anchors[i].half);
            anchors[n].walked |= walked;
            open.insert(open.end(), next[n].begin(), next[n].end());
        }
    }
    std::vector<Item> items;
    struct Leg
    {
        std::size_t a{}, b{};
        double length{};
    };
    std::vector<Leg> legs;
    std::vector<std::size_t> areas, ends(spec.objects.size(), spec.objects.size());
    for (std::size_t i = 0; i < spec.objects.size(); ++i)
    {
        auto &o = spec.objects[i];
        if (o.cls == nav.area_class)
        {
            areas.push_back(i);
            continue;
        }
        Item item;
        item.a = item.b = i;
        double x = anchors[i].half, y = anchors[i].half;
        double tall = m.height;
        if (const auto *squad = field_of(o, "squadname"))
            item.squad = *squad;
        if (!o.cover.empty())
            x = cover.spacing + m.edge, y = cover.spacing; // the prop, and the spot behind it
        if (field_of(o, "attack_target")) // a squad stands in a ring around it (map_scripts_npc.inl ResourceSquad_Orders)
        {
            double members = 0;
            for (auto &other : spec.objects)
                if (const auto *squad = field_of(other, "squadname"); squad && *squad == item.squad && !npc_class_of(other).empty())
                    ++members;
            x = y = 2 * m.radius * members + m.radius;
            item.ring = true;
        }
        if (o.body.x > 0 && o.body.y > 0)
            x = o.body.x, y = o.body.y, tall = std::max(tall, o.body.z);
        item.low = {-x, -y, 0}, item.high = {x, y, tall};
        if (o.cls == nav.exclusion_class)
            if (Vec3 low, high; nav_position(*field_of(o, "mins"), low) && nav_position(*field_of(o, "maxs"), high))
                item.low = low, item.high = high;
        items.push_back(item);
        for (const auto to : next[i])
        {
            const double half = std::max(anchors[i].half, anchors[to].half);
            items.push_back({i, to, {-half, -half, 0}, {half, half, m.height}, item.squad, false});
            // An NPC counts as there within 2 bodies of a point, and needs as much again to walk there.
            if (anchors[i].walked && anchors[to].walked && lead(i) != lead(to))
                legs.push_back({i, to, 4 * half});
        }
        if (o.cls == nav.jump_class)
        {
            Vec3 end;
            if (const auto *text = field_of(o, "end"); !text || !nav_position(*text, end))
                throw std::runtime_error(o.name + " has no end");
            ends[i] = anchors.size();
            anchors.push_back({end, anchors[i].half, false});
            const double reach = length(end - o.at), rise = std::abs(end.z - o.at.z);
            items.push_back({ends[i], ends[i], item.low, item.high, {}, false});
            for (const auto &t : nav.traverse_types)
                if (rise >= t.rise[0] && rise <= t.rise[1] && reach >= t.distance[0] && reach <= t.distance[1])
                {
                    legs.push_back({i, ends[i], t.distance[0] + m.radius}); // the shortest stock jump of its type, and a body
                    break;
                }
        }
    }
    const auto old = anchors;
    const auto leader = [&](std::size_t i) { return i < spec.objects.size() ? lead(i) : i; };
    const auto pass = [&](double Vec3::*axis, double Vec3::*other) {
        std::vector<double> places;
        for (std::size_t i = 0; i < anchors.size(); ++i)
            if (leader(i) == i && std::find(areas.begin(), areas.end(), i) == areas.end())
                places.push_back(old[i].at.*axis);
        std::sort(places.begin(), places.end());
        places.erase(std::unique(places.begin(), places.end()), places.end());
        const auto group = [&](std::size_t i) {
            return std::size_t(std::lower_bound(places.begin(), places.end(), old[leader(i)].at.*axis) - places.begin());
        };
        // Offset of an anchor from the one it stands with.
        const auto offset = [&](std::size_t i, double Vec3::*a) { return old[i].at.*a - old[leader(i)].at.*a; };
        struct Apart
        {
            std::size_t from{}, to{};
            double distance{};
        };
        std::vector<Apart> apart;
        const auto flat = [&](const Item &i) {
            return group(i.a) == group(i.b) && offset(i.a, axis) == offset(i.b, axis);
        };
        for (std::size_t p = 0; p < items.size(); ++p)
            for (std::size_t q = 0; q < items.size(); ++q)
            {
                const auto &a = items[p], &b = items[q];
                const auto from = group(a.a), to = group(b.a);
                if (from >= to || !flat(a) || !flat(b) || ((a.ring || b.ring) && a.squad == b.squad))
                    continue;
                if (a.a == b.a || a.a == b.b || a.b == b.a || a.b == b.b)
                    if (a.a != a.b || b.a != b.b)
                        continue; // a leg and its own end
                const auto low = [&](const Item &i, double Vec3::*v) {
                    return std::min(anchors[i.a].at.*v, anchors[i.b].at.*v) + i.low.*v;
                };
                const auto high = [&](const Item &i, double Vec3::*v) {
                    return std::max(anchors[i.a].at.*v, anchors[i.b].at.*v) + i.high.*v;
                };
                if (low(a, other) < high(b, other) && low(b, other) < high(a, other) && low(a, &Vec3::z) < high(b, &Vec3::z) &&
                    low(b, &Vec3::z) < high(a, &Vec3::z))
                    apart.push_back({from, to, a.high.*axis + offset(a.a, axis) - b.low.*axis - offset(b.a, axis)});
            }
        for (const auto &leg : legs)
        {
            const Vec3 run = old[leg.b].at - old[leg.a].at;
            const auto from = group(leg.a), to = group(leg.b);
            if (from != to && std::abs(run.*axis) >= std::abs(run.*other))
                apart.push_back({std::min(from, to), std::max(from, to), leg.length});
        }
        std::vector<double> placed(places.size(), 0);
        for (std::size_t g = 1; g < places.size(); ++g)
        {
            placed[g] = placed[g - 1];
            for (const auto &a : apart)
                if (a.to == g)
                    placed[g] = std::max(placed[g], placed[a.from] + a.distance);
        }
        for (std::size_t i = 0; i < anchors.size(); ++i)
            if (std::find(areas.begin(), areas.end(), i) == areas.end())
                anchors[i].at.*axis = std::ceil(placed[group(i)]) + offset(i, axis);
    };
    pass(&Vec3::x, &Vec3::y);
    pass(&Vec3::y, &Vec3::x);
    struct Bounds
    {
        Vec3 low, high;
        bool any{};
        void add(Vec3 a, Vec3 b)
        {
            low = any ? Vec3{std::min(low.x, a.x), std::min(low.y, a.y), 0} : a;
            high = any ? Vec3{std::max(high.x, b.x), std::max(high.y, b.y), 0} : b;
            any = true;
        }
    };
    const auto bounds = [&](auto &&wanted) {
        Bounds out;
        for (const auto &i : items)
            if (wanted(i.a) && wanted(i.b))
                for (const auto n : {i.a, i.b})
                    out.add(anchors[n].at + i.low, anchors[n].at + i.high);
        return out;
    };
    const auto all = bounds([](std::size_t) { return true; });
    if (!all.any)
        return;
    const Vec3 centre{std::floor((all.low.x + all.high.x) / 2), std::floor((all.low.y + all.high.y) / 2), 0};
    for (const auto a : areas)
    {
        auto &o = spec.objects[a];
        Vec3 low, high;
        if (!nav_position(*field_of(o, "mins"), low) || !nav_position(*field_of(o, "maxs"), high))
            throw std::runtime_error(o.name + " has no box");
        const auto inside = bounds([&](std::size_t i) {
            const auto p = old[i].at - o.at;
            return p.x >= low.x && p.x <= high.x && p.y >= low.y && p.y <= high.y;
        });
        if (!inside.any)
            throw std::runtime_error(o.name + " holds nothing");
        const Vec3 middle = (inside.low + inside.high) * .5, size = (inside.high - inside.low) * .5;
        o.at = {middle.x - centre.x, middle.y - centre.y, o.at.z};
        *field_of(o, "mins") = vector_text({-size.x, -size.y, low.z});
        *field_of(o, "maxs") = vector_text({size.x, size.y, high.z});
    }
    for (std::size_t i = 0; i < spec.objects.size(); ++i)
        if (std::find(areas.begin(), areas.end(), i) == areas.end())
        {
            spec.objects[i].at = anchors[i].at - centre;
            if (ends[i] != spec.objects.size())
                *field_of(spec.objects[i], "end") = vector_text(anchors[ends[i]].at - centre);
        }
    spec.width = 2 * std::max(all.high.x - centre.x, centre.x - all.low.x);
    spec.depth = 2 * std::max(all.high.y - centre.y, centre.y - all.low.y);
}
// Size of an exhibit whose parts stay where they were authored, around its own origin.
void measure_exhibit(ExhibitSpec &spec)
{
    double x = 0, y = 0;
    const auto reach = [&](const Vec3 &at) {
        x = std::max(x, std::abs(at.x));
        y = std::max(y, std::abs(at.y));
    };
    for (const auto &box : spec.boxes)
        reach(box.low), reach(box.high);
    for (auto &o : spec.objects)
    {
        reach(o.at);
        reach(o.at - Vec3{o.body.x, o.body.y, 0});
        reach(o.at + Vec3{o.body.x, o.body.y, 0});
        for (const char *key : {"mins", "maxs"})
            if (Vec3 corner; field_of(o, key) && nav_position(*field_of(o, key), corner))
                reach(o.at + corner);
        if (Vec3 end; field_of(o, "end") && nav_position(*field_of(o, "end"), end))
            reach(end);
    }
    spec.width = 2 * x;
    spec.depth = 2 * y;
}
void lay_out_exhibit(ExhibitSpec &spec)
{
    if (!spec.course.lanes.empty())
        build_course(spec);
    else if (spec.boxes.empty()) // authored boxes stay where they are, so the objects fitted to them do too
        compact_exhibit(spec);
    else
        measure_exhibit(spec);
}
