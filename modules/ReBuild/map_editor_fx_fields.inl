// Included inside the editor's anonymous namespace.
namespace fx_fields
{
struct Field
{
    std::string_view name;
    Type type;
    std::string_view source;
    bool extra;
    bool exact_case{}; // particle_effect role: the client looks the key up case-sensitively
};

// Effect classes come from the entity schema (class kind fx_entity).
bool handles(std::string_view name)
{
    return rb_class_is_s3("fx_entity", name);
}

// Both compare sites ignore case.
bool matches(std::string_view stored, std::string_view canonical)
{
    if (stored.size() != canonical.size())
        return false;
    auto fold = [](char c) {
        return c >= 'A' && c <= 'Z' ? c + 32 : int(c);
    };
    for (std::size_t i = 0; i < stored.size(); ++i)
        if (fold(stored[i]) != fold(canonical[i]))
            return false;
    return true;
}
// Keep the literal client effect lookup separate.
bool matches(std::string_view stored, const Field &f)
{
    return f.exact_case ? stored == f.name : matches(stored, f.name);
}

std::vector<Field> describe(std::string_view kind)
{
    std::vector<Field> result;
    auto put = [&](std::string_view name, Type type, std::string_view source, bool extra = false,
                   bool exact_case = false) {
        if (name == "classname")
            return;
        for (const auto &f : result)
            if (matches(name, f))
                return;
        result.push_back({name, type, source, extra, exact_case});
    };
    // Typed key rows of this class from the entity schema (class_keys, evidence there): position and
    // name keys for every class, then client sprite/particle parser keys.
    for (const auto *row : rb_class_keys_s3(kind))
        if (row->type != Type::Unknown)
            put(row->name, row->type, row->source, row->extra, row->role == "particle_effect");
    const auto *schema = rb_find_entity_s3(kind);
    if (schema)
    {
        // Derived keys precede inherited keys (the root datamap's are base keys). Mixed key/input fields are writable.
        const auto root = schema->fields.empty() ? std::string_view{} : schema->fields.back().declared_by;
        for (const auto &field : schema->fields)
            if (field.is_key())
                put(field.name, rb_field_type_s3(field), field.declared_by,
                    field.declared_by == root || field.is_output());
    }
    // Outside the server datamap. The client path in
    // The client parser lacks the server-only keys (special_keys server_only).
    const bool client_parsed = rb_class_is_s3("fx_sprite", kind) || rb_class_is_s3("particle_system", kind);
    if (schema || client_parsed)
        for (const auto &special : rb_entity_semantics_s3().special_keys)
        {
            if (!schema && special.server_only)
                continue;
            put(special.name, special.editor_type != Type::Unknown ? special.editor_type : special.type, "Base parser",
                true);
        }
    return result;
}

const char *label(Type t)
{
    switch (t)
    {
    case Type::Boolean:
        return "Boolean";
    case Type::Integer:
        return "Integer";
    case Type::Short:
        return "16-bit integer";
    case Type::Byte:
        return "Byte";
    case Type::Float:
    case Type::Float16Id:
        return "Number";
    case Type::Vector3:
        return "X Y Z";
    case Type::Color:
        return "RGB or RGBA";
    case Type::Custom:
        return "Custom text";
    case Type::String:
    case Type::String19Id:
        return "Text";
    default:
        return "Exact text";
    }
}

// Editor checks only. Keep the original token spelling and allow a deliberate
// exact-text override for imported encodings outside these formats.
bool valid(Type type, const std::string &value)
{
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    auto end = [&]() {
        input >> std::ws;
        return input.eof();
    };
    auto separated = [&]() {
        return input.peek() == ' ' || input.peek() == '\t';
    };
    auto integer = [&](long long low, long long high) {
        long long n;
        return (input >> n) && n >= low && n <= high;
    };
    auto number = [&]() {
        float n;
        return (input >> n) && std::isfinite(n);
    };
    switch (type)
    {
    case Type::Boolean:
        return value == "0" || value == "1";
    case Type::Byte:
        return integer(0, 255) && end();
    case Type::Short:
        return integer(-32768, 32767) && end();
    case Type::Integer:
        return integer(-2147483648LL, 2147483647LL) && end();
    case Type::Float:
    case Type::Float16Id:
        return number() && end();
    case Type::Vector3:
        return number() && separated() && number() && separated() && number() && end();
    case Type::Color:
        if (!integer(0, 255) || !separated() || !integer(0, 255) || !separated() || !integer(0, 255))
            return false;
        if (input.eof())
            return true;
        return separated() && (end() || (integer(0, 255) && end()));
    default:
        return true;
    }
}

// Both link branches use "%llx".
bool valid_guid(std::string_view text)
{
    if (text.starts_with("0x") || text.starts_with("0X"))
        text.remove_prefix(2);
    if (text.empty())
        return false;
    std::uint64_t guid{};
    auto result = std::from_chars(text.data(), text.data() + text.size(), guid, 16);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

// Per-widget settings stay in ImGui storage and never become map keys.
Type choose_type(Type declared, bool guid)
{
    auto *storage = ImGui::GetStateStorage();
    const auto id = ImGui::GetID("format");
    auto selected = static_cast<Type>(storage->GetInt(id, int(declared)));
    auto format = [&](Type type) {
        return guid && type == Type::String ? "Hex GUID" : label(type);
    };
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##format", format(selected)))
    {
        if (declared != Type::Unknown)
        {
            if (ImGui::Selectable(format(declared), selected == declared))
                selected = declared;
        }
        else
        {
            for (auto t :
                 {Type::Boolean, Type::Integer, Type::Short, Type::Byte, Type::Float, Type::Vector3, Type::Color})
                if (ImGui::Selectable(label(t), selected == t))
                    selected = t;
        }
        if (ImGui::Selectable("Exact text", selected == Type::Unknown))
            selected = Type::Unknown;
        storage->SetInt(id, int(selected));
        ImGui::EndCombo();
    }
    return selected;
}

bool edit(Type type, std::string &value, bool stored)
{
    ImGui::SetNextItemWidth(-1);
    if (type == Type::Boolean)
    {
        const char *current = value == "1"    ? "True (1)"
                              : value == "0"  ? "False (0)"
                              : !stored       ? "Unset"
                              : value.empty() ? "Empty value"
                                              : value.c_str();
        bool changed_value = false;
        if (ImGui::BeginCombo("##value", current))
        {
            if (ImGui::Selectable("False (0)", value == "0"))
            {
                value = "0";
                changed_value = true;
            }
            if (ImGui::Selectable("True (1)", value == "1"))
            {
                value = "1";
                changed_value = true;
            }
            ImGui::EndCombo();
        }
        return changed_value;
    }
    return ImGui::InputTextWithHint("##value", stored ? "Empty value" : "Unset", &value,
                                    ImGuiInputTextFlags_EnterReturnsTrue);
}
} // namespace fx_fields
