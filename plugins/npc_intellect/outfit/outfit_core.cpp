#include "outfit_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "../knowledge/settings_section.hpp"

namespace npci
{
namespace
{
constexpr std::pair<const char*, GiftHow> kHow[] = {
    {"add", GiftHow::add}, {"scale", GiftHow::scale}, {"at_least", GiftHow::at_least}};
constexpr std::pair<const char*, GiftSide> kSides[] = {
    {"own", GiftSide::own}, {"other", GiftSide::other}, {"all", GiftSide::all}};

template <typename T, std::size_t N>
void choose(SettingsSection& section, const char* name, const std::pair<const char*, T> (&all)[N], T& out,
            const std::string& place, SettingsReport& report)
{
    std::string word;
    section.words(name, word);
    const auto found =
        std::find_if(std::begin(all), std::end(all), [&](const auto& entry) { return word == entry.first; });
    if (found != std::end(all))
    {
        out = found->second;
        return;
    }
    std::string known;
    for (const auto& entry : all)
        known += (known.empty() ? "" : ", ") + std::string(entry.first);
    report.errors.push_back(place + ": " + name + " is one of " + known);
}

template <typename Read>
void each(const Json* rows, const std::string& where, SettingsReport& report, Read read)
{
    if (!rows || !rows->IsArray())
    {
        report.errors.push_back(where + " needs a list of rows");
        return;
    }
    std::size_t index = 0;
    for (const Json& entry : rows->GetArray())
    {
        std::string id;
        if (entry.IsObject())
            text(entry, "id", id);
        const std::string place = where + "." + (id.empty() ? std::to_string(index) : id);
        SettingsSection part(&entry, place, report);
        read(entry, part, place);
        ++index;
    }
}

void read_id(SettingsSection& part, const std::string& place, std::vector<std::string>& ids, std::string& id,
             SettingsReport& report)
{
    part.words("id", id);
    if (id.empty() || std::find(ids.begin(), ids.end(), id) != ids.end())
        report.errors.push_back(place + " needs an id of its own");
    ids.push_back(id);
}

std::vector<std::string> words_of(const Json& entry, SettingsSection& part, const char* name)
{
    part.nested(name);
    return entry.IsObject() ? texts(entry, name) : std::vector<std::string>{};
}

// A model, or several to try in order, for a part of the name of the model somebody has.
std::vector<std::pair<std::string, std::string>> read_swap(SettingsSection& part, const std::string& place,
                                                           SettingsReport& report)
{
    std::vector<std::pair<std::string, std::string>> out;
    const Json* const swap = part.nested("swap");
    if (!swap)
        return out;
    bool good = swap->IsObject();
    if (good)
        for (const auto& pair : swap->GetObject())
        {
            const auto wears = [&](const Json& model) {
                good = good && model.IsString();
                if (model.IsString())
                    out.emplace_back(pair.name.GetString(), model.GetString());
            };
            if (pair.value.IsArray())
                for (const Json& model : pair.value.GetArray())
                    wears(model);
            else
                wears(pair.value);
        }
    if (!good)
        report.errors.push_back(place + ".swap needs a model, or several to try in order, for a model");
    return out;
}

// Left out: no test.
SoldierTests read_tests(SettingsSection& part, const char* name, const std::string& place, SettingsReport& report)
{
    SoldierTests out;
    const Json* const object = part.nested(name);
    if (!object)
        return out;
    if (!object->IsObject())
    {
        report.errors.push_back(place + "." + name + " needs facts with true or false");
        return out;
    }
    const std::vector<std::string>& known = soldier_fact_names();
    for (const auto& entry : object->GetObject())
    {
        const std::string fact = entry.name.GetString();
        if (std::find(known.begin(), known.end(), fact) == known.end() || !entry.value.IsBool())
            report.errors.push_back(place + "." + name + "." + fact + " is no known fact with true or false");
        else
            out.emplace_back(fact, entry.value.GetBool());
    }
    return out;
}

Spread read_spread(const Json* object, const std::string& place, SettingsReport& report, double* per_rank = nullptr)
{
    Spread out;
    SettingsSection section(object, place, report);
    section.share("middle", out.middle);
    section.share("margin", out.margin);
    if (per_rank)
        section.number("per_rank", *per_rank, -1, 1);
    return out;
}

TraitCurves read_curves(const Json* object, const std::string& place, SettingsReport& report)
{
    TraitCurves out;
    if (!object || !object->IsObject())
    {
        report.errors.push_back(place + " needs traits by name");
        return out;
    }
    constexpr double kEndless = SettingsSection::kUnbounded;
    for (const auto& entry : object->GetObject())
    {
        const std::string name = entry.name.GetString();
        const std::string where = place + "." + name;
        TraitCurve curve;
        curve.least = -kEndless;
        curve.most = kEndless;
        SettingsSection section(&entry.value, where, report);
        section.number("margin", curve.margin);
        if (section.nested("least"))
            section.number("least", curve.least, -kEndless);
        if (section.nested("most"))
            section.number("most", curve.most, -kEndless);
        const Json* const middle = section.nested("middle");
        const Json* const points = section.nested("points");
        bool good = (middle != nullptr) != (points != nullptr);
        if (good && middle)
        {
            good = middle->IsNumber();
            if (good)
                curve.points.emplace_back(0.0, middle->GetDouble());
        }
        else if (good)
        {
            good = points->IsArray() && !points->Empty();
            if (good)
                for (const Json& point : points->GetArray())
                {
                    if (!point.IsArray() || point.Size() != 2 || !point[0].IsNumber() || !point[1].IsNumber() ||
                        (!curve.points.empty() && point[0].GetDouble() <= curve.points.back().first))
                    {
                        good = false;
                        break;
                    }
                    curve.points.emplace_back(point[0].GetDouble(), point[1].GetDouble());
                }
        }
        if (!good)
            report.errors.push_back(where + " needs middle, or points [seniority, value] in rising order");
        if (curve.least > curve.most)
            report.errors.push_back(where + " has least above most");
        out.emplace(name, std::move(curve));
    }
    return out;
}

void read_gift(SettingsSection& part, const std::string& place, Gift& out, SettingsReport& report)
{
    part.words("gives", out.trait);
    if (out.trait.empty())
        report.errors.push_back(place + " needs the trait it gives");
    part.number("value", out.value, -SettingsSection::kUnbounded);
    choose(part, "how", kHow, out.how, place, report);
}

// Who may have it and the weapons to try, the same in every row that gives weapons.
template <class Row>
void read_who_and_weapons(SettingsSection& part, const std::string& place, Row& row, SettingsReport& report)
{
    row.rank_low = -SettingsSection::kUnbounded;
    row.rank_high = SettingsSection::kUnbounded;
    if (const Json* const ranks = part.nested("ranks"))
    {
        const bool good = ranks->IsArray() && !ranks->Empty() && (*ranks)[0].IsNumber() &&
                          (ranks->Size() == 1 || (ranks->Size() == 2 && (*ranks)[1].IsNumber()));
        if (good)
            row.rank_low = (*ranks)[0].GetDouble();
        if (good && ranks->Size() == 2)
            row.rank_high = (*ranks)[1].GetDouble();
        if (!good || row.rank_low > row.rank_high)
            report.errors.push_back(place + ".ranks needs the lowest rank and may have the highest");
    }
    row.when = read_tests(part, "when", place, report);
    if (const Json* const weapons = part.nested("weapons"))
    {
        bool good = weapons->IsArray();
        if (good)
            for (const Json& one : weapons->GetArray())
            {
                std::vector<std::string> names;
                if (one.IsString())
                    names.emplace_back(one.GetString());
                else if (one.IsArray())
                    for (const Json& name : one.GetArray())
                        if (name.IsString())
                            names.emplace_back(name.GetString());
                good = good && (one.IsString() || (one.IsArray() && names.size() == one.Size()));
                row.weapons.push_back(std::move(names));
            }
        if (!good)
            report.errors.push_back(place + ".weapons needs weapon names or lists of them, an empty list for his own");
    }
}

std::map<std::string, double, std::less<>> read_abilities(SettingsSection& part, const std::string& place,
                                                          SettingsReport& report)
{
    std::map<std::string, double, std::less<>> out;
    const Json* const abilities = part.nested("abilities");
    if (!abilities)
        return out;
    if (abilities->IsObject())
        for (const auto& ability : abilities->GetObject())
            if (ability.value.IsNumber())
                out.emplace(ability.name.GetString(), ability.value.GetDouble());
            else
                report.errors.push_back(place + ".abilities." + ability.name.GetString() + " needs a number");
    else
        report.errors.push_back(place + ".abilities needs names with numbers");
    return out;
}

RoleRow read_role(const Json& entry, SettingsSection& part, const std::string& place, SettingsReport& report)
{
    RoleRow row;
    part.positive("share", row.share);
    read_who_and_weapons(part, place, row, report);
    row.ordnance = words_of(entry, part, "ordnance");
    row.purposes = words_of(entry, part, "purposes");
    row.immune = words_of(entry, part, "immune");
    if (const Json* const spread = part.nested("seniority"))
        row.seniority = read_spread(spread, place + ".seniority", report);
    if (const Json* const traits = part.nested("traits"))
        row.traits = read_curves(traits, place + ".traits", report);
    row.abilities = read_abilities(part, place, report);
    if (const Json* const auras = part.nested("auras"))
        each(auras, place + ".auras", report, [&](const Json&, SettingsSection& aura, const std::string& where) {
            Aura one;
            read_gift(aura, where, one.gift, report);
            aura.positive("radius", one.radius);
            choose(aura, "side", kSides, one.side, where, report);
            one.to = read_tests(aura, "to", where, report);
            one.while_ = read_tests(aura, "while", where, report);
            if (aura.nested("self"))
                aura.toggle("self", one.self);
            row.auras.push_back(std::move(one));
        });
    return row;
}

template <typename T> const T* pick(const std::vector<T>& all, Random& chance)
{
    return all.empty() ? nullptr : &all[chance.index(all.size())];
}
} // namespace

const std::vector<std::string>& soldier_fact_names()
{
    static const std::vector<std::string> names{"mechanical", "disoriented", "stood_down", "downed", "leader"};
    return names;
}

bool holds(const SoldierTests& tests, const SoldierFacts& facts)
{
    return std::all_of(tests.begin(), tests.end(), [&](const auto& test) {
        const auto fact = facts.find(test.first);
        return fact != facts.end() && fact->second == test.second;
    });
}

double curve_at(const TraitCurve& curve, double seniority)
{
    if (curve.points.empty())
        return 0;
    const auto above = std::find_if(curve.points.begin(), curve.points.end(),
                                    [&](const auto& point) { return point.first >= seniority; });
    if (above == curve.points.begin())
        return above->second;
    if (above == curve.points.end())
        return curve.points.back().second;
    const auto below = std::prev(above);
    return below->second +
           (above->second - below->second) * (seniority - below->first) / (above->first - below->first);
}

bool read_outfit_settings(std::string_view text_in, OutfitSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text_in, json, error))
    {
        problems.push_back("outfit: " + error);
        return false;
    }
    SettingsReport report;
    OutfitSettings next;
    {
        SettingsSection file(&json, "outfit", report);
        std::string format;
        file.words("format", format);
        file.positive("interval", next.interval);
        file.words("heal_trait", next.heal_trait);
        file.words("health_trait", next.health_trait);
        next.seniority = read_spread(file.nested("seniority"), "seniority", report, &next.per_rank);
        next.traits = read_curves(file.nested("traits"), "traits", report);
        std::vector<std::string> ids;
        each(file.nested("roles"), "roles", report,
             [&](const Json& entry, SettingsSection& part, const std::string& place) {
                 std::string id;
                 read_id(part, place, ids, id, report);
                 RoleRow row = read_role(entry, part, place, report);
                 row.id = std::move(id);
                 next.roles.push_back(std::move(row));
             });
        const std::vector<std::string> roles = ids;
        ids.clear();
        each(file.nested("second_weapons"), "second_weapons", report,
             [&](const Json& entry, SettingsSection& part, const std::string& place) {
                 SecondWeaponRow row;
                 read_id(part, place, ids, row.id, report);
                 part.number("every", row.every, 1);
                 read_who_and_weapons(part, place, row, report);
                 row.purposes = words_of(entry, part, "purposes");
                 next.second_weapons.push_back(std::move(row));
             });
        ids.clear();
        each(file.nested("experience"), "experience", report,
             [&](const Json&, SettingsSection& part, const std::string& place) {
                 ExperienceRow row;
                 read_id(part, place, ids, row.id, report);
                 part.share("from", row.from);
                 if (!next.experience.empty() && row.from <= next.experience.back().from)
                     report.errors.push_back(place + ": from has to rise from row to row");
                 next.experience.push_back(std::move(row));
             });
        ids.clear();
        each(file.nested("looks"), "looks", report,
             [&](const Json& entry, SettingsSection& part, const std::string& place) {
                 LookRow row;
                 read_id(part, place, ids, row.id, report);
                 row.roles = words_of(entry, part, "roles");
                 for (const std::string& role : row.roles)
                     if (std::find(roles.begin(), roles.end(), role) == roles.end())
                         report.errors.push_back(place + ": there is no role " + role);
                 row.bodygroups = words_of(entry, part, "bodygroups");
                 if (part.nested("empty"))
                     part.share("empty", row.empty);
                 row.swap = read_swap(part, place, report);
                 if (const Json* const skins = part.nested("skins"))
                 {
                     bool good = skins->IsArray();
                     if (good)
                         for (const Json& skin : skins->GetArray())
                         {
                             good = good && skin.IsInt();
                             if (skin.IsInt())
                                 row.skins.push_back(skin.GetInt());
                         }
                     if (!good)
                         report.errors.push_back(place + ".skins needs whole numbers");
                 }
                 next.looks.push_back(std::move(row));
             });
        ids.clear();
        if (const Json* const rows = file.nested("skins"))
            each(rows, "skins", report, [&](const Json& entry, SettingsSection& part, const std::string& place) {
                SkinRow row;
                read_id(part, place, ids, row.id, report);
                row.models = words_of(entry, part, "models");
                if (row.models.empty())
                    report.errors.push_back(place + ".models needs a part of the name of a model");
                const Json* const shares = part.nested("shares");
                bool good = shares && shares->IsObject();
                if (good)
                    for (const auto& pair : shares->GetObject())
                    {
                        good = good && pair.value.IsNumber() && pair.value.GetDouble() >= 0;
                        if (pair.value.IsNumber())
                            row.shares.emplace_back(pair.name.GetString(), pair.value.GetDouble());
                    }
                if (!good)
                    report.errors.push_back(place + ".shares needs a number from 0 up for each skin");
                row.swap = read_swap(part, place, report);
                next.skins.push_back(std::move(row));
            });
        ids.clear();
        if (const Json* const rows = file.nested("bodies"))
            each(rows, "bodies", report, [&](const Json& entry, SettingsSection& part, const std::string& place) {
                BodyRow row;
                read_id(part, place, ids, row.id, report);
                row.models = words_of(entry, part, "models");
                row.skins = words_of(entry, part, "skins");
                part.words("role", row.role);
                if (std::find(roles.begin(), roles.end(), row.role) == roles.end())
                    report.errors.push_back(place + ": there is no role " + row.role);
                row.abilities = read_abilities(part, place, report);
                if (part.nested("gives_way"))
                    part.toggle("gives_way", row.gives_way);
                if (const Json* const joins = part.nested("joins"))
                {
                    SettingsSection given(joins, place + ".joins", report);
                    if (given.nested("type"))
                        given.words("type", row.type);
                    row.names = words_of(*joins, given, "models");
                    row.beside = words_of(*joins, given, "beside");
                    given.number("share", row.share);
                    if (given.nested("replaces"))
                        given.toggle("replaces", row.replaces);
                    if (given.nested("experience"))
                    {
                        std::string id;
                        given.words("experience", id);
                        const auto step = std::find_if(next.experience.begin(), next.experience.end(),
                                                       [&](const ExperienceRow& one) { return one.id == id; });
                        if (step == next.experience.end())
                            report.errors.push_back(place + ".joins: there is no experience " + id);
                        else
                            row.from = step->from;
                    }
                    if (row.type.empty() == row.names.empty() || row.beside.empty() || !(row.share >= 0))
                        report.errors.push_back(place + ".joins needs a type of NPC or models, beside whom and a share "
                                                        "from 0 up");
                }
                if (row.models.empty() && !row.joins())
                    report.errors.push_back(place + " needs models, a part of the name of a model, or joins");
                next.bodies.push_back(std::move(row));
            });
        if (const Json* const row = file.nested("cloak"))
        {
            SettingsSection part(row, "cloak", report);
            part.words("ability", next.cloak.ability);
            if (next.cloak.ability.empty())
                report.errors.push_back("cloak needs the ability of who can do it");
            part.positive("seconds", next.cloak.seconds);
            SettingsSection pause(part.nested("pause"), "cloak.pause", report);
            pause.number("middle", next.cloak.pause.middle);
            pause.number("margin", next.cloak.pause.margin);
            part.number("stands", next.cloak.stands);
        }
        ids.clear();
        each(file.nested("effects"), "effects", report,
             [&](const Json&, SettingsSection& part, const std::string& place) {
                 EffectRow row;
                 read_id(part, place, ids, row.id, report);
                 part.words("ability", row.ability);
                 if (row.ability.empty())
                     report.errors.push_back(place + " needs the ability of who gives it");
                 part.positive("radius", row.radius);
                 part.positive("seconds", row.seconds);
                 part.number("pause", row.pause);
                 part.number("patient_pause", row.patient_pause);
                 part.number("health_below", row.health_below);
                 choose(part, "side", kSides, row.side, place, report);
                 row.to = read_tests(part, "to", place, report);
                 row.while_ = read_tests(part, "while", place, report);
                 part.words("event", row.event);
                 each(part.nested("gives"), place + ".gives", report,
                      [&](const Json&, SettingsSection& gift, const std::string& where) {
                          Gift one;
                          read_gift(gift, where, one, report);
                          row.gives.push_back(std::move(one));
                      });
                 next.effects.push_back(std::move(row));
             });
    }
    if (!report.finish(problems))
        return false;
    out = std::move(next);
    return true;
}

