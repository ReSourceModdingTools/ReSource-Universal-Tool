// Widget Editor timeline playback. The Python backend (modules/ReInterface/rui/rui_expression.py)
// compiles bindings to postfix programs with argument values already folded in,
// so the canvas only supplies `time`. Keep FUNCTIONS/BINARY in step with that file.
namespace rui_motion
{

inline double finite(double value)
{
    return std::isfinite(value) ? value : 0.0;
}

inline double ease(std::string_view kind, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    if (kind == "step")
        return t < 1.0 ? 0.0 : 1.0;
    if (kind == "ease_in")
        return t * t;
    if (kind == "ease_out")
        return 1.0 - (1.0 - t) * (1.0 - t);
    if (kind == "ease_in_out")
        return t * t * (3.0 - 2.0 * t);
    if (kind == "sine")
        return 0.5 - 0.5 * std::cos(3.14159265358979323846 * t);
    return t;
}

// Function name -> argument count, shared by the compiler and the evaluator; -1 when unknown.
inline int functionArity(std::string_view name)
{
    static const std::map<std::string_view, int> arity{
        {"sin", 1},  {"cos", 1},  {"tan", 1},   {"asin", 1}, {"acos", 1},       {"atan", 1},
        {"sqrt", 1}, {"abs", 1},  {"floor", 1}, {"ceil", 1}, {"round", 1},      {"frac", 1},
        {"sign", 1}, {"deg", 1},  {"rad", 1},   {"exp", 1},  {"log", 1},        {"pulse", 1},
        {"tri", 1},  {"saw", 1},  {"atan2", 2}, {"pow", 2},  {"min", 2},        {"max", 2},
        {"mod", 2},  {"step", 2}, {"clamp", 3}, {"lerp", 3}, {"smoothstep", 3}, {"select", 3}};
    const auto found = arity.find(name);
    return found == arity.end() ? -1 : found->second;
}

inline double evaluate(const V &program, double time)
{
    // Reused between calls so playing a timeline does not allocate for every bound property.
    thread_local std::vector<double> stack;
    stack.clear();
    auto pop = [&]() {
        if (stack.empty())
            return 0.0;
        double value = stack.back();
        stack.pop_back();
        return value;
    };
    for (const auto &item : program.GetArray())
    {
        if (item.IsNumber())
        {
            stack.push_back(item.GetDouble());
            continue;
        }
        if (!item.IsString())
            continue;
        const std::string_view op = item.GetString();
        if (op == "time")
        {
            stack.push_back(time);
            continue;
        }
        if (op == "neg")
        {
            stack.push_back(-pop());
            continue;
        }
        if (op == "not")
        {
            stack.push_back(pop() == 0.0 ? 1.0 : 0.0);
            continue;
        }
        const int known = functionArity(op);
        const int count = known < 0 ? 2 : known; // unknown names are binary operators
        double c = count >= 3 ? pop() : 0.0, b = count >= 2 ? pop() : 0.0, a = pop(), r = 0.0;
        if (known < 0)
        {
            if (op == "+")
                r = a + b;
            else if (op == "-")
                r = a - b;
            else if (op == "*")
                r = a * b;
            else if (op == "/")
                r = b != 0.0 ? a / b : 0.0;
            else if (op == "%")
                r = b != 0.0 ? std::fmod(a, b) : 0.0;
            else if (op == "^")
                r = std::pow(a, b);
            else if (op == "<")
                r = a < b;
            else if (op == "<=")
                r = a <= b;
            else if (op == ">")
                r = a > b;
            else if (op == ">=")
                r = a >= b;
            else if (op == "==")
                r = a == b;
            else if (op == "!=")
                r = a != b;
            else if (op == "&&")
                r = a != 0.0 && b != 0.0;
            else if (op == "||")
                r = a != 0.0 || b != 0.0;
        }
        else if (op == "sin")
            r = std::sin(a);
        else if (op == "cos")
            r = std::cos(a);
        else if (op == "tan")
            r = std::tan(a);
        else if (op == "asin")
            r = std::asin(std::clamp(a, -1.0, 1.0));
        else if (op == "acos")
            r = std::acos(std::clamp(a, -1.0, 1.0));
        else if (op == "atan")
            r = std::atan(a);
        else if (op == "atan2")
            r = std::atan2(a, b);
        else if (op == "sqrt")
            r = std::sqrt(std::max(0.0, a));
        else if (op == "abs")
            r = std::abs(a);
        else if (op == "floor")
            r = std::floor(a);
        else if (op == "ceil")
            r = std::ceil(a);
        else if (op == "round")
            r = std::floor(a + 0.5);
        else if (op == "frac" || op == "saw")
            r = a - std::floor(a);
        else if (op == "sign")
            r = (a > 0) - (a < 0);
        else if (op == "deg")
            r = a * 180.0 / 3.14159265358979323846;
        else if (op == "rad")
            r = a * 3.14159265358979323846 / 180.0;
        else if (op == "exp")
            r = std::exp(std::min(a, 700.0));
        else if (op == "log")
            r = a > 0 ? std::log(a) : 0.0;
        else if (op == "pulse")
            r = 0.5 + 0.5 * std::sin(a * 6.28318530717958647692);
        else if (op == "tri")
            r = 1.0 - std::abs(2.0 * (a - std::floor(a)) - 1.0);
        else if (op == "pow")
            r = std::pow(a, b);
        else if (op == "min")
            r = std::min(a, b);
        else if (op == "max")
            r = std::max(a, b);
        else if (op == "mod")
            r = b != 0.0 ? std::fmod(a, b) : 0.0;
        else if (op == "step")
            r = b >= a ? 1.0 : 0.0;
        else if (op == "clamp")
            r = std::max(b, std::min(c, a));
        else if (op == "lerp")
            r = a + (b - a) * c;
        else if (op == "smoothstep")
        {
            const double t = b == a ? (c >= b) : std::clamp((c - a) / (b - a), 0.0, 1.0);
            r = t * t * (3.0 - 2.0 * t);
        }
        else if (op == "select")
            r = a != 0.0 ? b : c;
        stack.push_back(finite(r));
    }
    return stack.empty() ? 0.0 : finite(stack.back());
}

// Mirrors compile_expression in modules/ReInterface/rui/rui_expression.py for live editor
// previews: arguments fold to constants, `time` stays a variable.
struct Compiler
{
    const std::string &source;
    const std::map<std::string, double> &arguments;
    J &out;
    size_t at = 0;

