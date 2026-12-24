#include "bindings.hpp"

#include <cctype>

namespace npci
{
namespace
{
int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// The game writes these names in capitals; a data file may use either case.
bool same_text(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const char x = a[i] >= 'a' && a[i] <= 'z' ? static_cast<char>(a[i] - 'a' + 'A') : a[i];
        const char y = b[i] >= 'a' && b[i] <= 'z' ? static_cast<char>(b[i] - 'a' + 'A') : b[i];
        if (x != y)
            return false;
    }
    return true;
}

bool same_name(std::string_view known, std::string_view asked, std::string_view prefix)
{
    if (same_text(known, asked))
        return true;
    return known.size() == prefix.size() + asked.size() && same_text(known.substr(0, prefix.size()), prefix) &&
           same_text(known.substr(prefix.size()), asked);
}

int index_of(const std::vector<std::string>& names, std::string_view asked, std::string_view prefix)
{
    for (std::size_t i = 0; i < names.size(); ++i)
        if (!names[i].empty() && same_name(names[i], asked, prefix))
            return static_cast<int>(i);
    return -1;
}

bool fits_u32(std::int64_t value)
{
    return value >= 0 && value <= 0xffffffffll;
}

bool is_width(std::int64_t size)
{
    return size == 1 || size == 2 || size == 4 || size == 8;
}

// Reads 1 build. Every mistake is added to `problems`; the build is used only when there is none.
bool read_build(const Json& json, Build& out, Problems& problems)
{
    const std::size_t before = problems.size();
    text(json, "id", out.id);
    const std::string where = "build \"" + out.id + "\": ";
    const auto wrong = [&](const std::string& what) { problems.push_back(where + what); };

    std::int64_t number = 0;
    if (integer(json, "time_date_stamp", number) && fits_u32(number))
        out.time_date_stamp = static_cast<std::uint32_t>(number);
    else
        wrong("time_date_stamp is missing");
    if (integer(json, "size_of_image", number) && fits_u32(number) && number > 0)
        out.size_of_image = static_cast<std::uint32_t>(number);
    else
        wrong("size_of_image is missing");

    if (const Json* const sizes = member(json, "sizes"); sizes && sizes->IsObject())
        for (const auto& entry : json_members(*sizes))
        {
            if (number_of(entry.value, number) && fits_u32(number))
                out.sizes[entry.name.GetString()] = static_cast<std::uint32_t>(number);
            else
                wrong(std::string("size of ") + entry.name.GetString() + " is not a number");
        }

    if (const Json* const sites = member(json, "sites"); sites && sites->IsObject())
        for (const auto& entry : json_members(*sites))
        {
            const std::string name = entry.name.GetString();
            Site site;
            std::string bytes;
            if (!integer(entry.value, "rva", number) || !fits_u32(number))
            {
                wrong("site " + name + " has no rva");
                continue;
            }
            site.rva = static_cast<std::uint32_t>(number);
            text(entry.value, "bytes", bytes);
            site.bytes = parse_bytes(bytes);
            // A place that cannot be checked is never called or hooked.
            if (site.bytes.empty())
            {
                wrong("site " + name + " has no bytes to check");
                continue;
            }
            if (static_cast<std::uint64_t>(site.rva) + site.bytes.size() > out.size_of_image)
            {
                wrong("site " + name + " lies outside the image");
                continue;
            }
            flag(entry.value, "may_be_hooked", site.may_be_hooked);
            out.sites[name] = std::move(site);
        }

    if (const Json* const globals = member(json, "globals"); globals && globals->IsObject())
        for (const auto& entry : json_members(*globals))
        {
            if (number_of(entry.value, number) && number >= 0 && number < out.size_of_image)
                out.globals[entry.name.GetString()] = static_cast<std::uint32_t>(number);
            else
                wrong(std::string("global ") + entry.name.GetString() + " is not an address inside the image");
        }

    // "fields": { "npc": { "state": ["0x5a6c", 4] } } becomes "npc.state".
    if (const Json* const groups = member(json, "fields"); groups && groups->IsObject())
        for (const auto& group : json_members(*groups))
        {
            if (!group.value.IsObject())
                continue;
            const std::string owner = group.name.GetString();
            std::uint32_t owner_size = 0;
            const bool sized = out.size(owner, owner_size);
            for (const auto& entry : json_members(group.value))
            {
                const std::string name = owner + "." + entry.name.GetString();
                std::int64_t at = 0, size = 0;
                if (!entry.value.IsArray() || entry.value.Size() != 2 || !number_of(entry.value[0], at) ||
                    !number_of(entry.value[1], size) || !fits_u32(at) || !fits_u32(size))
                {
                    wrong("field " + name + " is not [offset, size]");
                    continue;
                }
                if (sized && static_cast<std::uint64_t>(at) + static_cast<std::uint64_t>(size) > owner_size)
                {
                    wrong("field " + name + " lies outside its object");
                    continue;
                }
                out.fields[name] = Field{static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(size)};
            }
        }

    // "values": { "state": { "combat": 3 }, "nav_type": { "traverse": [5, 6, 7] } } becomes "state.combat".
    if (const Json* const groups = member(json, "values"); groups && groups->IsObject())
        for (const auto& group : json_members(*groups))
        {
            if (!group.value.IsObject())
                continue;
            for (const auto& entry : json_members(group.value))
            {
                const std::string name = std::string(group.name.GetString()) + "." + entry.name.GetString();
                std::vector<std::int64_t> numbers;
                bool good = true;
                if (entry.value.IsArray())
                    for (const Json& item : entry.value.GetArray())
                    {
                        good = good && number_of(item, number);
                        numbers.push_back(number);
                    }
                else
                {
                    good = number_of(entry.value, number);
                    numbers.push_back(number);
                }
                if (good && !numbers.empty())
                    out.values[name] = std::move(numbers);
                else
                    wrong("value " + name + " is not a number or a list of numbers");
            }
        }

    // "access": { "npc.state": { "type": "int", "set": { "site": "set_state", "call": "this_int" } } }
    if (const Json* const rows = member(json, "access"); rows && rows->IsObject())
        for (const auto& entry : json_members(*rows))
        {
            const std::string name = entry.name.GetString();
            Access access;
            if (!entry.value.IsObject() || !text(entry.value, "type", access.type))
            {
                wrong("access " + name + " has no \"type\"");
                continue;
            }
            text(entry.value, "of", access.of);
            text(entry.value, "read_only", access.read_only);
            if (const Json* const set = member(entry.value, "set"))
            {
                if (set->IsString())
                    access.direct = std::string_view(set->GetString()) == "direct";
                else if (set->IsObject())
                {
                    text(*set, "site", access.site);
                    text(*set, "call", access.call);
                }
                if (!access.direct && (access.site.empty() || access.call.empty()))
                {
                    wrong("access " + name + ": \"set\" is \"direct\" or names a \"site\" and its \"call\"");
                    continue;
                }
            }
            else if (access.read_only.empty())
            {
                wrong("access " + name + " has neither \"set\" nor a \"read_only\" reason");
                continue;
            }
            if (!out.fields.count(name))
            {
                wrong("access " + name + " names a field the bindings do not have");
                continue;
            }
            out.access[name] = std::move(access);
        }

    out.conditions = texts(json, "conditions");
    out.schedules = texts(json, "schedules");

    if (const Json* const writes = member(json, "drop_schedule"); writes && writes->IsArray())
    {
        std::uint32_t npc_size = 0;
        const bool sized = out.size("npc", npc_size);
        for (const Json& entry : writes->GetArray())
        {
            FieldWrite write;
            std::int64_t at = 0, size = 0, value = 0, from = 0;
            if (!integer(entry, "at", at) || !integer(entry, "size", size) || !fits_u32(at) || !is_width(size))
            {
                wrong("drop_schedule has a step without a usable \"at\" and \"size\"");
                continue;
            }
            write.at = static_cast<std::uint32_t>(at);
            write.size = static_cast<std::uint32_t>(size);
            if (integer(entry, "copy_from", from) && fits_u32(from))
            {
                write.copy = true;
                write.from = static_cast<std::uint32_t>(from);
            }
            else if (integer(entry, "value", value))
                write.value = static_cast<std::uint64_t>(value);
            else
            {
                wrong("drop_schedule has a step without \"value\" or \"copy_from\"");
                continue;
            }
            // Without the size of the NPC nothing proves a write stays inside it.
            const std::uint64_t last = (write.copy && write.from > write.at ? write.from : write.at);
            if (!sized || last + write.size > npc_size)
            {
                wrong("drop_schedule writes outside the NPC, or the size of the NPC is not given");
                continue;
            }
            out.drop_schedule.push_back(write);
        }
    }
    return problems.size() == before;
}
} // namespace