void OutfitBook::configure(const OutfitSettings& settings)
{
    settings_ = settings;
    ready_ = true;
}

const SkinRow* OutfitBook::skins_of(std::string_view model) const
{
    for (const SkinRow& row : settings_.skins)
        if (std::any_of(row.models.begin(), row.models.end(),
                        [&](const std::string& part) { return model.find(part) != std::string_view::npos; }))
            return &row;
    return nullptr;
}

namespace
{
bool names_part_of(const std::vector<std::string>& parts, std::string_view model)
{
    return std::any_of(parts.begin(), parts.end(),
                       [&](const std::string& part) { return model.find(part) != std::string_view::npos; });
}

// 1 of the skins of each body, by chance, then the others.
std::vector<std::string> shuffled(std::vector<std::string> skins, Random& chance)
{
    std::vector<std::string> out;
    while (!skins.empty())
    {
        const auto at = skins.begin() + static_cast<std::ptrdiff_t>(std::min(
                                            chance.real() * static_cast<double>(skins.size()),
                                            static_cast<double>(skins.size() - 1)));
        out.push_back(*at);
        skins.erase(at);
    }
    return out;
}

// Those he can get instead of his own, by chance. One the level lacks leaves its share to the others, so all are named
// that come before he keeps his own. With one that replaces it he keeps his own only when the level lacks them all.
// The bodies of the highest seniority he has reached come first, then those from lower on. When the level lacks all of
// these too, he gets one he has not reached yet.
std::vector<OtherBody> draw_bodies(const std::vector<BodyRow>& rows, const Recruit& recruit, std::string_view role,
                                   double seniority, Random& chance)
{
    std::map<double, std::vector<const BodyRow*>> steps;
    for (const BodyRow& row : rows)
        if (row.joins() && row.share > 0 && row.role == role && names_part_of(row.beside, recruit.model))
            steps[row.from].push_back(&row);
    const auto above = steps.upper_bound(seniority);
    std::vector<std::vector<const BodyRow*>> order;
    for (auto step = above; step != steps.begin();)
        order.push_back((--step)->second);
    // Who has reached none has his own look, which is that of the step below them all.
    if (order.empty())
        return {};
    for (auto step = above; step != steps.end(); ++step)
        order.push_back(step->second);

    std::vector<OtherBody> out;
    for (std::vector<const BodyRow*>& open : order)
    {
        const bool keeps = std::none_of(open.begin(), open.end(), [](const BodyRow* row) { return row->replaces; });
        double total = keeps ? 1 : 0; // his own
        for (const BodyRow* const row : open)
            total += row->share;
        while (!open.empty())
        {
            double left = chance.real() * total;
            auto next = std::find_if(open.begin(), open.end(), [&](const BodyRow* row) {
                const bool his = left < row->share;
                left -= row->share;
                return his;
            });
            if (next == open.end() && keeps)
                return out;
            if (next == open.end())
                --next; // rounding
            out.push_back({*next, shuffled((*next)->skins, chance)});
            total -= (*next)->share;
            open.erase(next);
        }
        if (keeps)
            return out;
    }
    return out;
}
} // namespace