    static int precedence(const std::string &op)
    {
        if (op == "||")
            return 1;
        if (op == "&&")
            return 2;
        if (op == "==" || op == "!=")
            return 3;
        if (op == "<" || op == "<=" || op == ">" || op == ">=")
            return 4;
        if (op == "+" || op == "-")
            return 5;
        if (op == "*" || op == "/" || op == "%")
            return 6;
        if (op == "^")
            return 8;
        return -1;
    }
    void skip()
    {
        while (at < source.size() && std::isspace((unsigned char)source[at]))
            ++at;
    }
    std::string peekSymbol()
    {
        skip();
        if (at >= source.size())
            return {};
        for (const char *two : {"||", "&&", "==", "!=", "<=", ">="})
            if (source.compare(at, 2, two) == 0)
                return two;
        return std::string(1, source[at]);
    }
    void push(V &&value) { out.PushBack(value, out.GetAllocator()); }
    void op(const std::string &name) { push(V(name.c_str(), out.GetAllocator())); }
    void primary()
    {
        skip();
        if (at >= source.size())
            throw Error("Expression ends unexpectedly.");
        const char c = source[at];
        if (std::isdigit((unsigned char)c) || c == '.')
        {
            char *end = nullptr;
            const double number = std::strtod(source.c_str() + at, &end);
            if (end == source.c_str() + at)
                throw Error("Invalid number.");
            at = size_t(end - source.c_str());
            push(V(number));
        }
        else if (c == '(')
        {
            ++at;
            binary(0);
            if (peekSymbol() != ")")
                throw Error("Missing ')'.");
            ++at;
        }
        else if (c == '-' || c == '+' || c == '!')
        {
            ++at;
            binary(7);
            if (c == '-')
                op("neg");
            else if (c == '!')
                op("not");
        }
        else if (std::isalpha((unsigned char)c) || c == '_')
        {
            const size_t start = at;
            while (at < source.size() && (std::isalnum((unsigned char)source[at]) || source[at] == '_'))
                ++at;
            const std::string name = source.substr(start, at - start);
            if (peekSymbol() == "(")
            {
                const int expected = functionArity(name);
                if (expected < 0)
                    throw Error("Unknown function " + name + ".");
                ++at;
                int count = 0;
                if (peekSymbol() != ")")
                    for (;;)
                    {
                        binary(0);
                        ++count;
                        if (peekSymbol() != ",")
                            break;
                        ++at;
                    }
                if (peekSymbol() != ")")
                    throw Error("Missing ')' after " + name + " arguments.");
                ++at;
                if (count != expected)
                    throw Error(name + "() takes " + std::to_string(expected) + " argument(s).");
                op(name);
            }
            else if (name == "time")
                op("time");
            else if (const auto value = arguments.find(name); value != arguments.end())
                push(V(value->second));
            else if (name == "pi")
                push(V(3.14159265358979323846));
            else if (name == "tau")
                push(V(6.28318530717958647692));
            else if (name == "e")
                push(V(2.71828182845904523536));
            else if (name == "true" || name == "false")
                push(V(name == "true" ? 1.0 : 0.0));
            else
                throw Error("Unknown name " + name + ".");
        }
        else
            throw Error(std::string("Unexpected '") + c + "'.");
    }
    void binary(int minimum)
    {
        primary();
        for (;;)
        {
            const auto symbol = peekSymbol();
            const int level = precedence(symbol);
            if (level < 0 || level < minimum)
                return;
            at += symbol.size();
            binary(symbol == "^" ? level : level + 1);
            op(symbol);
        }
    }
};

inline void compile(const std::string &source, const std::map<std::string, double> &arguments, J &out)
{
    out.SetArray();
    Compiler compiler{source, arguments, out};
    compiler.binary(0);
    compiler.skip();
    if (compiler.at != source.size())
        throw Error("Unexpected text after the expression.");
}

// Property tables, kept in step with modules/ReInterface/rui/rui_expression.py.
inline constexpr const char *numericProperties[] = {"x", "y", "width", "height", "rotation", "opacity", "font_size"};
inline constexpr const char *boolProperties[] = {"visible"};
inline constexpr const char *colorProperties[] = {"color"};
inline constexpr const char *easings[] = {"linear", "step", "ease_in", "ease_out", "ease_in_out", "sine"};
template <size_t N> inline bool listed(const char *const (&table)[N], std::string_view name)
{
    return std::find(std::begin(table), std::end(table), name) != std::end(table);
}
inline bool numericProperty(std::string_view name)
{
    return listed(numericProperties, name);
}
inline bool boolProperty(std::string_view name)
{
    return listed(boolProperties, name);
}
inline bool colorProperty(std::string_view name)
{
    return listed(colorProperties, name);
}
inline bool bindableProperty(std::string_view name)
{
    return numericProperty(name) || boolProperty(name) || colorProperty(name);
}
inline bool animatableProperty(std::string_view name)
{
    return numericProperty(name);
}
// Argument kinds that may drive a property; mirrors how compile_expression folds values.
inline bool argumentFits(std::string_view property, std::string_view kind)
{
    if (colorProperty(property))
        return kind == "color";
    if (boolProperty(property))
        return kind == "bool" || kind == "int" || kind == "float";
    return numericProperty(property) && (kind == "int" || kind == "float");
}

inline std::string trimmed(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    return std::string(text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1));
}

