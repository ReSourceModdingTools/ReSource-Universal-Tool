namespace native_rui_preview
{
// A project whose parts disagree cannot be drawn or saved. What names the first part that does not fit.
inline std::string rui_damaged(const char *what)
{
    return "The saved data of this RUI does not fit together (" + std::string(what) + "). Decompile the RUI again.";
}

enum class TransformOp : unsigned
{
    Reset,
    Copy,
    PixelSize,
    ParentSize,
    Resize,
    FitWidth,
    FitHeight,
    FitAspect,
    AxisBetweenAnchors,
    OrientBetweenAnchors,
    SizeBetweenAnchors,
    ThreeAnchorBasis,
    Rotate,
    ApplyToRange
};
constexpr std::array<unsigned, 14> transformWords{0, 1, 5, 5, 5, 5, 5, 5, 10, 10, 10, 15, 4, 3};
constexpr std::array<unsigned, 14> retailTransformOrder{0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 7};
constexpr std::array<const char *, 14> transformNames{"Reset",
                                                      "Copy",
                                                      "Pixel size",
                                                      "Parent size",
                                                      "Resize",
                                                      "Fit width",
                                                      "Fit height",
                                                      "Fit aspect",
                                                      "Axis between anchors",
                                                      "Orient between anchors",
                                                      "Size between anchors",
                                                      "Three-anchor basis",
                                                      "Rotate",
                                                      "Apply to range"};

const V *field(const V &value, const char *name)
{
    if (!value.IsObject())
        return nullptr;
    const auto found = value.FindMember(name);
    return found == value.MemberEnd() ? nullptr : &found->value;
}

unsigned number(const V &value, const char *name)
{
    const auto *entry = field(value, name);
    if (!entry || !entry->IsUint())
        throw Error(std::string("Invalid native RUI field: ") + name);
    return entry->GetUint();
}

float dimension(const V &value, const char *name)
{
    const auto *entry = field(value, name);
    if (!entry || !entry->IsNumber())
        throw Error(std::string("Missing native RUI dimension: ") + name);
    const auto result = entry->GetFloat();
    if (!std::isfinite(result) || result < .001f || result > 1e7f)
        throw Error(std::string("Invalid native RUI dimension: ") + name);
    return result;
}

Bytes section(const V &sections, const char *name, const std::string &path)
{
    const auto *entry = field(sections, name);
    if (!entry)
        return {};
    auto input = open_rui_section(path, *entry);
    input.seekg(0, std::ios::end);
    const auto length = static_cast<std::streamoff>(input.tellg());
    if (length < 0)
        throw Error(std::string("Cannot size native RUI section: ") + name);
    Bytes bytes(static_cast<std::size_t>(length));
    input.seekg(0);
    if (!bytes.empty() && !input.read(reinterpret_cast<char *>(bytes.data()), length))
        throw Error(std::string("Cannot read native RUI section: ") + name);
    return bytes;
}

struct Job
{
    unsigned type;
    unsigned offset;
    unsigned size;
};

struct Layout
{
    float width = 0.f, height = 0.f;
    bool retail = false;
    Bytes defaults, transforms, styles, renderJobs;
    unsigned instanceSize = 0, defaultsSize = 0;
    std::vector<Job> jobs;
    std::map<unsigned, std::string> strings;
    std::map<unsigned, float> scalars;
    std::map<unsigned, unsigned> runtimeTargets;
};

void add_preview_scalars(Layout &layout, const V *values)
{
    if (!values || !values->IsObject())
        return;
    for (auto entry = values->MemberBegin(); entry != values->MemberEnd(); ++entry)
    {
        const std::string_view key{entry->name.GetString(), entry->name.GetStringLength()};
        unsigned offset = 0;
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), offset);
        if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || offset > layout.instanceSize ||
            layout.instanceSize - offset < 4 || !entry->value.IsNumber())
            continue;
        const auto value = entry->value.GetFloat();
        if (std::isfinite(value))
            layout.scalars.try_emplace(offset, value);
    }
}

// Instance words a callback wrote through integer registers. A value copied that way keeps its
// bits, so a job that reads the offset as a float sees what the game's job sees.
void add_preview_words(Layout &layout, const V *values)
{
    if (!values || !values->IsObject())
        return;
    for (auto entry = values->MemberBegin(); entry != values->MemberEnd(); ++entry)
    {
        const std::string_view key{entry->name.GetString(), entry->name.GetStringLength()};
        unsigned offset = 0;
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), offset);
        if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || offset > layout.instanceSize ||
            layout.instanceSize - offset < 4 || !entry->value.IsUint())
            continue;
        const auto value = std::bit_cast<float>(static_cast<std::uint32_t>(entry->value.GetUint()));
        if (std::isfinite(value))
            layout.scalars.try_emplace(offset, value);
    }
}

