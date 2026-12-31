// Whether a model fits who gets it. The 2nd part reads the real models: tests/bundled_body_fit_tests.py takes them out of
// the installed mods and names its list in NPC_INTELLECT_FIT_LIST. Without it that part is skipped.
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <vector>

#include "plugins/npc_intellect/actuation/model_fit.hpp"
#include "plugins/npc_intellect/core/bindings.hpp"
#include "plugins/npc_intellect/data/settings_json.hpp"

using namespace npci;
using npci_tests::check;

namespace
{
using Bytes = std::vector<unsigned char>;

Bytes bytes_of(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(file), {});
}

struct Part
{
    const char* bone;
    int group; // -1: no hit box
};

// A model with 1 hit box set, laid out as the 2 layouts below say.
Bytes made_up(const std::vector<Part>& parts)
{
    Bytes out(1024);
    const auto put = [&](std::size_t at, int number) { std::memcpy(out.data() + at, &number, sizeof(number)); };
    std::size_t words = 600;
    int boxes = 0;
    put(0, static_cast<int>(parts.size()));
    put(4, 32);
    put(8, 1);
    put(12, 300);
    put(304, 12);
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        put(32 + i * 8, static_cast<int>(words - (32 + i * 8)));
        std::memcpy(out.data() + words, parts[i].bone, std::strlen(parts[i].bone) + 1);
        words += std::strlen(parts[i].bone) + 1;
        if (parts[i].group < 0)
            continue;
        put(312 + static_cast<std::size_t>(boxes) * 8, static_cast<int>(i));
        put(316 + static_cast<std::size_t>(boxes) * 8, parts[i].group);
        ++boxes;
    }
    put(300, boxes);
    return out;
}

void made_up_models()
{
    ClipLayout layout;
    layout.bone_count = 0;
    layout.bones = 4;
    layout.bone_name = 0;
    layout.bone_size = 8;
    layout.activity = 0;
    layout.flags = 60;
    layout.loops = 1;
    HitBoxLayout boxes;
    boxes.sets = 8;
    boxes.first_set = 12;
    boxes.boxes = 0;
    boxes.first_box = 4;
    boxes.bone = 0;
    boxes.group = 4;
    boxes.set_size = 12;
    boxes.box_size = 8;
    const auto body = [&](const std::vector<Part>& parts, const std::vector<std::string>& actions) {
        ModelFacts facts = read_skeleton(layout, boxes, made_up(parts).data());
        std::vector<Bytes> clips;
        for (const std::string& action : actions)
        {
            Bytes clip(64);
            clip[0] = action.empty() ? 0 : 4;
            std::memcpy(clip.data() + 4, action.c_str(), action.size() + 1);
            clip[60] = action.starts_with("ONCE_") ? 0 : 1;
            clips.push_back(clip);
        }
        read_actions(
            layout, static_cast<int>(clips.size()) + 1,
            [&](int number) -> const void* {
                return number < static_cast<int>(clips.size()) ? clips[static_cast<std::size_t>(number)].data() : nullptr;
            },
            [](const std::string& action) { return !action.starts_with("PLAYER_"); }, facts);
        return facts;
    };
    const ModelFacts soldier = body({{"Hip", 3}, {"Head", 1}, {"Pouch", -1}}, {"IDLE", "WALK", "WALK", "", "PLAYER_SLIDE", "ONCE_SWAP"});
    check(soldier.bones.size() == 3 && soldier.hit_bones == std::set<std::string>{"head", "hip"} &&
              soldier.hit_groups == std::set<int>{1, 3} && soldier.actions == std::set<std::string>{"IDLE", "WALK"},
          "a model tells its bones, hit boxes and the actions it stays in");
    check(misfit(soldier, body({{"HEAD", 1}, {"HIP", 3}}, {"WALK", "IDLE", "SIT"})).empty(),
          "a body with other gear, letters and more actions fits");
    check(misfit(soldier, body({{"helmet", -1}}, {""})) ==
              "it lacks 2 of 2 bones with a hit box (head and others), 2 of 2 hit groups (1 and others), 2 of 2 actions it "
              "stays in (IDLE and others)",
          "a loose helmet does not, and the reason says why");
    check(misfit(soldier, body({{"hip", 3}, {"head", 3}}, {"IDLE", "WALK"})) == "it lacks 1 of 2 hit groups (1)",
          "nor a body whose head cannot be told from its hip");
    check(misfit(soldier, body({{"hip", 3}, {"head", 1}}, {"IDLE"})) == "it lacks 1 of 2 actions it stays in (WALK)",
          "nor one that cannot walk");
    ModelFacts loading = body({{"hip", 3}, {"head", 1}}, {});
    loading.actions_known = false;
    check(misfit(soldier, loading).empty(), "clips that are not there yet say nothing");
    check(misfit(body({{"helmet", -1}}, {""}), soldier).empty(), "whoever wears a loose helmet can get a body back");
}

