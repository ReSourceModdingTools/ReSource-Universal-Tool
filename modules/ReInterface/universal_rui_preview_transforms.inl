namespace native_rui_preview
{

ImVec2 plus(ImVec2 a, ImVec2 b)
{
    return {a.x + b.x, a.y + b.y};
}
ImVec2 minus(ImVec2 a, ImVec2 b)
{
    return {a.x - b.x, a.y - b.y};
}
ImVec2 times(ImVec2 value, float scale)
{
    return {value.x * scale, value.y * scale};
}
float length(ImVec2 value)
{
    return std::hypot(value.x, value.y);
}
bool finite(ImVec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

struct Frame
{
    ImVec2 origin{}, x{1.f, 0.f}, y{0.f, 1.f};
    bool available = true;
    ImVec2 at(float u, float v) const { return plus(origin, plus(times(x, u), times(y, v))); }
};

float value(const Layout &layout, unsigned offset)
{
    if (const auto found = layout.scalars.find(offset); found != layout.scalars.end())
        return found->second;
    if (offset > layout.defaultsSize || layout.defaultsSize - offset < 4)
        return std::numeric_limits<float>::quiet_NaN();
    return std::bit_cast<float>(View{layout.defaults}.u32(offset));
}

Frame anchored(ImVec2 point, ImVec2 x, ImVec2 y, float u, float v)
{
    const auto origin = minus(point, plus(times(x, u), times(y, v)));
    return {origin, x, y, finite(origin) && finite(x) && finite(y)};
}

struct TransformResult
{
    std::vector<Frame> frames;
    unsigned skipped = 0;
    // A three-anchor basis was not finite. The engine then drops the whole widget for this frame (instance+0x49).
    bool suppressed = false;
    // Every bounds query in the order it ran: {first, end, origin} and the engine's return lanes {w, w, h, h}.
    std::vector<std::pair<std::array<unsigned, 3>, std::array<float, 4>>> measured;
};

struct TransformDimensions
{
    std::optional<ImVec2> pixels;
    std::optional<std::array<unsigned, 3>> bounds;
    bool inferredFromText = false;
    // The four floats the callback stored in this transform's size record, when it stored numbers.
    std::optional<std::array<float, 4>> record;
    // Transform byte offset the callback had run up to when it asked for `bounds`; at first use when not recorded.
    std::optional<std::size_t> measuredAt;
};

// Each run-transforms call the callback made, in order: {end byte in the program, pixel-space call}.
using TransformRuns = std::vector<std::pair<std::size_t, bool>>;

// The engine's transform arithmetic (S3), kept lane for lane: the same SSE
// operations in the same order, including the reciprocal estimates, so results round exactly as they do in game.
namespace engine
{

// Basis lanes are {x.x, x.y, y.x, y.y}, origin lanes {x, y, x, y}, size lanes {width, width, height, height}.
struct State
{
    __m128 basis, origin, size;
    bool known = true;   // Every operand behind it is known; overflow is carried on exactly as the engine does.
    bool pixels = false; // Its units are pixels: a pixel-space call or a Reset parent.
};

__m128 mask(unsigned x, unsigned y, unsigned z, unsigned w)
{
    return _mm_castsi128_ps(_mm_setr_epi32(int(x), int(y), int(z), int(w)));
}
__m128 swap_halves(__m128 v)
{
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 0, 3, 2));
}
__m128 swap_pairs(__m128 v)
{
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
}
__m128 reversed(__m128 v)
{
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 1, 2, 3));
}
__m128 pairs(float a, float b)
{
    return _mm_setr_ps(a, a, b, b);
}
__m128 repeated(ImVec2 v)
{
    return _mm_setr_ps(v.x, v.y, v.x, v.y);
}
__m128 along(__m128 basis, __m128 uv)
{
    const auto product = _mm_mul_ps(uv, basis);
    return _mm_add_ps(swap_halves(product), product);
}
__m128 point(const State &frame, __m128 uv)
{
    return _mm_add_ps(along(frame.basis, uv), frame.origin);
}
// rcpps with one refinement, not a division.
__m128 reciprocal(__m128 v)
{
    const auto estimate = _mm_rcp_ps(v);
    const auto error = _mm_sub_ps(_mm_set1_ps(1.f), _mm_mul_ps(estimate, v));
    return _mm_add_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(error, error), error), estimate), estimate);
}
// A zero divisor gives a zero lane.
__m128 divide(__m128 value, __m128 divisor)
{
    return _mm_and_ps(_mm_div_ps(value, divisor), _mm_cmpneq_ps(_mm_setzero_ps(), divisor));
}
bool finite(__m128 v)
{
    const auto magnitude = _mm_andnot_ps(_mm_set1_ps(-0.f), v);
    return _mm_movemask_ps(_mm_cmplt_ps(magnitude, _mm_set1_ps(std::numeric_limits<float>::infinity()))) == 0xf;
}
void anchor(State &frame, __m128 position, __m128 pivot)
{
    frame.origin = _mm_sub_ps(position, along(frame.basis, pivot));
}

