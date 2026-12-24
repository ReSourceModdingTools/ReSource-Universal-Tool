#include "exposure.hpp"

namespace npci::spatial
{
std::vector<float> body_points(const Body& body, Stance stance)
{
    // Chest and head. A crouched person shows both at once.
    if (stance == Stance::crouched)
        return {body.crouched_eye};
    return {body.crouched_eye, body.standing_eye};
}

ExposureTracer::ExposureTracer(TraceSource& traces, const Body& body, const ExposureSettings& settings)
    : traces_(traces), body_(body), settings_(settings)
{
}

void ExposureTracer::configure(const Body& body, const ExposureSettings& settings)
{
    body_ = body;
    settings_ = settings;
    answers_.clear();
}

void ExposureTracer::begin(double now)
{
    now_ = now;
    if (now >= cleaned_ && now - cleaned_ < settings_.reuse_seconds)
        return;
    cleaned_ = now;
    for (auto it = answers_.begin(); it != answers_.end();)
        it = now < it->second.first || now - it->second.first > settings_.reuse_seconds ? answers_.erase(it)
                                                                                        : std::next(it);
}

void ExposureTracer::clear()
{
    answers_.clear();
}

bool ExposureTracer::clear_line(const Vec3& from, const Vec3& to, Ray kind)
{
    if (settings_.reuse_grid <= 0)
    {
        ++rays_;
        return traces_.clear(from, to, kind);
    }
    const auto cell = [&](float value) { return static_cast<int>(std::floor(value / settings_.reuse_grid)); };
    const Key key{cell(from.x), cell(from.y), cell(from.z), cell(to.x), cell(to.y), cell(to.z),
                  static_cast<int>(kind)};
    const auto known = answers_.find(key);
    if (known != answers_.end() && now_ - known->second.first <= settings_.reuse_seconds)
        return known->second.second;
    ++rays_;
    const bool clear = traces_.clear(from, to, kind);
    answers_[key] = {now_, clear};
    return clear;
}

Exposure ExposureTracer::to(const Vec3& feet, Stance stance, const Threat& threat)
{
    std::vector<Vec3> eyes{raised(threat.position, body_.standing_eye)};
    if (threat.error_radius > body_.radius * 2)
    {
        const Vec3 side = left_of(normalized(flat(feet - threat.position))) * threat.error_radius;
        eyes.push_back(eyes[0] + side);
        eyes.push_back(eyes[0] - side);
    }
    const std::vector<float> heights = body_points(body_, stance);
    Exposure result;
    const float share = 1.0f / static_cast<float>(eyes.size() * heights.size());
    for (const Vec3& eye : eyes)
        for (const float height : heights)
        {
            const Vec3 target = raised(feet, height);
            if (clear_line(eye, target, Ray::shot))
                result.hittable += share;
            if (clear_line(eye, target, Ray::sight))
                result.seen += share;
        }
    return result;
}

float ExposureTracer::shown(const Vec3& viewer_feet, const Vec3& feet)
{
    const Vec3 eye = raised(viewer_feet, body_.standing_eye);
    const Vec3 side = left_of(normalized(flat(feet - viewer_feet))) * body_.radius;
    int clear = 0, looked = 0;
    for (const float height : body_points(body_, Stance::standing))
        for (const float shift : {-1.0f, 0.0f, 1.0f})
        {
            ++looked;
            clear += clear_line(eye, raised(feet + side * shift, height), Ray::sight) ? 1 : 0;
        }
    // This is asked about somebody the game's own line reaches, so 1 part shows even where every point here is hidden.
    return static_cast<float>(std::max(clear, 1)) / static_cast<float>(looked);
}

bool ExposureTracer::visible_part(const Vec3& eye, const Vec3& feet, Stance stance, Vec3& out, float& share)
{
    // The outermost points are half a radius in, so a shot at one still meets the body and not the wall beside it.
    const Vec3 side = left_of(normalized(flat(feet - eye))) * (body_.radius * 0.5f);
    std::vector<Vec3> open;
    int looked = 0;
    for (const float height : body_points(body_, stance))
        for (const float shift : {0.0f, -1.0f, 1.0f})
        {
            ++looked;
            const Vec3 point = raised(feet + side * shift, height);
            if (clear_line(eye, point, Ray::shot))
                open.push_back(point);
        }
    share = static_cast<float>(open.size()) / static_cast<float>(looked);
    if (open.empty())
        return false;
    Vec3 middle;
    for (const Vec3& point : open)
        middle = middle + point;
    middle = middle * (1.0f / static_cast<float>(open.size()));
    out = *std::min_element(open.begin(), open.end(), [&](const Vec3& a, const Vec3& b) {
        return distance(a, middle) < distance(b, middle);
    });
    return true;
}

Exposure ExposureTracer::at(const Vec3& feet, Stance stance, const std::vector<Threat>& threats)
{
    // Shares of independent watchers: the chance that none of them sees the spot is the product.
    float unseen = 1, unhit = 1;
    for (const Threat& threat : threats)
    {
        const float sure = static_cast<float>(std::clamp(threat.certainty, 0.0, 1.0));
        if (sure <= 0)
            continue;
        const Exposure one = to(feet, stance, threat);
        unseen *= 1 - one.seen * sure;
        unhit *= 1 - one.hittable * sure;
    }
    return {1 - unseen, 1 - unhit};
}

std::size_t ExposureTracer::rays() const
{
    return rays_;
}
} // namespace npci::spatial
