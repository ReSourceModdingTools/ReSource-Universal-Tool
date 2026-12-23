// Runtime payload for a generated classic v39 animated image bundle.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <memory>

struct Pose
{
    float x, y, w, h, angle, opacity;
};
struct Key
{
    float time;
    Pose pose;
    int easing;
};
// Postfix expression row: 0 constant, 1 time, 2 Squirrel argument, 3 operator.
// Operator ids follow OPCODES in modules/ReInterface/rui/rui_expression.py.
struct Op
{
    unsigned char code;
    unsigned short index;
    float value;
};
struct Binding
{
    unsigned field;
    const Op *ops;
    unsigned count;
};
struct Track
{
    unsigned layer;
    const Key *keys;
    unsigned count;
    bool loop;
    unsigned left, top, right, bottom, angle, pivot, alpha;
    const Binding *bindings;
    unsigned bindingCount;
};

RUI_TRACK_DEFINITIONS

struct Override
{
    bool active = false;
    Pose pose{};
};
static std::array<Override, std::size(tracks)> overrides{};
static SRWLOCK stateLock = SRWLOCK_INIT;
static long lastSequence = -1;
static long lastSeek = -1;
static bool playing = true;
static float elapsed = 0.f, previousClock = 0.f;
static bool hasClock = false;

static float mix(float a, float b, float t)
{
    return a + (b - a) * t;
}

