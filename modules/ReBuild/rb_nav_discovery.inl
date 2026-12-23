// Included in the Recast adapter. Finds links over the open edges of a hull NavMesh.
// Every place on an edge is probed on its own, so blocks of places are probed at the same time; what depends on the links
// found before it is then decided place by place, in mesh order.
static void discoverSmallJumps(const dtNavMesh &nav, const JumpClearance &solids, NavMeshOptions &options)
{
    ScratchReservation memory(4096 * sizeof(NavTraversal));
    dtNavMeshQuery query; // its searches for the nearest polygon keep no state: every worker uses this one
    statusOK(query.init(&nav, 2048), "Cannot query traversal landings");
    dtQueryFilter filter;
    constexpr int nearest = 64, farthest = 192, stride = 16; // landing distances probed out from an edge
    const double climb = nav_climb_height(0, nearest);
    auto point = [](rdVec3D p) {
        return Vec3{p.x, p.y, p.z};
    };
    auto pos = [](Vec3 p) {
        return rdVec3D(float(p.x), float(p.y), float(p.z));
    };
    struct Place
    {
        dtPolyRef ref;
        rdVec3D probe;
        Vec3 outward;
    };
    std::vector<Place> places;
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        auto tile = nav.getTile(t);
        if (!tile->header)
            continue;
        cancelled();
        for (int j = 0; j < tile->header->polyCount; ++j)
        {
            const auto &poly = tile->polys[j];
            if (poly.getType() != DT_POLYTYPE_GROUND)
                continue;
            auto ref = nav.getPolyRefBase(tile) | dtPolyRef(j);
            Vec3 center{};
            for (int e = 0; e < poly.vertCount; e++)
                center = center + point(tile->verts[poly.verts[e]]);
            center = center * (1. / poly.vertCount);
            for (int e = 0; e < poly.vertCount; e++)
            {
                if (poly.neis[e])
                    continue;
                auto a = point(tile->verts[poly.verts[e]]),
                     b = point(tile->verts[poly.verts[(e + 1) % poly.vertCount]]);
                auto edge = b - a;
                double width = std::hypot(edge.x, edge.y);
                if (width < 32)
                    continue;
                Vec3 outward{edge.y / width, -edge.x / width, 0};
                if (dot(outward, center - a) > 0)
                    outward = outward * (-1.);
                int n = std::max(1, int(width / 96));
                for (int s = 0; s < n; s++)
                    places.push_back({ref, pos(a + edge * ((s + .5) / n) - outward * 6), outward});
            }
        }
    }
    ScratchReservation place_memory(places.capacity() * sizeof(Place));
    const auto full = [&] {
        return options.traversals.size() >= std::size_t(std::max(0, 2048 - nav.getParams()->polyGroupCount));
    };
    const auto linked = [&](Vec3 start, Vec3 end) {
        for (const auto &prior : options.traversals)
        {
            const bool same = length(prior.start - start) < 64 && length(prior.end - end) < 64;
            const bool back = length(prior.end - start) < 64 && length(prior.start - end) < 64;
            if ((prior.hull_mask & 1) && (prior.bidirectional ? same || back : prior.from_end ? back : same))
                return true;
        }
        return false;
    };
    // The landings of a place within a height range, and the one the traverse sequences fit best.
    struct Landings
    {
        Vec3 start{};
        std::array<Vec3, (farthest - nearest) / stride + 1> ends;
        std::size_t count{};
        NavTraversal best;
        bool valid{}, found{};
        bool served{}; // a link found before this block already joins one of the landings
    };
    const auto land = [&](const Place &place, double above, double below, bool fit, Landings &out) {
        out = {};
        rdVec3D from{};
        bool over = false;
        if (dtStatusFailed(query.closestPointOnPoly(place.ref, &place.probe, &from, &over)) || !over)
            return;
        out.valid = true;
        const auto start = out.start = point(from);
        double away = std::numeric_limits<double>::infinity();
        for (int reach = nearest; reach <= farthest; reach += stride)
        {
            const double middle = (above - below) * .5, half = (above + below) * .5;
            auto landing = pos(start + place.outward * reach + Vec3{0, 0, middle});
            rdVec3D ext(6, 6, float(half)), to{};
            dtPolyRef target{};
            if (dtStatusFailed(query.findNearestPoly(&landing, &ext, &filter, &target, &to)) || !target ||
                target == place.ref)
                continue;
            auto end = point(to);
            if (end.z > start.z + std::min(above, 48.) || end.z < start.z - below)
                continue;
            if (linked(start, end))
            {
                out.served = true;
                return;
            }
            out.ends[out.count++] = end;
            if (!fit)
                continue;
            const bool drop = end.z < start.z - 48;
            const auto type = drop ? options.drop_type : options.jump_type;
            // Stock climbs go up and down the same link. A chosen drop type stays a drop.
            NavTraversal link{start, end, 12.f, 1, type, !drop || !type, true};
            if (fitTraversal(solids, 0, link, options.exclusions, &away) == TraverseFit::Clear)
                out.best = link, out.found = true;
        }
    };
    // Whether the place has its link: 1 found before it, or its own best, which is added.
    const auto settle = [&](const Landings &l) {
        if (l.served)
            return true;
        for (std::size_t i = 0; i < l.count; ++i)
            if (linked(l.start, l.ends[i]))
                return true;
        if (l.found)
            options.traversals.push_back(l.best);
        return l.found;
    };
    const auto workers = navWork(options);
    // A block gives every CPU enough places to share evenly; links found in it spare the next block work.
    const std::size_t block = std::size_t(map_available_cpus()) * 64;
    ScratchReservation landing_memory(block * 2 * sizeof(Landings));
    std::vector<Landings> near_landings(block), tall_landings(block);
    // Every edge is asked for a near landing before any is asked for a tall climb: they share the group budget.
    std::vector<Place> open;
    for (std::size_t first = 0; first < places.size(); first += block)
    {
        const auto count = std::min(block, places.size() - first);
        map_parallel_for(count, workers,
                         [&](std::size_t i) { land(places[first + i], 64, 192, true, near_landings[i]); });
        cancelled();
        for (std::size_t i = 0; i < count; ++i)
        {
            if (full())
                return;
            if (near_landings[i].valid && !settle(near_landings[i]))
                open.push_back(places[first + i]);
        }
    }
    if (options.drop_type || climb <= 192)
        return;
    // Only places are left whose near landings no sequence fits. Links found since can still join those.
    for (std::size_t first = 0; first < open.size(); first += block)
    {
        const auto count = std::min(block, open.size() - first);
        map_parallel_for(count, workers, [&](std::size_t i) {
            land(open[first + i], 64, 192, false, near_landings[i]);
            tall_landings[i] = {};
            if (!near_landings[i].served)
                land(open[first + i], -192, climb, true, tall_landings[i]);
        });
        cancelled();
        for (std::size_t i = 0; i < count; ++i)
        {
            if (full())
                return;
            if (!settle(near_landings[i]))
                settle(tall_landings[i]);
        }
    }
}
