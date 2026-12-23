

int prop_body_value(const Entity &e)
{
    int body = 0;
    bool found = false;
    for (const auto &[key, value] : e.properties)
        if (key == "body")
        {
            if (found || value.empty())
                return -1;
            found = true;
            const auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, body);
            if (parsed.ec != std::errc{} || parsed.ptr != end || body < 0)
                return -1;
        }
    return body;
}

unsigned prop_model_digit(const PreviewBodypart &part, int body)
{
    return prop_digit(body, part.base, unsigned(part.models.size()));
}

// Keep provider assets immutable. Key the viewport cache by actual choices,
// so unused high digits cannot create extra geometry copies.
std::string prop_variant_key(const std::string &path, const ModelPreview &model, int body)
{
    if (body <= 0)
        return {};
    std::string result;
    for (std::size_t i = 0; i < model.bodyparts.size(); ++i)
    {
        if (auto digit = prop_model_digit(model.bodyparts[i], body))
        {
            if (result.empty())
            {
                result = path;
                result.push_back('\0');
            }
            result += std::to_string(i) + "=" + std::to_string(digit) + ",";
        }
    }
    return result;
}

// How the engine plays this entity's model: the sequence its class starts by name and the direction gravity pulls its
// jigglebones in. Empty when the class is no engine entity (a prop compiled into the map stays in its bind pose).
std::optional<map::animated::Request> prop_motion(const Entity &e, map::animated::Motion motion)
{
    if (motion == map::animated::Motion::None)
        return std::nullopt;
    struct Class
    {
        bool entity{};
        std::string anim, cycle;
    };
    thread_local std::unordered_map<std::string, Class> classes;
    const auto &name = entity_value(e, "classname");
    auto [it, added] = classes.try_emplace(name);
    if (added)
        it->second = {rb_find_entity_s3(name) != nullptr, std::string(rb_class_role_key_s3(name, "default_animation")),
                      std::string(rb_class_role_key_s3(name, "default_cycle"))};
    const auto &c = it->second;
    if (!c.entity)
        return std::nullopt;
    map::animated::Request out;
    if (!c.anim.empty())
        out.sequence = entity_value(e, c.anim);
    if (out.sequence.empty() && motion != map::animated::Motion::Jiggle)
        return std::nullopt;
    if (!out.sequence.empty() && !c.cycle.empty())
        if (const float cycle = std::strtof(entity_value(e, c.cycle).c_str(), nullptr); std::isfinite(cycle))
            out.cycle = std::clamp(cycle, 0.f, 1.f);
    if (PropTransform t; motion == map::animated::Motion::Jiggle && !parse_prop_transform(e, t))
    {
        // The world's up axis in the entity's space (third row of its rotation), pointing down.
        const double rad = std::numbers::pi / 180, p = t.angles.x * rad, r = t.angles.z * rad;
        const double up[3] = {-std::sin(p), std::cos(p) * std::sin(r), std::cos(p) * std::cos(r)};
        for (unsigned k = 0; k < 3; ++k)
            out.down[k] = float(-up[k] / t.scale);
    }
    return out;
}
// The static model of a slot (its bodygroup choice included), or the moving one that stands in for it. A sequence the
// model does not have leaves the static model.
const ModelLookup &prop_static_lookup(const Entity &e, const std::string &path, const ModelLookup &source,
                                      std::unordered_map<std::string, ModelLookup> &cache, const Geometry &g);
const ModelLookup &prop_body_lookup(const Entity &e, const std::string &path, const ModelLookup &source,
                                    std::unordered_map<std::string, ModelLookup> &cache, const Geometry &g)
{
    const auto &still = prop_static_lookup(e, path, source, cache, g);
    if (!still.model || !still.valid)
        return still;
    const auto motion = prop_motion(e, source.motion);
    if (!motion)
        return still;
    const auto suffix = map::animated::variant_key(still.model->source_guid, *motion);
    if (suffix.empty())
        return still;
    auto key = prop_variant_key(path, *still.model, prop_body_value(e));
    if (key.empty())
        (key = path).push_back('\0');
    key += suffix;
    auto [it, added] = cache.try_emplace(key);
    auto &out = it->second;
    if (!added)
        return out;
    auto made = map::animated::variant(key, *motion, still.model);
    out.pending = made.pending;
    out.blocker = std::move(made.blocker);
    out.model = made.model || made.pending ? std::move(made.model) : still.model;
    return out;
}

const ModelLookup &prop_static_lookup(const Entity &e, const std::string &path, const ModelLookup &source,
                                      std::unordered_map<std::string, ModelLookup> &cache, const Geometry &g)
{
    if (!source.model || source.model->bodyparts.empty())
        return source;
    const int body = prop_body_value(e);
    auto key = prop_variant_key(path, *source.model, body);
    if (key.empty())
        return source;
    auto [it, added] = cache.try_emplace(key);
    auto &variant = it->second;
    if (!added)
        return variant;
    if (auto slot = g.prop_model_index.find(key); slot != g.prop_model_index.end())
    {
        variant.model = g.prop_models.at(slot->second);
        return variant;
    }
    auto copy = std::make_shared<ModelPreview>(*source.model);
    for (auto &mesh : copy->submeshes)
    {
        const unsigned choice =
            mesh.bodypart < copy->bodyparts.size() ? prop_model_digit(copy->bodyparts[mesh.bodypart], body) : 0;
        mesh.bodymodel = mesh.bodymodel == choice ? 0u : 1u;
        if (!mesh.bodymodel && mesh.lod <= 7 &&
            (mesh.index_count % 3 || mesh.first_index > copy->indices.size() ||
             mesh.index_count > copy->indices.size() - mesh.first_index))
            variant.valid = false;
    }
    variant.model = std::move(copy);
    return variant;
}

// Slot key of the model a lookup chose for this entity: its path, bodygroup choice and motion.
std::string prop_slot_key(const Entity &e, const std::string &path, const ModelPreview &model)
{
    auto key = prop_variant_key(path, model, model.bodyparts.empty() ? 0 : prop_body_value(e));
    if (map::animated::rig_of(&model))
        if (const auto motion = prop_motion(e, map::animated::motion_of(model.source_guid)))
        {
            if (key.empty())
                (key = path).push_back('\0');
            key += map::animated::variant_key(model.source_guid, *motion);
        }
    return key.empty() ? path : key;
}

// Transform-only updates cannot change the instanced mesh set.
bool prop_body_slot_matches(const Geometry &g, const Entity &e, const std::string &path, const ModelPreview &model,
                            std::uint32_t slot)
{
    const auto it = g.prop_model_index.find(prop_slot_key(e, path, model));
    return it != g.prop_model_index.end() && it->second == slot;
}