void preview_words(Bytes &sectionBytes, unsigned offset, const V &words)
{
    if (!words.IsArray() || offset > sectionBytes.size() || words.Size() > (sectionBytes.size() - offset) / 2)
        throw Error(rui_damaged("a changed value lies outside its part"));
    for (const auto &word : words.GetArray())
    {
        if (!word.IsUint() || word.GetUint() > 0xffff)
            throw Error(rui_damaged("a changed value"));
        const auto value = word.GetUint();
        sectionBytes[offset++] = static_cast<std::uint8_t>(value);
        sectionBytes[offset++] = static_cast<std::uint8_t>(value >> 8);
    }
}

void preview_default(Layout &layout, unsigned offset, unsigned kind, const V &value)
{
    if (value.IsString())
    {
        layout.strings.insert_or_assign(offset, value.GetString());
        return;
    }
    const unsigned count = kind == 6 ? 2 : kind == 7 ? 3 : kind == 8 ? 4 : 1;
    if (offset > layout.defaultsSize || count * 4 > layout.defaultsSize - offset)
        return;
    if ((count > 1 && (!value.IsArray() || value.Size() != count)) ||
        (count == 1 && !value.IsNumber() && !value.IsBool()))
        return;
    for (unsigned j = 0; j < count; ++j)
    {
        const auto &scalar = count == 1 ? value : value[j];
        if (!scalar.IsNumber() && !scalar.IsBool())
            return;
        std::uint32_t bits = 0;
        if (kind == 3 && scalar.IsBool())
            bits = scalar.GetBool() ? 1u : 0u;
        else if (kind == 4 && scalar.IsInt())
            bits = static_cast<std::uint32_t>(scalar.GetInt());
        else if ((kind == 10 || kind == 14) && scalar.IsUint())
            bits = scalar.GetUint();
        else if ((kind == 5 || kind == 6 || kind == 7 || kind == 8 || kind == 9) && scalar.IsNumber() &&
                 std::isfinite(scalar.GetFloat()))
            bits = std::bit_cast<std::uint32_t>(scalar.GetFloat());
        else
            return;
        layout.scalars.erase(offset + j * 4);
        for (unsigned i = 0; i < 4; ++i)
            layout.defaults[offset + j * 4 + i] = static_cast<std::uint8_t>(bits >> (i * 8));
    }
}