// `axes` holds the lengths of the panel's two axes.
__m128 fit(const State &parent, __m128 size, ImVec2 axes, bool height)
{
    const auto lengths = repeated(axes);
    const auto scaled = _mm_mul_ps(parent.basis, lengths);
    if (height)
    {
        const auto span = _mm_shuffle_ps(parent.size, parent.size, _MM_SHUFFLE(3, 3, 3, 3));
        const auto divisor = _mm_xor_ps(_mm_mul_ps(span, lengths), mask(0, 0x80000000u, 0, 0));
        return divide(_mm_mul_ps(size, _mm_shuffle_ps(scaled, scaled, _MM_SHUFFLE(3, 2, 2, 3))), divisor);
    }
    const auto span = _mm_shuffle_ps(parent.size, parent.size, _MM_SHUFFLE(0, 0, 0, 0));
    const auto divisor = _mm_xor_ps(_mm_mul_ps(span, lengths), mask(0, 0, 0x80000000u, 0));
    return divide(_mm_mul_ps(size, _mm_shuffle_ps(scaled, scaled, _MM_SHUFFLE(0, 1, 1, 0))), divisor);
}

__m128 between(__m128 delta, __m128 size, __m128 scale, ImVec2 a, ImVec2 b, bool keepScale)
{
    const auto tiny = _mm_set1_ps(std::numeric_limits<float>::min());
    const auto flip = mask(0, 0x80000000u, 0x80000000u, 0);
    const auto extent = _mm_mul_ps(scale, size);
    const auto normalized = _mm_mul_ps(size, repeated(b));
    const auto squares = _mm_mul_ps(extent, extent);
    const auto inverse = reciprocal(_mm_max_ps(tiny, _mm_add_ps(reversed(squares), squares)));
    const auto distance = _mm_mul_ps(delta, repeated(a));
    if (!keepScale)
    {
        const auto turned = _mm_mul_ps(_mm_mul_ps(distance, extent), inverse);
        return _mm_mul_ps(_mm_add_ps(_mm_xor_ps(reversed(turned), flip), turned), normalized);
    }
    const auto turned = _mm_mul_ps(extent, distance);
    const auto lengths = _mm_mul_ps(distance, distance);
    const auto ratio = _mm_max_ps(tiny, _mm_mul_ps(_mm_add_ps(reversed(lengths), lengths), inverse));
    const auto estimate = _mm_rsqrt_ps(ratio);
    const auto half = _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(ratio, _mm_set1_ps(.5f)), estimate), estimate);
    const auto root = _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(1.5f), half), estimate);
    const auto across = _mm_mul_ps(_mm_xor_ps(root, flip), reversed(turned));
    return _mm_mul_ps(_mm_mul_ps(_mm_add_ps(across, turned), inverse), normalized);
}

