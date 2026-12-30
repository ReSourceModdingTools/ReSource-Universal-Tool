/* RePackage start page: what it does, shown until the manifest has assets. Included by repackage_case.inl.
   The model, its picture and everything counted or drawn as linked to it are read from the installed game when the page
   opens; start_page.json names the models to try, in order. While none is read, their places stay empty and the page
   says why. */
struct PkStartAsset
{
    const ::rsr::Package *package = nullptr;
    const ::rsr::Asset *asset = nullptr;
    std::string name; // shown
};
struct PkStartSample
{
    std::shared_ptr<const std::vector<::rsr::Package>> packages; // everything the pointers below point into
    PkStartAsset model;
    float aspect = 1;                   // height over width of the model seen from its long side
    std::vector<PkStartAsset> found;    // everything the model's links lead to, nearest first
    std::vector<PkStartAsset> textures; // of it, named after what the material's shader calls them
    std::vector<PkStartAsset> materials, others;
    std::vector<std::vector<std::string>> levels;             // asset types in the order the links reach them
    std::vector<std::pair<std::string, std::string>> between; // types with a link from the first to the second
};
struct PkStart
{
    std::shared_ptr<const PkStartSample> sample;
    std::future<std::shared_ptr<const PkStartSample>> load;
    std::string reason;
    bool asked = false, settled = false, rendering = false;
};
PkStart &pk_start_state()
{
    static PkStart v;
    return v;
}
std::string pk_start_leaf(const std::string &name)
{
    const std::string leaf = pk_leaf(name.c_str());
    return leaf.substr(0, leaf.rfind('.'));
}
/* "albedoTexture" of a shader as words: "Albedo". */
std::string pk_start_words(std::string name)
{
    static constexpr std::string_view tail = "Texture";
    if (name.size() > tail.size() && name.ends_with(tail))
        name.resize(name.size() - tail.size());
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(name[i]);
        const bool starts = i && std::isupper(c) && std::islower(static_cast<unsigned char>(name[i - 1]));
        if (starts)
            out += ' ';
        out += char(i ? (starts ? std::tolower(c) : c) : std::toupper(c));
    }
    return out;
}
std::shared_ptr<const PkStartSample> pk_start_read(const ::rsr::AssetLocator &installed)
{
    const auto file = ::rsr::root() / "modules" / "RePackage" / "start_page.json";
    Document list;
    list.Parse(::rsr::read(file).c_str());
    if (list.HasParseError() || !list.IsObject() || !list.HasMember("models") || !list["models"].IsArray())
        throw ::rsr::Error("start_page.json has no list of models");
    std::string why;
    for (const auto &entry : list["models"].GetArray())
    {
        if (!entry.IsString())
            continue;
        const auto guid = ::rsr::string_to_guid(entry.GetString());
        const auto copies = installed.find_guid(guid).candidates;
        if (std::none_of(copies.begin(), copies.end(), [](const auto &copy) { return copy.type == "mdl_"; }))
            continue;
        auto set = skit::package_closure(std::make_shared<const std::vector<::rsr::Package>>(), {guid});
        auto out = std::make_shared<PkStartSample>();
        out->packages = set.packages;
        std::unordered_map<std::uint64_t, PkStartAsset> have;
        if (set.packages)
            for (const auto &package : *set.packages)
                for (const auto &asset : package.assets)
                    have.try_emplace(asset.guid, PkStartAsset{&package, &asset, pk_start_leaf(asset.name)});
        const auto root = have.find(guid);
        if (root == have.end())
        {
            why = set.error;
            continue;
        }
        out->model = root->second;
        auto shape = ::rsr::preview_model(*out->model.package, *out->model.asset);
        std::string note;
        if (const auto posed = ::rsr::map::model_reference_pose(*out->packages, *out->model.package,
                                                                *out->model.asset, shape, note);
            posed && posed->vertices.size() == shape.vertices.size())
            shape = *posed; // the pose its picture is drawn in
        if (shape.vertices.empty())
            continue;
        thumbnail_view::Footprint print;
        ::rsr::each_shown_vertex(shape, [&](const auto &v) { print.add(v.position[0], v.position[1]); });
        const auto side = thumbnail_view::basis(thumbnail_view::eye_azimuth(print) -
                                                thumbnail_view::kThreeQuarterDegrees * std::numbers::pi / 180);
        double lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
        ::rsr::each_shown_vertex(shape, [&](const auto &v) {
            const thumbnail_view::Vec p{v.position[0], v.position[1], v.position[2]};
            const double at[2] = {thumbnail_view::dot(p, side.right), thumbnail_view::dot(p, side.up)};
            for (int i = 0; i < 2; ++i)
            {
                lo[i] = std::min(lo[i], at[i]);
                hi[i] = std::max(hi[i], at[i]);
            }
        });
        if (hi[0] > lo[0] && hi[1] > lo[1])
            out->aspect = float((hi[1] - lo[1]) / (hi[0] - lo[0]));

        /* every link, followed the way it is packed: what an asset refers to, then what that refers to */
        std::unordered_set<std::uint64_t> seen{guid};
        std::set<std::string> typed{out->model.asset->type};
        std::set<std::pair<std::string, std::string>> between;
        out->levels.push_back({out->model.asset->type});
        std::vector<PkStartAsset> at{out->model};
        while (!at.empty())
        {
            std::vector<PkStartAsset> next;
            std::vector<std::string> types;
            for (const auto &from : at)
                for (const auto link : from.asset->dependencies)
                {
                    const auto to = have.find(link);
                    if (to == have.end())
                        continue;
                    const auto &type = to->second.asset->type;
                    if (type != from.asset->type)
                        between.emplace(from.asset->type, type);
                    if (typed.insert(type).second)
                        types.push_back(type);
                    if (seen.insert(link).second)
                        next.push_back(to->second);
                }
            out->found.insert(out->found.end(), next.begin(), next.end());
            if (!types.empty())
                out->levels.push_back(std::move(types));
            at = std::move(next);
        }
        out->between.assign(between.begin(), between.end());

        std::unordered_set<std::uint64_t> shown;
        for (const auto &e : out->found)
        {
            if (e.asset->type != "matl")
                continue;
            out->materials.push_back(e);
            for (const auto &slot : ::rsr::material_texture_slots(*set.packages, *e.package, *e.asset))
                if (const auto to = have.find(slot.guid);
                    slot.guid && to != have.end() && to->second.asset->type == "txtr" && shown.insert(slot.guid).second)
                {
                    out->textures.push_back(to->second);
                    if (!slot.name.empty())
                        out->textures.back().name = pk_start_words(slot.name);
                }
        }
        for (const auto &e : out->found)
            if (e.asset->type == "txtr" ? shown.insert(e.asset->guid).second : false)
                out->textures.push_back(e);
            else if (e.asset->type != "txtr" && e.asset->type != "matl")
                out->others.push_back(e);
        std::stable_sort(out->others.begin(), out->others.end(), [](const auto &a, const auto &b) {
            return pk_order(&pk_type(a.asset->type.c_str())) < pk_order(&pk_type(b.asset->type.c_str()));
        });
        return out;
    }
    throw ::rsr::Error(why.empty() ? "no installed game has the models this page shows" : why);
}
void pk_start_poll()
{
    auto &v = pk_start_state();
    v.rendering = false;
    if (v.settled)
        return;
    if (!v.asked)
    {
        const auto installed = ::rsr::installed_asset_index(&v.reason);
        if (!installed)
        {
            v.settled = !v.reason.empty();
            return;
        }
        v.asked = true;
        v.load = std::async(std::launch::async, [installed] { return pk_start_read(*installed); });
    }
    if (v.load.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    v.settled = true;
    try
    {
        v.sample = v.load.get();
    }
    catch (const std::exception &cause)
    {
        v.reason = cause.what();
    }
}
/* True while the start page still waits for something it shows (--ui-capture). */
bool pk_start_loading()
{
    const auto &v = pk_start_state();
    return pk().rows.empty() && (!v.settled || v.rendering);
}
/* Model or material as the game draws it, in a square of `edge`; empty while it renders. */
ImTextureRef pk_start_render(const PkStartAsset &e, float edge, std::string *why = nullptr)
{
    auto &v = pk_start_state();
    ::rsr::MaterialPreviewRequest r;
    r.package_set = v.sample->packages;
    r.transparent = true;
    if (e.asset->type == "matl")
        r.guid = e.asset->guid;
    else
    {
        r.model_package = e.package;
        r.model_asset = e.asset;
        r.orbit = -int(thumbnail_view::kThreeQuarterDegrees); // from its long side
    }
    const auto side = unsigned(std::max(1.f, std::ceil(edge)));
    const auto t = ::rsr::material_preview_thumb(r, side);
    if (t.ready)
        return t.texture;
    if (!t.failed)
        v.rendering = true;
    else if (why)
        *why = "No picture: the game model could not be drawn";
    return {};
}
/* A texture of the game, or 1 of its channels in grey. */
pui::ThumbResult pk_start_texture(const PkStartAsset &e, float edge, int channel = -1)
{
    const auto &packages = pk_start_state().sample->packages;
    return pui::thumbnail(
        pui::thumb_key("repackage-start/" + std::to_string(e.asset->guid) + "/" + std::to_string(channel)),
        [&] {
            pui::ThumbSource source;
            source.label = e.asset->name;
            source.render = [packages, e, channel](unsigned side) {
                pui::RgbaImage image;
                for (const auto &made : ::rsr::export_contextual_rpak(*packages, *e.package, *e.asset, false).files)
                {
                    if (lower(path_text(path_utf8(made.path).extension())) != ".dds")
                        continue;
                    pui::ThumbSource dds;
                    dds.dds = std::make_shared<const ::rsr::Bytes>(made.bytes);
                    const auto info = pui::texture_source_info(dds);
                    unsigned mip = 0;
                    while (mip + 1 < info.mips && std::max(info.width >> (mip + 1), info.height >> (mip + 1)) >= side)
                        ++mip;
                    image = pui::decode_texture_mip(dds, mip);
                    break;
                }
                for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
                {
                    if (channel >= 0)
                        std::fill_n(image.rgba.begin() + std::ptrdiff_t(i), 3, image.rgba[i + std::size_t(channel)]);
                    image.rgba[i + 3] = 255; // the maps keep data in alpha, not coverage
                }
                return image;
            };
            return source;
        },
        edge > float(pui::thumb_side(pui::ThumbSize::Small)) ? pui::ThumbSize::Large : pui::ThumbSize::Small);
}
/* Square picture filling a..b, cut to it. */
void pk_start_fill(ImTextureRef picture, ImVec2 a, ImVec2 b)
{
    const float w = b.x - a.x, h = b.y - a.y, most = std::max(w, h), u = (1 - w / most) * .5f, v = (1 - h / most) * .5f;
    plate::dl()->AddImage(picture, a, b, {u, v}, {1 - u, 1 - v});
}
/* Pictures of the cards. */
void pk_start_picture(int card, ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    auto *d = plate::dl();
    const auto *sample = pk_start_state().sample.get();
    const ImVec2 mid{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    const auto label = pc_type(plate::Face::Saira, 20);
    if (card == 0)
    {
        /* every asset type RePackage packs, in its own colour */
        const auto &types = pk_rules().types;
        const int n = int(types.size()), columns = 7, lines = (n + columns - 1) / columns;
        const float pitch = std::min((b.x - a.x - 16 * s) / float(columns), (b.y - a.y - 16 * s) / float(lines));
        for (int i = 0; i < n; ++i)
            pui::draw_icon(d, pk_type(types[i].c_str()).icon,
                           {mid.x + (float(i % columns) - (columns - 1) * .5f) * pitch,
                            mid.y + (float(i / columns) - float(lines - 1) * .5f) * pitch},
                           pitch * .62f, packingAssetColor(types[i].c_str()));
    }
    else if (card == 1 && sample)
    {
        /* the asset types the model of this page leads to, and which of them link to which */
        const auto &levels = sample->levels;
        std::size_t tall = 1;
        for (const auto &level : levels)
            tall = std::max(tall, level.size());
        const float px = (b.x - a.x) / float(levels.size()), py = (b.y - a.y - 8 * s) / float(tall),
                    half = std::min({20 * s, px * .36f, py * .44f});
        std::map<std::string, ImVec2> where;
        for (std::size_t x = 0; x < levels.size(); ++x)
            for (std::size_t y = 0; y < levels[x].size(); ++y)
                where[levels[x][y]] = {a.x + px * (float(x) + .5f),
                                       mid.y + py * (float(y) - float(levels[x].size() - 1) * .5f)};
        for (const auto &[from, to] : sample->between)
            d->AddLine(where[from], where[to], kPcAccent, 2 * s);
        for (const auto &[type, c] : where)
        {
            plate::fill({c.x - half, c.y - half}, {c.x + half, c.y + half}, kPcDark, 4 * s);
            pui::draw_icon(d, pk_type(type.c_str()).icon, c, half * 1.2f, packingAssetColor(type.c_str()));
        }
    }
    else if (card == 2 && sample && !sample->textures.empty())
    {
        static constexpr unsigned colors[] = {0xe5533d, 0x4fc383, 0x3f7fe0, 0xe6e1d3};
        static const char *const names[] = {"R", "G", "B", "A"};
        const float side = (b.x - a.x) / 4;
        for (int i = 0; i < 4; ++i)
        {
            const ImVec2 p{a.x + side * float(i), a.y}, q{p.x + side, b.y};
            if (const auto t = pk_start_texture(sample->textures.front(), std::max(side, b.y - a.y), i); t.ready)
                pk_start_fill(t.texture, p, q);
            plate::fill({p.x, q.y - 28 * s}, q, plate::rgb(colors[i]));
            plate::text(label, {(p.x + q.x - plate::width(label, names[i])) * .5f, q.y - 28 * s}, 28 * s, plate::kInk,
                        names[i]);
        }
    }
    else if (card == 5)
    {
        static const char *const names[] = {"RPAK", "STARPAK", "STARMAP"};
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 p{mid.x - 76 * s + 8 * s * float(i), mid.y - 57 * s + 40 * s * float(i)},
                q{p.x + 136 * s, p.y + 34 * s};
            plate::bone(plate::plate_shape(p, q, 8 * s), p, q);
            plate::fill(p, {p.x + 6 * s, q.y}, kPcAccent);
            plate::text(label, {p.x + 16 * s, p.y}, 34 * s, plate::kInk, names[i]);
        }
    }
    else
    {
        static constexpr pui::Icon icons[] = {pui::Icon::Grid,    pui::Icon::Graph, pui::Icon::Texture,
                                              pui::Icon::Warning, pui::Icon::Code,  pui::Icon::File};
        const float half = 48 * s;
        pc_floor({mid.x - half, mid.y - half}, {mid.x + half, mid.y + half});
        pc_glyph(icons[card], mid, 56 * s, kPcAccent);
    }
}
/* "You add 1 file": words, number, words. */
void pk_start_sum(ImVec2 p, float maxX, ImU32 bar, const std::string &before, const std::string &number,
                  const std::string &after)
{
    const float s = plate::sc();
    const auto words = pc_type(plate::Face::Saira, 21), digits = pc_type(plate::Face::Stencil, 32);
    plate::fill({p.x, p.y + 4 * s}, {p.x + 8 * s, p.y + 32 * s}, bar);
    float x = p.x + 20 * s;
    for (const auto &[type, part] : {std::pair{&words, &before}, {&digits, &number}, {&words, &after}})
    {
        if (part->empty() || x >= maxX)
            continue;
        plate::text_within(*type, {x, p.y}, 36 * s, maxX, plate::kInk, *part);
        x += plate::width(*type, *part) + 10 * s;
    }
}
void pk_start_ways(ImVec2 a, ImVec2 b)
{
    static const char *const labels[] = {"Add files", "Open list", "New list"};
    static constexpr pui::Icon icons[] = {pui::Icon::Plus, pui::Icon::Folder, pui::Icon::File};
    static constexpr float parts[] = {1.25f, 1, 1};
    const float s = plate::sc(), gap = 8 * s, unit = (b.y - a.y - 20 * s - 2 * gap) / 3.25f;
    const bool idle = worker == nullptr;
    plate::fill({a.x, a.y + 2 * s}, {b.x, b.y + 2 * s}, plate::kWhite, 4 * s);
    plate::fill(a, b, kPcDark, 4 * s);
    float y = a.y + 10 * s;
    for (int i = 0; i < 3; ++i)
    {
        const ImVec2 p{a.x + 10 * s, y}, q{b.x - 10 * s, y + unit * parts[i]};
        ImGui::PushID(i);
        const bool hit = plate::area("start", p, q, idle);
        const bool hot = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
        ImGui::PopID();
        const auto shape = pc_cut(p, q, 0, 0, i == 2 ? 16 * s : 0, 0);
        if (i && !hot)
            plate::bone(shape, p, q);
        else
            plate::fill(shape, i ? plate::kWhite : hot ? kPcHover : kPcAccent);
        const ImU32 ink = i ? plate::kInk : plate::rgb(0x241a05);
        const float cy = (p.y + q.y) * .5f;
        pui::draw_icon(plate::dl(), icons[i], {p.x + 40 * s, cy}, 28 * s, ink);
        plate::text_within(pc_type(plate::Face::Saira, i ? 23.f : 28.f), {p.x + 74 * s, cy - 18 * s}, 36 * s, q.x - 8 * s,
                           ink, labels[i]);
        if (hit)
            i == 0 ? pk_add() : i == 1 ? pk_open() : pk_new();
        y = q.y + gap;
    }
}
void pk_start_mine(ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    auto &v = pk_start_state();
    if (!v.sample)
    {
        const auto type = pc_type(plate::Face::Semi, 18);
        const auto lines = plate::wrap(type, v.settled ? "No example: " + v.reason : "Reading a model from the installed game",
                                       b.x - a.x);
        float y = (a.y + b.y - 28 * s * float(lines.size())) * .5f;
        for (const auto &line : lines)
        {
            plate::text(type, {(a.x + b.x - plate::width(type, line)) * .5f, y}, 28 * s, plate::kInkDim, line);
            y += 28 * s;
        }
        return;
    }
    const auto &model = v.sample->model;
    pk_start_sum(a, b.x, kPcAccent, "You add", "1", "file");
    const float foot = b.y - 64 * s, top = a.y + 44 * s, room = foot - 8 * s - top;
    const float edge = std::min(b.x - a.x, room / std::min(1.f, v.sample->aspect));
    const ImVec2 mid{(a.x + b.x) * .5f, top + room * .5f};
    std::string why;
    if (const auto picture = pk_start_render(model, edge, &why); picture.GetTexID())
    {
        ImGui::PushClipRect({a.x, top}, {b.x, foot}, true);
        plate::dl()->AddImage(picture, {mid.x - edge * .5f, mid.y - edge * .5f}, {mid.x + edge * .5f, mid.y + edge * .5f});
        ImGui::PopClipRect();
    }
    else
        plate::text_within(pc_type(plate::Face::Semi, 18), {a.x, mid.y - 14 * s}, 28 * s, b.x, plate::kInkDim,
                           why.empty() ? "Drawing " + model.name : why);
    pc_floor({a.x, foot}, b);
    const ImVec2 p{a.x + 8 * s, foot + 8 * s}, q{b.x - 8 * s, b.y - 8 * s};
    plate::bone({p, {q.x, p.y}, q, {p.x, q.y}}, p, q);
    plate::fill(p, {p.x + 8 * s, q.y}, kPcAccent);
    plate::text_within(pc_type(plate::Face::Semi, 16), {p.x + 20 * s, p.y + 4 * s}, 20 * s, q.x - 8 * s, plate::kInk,
                       pk_leaf(model.asset->name.c_str()));
    plate::text_within(pc_type(plate::Face::Body, 16), {p.x + 20 * s, p.y + 24 * s}, 20 * s, q.x - 8 * s, plate::kInkDim,
                       pk_type(model.asset->type.c_str()).label);
}
void pk_start_found(ImVec2 a, ImVec2 b)
{
    const auto &v = pk_start_state();
    if (!v.sample)
        return;
    const auto &sample = *v.sample;
    const float s = plate::sc(), gap = 8 * s, foot = b.y - 64 * s, top = a.y + 44 * s;
    pk_start_sum(a, b.x, plate::rgb(0x4a5156), "RePackage finds", std::to_string(sample.found.size()), "more");
    const auto tip_for = [&](const PkStartAsset &e, ImVec2 p, ImVec2 q) {
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, q))
            ImGui::SetTooltip("%s\n%s", e.asset->name.c_str(), pk_type(e.asset->type.c_str()).label);
    };
    std::size_t pictured = 0;
    /* textures, with the last place for a material */
    {
        std::vector<const PkStartAsset *> tiles;
        const std::size_t places = 8, balls = sample.materials.empty() ? 0 : 1;
        for (const auto &e : sample.textures)
            if (tiles.size() + balls < places)
                tiles.push_back(&e);
        for (const auto &e : sample.materials)
            if (tiles.size() < places)
                tiles.push_back(&e);
        pictured = tiles.size();
        const float w = (b.x - a.x - 36 * s) / 4, h = (foot - gap - top - gap) / 2;
        const auto name = pc_type(plate::Face::Semi, 15);
        for (std::size_t i = 0; i < tiles.size(); ++i)
        {
            const auto &e = *tiles[i];
            const ImVec2 p{a.x + (w + 12 * s) * float(i % 4), top + (h + gap) * float(i / 4)}, q{p.x + w, p.y + h};
            pc_floor(p, q);
            const ImVec2 ip{p.x + 8 * s, p.y + 6 * s}, iq{q.x - 8 * s, q.y - 6 * s};
            if (e.asset->type == "matl")
            {
                const float edge = std::min(iq.x - ip.x, iq.y - ip.y);
                const ImVec2 mid{(p.x + q.x) * .5f, (p.y + q.y) * .5f};
                if (const auto ball = pk_start_render(e, edge); ball.GetTexID())
                    plate::dl()->AddImage(ball, {mid.x - edge * .5f, mid.y - edge * .5f},
                                          {mid.x + edge * .5f, mid.y + edge * .5f});
            }
            else if (const auto t = pk_start_texture(e, std::max(iq.x - ip.x, iq.y - ip.y)); t.ready)
                pk_start_fill(t.texture, ip, iq);
            const float lw = std::min(plate::width(name, e.name) + 16 * s, w - 16 * s);
            plate::fill({p.x + 8 * s, q.y - 28 * s}, {p.x + 8 * s + lw, q.y - 6 * s}, plate::rgb(0x1d1e20, 0xe6));
            plate::text_within(name, {p.x + 16 * s, q.y - 28 * s}, 22 * s, p.x + lw + 4 * s, plate::kWhite, e.name);
            tip_for(e, p, q);
        }
    }
    /* the rest of what it finds; the last place says how many of all of them have no picture here */
    const std::size_t places = 8, count = sample.found.size() - pictured,
                      shown = std::min(places, sample.others.size() + (count > sample.others.size()));
    const float w = (b.x - a.x - gap * float(places - 1)) / float(places);
    for (std::size_t i = 0; i < shown; ++i)
    {
        const ImVec2 p{a.x + (w + gap) * float(i), foot}, q{p.x + w, b.y}, mid{(p.x + q.x) * .5f, (p.y + q.y) * .5f};
        pc_floor(p, q);
        if (i + 1 == shown && count > shown)
        {
            const auto type = pc_type(plate::Face::Saira, 20);
            const auto more = "+" + std::to_string(count - i);
            plate::text(type, {mid.x - plate::width(type, more) * .5f, mid.y - 14 * s}, 28 * s, plate::kWhite, more);
            continue;
        }
        const auto &e = sample.others[i];
        pc_glyph(pk_type(e.asset->type.c_str()).icon, mid, 40 * s, packingAssetColor(e.asset->type.c_str()));
        tip_for(e, p, q);
    }
}
void pk_start_ruler(float x0, float x1, float y, bool down)
{
    const float s = plate::sc(), step = 10.6f * s;
    for (int i = 0; x0 + step * float(i) <= x1; ++i)
    {
        const float x = x0 + step * float(i), tall = (i % 10 ? 10 : 16) * s;
        plate::fill({x, down ? y : y - tall}, {x + std::max(1.f, 2 * s), down ? y + tall : y}, plate::rgb(0x3a4044));
    }
}
void pk_start(ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    ::rsr::material_preview_tick();
    pk_start_poll();
    pc_steel(a, b);
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginChild("pk-start", {b.x - a.x, b.y - a.y});
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = b.y - a.y;
    pui::draw_module_icon(plate::dl(), pui::Module::RePackage, {o.x + 56 * s, o.y + 56 * s}, 80 * s, plate::kWhite);
    const float tx = o.x + 112 * s, right = o.x + w - 16 * s;
    const auto head = pc_type(plate::Face::Saira, 38), lead = pc_type(plate::Face::Body, 19);
    float y = o.y + 20 * s;
    for (const auto &line : plate::wrap(head, "Add a few files, pack everything they use", right - tx))
    {
        plate::text(head, {tx, y}, 44 * s, plate::kWhite, line);
        y += 44 * s;
    }
    for (const auto &line :
         plate::wrap(lead,
                     "RePackage follows the links between your assets, checks each one and builds an RPAK with its "
                     "texture streams, for Apex Season 3 or TF|2. Your source files are never changed.",
                     right - tx))
    {
        plate::text(lead, {tx, y}, 28 * s, plate::rgb(0xf3f4f4), line);
        y += 28 * s;
    }
    y = std::max(y + 8 * s, o.y + 108 * s);

    struct Card
    {
        const char *title;
        std::string words;
    };
    const Card cards[] = {
        {"Drop in your files", "Files, folders or a saved list. It knows " + std::to_string(pk_rules().types.size()) +
                                   " asset types by their contents."},
        {"Follows every link", "Models bring rigs and sequences. Materials bring textures and shaders."},
        {"See every channel", "Look at each colour channel and size before you pack, then export PNG."},
        {"Catches gaps early", "Missing files and wrong versions show up while you work, not after a build."},
        {"Save it for later", "Keep your list, open it again and build the same package any time."},
        {"Builds the full set", "The package and its texture files in 1 build. A failed build keeps your earlier files."}};
    const int count = int(std::size(cards));
    const float gap = 12 * s, inner = w - 24 * s, picture = 144 * s;
    const auto title = pc_type(plate::Face::Saira, 21), text = pc_type(plate::Face::Body, 17);
    /* 1 row wherever every title fits its card */
    float least = 0;
    for (const auto &card : cards)
        least = std::max(least, plate::width(title, card.title) + 28 * s);
    const auto wide = [&](int columns) { return std::floor((inner - gap * float(columns - 1)) / float(columns)); };
    int columns = count;
    while (columns > 1 && (count % columns || wide(columns) < least))
        --columns;
    const int lines = (count + columns - 1) / columns;
    const float cw = wide(columns);
    std::vector<std::vector<std::string>> wrapped;
    std::size_t tall = 0;
    for (const auto &card : cards)
    {
        wrapped.push_back(plate::wrap(text, card.words, cw - 22 * s));
        tall = std::max(tall, wrapped.back().size());
    }
    const float cardH = picture + std::max(120 * s, 54 * s + 23 * s * float(tall)),
                reel = 84 * s + (cardH + gap) * float(lines) - gap;

    /* the open case: ways to begin, a file of the game, and what its links bring */
    const ImVec2 ca{o.x + 12 * s, y}, cb{o.x + w - 12 * s, std::max(y + 320 * s, o.y + h - reel - 12 * s)};
    const auto [fa, fb] = pc_case(ca, cb);
    const ImVec2 ia{fa.x + 24 * s, fa.y + 16 * s}, ib{fb.x - 24 * s, fb.y - 20 * s};
    if (pui::drag_active())
    {
        ImGui::PushClipRect(fa, fb, true);
        ImGui::SetCursorScreenPos({fa.x + 24 * s, fa.y + 14 * s});
        pk_drop_cells(fb.x - fa.x - 48 * s, fb.y - fa.y);
        ImGui::PopClipRect();
    }
    else
    {
        const float space = 28 * s, room = ib.x - ia.x, k = std::min(s, room / 1700), l = ia.x + 432 * k,
                    r = ib.x - 600 * k;
        pk_start_ways(ia, {l, ib.y});
        pk_start_mine({l + space, ia.y}, {r - space, ib.y});
        pk_start_found({r, ia.y}, ib);
    }
    RSR_TUT_TARGET_RECT_N("kit.empty_state.", "pk-empty", ca, cb);

    /* bone strip with what else it does */
    const ImVec2 ra{o.x, cb.y + 12 * s}, rb{o.x + w, ra.y + reel};
    plate::fill({ra.x, ra.y - 2 * s}, {rb.x, ra.y}, plate::rgb(0x24272b));
    plate::bone({ra, {rb.x, ra.y}, rb, {ra.x, rb.y}}, ra, rb);
    pk_start_ruler(ra.x + 12 * s, rb.x - 12 * s, ra.y + 18 * s, true);
    pk_start_ruler(ra.x + 12 * s, rb.x - 12 * s, rb.y - 18 * s, false);
    for (int i = 0; i < count; ++i)
    {
        const ImVec2 p{ra.x + 12 * s + (cw + gap) * float(i % columns),
                       ra.y + 42 * s + (cardH + gap) * float(i / columns)},
            q{p.x + cw, p.y + cardH};
        const float cy = p.y + picture;
        pc_steel(p, {q.x, cy});
        ImGui::PushClipRect(p, {q.x, cy}, true);
        pk_start_picture(i, p, {q.x, cy});
        ImGui::PopClipRect();
        plate::fill({p.x, cy}, q, kPcBar);
        plate::fill(plate::plate_shape({p.x, cy}, {q.x, cy + 40 * s}, 14 * s), kPcAccent);
        plate::text_within(title, {p.x + 14 * s, cy}, 40 * s, q.x - 14 * s, plate::rgb(0x241a05), cards[i].title);
        float ty = cy + 47 * s;
        for (const auto &line : wrapped[i])
        {
            plate::text(text, {p.x + 14 * s, ty}, 23 * s, plate::rgb(0xf3f4f4), line);
            ty += 23 * s;
        }
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({1, rb.y - o.y});
    ImGui::EndChild();
}
