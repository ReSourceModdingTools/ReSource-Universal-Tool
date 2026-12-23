namespace native_rui_preview
{

// The v39 render handlers share a transform selector at byte 2. They
// differ in how they index style descriptors and read runtime resources.
struct JobFormat
{
    const char *label;
    unsigned size;
    unsigned styleOffset;
};
constexpr std::array<JobFormat, 6> jobFormats{{{"Text", 22, 6},
                                               {"Image", 46, 44},
                                               {"Ellipse", 28, 26},
                                               {"Movie", 28, 26},
                                               {"Camera view", 46, 44},
                                               {"Nested layout", 12, 10}}};
constexpr unsigned opacitySelector = 8;
constexpr std::array<JobFormat, 3> retailJobFormats{{{"Text", 18, 4}, {"Image", 42, 40}, {"Ellipse", 26, 24}}};
const JobFormat &job_format(const Layout &layout, unsigned type)
{
    if (layout.retail && type < retailJobFormats.size())
        return retailJobFormats[type];
    if (!layout.retail && type < jobFormats.size())
        return jobFormats[type];
    throw Error("Unknown render job for this RUI version");
}

// Byte offsets of an image job's words (camera, ellipse, movie;
// S3 and TF|2 engine). 0 means the job has no such word.
struct ImageWords
{
    unsigned image, mask, clipFrame, range, region, pivot, rotation, translate, scale, canvasMask, flags;
};
ImageWords image_words(const Layout &layout, unsigned type)
{
    if (layout.retail)
        return type == 1 ? ImageWords{4, 6, 0, 8, 16, 24, 28, 30, 34, 0, 38} : ImageWords{4, 0, 0, 6, 14, 0, 0, 0, 0, 0, 22};
    if (type == 1)
        return {6, 8, 4, 10, 18, 26, 30, 32, 36, 40, 42};
    if (type == 4)
        return {6, 8, 4, 10, 18, 26, 38, 30, 34, 40, 42};
    return {6, 0, 4, 8, 16, 0, 0, 0, 0, 0, 24};
}

// Job flag word, shared by both engines. The bits 256 to 2048 switch off antialiasing of the left, right, top and
// bottom edge.
namespace image_flags
{
constexpr unsigned imageOpaque = 4, maskOpaque = 8, repeatImage = 16, edges = 256;
}

// One style record as the engine resolves it for its pixel shader.
struct LayerStyle
{
    std::array<std::array<float, 4>, 3> colors{{{1.f, 1.f, 1.f, 1.f}, {0.f, 0.f, 0.f, 0.f}, {1.f, 1.f, 1.f, 1.f}}};
    std::array<float, 12> matrix{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f};
    std::array<float, 4> tint{1.f, 1.f, 1.f, 1.f};
    // Output alpha factor (1 composites over what is below, 0 adds light), and whether the texture is premultiplied.
    float blend = 1.f, premultiplied = 0.f;
    // Ellipse: colour scale outside the arc, arc start and end in radians, radii, inner radius, edge sharpness.
    std::array<float, 7> shape{1.f, 0.f, 2.f * std::numbers::pi_v<float>, 1.f, 1.f, 0.f,
                               1.f / std::numeric_limits<float>::min()};
};

// x' = x.x * u + x.y * v + x.z and the same for y'.
struct Affine
{
    std::array<float, 3> x{1.f, 0.f, 0.f}, y{0.f, 1.f, 0.f};

    ImVec2 at(float u, float v) const { return {x[0] * u + x[1] * v + x[2], y[0] * u + y[1] * v + y[2]}; }
    static Affine box(float minX, float minY, float maxX, float maxY)
    {
        return {{maxX - minX, 0.f, minX}, {0.f, maxY - minY, minY}};
    }
    static Affine of(const Frame &frame)
    {
        return {{frame.x.x, frame.y.x, frame.origin.x}, {frame.x.y, frame.y.y, frame.origin.y}};
    }
    // Applies `first`, then this.
    Affine after(const Affine &first) const
    {
        const auto row = [&](const std::array<float, 3> &r) {
            return std::array<float, 3>{r[0] * first.x[0] + r[1] * first.y[0], r[0] * first.x[1] + r[1] * first.y[1],
                                        r[0] * first.x[2] + r[1] * first.y[2] + r[2]};
        };
        return {row(x), row(y)};
    }
    std::optional<Affine> inverse() const
    {
        const float determinant = x[0] * y[1] - x[1] * y[0];
        if (!std::isfinite(determinant) || determinant == 0.f)
            return std::nullopt;
        const float a = y[1] / determinant, b = -x[1] / determinant, c = -y[0] / determinant, d = x[0] / determinant;
        return Affine{{a, b, -(a * x[2] + b * y[2])}, {c, d, -(c * x[2] + d * y[2])}};
    }
};

// Where an image job draws and what it samples. Everything is relative to the job's own frame, so a nested
// widget can be placed without touching it.
struct ImagePlacement
{
    std::array<float, 4> range{0.f, 0.f, 1.f, 1.f}; // drawn part of the frame: min x, y, max x, y
    Affine image;                                   // frame position to image uv
    Affine second;                                  // frame position to mask uv, edge position or ellipse position
    ImVec2 pixels{};                                // layout pixels covered by 1 unit of image uv
    unsigned flags = 0;

    bool empty() const { return !(range[0] < range[2] && range[1] < range[3]); }
};

struct InlineSprite
{
    Sprite sprite;
    LayerStyle style;
    ImVec2 min, max; // text-space pixels
};

struct Layer
{
    unsigned type, index;
    Frame frame;
    std::optional<Frame> clipFrame;
    std::optional<ImVec4> color; // the style's first colour; none draws untinted
    std::string text;
    float textHeight = 0.f;
    std::shared_ptr<NativeTypeface> typeface;
    std::optional<Sprite> sprite, mask;
    std::vector<Layer> children;
    std::optional<unsigned> input, maskInput, renderTarget;
    std::string targetName, unresolvedInput;
    bool dummyText = false;
    std::vector<std::string> missingResources;
    bool sceneTexture = false;
    bool ready = false;
    bool missingGeometry = false;
    LayerStyle style{};
    ImagePlacement placement{};
    bool screenImage = false; // samples the image at the job's place on the screen
    std::optional<TextLayout> textLayout{};
    ImVec2 textPixels{};
    std::vector<InlineSprite> inlineSprites{};
    bool revealText = false;
};

std::optional<ImVec4> style_color(const Layout &layout, unsigned index, unsigned slot = 0)
{
    const View styles{layout.styles};
    const std::size_t stride = layout.retail ? 52 : 68, offset = index * stride;
    if (offset > layout.styles.size() || layout.styles.size() - offset < stride)
        return std::nullopt;
    std::array<float, 4> channels{};
    for (unsigned i = 0; i < channels.size(); ++i)
    {
        channels[i] = value(layout, styles.u16(offset + 2 + slot * 8 + i * 2));
        if (!std::isfinite(channels[i]))
            return std::nullopt;
    }
    return ImVec4{channels[0], channels[1], channels[2], channels[3]};
}

LayerStyle layer_style(const Layout &layout, unsigned index, unsigned type)
{
    LayerStyle result;
    const View styles{layout.styles};
    const std::size_t stride = layout.retail ? 52 : 68, offset = index * stride;
    if (offset > layout.styles.size() || layout.styles.size() - offset < stride)
        return result;
    // A word whose value the preview does not know keeps the neutral one.
    const auto word = [&](unsigned at, float neutral) {
        const auto read = value(layout, styles.u16(offset + at));
        return std::isfinite(read) ? read : neutral;
    };
    const bool ellipse = type == 2;
    for (unsigned slot = 0; slot < result.colors.size(); ++slot)
    {
        if (const auto color = style_color(layout, index, slot))
            result.colors[slot] = {color->x, color->y, color->z, color->w};
        else if (ellipse && slot)
            result.colors[slot] = result.colors[0];
    }
    if (!layout.retail)
    {
        for (unsigned i = 0; i < result.tint.size(); ++i)
            result.tint[i] = word(0x1a + i * 2, 1.f);
        result.matrix = style_color_rows(word(0x26, 0.f), word(0x28, 1.f), word(0x2a, 0.f));
    }
    const unsigned blend = layout.retail ? 0x1a : 0x22;
    result.blend = word(blend, 1.f);
    result.premultiplied = word(blend + 2, 0.f);
    if (ellipse)
    {
        const unsigned shape = layout.retail ? 0x1e : 0x2c;
        constexpr float turn = 2.f * std::numbers::pi_v<float>;
        result.shape = {word(shape, 1.f),
                        word(shape + 2, 0.f) * turn,
                        word(shape + 4, 1.f) * turn,
                        word(shape + 6, 1.f),
                        word(shape + 8, 1.f),
                        word(shape + 10, 0.f),
                        1.f / std::max(word(shape + 12, 0.f), std::numeric_limits<float>::min())};
    }
    return result;
}

bool instance_byte(const Layout &layout, unsigned offset)
{
    if (const auto found = layout.scalars.find(offset & ~3u); found != layout.scalars.end())
        return std::bit_cast<std::uint32_t>(found->second) >> 8 * (offset & 3) & 255;
    return offset < layout.defaultsSize && View{layout.defaults}.u8(offset) != 0;
}

// Placement of an image, ellipse, movie or camera job.
ImagePlacement image_placement(const Layout &layout, const Job &job, const Frame &frame, const LayerStyle &style,
                               const ImageRecord &source, const ImageRecord *mask)
{
    const bool ellipse = job.type == 2;
    const View bytes{layout.renderJobs};
    const auto words = image_words(layout, job.type);
    const auto word = [&](unsigned at, float neutral) {
        const auto read = at ? value(layout, bytes.u16(job.offset + at)) : neutral;
        return std::isfinite(read) ? read : neutral;
    };
    const auto pair = [&](unsigned at, float neutral) {
        return ImVec2{word(at, neutral), word(at ? at + 2 : 0, neutral)};
    };
    ImagePlacement result;
    result.flags = bytes.u16(job.offset + words.flags) | source.flags | (mask ? mask->flags << 2 : 0);
    const auto low = pair(words.range, 0.f), high = pair(words.range + 4, 1.f);
    const auto first = pair(words.region, 0.f), last = pair(words.region + 4, 1.f);
    auto size = minus(last, first);
    const ImVec2 extent{length({frame.x.x * layout.width, frame.x.y * layout.height}),
                        length({frame.y.x * layout.width, frame.y.y * layout.height})};
    // An ellipse draws past the image by the width of its soft edge.
    ImVec2 soft{};
    if (ellipse)
    {
        const float softness = 1.f / style.shape[6];
        soft = {softness * (extent.y / extent.x) * size.x, softness * size.y};
        size.x = std::max(size.x, std::numeric_limits<float>::min());
        size.y = std::max(size.y, std::numeric_limits<float>::min());
    }
    result.image = Affine::box(first.x, first.y, first.x + size.x, first.y + size.y);
    // An axis that does not repeat ends where the image's texels end; a repeating one reads the same limits as
    // frame positions.
    const auto trim = [&](unsigned axis, float from, float to, float start, float end, float span, float widen) {
        const bool repeat = result.flags & image_flags::repeatImage << axis;
        const float offset = repeat ? 0.f : std::min(start, end), scale = repeat ? 1.f : std::abs(span);
        const float lower = (source.bounds[axis] - offset - widen) / scale;
        const float upper = (source.bounds[2 + axis] - offset + widen) / scale;
        return std::isnan(lower) || std::isnan(upper) ? std::array<float, 2>{}
                                                      : std::array<float, 2>{std::max(from, lower), std::min(to, upper)};
    };
    const auto x = trim(0, low.x, high.x, first.x, last.x, size.x, soft.x);
    const auto y = trim(1, low.y, high.y, first.y, last.y, size.y, soft.y);
    result.range = {x[0], y[0], x[1], y[1]};
    result.pixels = {extent.x / std::abs(size.x), extent.y / std::abs(size.y)};
    if (ellipse)
        result.second = Affine::box(-1.f, -1.f, 1.f, 1.f);
    else if (!mask)
    {
        if (const auto edge = Affine::box(low.x, low.y, high.x, high.y).inverse())
            result.second = *edge;
        else
            result.range = {};
    }
    else
    {
        // The mask turns about its pivot, either over the image or, with the byte set, placed on the canvas.
        const bool onCanvas = words.canvasMask && instance_byte(layout, bytes.u16(job.offset + words.canvasMask));
        const auto pivotAt = pair(words.pivot, 0.f);
        const auto pivot = onCanvas ? pivotAt : result.image.at(pivotAt.x, pivotAt.y);
        const auto translate = pair(words.translate, 0.f), scale = pair(words.scale, 1.f);
        const float angle = word(words.rotation, 0.f) * 2.f * std::numbers::pi_v<float>;
        const float c = std::cos(angle), s = std::sin(angle);
        Affine turn{{scale.x * c, -scale.x * s, 0.f}, {scale.y * s, scale.y * c, 0.f}};
        const auto moved = turn.at(pivot.x, pivot.y);
        turn.x[2] = pivot.x + translate.x - moved.x;
        turn.y[2] = pivot.y + translate.y - moved.y;
        if (!onCanvas)
            result.second = turn.after(result.image);
        else if (const auto placed = turn.inverse())
            result.second = placed->after(Affine::of(frame));
        else
            result.range = {};
        result.second = Affine{{mask->scale[0], 0.f, mask->offset[0]}, {0.f, mask->scale[1], mask->offset[1]}}.after(
            result.second);
    }
    return result;
}

struct NumericSample
{
    std::string kind, role;
    SampleNumber value;
    std::string name = {}; // the argument's name in the game's scripts, when known
};

struct Preview
{
    std::vector<Layer> layers;
    std::vector<CallbackInput> arguments;
    std::vector<std::shared_future<std::shared_ptr<const SpriteDirectory>>> pendingDirectories;
    unsigned jobCount = 0, missingGeometry = 0, runtimeLayers = 0, imageCount = 0, textCount = 0;
    unsigned nativeFontJobs = 0;
    unsigned maskCount = 0, nestedCount = 0, targetCount = 0;
    std::shared_ptr<CompositePipeline> pipeline;
    float width = 0.f, height = 0.f;
    float framedAspect = 0.f; // width over height of what the canvas last framed
    std::string error, resourceError, targetName, liveState, liveNotice;
    fs::path liveStateFile;
    int targetJob = -1;
    bool loading = false, unresolved = false;
    bool hasCapturedScene = false, requestedWorldFrame = false;
    bool dummyNumbers = true;
    bool linkCounters = true;
    std::map<unsigned, NumericSample> numericSamples;
    // Named numbers this picture was made with: what a script of the game sets, else the default the RUI stores.
    std::vector<std::pair<std::string, SampleNumber>> namedNumbers;
    std::map<unsigned, std::string> textOverrides;
    std::optional<bool> fitVisibleJobs;
    bool callbackTextSample = false;
    bool samplePalette = false;
    bool dummyText = false;
    // Native RUI composites jobs in order with alpha-over; additive is an explicit opt-in
    // (checkbox or manifest preview_additive) for emissive host surfaces.
    bool additiveBlend = false;
    std::optional<bool> additiveBlendOverride;
    // Season 3 can draw 2 of its RUI stages without colour (style record +0x94); a TF|2 widget has no such state.
    bool canDesaturate = false, desaturate = false;
    // Season 3 draws it into the HDR scene, so its colours reach the display through the tone mapper.
    bool inScene = false;
    std::map<unsigned, unsigned> requestedTargets;
    std::map<unsigned, Sprite> nativePlanes;
    int capturePlane = 0;
    std::optional<Sprite> nativeWorldFrame;
    std::optional<resource::rui_scene::WorldState> nativeWorldState;
    int selectedJob = -1;
    // What the renderer measured for this frame, for callbacks that calculate with it.
    std::map<unsigned, std::array<float, 4>> measuredText;                        // by text job byte offset
    std::map<std::pair<unsigned, unsigned>, std::array<float, 4>> measuredBounds; // by transform range
    std::map<unsigned, std::array<float, 4>> measuredNested;                      // authored size, by nested job byte offset
    std::map<unsigned, std::array<float, 4>> renderedNested;                      // drawn size, by nested input offset
};

// Measurements fed back to the evaluator. Each is taken once per set of arguments, so asking again always ends.
struct MeasureFeedback
{
    std::map<unsigned, std::array<float, 4>> text;
    std::map<std::pair<unsigned, unsigned>, std::array<float, 4>> bounds;
    std::map<unsigned, std::array<float, 4>> nested, rendered;

    static bool approximate(const V &frame)
    {
        const auto *missing = field(frame, "approximate");
        return missing && missing->IsArray() && !missing->Empty();
    }
    // True when the preview holds a measurement the evaluator has not been given.
    bool learn(const Preview &preview)
    {
        const auto known = size();
        text.insert(preview.measuredText.begin(), preview.measuredText.end());
        bounds.insert(preview.measuredBounds.begin(), preview.measuredBounds.end());
        nested.insert(preview.measuredNested.begin(), preview.measuredNested.end());
        rendered.insert(preview.renderedNested.begin(), preview.renderedNested.end());
        return size() != known;
    }
    std::size_t size() const { return text.size() + bounds.size() + nested.size() + rendered.size(); }
    void clear() { *this = {}; }
    // The request's `measures` object, or empty text when nothing was measured.
    std::string request() const
    {
        if (!size())
            return {};
        J out(rapidjson::kObjectType);
        auto &alloc = out.GetAllocator();
        const auto add = [&](V &rows, const std::string &name, const std::array<float, 4> &lanes) {
            V row(rapidjson::kArrayType);
            for (const float lane : lanes)
                row.PushBack(double(lane), alloc);
            rows.AddMember(V(name.c_str(), alloc), row, alloc);
        };
        V texts(rapidjson::kObjectType), ranges(rapidjson::kObjectType);
        V authored(rapidjson::kObjectType), drawn(rapidjson::kObjectType);
        for (const auto &[job, lanes] : nested)
            add(authored, std::to_string(job), lanes);
        for (const auto &[input, lanes] : rendered)
            add(drawn, std::to_string(input), lanes);
        for (const auto &[job, lanes] : text)
            add(texts, std::to_string(job), lanes);
        for (const auto &[range, lanes] : bounds)
            add(ranges, std::to_string(range.first) + "," + std::to_string(range.second), lanes);
        out.AddMember("text", texts, alloc);
        out.AddMember("bounds", ranges, alloc);
        out.AddMember("nested", authored, alloc);
        out.AddMember("nested_rendered", drawn, alloc);
        return json(out);
    }
};

std::string job_text(const Layout &layout, const Resources &bindings, const Job &job)
{
    const auto offset = View{layout.renderJobs}.u16(job.offset + (layout.retail ? 8 : 10));
    if (const auto bound = bindings.text.find(offset); bound != bindings.text.end())
        return bindings.localized(bound->second);
    if (const auto found = layout.strings.find(offset); found != layout.strings.end())
        return bindings.localized(found->second);
    return {};
}

float job_text_height(const Layout &layout, const Job &job)
{
    const auto style = View{layout.renderJobs}.u8(job.offset + job_format(layout, 0).styleOffset);
    const auto selector = style * (layout.retail ? 52 : 68) + (layout.retail ? 40 : 54);
    if (selector + 2 <= layout.styles.size())
    {
        const auto height = value(layout, View{layout.styles}.u16(selector));
        if (std::isfinite(height) && height > 0.f)
            return height;
    }
    return 0.f;
}

std::optional<unsigned> job_face_index(const Layout &layout, const Job &job)
{
    if (job.type != 0 || job.size != job_format(layout, 0).size)
        return {};
    const auto style = View{layout.renderJobs}.u8(job.offset + job_format(layout, 0).styleOffset);
    if (layout.retail)
    {
        const auto font = style * 52 + 30;
        if (font + 2 <= layout.styles.size())
            return View{layout.styles}.u16(font);
        return {};
    }
    const auto selector = style * 68 + 44;
    if (selector + 2 > layout.styles.size())
        return {};
    const auto valueOffset = View{layout.styles}.u16(selector);
    if (unsigned(valueOffset) + 2 > layout.defaultsSize)
        return {};
    return View{layout.defaults}.u16(valueOffset);
}

std::shared_ptr<NativeTypeface> job_typeface(const Layout &layout, const Job &job, const TypefaceMap &typefaces)
{
    if (const auto index = job_face_index(layout, job))
        if (const auto found = typefaces.find(*index); found != typefaces.end())
            return found->second;
    return {};
}

std::optional<ImVec2> measure_job_text(const Layout &layout, const Job &job, const Resources &bindings,
                                       const TypefaceMap &typefaces, const std::map<unsigned, std::string> &sampleText,
                                       const TextSources &sources)
{
    const auto offset = View{layout.renderJobs}.u16(job.offset + (layout.retail ? 8 : 10));
    const auto sample = sampleText.find(offset);
    const auto content = sample != sampleText.end() ? sample->second : job_text(layout, bindings, job);
    if (content.empty())
        return {};
    if (const auto text = layout_text(layout, job, content, typefaces, sources))
        return ImVec2{text->measured[0], text->measured[2]};
    const auto fontHeight = std::max(1.f, job_text_height(layout, job));
    if (const auto face = job_typeface(layout, job, typefaces))
        return native_text_size(*face, content, fontHeight);

    unsigned chars = 0, columns = 0, lines = 1;
    for (const unsigned char byte : content)
    {
        if (byte == '\n')
        {
            columns = std::max(columns, chars);
            chars = 0;
            ++lines;
        }
        else if ((byte & 0xc0) != 0x80)
            ++chars;
    }
    columns = std::max(columns, chars);
    // Approximate default font metrics when the asset's FONT atlas is unavailable.
    return ImVec2{std::max(1.f, columns * fontHeight * .65f), fontHeight * lines};
}

std::map<unsigned, TransformDimensions> native_geometry(const V &manifest, const Layout &layout,
                                                        const Resources &bindings, const TypefaceMap &typefaces,
                                                        const std::map<unsigned, std::string> &sampleText,
                                                        const TextSources &sources)
{
    std::map<unsigned, TransformDimensions> result;
    const auto *node = field(manifest, "preview_bindings");
    const auto *geometry = node ? field(*node, "geometry") : nullptr;
    // Transform indices are 16-bit in every render job and frame table.
    const auto record = [](const V &name) -> std::optional<unsigned> {
        const auto *start = name.GetString();
        const auto *end = start + name.GetStringLength();
        unsigned index = 0;
        const auto parsed = std::from_chars(start, end, index);
        if (parsed.ec != std::errc{} || parsed.ptr != end || index > UINT16_MAX)
            return std::nullopt;
        return index;
    };
    if (geometry && geometry->IsObject())
        for (auto row = geometry->MemberBegin(); row != geometry->MemberEnd(); ++row)
        {
            const auto parsed = record(row->name);
            if (!parsed)
                continue;
            const auto index = *parsed;
            if (const auto *at = field(row->value, "at"); at && at->IsUint())
                result[index].measuredAt = at->GetUint();
            const auto *size = field(row->value, "size");
            const auto *bounds = field(row->value, "bounds");
            const auto *text = field(row->value, "text_job");
            if (size && size->IsArray() && size->Size() == 2 && (*size)[0].IsNumber() && (*size)[1].IsNumber())
            {
                const ImVec2 pixels{(*size)[0].GetFloat(), (*size)[1].GetFloat()};
                if (finite(pixels) && pixels.x >= 0.f && pixels.y >= 0.f)
                    result[index].pixels = pixels;
            }
            else if (bounds && bounds->IsArray() && bounds->Size() == 3 && (*bounds)[0].IsUint() &&
                     (*bounds)[1].IsUint() && (*bounds)[2].IsUint())
            {
                result[index].bounds =
                    std::array<unsigned, 3>{(*bounds)[0].GetUint(), (*bounds)[1].GetUint(), (*bounds)[2].GetUint()};
            }
            else if (text && text->IsUint())
            {
                const auto found = std::find_if(layout.jobs.begin(), layout.jobs.end(), [&](const Job &job) {
                    return job.type == 0 && job.size == job_format(layout, 0).size && job.offset == text->GetUint();
                });
                if (found == layout.jobs.end())
                    continue;
                if (const auto pixels = measure_job_text(layout, *found, bindings, typefaces, sampleText, sources))
                    result[index].pixels = pixels;
            }
        }
    if (const auto *numbers = node ? field(*node, "dimensions") : nullptr; numbers && numbers->IsObject())
        for (auto row = numbers->MemberBegin(); row != numbers->MemberEnd(); ++row)
        {
            const auto index = record(row->name);
            if (!index || !row->value.IsArray() || row->value.Size() != 4)
                continue;
            std::array<float, 4> floats{};
            bool numeric = true;
            for (unsigned i = 0; i < floats.size(); ++i)
            {
                numeric &= row->value[i].IsNumber();
                floats[i] = numeric ? row->value[i].GetFloat() : 0.f;
            }
            if (numeric)
                result[*index].record = floats;
        }
    for (const auto &job : layout.jobs)
    {
        if (job.type != 0)
            continue;
        const unsigned transform = View{layout.renderJobs}.u16(job.offset + 2);
        const auto existing = result.find(transform);
        if (existing != result.end() && !existing->second.inferredFromText &&
            (existing->second.pixels || existing->second.bounds || existing->second.record))
            continue;
        if (const auto pixels = measure_job_text(layout, job, bindings, typefaces, sampleText, sources))
        {
            auto &target = result[transform];
            const auto previous = target.pixels.value_or(ImVec2{});
            target.pixels = ImVec2{std::max(previous.x, pixels->x), std::max(previous.y, pixels->y)};
            target.inferredFromText = true;
        }
    }
    return result;
}

// The callback's transform runs in program order: {end byte, evaluated in pixels}.
TransformRuns transform_runs(const V &manifest)
{
    TransformRuns result;
    const auto *live = field(manifest, "preview_bindings");
    const auto *runs = live ? field(*live, "transform_runs") : nullptr;
    if (runs && runs->IsArray())
        for (const auto &run : runs->GetArray())
            if (run.IsArray() && run.Size() == 2 && run[0].IsUint() && run[1].IsUint())
                result.emplace_back(run[0].GetUint(), run[1].GetUint() != 0);
    return result;
}

Preview compose(const V &manifest, const Layout &layout, const Resources &bindings, SpriteCatalog &sprites,
                const std::vector<const Package *> &packages, const std::map<unsigned, std::string> &targets,
                const std::map<unsigned, Sprite> &sceneFiles, const std::optional<Sprite> &capturedScene,
                const TypefaceMap &typefaces, const std::map<unsigned, std::string> &sampleText,
                const std::map<unsigned, Sprite> &renderTargets, bool exactTextState = false)
{
    Preview result;
    result.width = layout.width;
    result.height = layout.height;
    result.arguments = bindings.inputs;
    result.hasCapturedScene = capturedScene.has_value();
    result.jobCount = static_cast<unsigned>(layout.jobs.size());
    result.canDesaturate = !layout.retail;
    // The callback can hide its widget for the frame, and so can a transform without a finite basis.
    if (const auto *live = field(manifest, "preview_bindings"))
    {
        const auto *scene = field(*live, "in_scene");
        result.inScene = !layout.retail && scene && scene->IsBool() && scene->GetBool();
        if (const auto *hidden = field(*live, "hidden"); hidden && hidden->IsBool() && hidden->GetBool())
            return result;
    }
    TextSources textSources;
    textSources.image = [&](const std::string &name) -> std::optional<InlineImage> {
        if (const auto sprite = sprites.image(packages, name))
            return inline_image(*sprite);
        return std::nullopt;
    };
    textSources.binding = [&](const std::string &name, bool alternate) -> std::optional<std::string> {
        const auto *row = sprites.key_binding(packages, layout.retail, name);
        if (!row)
            return std::nullopt;
        if (!alternate)
            return row->text;
        // The "press" or "hold" sentence of the language, with the key in place of its code.
        const std::string token = row->hold ? "#INPUT_HOLD" : "#INPUT_PRESS";
        const auto sentence = bindings.localized(token);
        if (sentence == token)
            return row->text;
        const auto open = sentence.find('%');
        const auto close = open == std::string::npos ? open : sentence.find('%', open + 1);
        if (close == std::string::npos)
            return "#" + row->text;
        return sentence.substr(0, open) + row->text + sentence.substr(close + 1);
    };
    const auto transforms =
        evaluate(layout, native_geometry(manifest, layout, bindings, typefaces, sampleText, textSources),
                 transform_runs(manifest));
    const auto measurable = [](const std::array<float, 4> &lanes) {
        return std::all_of(lanes.begin(), lanes.end(), [](float lane) { return std::isfinite(lane); });
    };
    for (const auto &[query, lanes] : transforms.measured)
        if (measurable(lanes))
            result.measuredBounds.try_emplace({query[0], query[1]}, lanes);
    if (transforms.suppressed)
        return result;
    const View jobBytes{layout.renderJobs};
    const auto image_at = [&](unsigned offset) -> std::optional<Sprite> {
        if (const auto found = bindings.images.find(offset); found != bindings.images.end())
            return sprites.image(packages, found->second);
        return {};
    };
    const auto scene_at = [&](unsigned offset) {
        constexpr unsigned sceneImageHandle = 0x2000;
        return !bindings.images.contains(offset) && offset + 4 <= layout.defaultsSize &&
               View{layout.defaults}.u32(offset) == sceneImageHandle;
    };
    const auto scene_sprite = [&](unsigned offset) -> std::optional<Sprite> {
        if (const auto scene = sceneFiles.find(offset); scene != sceneFiles.end())
            return scene->second;
        if (const auto target = targets.find(offset); target != targets.end())
            return sprites.find(packages, target->second, true);
        return capturedScene;
    };
    for (unsigned index = 0; index < result.jobCount; ++index)
    {
        const auto &job = layout.jobs[index];
        const auto &format = job_format(layout, job.type);
        if (job.size != format.size)
            throw Error("Native RUI job stride differs from its profile");
        const auto transform = jobBytes.u16(job.offset + 2);
        const bool available = transform < transforms.frames.size() && transforms.frames[transform].available;
        const auto frame = available ? transforms.frames[transform] : Frame{};
        const float determinant = frame.x.x * frame.y.y - frame.x.y * frame.y.x;
        const auto style = jobBytes.u8(job.offset + format.styleOffset);
        const bool missing = !available || !std::isfinite(determinant) || determinant == 0.f;
        Layer layer{job.type, index, missing ? Frame{} : frame, {}, style_color(layout, style)};
        layer.missingGeometry = missing;
        layer.style = layer_style(layout, style, job.type);
        if (missing)
            ++result.missingGeometry;
        if (job.type == 0)
        {
            layer.text = job_text(layout, bindings, job);
            layer.textHeight = job_text_height(layout, job);
            layer.typeface = job_typeface(layout, job, typefaces);
            layer.input = jobBytes.u16(job.offset + (layout.retail ? 8 : 10));
            // Native text is not clipped to its own transform box; only a
            // nonzero +4 clip-frame selector clips it.
            if (const auto clip = layout.retail ? 0u : jobBytes.u16(job.offset + 4);
                clip && clip < transforms.frames.size() && transforms.frames[clip].available)
                layer.clipFrame = transforms.frames[clip];
            if (const auto sample = sampleText.find(*layer.input); sample != sampleText.end())
            {
                layer.text = sample->second;
                // An explicit text sample should also be visible when the
                // authored style expects a runtime callback to fade it in.
                if (!exactTextState)
                {
                    layer.revealText = true;
                    if (layer.color && layer.color->w == 0.f)
                        layer.color.reset();
                }
            }
            if (!layer.text.empty()) // a key without a translation is drawn as it is, like the game does
                layer.textLayout = layout_text(layout, job, layer.text, typefaces, textSources);
            if (layer.textLayout && measurable(layer.textLayout->measured))
                result.measuredText.try_emplace(job.offset, layer.textLayout->measured);
            if (layer.textLayout)
            {
                layer.textPixels = text_pixels(layout, frame);
                for (const auto &item : layer.textLayout->items)
                    if (item.kind == TextUnitKind::Image)
                        if (const auto sprite = sprites.image(packages, item.name))
                            layer.inlineSprites.push_back(
                                {*sprite, layer_style(layout, item.style, 0), item.min, item.max});
            }
        }
        if (job.type >= 1 && job.type <= 5)
        {
            const auto offset = jobBytes.u16(job.offset + (layout.retail ? 4 : 6));
            const auto second =
                job.type == 1 || job.type == 4 ? jobBytes.u16(job.offset + (layout.retail ? 6 : 8)) : 0u;
            const auto clip = layout.retail ? 0u : jobBytes.u16(job.offset + 4);
            layer.input = offset;
            if (job.type == 1 || job.type == 4)
                layer.maskInput = second;
            // Movie channels and camera targets are separate index spaces; the preview supplies camera targets.
            if (job.type == 4)
            {
                const auto runtime = layout.runtimeTargets.find(offset);
                const auto slot = runtime != layout.runtimeTargets.end() ? runtime->second
                                  : offset + 4u <= layout.defaultsSize   ? View{layout.defaults}.u32(offset)
                                                                         : UINT32_MAX;
                if (slot < 10)
                    layer.renderTarget = slot;
            }
            if (clip && clip < transforms.frames.size() && transforms.frames[clip].available)
                layer.clipFrame = transforms.frames[clip];
            if (job.type <= 2)
            {
                layer.sprite = image_at(offset);
                if (scene_at(offset))
                {
                    layer.sceneTexture = true;
                    layer.input = offset;
                }
            }
            if (layer.input && job.type != 5)
            {
                if (const auto runtime =
                        layer.renderTarget ? renderTargets.find(*layer.renderTarget) : renderTargets.end();
                    runtime != renderTargets.end())
                    layer.sprite = runtime->second;
                else if (const auto scene = sceneFiles.find(offset); scene != sceneFiles.end())
                    layer.sprite = scene->second;
                else if (const auto target = targets.find(offset); target != targets.end())
                {
                    layer.targetName = target->second;
                    layer.sprite = sprites.find(packages, target->second, true);
                }
                else if (layer.sceneTexture)
                {
                    layer.sprite = capturedScene;
                    layer.screenImage = capturedScene.has_value();
                }
            }
            if (!layer.sprite)
            {
                if (const auto name = bindings.images.find(offset);
                    name != bindings.images.end() && !name->second.empty())
                    layer.missingResources.push_back("Image  " + name->second);
                else if (!layer.targetName.empty())
                    layer.missingResources.push_back("Image  " + layer.targetName);
            }
            if (job.type == 1 || job.type == 4)
            {
                const auto mask = bindings.images.find(second);
                if (const auto local = sceneFiles.find(second); local != sceneFiles.end() && second != offset)
                {
                    layer.mask = local->second;
                }
                else if (mask != bindings.images.end() && !mask->second.empty())
                {
                    layer.mask = image_at(second);
                    if (!layer.mask)
                    {
                        layer.missingResources.push_back("Mask  " + mask->second);
                        layer.sprite.reset();
                    }
                }
                else if (scene_at(second))
                {
                    if (!layer.input)
                    {
                        layer.input = second;
                        layer.sceneTexture = true;
                        if (const auto target = targets.find(second); target != targets.end())
                            layer.targetName = target->second;
                    }
                    layer.mask = scene_sprite(second);
                    if (!layer.mask)
                        layer.sprite.reset();
                }
                else if (mask == bindings.images.end() && bindings.unboundImages.contains(second))
                {
                    // A callback-owned mask can be absent until the game supplies the
                    // argument. Hide that pass in Preview instead of exposing the source.
                    layer.sprite.reset();
                }
            }
        }
        // TF|2 binds 1 atlas for the image and its mask, and skips the job when they come from 2.
        if (layout.retail && layer.sprite && layer.mask && layer.sprite->record.atlasImage &&
            layer.mask->record.atlasImage && layer.sprite->image.texture_guid != layer.mask->image.texture_guid)
        {
            layer.missingResources.push_back("Mask  TF|2 draws nothing when the mask is in another atlas than the image");
            layer.sprite.reset();
        }
        if (job.type >= 1 && job.type <= 4)
        {
            // Movies and camera views draw a render target, which has no atlas record.
            if (layer.sprite && job.type >= 3)
                layer.sprite->record = {};
            layer.placement = image_placement(layout, job, frame, layer.style,
                                              layer.sprite ? layer.sprite->record : ImageRecord{},
                                              layer.mask ? &layer.mask->record : nullptr);
            if (layer.sceneTexture)
                layer.placement.flags |= image_flags::imageOpaque;
            if (layer.mask && scene_at(jobBytes.u16(job.offset + image_words(layout, job.type).mask)))
                layer.placement.flags |= image_flags::maskOpaque;
        }
        if (layer.mask)
            ++result.maskCount;
        if (layer.sprite && (job.type == 3 || job.type == 4))
            ++result.targetCount;
        const bool hasText = !layer.text.empty();
        if (layer.sprite)
            ++result.imageCount;
        if (hasText)
        {
            ++result.textCount;
            if (layer.typeface)
                ++result.nativeFontJobs;
        }
        layer.ready = layer.sprite || hasText ||
                      // Without its image input a shape still shows, on the white texture shapes use.
                      (layer.type == 2 && layer.color && layer.input && !bindings.images.contains(*layer.input));
        if (!layer.ready)
        {
            ++result.runtimeLayers;
            if (layer.input)
            {
                if (!layer.missingResources.empty())
                    layer.unresolvedInput = layer.missingResources.front();
                else if (job.type == 0)
                    layer.unresolvedInput = "Text from callback at offset " + std::to_string(*layer.input);
                else if (job.type == 5)
                    layer.unresolvedInput = "Nested widget at offset " + std::to_string(*layer.input);
                else if (layer.renderTarget)
                    layer.unresolvedInput = "Render target slot " + std::to_string(*layer.renderTarget);
                else
                    layer.unresolvedInput = "Runtime image or render target at offset " + std::to_string(*layer.input);
            }
        }
        result.layers.push_back(std::move(layer));
    }
    return result;
}

void reveal_unbound_opacity(Preview &preview, const Layout &layout)
{
    if (std::any_of(preview.layers.begin(), preview.layers.end(),
                    [](const Layer &layer) { return layer.ready && (!layer.color || layer.color->w > 0.f); }))
        return;

    const View jobs{layout.renderJobs};
    const View styles{layout.styles};
    for (auto &layer : preview.layers)
    {
        if (!layer.ready || !layer.color || layer.color->w != 0.f)
            continue;
        const auto &job = layout.jobs[layer.index];
        const auto style = jobs.u8(job.offset + job_format(layout, job.type).styleOffset);
        const auto selector = style * (layout.retail ? 52 : 68) + opacitySelector;
        if (selector + 2 > layout.styles.size())
            continue;
        const auto offset = styles.u16(selector);
        // A callback-owned opacity has no authored value for a standalone
        // preview. In that case use the renderer's neutral opacity so the
        // resolved art can be inspected. Honor authored and captured values.
        if (layout.scalars.contains(offset) && (offset > layout.defaultsSize || layout.defaultsSize - offset < 4))
        {
            layer.color->w = 1.f;
            layer.revealText = true;
        }
    }
}

struct PreviewAction
{
    enum class Kind
    {
        Package,
        Child,
        Target,
        Argument,
        SceneFile,
        SampleText,
        SampleNumber,
        ResetSampleNumbers,
        DummyText,
        DummyNumbers,
        LinkCounters,
        RenderTargetFile,
        RenderTargetCapture,
        NativeTargetCapture,
        WorldFrame,
        CaptureLive,
        LoadLive,
        ClearLive
    };
    Kind kind;
    unsigned offset = 0;
    std::string value;
    std::optional<int> integer;
    float number = 0.f;
    std::vector<float> vector;
};

using CanvasOverlay = std::function<void(ImDrawList &, ImVec2, ImVec2, bool)>;

struct Projection
{
    std::array<float, 3> origin, right, down;
    bool curved, planeClip, depthPreview;
    float horizontal, vertical, radius, depthCut;

    std::array<float, 3> point(float u, float v) const
    {
        std::array<float, 3> position{};
        if (curved)
        {
            const auto unit = [](std::array<float, 3> vec) {
                const auto magnitude = std::hypot(vec[0], vec[1], vec[2]);
                if (magnitude > 0)
                    for (auto &component : vec)
                        component /= magnitude;
                return vec;
            };
            const auto a = unit(right);
            const auto d = unit(down);
            const auto n = unit({a[1] * d[2] - a[2] * d[1], a[2] * d[0] - a[0] * d[2], a[0] * d[1] - a[1] * d[0]});
            const std::array<float, 3> b{n[1] * a[2] - n[2] * a[1], n[2] * a[0] - n[0] * a[2],
                                         n[0] * a[1] - n[1] * a[0]};
            const float radians = std::numbers::pi_v<float> / 180.f;
            const float h = (u - .5f) * std::clamp(horizontal, 0.f, 360.f) * radians;
            const float t = (v - .5f) * std::clamp(vertical, 0.f, 180.f) * radians;
            for (unsigned i = 0; i < 3; ++i)
                position[i] = radius * (a[i] * std::sin(h) * std::cos(t) + b[i] * std::sin(t) +
                                        n[i] * (std::cos(h) * std::cos(t) - 1.f));
        }
        else
        {
            for (unsigned i = 0; i < 3; ++i)
                position[i] = right[i] * u + down[i] * v;
        }
        return position;
    }

    float depth(ImVec2 xy) const
    {
        const auto xyz = point(xy.x, xy.y);
        return .6806f * xyz[0] + .4731f * xyz[1] + .5246f * xyz[2];
    }

    ImVec2 project(float u, float v) const
    {
        auto position = point(u, v);
        for (unsigned i = 0; i < 3; ++i)
            position[i] += origin[i];
        return {.82f * position[1] - .57f * position[0], .32f * position[0] + .46f * position[1] - .83f * position[2]};
    }
};

struct SurfaceVertex
{
    ImVec2 xy, uv;
};

template <typename Distance> void clip_half_plane(std::vector<SurfaceVertex> &polygon, const Distance &distance)
{
    if (polygon.empty())
        return;
    std::vector<SurfaceVertex> next;
    next.reserve(polygon.size() + 1);
    auto previous = polygon.back();
    float from = distance(previous.xy);
    for (const auto &vertex : polygon)
    {
        const float to = distance(vertex.xy);
        if ((from >= 0.f) != (to >= 0.f))
        {
            const float t = from / (from - to);
            next.push_back({plus(previous.xy, times(minus(vertex.xy, previous.xy), t)),
                            plus(previous.uv, times(minus(vertex.uv, previous.uv), t))});
        }
        if (to >= 0.f)
            next.push_back(vertex);
        previous = vertex;
        from = to;
    }
    polygon.swap(next);
}

// Clip to a native RUI clip frame (any parallelogram in layout space).
void clip_frame(std::vector<SurfaceVertex> &polygon, const Frame &clip)
{
    const float determinant = clip.x.x * clip.y.y - clip.x.y * clip.y.x;
    if (!std::isfinite(determinant) || determinant == 0.f)
    {
        polygon.clear();
        return;
    }
    const auto local = [&](ImVec2 xy) {
        const auto d = minus(xy, clip.origin);
        return ImVec2{(d.x * clip.y.y - d.y * clip.y.x) / determinant, (clip.x.x * d.y - clip.x.y * d.x) / determinant};
    };
    clip_half_plane(polygon, [&](ImVec2 xy) { return local(xy).x; });
    clip_half_plane(polygon, [&](ImVec2 xy) { return 1.f - local(xy).x; });
    clip_half_plane(polygon, [&](ImVec2 xy) { return local(xy).y; });
    clip_half_plane(polygon, [&](ImVec2 xy) { return 1.f - local(xy).y; });
}

void clip_surface(std::vector<SurfaceVertex> &polygon, const Projection *projection)
{
    if (!projection || (!projection->planeClip && !projection->depthPreview))
        return;
    const auto clip = [&](const auto &distance) { clip_half_plane(polygon, distance); };
    if (projection->planeClip)
    {
        clip([](ImVec2 xy) { return xy.x; });
        clip([](ImVec2 xy) { return 1.f - xy.x; });
        clip([](ImVec2 xy) { return xy.y; });
        clip([](ImVec2 xy) { return 1.f - xy.y; });
    }
    if (projection->depthPreview)
        clip([&](ImVec2 xy) { return projection->depthCut - projection->depth(xy); });
}

struct InlinePreview
{
    std::string before, after;
};

bool layer_draws(const Layer &layer, bool additive)
{
    if (!layer.ready || layer.missingGeometry)
        return false;
    if (!layer.children.empty())
        return std::any_of(layer.children.begin(), layer.children.end(),
                           [&](const Layer &child) { return layer_draws(child, additive); });
    if (layer.textLayout)
        return layer.revealText || !layer.inlineSprites.empty() ||
               std::any_of(layer.textLayout->styles.begin(), layer.textLayout->styles.end(),
                           [](const TextStyle &style) { return style.visible(); });
    if (layer.color && !(layer.color->w > 0.f))
        return false;
    if (layer.sprite)
    {
        if (layer.placement.empty())
            return false;
        if (additive && layer.color && layer.color->x <= 0.f && layer.color->y <= 0.f && layer.color->z <= 0.f)
            return false;
    }
    return true;
}

bool use_additive_preview(const Preview &preview)
{
    if (!preview.additiveBlend)
        return false;
    if (!preview.dummyNumbers || !preview.liveState.empty())
        return true;
    const auto anyDraws = [&](bool additive) {
        return std::any_of(preview.layers.begin(), preview.layers.end(),
                           [&](const Layer &layer) { return layer_draws(layer, additive); });
    };
    return anyDraws(true) || !anyDraws(false);
}

void draw_dependency_warnings(const Preview &preview)
{
    if (preview.loading || !preview.error.empty())
        return;

    constexpr ImVec4 red{1.f, .43f, .43f, 1.f};
    constexpr ImVec4 amber{1.f, .73f, .35f, 1.f};
    const bool searching = !preview.pendingDirectories.empty();
    std::vector<std::pair<ImVec4, std::string>> lines;
    if (!preview.resourceError.empty())
        lines.emplace_back(red, preview.resourceError);
    const bool additive = use_additive_preview(preview);
    if ((preview.imageCount || preview.textCount || preview.nestedCount) &&
        std::none_of(preview.layers.begin(), preview.layers.end(),
                     [&](const Layer &layer) { return layer_draws(layer, additive); }))
        lines.emplace_back(red, "Resolved jobs are hidden by their current opacity, tint, or bounds.");
    const auto collect = [&](const auto &self, const std::vector<Layer> &layers, const std::string &parent) -> void {
        for (const auto &layer : layers)
        {
            const auto label = parent + std::to_string(layer.index + 1);
            for (const auto &resource : layer.missingResources)
                lines.emplace_back(searching ? amber : red, "Job " + label + "  " + resource);
            if ((!layer.ready || layer.dummyText) && layer.missingResources.empty() && !layer.unresolvedInput.empty())
                lines.emplace_back(red, "Job " + label + "  " + layer.unresolvedInput);
            if (layer.missingGeometry)
                lines.emplace_back(red, "Job " + label + "  Transform unavailable");
            self(self, layer.children, label + ".");
        }
    };
    collect(collect, preview.layers, "");
    if (lines.empty())
        return;
    const bool hasMissing = std::any_of(
        lines.begin(), lines.end(), [&](const auto &line) { return line.first.x == red.x && line.first.y == red.y; });
    ImGui::PushStyleColor(ImGuiCol_Text, hasMissing ? red : amber);
    const bool expanded = ImGui::TreeNodeEx(
        "##rui-dependencies", ImGuiTreeNodeFlags_DefaultOpen, "%s (%zu)", hasMissing ? "Missing inputs" : "Searching",
        lines.size());
    ImGui::PopStyleColor();
    if (!expanded)
        return;
    for (const auto &[color, message] : lines)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextWrapped("%s", message.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::TreePop();
}

// The game's own RUI shading, reproduced instruction for instruction from its pixel shaders (S3 ui_rgdu
// 0xa84403b56d2e69e3; TF|2 ui 0xab5736d7f4a10adc reads the same style with neutral tint and matrix). Like the game it
// writes linear premultiplied colour, blended ONE / INV_SRC_ALPHA into an sRGB target.
struct ImagePipeline
{
    struct Constants
    {
        LayerStyle style;                    // 0: colours, matrix, tint, blend, premultiplied, shape
        float desaturate = 0.f, padding[2]{}; // to 160 bytes
        std::array<float, 4> imageX{}, imageY{}, secondX{}, secondY{};
        std::array<float, 4> imageBounds{}, maskBounds{}; // atlas minimum and size
        std::array<float, 4> cuts{};         // left, top, right and bottom border, in uv
        std::array<float, 4> stretch{};      // uv per unit in the border; whether each axis has one
        std::array<float, 4> record{0.f, 0.f, 1.f, 1.f}; // image uv to atlas rectangle uv: offset, scale
        std::uint32_t flags = 0, ellipse = 0, sources = 0, unused = 0;
    };
    static_assert(offsetof(Constants, imageX) == 160 && sizeof(Constants) == 320);
    enum Source : std::uint32_t
    {
        hasImage = 1,
        hasMask = 2,
        encodedImage = 4,
        encodedMask = 8,
        moviePlanes = 16,
        movieCoverage = 32
    };
    struct Command
    {
        ImagePipeline *pipeline;
        ID3D11ShaderResourceView *mask;
        Constants constants;
        Movie *movie = nullptr;
    };

    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    // Only while linear drawing is open.
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> outer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    Microsoft::WRL::ComPtr<ID3D11Resource> destination;
    unsigned destinationPart = 0;
    // Stands in for targets that accept no sRGB view.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> copy;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> copyView;
    // The HDR scene of a RUI the game tone maps, and the target it is shown on.
    Microsoft::WRL::ComPtr<ID3D11VertexShader> cover;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> toneMapper;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> scene;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> sceneTarget, shown;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sceneView;
    std::string error;

    explicit ImagePipeline(ID3D11Device *device)
    {
        static constexpr char source[] = R"hlsl(
cbuffer Job : register(b0) {
    float4 colors[3];
    float4 colorMatrix[3];
    float4 tint;
    float blend, premultiplied, outerScale, arcStart;
    float arcEnd, radiusX, radiusY, innerRadius;
    float softness, desaturate; float2 padding;
    float4 imageX, imageY, secondX, secondY;
    float4 imageBounds, maskBounds;
    float4 cuts, stretch, record;
    uint flags, ellipse, sources, unused;
};
Texture2D<float4> image : register(t0);
Texture2D<float4> mask : register(t1);
Texture2D<float4> movieRed : register(t2), movieBlue : register(t3), movieCoverage : register(t4);
SamplerState bilinear : register(s0);

float3 toLinear(float3 c) {
    return lerp(c / 12.92, pow((abs(c) + 0.055) / 1.055, 2.4), step(0.04045, c));
}
float4 tap(Texture2D<float4> from, float2 uv, float2 repeat, float4 bounds, bool encoded) {
    uv = saturate(uv - floor(uv) * repeat);
    float4 texel = from.SampleLevel(bilinear, uv * bounds.zw + bounds.xy, 0);
    if (encoded) texel.rgb = toLinear(texel.rgb);
    return texel;
}
float4 average(Texture2D<float4> from, float2 uv, float2 dx, float2 dy, uint wrap, float4 bounds, bool encoded) {
    float2 repeat = float2((wrap & 1) != 0, (wrap & 2) != 0);
    dx *= 0.25; dy *= 0.25;
    return 0.25 * (tap(from, uv - dx - dy, repeat, bounds, encoded) + tap(from, uv - dx + dy, repeat, bounds, encoded) +
                   tap(from, uv + dx - dy, repeat, bounds, encoded) + tap(from, uv + dx + dy, repeat, bounds, encoded));
}
// The game cuts a stretched image into cells. Inside 1 cell uv is linear, so position and slope give the same taps.
// `raw` is the image uv, which picks the cell; `uv` is the same place in the atlas rectangle.
void stretched(float raw, inout float uv, inout float dx, inout float dy, float low, float high, float scale) {
    float from = low / scale, to = 1 - high / scale;
    float middle = (1 - high - low) / (to - from);
    float slope = raw < from || raw > to ? scale : middle;
    uv = raw < from ? uv * scale : raw > to ? 1 - (1 - uv) * scale : low + (uv - from) * middle;
    dx *= slope; dy *= slope;
}
float inside(float distance) {
    float2 slope = float2(ddx_coarse(distance), ddy_coarse(distance));
    return saturate(distance * rsqrt(dot(slope, slope)) + 0.5);
}
float4 main(float4 position : SV_Position, float4 color : COLOR0, float2 at : TEXCOORD0) : SV_Target {
    float2 dx = ddx_coarse(at), dy = ddy_coarse(at);
    float2 uv = float2(dot(imageX.xyz, float3(at, 1)), dot(imageY.xyz, float3(at, 1)));
    float2 uvX = float2(dot(imageX.xy, dx), dot(imageY.xy, dx)), uvY = float2(dot(imageX.xy, dy), dot(imageY.xy, dy));
    float2 second = float2(dot(secondX.xyz, float3(at, 1)), dot(secondY.xyz, float3(at, 1)));
    float2 secondDx = float2(dot(secondX.xy, dx), dot(secondY.xy, dx));
    float2 secondDy = float2(dot(secondX.xy, dy), dot(secondY.xy, dy));
    float2 raw = uv;
    uv = raw * record.zw + record.xy;
    uvX *= record.zw; uvY *= record.zw;
    if (stretch.z != 0) stretched(raw.x, uv.x, uvX.x, uvY.x, cuts.x, cuts.z, stretch.x);
    if (stretch.w != 0) stretched(raw.y, uv.y, uvX.y, uvY.y, cuts.y, cuts.w, stretch.y);

    float4 texel = 1;
    if (sources & 1) texel = average(image, uv, uvX, uvY, flags >> 4, imageBounds, (sources & 4) != 0);
    texel.a = saturate(texel.a + (flags & 4));
    if (sources & 16) {
        // `image` holds the movie's luma. The 1.402, 0.714, 0.344, 1.772 matrix and the 2.2 curve are the game's.
        float y = texel.r;
        float red = average(movieRed, uv, uvX, uvY, flags >> 4, imageBounds, false).r;
        float blue = average(movieBlue, uv, uvX, uvY, flags >> 4, imageBounds, false).r;
        texel.rgb = pow(abs(float3(y + 1.402 * red - 0.703749, y - 0.71414 * red - 0.34414 * blue + 0.531215,
                                   y + 1.772 * blue - 0.889475)), 2.2);
        texel.a = (sources & 32) ? average(movieCoverage, uv, uvX, uvY, flags >> 4, imageBounds, false).r : 1;
    }

    float3 rgb;
    float alpha, coverage;
    if (ellipse) {
        float area = radiusX * radiusY;
        float distance = area - length(float2(radiusY * second.x, radiusX * second.y));
        float2 slope = float2(ddx_coarse(distance), ddy_coarse(distance));
        float sharp = rsqrt(dot(slope, slope));
        float shape = min(saturate(distance * softness + 0.5), saturate(distance * sharp));
        if (shape <= 0) discard;
        float inner = saturate((distance - innerRadius * area) * sharp + 0.5);
        float2 from, to;
        sincos(arcStart, from.y, from.x);
        sincos(arcEnd, to.y, to.x);
        float a = inside(dot(second, from)), b = inside(dot(second, -to));
        float arc = arcEnd - arcStart >= 3.141593 ? min(a + b, 1) : min(a, b);
        float4 within = lerp(colors[0], colors[2], inner);
        float4 beyond = lerp(colors[1], float4(outerScale * colors[2].rgb, min(colors[1].a, colors[2].a)), inner);
        float4 drawn = lerp(beyond, within, arc);
        rgb = drawn.rgb * texel.rgb;
        alpha = texel.a;
        coverage = drawn.a * shape;
    } else {
        if (sources & 2) {
            float4 cover = average(mask, second, secondDx, secondDy, flags >> 6, maskBounds, (sources & 8) != 0);
            cover.a = saturate(cover.a + (flags & 8));
            cover = lerp(colors[1], colors[2], cover);
            texel = (flags & 1) ? texel + cover : texel * cover;
        }
        rgb = colors[0].rgb * texel.rgb;
        alpha = texel.a;
        coverage = colors[0].a;
        if ((flags & 0xF00) != 0xF00) {
            float2 rate = rsqrt(secondDx * secondDx + secondDy * secondDy);
            float2 low = max(saturate(second * rate * 0.7 + 0.5), float2((flags >> 8) & 1, (flags >> 10) & 1));
            float2 high = max(saturate((1 - second) * rate * 0.7 + 0.5), float2((flags >> 9) & 1, (flags >> 11) & 1));
            float2 edge = max(low + high - 1, 0);
            coverage *= edge.x * edge.y;
        }
    }
    float lift = premultiplied * (1 - alpha);
    rgb = float3(dot(colorMatrix[0].xyz, rgb), dot(colorMatrix[1].xyz, rgb), dot(colorMatrix[2].xyz, rgb)) +
          float3(colorMatrix[0].w, colorMatrix[1].w, colorMatrix[2].w) * (1 - lift);
    coverage *= tint.a;
    rgb *= tint.rgb;
    rgb = lerp(rgb, dot(rgb, float3(0.2126, 0.7152, 0.0722)), desaturate);
    return float4(rgb * coverage * (lift + alpha), blend * coverage * alpha);
}
)hlsl";
        // Season 3's default tone mapper (mat_debug_tonemapping 4): below 1/4 nothing changes, above it the largest
        // channel nears 1 and the others keep their share of it. Exposure depends on the place, so it stays 1 here.
        static constexpr char toneSource[] = R"hlsl(
Texture2D<float4> scene : register(t0);
float4 cover(uint index : SV_VertexID) : SV_Position {
    return float4(index == 1 ? 3 : -1, index == 2 ? -3 : 1, 0, 1);
}
float4 toneMap(float4 position : SV_Position) : SV_Target {
    float4 pixel = scene.Load(int3(position.xy, 0));
    float most = max(pixel.r, max(pixel.g, pixel.b));
    if (most >= 0.25) pixel.rgb *= (1 - 0.75 * exp2(-1.9235934019088745 * (most - 0.25))) / most;
    return pixel;
}
)hlsl";
        Microsoft::WRL::ComPtr<ID3DBlob> code, coverCode, toneCode;
        D3D11_BLEND_DESC mix{};
        auto &target = mix.RenderTarget[0];
        target.BlendEnable = TRUE;
        // The game keeps the target's alpha. Collecting coverage there instead lets a transparent stage be exported.
        target.SrcBlend = target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_SAMPLER_DESC sample{};
        sample.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sample.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sample.MaxLOD = D3D11_FLOAT32_MAX;
        const CD3D11_BUFFER_DESC constants(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
        if (!device ||
            FAILED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr)) ||
            FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)) ||
            FAILED(D3DCompile(toneSource, sizeof(toneSource) - 1, nullptr, nullptr, nullptr, "cover", "vs_5_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &coverCode, nullptr)) ||
            FAILED(D3DCompile(toneSource, sizeof(toneSource) - 1, nullptr, nullptr, nullptr, "toneMap", "ps_5_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &toneCode, nullptr)) ||
            FAILED(device->CreateVertexShader(coverCode->GetBufferPointer(), coverCode->GetBufferSize(), nullptr,
                                              &cover)) ||
            FAILED(device->CreatePixelShader(toneCode->GetBufferPointer(), toneCode->GetBufferSize(), nullptr,
                                             &toneMapper)) ||
            FAILED(device->CreateBlendState(&mix, &blend)) || FAILED(device->CreateSamplerState(&sample, &sampler)) ||
            FAILED(device->CreateBuffer(&constants, nullptr, &buffer)))
            throw Error("Cannot create the RUI image shader");
    }

    // The interface's own device. Every RUI on it shares 1 pipeline, which stays until the device is lost.
    static ImagePipeline *shared()
    {
        const Microsoft::WRL::ComPtr<ID3D11Device> device = ui::thumbnails_device();
        if (!device)
            return nullptr;
        // Never destroyed: at exit the device goes before static objects would.
        static auto &pipelines = *new std::map<ID3D11Device *, std::unique_ptr<ImagePipeline>>;
        if (const auto found = pipelines.find(device.Get()); found != pipelines.end())
            return found->second.get();
        std::erase_if(pipelines, [](const auto &row) { return FAILED(row.first->GetDeviceRemovedReason()); });
        return pipelines.emplace(device.Get(), std::make_unique<ImagePipeline>(device.Get())).first->second.get();
    }

    static ImGui_ImplDX11_RenderState *renderer()
    {
        return static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
    }

    static DXGI_FORMAT encoded_format(DXGI_FORMAT format)
    {
        switch (format)
        {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
            return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
        default:
            return DXGI_FORMAT_UNKNOWN;
        }
    }

    // From here to `close` the bound target takes linear colour and encodes it on write, as the game's does.
    static void open(const ImDrawList *, const ImDrawCmd *cmd)
    {
        auto *state = renderer();
        if (!state)
            return;
        auto &self = *static_cast<ImagePipeline *>(cmd->UserCallbackData);
        auto *context = state->DeviceContext;
        self.outer.Reset();
        self.depth.Reset();
        self.destination.Reset();
        context->OMGetRenderTargets(1, &self.outer, &self.depth);
        if (!self.outer)
            return;
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        self.outer->GetDesc(&view);
        const auto encoded = encoded_format(view.Format);
        if (encoded == DXGI_FORMAT_UNKNOWN)
        {
            self.outer.Reset(); // an sRGB or floating point target already takes linear colour
            return;
        }
        view.Format = encoded;
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        self.outer->GetResource(&resource);
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> direct;
        if (SUCCEEDED(state->Device->CreateRenderTargetView(resource.Get(), &view, &direct)))
        {
            context->OMSetRenderTargets(1, direct.GetAddressOf(), self.depth.Get());
            return;
        }
        // Copying between the plain and the sRGB form of a format keeps every bit.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture)))
        {
            self.outer.Reset();
            self.error = "The RUI preview target is not a 2D texture";
            return;
        }
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        unsigned mip = 0, slice = 0;
        if (view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D)
            mip = view.Texture2D.MipSlice;
        else if (view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY)
        {
            mip = view.Texture2DArray.MipSlice;
            slice = view.Texture2DArray.FirstArraySlice;
        }
        else if (view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY)
            slice = view.Texture2DMSArray.FirstArraySlice;
        self.destinationPart = D3D11CalcSubresource(mip, slice, desc.MipLevels);
        desc.Width = std::max(1u, desc.Width >> mip);
        desc.Height = std::max(1u, desc.Height >> mip);
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = encoded;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        D3D11_TEXTURE2D_DESC held{};
        if (self.copy)
            self.copy->GetDesc(&held);
        if (held.Width != desc.Width || held.Height != desc.Height || held.Format != desc.Format ||
            held.SampleDesc.Count != desc.SampleDesc.Count || held.SampleDesc.Quality != desc.SampleDesc.Quality)
        {
            self.copy.Reset();
            self.copyView.Reset();
            if (FAILED(state->Device->CreateTexture2D(&desc, nullptr, &self.copy)) ||
                FAILED(state->Device->CreateRenderTargetView(self.copy.Get(), nullptr, &self.copyView)))
            {
                self.copy.Reset();
                self.outer.Reset();
                self.error = "Cannot create the linear RUI preview target";
                return;
            }
        }
        self.destination = resource;
        context->CopySubresourceRegion(self.copy.Get(), 0, 0, 0, 0, resource.Get(), self.destinationPart, nullptr);
        context->OMSetRenderTargets(1, self.copyView.GetAddressOf(), self.depth.Get());
    }

    static void close(const ImDrawList *, const ImDrawCmd *cmd)
    {
        auto *state = renderer();
        auto &self = *static_cast<ImagePipeline *>(cmd->UserCallbackData);
        if (state && self.outer)
        {
            state->DeviceContext->OMSetRenderTargets(1, self.outer.GetAddressOf(), self.depth.Get());
            if (self.destination)
                state->DeviceContext->CopySubresourceRegion(self.destination.Get(), self.destinationPart, 0, 0, 0,
                                                            self.copy.Get(), 0, nullptr);
        }
        self.outer.Reset();
        self.depth.Reset();
        self.destination.Reset();
    }

    // `open` for a RUI of the HDR scene: until `close_scene` its jobs blend in a target that keeps values above 1.
    static void open_scene(const ImDrawList *list, const ImDrawCmd *cmd)
    {
        open(list, cmd);
        auto *state = renderer();
        if (!state)
            return;
        auto &self = *static_cast<ImagePipeline *>(cmd->UserCallbackData);
        auto *context = state->DeviceContext;
        self.shown.Reset();
        context->OMGetRenderTargets(1, &self.shown, nullptr);
        if (!self.shown)
            return;
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        self.shown->GetResource(&resource);
        if (FAILED(resource.As(&texture)))
        {
            self.shown.Reset();
            self.error = "The RUI preview target is not a 2D texture";
            return;
        }
        D3D11_TEXTURE2D_DESC desc{}, held{};
        texture->GetDesc(&desc);
        if (self.scene)
            self.scene->GetDesc(&held);
        if (held.Width != desc.Width || held.Height != desc.Height)
        {
            const CD3D11_TEXTURE2D_DESC wanted(DXGI_FORMAT_R16G16B16A16_FLOAT, desc.Width, desc.Height, 1, 1,
                                               D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
            self.scene.Reset();
            self.sceneTarget.Reset();
            self.sceneView.Reset();
            if (FAILED(state->Device->CreateTexture2D(&wanted, nullptr, &self.scene)) ||
                FAILED(state->Device->CreateRenderTargetView(self.scene.Get(), nullptr, &self.sceneTarget)) ||
                FAILED(state->Device->CreateShaderResourceView(self.scene.Get(), nullptr, &self.sceneView)))
            {
                self.scene.Reset();
                self.shown.Reset();
                self.error = "Cannot create the HDR RUI preview target";
                return;
            }
        }
        constexpr float clear[4]{};
        context->ClearRenderTargetView(self.sceneTarget.Get(), clear);
        context->OMSetRenderTargets(1, self.sceneTarget.GetAddressOf(), nullptr);
    }

    // Tone maps the scene onto what was there. The draw list resets the render state after it.
    static void close_scene(const ImDrawList *list, const ImDrawCmd *cmd)
    {
        auto *state = renderer();
        auto &self = *static_cast<ImagePipeline *>(cmd->UserCallbackData);
        if (state && self.shown)
        {
            auto *context = state->DeviceContext;
            D3D11_TEXTURE2D_DESC desc{};
            self.scene->GetDesc(&desc);
            const CD3D11_VIEWPORT whole(0.f, 0.f, float(desc.Width), float(desc.Height));
            const D3D11_RECT all{0, 0, LONG(desc.Width), LONG(desc.Height)};
            ID3D11ShaderResourceView *none = nullptr;
            context->OMSetRenderTargets(1, self.shown.GetAddressOf(), nullptr);
            context->RSSetViewports(1, &whole);
            context->RSSetScissorRects(1, &all);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(self.cover.Get(), nullptr, 0);
            context->PSSetShader(self.toneMapper.Get(), nullptr, 0);
            context->PSSetShaderResources(0, 1, self.sceneView.GetAddressOf());
            context->OMSetBlendState(self.blend.Get(), nullptr, UINT_MAX);
            context->Draw(3, 0);
            context->PSSetShaderResources(0, 1, &none);
        }
        self.shown.Reset();
        close(list, cmd);
    }

    static void bind(const ImDrawList *, const ImDrawCmd *cmd)
    {
        auto *state = renderer();
        if (!state)
            return;
        Command command{};
        std::memcpy(&command, cmd->UserCallbackData, sizeof(command));
        auto &self = *command.pipeline;
        auto *context = state->DeviceContext;
        context->UpdateSubresource(self.buffer.Get(), 0, nullptr, &command.constants, 0, 0);
        context->PSSetConstantBuffers(0, 1, self.buffer.GetAddressOf());
        ID3D11ShaderResourceView *views[4]{command.mask};
        if (command.movie)
        {
            command.movie->advance(context);
            for (unsigned i = 1; i < 4; ++i)
                views[i] = command.movie->planes[i].view.Get();
        }
        context->PSSetShaderResources(1, 4, views);
        context->PSSetSamplers(0, 1, self.sampler.GetAddressOf());
        context->PSSetShader(self.shader.Get(), nullptr, 0);
        context->OMSetBlendState(self.blend.Get(), nullptr, UINT_MAX);
    }

    static void unbind(const ImDrawList *, const ImDrawCmd *)
    {
        auto *state = renderer();
        if (!state)
            return;
        ID3D11ShaderResourceView *none[4]{};
        state->DeviceContext->PSSetShaderResources(1, 4, none);
    }

    // Colour texels that a plain view returns display-encoded. Once atlases load as sRGB, plain ones hold linear data.
    static bool encoded_texels(DXGI_FORMAT format)
    {
        if (linear_rui_texels)
            return false;
        switch (format)
        {
        case DXGI_FORMAT_BC1_UNORM:
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC7_UNORM:
            return true;
        default:
            return encoded_format(format) != DXGI_FORMAT_UNKNOWN;
        }
    }

    static std::array<float, 4> bounds(const UiQuad &image)
    {
        return {image.uv0[0], image.uv0[1], image.uv1[0] - image.uv0[0], image.uv1[1] - image.uv0[1]};
    }
};

// Layer painting shared by the RUI editor canvas and in-game HUD previews.
void paint_layers(Preview &preview, ImDrawList *painter, ImVec2 origin, float scale, ImVec2 contentMin, bool additive,
                  const Projection *projection, float width, float height)
{
    ImagePipeline *pipeline = nullptr;
    try
    {
        pipeline = ImagePipeline::shared();
        if (pipeline && !pipeline->error.empty() && preview.resourceError.empty())
            preview.resourceError = pipeline->error;
    }
    catch (const std::exception &cause)
    {
        if (preview.resourceError.empty())
            preview.resourceError = cause.what();
    }
    const ImVec2 canvas{preview.width * scale, preview.height * scale};
    const auto screen = [&](ImVec2 xy) {
        return ImVec2{origin.x + canvas.x * (xy.x - contentMin.x), origin.y + canvas.y * (xy.y - contentMin.y)};
    };
    // RUI jobs draw in linear light; the outlines and stand-in text around them use ImGui's display colours.
    bool linear = false;
    const auto drawLinear = [&](bool wanted) {
        if (linear == wanted || !pipeline)
            return;
        if (preview.inScene)
            painter->AddCallback(wanted ? ImagePipeline::open_scene : ImagePipeline::close_scene, pipeline);
        else
            painter->AddCallback(wanted ? ImagePipeline::open : ImagePipeline::close, pipeline);
        if (preview.inScene && !wanted)
            painter->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        linear = wanted;
    };
    // Straight pieces needed along an edge of a curved surface to stay within 1/4 pixel of the curve: an arc of
    // angle a and length w pixels, cut into n chords, is off by w * a / (8 * n * n).
    const auto pieces = [&](ImVec2 from, ImVec2 to) {
        if (!projection || !projection->curved)
            return 1u;
        const auto along = [](float span, float degrees, float most, float pixels) {
            const float angle = std::clamp(degrees, 0.f, most) * std::numbers::pi_v<float> / 180.f;
            return std::abs(span) * std::sqrt(std::abs(pixels) * angle * .5f);
        };
        const float count = std::max(along(to.x - from.x, projection->horizontal, 360.f, width),
                                     along(to.y - from.y, projection->vertical, 180.f, height));
        return std::isfinite(count) ? std::max(1u, static_cast<unsigned>(std::ceil(count))) : 1u;
    };
    const auto drawSurfaceImage = [&](ImTextureRef texture, const std::array<ImVec2, 4> &xy,
                                      const std::array<ImVec2, 4> &uv, ImU32 color, const Frame *clipFrame) {
        if (!std::all_of(xy.begin(), xy.end(), [](ImVec2 point) { return finite(point); }))
            return;
        const unsigned columns = pieces(xy[0], xy[1]), rows = pieces(xy[0], xy[3]);
        const auto corner = [&](unsigned column, unsigned row) {
            const float u = float(column) / columns, v = float(row) / rows;
            const auto blend = [&](const std::array<ImVec2, 4> &p) {
                return ImVec2{std::lerp(std::lerp(p[0].x, p[1].x, u), std::lerp(p[3].x, p[2].x, u), v),
                              std::lerp(std::lerp(p[0].y, p[1].y, u), std::lerp(p[3].y, p[2].y, u), v)};
            };
            return SurfaceVertex{blend(xy), blend(uv)};
        };
        painter->PushTexture(texture);
        std::vector<SurfaceVertex> polygon;
        for (unsigned row = 0; row < rows; ++row)
            for (unsigned column = 0; column < columns; ++column)
            {
                polygon = {corner(column, row), corner(column + 1, row), corner(column + 1, row + 1),
                           corner(column, row + 1)};
                if (clipFrame)
                    clip_frame(polygon, *clipFrame);
                clip_surface(polygon, projection);
                if (polygon.size() < 3)
                    continue;
                painter->PrimReserve(static_cast<int>((polygon.size() - 2) * 3), static_cast<int>(polygon.size()));
                const auto base = painter->_VtxCurrentIdx;
                for (unsigned i = 1; i + 1 < polygon.size(); ++i)
                {
                    painter->PrimWriteIdx(static_cast<ImDrawIdx>(base));
                    painter->PrimWriteIdx(static_cast<ImDrawIdx>(base + i));
                    painter->PrimWriteIdx(static_cast<ImDrawIdx>(base + i + 1));
                }
                for (const auto &vertex : polygon)
                    painter->PrimWriteVtx(screen(vertex.xy), vertex.uv, color);
            }
        painter->PopTexture();
    };
    // 1 image, ellipse, movie or camera quad. `inherited` is what the widgets around it multiply into every style.
    const auto drawImage = [&](const Sprite *sprite, const Sprite *mask, bool ellipse, const Frame &frame,
                               const ImagePlacement &placement, const LayerStyle &style, const TextParent &inherited,
                               const Frame *clipFrame) {
        const float alpha = style.colors[0][3];
        if (!pipeline || placement.empty() || !(alpha > 0.f))
            return;
        ImagePipeline::Command command{pipeline, mask ? mask->atlas->view.Get() : nullptr, {}};
        auto &job = command.constants;
        job.style = style;
        job.style.matrix = color_rows(inherited.matrix, style.matrix);
        for (unsigned i = 0; i < job.style.tint.size(); ++i)
            job.style.tint[i] *= inherited.tint[i];
        job.style.blend *= additive ? 0.f : inherited.blend;
        job.desaturate = inherited.desaturate;
        const auto row = [](const std::array<float, 3> &r) { return std::array<float, 4>{r[0], r[1], r[2], 0.f}; };
        job.imageX = row(placement.image.x);
        job.imageY = row(placement.image.y);
        job.secondX = row(placement.second.x);
        job.secondY = row(placement.second.y);
        job.flags = placement.flags;
        job.ellipse = ellipse;
        auto texture = ImGui::GetIO().Fonts->TexRef;
        if (sprite)
        {
            const auto &image = sprite->image;
            texture = reinterpret_cast<ImTextureID>(sprite->atlas->view.Get());
            job.sources |= ImagePipeline::hasImage;
            if (ImagePipeline::encoded_texels(sprite->atlas->format))
                job.sources |= ImagePipeline::encodedImage;
            job.imageBounds = ImagePipeline::bounds(image);
            if (sprite->movie)
            {
                command.movie = sprite->movie.get();
                job.sources |= ImagePipeline::moviePlanes;
                if (sprite->movie->planes[3].view)
                    job.sources |= ImagePipeline::movieCoverage;
            }
            const auto &record = sprite->record;
            job.record = {record.offset[0], record.offset[1], record.scale[0], record.scale[1]};
            // Stretched border: its size follows the drawn pixels, down to a minimum.
            const auto &border = image.slices;
            job.cuts = {border[0], border[1], border[2], border[3]};
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                const float pixels = axis ? placement.pixels.y : placement.pixels.x;
                const float size = std::max(pixels * border[4 + axis], border[6 + axis]);
                const bool cut = border[axis] != 0.f || border[2 + axis] != 0.f;
                job.stretch[axis] = size;
                job.stretch[2 + axis] = cut && std::isfinite(size) && size > 0.f;
            }
        }
        if (mask)
        {
            job.sources |= ImagePipeline::hasMask;
            if (ImagePipeline::encoded_texels(mask->atlas->format))
                job.sources |= ImagePipeline::encodedMask;
            job.maskBounds = ImagePipeline::bounds(mask->image);
        }
        // Antialiased edges move out by the engine's rui_padDist of 0.7 pixels, where they fade to 0.
        const ImVec2 x{frame.x.x * canvas.x, frame.x.y * canvas.y}, y{frame.y.x * canvas.x, frame.y.y * canvas.y};
        const float area = std::abs(x.x * y.y - x.y * y.x);
        const float padX = .7f * length(y) / area, padY = .7f * length(x) / area;
        const auto pad = [&](unsigned edge, float by) {
            return placement.flags & image_flags::edges << edge ? 0.f : by;
        };
        const float left = placement.range[0] - pad(0, padX), right = placement.range[2] + pad(1, padX);
        const float top = placement.range[1] - pad(2, padY), bottom = placement.range[3] + pad(3, padY);
        drawLinear(true);
        painter->AddCallback(ImagePipeline::bind, &command, sizeof(command));
        drawSurfaceImage(texture,
                         {frame.at(left, top), frame.at(right, top), frame.at(right, bottom), frame.at(left, bottom)},
                         {ImVec2{left, top}, {right, top}, {right, bottom}, {left, bottom}}, IM_COL32_WHITE, clipFrame);
        painter->AddCallback(ImagePipeline::unbind, nullptr);
        painter->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    };
    const auto drawLayer = [&](const auto &self, const Layer &layer, bool selected, const TextParent &inherited,
                               const Frame *outerClip) -> void {
        if (!selected && (layer.missingGeometry || (!preview.unresolved && !layer.ready)))
            return;
        // A nested widget keeps the clip of the widget around it instead of its own.
        const auto *clipFrame = outerClip ? outerClip : layer.clipFrame ? &*layer.clipFrame : nullptr;
        if (!layer.children.empty())
        {
            TextParent below;
            below.matrix = color_rows(inherited.matrix, layer.style.matrix);
            for (unsigned i = 0; i < below.tint.size(); ++i)
                below.tint[i] = inherited.tint[i] * layer.style.tint[i];
            below.blend = inherited.blend * layer.style.blend;
            below.desaturate = inherited.desaturate;
            for (const auto &child : layer.children)
                self(self, child, false, below, clipFrame);
            if (!selected)
                return;
        }
        const auto &frame = layer.frame;
        ImVec2 quad[]{screen(frame.at(0, 0)), screen(frame.at(1, 0)), screen(frame.at(1, 1)), screen(frame.at(0, 1))};
        const auto tint = layer.color.value_or(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const auto outline = [&] {
            const auto color = ImGui::ColorConvertFloat4ToU32(rsr::mix_tool_color(
                ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), {tint.x, tint.y, tint.z, 1.f}, .6f));
            drawLinear(false);
            painter->AddPolyline(quad, 4, color, ImDrawFlags_Closed, selected ? 2.f : 1.f);
        };
        if (!projection && selected && frame.x.x * frame.y.y - frame.x.y * frame.y.x > 0)
        {
            drawLinear(false);
            painter->AddConvexPolyFilled(quad, 4, ImGui::ColorConvertFloat4ToU32({tint.x, tint.y, tint.z, .16f}));
        }
        const bool shape = layer.type == 2 && layer.ready;
        if (layer.sprite || shape)
        {
            auto style = layer.style;
            const auto color = layer.color.value_or(ImVec4{1.f, 1.f, 1.f, 1.f});
            style.colors[0] = {color.x, color.y, color.z, color.w};
            auto placement = layer.placement;
            if (layer.screenImage)
                placement.image = Affine::of(frame);
            drawImage(layer.sprite ? &*layer.sprite : nullptr, layer.mask ? &*layer.mask : nullptr, layer.type == 2,
                      frame, placement, style, inherited, clipFrame);
        }
        const bool hasText = !layer.text.empty();
        if (!projection && !layer.sprite && !shape && (!hasText || selected))
            outline();
        if (!hasText)
            return;
        if (layer.textLayout && pipeline)
        {
            // Images inside the text lie under it: the ones that frame a span are drawn behind that span.
            for (const auto &item : layer.inlineSprites)
            {
                const ImVec2 from{item.min.x / layer.textPixels.x, item.min.y / layer.textPixels.y};
                const ImVec2 to{item.max.x / layer.textPixels.x, item.max.y / layer.textPixels.y};
                const Frame box{frame.at(from.x, from.y), times(frame.x, to.x - from.x), times(frame.y, to.y - from.y)};
                ImagePlacement placement;
                placement.pixels = minus(item.max, item.min);
                // Drawn where the image has texels, without edge antialiasing and without the image's own flags.
                placement.range = item.sprite.record.bounds;
                placement.flags = image_flags::edges * 15;
                auto style = item.style;
                if (layer.revealText && !(style.colors[0][3] > 0.f))
                    style.colors[0][3] = 1.f;
                drawImage(&item.sprite, nullptr, false, box, placement, style, inherited, clipFrame);
            }
            TextOptions options;
            options.parent = inherited;
            options.displayEncoded = false;
            options.forceVisible = layer.revealText;
            const auto run = build_text(*layer.textLayout, layer.textPixels, options);
            if (run.segments.empty())
                return;
            drawLinear(true);
            draw_text(*painter, run, frame,
                      [&](ImTextureID texture, const std::array<ImVec2, 4> &xy, const std::array<ImVec2, 4> &uv,
                          ImU32 color) { drawSurfaceImage(texture, xy, uv, color, clipFrame); });
            return;
        }
        // Stand-in for a font the preview could not load, in the interface font.
        drawLinear(false);
        const ImVec2 corner{std::min({quad[0].x, quad[1].x, quad[2].x, quad[3].x}),
                            std::min({quad[0].y, quad[1].y, quad[2].y, quad[3].y})};
        const auto size = std::isfinite(layer.textHeight) && layer.textHeight > 0 ? layer.textHeight * scale
                                                                                  : ImGui::GetFontSize();
        const auto textColor = ImGui::ColorConvertFloat4ToU32(layer.color.value_or(ImVec4{1, 1, 1, 1}));
        std::optional<ImVec4> bounds;
        if (clipFrame)
        {
            const auto &c = *clipFrame;
            const ImVec2 corners[]{screen(c.at(0, 0)), screen(c.at(1, 0)), screen(c.at(1, 1)), screen(c.at(0, 1))};
            bounds = ImVec4{std::min({corners[0].x, corners[1].x, corners[2].x, corners[3].x}),
                            std::min({corners[0].y, corners[1].y, corners[2].y, corners[3].y}),
                            std::max({corners[0].x, corners[1].x, corners[2].x, corners[3].x}),
                            std::max({corners[0].y, corners[1].y, corners[2].y, corners[3].y})};
        }
        painter->AddText(ImGui::GetFont(), size, corner, textColor, layer.text.c_str(), nullptr, 0.f,
                         bounds ? &*bounds : nullptr);
    };
    TextParent widget;
    widget.desaturate = preview.canDesaturate && preview.desaturate ? 1.f : 0.f;
    for (std::size_t i = 0; i < preview.layers.size(); ++i)
    {
        const bool selected = preview.selectedJob == static_cast<int>(i);
        if (preview.selectedJob < 0 || selected)
            drawLayer(drawLayer, preview.layers[i], selected, widget, nullptr);
    }
    drawLinear(false);
}

bool preview_ready(const Preview &preview)
{
    return !preview.loading && preview.error.empty() && std::isfinite(preview.width) &&
           std::isfinite(preview.height) && preview.width > 0.f && preview.height > 0.f;
}

// Inputs, options and warnings for a side panel beside the canvas `draw` fills. `standalone` is a preview without an
// overlay, projection or surrounding text.
void draw_options(Preview &preview, const std::function<void(PreviewAction)> &change, bool standalone)
{
    if (!preview_ready(preview))
        return;
    // Fields leave room for their label, whatever the panel's width.
    const auto fieldFor = [](const std::string &label) {
        ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 4.f, ImGui::GetContentRegionAvail().x -
                                                                         ImGui::CalcTextSize(label.c_str()).x -
                                                                         ImGui::GetStyle().ItemInnerSpacing.x));
    };
    const bool hasTextJobs = std::any_of(preview.layers.begin(), preview.layers.end(),
                                         [](const Layer &layer) { return layer.type == 0 && layer.input.has_value(); });
    const auto editText = [&](const Layer &layer) {
        auto &content = preview.textOverrides[*layer.input];
        ImGui::PushID(static_cast<int>(layer.index));
        const auto label = "Job " + std::to_string(layer.index + 1);
        fieldFor(label);
        const auto hint = layer.text.empty() ? "Enter preview text" : layer.text.c_str();
        if (ImGui::InputTextWithHint(label.c_str(), hint, &content))
            change({PreviewAction::Kind::SampleText, *layer.input, content});
        ImGui::PopID();
    };
    const auto drawInputs = [&] {
        if (preview.liveState.empty() && standalone &&
            ImGui::Checkbox("Use sample numbers", &preview.dummyNumbers))
            change({PreviewAction::Kind::DummyNumbers, static_cast<unsigned>(preview.dummyNumbers)});
        if (!preview.numericSamples.empty() && ImGui::TreeNodeEx("Sample numbers", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (auto &[offset, sample] : preview.numericSamples)
            {
                ImGui::PushID(static_cast<int>(offset));
                const auto label =
                    sample.name.empty() ? sample.kind + "   byte " + std::to_string(offset) : sample.name;
                fieldFor(label);
                if (auto *integer = std::get_if<int>(&sample.value))
                {
                    if (sample.kind == "Boolean")
                    {
                        bool value = *integer != 0;
                        if (ImGui::Checkbox(label.c_str(), &value))
                        {
                            *integer = value ? 1 : 0;
                            change({PreviewAction::Kind::SampleNumber, offset, {}, *integer});
                        }
                    }
                    else if (ImGui::InputInt(label.c_str(), integer))
                    {
                        change({PreviewAction::Kind::SampleNumber, offset, {}, *integer});
                    }
                }
                else if (auto *number = std::get_if<float>(&sample.value))
                {
                    if (ImGui::InputFloat(label.c_str(), number, 0.f, 0.f, "%.6g") && std::isfinite(*number))
                        change({PreviewAction::Kind::SampleNumber, offset, {}, {}, *number});
                }
                else
                {
                    auto &channels = std::get<std::vector<float>>(sample.value);
                    const bool changed = channels.size() == 3 ? ImGui::ColorEdit3(label.c_str(), channels.data())
                                                              : ImGui::ColorEdit4(label.c_str(), channels.data());
                    if (changed)
                        change({PreviewAction::Kind::SampleNumber, offset, {}, {}, 0.f, channels});
                }
                ImGui::PopID();
            }
            if (std::any_of(preview.numericSamples.begin(), preview.numericSamples.end(),
                            [](const auto &row) { return !row.second.role.empty(); }) &&
                ImGui::Checkbox("Share counter samples across widgets", &preview.linkCounters))
                change({PreviewAction::Kind::LinkCounters, static_cast<unsigned>(preview.linkCounters)});
            if (ImGui::SmallButton("Reset sample numbers"))
                change({PreviewAction::Kind::ResetSampleNumbers});
            ImGui::TreePop();
        }
        if (hasTextJobs && ImGui::TreeNode("Preview text"))
        {
            for (const auto &layer : preview.layers)
                if (layer.type == 0 && layer.input)
                    editText(layer);
            ImGui::TreePop();
        }
    };
    /* An option that changes the preview returns, and nothing after it depends on this frame. */
    const auto drawControls = [&] {
        ImGui::TextDisabled("Static preview");
        if (preview.samplePalette)
            ImGui::TextDisabled("Sample palette");
        if (preview.callbackTextSample)
            ImGui::TextDisabled("Sample Text");
        if (preview.liveState.empty() && std::any_of(preview.layers.begin(), preview.layers.end(), [](const Layer &layer) {
                return layer.type == 0 && (!layer.ready || layer.dummyText);
            }))
        {
            if (ImGui::Checkbox("Fill missing text with samples", &preview.dummyText))
                change({PreviewAction::Kind::DummyText, static_cast<unsigned>(preview.dummyText)});
        }
        if (!preview.pendingDirectories.empty())
            ImGui::TextDisabled("Finding dependencies…");
        ImGui::TextDisabled("%u images, %u masks", preview.imageCount, preview.maskCount);
        ImGui::TextDisabled("%u text jobs, %u nested", preview.textCount, preview.nestedCount);
        if (preview.runtimeLayers)
            ImGui::TextDisabled("%u need inputs", preview.runtimeLayers);
        if (preview.nativeFontJobs)
            ImGui::TextDisabled("%u text jobs use native FONT atlases", preview.nativeFontJobs);
        if (preview.missingGeometry)
            ImGui::TextDisabled("%u jobs have unavailable or degenerate transforms", preview.missingGeometry);

        if (!preview.layers.empty())
        {
            const auto label = [](const Layer &layer) {
                return std::to_string(layer.index + 1) + "   " +
                       (layer.sceneTexture ? "Scene texture" : jobFormats[layer.type].label);
            };
            ImGui::SetNextItemWidth(-FLT_MIN);
            const auto title = preview.selectedJob < 0
                                   ? std::string("All jobs")
                                   : label(preview.layers[static_cast<std::size_t>(preview.selectedJob)]);
            if (ImGui::BeginCombo("##preview-job", title.c_str()))
            {
                if (ImGui::Selectable("All jobs", preview.selectedJob < 0))
                    preview.selectedJob = -1;
                for (std::size_t i = 0; i < preview.layers.size(); ++i)
                    if (ImGui::Selectable(label(preview.layers[i]).c_str(), preview.selectedJob == static_cast<int>(i)))
                        preview.selectedJob = static_cast<int>(i);
                ImGui::EndCombo();
            }
        }
        if (preview.runtimeLayers)
            ImGui::Checkbox("Show unresolved job bounds", &preview.unresolved);
        if (ImGui::Button("Add resource package…"))
        {
            const auto package = pick();
            if (!package.empty())
                change({PreviewAction::Kind::Package, 0, package});
            return;
        }
        tip("Add an RPAK or a directory VPK to resolve referenced images.");
        if (ImGui::Button("Capture running game"))
        {
            change({PreviewAction::Kind::CaptureLive});
            return;
        }
        if (ImGui::Button("Open captured state…"))
        {
            const auto snapshot = pick();
            if (!snapshot.empty())
                change({PreviewAction::Kind::LoadLive, 0, snapshot});
            return;
        }
        if (!preview.liveState.empty())
        {
            if (ImGui::Button("Clear capture"))
            {
                change({PreviewAction::Kind::ClearLive});
                return;
            }
        }
        if (!preview.liveNotice.empty())
            ImGui::TextWrapped("%s", preview.liveNotice.c_str());
        if (preview.imageCount && standalone)
        {
            if (ImGui::Checkbox("Additive image preview", &preview.additiveBlend))
                preview.additiveBlendOverride = preview.additiveBlend;
            tip("Use additive blending for images displayed on emissive surfaces. Black pixels contribute no light.");
        }
        if (preview.canDesaturate)
        {
            ImGui::Checkbox("Without colour", &preview.desaturate);
            tip("Show the widget in grey, as the game does on some of its UI layers when gfx_desaturate_force is 1.");
        }
        if (!preview.arguments.empty() && ImGui::CollapsingHeader("Callback inputs"))
        {
            for (auto &argument : preview.arguments)
            {
                ImGui::PushID(static_cast<int>(argument.offset));
                const auto label = argument.kind + "   slot " + std::to_string(argument.slot);
                fieldFor(label);
                bool apply = false;
                if (auto *number = std::get_if<int>(&argument.value))
                {
                    ImGui::InputInt(label.c_str(), number);
                    apply = ImGui::IsItemDeactivatedAfterEdit();
                    if (apply)
                        change({PreviewAction::Kind::Argument, argument.offset, {}, *number});
                }
                else
                {
                    auto &text = std::get<std::string>(argument.value);
                    apply = ImGui::InputText(label.c_str(), &text, ImGuiInputTextFlags_EnterReturnsTrue);
                    if (apply)
                        change({PreviewAction::Kind::Argument, argument.offset, text});
                }
                ImGui::PopID();
                if (apply)
                    return;
            }
        }
        if (preview.selectedJob >= 0)
        {
            const auto &layer = preview.layers[static_cast<std::size_t>(preview.selectedJob)];
            if (!layer.ready && !layer.unresolvedInput.empty())
                ImGui::TextWrapped("Missing input  %s", layer.unresolvedInput.c_str());
            if (layer.missingGeometry)
                ImGui::TextDisabled("No transform: fallback canvas");
            if (layer.renderTarget)
            {
                ImGui::Text("Native render-target slot %u", *layer.renderTarget);
                fieldFor("Plane");
                ImGui::SliderInt("Plane", &preview.capturePlane, 0, resource::rui_scene::target_planes - 1);
                if (ImGui::Button("Capture live slot"))
                {
                    change({PreviewAction::Kind::NativeTargetCapture, *layer.renderTarget, {}, preview.capturePlane});
                    return;
                }
                const auto requested = preview.requestedTargets.find(*layer.renderTarget);
                const auto live = preview.nativePlanes.find(*layer.renderTarget);
                if (live != preview.nativePlanes.end() && requested != preview.requestedTargets.end())
                {
                    const auto &atlas = *live->second.atlas;
                    ImGui::TextDisabled("Engine slot %u, plane %u (%u × %u)", *layer.renderTarget, requested->second,
                                        atlas.width, atlas.height);
                    if (requested->second != 0)
                    {
                        const float w = ImGui::GetContentRegionAvail().x;
                        if (w > 0)
                            ImGui::Image(reinterpret_cast<ImTextureID>(atlas.view.Get()),
                                         {w, w * float(atlas.height) / std::max(1u, atlas.width)});
                    }
                }
                else if (requested != preview.requestedTargets.end())
                {
                    ImGui::TextDisabled("No texture");
                }
                if (ImGui::Button("Assign slot image..."))
                {
                    const auto image = pick();
                    if (!image.empty())
                        change({PreviewAction::Kind::RenderTargetFile, *layer.renderTarget, image});
                    return;
                }
                if (preview.hasCapturedScene)
                {
                    if (ImGui::Button("Assign captured scene"))
                    {
                        change({PreviewAction::Kind::RenderTargetCapture, *layer.renderTarget});
                        return;
                    }
                }
            }
            if (layer.type == 0 && layer.input)
            {
                ImGui::PushID("selected preview text");
                editText(layer);
                ImGui::PopID();
            }
            if ((layer.sceneTexture || layer.type == 3 || layer.type == 4) && layer.input)
            {
                if (preview.targetJob != preview.selectedJob)
                {
                    preview.targetJob = preview.selectedJob;
                    preview.targetName = layer.targetName;
                }
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##target-texture", "RPAK texture path or GUID", &preview.targetName);
                if (ImGui::Button(layer.sceneTexture ? "Bind scene texture" : "Bind target texture"))
                {
                    change({PreviewAction::Kind::Target, *layer.input, preview.targetName});
                    return;
                }
            }
            if (layer.type >= 1 && layer.type <= 4 && layer.input)
            {
                if (ImGui::Button("Use local image…"))
                {
                    const auto image = pick();
                    if (!image.empty())
                        change({PreviewAction::Kind::SceneFile, *layer.input, image});
                    return;
                }
            }
            if (layer.maskInput && layer.maskInput != layer.input)
            {
                if (ImGui::Button("Use local mask…"))
                {
                    const auto image = pick();
                    if (!image.empty())
                        change({PreviewAction::Kind::SceneFile, *layer.maskInput, image});
                    return;
                }
            }
            if (layer.type == 5 && layer.input)
            {
                if (ImGui::Button("Attach nested control…"))
                {
                    const auto child = pick();
                    if (!child.empty())
                        change({PreviewAction::Kind::Child, *layer.input, child});
                    return;
                }
            }
        }
    };
    if (standalone && !preview.layers.empty())
    {
        bool fit = preview.fitVisibleJobs.value_or(true);
        if (ImGui::Checkbox("Fit visible jobs", &fit))
            preview.fitVisibleJobs = fit;
        tip("Fill the preview with what the RUI draws. Off shows its whole canvas.");
    }
    if (preview.additiveBlend && !use_additive_preview(preview))
        ImGui::TextDisabled("Alpha blending used");
    if (preview.jobCount == 0)
        ImGui::TextDisabled("This widget contains no render jobs.");
    else if (preview.runtimeLayers || preview.missingGeometry)
        ImGui::TextWrapped("Some jobs need game inputs");
    if (standalone)
        drawInputs();
    drawControls();
    draw_dependency_warnings(preview); // last, because it can be long
}