// Lane 0 is the cosine and lane 1 the sine of `turns`, from the engine's own polynomial.
__m128 cosine_sine(float turns)
{
    // Whole turns are dropped by truncation; anything outside int32 (or NaN) becomes no rotation.
    const float part =
        std::abs(turns) <= 2147483648.f ? turns - _mm_cvtss_f32(_mm_cvtepi32_ps(_mm_cvttps_epi32(_mm_set_ss(turns)))) : 0.f;
    auto x = _mm_mul_ps(_mm_add_ps(_mm_setr_ps(part, part, 0.f, 0.f), _mm_setr_ps(-.75f, 0.f, .25f, 0.f)),
                        _mm_set1_ps(4.f));
    const auto quadrant = _mm_cvtps_epi32(x);
    const auto sign = _mm_castsi128_ps(_mm_slli_epi32(_mm_and_si128(quadrant, _mm_set1_epi32(2)), 30));
    const auto even =
        _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(quadrant, _mm_set1_epi32(1)), _mm_setzero_si128()));
    x = _mm_sub_ps(x, _mm_cvtepi32_ps(quadrant));
    const auto square = _mm_mul_ps(x, x);
    const auto series = [&](std::array<unsigned, 4> bits) {
        auto sum = _mm_set1_ps(std::bit_cast<float>(bits[0]));
        for (unsigned i = 1; i < 4; ++i)
            sum = _mm_add_ps(_mm_mul_ps(sum, square), _mm_set1_ps(std::bit_cast<float>(bits[i])));
        return sum;
    };
    const auto odd = series({0x3a701c84u, 0xbcaae9ddu, 0x3e81e0f6u, 0xbe6f4f32u});
    const auto cosine = _mm_sub_ps(_mm_set1_ps(1.f), _mm_sub_ps(square, _mm_mul_ps(odd, square)));
    const auto sine =
        _mm_add_ps(_mm_mul_ps(series({0xbb96bda7u, 0x3da32ebcu, 0xbf255dd9u, 0x3f121fb5u}), x), x);
    return _mm_xor_ps(_mm_or_ps(_mm_andnot_ps(even, cosine), _mm_and_ps(sine, even)), sign);
}

void rotate(State &frame, float turns, __m128 pivot, ImVec2 a, ImVec2 b)
{
    const auto aspect =
        _mm_xor_ps(_mm_mul_ps(_mm_setr_ps(a.y, a.x, a.y, a.x), repeated(b)), mask(0x80000000u, 0, 0x80000000u, 0));
    const auto angle = cosine_sine(turns);
    const auto sine = _mm_shuffle_ps(angle, angle, _MM_SHUFFLE(1, 1, 1, 1));
    const auto cosine = _mm_shuffle_ps(angle, angle, _MM_SHUFFLE(0, 0, 0, 0));
    const auto turned = _mm_add_ps(_mm_mul_ps(_mm_mul_ps(swap_pairs(frame.basis), sine), aspect),
                                   _mm_mul_ps(cosine, frame.basis));
    frame.origin = _mm_add_ps(along(_mm_sub_ps(frame.basis, turned), pivot), frame.origin);
    frame.basis = turned;
}

// The target was built in the basis transform's own units.
// TF|2 turns the origin with the target's old basis lanes instead of the origin's own.
void apply(State &target, const State &basis, bool retail)
{
    const auto unit = _mm_mul_ps(
        reciprocal(_mm_max_ps(_mm_set1_ps(std::numeric_limits<float>::min()), basis.size)), basis.basis);
    const auto direct = _mm_shuffle_ps(unit, unit, _MM_SHUFFLE(3, 0, 3, 0));
    const auto crossed = _mm_shuffle_ps(unit, unit, _MM_SHUFFLE(1, 2, 1, 2));
    const auto turned = _mm_mul_ps(swap_pairs(target.basis), crossed);
    const auto moved = retail ? turned : _mm_mul_ps(swap_pairs(target.origin), crossed);
    target.basis = _mm_add_ps(turned, _mm_mul_ps(target.basis, direct));
    target.origin = _mm_add_ps(_mm_add_ps(moved, _mm_mul_ps(target.origin, direct)), basis.origin);
}

// Every operand is a 16-bit byte offset into the live instance, so one flat image serves them all without a lookup.
class Operands
{
    std::vector<std::uint8_t> bytes;

  public:
    void load(const Layout &layout)
    {
        bytes.assign(std::size_t(UINT16_MAX) + sizeof(float), 0xff); // All ones is NaN: not known in the preview.
        const auto known = std::min<std::size_t>({layout.defaults.size(), layout.defaultsSize, bytes.size()});
        std::copy_n(layout.defaults.begin(), known, bytes.begin());
        for (const auto &[offset, scalar] : layout.scalars)
            if (offset <= UINT16_MAX)
                std::memcpy(bytes.data() + offset, &scalar, sizeof scalar);
    }
    float operator[](unsigned offset) const
    {
        float result;
        std::memcpy(&result, bytes.data() + offset, sizeof result);
        return result;
    }
};

} // namespace engine