// parse_bindings: {"x": "expr"} or "property = expression" lines split by newlines or ';'.
inline std::vector<std::pair<std::string, std::string>> parseBindings(const V &value)
{
    std::vector<std::pair<std::string, std::string>> result;
    auto add = [&](std::string key, std::string expression) {
        for (const auto &entry : result)
            if (entry.first == key)
                throw Error("Property '" + key + "' is bound twice.");
        result.emplace_back(std::move(key), std::move(expression));
    };
    if (value.IsObject())
    {
        for (auto it = value.MemberBegin(); it != value.MemberEnd(); ++it)
            add(it->name.GetString(), it->value.IsString() ? it->value.GetString() : std::string());
        return result;
    }
    if (!value.IsString())
        throw Error("bindings must be an object or 'property = expression' lines.");
    const std::string_view text(value.GetString(), value.GetStringLength());
    size_t start = 0;
    while (start <= text.size())
    {
        const size_t end = std::min(text.find_first_of("\n;", start), text.size());
        const auto line = text.substr(start, end - start);
        start = end + 1;
        if (trimmed(line).empty())
            continue;
        const auto split = line.find('=');
        const auto key = split == std::string_view::npos ? std::string() : trimmed(line.substr(0, split));
        const auto expression = split == std::string_view::npos ? std::string() : trimmed(line.substr(split + 1));
        if (key.empty() || expression.empty())
            throw Error("Binding '" + trimmed(line) + "' must look like 'property = expression'.");
        add(key, expression);
    }
    return result;
}
inline std::vector<std::pair<std::string, std::string>> parseBindings(const std::string &text)
{
    return parseBindings(V(rapidjson::StringRef(text.c_str(), text.size())));
}

