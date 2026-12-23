// World RUI (formats/map_world_rui.hpp). Included once from map_project_io.cpp after map_scripts.inl.
#include "formats/map_world_rui.hpp"

namespace rsr::map
{
namespace
{
struct WorldRuiScan
{
    std::vector<std::string> lines;
    std::size_t begin{}, end{}; // enclosing function line range
};
bool word_char(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}
// Split the top-level arguments of the call that opens at text[open] == '('.
std::vector<std::string> call_arguments(const std::string &text, std::size_t open)
{
    std::vector<std::string> out(1);
    int depth = 0;
    for (std::size_t i = open; i < text.size(); ++i)
    {
        char c = text[i];
        if (c == '(' || c == '[' || c == '<')
        {
            if (depth++ == 0)
                continue;
        }
        else if (c == ')' || c == ']' || c == '>')
        {
            if (--depth == 0)
                return out;
        }
        else if (c == ',' && depth == 1)
        {
            out.emplace_back();
            continue;
        }
        out.back() += c;
    }
    return out;
}
std::string trim(std::string s)
{
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    return s;
}
// Numeric size of an expression: its first numeric literal, else the first local/parameter it names that resolves.
std::optional<double> resolve_size(const WorldRuiScan &scan, const std::string &expr, std::set<std::string> &visited)
{
    for (std::size_t i = 0; i < expr.size(); ++i)
        if (std::isdigit(static_cast<unsigned char>(expr[i])) && (i == 0 || !word_char(expr[i - 1])))
        {
            double v = std::strtod(expr.c_str() + i, nullptr);
            if (v > 0 && std::isfinite(v))
                return v;
        }
    for (std::size_t i = 0; i < expr.size();)
    {
        if (!word_char(expr[i]) || std::isdigit(static_cast<unsigned char>(expr[i])))
        {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < expr.size() && word_char(expr[j]))
            ++j;
        auto name = expr.substr(i, j - i);
        bool call = expr.find_first_not_of(' ', j) != std::string::npos && expr[expr.find_first_not_of(' ', j)] == '(';
        i = j;
        if (call || !visited.insert(name).second)
            continue;
        for (std::size_t l = scan.begin; l < scan.end; ++l)
        {
            const auto &line = scan.lines[l];
            for (auto at = line.find(name); at != std::string::npos; at = line.find(name, at + 1))
            {
                if ((at && word_char(line[at - 1])) || (at + name.size() < line.size() && word_char(line[at + name.size()])))
                    continue;
                auto eq = line.find_first_not_of(' ', at + name.size());
                if (eq == std::string::npos || line[eq] != '=' || (eq + 1 < line.size() && line[eq + 1] == '='))
                    continue;
                auto rhs = line.substr(eq + 1);
                rhs = rhs.substr(0, rhs.find_first_of(",)"));
                if (auto v = resolve_size(scan, rhs, visited))
                    return v;
            }
        }
    }
    return std::nullopt;
}
}

std::vector<WorldRuiTemplate> shipped_world_ruis(const std::filesystem::path &game)
{
    static std::mutex lock;
    static std::map<std::filesystem::path, std::vector<WorldRuiTemplate>> cache;
    std::lock_guard guard(lock);
    if (auto it = cache.find(game); it != cache.end())
        return it->second;
    std::map<std::string, WorldRuiTemplate> found;
    std::map<std::string, std::size_t> sites;
    std::error_code ec;
    const auto vscripts = game / "platform" / "scripts" / "vscripts";
    static const std::regex function_head(R"(^\s*(?:[\w<>,\s]+?\s)?function\s+(\w+)\s*\()");
    for (auto it = std::filesystem::recursive_directory_iterator(vscripts, ec);
         !game.empty() && !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    {
        const auto ext = it->path().extension();
        const auto rel = std::filesystem::relative(it->path(), vscripts, ec).generic_string();
        if (!it->is_regular_file(ec) || (ext != ".nut" && ext != ".gnut") || rel.find(".bak") != rel.npos ||
            rel.find(".before") != rel.npos)
            continue;
        WorldRuiScan scan;
        std::ifstream in(it->path(), std::ios::binary);
        std::string line;
        bool any = false;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            any |= line.find("RUI_DRAW_WORLD") != line.npos;
            scan.lines.push_back(std::move(line));
        }
        if (!any)
            continue;
        std::vector<std::size_t> heads;
        for (std::size_t l = 0; l < scan.lines.size(); ++l)
            if (scan.lines[l].find("function") != std::string::npos && std::regex_search(scan.lines[l], function_head))
                heads.push_back(l);
        for (std::size_t l = 0; l < scan.lines.size(); ++l)
        {
            const auto &text = scan.lines[l];
            auto at = text.find("RuiCreate(");
            if (at == text.npos || text.find("RUI_DRAW_WORLD") == text.npos)
                continue;
            auto args = call_arguments(text, text.find('(', at));
            if (args.size() < 2)
                continue;
            auto asset = trim(args[0]);
            if (!asset.starts_with("$\"") || asset.back() != '"')
                continue;
            asset = asset.substr(2, asset.size() - 3);
            auto topo = trim(args[1]);
            // Variable the RUI is stored in (var rui = RuiCreate(...)); its RuiSet* calls are the arguments.
            auto lhs = trim(text.substr(0, text.rfind('=', at)));
            lhs = lhs.substr(lhs.find_last_of(" \t") == std::string::npos ? 0 : lhs.find_last_of(" \t") + 1);
            auto head = std::upper_bound(heads.begin(), heads.end(), l);
            scan.begin = head == heads.begin() ? 0 : *(head - 1);
            scan.end = head == heads.end() ? scan.lines.size() : *head;
            ++sites[asset];
            if (found.contains(asset))
                continue;
            // The topology this RUI draws on, and its width/height arguments (Worldspace: 3, 4; CreatePlane: 2, 3).
            std::optional<double> width, height;
            for (std::size_t k = scan.begin; k < scan.end && !width; ++k)
            {
                const auto &t = scan.lines[k];
                if (t.find(topo) == t.npos || t.find('=') == t.npos)
                    continue;
                for (auto [api, w, h] : {std::tuple{"CreateRUITopology_Worldspace(", 2u, 3u},
                                         std::tuple{"RuiTopology_CreatePlane(", 1u, 2u}})
                {
                    auto c = t.find(api);
                    if (c == t.npos)
                        continue;
                    auto a = call_arguments(t, t.find('(', c));
                    if (a.size() <= h)
                        continue;
                    std::set<std::string> v1, v2;
                    width = resolve_size(scan, a[w], v1);
                    height = resolve_size(scan, a[h], v2);
                }
            }
            if (!width || !height)
                continue;
            WorldRuiTemplate rui;
            rui.asset = asset;
            rui.width = *width;
            rui.height = *height;
            rui.source = rel;
            // Arguments the call site sets right after creating it.
            for (std::size_t k = l + 1; k < scan.end; ++k)
            {
                const auto &t = scan.lines[k];
                if (t.find("RuiCreate(") != t.npos)
                    break; // the next RUI's arguments
                auto s = t.find("RuiSet");
                if (s == t.npos)
                    continue;
                auto open = t.find('(', s);
                if (open == t.npos)
                    continue;
                auto api = t.substr(s + 6, open - s - 6);
                auto a = call_arguments(t, open);
                if (a.size() < 3)
                    continue;
                auto name = trim(a[1]), value = trim(a[2]);
                if (trim(a[0]) != lhs)
                    continue;
                if (name.size() < 3 || name.front() != '"' || name.back() != '"')
                    continue;
                name = name.substr(1, name.size() - 2);
                if (!map_scripts::identifier(name))
                    continue;
                std::string type = api == "String" ? "string" : api == "Float" ? "float" : api == "Int" ? "int"
                                 : api == "Bool" ? "bool" : api == "Float3" ? "float3" : api == "Image" ? "image" : "";
                if (type.empty())
                    continue;
                std::string literal;
                char *end{};
                if (type == "string")
                    literal = value.size() >= 2 && value.front() == '"' ? value.substr(1, value.size() - 2) : name;
                else if (type == "image")
                    literal = value.starts_with("$\"") && value.back() == '"' ? value.substr(2, value.size() - 3) : "";
                else if (type == "bool")
                    literal = value == "true" || value == "false" ? value : "";
                else if (type != "float3" && !value.empty() && (std::strtod(value.c_str(), &end), *end == 0))
                    literal = value;
                if (!literal.empty() && literal.find('"') == literal.npos &&
                    std::none_of(rui.args.begin(), rui.args.end(), [&](const auto &x) { return x.first == name; }))
                    rui.args.push_back({name, type + ":" + literal});
            }
            found.emplace(asset, std::move(rui));
        }
    }
    std::vector<WorldRuiTemplate> out;
    for (auto &[asset, rui] : found)
    {
        rui.call_sites = sites[asset];
        out.push_back(std::move(rui));
    }
    auto strings = [](const WorldRuiTemplate &r) {
        return std::count_if(r.args.begin(), r.args.end(), [](const auto &a) { return a.second.starts_with("string:"); });
    };
    std::sort(out.begin(), out.end(), [&](const WorldRuiTemplate &a, const WorldRuiTemplate &b) {
        auto sa = strings(a), sb = strings(b);
        if (sa != sb)
            return sa > sb;
        if (a.call_sites != b.call_sites)
            return a.call_sites > b.call_sites;
        return a.asset < b.asset;
    });
    return cache[game] = out;
}
bool place_world_rui(Editor &editor, Vec3 origin, const WorldRuiTemplate &rui, std::string &error)
{
    if (rui.asset.empty() || !(rui.width > 0) || !(rui.height > 0))
        return error = "World RUI template has no asset or size", false;
    Document next = editor.document();
    if (next.next_id >= max_next_id)
        return error = "No object ids left", false;
    Entity e;
    e.id = next.next_id++;
    auto num = [](double v) {
        char b[64];
        std::snprintf(b, sizeof b, "%.6g", v);
        return std::string(b);
    };
    e.set_property("classname", "info_target");
    e.set_property("origin", num(origin.x) + " " + num(origin.y) + " " + num(origin.z));
    e.set_property("angles", "0 0 0");
    e.set_property(std::string(map_scripts::world_rui_key), rui.asset);
    e.set_property(std::string(map_scripts::world_rui_size_key), num(rui.width) + " " + num(rui.height));
    for (const auto &[name, value] : rui.args)
        e.set_property(std::string(map_scripts::world_rui_arg_prefix) + name, value);
    next.entities.push_back(std::move(e));
    return editor.apply_document(std::move(next), error);
}
bool world_rui_shape(const Entity &entity, WorldRuiShape &out)
{
    using namespace map_scripts;
    out = {};
    out.asset = entity.property(world_rui_key);
    // A VGUI screen is a plane placed the same way.
    const bool vgui = out.asset.empty();
    if (vgui)
        out.asset = entity.property(vgui_key);
    if (out.asset.empty())
        return false;
    const auto read = [&](std::string_view key, std::size_t count, std::vector<double> &v) {
        std::istringstream in(entity.property(key));
        v.clear();
        for (double n; in >> n;)
            v.push_back(n);
        return v.size() == count && std::all_of(v.begin(), v.end(), [](double n) { return std::isfinite(n); });
    };
    std::vector<double> v;
    Vec3 base{}, angles{};
    if (read("origin", 3, v))
        base = {v[0], v[1], v[2]};
    if (read("angles", 3, v))
        angles = {v[0], v[1], v[2]};
    const double turn = std::acos(-1.0) / 180;
    const double sp = std::sin(angles.x * turn), cp = std::cos(angles.x * turn), sy = std::sin(angles.y * turn),
                 cy = std::cos(angles.y * turn), sr = std::sin(angles.z * turn), cr = std::cos(angles.z * turn);
    const Vec3 forward{cp * cy, cp * sy, -sp}, right{-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp},
        up{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
    const auto world = [&](double f, double r, double u) { return forward * f + right * r + up * u; };
    if (!vgui && read(world_rui_move_key, 3, v))
        out.move = {v[0], v[1], v[2]};
    const auto topology = vgui ? std::string() : std::string(entity.property(world_rui_topology_key));
    if (topology == "sphere")
    {
        if (!read(world_rui_sphere_key, 4, v) || std::any_of(v.begin(), v.end(), [](double n) { return !(n > 0); }))
            return false;
        const auto at = [&](double h, double t) {
            h *= v[1] * turn, t *= v[2] * turn;
            return base + (forward * (std::cos(h) * std::cos(t)) + right * (std::sin(h) * std::cos(t)) - up * std::sin(t)) * v[0];
        };
        const auto steps = [&](double arc) { return (std::max)(1, int(std::ceil((std::min)(arc, 360.0) / v[3]))); };
        const int across = steps(v[1]), along = steps(v[2]);
        for (int i = 0; i < across; ++i)
            out.outline.push_back(at(double(i) / across - .5, -.5));
        for (int i = 0; i < along; ++i)
            out.outline.push_back(at(.5, double(i) / along - .5));
        for (int i = across; i > 0; --i)
            out.outline.push_back(at(double(i) / across - .5, .5));
        for (int i = along; i > 0; --i)
            out.outline.push_back(at(-.5, double(i) / along - .5));
        out.center = at(0, 0);
        return true;
    }
    Vec3 corner = base, across{}, along{};
    if (topology == "vectors")
    {
        if (!read(world_rui_right_key, 3, v))
            return false;
        across = world(v[0], v[1], v[2]);
        if (!read(world_rui_down_key, 3, v))
            return false;
        along = world(v[0], v[1], v[2]);
    }
    else
    {
        if (!read(vgui ? vgui_size_key : world_rui_size_key, 2, v) || !(v[0] > 0 && v[1] > 0))
            return false;
        corner = base + world(0, v[0] * -.5, v[1] * .5), across = world(0, v[0], 0), along = world(0, 0, -v[1]);
    }
    out.outline = {corner, corner + across, corner + across + along, corner + along};
    out.center = corner + (across + along) * .5;
    return true;
}
bool place_world_rui(Editor &editor, Vec3 origin, std::string &error)
{
    const auto game = environment_game_folder();
    const auto ruis = shipped_world_ruis(game);
    if (ruis.empty())
        return error = "No world RUI found in the game scripts (" + game.string() +
                       "/platform/scripts/vscripts); set the game folder", false;
    return place_world_rui(editor, origin, ruis.front(), error);
}
}