const Site* Build::site(std::string_view name) const
{
    const auto found = sites.find(name);
    return found == sites.end() ? nullptr : &found->second;
}

const Field* Build::field(std::string_view name) const
{
    const auto found = fields.find(name);
    return found == fields.end() ? nullptr : &found->second;
}

bool Build::global(std::string_view name, std::uint32_t& out) const
{
    const auto found = globals.find(name);
    if (found == globals.end())
        return false;
    out = found->second;
    return true;
}

bool Build::size(std::string_view name, std::uint32_t& out) const
{
    const auto found = sizes.find(name);
    if (found == sizes.end())
        return false;
    out = found->second;
    return true;
}

bool Build::value(std::string_view name, std::int64_t& out) const
{
    const std::vector<std::int64_t>* const found = list(name);
    if (!found || found->empty())
        return false;
    out = found->front();
    return true;
}

const std::vector<std::int64_t>* Build::list(std::string_view name) const
{
    const auto found = values.find(name);
    return found == values.end() ? nullptr : &found->second;
}

int Build::condition(std::string_view name) const
{
    return index_of(conditions, name, "COND_");
}

int Build::schedule(std::string_view name) const
{
    return index_of(schedules, name, "SCHED_");
}

const Build* BuildTable::find(std::uint32_t time_date_stamp, std::uint32_t size_of_image) const
{
    for (const Build& build : builds)
        if (build.time_date_stamp == time_date_stamp && build.size_of_image == size_of_image)
            return &build;
    return nullptr;
}