bool shipped_layouts(ClipLayout& layout, HitBoxLayout& boxes)
{
    BuildTable table;
    Problems problems;
    std::ifstream file(npci_tests::profile_folder() / "bindings.json", std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(file), {});
    read_builds(text, table, problems);
    const Build* const build = table.builds.empty() ? nullptr : &table.builds.front();
    if (!build)
        return false;
    bool good = true;
    const auto field = [&](const char* name, std::uint32_t& out) {
        const Field* const found = build->field(name);
        good = good && found;
        out = found ? found->at : 0;
    };
    field("clip_record.name", layout.name);
    field("clip_record.activity", layout.activity);
    field("model_bones.count", layout.bone_count);
    field("model_bones.first", layout.bones);
    field("model_bone.name", layout.bone_name);
    field("model_bones.hit_sets", boxes.sets);
    field("model_bones.first_hit_set", boxes.first_set);
    field("hit_set.count", boxes.boxes);
    field("hit_set.first", boxes.first_box);
    field("hit_box.bone", boxes.bone);
    field("hit_box.group", boxes.group);
    return build->size("model_bone", layout.bone_size) && build->size("hit_set", boxes.set_size) &&
           build->size("hit_box", boxes.box_size) && good;
}

// Lines of the list, parts between tabs: known <action>; rig <rig> <clip file>; model <name> <file>;
// uses <name> <rig>; fits <worn> <other>; unfit <worn> <other>.
void real_models()
{
    ClipLayout layout;
    HitBoxLayout boxes;
    check(shipped_layouts(layout, boxes), "the shipped bindings say where a model keeps bones, hit boxes and clips");
    const char* const list = std::getenv("NPC_INTELLECT_FIT_LIST");
    if (!list)
    {
        std::printf("SKIP the bodies of the installed mods: NPC_INTELLECT_FIT_LIST is not set\n");
        return;
    }
    const std::vector<std::string> spare = [] {
        std::ifstream file(npci_tests::profile_folder() / "actuation.json", std::ios::binary);
        rapidjson::Document document;
        std::string error;
        const std::string text(std::istreambuf_iterator<char>(file), {});
        return parse_json(text, document, error) ? texts(document, "spare_actions") : std::vector<std::string>();
    }();
    check(!spare.empty(), "the shipped settings say which actions a body can do without");
    std::set<std::string> known;
    std::map<std::string, std::set<std::string>> rigs;
    std::map<std::string, ModelFacts> models;
    std::ifstream lines(list);
    int fits = 0, unfit = 0;
    for (std::string line; std::getline(lines, line);)
    {
        std::istringstream parts(line);
        std::string kind, a, b;
        std::getline(parts, kind, '\t');
        std::getline(parts, a, '\t');
        std::getline(parts, b, '\t');
        if (kind == "known")
            known.insert(a);
        else if (kind == "rig")
        {
            const Bytes clip = bytes_of(b);
            ModelFacts one;
            read_actions(
                layout, clip.empty() ? 0 : 1, [&](int) { return clip.data(); },
                [&](const std::string& action) {
                    return known.contains(action) &&
                           std::none_of(spare.begin(), spare.end(),
                                        [&](const std::string& start) { return action.starts_with(start); });
                },
                one);
            rigs[a].insert(one.actions.begin(), one.actions.end());
        }
        else if (kind == "model")
        {
            const Bytes model = bytes_of(b);
            check(!model.empty(), ("the file of " + a + " is there").c_str());
            if (!model.empty())
                models[a] = read_skeleton(layout, boxes, model.data());
        }
        else if (kind == "uses")
        {
            models[a].actions.insert(rigs[b].begin(), rigs[b].end());
            models[a].actions_known = true;
        }
        else if (kind == "fits" || kind == "unfit")
        {
            const std::string lacks = misfit(models[a], models[b]);
            const bool good = lacks.empty() == (kind == "fits");
            ++(kind == "fits" ? fits : unfit);
            if (!good || kind == "unfit")
                check(good, (b + (kind == "fits" ? " fits who wears " : " does not fit who wears ") + a + ": " + lacks).c_str());
        }
    }
    check(fits > 0, (std::to_string(fits) + " pairs of a worn model and a body of outfit.json fit").c_str());
    check(unfit > 0, (std::to_string(unfit) + " pairs with a loose part are refused").c_str());
}

void run()
{
    made_up_models();
    real_models();
}

const npci_tests::Suite suite("fit", run);
} // namespace
