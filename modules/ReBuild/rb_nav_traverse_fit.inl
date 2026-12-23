// Included in the Recast adapter after JumpClearance. Places every off-mesh link the way the engine plays it
// (RunDetourTraverse): the sequence is anchored on the link's reference point, so the NPC follows
// the root motion of the sequence and not the line between the link's ends.
enum class TraverseFit
{
    Clear,
    NoSequence,
    Blocked
};
static double horizontalLength(Vec3 v)
{
    return std::hypot(v.x, v.y);
}
// The link as the engine reads it: starts at the higher floor, so the first activity goes down and the second goes up.
static NavTraversal orientTraversal(NavTraversal link)
{
    if (link.end.z > link.start.z)
    {
        std::swap(link.start, link.end);
        link.from_end = !link.from_end;
    }
    return link;
}
// World path of a sequence on a link with the reference point `shift` units past the start. A sequence has a fixed rise;
// the engine moves the NPC from it to the real landing, so heights below the higher floor follow the link's rise.
static void traversePath(const TraverseMotion &motion, const NavTraversal &link, Vec3 along, double shift,
                         std::vector<Vec3> &out)
{
    const auto &path = motion.path;
    const double rise = link.start.z - link.end.z, own = std::abs(path.back().z - path.front().z);
    const double top = std::max(path.front().z, path.back().z), run = path.back().x - path.front().x;
    const Vec3 left{-along.y, along.x, 0};
    out.clear();
    out.push_back(motion.slot ? link.end : link.start);
    for (const auto &p : path)
    {
        double z = p.z - top;
        if (own >= motion.tolerance)
            z = z < 0 ? z * rise / own : z;
        else
        {
            const double t = run ? std::clamp((p.x - path.front().x) / run, 0., 1.) : 1.;
            z -= rise * (motion.slot ? 1 - t : t);
        }
        out.push_back({link.start.x + along.x * (shift + p.x) + left.x * p.y,
                       link.start.y + along.y * (shift + p.x) + left.y * p.y, link.start.z + z});
    }
    out.push_back(motion.slot ? link.start : link.end);
}
// Whether the actor's hull fits along the whole path. Its feet clear floors by a voxel in the air and by its step height
// while it stands on one of the link's 2 floors.
static bool traverseClear(const JumpClearance &solids, const Hull &hull, const std::vector<Vec3> &path,
                          const NavTraversal &link, bool level, std::span<const NavExclusion> exclusions,
                          std::uint32_t hullBit)
{
    const auto feet = [&](double z) {
        double bottom = z + hull.ch;
        if (std::abs(z - link.start.z) <= (level ? hull.climb : hull.ch))
            bottom = std::max(bottom, link.start.z + hull.climb);
        if (std::abs(z - link.end.z) <= hull.ch)
            bottom = std::max(bottom, link.end.z + hull.climb);
        return bottom;
    };
    for (std::size_t i = 1; i < path.size(); ++i)
    {
        const Vec3 from = path[i - 1], step = path[i] - from;
        const int parts = std::max(1, int(std::ceil(length(step) / hull.cs)));
        for (int k = 0; k < parts; ++k)
        {
            const Vec3 a = from + step * (double(k) / parts), b = from + step * (double(k + 1) / parts);
            JumpClearance::Box swept;
            swept.add({std::min(a.x, b.x) - hull.radius, std::min(a.y, b.y) - hull.radius,
                       std::min(feet(a.z), feet(b.z))});
            swept.add({std::max(a.x, b.x) + hull.radius, std::max(a.y, b.y) + hull.radius,
                       std::max(a.z, b.z) + hull.height});
            if (solids.blocked(swept))
                return false;
            for (const auto &block : exclusions)
                if ((block.hull_mask & hullBit) && swept.intersects({block.bounds.minimum, block.bounds.maximum}))
                    return false;
        }
    }
    return true;
}
// Chooses the traverse type and reference point of a link: the closest placement at which every sequence an NPC of the
// hull can play on it, in each direction the link allows, stays out of solid geometry. `away`, when given, is the largest
// mean distance to accept between the link's ends and the ends of the sequences, and returns the one found.
static TraverseFit fitTraversal(const JumpClearance &solids, std::size_t hullIndex, NavTraversal &link,
                                std::span<const NavExclusion> exclusions = {}, double *away = nullptr)
{
    const auto &profile = ai_navigation_profile();
    const auto &hull = hulls[hullIndex];
    auto placed = orientTraversal(link);
    const Vec3 across = placed.end - placed.start;
    const double reach = horizontalLength(across), rise = placed.start.z - placed.end.z;
    if (!(reach > 0))
        return TraverseFit::NoSequence;
    const Vec3 along{across.x / reach, across.y / reach, 0};
    std::vector<unsigned> types{nav_link_type(link)};
    if (!link.traverse_type)
        for (const auto &t : profile.traverse_types)
            if (t.type != types[0] && rise >= t.rise[0] && rise <= t.rise[1] && length(across) >= t.distance[0] &&
                length(across) <= t.distance[1])
                types.push_back(t.type);
    const bool uses[2] = {link.bidirectional || !placed.from_end, link.bidirectional || placed.from_end};
    auto result = TraverseFit::NoSequence;
    std::vector<const TraverseMotion *> motions;
    std::vector<double> targets;
    std::vector<std::pair<double, double>> shifts; // distance from the link's ends, shift
    std::vector<Vec3> path;
    for (const unsigned type : types)
    {
        bool found[2] = {!uses[0], !uses[1]};
        motions.clear();
        for (const auto &m : profile.traverse_motions)
        {
            if (m.type != type || !uses[m.slot] || !(m.hulls >> hullIndex & 1u))
                continue;
            bool plays = false;
            for (std::size_t table = 0; table < 32 && !plays; ++table)
                plays = (m.tables >> table & 1u) && nav_table_crosses(hullIndex, table, type);
            if (plays)
                motions.push_back(&m), found[m.slot] = true;
        }
        if (!found[0] || !found[1])
            continue;
        result = TraverseFit::Blocked;
        targets.clear();
        for (const auto *m : motions)
        {
            targets.push_back((m->slot ? reach : 0) - m->path.front().x);
            targets.push_back((m->slot ? 0 : reach) - m->path.back().x);
        }
        // Outside the placements that match an end exactly every sequence only gets further away. A wall can hold the
        // hull off by its own radius.
        const auto [low, high] = std::minmax_element(targets.begin(), targets.end());
        shifts.clear();
        const auto consider = [&](double shift) {
            double miss = 0;
            for (const double t : targets)
                miss += std::abs(shift - t);
            miss /= double(targets.size());
            if (!away || miss < *away)
                shifts.push_back({miss, shift});
        };
        for (double s = *low - hull.radius; s <= *high + hull.radius; s += hull.ch)
            consider(s);
        std::sort(shifts.begin(), shifts.end());
        for (const auto &[miss, shift] : shifts)
        {
            bool clear = true;
            for (const auto *m : motions)
            {
                traversePath(*m, placed, along, shift, path);
                const bool level = std::abs(m->path.back().z - m->path.front().z) < m->tolerance;
                if (!(clear = traverseClear(solids, hull, path, placed, level, exclusions, 1u << hullIndex)))
                    break;
            }
            if (!clear)
                continue;
            placed.traverse_type = type;
            placed.reference = placed.start + along * shift;
            link = placed;
            if (away)
                *away = miss;
            return TraverseFit::Clear;
        }
    }
    return result;
}
// Places the hull's authored links and leaves out the ones an NPC could only cross through solid geometry.
static void fitTraversals(const JumpClearance &solids, std::size_t hullIndex, NavMeshOptions &options,
                          HullReport &report)
{
    const std::uint32_t bit = 1u << hullIndex;
    const auto text = [](Vec3 v) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << v.x << ' ' << v.y << ' ' << v.z;
        return out.str();
    };
    std::vector<NavTraversal> kept;
    for (auto link : options.traversals)
    {
        if (!(link.hull_mask & bit))
            continue;
        cancelled();
        const auto fit = fitTraversal(solids, hullIndex, link);
        if (fit == TraverseFit::Clear)
        {
            kept.push_back(link);
            continue;
        }
        report.warnings.push_back(
            "Navigation link from " + text(link.start) + " to " + text(link.end) + " was left out for " +
            hulls[hullIndex].name + " NPCs: " +
            (fit == TraverseFit::Blocked
                 ? "their traverse animation would pass through solid geometry there. Fix: clear the space in front of "
                   "the wall and above the ledge, or move the link."
                 : "they have no traverse animation of type " + std::to_string(nav_link_type(link)) +
                       " for its directions. Fix: choose another type or untick their size."));
        report.alerts.push_back(report.warnings.back());
    }
    options.traversals = std::move(kept);
}