std::vector<int> parse_bytes(std::string_view text)
{
    std::vector<int> out;
    bool any_byte = false;
    std::size_t at = 0;
    while (at < text.size())
    {
        if (std::isspace(static_cast<unsigned char>(text[at])))
        {
            ++at;
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end])))
            ++end;
        const std::string_view word = text.substr(at, end - at);
        at = end;
        if (word == "?" || word == "??")
        {
            out.push_back(kAnyByte);
            continue;
        }
        if (word.size() != 2 || hex_digit(word[0]) < 0 || hex_digit(word[1]) < 0)
            return {};
        out.push_back(hex_digit(word[0]) * 16 + hex_digit(word[1]));
        any_byte = true;
    }
    return any_byte ? out : std::vector<int>{};
}

bool read_builds(std::string_view text, BuildTable& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text, json, error))
    {
        problems.push_back("builds: " + error);
        return false;
    }
    const Json* const builds = member(json, "builds");
    if (!builds || !builds->IsArray())
    {
        problems.push_back("builds: there is no \"builds\" list");
        return false;
    }
    BuildTable table;
    for (const Json& entry : builds->GetArray())
    {
        Build build;
        if (read_build(entry, build, problems))
            table.builds.push_back(std::move(build));
    }
    if (table.builds.empty())
        return false;
    out = std::move(table);
    return true;
}
} // namespace npci