// parse_animations: structured tracks or "property: time=value [ease], ..." lines.
inline void parseFrames(const std::string &property, std::string_view text, V &frames, J::AllocatorType &allocator)
{
    size_t start = 0;
    while (start <= text.size())
    {
        const size_t end = std::min(text.find(',', start), text.size());
        const auto part = trimmed(text.substr(start, end - start));
        start = end + 1;
        if (part.empty())
            continue;
        const auto split = part.find('=');
        std::istringstream rest(split == std::string::npos ? std::string() : part.substr(split + 1));
        std::string number, ease = "linear", extra;
        rest >> number;
        if (rest >> ease)
            rest >> extra;
        char *stop = nullptr;
        const std::string moment = split == std::string::npos ? std::string() : trimmed(part.substr(0, split));
        const double time = std::strtod(moment.c_str(), &stop);
        const bool timeOk = !moment.empty() && stop && *stop == 0;
        const double value = std::strtod(number.c_str(), &stop);
        if (number.empty() || !extra.empty() || !timeOk || !stop || *stop != 0)
            throw Error("Keyframe '" + part + "' in " + property + " must look like 'time=value [ease]'.");
        V frame(rapidjson::kObjectType);
        frame.AddMember("time", time, allocator)
            .AddMember("value", value, allocator)
            .AddMember("ease", V(ease.c_str(), allocator), allocator);
        frames.PushBack(frame, allocator);
    }
}

