// CZipline::KeyValue parses indexed triples; CZipline::Spawn then takes them as the settled rope, node
// for node. zipline_rest_points is the engine's own bound: DT_Zipline.m_ziplineRestPositions is a Vector[16], and
// Spawn compares the parsed count with 0x10 and discards the whole path above it.
// Bends are stored as offsets so translating both endpoints also translates the authored interior.
constexpr std::string_view bendPrefix = "resource_zipline_bend_";
constexpr std::string_view restPrefix = "_zipline_rest_point_";
std::string indexed(std::string_view prefix, std::size_t i)
{
    return std::string(prefix) + std::to_string(i);
}
Vec3 sample_path(const ZiplineDraft &d, std::size_t i)
{
    if (i == 0)
        return d.start;
    if (i == d.bends.size() + 1)
        return d.end;
    return d.start + (d.end - d.start) * (double(i) / double(d.bends.size() + 1)) + d.bends[i - 1];
}
// The authored points as the game can hold them: a path with more points than the rope has nodes is sampled at the
// rope's nodes, since the game would discard all of it.
std::vector<Vec3> authored_path(const ZiplineDraft &d)
{
    const std::size_t count = d.bends.size() + 2, nodes = std::min(count, zipline_rest_points);
    std::vector<Vec3> path(nodes);
    for (std::size_t i = 0; i < nodes; ++i)
    {
        const std::size_t scaled = i * (count - 1), at = scaled / (nodes - 1), rest = scaled % (nodes - 1);
        path[i] = sample_path(d, at);
        if (rest)
            path[i] = path[i] + (sample_path(d, at + 1) - path[i]) * (double(rest) / double(nodes - 1));
    }
    return path;
}
// The shape the game's rope solver settles into: equal links of ZiplineLengthScale * chord / links
// hanging under gravity. At rest the slope of the links rises by the same amount from one to the next, so the shape has
// two unknowns: that step and the link where the slope is level. They are solved for the horizontal and vertical span.
std::vector<Vec3> hanging_path(const ZiplineDraft &d)
{
    constexpr std::size_t links = zipline_rest_points - 1;
    const Vec3 chord = d.end - d.start, flat{chord.x, chord.y, 0};
    const double across = length(flat), link = length(chord) * d.length_scale / double(links);
    const double want_across = across / link, want_up = chord.z / link;
    // More slack than the links can spread: both strands hang plumb from their ends and the link between them is
    // loose (the solver only pulls). It is the limit of the solution below, which has no answer exactly there.
    const auto plumb = [&](std::size_t loose) {
        std::vector<Vec3> path;
        for (std::size_t i = 0; i <= links; ++i)
            path.push_back(i <= loose ? d.start - Vec3{0, 0, link * double(i)}
                                      : d.end - Vec3{0, 0, link * double(links - i)});
        return path;
    };
    const double middle_link = std::round((double(links - 1) - want_up) / 2);
    const std::size_t loose = std::size_t(std::clamp(middle_link, 0., double(links - 1)));
    const double rise = want_up - (double(links - 1) - 2 * double(loose));
    if (rise * rise + want_across * want_across <= 1)
        return plumb(loose);
    const auto sums = [&](double step, double level, double &over, double &up) {
        over = up = 0;
        for (std::size_t i = 0; i < links; ++i)
        {
            const double slope = step * (double(i) - level), hyp = std::sqrt(1 + slope * slope);
            over += 1 / hyp, up += slope / hyp;
        }
    };
    // Bisection down to adjacent doubles; `below` says whether the answer lies above the probe.
    const auto bisect = [](double low, double high, const auto &below) {
        for (;;)
        {
            const double middle = low + (high - low) / 2;
            if (!(middle > low && middle < high))
                return middle;
            (below(middle) ? low : high) = middle;
        }
    };
    double over = 0, up = 0;
    const auto level_for = [&](double step) {
        const auto too_high = [&](double level) { return sums(step, level, over, up), up > want_up; };
        double reach = double(links), centre = double(links - 1) / 2;
        while (too_high(centre + reach) || !too_high(centre - reach))
            reach *= 2;
        return bisect(centre - reach, centre + reach, too_high);
    };
    const auto too_wide = [&](double step) { return sums(step, level_for(step), over, up), over > want_across; };
    double step = 1;
    while (too_wide(step))
        if ((step *= 2) * std::numeric_limits<double>::epsilon() > 1)
            return plumb(loose); // the limit, as far as a double can tell
    step = bisect(0, step, too_wide);
    const double level = level_for(step);
    std::vector<Vec3> path{d.start};
    const Vec3 along = flat * (1 / across);
    for (std::size_t i = 0; i < links; ++i)
    {
        const double slope = step * (double(i) - level), hyp = std::sqrt(1 + slope * slope);
        path.push_back(path.back() + (along * (1 / hyp) + Vec3{0, 0, slope / hyp}) * link);
    }
    path.back() = d.end;
    return path;
}
// Slack only hangs when nothing else gives the shape: authored points are the settled shape themselves, a vertical
// zipline ignores the length scale (the solver uses 0.95 for it), a scale up to 1 is taut, and a cable
// with no horizontal span has no direction to hang in.
bool hangs(const ZiplineDraft &d)
{
    const Vec3 a{float(d.start.x), float(d.start.y), 0}, b{float(d.end.x), float(d.end.y), 0};
    return d.bends.empty() && !d.vertical && std::isfinite(d.length_scale) && d.length_scale > 1 && length(b - a) > 0 &&
           std::isfinite(length(d.end - d.start));
}
void read_path(const Fields &fields, ZiplineDraft &d, bool author)
{
    const auto prefix = author ? bendPrefix : restPrefix;
    std::size_t count = 0;
    for (const auto &row : fields)
        if (row.first.starts_with(prefix))
            ++count;
    need(author || count >= 2, "Invalid zipline sample count");
    for (std::size_t i = 0; i < count; ++i)
    {
        auto it = fields.find(indexed(prefix, i));
        need(it != fields.end(), "Zipline sample indices must be consecutive from zero");
        const auto v = vector(it->second);
        if (author)
            d.bends.push_back(v);
        else if (i == 0 || i + 1 == count)
            need(v == (i == 0 ? d.start : d.end), "Zipline rest metadata disagrees with current endpoint origins");
        else
            d.bends.push_back(v - (d.start + (d.end - d.start) * (double(i) / double(count - 1))));
    }
}
void check_path(const ZiplineDraft &d)
{
    // Numbers first: the hanging shape is only solvable for finite endpoints.
    for (std::size_t i = 0; i < d.bends.size() + 2; ++i)
    {
        const auto p = sample_path(d, i);
        for (double n : {p.x, p.y, p.z})
            need(std::isfinite(n) && std::abs(n) <= ai_navigation_profile().extent, "Invalid zipline sample");
    }
    Vec3 previous{};
    const auto path = zipline_path(d);
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        const auto p = path[i];
        for (double n : {p.x, p.y, p.z})
            need(std::isfinite(n) && std::abs(n) <= ai_navigation_profile().extent, "Invalid zipline sample");
        const Vec3 encoded{float(p.x), float(p.y), float(p.z)};
        need(!i || encoded != previous, "Adjacent zipline samples coincide at native precision");
        previous = encoded;
    }
}
