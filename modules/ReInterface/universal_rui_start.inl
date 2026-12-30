/* The page shown while nothing is open: what ReInterface builds, ways to begin, and what else it does. Its pictures are
   RUIs of the installed games, read when the page opens. start_page.json names the ones to try at each place, in order,
   and what a script has told each by then: a RUI that no script has touched shows only its first moment. Game time is
   10 when the RUI is made. Each place is filled on its own; one that stays empty is named with the reason. */
namespace rui_start
{
using namespace rui_look;
using native_rui_preview::field;
using native_rui_preview::Projection;
using Point = std::array<float, 3>; // x right, y up, z forward

enum class Choice
{
    None,
    NewWidget,
    OpenWidget,
    BrowseGame,
    PlaceGame, // browse, then edit where it is drawn
    WatchGame, // browse, then play it
    Tools
};

struct Sample
{
    NativeRuiPreview preview;
    unsigned version = 0;            // of the package entry it was read from
    std::vector<std::size_t> drawn; // layers that show
    float turn = 0.f;               // radians that put its text upright
    ImVec2 canvas{1.f, 1.f};        // it fills once turned
};

// A RUI named by start_page.json, and its installed copies: 1 for each RUI version, the newest first.
struct Wanted
{
    std::string name, arguments; // the arguments as a JSON object, by argument name
    std::vector<LocatedAsset> copies;
};

// A place on the page: the RUIs to try there, in order. A comparing place shows a RUI of 2 games side by side.
struct Place
{
    bool compares = false;
    std::vector<Wanted> wanted;
};

/* A RUI made for a surface that is turned in the world has all its text turned the same way. This is the turn back, or
   none when the text is upright or does not agree. */
inline float upright_turn(const NativeRuiPreview &preview, const std::vector<std::size_t> &drawn)
{
    std::optional<ImVec2> line;
    for (const auto at : drawn)
    {
        const auto &layer = preview.layers[at];
        if (layer.type != 0)
            continue;
        const ImVec2 along{layer.frame.x.x * preview.width, layer.frame.x.y * preview.height};
        const float length = std::hypot(along.x, along.y);
        if (!(length > 0.f) || !std::isfinite(length))
            continue;
        const ImVec2 unit{along.x / length, along.y / length};
        if (line && line->x * unit.x + line->y * unit.y < .999f)
            return 0.f;
        line = unit;
    }
    return line ? -std::atan2(line->y, line->x) : 0.f;
}

/* The newest package of each family that start_page.json names in games other than the one the index covers. */
inline std::vector<fs::path> other_packages(const V &page)
{
    std::vector<fs::path> out;
    if (const auto *patterns = field(page, "packages"); patterns && patterns->IsArray())
        for (const auto &game : universal_game_candidates())
            for (const auto &pattern : patterns->GetArray())
            {
                if (!pattern.IsString())
                    throw Error("start_page.json has a package that is not text");
                const auto wanted = path_utf8(game) / path_utf8(pattern.GetString());
                WIN32_FIND_DATAW file{};
                const auto search = FindFirstFileW(wanted.c_str(), &file);
                if (search == INVALID_HANDLE_VALUE)
                    continue;
                std::wstring newest; // a later patch has a higher number at the same place in its name
                do
                    newest = std::max(newest, std::wstring(file.cFileName));
                while (FindNextFileW(search, &file));
                FindClose(search);
                out.push_back(wanted.parent_path() / newest);
            }
    return out;
}

/* The places of start_page.json, with the installed copies of the RUIs it names for each. */
inline std::map<std::string, Place> find_places(const AssetLocator &installed)
{
    const auto file = root() / "modules" / "ReInterface" / "start_page.json";
    J page;
    page.Parse(read(file).c_str());
    const auto *samples = page.IsObject() ? field(page, "samples") : nullptr;
    const auto *places = page.IsObject() ? field(page, "places") : nullptr;
    if (page.HasParseError() || !samples || !samples->IsObject() || !places || !places->IsObject())
        throw Error(path_text(file.filename()) + " has no samples or no places");

    AssetLocator other{fs::path{}};
    if (const auto packages = other_packages(page); !packages.empty())
        other.scan(packages);
    std::map<std::string, Wanted> known;
    for (auto sample = samples->MemberBegin(); sample != samples->MemberEnd(); ++sample)
    {
        Wanted wanted;
        wanted.name = sample->name.GetString();
        if (sample->value.IsObject() && !sample->value.ObjectEmpty())
            wanted.arguments = json(sample->value);
        const auto guid = string_to_guid("ui/" + wanted.name + ".rpak");
        for (const auto *games : {&installed, static_cast<const AssetLocator *>(&other)})
            for (auto &asset : games->find_guid(guid).candidates)
                if (asset.type == "ui" &&
                    std::none_of(wanted.copies.begin(), wanted.copies.end(),
                                 [&](const LocatedAsset &copy) { return copy.version == asset.version; }))
                    wanted.copies.push_back(std::move(asset));
        std::stable_sort(wanted.copies.begin(), wanted.copies.end(),
                         [](const auto &a, const auto &b) { return a.version > b.version; });
        known.emplace(wanted.name, std::move(wanted));
    }
    std::map<std::string, Place> out;
    for (auto entry = places->MemberBegin(); entry != places->MemberEnd(); ++entry)
    {
        const std::string name = entry->name.GetString();
        const auto *names = entry->value.IsObject() ? field(entry->value, "try") : nullptr;
        if (!names || !names->IsArray())
            throw Error(path_text(file.filename()) + " names no RUI for " + name);
        auto &place = out[name];
        if (const auto *compares = field(entry->value, "compare_games"))
            place.compares = compares->IsBool() && compares->GetBool();
        for (const auto &sample : names->GetArray())
        {
            const auto found = known.find(sample.IsString() ? sample.GetString() : "");
            if (found == known.end())
                throw Error(path_text(file.filename()) + " has no sample for a RUI of " + name);
            place.wanted.push_back(found->second);
        }
    }
    return out;
}

/* Why a RUI that was read has nothing to show, or empty: it has no size, its images were not found, or its values hide
   every layer. What went wrong on the way comes with it. */
inline std::string why_empty(const NativeRuiPreview &preview, const std::vector<std::size_t> &drawn)
{
    const bool lost =
        !preview.imageCount && std::any_of(preview.layers.begin(), preview.layers.end(),
                                           [](const auto &layer) { return !layer.missingResources.empty(); });
    std::string out = !preview_ready(preview) ? "it has no size to draw at"
                      : lost                 ? "none of its images were found"
                      : drawn.empty()        ? "its values hide all " + std::to_string(preview.layers.size()) + " layers"
                                             : std::string();
    if (!out.empty())
        for (const auto &cause : {preview.evaluationError, preview.resourceError})
            if (!cause.empty())
                out += ": " + cause.substr(0, cause.find_first_of("\r\n"));
    return out;
}

inline Sample read_sample(const LocatedAsset &asset, const std::string &values, ID3D11Device *device,
                          const std::string &python)
{
    const auto folder = rui_decompile_folder();
    const auto clean = [&] {
        std::error_code ignored;
        fs::remove_all(folder, ignored); // made above for this read alone
    };
    Sample out;
    out.version = asset.version;
    auto &preview = out.preview;
    try
    {
        std::string report;
        const auto control = folder / "control.json";
        if (process({"rui", "decompile", path_text(asset.source.package, false), "--asset", hex64(asset.guid),
                     "--output", path_text(folder, false), "--stage-cache", "off"},
                    python, &report, nullptr) != 0 ||
            !fs::is_regular_file(control))
            throw Error(report.empty() ? "the worker did not write the RUI" : report);
        J project;
        project.Parse(read(control).c_str());
        if (project.HasParseError() || !is_native_rui_project(project))
            throw Error("the worker did not write a valid RUI");
        if (!values.empty())
        {
            J arguments(&project.GetAllocator());
            arguments.Parse(values.c_str());
            project.RemoveMember("preview_arguments");
            project.AddMember("preview_arguments", V(std::move(static_cast<V &>(arguments))), project.GetAllocator());
            write(control, json(project)); // the evaluator reads the file
        }
        RuiPreviewInputs inputs;
        inputs.dummyText = false; // only what the game draws
        if (project.HasMember("image_defaults"))
            for (const auto &[offset, image] : native_rui_preview::indexed_strings(&project["image_defaults"], 65536))
                inputs.arguments.insert_or_assign(offset, image);
        const auto tree = std::make_shared<native_rui_preview::PreviewTree>(nullptr, device, python);
        const auto load = [&] {
            return load_native_rui_preview(project, path_text(control, false), device, nullptr, inputs, python, tree,
                                           preview.pipeline);
        };
        preview = load();
        while (!preview.pendingDirectories.empty())
        {
            for (const auto &directory : preview.pendingDirectories)
                directory.wait();
            preview = load();
        }
        if (!preview.error.empty())
            throw Error(preview.error);
        const bool additive = use_additive_preview(preview);
        for (std::size_t i = 0; i < preview.layers.size(); ++i)
            if (layer_draws(preview.layers[i], additive))
                out.drawn.push_back(i);
        if (const auto failure = why_empty(preview, out.drawn); !failure.empty())
            throw Error(failure);
        out.turn = upright_turn(preview, out.drawn);
        const float c = std::abs(std::cos(out.turn)), s = std::abs(std::sin(out.turn));
        out.canvas = {preview.width * c + preview.height * s, preview.width * s + preview.height * c};
    }
    catch (...)
    {
        clean();
        throw;
    }
    clean();
    return out;
}

// What a place shows: 1 RUI, or its copies from the games compared there.
struct Shown
{
    std::string rui;
    std::vector<Sample> samples;
    std::string failure; // of every RUI tried before it
};

/* The first RUI of the place that can be shown. Where games are compared, 1 that only 1 game can show is kept while no
   other is complete. */
inline Shown read_place(const Place &place, ID3D11Device *device, const std::string &python)
{
    Shown best;
    std::string failures;
    const auto failed = [&](const std::string &what, const std::string &why) {
        failures += (failures.empty() ? "" : "\n") + what + ": " + why;
    };
    const std::size_t complete = place.compares ? 2 : 1;
    for (const auto &wanted : place.wanted)
    {
        if (wanted.copies.empty())
            failed(wanted.name, "no installed game has it");
        else if (wanted.copies.size() < complete)
            failed(wanted.name, "only 1 installed game has it");
        Shown now{wanted.name};
        for (const auto &copy : wanted.copies)
            if (now.samples.size() < complete)
                try
                {
                    now.samples.push_back(read_sample(copy, wanted.arguments, device, python));
                }
                catch (const std::exception &cause)
                {
                    const std::string why = cause.what();
                    failed(wanted.name + " (RUI v" + std::to_string(copy.version) + ")",
                           why.substr(0, why.find_first_of("\r\n")));
                }
        if (now.samples.size() > best.samples.size())
            best = std::move(now);
        if (best.samples.size() == complete)
            break;
    }
    if (best.samples.size() < complete)
        best.failure = failures.empty() ? "start_page.json names no RUI" : failures;
    return best;
}

/* The RUIs of the page as textures, each drawn at the size it is shown. */
class Pictures
{
  public:
    void poll(ID3D11Device *on, const std::string &python)
    {
        device = on;
        if (settled || !device)
            return;
        if (!search.valid() && !looked)
        {
            const auto installed = installed_asset_index(&reason);
            if (!installed)
            {
                settled = !reason.empty();
                return;
            }
            looked = true;
            search = std::async(std::launch::async, [installed] { return find_places(*installed); });
        }
        try
        {
            if (search.valid())
            {
                if (search.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    return;
                for (auto &[name, place] : search.get())
                    waiting.emplace_back(name, std::move(place));
            }
            if (load.valid())
            {
                if (load.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    return;
                auto &shown = places[reading] = load.get();
                if (!shown.failure.empty() && reason.empty())
                    reason = shown.failure;
            }
        }
        catch (const std::exception &cause)
        {
            reason = cause.what();
        }
        if (waiting.empty())
        {
            settled = true;
            return;
        }
        reading = waiting.front().first;
        load = std::async(std::launch::async, [place = std::move(waiting.front().second),
                                               device = Microsoft::WRL::ComPtr<ID3D11Device>(device), python] {
            return read_place(place, device.Get(), python);
        });
        waiting.pop_front();
    }
    bool loading() const
    {
        return !settled;
    }
    // What the page says while a place has no picture, or empty.
    std::string note() const
    {
        const bool any = std::any_of(places.begin(), places.end(),
                                     [](const auto &place) { return !place.second.samples.empty(); });
        return loading()        ? (any ? std::string() : std::string("Reading RUIs from the installed games"))
               : reason.empty() ? std::string()
                                : "No picture: " + reason.substr(0, reason.find_first_of("\r\n"));
    }
    const std::vector<Sample> &copies(const char *place) const
    {
        static const std::vector<Sample> none;
        const auto found = places.find(place);
        return found == places.end() ? none : found->second.samples;
    }
    // Width to height of the RUI at this place.
    float aspect(const char *place) const
    {
        const auto &samples = copies(place);
        return samples.empty() ? 1.f : samples.front().canvas.x / samples.front().canvas.y;
    }
    // Sheets the RUI is taken apart into, from the back to the front.
    int sheets(const char *place, int most) const
    {
        const auto &samples = copies(place);
        return samples.empty() ? 0 : std::min(most, int(samples.front().drawn.size()));
    }
    // The RUI of a place, or 1 of its sheets, within a box of this size.
    ImTextureID get(const char *place, ImVec2 box, int sheet = 0, int sheetCount = 1, std::size_t copy = 0)
    {
        const auto found = places.find(place);
        if (found == places.end() || copy >= found->second.samples.size())
            return {};
        auto &sample = found->second.samples[copy];
        const ImVec2 whole = sample.canvas;
        const float k = std::min(box.x / whole.x, box.y / whole.y);
        const ImVec2 size{std::max(1.f, std::ceil(box.x)), std::max(1.f, std::ceil(box.y))};
        auto &entry = made[{place, sheet, copy}];
        const bool resizing = ImGui::IsMouseDown(ImGuiMouseButton_Left) && entry.stage.view;
        if ((entry.size.x != size.x || entry.size.y != size.y) && !resizing && device)
        {
            entry.size = size;
            try
            {
                if (!presenter)
                    presenter = std::make_unique<native_rui_preview::StagePresenter>(device);
                native_rui_preview::StageTarget target;
                target.resize(device, unsigned(size.x), unsigned(size.y));
                ImDrawList list(ImGui::GetDrawListSharedData());
                list._ResetForNewFrame();
                list.PushTexture(ImGui::GetIO().Fonts->TexRef);
                list.PushClipRect({0, 0}, size);
                paint(sample, list, {(size.x - whole.x * k) * .5f, (size.y - whole.y * k) * .5f}, k, sheet, sheetCount,
                      [&] {
                          list.PopClipRect();
                          list.PopTexture();
                          target.render(device, list, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f});
                      });
                entry.stage = std::move(target);
            }
            catch (const std::exception &cause)
            {
                entry.stage = {};
                if (reason.empty())
                    reason = found->second.rui + ": it could not be drawn: " + cause.what();
            }
        }
        return reinterpret_cast<ImTextureID>(entry.stage.view.Get());
    }
    // Draws what `get` returned, in any shape.
    template <class Draw> void present(const Draw &draw) const
    {
        presenter->begin(*dl());
        draw();
        native_rui_preview::CompositePipeline::end(*dl());
    }
    // Draws it into an upright box.
    void show(const char *place, ImVec2 a, ImVec2 b, std::size_t copy = 0)
    {
        if (const auto picture = get(place, {b.x - a.x, b.y - a.y}, 0, 1, copy))
            present([&] { dl()->AddImage(picture, a, b); });
    }
    // Named numbers of the RUI and what they are now.
    std::vector<std::pair<std::string, std::string>> values(const char *place, std::size_t most) const
    {
        std::vector<std::pair<std::string, std::string>> out;
        if (const auto &samples = copies(place); !samples.empty())
            for (const auto &[name, number] : samples.front().preview.namedNumbers)
            {
                if (out.size() == most)
                    break;
                char value[32]{};
                if (const auto *whole = std::get_if<int>(&number))
                    std::snprintf(value, sizeof value, "%d", *whole);
                else if (const auto *real = std::get_if<float>(&number))
                    std::snprintf(value, sizeof value, "%.2f", *real);
                else
                    continue;
                out.emplace_back(name, value);
            }
        return out;
    }

  private:
    // `render` runs while the layers of the sheet are in place.
    template <typename Render>
    static void paint(Sample &sample, ImDrawList &list, ImVec2 origin, float k, int sheet, int sheetCount,
                      const Render &render)
    {
        auto &preview = sample.preview;
        const auto &drawn = sample.drawn;
        const bool additive = use_additive_preview(preview);
        auto all = std::move(preview.layers);
        preview.layers.clear();
        const auto first = drawn.size() * std::size_t(sheet) / std::size_t(sheetCount),
                   last = drawn.size() * std::size_t(sheet + 1) / std::size_t(sheetCount);
        for (auto i = first; i < last; ++i)
            preview.layers.push_back(all[drawn[i]]);
        const auto restore = [&] { preview.layers = std::move(all); };
        try
        {
            const auto flat = rui_stage_projection(nullptr);
            const ImVec2 centre{origin.x + sample.canvas.x * k * .5f, origin.y + sample.canvas.y * k * .5f};
            const int start = list.VtxBuffer.Size;
            native_rui_preview::paint_layers(
                preview, &list, {centre.x - preview.width * k * .5f, centre.y - preview.height * k * .5f}, k, {},
                additive, &flat, preview.width * k, preview.height * k);
            const float c = std::cos(sample.turn), s = std::sin(sample.turn);
            for (int i = start; i < list.VtxBuffer.Size; ++i)
            {
                auto &at = list.VtxBuffer[i].pos;
                const float x = at.x - centre.x, y = at.y - centre.y;
                at = {centre.x + x * c - y * s, centre.y + x * s + y * c};
            }
            render();
        }
        catch (...)
        {
            restore();
            throw;
        }
        restore();
    }

    struct Made
    {
        ImVec2 size{};
        native_rui_preview::StageTarget stage;
    };
    std::unique_ptr<native_rui_preview::StagePresenter> presenter;
    ID3D11Device *device = nullptr;
    std::future<std::map<std::string, Place>> search;
    std::deque<std::pair<std::string, Place>> waiting; // places still to read, by name
    std::string reading;                               // the place that `load` reads
    std::future<Shown> load;
    std::map<std::string, Shown> places;
    std::map<std::tuple<std::string, int, std::size_t>, Made> made;
    std::string reason; // the first failure
    bool looked = false, settled = false;
};

inline void quad(ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 color)
{
    const float turn = (c.x - a.x) * (d.y - b.y) - (c.y - a.y) * (d.x - b.x); // ImGui smooths clockwise shapes
    turn < 0 ? dl()->AddQuadFilled(d, c, b, a, color) : dl()->AddQuadFilled(a, b, c, d, color);
}
inline void dashes(ImVec2 a, ImVec2 b, float on, float off, ImU32 color, float wide)
{
    const float length = std::hypot(b.x - a.x, b.y - a.y);
    for (float t = 0; t < length; t += on + off)
        dl()->AddLine(ImLerp(a, b, t / length), ImLerp(a, b, std::min(1.f, (t + on) / length)), color, wide);
}
/* Direction to the right of something turned by this many degrees. */
inline Point turned(float degrees)
{
    const float r = degrees * IM_PI / 180;
    return {std::cos(r), 0, -std::sin(r)};
}
inline Point plus(Point a, Point b, float k = 1)
{
    return {a[0] + b[0] * k, a[1] + b[1] * k, a[2] + b[2] * k};
}

class Camera
{
  public:
    Camera(ImVec2 a, ImVec2 b)
        : middle{(a.x + b.x) * .5f, (a.y + b.y) * .5f}, unit(std::min((b.x - a.x) / 1208, (b.y - a.y) / 377))
    {
    }
    ImVec2 operator()(Point p) const
    {
        const float y = p[1] - eye[1], z = p[2] - eye[2], c = std::cos(pitch), n = std::sin(pitch),
                    depth = std::max(.05f, z * c - y * n), k = 640 * unit / depth;
        return {middle.x + (p[0] - eye[0]) * k, middle.y - (y * c + z * n) * k};
    }
    float horizon() const
    {
        return middle.y - std::tan(pitch) * 640 * unit;
    }
    static constexpr Point eye{0, 1.7f, -6};
    static constexpr float pitch = 2 * IM_PI / 180;
    const ImVec2 middle;
    const float unit; // screen pixels to a pixel of the layout
};

/* A plane or a piece of a sphere in the scene, with the shape the game gives it. */
class Surface
{
  public:
    Surface(const Camera &camera, Point origin, Point right, Point down, float radius = 0, float across = 0,
            float along = 0)
        : camera(camera),
          shape{game(origin), game(right), game(down), radius > 0, false, false, across, along, radius, 0}
    {
    }
    ImVec2 operator()(float u, float v) const
    {
        const auto p = shape.point(u, v);
        const Point at{p[0] + shape.origin[0], p[1] + shape.origin[1], p[2] + shape.origin[2]};
        return camera({-at[1], at[2], at[0]});
    }
    void line(float u0, float v0, float u1, float v1, ImU32 color, float wide) const
    {
        for (int i = 0; i <= kPieces; ++i)
            dl()->PathLineTo((*this)(std::lerp(u0, u1, float(i) / kPieces), std::lerp(v0, v1, float(i) / kPieces)));
        dl()->PathStroke(color, 0, wide);
    }
    void mesh(int columns, int rows, ImU32 color, float wide) const
    {
        for (int i = 0; i <= columns; ++i)
            line(float(i) / float(columns), 0, float(i) / float(columns), 1, color, wide);
        for (int i = 0; i <= rows; ++i)
            line(0, float(i) / float(rows), 1, float(i) / float(rows), color, wide);
    }
    void draw(const Pictures &pictures, ImTextureID picture, int columns, int rows) const
    {
        const float s = sc();
        const ImVec2 corners[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        Points rim;
        for (int side = 0; side < 4; ++side)
            for (int i = 0; i < kPieces; ++i)
            {
                const ImVec2 uv = ImLerp(corners[side], corners[(side + 1) % 4], float(i) / kPieces);
                rim.push_back((*this)(uv.x, uv.y));
            }
        dl()->AddConcavePolyFilled(rim.data(), int(rim.size()), rgb(0x0c1f27, 0xd8));
        mesh(columns, rows, rgb(0x7ad3e6, 0x66), 1.2f * s);
        if (picture)
            pictures.present([&] {
                for (int y = 0; y < kPieces; ++y)
                    for (int x = 0; x < kPieces; ++x)
                    {
                        const float u0 = float(x) / kPieces, u1 = float(x + 1) / kPieces, v0 = float(y) / kPieces,
                                    v1 = float(y + 1) / kPieces;
                        dl()->AddImageQuad(picture, (*this)(u0, v0), (*this)(u1, v0), (*this)(u1, v1), (*this)(u0, v1),
                                           {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1});
                    }
            });
        dl()->AddPolyline(rim.data(), int(rim.size()), rgb(0xd6f6fc), ImDrawFlags_Closed, 2.5f * s);
    }

  private:
    static constexpr int kPieces = 36; // straight pieces along an edge
    static Point game(Point p) // x forward, y left, z up
    {
        return {p[2], -p[0], p[1]};
    }
    const Camera &camera;
    Projection shape;
};

inline void crate(const Camera &camera, Point at, float yaw, float wide, float high)
{
    const float s = sc();
    const Point right = turned(yaw), ahead{-right[2], 0, right[0]};
    const auto corner = [&](int i, float y, float grow = 1) {
        const float x = (i == 1 || i == 2 ? .5f : -.5f) * wide * grow, z = (i >= 2 ? .5f : -.5f) * wide * grow;
        return plus(plus(plus(at, right, x), ahead, z), {0, y, 0});
    };
    const auto wall = [&](int a, int b, float low, float top, ImU32 color) {
        quad(camera(corner(a, top)), camera(corner(b, top)), camera(corner(b, low)), camera(corner(a, low)), color);
    };
    const auto edge = [&](Point a, Point b) { dl()->AddLine(camera(a), camera(b), kInk, 1.5f * s); };
    quad(camera(corner(0, 0, 1.15f)), camera(corner(1, 0, 1.15f)), camera(corner(2, 0, 1.15f)),
         camera(corner(3, 0, 1.15f)), rgb(0x0b161a, 0x88));
    const ImU32 colors[] = {rgb(0xd3cdbd), rgb(0xa39e90), rgb(0x8f8a7d), rgb(0xb7b2a3)};
    const Point outward[] = {{-ahead[0], 0, -ahead[2]}, right, ahead, {-right[0], 0, -right[2]}};
    for (int i = 0; i < 4; ++i)
    {
        const Point face = plus(at, outward[i], wide * .5f);
        if ((camera.eye[0] - face[0]) * outward[i][0] + (camera.eye[2] - face[2]) * outward[i][2] <= 0)
            continue; // turned away
        const int next = (i + 1) % 4;
        wall(i, next, 0, high, colors[i]);
        wall(i, next, .82f * high, .9f * high, rgb(0xff8a2a));
        edge(corner(i, 0), corner(next, 0));
        edge(corner(i, 0), corner(i, high));
        edge(corner(next, 0), corner(next, high));
    }
    if (camera.eye[1] > at[1] + high)
        quad(camera(corner(0, high)), camera(corner(1, high)), camera(corner(2, high)), camera(corner(3, high)),
             rgb(0xf1ede1));
    for (int i = 0; i < 4; ++i)
        edge(corner(i, high), corner((i + 1) % 4, high));
}

/* A bone plate that names a way to draw a RUI. */
inline bool place_label(const char *title, const std::string &note, ImVec2 low, bool fromRight, bool enabled)
{
    const float s = sc();
    const auto strong = type(Face::Saira, 20), fine = type(Face::Body, 16);
    const float w = std::max(width(strong, title), width(fine, note)) + 40 * s, h = 54 * s;
    const ImVec2 a{fromRight ? low.x - w : low.x, low.y - h}, b{a.x + w, low.y};
    const bool hit = area(title, a, b, enabled);
    const auto shape = plate_shape(a, b, 12 * s);
    ImGui::IsItemHovered() ? fill(shape, kWhite) : bone(shape, a, b);
    tip("Choose a game RUI and set where it is drawn.");
    fill(a, {a.x + 8 * s, b.y}, kCyan);
    text(strong, at(a, 14, 4), 24 * s, kInk, title);
    text(fine, at(a, 14, 28), 20 * s, rgb(0x3f4244), note);
    return hit;
}

inline Choice scene(ImVec2 a, ImVec2 b, Pictures &pictures, bool enabled)
{
    const float s = sc();
    Choice choice = Choice::None;
    dl()->PushClipRect(a, b, true);
    const Camera camera(a, b);
    const float hz = camera.horizon();
    gradient(plate_shape(a, {b.x, hz}, 0), a, {b.x, hz}, 180, {{0, 0x2b4d59}, {1, 0x6fa3b0}});
    gradient(plate_shape({a.x, hz}, b, 0), {a.x, hz}, b, 180, {{0, 0x4b7480}, {.5f, 0x2a4752}, {1, 0x1f3640}});
    const float first = camera.eye[2] + .9f, last = 40;
    const auto ground = [&](int i, Point from, Point to) {
        dl()->AddLine(camera(from), camera(to), rgb(0xcdeef5, i % 4 ? 0x22 : 0x55), s);
    };
    for (int x = -24; x <= 24; ++x)
        ground(x, {float(x), 0, first}, {float(x), 0, last});
    for (int z = int(std::ceil(first)); z <= int(last); ++z)
        ground(z, {-last, 0, float(z)}, {last, 0, float(z)});
    crate(camera, {1.5f, 0, 1.2f}, -20, .9f, .7f);

    // The part of a square that the RUI of a place fills.
    const auto part = [&](const char *place) {
        const float aspect = pictures.aspect(place);
        return ImVec2{std::min(1.f, aspect), std::min(1.f, 1 / aspect)};
    };
    const auto link = [&](ImVec2 from, Point to) {
        const ImVec2 end = camera(to);
        dashes(from, end, 9 * s, 6 * s, kGold, 3 * s);
        for (const ImVec2 p : {from, end})
        {
            dl()->AddCircleFilled(p, 6 * s, kGold);
            dl()->AddCircle(p, 6 * s, kInk, 0, 2 * s);
        }
    };
    {
        constexpr float size = 2.7f;
        const auto [across, down] = part("plane");
        const Point right = turned(-24);
        const Point origin = plus(plus({-1.6f, 3.15f, .5f}, right, size * (1 - across) * .5f),
                                  {0, -size * (1 - down) * .5f, 0});
        const Surface plane(camera, origin, {right[0] * size * across, 0, right[2] * size * across},
                            {0, -size * down, 0});
        plane.draw(pictures, pictures.get("plane", {290 * across * camera.unit, 290 * down * camera.unit}), 6, 6);
        link(plane(1, .85f), {1.4f, .7f, 1.2f});
    }
    {
        constexpr float radius = 1.5f, step = 10;
        const auto [across, down] = part("sphere");
        const float wide = 120 * across, high = 90 * down;
        const Point origin{4.1f, 1.65f, 1.5f}, right = turned(20), below{0, -1, 0};
        Surface(camera, origin, right, below, radius, 360, 180).mesh(24, 12, rgb(0xe2f8fc, 0x2e), s);
        const Surface piece(camera, origin, right, below, radius, wide, high);
        piece.draw(pictures, pictures.get("sphere", {320 * across * camera.unit, 320 * down * camera.unit}),
                   int(std::ceil(wide / step)), int(std::ceil(high / step)));
        link(piece(0, .85f), {1.6f, .7f, 1.2f});
    }
    {
        const float k = camera.unit;
        const ImVec2 low{a.x + 120 * k, a.y + 10 * k}, high{low.x + 160 * k, low.y + 160 * k};
        dl()->AddCircleFilled({low.x + 80 * k, low.y + 80 * k}, 77.5f * k, rgb(0x0c1f27, 0xd8));
        pictures.show("screen", low, high);
    }
    const float base = b.y - 12 * s;
    const bool onScreen = place_label("Screen", "HUD, cockpit and viewmodel", {a.x + 16 * s, base}, false, enabled);
    const bool onPlane = place_label("World plane", "Any size and angle",
                                     {camera.middle.x - 160 * camera.unit, base}, false, enabled);
    const bool onSphere =
        place_label("World sphere", "Radius, arcs and subdivision", {b.x - 12 * s, base}, true, enabled);
    if (onScreen || onPlane || onSphere)
        choice = Choice::PlaceGame;
    const auto fine = type(Face::Body, 16);
    const std::string tag = "Attached to an entity";
    const ImVec2 corner{camera.middle.x + 56 * camera.unit, base - 28 * s};
    fill(corner, {corner.x + width(fine, tag) + 20 * s, base}, rgb(0x1b1c20));
    text(fine, at(corner, 10, 0), 28 * s, kWhite, tag);
    if (const auto note = pictures.note(); !note.empty())
    {
        const auto face = type(Face::Body, 19);
        const float w = std::min(width(face, note) + 28 * s, b.x - a.x - 24 * s);
        const ImVec2 p{(a.x + b.x - w) * .5f, a.y + 12 * s}, q{p.x + w, p.y + 38 * s};
        fill(p, q, rgb(0x1b1c20));
        text_within(face, {p.x + 14 * s, p.y}, q.y - p.y, q.x - 14 * s, kWhite, note);
    }
    dl()->PopClipRect();
    dl()->AddRect(a, b, kFrame, 0, 0, 2 * s);
    return choice;
}

/* The 3 ways to begin, on a bone sheet in front of glass ones. */
inline Choice stack(ImVec2 o, bool enabled)
{
    const float s = sc();
    Choice choice = Choice::None;
    const auto nut = [&](ImVec2 p, ImU32 inner) {
        dl()->AddCircleFilled(p, 8 * s, kInk);
        dl()->AddCircleFilled(p, 3 * s, inner);
    };
    const auto dropped = [&](ImVec2 a, ImVec2 b) {
        for (const float e : {5.f, 3.f, 1.f})
            fill(at(a, -e, 6 - e), at(b, e, 6 + e), IM_COL32(0, 0, 0, 30));
    };
    const char *sheets[] = {"Shape", "Image", "Text"};
    for (int i = 0; i < 3; ++i)
    {
        const ImVec2 a = at(o, 108 - 36 * float(i), 36 * float(i)), b = at(a, 516, 296);
        dropped(a, b);
        glass(a, b);
        nut(at(a, 16, 16), rgb(0xd9d4c5));
        nut({b.x - 16 * s, a.y + 16 * s}, rgb(0xd9d4c5));
        text(type(Face::Saira, 17), at(a, 44, 0), 34 * s, kCyanInk, sheets[i]);
    }
    const ImVec2 a = at(o, 0, 108), b = at(a, 516, 296);
    dropped(a, b);
    bone(front_shape(a, b, 20 * s), a, b);
    fill(a, {b.x, a.y + 36 * s}, kInk);
    for (const float x : {a.x + 18 * s, b.x - 18 * s})
        dl()->AddCircleFilled({x, a.y + 18 * s}, 3 * s, rgb(0xd9d4c5));
    int mark = 0;
    for (float x = 44; x <= 472; x += 10.675f, ++mark)
        fill(at(a, x, mark % 10 ? 30.f : 24.f), at(a, x + 1.5f, 36), rgb(0x8d8b84));

    struct Way
    {
        const char *label;
        ui::Icon icon;
        Choice choice;
        float top, height;
        const char *help;
    };
    const Way ways[] = {
        {"New widget", ui::Icon::Plus, Choice::NewWidget, 36, 92, "Start an empty widget."},
        {"Open widget", ui::Icon::Folder, Choice::OpenWidget, 128, 84, "Open a widget or a decompiled game RUI."},
        {"Open one from the game", ui::Icon::Cube, Choice::BrowseGame, 212, 84, "Choose a RUI from a game package."}};
    for (const auto &way : ways)
    {
        const bool main = way.choice == Choice::NewWidget;
        const ImVec2 p = at(a, 0, way.top), q{b.x, p.y + way.height * s};
        if (area(way.label, p, q, enabled))
            choice = way.choice;
        const bool over = ImGui::IsItemHovered();
        tip(way.help);
        if (main)
            fill(p, q, over ? kCyanHover : kCyan);
        else
        {
            if (over)
                fill(front_shape(p, q, q.y >= b.y - s ? 20 * s : 0), rgb(0x1d1e20, 0x18));
            fill(p, {q.x, p.y + 2 * s}, kInk);
        }
        const ImU32 ink = ui::with_alpha(main ? kCyanInk : kInk, enabled ? 1.f : .5f);
        ui::draw_icon(dl(), way.icon, {p.x + 42 * s, (p.y + q.y) * .5f}, 28 * s, ink);
        text(type(Face::Saira, main ? 28.f : 23.f), {p.x + 76 * s, p.y}, q.y - p.y, ink, way.label);
    }
    return choice;
}

/* A drawing 306 x 144 fitted in a box. */
struct Drawing
{
    ImVec2 o;
    float k;
    Drawing(ImVec2 a, ImVec2 b) : k(std::min((b.x - a.x) / 306, (b.y - a.y) / 144))
    {
        o = {(a.x + b.x - 306 * k) * .5f, (a.y + b.y - 144 * k) * .5f};
    }
    ImVec2 operator()(float x, float y) const
    {
        return {o.x + x * k, o.y + y * k};
    }
    void box(float x, float y, float w, float h, ImU32 color) const
    {
        fill((*this)(x, y), (*this)(x + w, y + h), color);
    }
    void frame(float x, float y, float w, float h, ImU32 color, float wide) const
    {
        dl()->AddRect((*this)(x, y), (*this)(x + w, y + h), color, 0, 0, wide * k);
    }
    Type face(Face f, float px) const
    {
        return type(f, px * k / sc());
    }
    void words(Face f, float px, float x, float y, float line, ImU32 color, const std::string &label) const
    {
        text(face(f, px), (*this)(x, y), line * k, color, label);
    }
};

inline void draw_browse(const Drawing &d, Pictures &pictures)
{
    constexpr int places = 4;
    const int count = pictures.sheets("layers", places);
    const float slope = std::tan(-20 * IM_PI / 180);
    for (int i = 0; i < places; ++i)
    {
        const auto p = [&](float x, float y) {
            return d(26 + 62 * float(i) + .72f * x, 47 + .86f * y + slope * .72f * x);
        };
        const Points sheet{p(0, 0), p(100, 0), p(100, 112), p(0, 112)};
        fill(sheet, rgb(0x10262c, 0xe0));
        if (i < count)
            if (const auto picture = pictures.get("layers", {96 * d.k, 96 * d.k}, i, count))
                pictures.present([&] { dl()->AddImageQuad(picture, p(2, 8), p(98, 8), p(98, 104), p(2, 104)); });
        dl()->AddPolyline(sheet.data(), int(sheet.size()), rgb(0xd6f6fc), ImDrawFlags_Closed, 2 * d.k);
    }
}
/* 3 named parts of a feature, each with its icon. */
inline void draw_parts(const Drawing &d, const std::array<std::pair<const char *, ui::Icon>, 3> &parts)
{
    float x = 14;
    for (const auto &[label, icon] : parts)
    {
        d.box(x, 22, 88, 100, rgb(0xe6e1d3));
        d.box(x, 22, 88, 6, kCyan);
        ui::draw_icon(dl(), icon, d(x + 44, 63), 44 * d.k, kInk);
        const auto name = d.face(Face::Semi, 16);
        text(name, {d(x + 44, 0).x - width(name, label) * .5f, d(0, 92).y}, 26 * d.k, kInk, label);
        x += 95;
    }
}
inline void draw_make(const Drawing &d, Pictures &)
{
    draw_parts(d, {{{"Shape", ui::Icon::Grid}, {"Image", ui::Icon::Image}, {"Text", ui::Icon::Edit}}});
}
inline void draw_animate(const Drawing &d, Pictures &)
{
    draw_parts(d, {{{"Keyframes", ui::Icon::Sequence}, {"Curves", ui::Icon::Wave}, {"Expressions", ui::Icon::Code}}});
}
inline void draw_watch(const Drawing &d, Pictures &pictures)
{
    d.box(14, 12, 122, 122, kDeep);
    d.frame(14, 12, 122, 122, kWhite, 3);
    pictures.show("watch", d(19, 17), d(131, 129));
    float y = 12;
    for (const auto &[name, value] : pictures.values("watch", 4))
    {
        d.box(146, y, 146, 28, rgb(0xe6e1d3));
        d.box(246, y, 46, 28, kInk);
        text_within(d.face(Face::Semi, 14.5f), d(152, y), 28 * d.k, d(244, 0).x, kInk, name);
        const auto number = d.face(Face::Saira, 16);
        text(number, {std::max(d(248, 0).x, d(269, 0).x - width(number, value) * .5f), d(0, y).y}, 28 * d.k, kCyanHover,
             value);
        y += 31;
    }
}
inline void draw_port(const Drawing &d, Pictures &pictures)
{
    const auto &copies = pictures.copies("port");
    const auto card = [&](float x, const char *game, bool retail, ImU32 color) {
        d.box(x, 12, 116, 120, kDeep);
        d.box(x, 12, 116, 26, color);
        d.words(Face::Saira, 17, x + 8, 12, 26, kInk, game);
        for (std::size_t i = 0; i < copies.size(); ++i)
            if ((copies[i].version == 30) == retail) // the RUI version of TF|2, as in is_native_rui_project
            {
                const auto right = d.face(Face::Saira, 17);
                const auto version = "v" + std::to_string(copies[i].version);
                text(right, {d(x + 108, 0).x - width(right, version), d(0, 12).y}, 26 * d.k, kInk, version);
                pictures.show("port", d(x + 13, 40), d(x + 103, 130), i);
                return;
            }
        ui::draw_icon(dl(), ui::Icon::NativeRui, d(x + 58, 85), 44 * d.k, kWhite);
    };
    card(14, "TF|2", true, rgb(0xff8a2a));
    card(176, "Apex", false, kCyan);
    d.box(137, 72, 17, 12, kWhite);
    fill(Points{d(153, 60), d(169, 78), d(153, 96)}, kWhite);
}
inline void draw_script(const Drawing &d, Pictures &)
{
    draw_parts(d, {{{"Decompile", ui::Icon::Download}, {"Recompile", ui::Icon::Upload}, {"Validate", ui::Icon::Check}}});
}

/* What ReInterface does, on a strip with tick marks. */
inline Choice reel(ImVec2 a, ImVec2 b, Pictures &pictures, bool enabled)
{
    const float s = sc();
    Choice choice = Choice::None;
    bone(plate_shape(a, b, 0), a, b);
    fill(a, {b.x, a.y + 2 * s}, kFrame);
    int mark = 0;
    for (float x = a.x + 12 * s; x < b.x - 12 * s; x += 10.6f * s, ++mark)
    {
        const float h = (mark % 10 ? 10 : 16) * s;
        fill({x, a.y + 18 * s}, {x + 2 * s, a.y + 18 * s + h}, rgb(0x3a4044));
        fill({x, b.y - 18 * s - h}, {x + 2 * s, b.y - 18 * s}, rgb(0x3a4044));
    }
    struct Card
    {
        const char *title, *body;
        Choice choice;
        void (*picture)(const Drawing &, Pictures &);
    };
    const Card cards[] = {
        {"Open any game RUI", "Browse, decompile, edit and recompile RUI from TF|2 and Apex Season 3.",
         Choice::BrowseGame, draw_browse},
        {"Make your own", "Stack shapes, text and images, and feed them named live values.", Choice::NewWidget,
         draw_make},
        {"Animate it", "Presets, keyframes, curves and expressions move, spin, fade and recolor.", Choice::NewWidget,
         draw_animate},
        {"Watch it live", "Read values from running Apex, and pull the layers apart in 3D.", Choice::WatchGame,
         draw_watch},
        {"Port TF|2 to Apex", "Convert the layout, bring missing images and bridge its callback.", Choice::Tools,
         draw_port},
        {"Script and batch", "Compile C++ callbacks, export scripts, and rebuild whole packages.", Choice::Tools,
         draw_script}};
    const float gap = 12 * s, count = float(std::size(cards)), w = (b.x - a.x - gap * (count + 1)) / count;
    float x = a.x + gap;
    for (const auto &card : cards)
    {
        const ImVec2 p{x, a.y + 42 * s}, q{x + w, p.y + 264 * s};
        const float strip = p.y + 144 * s;
        if (area(card.title, p, q, enabled))
            choice = card.choice;
        const bool over = ImGui::IsItemHovered();
        steel(p, {q.x, strip});
        card.picture(Drawing(p, {q.x, strip}), pictures);
        fill({p.x, strip}, q, rgb(0x1b1c20));
        fill(plate_shape({p.x, strip}, {q.x, strip + 40 * s}, 14 * s), over ? kCyanHover : kCyan);
        text_within(type(Face::Saira, 21), {p.x + 14 * s, strip}, 40 * s, q.x - 14 * s, kCyanInk, card.title);
        const auto body = type(Face::Body, 17);
        float y = strip + 47 * s;
        for (const auto &line : wrap(body, card.body, w - 24 * s))
        {
            text(body, {p.x + 14 * s, y}, 23 * s, rgb(0xf3f4f4), line);
            y += 23 * s;
        }
        x += w + gap;
    }
    return choice;
}

/* Fills the window it is called in. The layout is 1920 x 864; it shrinks to fit until its text would be too small to
   read, then it scrolls. */
inline Choice page(Pictures &pictures, bool enabled)
{
    const ImVec2 o = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
    const TextScale fit(std::clamp(std::min(room.x / (1920 * sc()), room.y / (864 * sc())), .7f, 1.f));
    const float s = sc();
    const ImVec2 end{o.x + std::floor(std::max(room.x, 1920 * s)), o.y + std::floor(std::max(room.y, 864 * s))};
    const float split = end.y - 348 * s;
    steel(o, {end.x, split});
    const float spare = std::max(0.f, split - o.y - 516 * s);
    Choice choice = stack({o.x + 32 * s, o.y + 56 * s + spare * .5f}, enabled);
    const float left = o.x + 700 * s, right = end.x - 12 * s;
    ui::draw_module_icon(dl(), ui::Module::ReInterface, {left + 40 * s, o.y + 56 * s}, 80 * s, kCyan);
    text_within(type(Face::Saira, 38), {left + 96 * s, o.y + 14 * s}, 44 * s, right, kWhite,
                "Build interfaces on screen and in the 3D world");
    const auto body = type(Face::Body, 19);
    text_within(body, {left + 96 * s, o.y + 60 * s}, 26 * s, right, rgb(0xf3f4f4),
                "Lay an interface flat on the screen, or put it in the world on a plane or a sphere and attach it to "
                "an entity.");
    text_within(body, {left + 96 * s, o.y + 86 * s}, 26 * s, right, rgb(0xf3f4f4),
                "Make a new one, or open any RUI from TF|2 or Apex Season 3, edit its layout, images, values and "
                "motion, and build it back.");
    if (const auto placed = scene({left, o.y + 124 * s}, {right, split - 12 * s}, pictures, enabled);
        placed != Choice::None)
        choice = placed;
    if (const auto picked = reel({o.x, split}, end, pictures, enabled); picked != Choice::None)
        choice = picked;
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({end.x - o.x, end.y - o.y});
    return choice;
}
} // namespace rui_start