OwnLooks::Look OwnLooks::of(Handle who, const Look& now) const
{
    const auto known = hidden_.find(who);
    // Somebody else gave him the one he has when it is not the one from here.
    return known != hidden_.end() && known->second.given == now.model ? known->second.own : now;
}

void OwnLooks::gave(Handle who, const Look& own, const std::string& model)
{
    if (model == own.model)
        hidden_.erase(who);
    else
        hidden_[who] = {own, model};
}

void OwnLooks::copied(Handle who, const std::string& from, const std::string& to)
{
    if (const auto known = hidden_.find(who); known != hidden_.end() && known->second.given == from)
        known->second.given = to;
}

void OwnLooks::forget(Handle who)
{
    hidden_.erase(who);
}

void OwnLooks::clear()
{
    hidden_.clear();
}

const BodyRow* OutfitBook::body_of(std::string_view model, const Wears& wears) const
{
    for (const BodyRow& row : settings_.bodies)
        if (names_part_of(row.models, model) &&
            (row.skins.empty() || (wears && std::any_of(row.skins.begin(), row.skins.end(), wears))))
            return &row;
    return nullptr;
}

bool OutfitBook::skin_tells(std::string_view model) const
{
    return std::any_of(settings_.bodies.begin(), settings_.bodies.end(),
                       [&](const BodyRow& row) { return !row.skins.empty() && names_part_of(row.models, model); });
}