// The one compiler from a layer's saved `bindings` + `animations` to the motion
// contract sample() reads (rui_project.layer_motion). Argument values are folded
// in; `colors` maps color argument names to #RRGGBB. Throws Error with the field.
inline void compileLayer(const V &layer, const std::map<std::string, double> &numbers,
                         const std::map<std::string, std::string> &colors, J &out)
{
    auto &allocator = out.GetAllocator();
    out.SetObject();
    V programs(rapidjson::kObjectType), colorValues(rapidjson::kObjectType), tracks(rapidjson::kObjectType);
    auto isColor = [](const std::string &text) {
        return text.size() == 7 && text[0] == '#' &&
               std::all_of(text.begin() + 1, text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    };
    if (layer.HasMember("bindings"))
        for (const auto &[key, source] : parseBindings(layer["bindings"]))
        {
            if (!bindableProperty(key))
                throw Error("bindings." + key + ": not a bindable property.");
            if (colorProperty(key))
            {
                const auto name = trimmed(source);
                const auto found = colors.find(name);
                std::string value = found == colors.end() ? name : found->second;
                if (!isColor(value))
                    throw Error("bindings." + key + " must name a color argument or use #RRGGBB.");
                std::transform(value.begin(), value.end(), value.begin(),
                               [](unsigned char c) { return char(std::toupper(c)); });
                colorValues.AddMember(V(key.c_str(), allocator), V(value.c_str(), allocator), allocator);
                continue;
            }
            J program;
            try
            {
                compile(source, numbers, program);
            }
            catch (const std::exception &problem)
            {
                throw Error("bindings." + key + ": " + problem.what());
            }
            V copy;
            copy.CopyFrom(program, allocator);
            programs.AddMember(V(key.c_str(), allocator), copy, allocator);
        }
    if (layer.HasMember("animations"))
    {
        const auto &animations = layer["animations"];
        auto addTrack = [&](const std::string &key, V frames) {
            if (!animatableProperty(key))
                throw Error("animations." + key + ": not an animatable property.");
            if (tracks.HasMember(key.c_str()))
                throw Error("Property '" + key + "' is animated twice.");
            if (frames.Empty())
                throw Error("animations." + key + " needs at least one keyframe.");
            for (unsigned i = 0; i < frames.Size(); ++i)
            {
                const auto &frame = frames[i];
                if (!frame.IsObject() || !frame.HasMember("time") || !frame["time"].IsNumber() ||
                    !frame.HasMember("value") || !frame["value"].IsNumber())
                    throw Error("animations." + key + " keyframes need numeric time and value.");
                if (frame.HasMember("ease") &&
                    (!frame["ease"].IsString() || !listed(easings, frame["ease"].GetString())))
                    throw Error("animations." + key + ": unknown easing.");
                if (i && frame["time"].GetDouble() < frames[i - 1]["time"].GetDouble())
                    throw Error("animations." + key + " keyframes must be in time order.");
            }
            tracks.AddMember(V(key.c_str(), allocator), frames, allocator);
        };
        if (animations.IsObject())
        {
            for (auto it = animations.MemberBegin(); it != animations.MemberEnd(); ++it)
            {
                V frames(rapidjson::kArrayType);
                if (it->value.IsString())
                    parseFrames(it->name.GetString(), it->value.GetString(), frames, allocator);
                else if (it->value.IsArray())
                    frames.CopyFrom(it->value, allocator);
                else
                    throw Error(std::string("animations.") + it->name.GetString() + " must be a keyframe list.");
                addTrack(it->name.GetString(), std::move(frames));
            }
        }
        else if (animations.IsString())
        {
            std::istringstream lines(animations.GetString());
            for (std::string line; std::getline(lines, line);)
            {
                if (trimmed(line).empty())
                    continue;
                const auto split = line.find(':');
                const auto key = split == std::string::npos ? std::string() : trimmed(line.substr(0, split));
                if (key.empty())
                    throw Error("Animation '" + trimmed(line) + "' must look like 'property: 0=0, 1=100 ease_out'.");
                V frames(rapidjson::kArrayType);
                parseFrames(key, std::string_view(line).substr(split + 1), frames, allocator);
                addTrack(key, std::move(frames));
            }
        }
        else
            throw Error("animations must be an object or 'property: time=value ease, ...' lines.");
    }
    auto number = [&](const char *key) {
        return layer.HasMember(key) && layer[key].IsNumber() ? layer[key].GetDouble() : 0.0;
    };
    V fade(rapidjson::kArrayType);
    fade.PushBack(number("fade_in"), allocator).PushBack(number("fade_out"), allocator);
    out.AddMember("programs", programs, allocator)
        .AddMember("colors", colorValues, allocator)
        .AddMember("tracks", tracks, allocator)
        .AddMember("fade", fade, allocator);
}

inline double track(const V &frames, double time)
{
    const auto &list = frames.GetArray();
    if (list.Empty())
        return 0.0;
    if (time <= list[0]["time"].GetDouble())
        return list[0]["value"].GetDouble();
    // Keys are in time order: the segment ends at the first key that is not before `time`.
    const auto *end = std::lower_bound(list.Begin(), list.End(), time,
                                       [](const V &key, double moment) { return key["time"].GetDouble() < moment; });
    if (end == list.End())
        return list[list.Size() - 1]["value"].GetDouble();
    const auto &from = end[-1], &to = *end;
    const double t0 = from["time"].GetDouble(), t1 = to["time"].GetDouble();
    const double v0 = from["value"].GetDouble(), v1 = to["value"].GetDouble();
    const auto kind = to.FindMember("ease");
    return v0 + (v1 - v0) * ease(kind != to.MemberEnd() ? kind->value.GetString() : "linear",
                                 t1 > t0 ? (time - t0) / (t1 - t0) : 1.0);
}

inline double localTime(double time, double duration, bool loop)
{
    if (duration <= 0)
        return std::max(0.0, time);
    return loop ? std::fmod(std::max(0.0, time), duration) : std::clamp(time, 0.0, duration);
}

struct Sample
{
    double x = 0, y = 0, width = 1, height = 1, rotation = 0, opacity = 1, fontSize = 32;
    bool visible = true;
    std::string color;
};

// Static field -> binding -> animation track, then fades multiply opacity.
// `compiled` overrides the layer's own "motion" (live previews compile it locally).
inline Sample sample(const V &layer, double time, double duration, const V *compiled = nullptr)
{
    auto number = [&](const char *key, double fallback) {
        return layer.HasMember(key) && layer[key].IsNumber() ? layer[key].GetDouble() : fallback;
    };
    Sample s{number("x", 0),
             number("y", 0),
             number("width", 1),
             number("height", 1),
             number("rotation", 0),
             number("opacity", 1),
             number("font_size", 32),
             !layer.HasMember("visible") || !layer["visible"].IsBool() || layer["visible"].GetBool(),
             layer.HasMember("color") && layer["color"].IsString() ? layer["color"].GetString() : "#FFFFFF"};
    if (!compiled && layer.HasMember("motion"))
        compiled = &layer["motion"];
    if (!compiled || !compiled->IsObject())
        return s;
    const auto &motion = *compiled;
    double *numeric[] = {&s.x, &s.y, &s.width, &s.height, &s.rotation, &s.opacity, &s.fontSize};
    static_assert(std::size(numeric) == std::size(numericProperties));
    if (motion.HasMember("programs") && motion["programs"].IsObject())
    {
        const auto &programs = motion["programs"];
        for (size_t i = 0; i < std::size(numericProperties); ++i)
            if (programs.HasMember(numericProperties[i]))
                *numeric[i] = evaluate(programs[numericProperties[i]], time);
        for (const char *key : boolProperties)
            if (programs.HasMember(key))
                s.visible = evaluate(programs[key], time) != 0.0;
    }
    if (motion.HasMember("colors") && motion["colors"].IsObject())
        for (const char *key : colorProperties)
            if (motion["colors"].HasMember(key) && motion["colors"][key].IsString())
                s.color = motion["colors"][key].GetString();
    if (motion.HasMember("tracks") && motion["tracks"].IsObject())
    {
        const auto &tracks = motion["tracks"];
        for (size_t i = 0; i < std::size(numericProperties); ++i)
            if (animatableProperty(numericProperties[i]) && tracks.HasMember(numericProperties[i]))
                *numeric[i] = track(tracks[numericProperties[i]], time);
    }
    if (motion.HasMember("fade") && motion["fade"].IsArray() && motion["fade"].Size() == 2 &&
        motion["fade"][0].IsNumber() && motion["fade"][1].IsNumber())
    {
        const double in = motion["fade"][0].GetDouble(), out = motion["fade"][1].GetDouble();
        if (in > 0)
            s.opacity *= std::clamp(time / in, 0.0, 1.0);
        if (out > 0 && duration > 0)
            s.opacity *= std::clamp((duration - time) / out, 0.0, 1.0);
    }
    s.width = std::max(1.0, s.width);
    s.height = std::max(1.0, s.height);
    s.opacity = std::clamp(s.opacity, 0.0, 1.0);
    s.fontSize = std::max(1.0, s.fontSize);
    return s;
}

inline ImVec2 anchor(const std::string &name)
{
    static const std::map<std::string, ImVec2> anchors{
        {"top_left", {0, 0}},    {"top", {.5f, 0}},      {"top_right", {1, 0}},
        {"left", {0, .5f}},      {"center", {.5f, .5f}}, {"right", {1, .5f}},
        {"bottom_left", {0, 1}}, {"bottom", {.5f, 1}},   {"bottom_right", {1, 1}}};
    const auto found = anchors.find(name);
    return found == anchors.end() ? ImVec2{0, 0} : found->second;
}

// Rotates and fades everything emitted since `start`, so every layer kind
// (rectangles, ellipses, images and text) shares one transform path.
inline void transform(ImDrawList *draw, int start, ImVec2 pivot, double degrees, double opacity)
{
    const float radians = float(degrees * 3.14159265358979323846 / 180.0);
    const float c = std::cos(radians), s = std::sin(radians);
    const bool rotate = std::abs(radians) > 1e-6f, fade = opacity < 0.999;
    if (!rotate && !fade)
        return;
    for (int i = start; i < draw->VtxBuffer.Size; ++i)
    {
        auto &vertex = draw->VtxBuffer[i];
        if (rotate)
        {
            const float dx = vertex.pos.x - pivot.x, dy = vertex.pos.y - pivot.y;
            vertex.pos = {pivot.x + dx * c - dy * s, pivot.y + dx * s + dy * c};
        }
        if (fade)
        {
            const ImU32 alpha = ImU32(float((vertex.col >> IM_COL32_A_SHIFT) & 0xFF) * float(opacity) + .5f);
            vertex.col = (vertex.col & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
        }
    }
}

} // namespace rui_motion
