#include "model_fit.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <vector>

namespace npci
{
namespace
{
int number_at(const unsigned char* record, std::size_t at)
{
    int out;
    std::memcpy(&out, record + at, sizeof(out));
    return out;
}

template <class T> std::vector<T> lacks(const std::set<T>& worn, const std::set<T>& other)
{
    std::vector<T> out;
    std::set_difference(worn.begin(), worn.end(), other.begin(), other.end(), std::back_inserter(out));
    return out;
}

const std::string& words(const std::string& name)
{
    return name;
}

std::string words(int number)
{
    return std::to_string(number);
}

// "3 of 19 bones with a hit box, the first is def_c_head"
template <class T>
void tell(const std::set<T>& worn, const std::set<T>& other, const char* what, std::string& out)
{
    const std::vector<T> gone = lacks(worn, other);
    if (gone.empty())
        return;
    out += (out.empty() ? "it lacks " : ", ") + std::to_string(gone.size()) + " of " + std::to_string(worn.size()) +
           " " + what + " (" + words(gone.front()) + (gone.size() > 1 ? " and others)" : ")");
}
} // namespace

ModelFacts read_skeleton(const ClipLayout& layout, const HitBoxLayout& boxes, const void* model)
{
    ModelFacts out;
    const auto* const start = static_cast<const unsigned char*>(model);
    const int bones = bone_count(layout, model);
    std::vector<std::string> names;
    for (int i = 0; i < bones; ++i)
    {
        names.push_back(bone_name(layout, model, i));
        out.bones.insert(names.back());
    }
    const unsigned char* set = start + number_at(start, boxes.first_set);
    for (int left = number_at(start, boxes.sets); left > 0; --left, set += boxes.set_size)
    {
        const unsigned char* box = set + number_at(set, boxes.first_box);
        for (int more = number_at(set, boxes.boxes); more > 0; --more, box += boxes.box_size)
        {
            const int bone = number_at(box, boxes.bone);
            if (bone >= 0 && bone < bones)
                out.hit_bones.insert(names[static_cast<std::size_t>(bone)]);
            out.hit_groups.insert(number_at(box, boxes.group));
        }
    }
    return out;
}

void read_actions(const ClipLayout& layout, int clips, const std::function<const void*(int)>& clip,
                  const std::function<bool(const std::string&)>& needed, ModelFacts& out)
{
    std::set<std::string> all;
    for (int i = 0; i < clips; ++i)
        if (const void* const record = clip(i); record && clip_record_loops(layout, record))
            all.insert(clip_record_activity(layout, record));
    all.erase(std::string());
    std::copy_if(all.begin(), all.end(), std::inserter(out.actions, out.actions.end()), needed);
    out.actions_known = true;
}

std::string misfit(const ModelFacts& worn, const ModelFacts& other)
{
    std::string out;
    tell(worn.hit_bones, other.bones, "bones with a hit box", out);
    tell(worn.hit_groups, other.hit_groups, "hit groups", out);
    if (worn.actions_known && other.actions_known)
        tell(worn.actions, other.actions, "actions it stays in", out);
    return out;
}
} // namespace npci