OutfitBook::Cloak OutfitBook::cloak(Handle who, bool moves, bool free, double now, Random& chance)
{
    const CloakSettings& settings = settings_.cloak;
    if (settings.ability.empty() || !ability(who, settings.ability))
        return Cloak::stays;
    const auto pause = [&] {
        return std::max(0.0, settings.pause.middle + chance.range(-settings.pause.margin, settings.pause.margin));
    };
    const auto [known, first] = cloaks_.try_emplace(who);
    Cloaked& his = known->second;
    if (first)
        his.next = now + chance.real() * pause();
    if (moves)
        his.moved = now;
    if (his.on)
    {
        // The game ends it by itself when its time is over.
        if (now >= his.until)
            his.on = false;
        else if (!free || now >= his.moved + settings.stands)
        {
            his.on = false;
            his.next = now + pause();
            return Cloak::ends;
        }
        return Cloak::stays;
    }
    if (!moves || !free || now < his.next)
        return Cloak::stays;
    his.on = true;
    his.until = now + settings.seconds;
    his.next = his.until + pause();
    return Cloak::begins;
}

std::string OutfitBook::draw_skin(const SkinRow& row, Random& chance)
{
    double total = 0;
    for (const auto& [skin, share] : row.shares)
        total += share;
    double left = chance.real() * total;
    for (const auto& [skin, share] : row.shares)
    {
        if (left < share)
            return skin;
        left -= share;
    }
    return {};
}