TransformResult evaluate(const Layout &layout, const std::map<unsigned, TransformDimensions> &native,
                         const TransformRuns &runs = {})
{
    using engine::State;
    const View code{layout.transforms};
    const auto semantic = [&](std::size_t offset) {
        const auto value = code.u8(offset);
        if (value >= transformWords.size())
            throw Error("This RUI uses a transform rule that is not known");
        return layout.retail ? retailTransformOrder[value] : unsigned(value);
    };

    // Kept between frames so a playing preview does not allocate per frame.
    thread_local engine::Operands operand;
    thread_local std::vector<State> states;
    thread_local std::vector<std::uint8_t> pixelSpace;
    operand.load(layout);
    states.clear();
    pixelSpace.clear();

    // Whether the call that ran an operation was a pixel-space one. TF|2 has no such call.
    const auto pixel_call = [&](std::size_t offset) -> std::optional<bool> {
        if (layout.retail)
            return false;
        for (const auto &[end, pixels] : runs)
            if (offset < end)
                return pixels;
        return {};
    };
    std::optional<bool> pixelCall;

    // Without recorded calls, groups that are measured or applied through a basis count as pixel space.
    const auto mark = [&](unsigned start, unsigned end) {
        if (start >= end)
            return;
        if (pixelSpace.size() < end)
            pixelSpace.resize(end);
        std::fill(pixelSpace.begin() + start, pixelSpace.begin() + end, std::uint8_t(1));
    };
    for (const auto &[index, item] : native)
        if (item.bounds && (*item.bounds)[1] <= UINT16_MAX)
            mark((*item.bounds)[0], (*item.bounds)[1]);
    for (std::size_t offset = 0; offset < layout.transforms.size();)
    {
        const auto op = semantic(offset++);
        if (static_cast<TransformOp>(op) == TransformOp::Reset)
            continue;
        const std::size_t count = code.u8(offset++), words = transformWords[op];
        if (!count)
            throw Error(rui_damaged("a transform group is empty"));
        code.require(offset, count * words * 2);
        if (static_cast<TransformOp>(op) == TransformOp::ApplyToRange)
            for (std::size_t i = 0; i < count; ++i)
                mark(code.u16(offset + i * 6 + 2), code.u16(offset + i * 6 + 4));
        offset += count * words * 2;
    }

    const ImVec2 canvas{layout.width, layout.height}, one{1.f, 1.f};
    const ImVec2 inverse{1.f / canvas.x, 1.f / canvas.y};
    const auto whole = _mm_setr_ps(1.f, 0.f, 0.f, 1.f);
    const auto canvasSize = engine::pairs(canvas.x, canvas.y);
    states.push_back({whole, _mm_setzero_ps(), canvasSize});
    states.push_back(states.front()); // Safe area: the canvas itself in the standalone viewport.
    {
        // Aspect-adjusted canvas.
        auto x = canvas.x * inverse.x, y = canvas.y * inverse.y;
        if (x > y)
            y /= x, x = 1.f;
        else
            x /= y, y = 1.f;
        const auto scale = engine::pairs(x, y);
        const auto half = _mm_set1_ps(.5f);
        states.push_back({_mm_setr_ps(x, 0.f, 0.f, y),
                          _mm_sub_ps(half, _mm_mul_ps(_mm_setr_ps(x, y, x, y), half)),
                          _mm_mul_ps(canvasSize, scale)});
    }

    TransformResult result;
    thread_local std::vector<std::pair<unsigned, __m128>> sizes; // Bounds already measured, by transform.
    sizes.clear();
    const auto bounds = [&](const std::array<unsigned, 3> &query) -> std::optional<__m128> {
        const auto [start, end, rebase] = query;
        if (start >= end || rebase > end || end > states.size())
            return {};
        const auto zero = _mm_setzero_ps();
        auto low = _mm_set1_ps(std::numeric_limits<float>::max()), high = _mm_sub_ps(zero, low);
        bool any = false;
        for (auto index = start; index < end; ++index)
        {
            const auto &box = states[index];
            if (!box.known)
                continue;
            any = true;
            const auto x = _mm_shuffle_ps(box.basis, box.basis, _MM_SHUFFLE(1, 0, 1, 0));
            const auto y = _mm_shuffle_ps(box.basis, box.basis, _MM_SHUFFLE(3, 2, 3, 2));
            low = _mm_min_ps(low, _mm_add_ps(_mm_add_ps(_mm_min_ps(x, zero), box.origin), _mm_min_ps(y, zero)));
            high = _mm_max_ps(high, _mm_add_ps(_mm_add_ps(_mm_max_ps(x, zero), box.origin), _mm_max_ps(y, zero)));
        }
        if (!any)
            return {};
        for (auto index = rebase; index < end; ++index)
            states[index].origin = _mm_sub_ps(states[index].origin, low);
        const auto extent = _mm_sub_ps(high, low);
        const auto size = _mm_shuffle_ps(extent, extent, _MM_SHUFFLE(3, 1, 2, 0));
        auto &entry = result.measured.emplace_back(query, std::array<float, 4>{});
        _mm_storeu_ps(entry.second.data(), size);
        return size;
    };
    // Bounds queries run between transform calls, so later transforms must not move what they measured.
    const auto measure_until = [&](std::size_t offset) {
        for (const auto &[index, item] : native)
            if (item.bounds && item.measuredAt && *item.measuredAt <= offset &&
                std::none_of(sizes.begin(), sizes.end(), [&](const auto &done) { return done.first == index; }))
                if (const auto size = bounds(*item.bounds))
                    sizes.emplace_back(index, *size);
    };
    const auto measured = [&](TransformOp op) -> std::optional<__m128> {
        const auto index = static_cast<unsigned>(states.size());
        const auto found = native.find(index);
        if (found == native.end())
            return {};
        const auto &item = found->second;
        if (item.record)
            return _mm_loadu_ps(item.record->data());
        if (item.inferredFromText && op != TransformOp::PixelSize)
            return {};
        if (!item.bounds)
            return item.pixels ? std::optional{engine::pairs(item.pixels->x, item.pixels->y)} : std::nullopt;
        const auto done =
            std::find_if(sizes.begin(), sizes.end(), [&](const auto &entry) { return entry.first == index; });
        return done != sizes.end() ? std::optional{done->second} : bounds(*item.bounds);
    };

    const State unavailable{_mm_setzero_ps(), _mm_setzero_ps(), canvasSize, false};
    const auto uv = [&](unsigned u, unsigned v) {
        return engine::pairs(operand[u], operand[v]);
    };
    const auto make = [&](TransformOp op, const std::array<unsigned, 15> &word) -> State {
        const auto known = measured(op);
        const auto source = word[0] < states.size() ? states[word[0]] : unavailable;
        State target = source;
        // Without a recovered size a transform keeps its parent's; a pixel-sized one is a single pixel.
        target.size = known.value_or(op == TransformOp::PixelSize ? _mm_set1_ps(1.f) : source.size);
        if (op == TransformOp::Copy)
            return target;
        // Word 0 is a parent; the anchor forms name a second at word 3 and the three-anchor basis a third at 6.
        for (unsigned i = 1; i < transformWords[static_cast<unsigned>(op)]; ++i)
            if (!(i == 3 && op > TransformOp::FitAspect) && !(i == 6 && op == TransformOp::ThreeAnchorBasis))
                target.known &= !std::isnan(operand[word[i]]);
        target.pixels =
            source.pixels || pixelCall.value_or(states.size() < pixelSpace.size() && pixelSpace[states.size()]);
        const bool unit = pixelCall.value_or(target.pixels);
        const auto a = unit ? one : canvas, b = unit ? one : inverse;
        const auto axisMask = engine::mask(~0u, 0, 0, ~0u);
        const auto first = engine::point(source, uv(word[1], word[2]));
        auto pivot = uv(word[3], word[4]);
        if (op <= TransformOp::FitAspect)
        {
            switch (op)
            {
            case TransformOp::PixelSize:
                target.basis = _mm_and_ps(_mm_mul_ps(target.size, engine::repeated(b)), axisMask);
                break;
            case TransformOp::ParentSize: {
                const auto squares = _mm_mul_ps(source.basis, source.basis);
                target.basis = _mm_and_ps(_mm_sqrt_ps(_mm_add_ps(engine::swap_pairs(squares), squares)), axisMask);
                break;
            }
            case TransformOp::Resize:
                target.basis = _mm_and_ps(_mm_mul_ps(_mm_div_ps(target.size, source.size), source.basis),
                                          _mm_cmpneq_ps(source.size, _mm_setzero_ps()));
                break;
            default: {
                const bool height = op == TransformOp::FitHeight ||
                                    (op == TransformOp::FitAspect && a.x * layout.height > a.y * layout.width);
                target.basis = engine::fit(source, target.size, canvas, height);
                break;
            }
            }
        }
        else
        {
            const auto secondParent = word[3] < states.size() ? states[word[3]] : unavailable;
            const auto delta = _mm_sub_ps(engine::point(secondParent, uv(word[4], word[5])), first);
            target.known &= secondParent.known;
            pivot = uv(word[6], word[7]);
            if (op == TransformOp::ThreeAnchorBasis)
            {
                const auto thirdParent = word[6] < states.size() ? states[word[6]] : unavailable;
                const auto third = _mm_sub_ps(engine::point(thirdParent, uv(word[7], word[8])), first);
                target.known &= thirdParent.known;
                pivot = uv(word[9], word[10]);
                const auto alongSecond = uv(word[14], word[13]), alongThird = uv(word[12], word[11]);
                target.basis = _mm_add_ps(_mm_mul_ps(delta, alongSecond), _mm_mul_ps(third, alongThird));
                result.suppressed |= !layout.retail && target.known && !engine::finite(target.basis);
            }
            else if (op == TransformOp::AxisBetweenAnchors)
                target.basis = _mm_mul_ps(delta, _mm_setr_ps(operand[word[8]], 0.f, 0.f, operand[word[9]]));
            else
                target.basis = engine::between(delta, target.size, uv(word[8], word[9]), a, b,
                                               op == TransformOp::SizeBetweenAnchors);
        }
        engine::anchor(target, first, pivot);
        return target;
    };
    const auto append = [&](const State &state) {
        if (states.size() >= UINT16_MAX)
            throw Error(rui_damaged("the number of transforms"));
        states.push_back(state);
    };

    for (std::size_t offset = 0; offset < layout.transforms.size();)
    {
        measure_until(offset);
        pixelCall = pixel_call(offset);
        const auto index = semantic(offset++);
        const auto op = static_cast<TransformOp>(index);
        if (op == TransformOp::Reset)
        {
            const auto size = measured(op).value_or(canvasSize);
            append({_mm_and_ps(size, engine::mask(~0u, 0, 0, ~0u)), _mm_setzero_ps(), size, true, true});
            continue;
        }
        const unsigned count = code.u8(offset++), words = transformWords[index];
        for (unsigned item = 0; item < count; ++item)
        {
            std::array<unsigned, 15> word{};
            for (unsigned i = 0; i < words; ++i, offset += 2)
                word[i] = code.u16(offset);
            if (op == TransformOp::Rotate)
            {
                if (word[0] >= states.size())
                    continue;
                auto &target = states[word[0]];
                for (unsigned i = 1; i < words; ++i)
                    target.known &= !std::isnan(operand[word[i]]);
                const bool unit = pixelCall.value_or(target.pixels);
                engine::rotate(target, operand[word[1]], uv(word[2], word[3]), unit ? one : canvas,
                               unit ? one : inverse);
            }
            else if (op == TransformOp::ApplyToRange)
            {
                const auto basis = word[0] < states.size() ? states[word[0]] : unavailable;
                const auto end = std::min<std::size_t>(word[2], states.size());
                for (std::size_t i = word[1]; i < end; ++i)
                {
                    auto &target = states[i];
                    engine::apply(target, basis, layout.retail);
                    target.pixels = basis.pixels;
                    target.known &= basis.known;
                }
            }
            else
                append(make(op, word));
        }
    }

    result.frames.reserve(states.size());
    for (auto &state : states)
    {
        if (!state.known || !engine::finite(state.basis) || !engine::finite(state.origin))
        {
            result.frames.push_back({{}, {}, {}, false});
            ++result.skipped;
            continue;
        }
        if (state.pixels) // Never applied to a basis: place it on the canvas in pixels.
        {
            state.basis = _mm_mul_ps(state.basis, engine::repeated(inverse));
            state.origin = _mm_mul_ps(state.origin, engine::repeated(inverse));
        }
        std::array<float, 4> basis, origin;
        _mm_storeu_ps(basis.data(), state.basis);
        _mm_storeu_ps(origin.data(), state.origin);
        result.frames.push_back({{origin[0], origin[1]}, {basis[0], basis[1]}, {basis[2], basis[3]}});
    }
    return result;
}

} // namespace native_rui_preview