// Fills the available space with the RUI, centred, with its aspect kept. Its controls are in `draw_options`.
void draw(Preview &preview, const CanvasOverlay &overlay = {}, const Projection *projection = nullptr,
          const InlinePreview *inlineContext = nullptr)
{
    if (!preview_ready(preview))
    {
        const auto message = preview.loading          ? std::string("Resolving native RUI resources...")
                             : !preview.error.empty() ? "Preview unavailable. " + preview.error
                                                      : std::string("This RUI has no canvas size.");
        ImGui::TextWrapped("%s", message.c_str());
        return;
    }
    const bool additive = use_additive_preview(preview);
    ImVec2 contentMin{0.f, 0.f}, contentMax{1.f, 1.f};
    if (!projection && !overlay && !inlineContext)
    {
        ContentBounds content;
        const auto bounds = [&](const auto &self, const Layer &layer) -> void {
            if (!layer_draws(layer, additive))
                return;
            if (!layer.children.empty())
            {
                for (const auto &child : layer.children)
                    self(self, child);
                return;
            }
            const auto &frame = layer.frame;
            const auto p0 = frame.at(0, 0), p1 = frame.at(1, 0);
            const auto p2 = frame.at(1, 1), p3 = frame.at(0, 1);
            const ImVec2 low{std::min({p0.x, p1.x, p2.x, p3.x}), std::min({p0.y, p1.y, p2.y, p3.y})};
            const ImVec2 high{std::max({p0.x, p1.x, p2.x, p3.x}), std::max({p0.y, p1.y, p2.y, p3.y})};
            if (!finite(low) || !finite(high))
                return;
            content.include({std::max(-8.f, low.x), std::max(-8.f, low.y)}, {std::min(9.f, high.x), std::min(9.f, high.y)});
        };
        for (std::size_t i = 0; i < preview.layers.size(); ++i)
            if (preview.selectedJob < 0 || preview.selectedJob == static_cast<int>(i))
                bounds(bounds, preview.layers[i]);
        if (content.any() && preview.fitVisibleJobs.value_or(true))
        {
            const auto [low, high] = content.area();
            const ImVec2 padding{.02f * (high.x - low.x), .02f * (high.y - low.y)};
            contentMin = minus(low, padding);
            contentMax = plus(high, padding);
        }
    }
    const auto extent = minus(contentMax, contentMin);
    const auto available = ImGui::GetContentRegionAvail();
    const auto start = ImGui::GetCursorScreenPos();
    auto *painter = ImGui::GetWindowDrawList();
    const float aspect = preview.width * extent.x / (preview.height * extent.y);
    preview.framedAspect = aspect;
    float width = 0.f, height = 0.f;
    ImVec2 origin{};
    if (inlineContext)
    {
        // The line of text and its RUI grow together to fill the pane.
        const float line = ImGui::GetFrameHeight() * 1.4f, gap = 4.f;
        const auto natural = [&](const std::string &words) {
            return words.empty() ? 0.f : ImGui::CalcTextSize(words.c_str()).x + gap * 2.f;
        };
        float before = natural(inlineContext->before), after = natural(inlineContext->after);
        const float whole = before + line * aspect + after;
        const float grow = std::max(1.f, std::min(available.x / whole, available.y / line));
        if (available.x < whole)
        {
            before = std::min(before, std::max(0.f, available.x) * .35f);
            after = std::min(after, std::max(0.f, available.x) * .35f);
        }
        before *= grow;
        after *= grow;
        height = std::max(1.f, std::min(line * grow, (available.x - before - after) / aspect));
        width = height * aspect;
        origin = {start.x + before + std::max(0.f, available.x - before - width - after) * .5f,
                  start.y + std::max(0.f, available.y - height) * .5f};
        ImGui::Dummy({std::max(1.f, available.x), std::max(height, available.y)});
        const float size = ImGui::GetFontSize() * grow, y = origin.y + (height - size) * .5f;
        const auto color = ImGui::GetColorU32(ImGuiCol_Text);
        const auto words = [&](const std::string &text, float left, float right) {
            if (text.empty())
                return;
            painter->PushClipRect({left, y}, {right, y + size}, true);
            painter->AddText(ImGui::GetFont(), size, {left, y}, color, text.c_str());
            painter->PopClipRect();
        };
        words(inlineContext->before, origin.x - before, origin.x - gap * grow);
        words(inlineContext->after, origin.x + width + gap * grow, origin.x + width + after);
    }
    else
    {
        height = std::max(1.f, std::min(available.y, available.x / aspect));
        width = std::max(1.f, height * aspect);
        origin = {start.x + std::max(0.f, available.x - width) * .5f,
                  start.y + std::max(0.f, available.y - height) * .5f};
    }
    const float scale = width / (preview.width * extent.x);
    const ImVec2 end{origin.x + width, origin.y + height};
    bool canvasHovered = false;
    if (overlay)
    {
        ImGui::SetCursorScreenPos(origin);
        ImGui::InvisibleButton("Editable image canvas", {width, height});
        canvasHovered = ImGui::IsItemHovered();
    }
    else if (!inlineContext)
        ImGui::Dummy({std::max(1.f, available.x), std::max(1.f, available.y)});
    // A projected RUI has its own shape, so it gets the whole pane.
    const ImVec2 paneLow = projection ? start : origin;
    const ImVec2 paneHigh = projection ? ImVec2{start.x + available.x, start.y + available.y} : end;
    painter->PushClipRect(paneLow, paneHigh, true);
    painter->AddRectFilled(paneLow, paneHigh, ImGui::GetColorU32(ImGuiCol_WindowBg));
    painter->AddRect(paneLow, paneHigh, ImGui::GetColorU32(ImGuiCol_Border));
    const auto firstVertex = painter->VtxBuffer.Size;
    paint_layers(preview, painter, origin, scale, contentMin, additive, projection, width, height);
    if (projection)
    {
        ImVec2 lo{INFINITY, INFINITY}, hi{-INFINITY, -INFINITY};
        constexpr unsigned samples = 24;
        for (unsigned ix = 0; ix <= samples; ++ix)
        {
            for (unsigned iy = 0; iy <= samples; ++iy)
            {
                const auto point = projection->project(float(ix) / samples, float(iy) / samples);
                lo = {std::min(lo.x, point.x), std::min(lo.y, point.y)};
                hi = {std::max(hi.x, point.x), std::max(hi.y, point.y)};
            }
        }
        const auto span = minus(hi, lo);
        if (finite(span) && span.x > 1e-5f && span.y > 1e-5f)
        {
            preview.framedAspect = span.x / span.y;
            const float margin = ImGui::GetStyle().ItemSpacing.x;
            const ImVec2 room = minus(paneHigh, paneLow);
            const float fit = std::min(std::max(1.f, room.x - margin * 2.f) / span.x,
                                       std::max(1.f, room.y - margin * 2.f) / span.y);
            const auto center =
                ImVec2{paneLow.x + (room.x - fit * span.x) * .5f, paneLow.y + (room.y - fit * span.y) * .5f};
            const auto fitPoint = [&](float u, float v) {
                return plus(center, times(minus(projection->project(u, v), lo), fit));
            };
            for (int i = firstVertex; i < painter->VtxBuffer.Size; ++i)
            {
                auto &vertex = painter->VtxBuffer[i].pos;
                vertex = fitPoint((vertex.x - origin.x) / width, (vertex.y - origin.y) / height);
            }
            const auto line = ImGui::GetColorU32(ImGuiCol_Border);
            for (unsigned i = 0; i < samples; ++i)
            {
                const float a = float(i) / samples, b = float(i + 1) / samples;
                painter->AddLine(fitPoint(a, 0), fitPoint(b, 0), line);
                painter->AddLine(fitPoint(a, 1), fitPoint(b, 1), line);
                painter->AddLine(fitPoint(0, a), fitPoint(0, b), line);
                painter->AddLine(fitPoint(1, a), fitPoint(1, b), line);
            }
        }
    }
    if (overlay)
        overlay(*painter, origin, end, canvasHovered);
    painter->PopClipRect();
}

} // namespace native_rui_preview