bool OutfitBook::set_skin_share(std::string_view id, std::string_view name, double share)
{
    if (!(share >= 0) || !std::isfinite(share))
        return false;
    for (SkinRow& row : settings_.skins)
        for (auto& [skin, now] : row.shares)
            if (row.id == id && skin == name)
            {
                now = share;
                return true;
            }
    return false;
}

bool OutfitBook::draw(const Recruit& recruit, const Loaded& loaded, Random& chance, Outfit& out, Appearance& look,
                      std::string_view role)
{
    // A body that can give way names only a role that is open to his rank: whoever leads is no machine gunner.
    const bool stays = recruit.body && (!recruit.body->gives_way || recruit.keeps_body);
    const bool named = !role.empty() || stays;
    if (role.empty() && recruit.body &&
        (stays || std::any_of(settings_.roles.begin(), settings_.roles.end(), [&](const RoleRow& row) {
             return row.id == recruit.body->role && recruit.rank >= row.rank_low && recruit.rank <= row.rank_high;
         })))
        role = recruit.body->role;
    Man& man = men_[recruit.who];
    // Another role takes nothing off his back.
    const std::string on_his_back = man.outfit.second_weapon;
    const std::vector<std::string> what_for = man.second_purposes;
    man = {};
    man.squad = recruit.squad;
    man.named = named;
    man.rank = recruit.rank;
    if (recruit.body)
        man.abilities = recruit.body->abilities;

    // The weapon entry of each open role. A role whose weapons this level lacks is not open: its traits fit them.
    struct Open
    {
        const RoleRow* row;
        std::vector<std::string> weapons;
        double wanted;
    };
    std::vector<Open> open;
    double shares = 0;
    for (const RoleRow& row : settings_.roles)
    {
        if (!role.empty() ? row.id != role
                          : recruit.rank < row.rank_low || recruit.rank > row.rank_high ||
                                !holds(row.when, recruit.facts))
            continue;
        Open one{&row, {}, 0};
        bool armed = row.weapons.empty();
        for (const std::vector<std::string>& entry : row.weapons)
        {
            std::copy_if(entry.begin(), entry.end(), std::back_inserter(one.weapons),
                         [&](const std::string& name) { return loaded && loaded(name); });
            armed = entry.empty() || !one.weapons.empty();
            if (armed)
                break;
        }
        if (!armed)
            continue;
        shares += row.share;
        open.push_back(std::move(one));
    }
    if (open.empty())
        return false;

    // Each role is owed its share of the squad with him in it. What it lacks of that is its chance.
    std::map<std::string_view, double> have;
    double mates = 0;
    for (const auto& [who, other] : men_)
        if (who != recruit.who && other.dressed && recruit.squad != kNoSquad && other.squad == recruit.squad &&
            std::any_of(open.begin(), open.end(), [&](const Open& one) { return one.row->id == other.outfit.role; }))
        {
            have[other.outfit.role] += 1;
            mates += 1;
        }
    double total = 0;
    for (Open& one : open)
    {
        const auto count = have.find(one.row->id);
        one.wanted = std::max(0.0, one.row->share / shares * (mates + 1) - (count != have.end() ? count->second : 0));
        total += one.wanted;
    }
    const Open* chosen = &open.back();
    double left = chance.real() * total;
    for (const Open& one : open)
    {
        if (one.wanted > 0 && left < one.wanted)
        {
            chosen = &one;
            break;
        }
        left -= one.wanted;
    }

    const RoleRow& row = *chosen->row;
    Outfit& outfit = man.outfit;
    outfit.role = row.id;
    if (const std::string* const weapon = pick(chosen->weapons, chance))
        outfit.weapon = *weapon;
    outfit.ordnance = row.ordnance;
    outfit.purposes = row.purposes;
    const Spread& spread = row.seniority ? *row.seniority : settings_.seniority;
    outfit.seniority = std::clamp(spread.middle + settings_.per_rank * recruit.rank +
                                      chance.range(-spread.margin, spread.margin),
                                  0.0, 1.0);
    for (const ExperienceRow& step : settings_.experience)
        if (outfit.seniority >= step.from)
            outfit.label = step.id;
    TraitCurves curves = row.traits;
    curves.insert(settings_.traits.begin(), settings_.traits.end());
    for (const auto& [name, curve] : curves)
        outfit.traits.emplace_back(name, std::clamp(curve_at(curve, outfit.seniority) +
                                                        chance.range(-curve.margin, curve.margin),
                                                    curve.least, curve.most));

    look = {};
    look.immune = row.immune;
    if (!recruit.keeps_body && !stays)
        look.bodies = draw_bodies(settings_.bodies, recruit, row.id, outfit.seniority, chance);
    for (const LookRow& one : settings_.looks)
    {
        if (!one.roles.empty() && std::find(one.roles.begin(), one.roles.end(), row.id) == one.roles.end())
            continue;
        if (!recruit.body && !recruit.keeps_body)
            look.swap.insert(look.swap.end(), one.swap.begin(), one.swap.end());
        for (const std::string& group : one.bodygroups)
        {
            // A later row decides for its roles what an earlier one said for all.
            std::erase_if(look.bodygroups, [&](const BodygroupChoice& was) { return was.group == group; });
            const double choice = chance.real();
            look.bodygroups.push_back({group, choice, one.empty > 0 && chance.real() < one.empty});
        }
        if (const int* const skin = pick(one.skins, chance))
            look.skin = *skin;
    }
    // The first is given at once, then each man of the number the row says.
    for (const SecondWeaponRow& second : settings_.second_weapons)
    {
        if (!on_his_back.empty())
            break;
        const bool has_all = !second.purposes.empty() &&
                             std::all_of(second.purposes.begin(), second.purposes.end(), [&](const std::string& one) {
                                 return std::find(outfit.purposes.begin(), outfit.purposes.end(), one) !=
                                        outfit.purposes.end();
                             });
        if (has_all || recruit.rank < second.rank_low || recruit.rank > second.rank_high ||
            !holds(second.when, recruit.facts))
            continue;
        std::vector<std::string> there;
        for (const std::vector<std::string>& entry : second.weapons)
        {
            std::copy_if(entry.begin(), entry.end(), std::back_inserter(there),
                         [&](const std::string& name) { return loaded && loaded(name); });
            if (!there.empty())
                break;
        }
        if (there.empty())
            continue;
        const auto [count, first] = since_second_.try_emplace(second.id, 0);
        if (!first && ++count->second < second.every)
            continue;
        count->second = 0;
        outfit.second_weapon = *pick(there, chance);
        man.second_purposes = second.purposes;
        break;
    }
    man.dressed = true;
    if (!on_his_back.empty())
    {
        man.second_purposes = what_for;
        has_second_weapon(recruit.who, on_his_back);
        out = outfit;
        out.second_weapon.clear();
        return true;
    }
    out = outfit;
    // His only once he really has it.
    outfit.second_weapon.clear();
    return true;
}