Layout load(const V &manifest, const std::string &path)
{
    Layout result;
    const auto *layout = field(manifest, "layout");
    const auto *counts = field(manifest, "counts");
    const auto *report = field(manifest, "render_jobs");
    const auto *sections = field(manifest, "sections");
    if (!layout || !counts || !report || !sections)
        throw Error(rui_damaged("a part is missing"));
    const auto *version = field(manifest, "native_version");
    result.retail = version && version->IsInt() && version->GetInt() == 30;
    result.width = dimension(*layout, "width");
    result.height = dimension(*layout, "height");
    result.instanceSize = number(*counts, "instance_bytes");
    result.defaultsSize = number(*counts, "defaults_bytes");
    if (result.instanceSize > UINT16_MAX || result.defaultsSize > result.instanceSize)
        throw Error(rui_damaged("the size of the values"));

    add_preview_scalars(result, field(manifest, "preview_scalars"));

    // Exported sections may include literal strings and alignment after the declared
    // initial instance bytes. Only the declared defaults are copied into an instance.
    result.defaults = section(*sections, "defaults", path);
    result.transforms = section(*sections, "transform_bytes", path);
    result.styles = section(*sections, "styles", path);
    result.renderJobs = section(*sections, "render_jobs", path);
    if (result.defaultsSize > result.defaults.size())
        throw Error(rui_damaged("the default values"));
    if (const auto *styles = field(*layout, "style_words"); styles && styles->IsArray())
    {
        const unsigned styleSize = result.retail ? 52 : 68;
        for (unsigned i = 0; i < styles->Size(); ++i)
        {
            if (!(*styles)[i].IsArray() || (*styles)[i].Size() != styleSize / 2)
                throw Error(rui_damaged("a style"));
            preview_words(result.styles, i * styleSize, (*styles)[i]);
        }
    }
    if (const auto *program = field(manifest, "transform_program"); program && program->IsArray())
    {
        result.transforms.clear();
        for (const auto &group : program->GetArray())
        {
            const auto code = number(group, "opcode");
            const auto *rows = field(group, "operands");
            if (code >= transformWords.size() || !rows || !rows->IsArray() ||
                (code == 0 ? !rows->Empty() : rows->Empty() || rows->Size() > 255))
                throw Error(rui_damaged("a transform group"));
            result.transforms.push_back(static_cast<std::uint8_t>(code));
            if (!code)
                continue;
            result.transforms.push_back(static_cast<std::uint8_t>(rows->Size()));
            for (const auto &operands : rows->GetArray())
            {
                if (!operands.IsArray() ||
                    operands.Size() != transformWords[result.retail ? retailTransformOrder[code] : code])
                    throw Error(rui_damaged("the operands of a transform"));
                const auto at = static_cast<unsigned>(result.transforms.size());
                result.transforms.resize(at + operands.Size() * 2);
                preview_words(result.transforms, at, operands);
            }
        }
        if (result.transforms.empty() || result.transforms.size() > 65535)
            throw Error(rui_damaged("the transform list"));
    }
    else if (const auto *edits = field(manifest, "transform_edits"); edits && edits->IsObject())
    {
        const auto *transforms = field(manifest, "transform_records");
        for (auto edit = edits->MemberBegin(); edit != edits->MemberEnd(); ++edit)
        {
            const std::string key = edit->name.GetString();
            if (!transforms || !transforms->IsArray() || !edit->value.IsArray())
                throw Error(rui_damaged("the operands of a transform"));
            const auto match = std::find_if(transforms->Begin(), transforms->End(), [&](const V &row) {
                const auto *words = field(row, "words");
                return std::to_string(number(row, "offset")) == key && words && words->IsArray() &&
                       !words->Empty() && words->Size() == edit->value.Size();
            });
            if (match == transforms->End())
                throw Error(rui_damaged("the operands of a transform"));
            preview_words(result.transforms, number(*match, "offset"), edit->value);
        }
    }

    const auto *records = field(*report, "jobs");
    const auto *valid = field(*report, "valid");
    const auto count = number(*counts, "jobs");
    if (count > UINT16_MAX || !records || !records->IsArray() || records->Size() != count || !valid ||
        !valid->IsBool() || !valid->GetBool())
        throw Error(rui_damaged("the list of render jobs"));
    const auto *editedJobs = field(*layout, "job_records");
    if (editedJobs && (!editedJobs->IsArray() || editedJobs->Size() != count))
        throw Error(rui_damaged("the number of render jobs"));
    const View raw{result.renderJobs};
    unsigned offset = 0;
    unsigned index = 0;
    for (const auto &entry : records->GetArray())
    {
        const auto size = number(entry, "size");
        const auto type = number(entry, "type");
        raw.require(offset, size);
        if (number(entry, "offset") != offset || size < 2 || raw.u16(offset) != type)
            throw Error(rui_damaged("the list of render jobs"));
        if (editedJobs)
        {
            const auto &record = (*editedJobs)[index];
            if (!record.IsString() || record.GetStringLength() != size * 2)
                throw Error(rui_damaged("the length of a render job"));
            const auto *hex = record.GetString();
            for (unsigned i = 0; i < size; ++i)
            {
                unsigned value = 0;
                const auto *start = hex + i * 2;
                const auto parsed = std::from_chars(start, start + 2, value, 16);
                if (parsed.ec != std::errc{} || parsed.ptr != start + 2)
                    throw Error(rui_damaged("the values of a render job"));
                result.renderJobs[offset + i] = static_cast<std::uint8_t>(value);
            }
            if (raw.u16(offset) != type)
                throw Error(rui_damaged("the type of a render job"));
        }
        result.jobs.push_back({type, offset, size});
        offset += size;
        ++index;
    }

    const auto *locations = field(manifest, "section_locations");
    const auto *relocations = field(manifest, "relocations");
    const auto *defaults = locations ? field(*locations, "defaults") : nullptr;
    if (defaults && relocations && relocations->IsArray())
    {
        const auto page = number(*defaults, "page");
        const auto base = number(*defaults, "offset");
        for (const auto &row : relocations->GetArray())
        {
            if (number(row, "source_page") != page || number(row, "target_page") != page)
                continue;
            const auto source = number(row, "source_offset");
            const auto target = number(row, "target_offset");
            if (source < base || target < base || source - base >= result.defaultsSize ||
                target - base >= result.defaults.size())
                continue;
            const auto start = result.defaults.begin() + (target - base);
            const auto end = std::find(start, result.defaults.end(), std::uint8_t{0});
            if (end != result.defaults.end())
                result.strings.emplace(source - base, std::string(start, end));
        }
    }
    if (const auto *descriptors = field(manifest, "argument_descriptors"); descriptors && descriptors->IsArray())
    {
        const auto *edits = field(manifest, "default_edits");
        const auto *images = field(manifest, "image_defaults");
        for (const auto &row : descriptors->GetArray())
        {
            const auto at = number(row, "offset");
            const auto kind = number(row, "kind");
            const auto key = std::to_string(at);
            if (const auto *stock = field(row, "default"); stock && stock->IsString())
                result.strings.try_emplace(at, stock->GetString());
            const auto *value = images && kind == 12 ? field(*images, key.c_str()) : nullptr;
            if (!value && edits)
                value = field(*edits, key.c_str());
            if (value)
                preview_default(result, at, kind, *value);
        }
    }
    if (const auto *edits = field(manifest, "render_target_edits"); edits && edits->IsObject())
    {
        for (auto edit = edits->MemberBegin(); edit != edits->MemberEnd(); ++edit)
        {
            const auto *text = edit->name.GetString();
            unsigned target = 0;
            const auto *end = text + edit->name.GetStringLength();
            const auto parsed = std::from_chars(text, end, target);
            if (parsed.ec == std::errc{} && parsed.ptr == end && edit->value.IsUint() && edit->value.GetUint() < 10)
                preview_default(result, target, 14, edit->value);
        }
    }
    return result;
}

} // namespace native_rui_preview