static float apply_op(unsigned id, float a, float b, float c)
{
    constexpr float tau = 6.28318530717958647692f;
    switch (id)
    {
    case 0:
        return -a;
    case 1:
        return a == 0.f ? 1.f : 0.f;
    case 2:
        return a + b;
    case 3:
        return a - b;
    case 4:
        return a * b;
    case 5:
        return b != 0.f ? a / b : 0.f;
    case 6:
        return b != 0.f ? std::fmod(a, b) : 0.f;
    case 7:
        return std::pow(a, b);
    case 8:
        return a < b;
    case 9:
        return a <= b;
    case 10:
        return a > b;
    case 11:
        return a >= b;
    case 12:
        return a == b;
    case 13:
        return a != b;
    case 14:
        return a != 0.f && b != 0.f;
    case 15:
        return a != 0.f || b != 0.f;
    case 16:
        return std::sin(a);
    case 17:
        return std::cos(a);
    case 18:
        return std::tan(a);
    case 19:
        return std::asin(std::clamp(a, -1.f, 1.f));
    case 20:
        return std::acos(std::clamp(a, -1.f, 1.f));
    case 21:
        return std::atan(a);
    case 22:
        return std::atan2(a, b);
    case 23:
        return std::sqrt(std::max(0.f, a));
    case 24:
        return std::abs(a);
    case 25:
        return std::floor(a);
    case 26:
        return std::ceil(a);
    case 27:
        return std::floor(a + .5f);
    case 28:
        return a - std::floor(a);
    case 29:
        return float((a > 0.f) - (a < 0.f));
    case 30:
        return a * 57.2957795f;
    case 31:
        return a * .0174532925f;
    case 32:
        return std::exp(std::min(a, 80.f));
    case 33:
        return a > 0.f ? std::log(a) : 0.f;
    case 34:
        return std::pow(a, b);
    case 35:
        return std::min(a, b);
    case 36:
        return std::max(a, b);
    case 37:
        return b != 0.f ? std::fmod(a, b) : 0.f;
    case 38:
        return b >= a ? 1.f : 0.f;
    case 39:
        return std::max(b, std::min(c, a));
    case 40:
        return mix(a, b, c);
    case 41: {
        const float t = b == a ? float(c >= b) : std::clamp((c - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }
    case 42:
        return .5f + .5f * std::sin(a * tau);
    case 43:
        return 1.f - std::abs(2.f * (a - std::floor(a)) - 1.f);
    case 44:
        return a - std::floor(a);
    case 45:
        return a != 0.f ? b : c;
    default:
        return 0.f;
    }
}

static unsigned op_arity(unsigned id)
{
    if (id <= 1 || (id >= 16 && id <= 33 && id != 22) || (id >= 42 && id <= 44))
        return 1;
    if (id == 39 || id == 40 || id == 41 || id == 45)
        return 3;
    return 2;
}

static float evaluate(const Binding &binding, float seconds, const float *arguments)
{
    // Each row pushes at most one value, so the row count bounds the depth. Short expressions stay on
    // the stack; longer ones get an exact heap buffer instead of silently dropping operands.
    float local[64];
    std::unique_ptr<float[]> heap;
    float *stack = local;
    if (binding.count > std::size(local))
    {
        heap.reset(new float[binding.count]);
        stack = heap.get();
    }
    unsigned depth = 0;
    for (unsigned i = 0; i < binding.count; ++i)
    {
        const auto &op = binding.ops[i];
        if (op.code == 0)
        {
            stack[depth++] = op.value;
            continue;
        }
        if (op.code == 1)
        {
            stack[depth++] = seconds;
            continue;
        }
        if (op.code == 2)
        {
            stack[depth++] = op.index < argumentCount ? arguments[op.index] : 0.f;
            continue;
        }
        const unsigned arity = op_arity(op.index);
        if (depth < arity)
            return 0.f;
        depth -= arity;
        const float r =
            apply_op(op.index, stack[depth], arity > 1 ? stack[depth + 1] : 0.f, arity > 2 ? stack[depth + 2] : 0.f);
        stack[depth++] = std::isfinite(r) ? r : 0.f;
    }
    return depth ? stack[depth - 1] : 0.f;
}

static Pose interpolate(const Track &track, float seconds)
{
    if (!track.count)
        return {0.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    const auto *begin = track.keys;
    const auto *end = begin + track.count;
    const float duration = (end - 1)->time;
    if (track.loop && duration > 0)
        seconds = std::fmod(seconds, duration);
    const auto *right =
        std::upper_bound(begin, end, seconds, [](float time, const Key &key) { return time < key.time; });
    if (right == begin)
        return begin->pose;
    const auto &left = *(right - 1);
    if (right == end || left.easing == 2)
        return left.pose;
    float t = (seconds - left.time) / (right->time - left.time);
    if (left.easing == 1)
        t = t * t * (3.f - 2.f * t);
    return {mix(left.pose.x, right->pose.x, t),         mix(left.pose.y, right->pose.y, t),
            mix(left.pose.w, right->pose.w, t),         mix(left.pose.h, right->pose.h, t),
            mix(left.pose.angle, right->pose.angle, t), mix(left.pose.opacity, right->pose.opacity, t)};
}

static bool read_int(const char *&cursor, long &result)
{
    char *end;
    result = std::strtol(cursor, &end, 10);
    if (end == cursor)
        return false;
    cursor = end;
    return true;
}

static bool read_float(const char *&cursor, float &result)
{
    char *end;
    result = std::strtof(cursor, &end);
    if (end == cursor || !std::isfinite(result))
        return false;
    cursor = end;
    return true;
}

extern "C" __declspec(dllexport) void ResourceRuiTimelineControl(const char *cursor)
{
    if (!cursor || std::strncmp(cursor, "RST ", 4) != 0)
        return;
    cursor += 4;
    long sequence, run, seekRevision, count;
    float seek;
    if (!read_int(cursor, sequence) || sequence < 0 || !read_int(cursor, run) || run < 0 || run > 1 ||
        !read_int(cursor, seekRevision) || seekRevision < 0 || !read_float(cursor, seek) || !read_int(cursor, count) ||
        count < 0 || count > long(std::size(tracks)))
        return;
    decltype(overrides) next{};
    float nextArguments[std::size(argumentValues)];
    std::memcpy(nextArguments, argumentValues, sizeof nextArguments);
    bool hasArguments = false;
    for (long i = 0; i < count; ++i)
    {
        long layer;
        Pose pose;
        if (!read_int(cursor, layer) || layer < 1 || !read_float(cursor, pose.x) || !read_float(cursor, pose.y) ||
            !read_float(cursor, pose.w) || !read_float(cursor, pose.h) || !read_float(cursor, pose.angle) ||
            !read_float(cursor, pose.opacity))
            return;
        pose.x = std::clamp(pose.x, -1.0f, 2.0f);
        pose.y = std::clamp(pose.y, -1.0f, 2.0f);
        pose.w = std::clamp(pose.w, 0.0001f, 2.0f);
        pose.h = std::clamp(pose.h, 0.0001f, 2.0f);
        pose.angle = std::fmod(pose.angle, 360.0f);
        pose.opacity = std::clamp(pose.opacity, 0.0f, 1.0f);
        for (unsigned j = 0; j < std::size(tracks); ++j)
            if (tracks[j].layer == static_cast<unsigned long>(layer))
                next[j] = {true, pose};
    }
    // Optional Squirrel argument block: " A <count> <value>..." in declaration order.
    while (*cursor == ' ')
        ++cursor;
    if (*cursor == 'A')
    {
        ++cursor;
        long argumentTotal;
        if (!read_int(cursor, argumentTotal) || argumentTotal < 0 || argumentTotal > long(argumentCount))
            return;
        for (long i = 0; i < argumentTotal; ++i)
            if (!read_float(cursor, nextArguments[i]))
                return;
        hasArguments = true;
    }
    AcquireSRWLockExclusive(&stateLock);
    if (sequence == lastSequence)
    {
        ReleaseSRWLockExclusive(&stateLock);
        return;
    }
    if (seekRevision != lastSeek)
    {
        elapsed = std::max(0.f, seek);
        lastSeek = seekRevision;
    }
    playing = run != 0;
    if (hasArguments)
        std::memcpy(argumentValues, nextArguments, sizeof nextArguments);
    overrides = next;
    lastSequence = sequence;
    ReleaseSRWLockExclusive(&stateLock);
}

static void sample_motion(const void *globals, char *values)
{
    const float clock = globals ? load<float>(globals, 0x98) : 0.f;
    AcquireSRWLockExclusive(&stateLock);
    if (std::isfinite(clock))
    {
        const float delta = clock - previousClock;
        if (hasClock && playing && delta >= 0.f && delta < 1.f)
            elapsed += delta;
        hasClock = true;
        previousClock = clock;
    }
    const auto seconds = elapsed;
    const auto snapshot = overrides;
    float arguments[std::size(argumentValues)];
    std::memcpy(arguments, argumentValues, sizeof arguments);
    ReleaseSRWLockExclusive(&stateLock);
    for (unsigned i = 0; i < std::size(tracks); ++i)
    {
        const auto &track = tracks[i];
        auto pose = snapshot[i].active ? snapshot[i].pose : interpolate(track, seconds);
        if (!snapshot[i].active)
        {
            // Bindings use normalized canvas units, degrees and 0..1 opacity, like keyframes.
            float *fields[] = {&pose.x, &pose.y, &pose.w, &pose.h, &pose.angle, &pose.opacity};
            for (unsigned b = 0; b < track.bindingCount; ++b)
                if (track.bindings[b].field < 6)
                    *fields[track.bindings[b].field] = evaluate(track.bindings[b], seconds, arguments);
            pose.w = std::max(pose.w, .0001f);
            pose.h = std::max(pose.h, .0001f);
            pose.opacity = std::clamp(pose.opacity, 0.f, 1.f);
        }
        store(values, track.left, pose.x);
        store(values, track.top, pose.y);
        store(values, track.right, pose.x + pose.w);
        store(values, track.bottom, pose.y + pose.h);
        store(values, track.angle, pose.angle / 360.f);
        store(values, track.pivot, .5f);
        store(values, track.alpha, pose.opacity);
    }
}