bool OutfitBook::decided(Handle who) const
{
    return men_.contains(who);
}

bool OutfitBook::outranks(Handle who, double rank) const
{
    const auto man = men_.find(who);
    return man != men_.end() && man->second.dressed && !man->second.named && man->second.rank != rank &&
           std::any_of(settings_.roles.begin(), settings_.roles.end(), [&](const RoleRow& row) {
               return row.id == man->second.outfit.role && (rank < row.rank_low || rank > row.rank_high);
           });
}

void OutfitBook::has_body(Handle who, const BodyRow& row)
{
    if (const auto man = men_.find(who); man != men_.end())
        man->second.abilities = row.abilities;
}

void OutfitBook::keeps_weapon(Handle who)
{
    if (const auto man = men_.find(who); man != men_.end())
        man->second.outfit.weapon.clear();
}

void OutfitBook::has_second_weapon(Handle who, const std::string& weapon)
{
    const auto man = men_.find(who);
    if (man == men_.end())
        return;
    Outfit& outfit = man->second.outfit;
    outfit.second_weapon = weapon;
    for (const std::string& purpose : man->second.second_purposes)
        if (std::find(outfit.purposes.begin(), outfit.purposes.end(), purpose) == outfit.purposes.end())
            outfit.purposes.push_back(purpose);
}

void OutfitBook::forget(Handle who)
{
    men_.erase(who);
    gifts_.erase(who);
    cloaks_.erase(who);
    running_.erase(who);
    const auto his = [&](const auto& entry) { return entry.first.first == who; };
    std::erase_if(given_, his);
    std::erase_if(got_, his);
}

void OutfitBook::clear()
{
    men_.clear();
    since_second_.clear();
    gifts_.clear();
    cloaks_.clear();
    running_.clear();
    given_.clear();
    got_.clear();
    now_ = 0;
}

const RoleRow* OutfitBook::role_of(Handle who) const
{
    const auto man = men_.find(who);
    if (man == men_.end() || !man->second.dressed)
        return nullptr;
    const auto row = std::find_if(settings_.roles.begin(), settings_.roles.end(),
                                  [&](const RoleRow& one) { return one.id == man->second.outfit.role; });
    return row != settings_.roles.end() ? &*row : nullptr;
}

bool OutfitBook::reaches(GiftSide side, int from, int to)
{
    return side == GiftSide::all || (side == GiftSide::own) == (from == to);
}

void OutfitBook::Given::take(const Gift& gift)
{
    const auto stronger = [&](std::optional<double>& held, double neutral) {
        if (!held || std::abs(gift.value - neutral) > std::abs(*held - neutral))
            held = gift.value;
    };
    if (gift.how == GiftHow::add)
        stronger(add, 0);
    else if (gift.how == GiftHow::scale)
        stronger(scale, 1);
    else if (!at_least || gift.value > *at_least)
        at_least = gift.value;
}

std::vector<Started> OutfitBook::pass(const std::vector<Standing>& all, double now)
{
    now_ = now;
    gifts_.clear();
    std::vector<Started> started;
    for (const Standing& giver : all)
    {
        const RoleRow* const role = role_of(giver.who);
        if (!role)
            continue;
        for (const Aura& aura : role->auras)
        {
            if (!holds(aura.while_, giver.facts))
                continue;
            for (const Standing& other : all)
                if ((aura.self || other.who != giver.who) && reaches(aura.side, giver.team, other.team) &&
                    static_cast<double>(distance(giver.place, other.place)) <= aura.radius &&
                    holds(aura.to, other.facts))
                    gifts_[other.who][aura.gift.trait].take(aura.gift);
        }
        for (const EffectRow& effect : settings_.effects)
        {
            if (!role->abilities.contains(effect.ability) || !holds(effect.while_, giver.facts))
                continue;
            const auto paused = [&](const auto& times, Handle who, double pause) {
                const auto last = times.find({who, effect.id});
                return last != times.end() && now < last->second + pause;
            };
            if (paused(given_, giver.who, effect.pause))
                continue;
            // Who needs it most.
            const Standing* patient = nullptr;
            for (const Standing& other : all)
                if (reaches(effect.side, giver.team, other.team) && other.health_share < effect.health_below &&
                    static_cast<double>(distance(giver.place, other.place)) <= effect.radius &&
                    holds(effect.to, other.facts) && !paused(got_, other.who, effect.patient_pause) &&
                    (!patient || other.health_share < patient->health_share))
                    patient = &other;
            if (!patient)
                continue;
            given_[{giver.who, effect.id}] = now;
            got_[{patient->who, effect.id}] = now;
            running_[patient->who][effect.id] = {effect.gives, now + effect.seconds};
            started.push_back(
                {effect.id, effect.event, giver.who, patient->who, giver.squad, patient->place, effect.seconds});
        }
    }
    for (auto man = running_.begin(); man != running_.end();)
    {
        std::erase_if(man->second, [&](const auto& entry) { return entry.second.until <= now; });
        for (const auto& [id, effect] : man->second)
            for (const Gift& gift : effect.gives)
                gifts_[man->first][gift.trait].take(gift);
        man = man->second.empty() ? running_.erase(man) : std::next(man);
    }
    return started;
}

bool OutfitBook::of(Handle who, Outfit& out) const
{
    const auto man = men_.find(who);
    if (man == men_.end() || !man->second.dressed)
        return false;
    out = man->second.outfit;
    return true;
}

double OutfitBook::trait(Handle who, std::string_view name, double fallback) const
{
    double value = fallback;
    if (const auto man = men_.find(who); man != men_.end() && man->second.dressed)
        for (const auto& [known, own] : man->second.outfit.traits)
            if (known == name)
                value = own;
    const auto gifts = gifts_.find(who);
    if (gifts == gifts_.end())
        return value;
    const auto given = gifts->second.find(name);
    if (given == gifts->second.end())
        return value;
    value = value * given->second.scale.value_or(1) + given->second.add.value_or(0);
    return given->second.at_least ? std::max(value, *given->second.at_least) : value;
}

const double* OutfitBook::ability(Handle who, std::string_view name) const
{
    const RoleRow* const role = role_of(who);
    if (!role)
        return nullptr;
    if (const auto found = role->abilities.find(name); found != role->abilities.end())
        return &found->second;
    const auto& his = men_.at(who).abilities;
    const auto found = his.find(name);
    return found != his.end() ? &found->second : nullptr;
}
} // namespace npci
