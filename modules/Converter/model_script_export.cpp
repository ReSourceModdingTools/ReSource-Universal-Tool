#include "formats/model_script_export.hpp"
#include "formats/parallel_open.hpp"
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <cmath>
#include <map>
#include <set>
namespace rsr
{
namespace
{
std::string quoted(std::string text)
{
    if (text.find_first_of("\"\r\n") != std::string::npos)
        throw Error("QC string has a quote or line break");
    std::replace(text.begin(), text.end(), '\\', '/');
    return "\"" + text + "\"";
}
Bytes text_bytes(const std::string &s)
{
    return {s.begin(), s.end()};
}
constexpr double degrees = 57.295779513082320876;
// Shared by the QC writer and the native-metadata overload so every emitted file uses one stem.
std::string script_stem(const BlenderTransferAsset &item)
{
    auto stem = path_text(path_utf8(item.name.empty() ? item.model->name : item.name).stem());
    return stem.empty() ? std::string("model") : stem;
}
// Original QC/QCI serializer over our decoded model and SMD writer. Generated
// compiler input is separate from native RMDL export and states its omissions.
ExportResult compiler_input(const BlenderTransferAsset &item, BlenderTransferOptions options, bool include_only,
                            bool native_metadata)
{
    if (!item.model)
        throw Error("QC export requires a decoded model");
    if (item.animation)
        throw Error("Export a model as QC and its animation library separately as SMD");
    const auto &model = *item.model;
    const auto stem = script_stem(item);
    checked_relative(stem + ".qc");
    ExportResult result;
    std::ostringstream include;
    include.imbue(std::locale::classic());
    include << std::setprecision(9);
    include << "// ReSource ReSearch: original compiler-input export.\n";
    struct BodyJob
    {
        BlenderTransferOptions selected;
        std::string path;
    };
    std::vector<BodyJob> jobs;
    if (model.bodyparts.empty())
    {
        jobs.push_back({options, stem + "_reference.smd"});
        include << "$body \"body\" " << quoted(jobs.back().path) << "\n";
    }
    else
    {
        // One pass over the submeshes instead of one scan per bodygroup choice.
        std::set<std::pair<unsigned, unsigned>> populated;
        for (const auto &mesh : model.submeshes)
            if (mesh.lod == options.lod && mesh.index_count)
                populated.emplace(unsigned(mesh.bodypart), unsigned(mesh.bodymodel));
        for (unsigned part = 0; part < model.bodyparts.size(); ++part)
        {
            const auto &group = model.bodyparts[part];
            include << "$bodygroup " << quoted(group.name) << "\n{\n";
            for (unsigned choice = 0; choice < group.models.size(); ++choice)
            {
                if (!populated.contains({part, choice}))
                {
                    include << "    blank\n";
                    continue;
                }
                auto selected = options;
                selected.bodypart = part;
                selected.bodymodel = choice;
                jobs.push_back(
                    {selected, stem + "_body_" + std::to_string(part) + "_" + std::to_string(choice) + ".smd"});
                include << "    studio " << quoted(jobs.back().path) << "\n";
            }
            include << "}\n";
        }
    }
    // Body SMDs are independent; they format in parallel and are appended in declaration order.
    std::vector<OutputFile> bodies(jobs.size());
    parallel_for_budgeted(jobs.size(), nullptr, 0, [&](std::size_t i) {
        auto output = export_blender_smd(item, jobs[i].selected);
        if (output.files.size() != 1)
            throw Error("SMD writer did not produce exactly one file");
        output.files.front().path = jobs[i].path;
        bodies[i] = std::move(output.files.front());
    });
    for (auto &body : bodies)
        result.files.push_back(std::move(body));
    if (!model.skin_families.empty())
    {
        const auto slots = model.skin_families.front().size();
        include << "$texturegroup \"skins\"\n{\n";
        for (const auto &skin : model.skin_families)
        {
            if (skin.size() != slots)
                throw Error("QC skin-family widths disagree");
            include << "    { ";
            for (auto index : skin)
            {
                if (index >= model.materials.size())
                    throw Error("QC skin refers outside material table");
                include << quoted(model.materials[index].name) << ' ';
            }
            include << "}\n";
        }
        include << "}\n";
    }
    for (const auto &attachment : model.attachments)
    {
        if (attachment.bone >= model.bones.size())
            throw Error("QC attachment bone is invalid");
        // Row-major 3x4 to Source pitch/yaw/roll. atan2 over the column length stays exact for scaled
        // rows; at gimbal lock (column 0 parallel to Z) yaw/roll are folded into yaw, as Source does.
        const auto &matrix = attachment.local;
        const double xy = std::hypot(double(matrix[0]), double(matrix[4]));
        const double pitch = std::atan2(-double(matrix[8]), xy);
        const bool locked = xy <= 1e-3;
        const double yaw = locked ? std::atan2(-double(matrix[1]), double(matrix[5]))
                                  : std::atan2(double(matrix[4]), double(matrix[0]));
        const double roll = locked ? 0. : std::atan2(double(matrix[9]), double(matrix[10]));
        include << "$attachment " << quoted(attachment.name) << ' ' << quoted(model.bones[attachment.bone].name) << ' '
                << matrix[3] << ' ' << matrix[7] << ' ' << matrix[11] << " rotate " << pitch * degrees << ' '
                << yaw * degrees << ' ' << roll * degrees << "\n";
    }
    result.files.push_back({stem + ".qci", text_bytes(include.str())});
    if (!include_only)
    {
        auto rig = std::make_shared<ModelPreview>(model);
        rig->submeshes.clear();
        rig->indices.clear();
        rig->vertices.clear();
        BlenderTransferAsset reference{stem + "_bind", rig, {}, {}};
        auto bind = export_blender_smd(reference);
        if (bind.files.size() != 1)
            throw Error("SMD writer did not produce exactly one bind file");
        bind.files.front().path = stem + "_bind.smd";
        result.files.push_back(std::move(bind.files.front()));
        auto name = item.name.empty() ? model.name : item.name;
        auto path = path_utf8(name);
        path.replace_extension(".mdl");
        std::ostringstream qc;
        qc << "// ReSource ReSearch compiler input; "
           << (native_metadata ? "native metadata is retained in the included QCI and metadata JSON."
                               : "native runtime metadata is not reconstructed.")
           << "\n$modelname " << quoted(path_text(path)) << "\n";
        // Material search paths are model facts; an empty table keeps the root search path.
        if (model.material_search_paths.empty())
            qc << "$cdmaterials \"\"\n";
        for (const auto &search : model.material_search_paths)
            qc << "$cdmaterials " << quoted(search) << "\n";
        qc << "$include " << quoted(stem + ".qci") << "\n$sequence \"reference\" " << quoted(stem + "_bind.smd")
           << " fps 1\n";
        result.files.push_back({stem + ".qc", text_bytes(qc.str())});
    }
    if (!native_metadata)
        result.warnings.push_back("QC/QCI exports selected LOD geometry, bodygroups, skins, skeleton and attachments. "
                                  "Native hitbox/IK/procedural/physics directives are not reconstructed; "
                                  "animation libraries must be exported separately.");
    return result;
}
void point_text(std::ostream &out, const PreviewVec3 &p)
{
    out << p[0] << ' ' << p[1] << ' ' << p[2];
}
std::optional<std::string> contents_text(unsigned value)
{
    if (!value)
        return std::string("\"notsolid\"");
    const std::pair<unsigned, const char *> bits[] = {{1, "solid"},
                                                      {2, "window"},
                                                      {8, "grate"},
                                                      {32, "water"},
                                                      {0x10000, "playerclip"},
                                                      {0x200000, "titanclip"},
                                                      {0x400000, "bulletclip"},
                                                      {0x2000000, "monster"},
                                                      {0x4000000, "debris"}};
    std::string text;
    unsigned remaining = value;
    for (const auto &[flag, name] : bits)
        if (value & flag)
        {
            if (!text.empty())
                text += ' ';
            text += quoted(name);
            remaining &= ~flag;
        }
    if (remaining)
        return {};
    return text;
}
void jiggle_text(std::ostream &out, const std::string &bone, const NativeJiggle &jiggle)
{
    const auto &v = jiggle.values;
    out << "$jigglebone " << quoted(bone) << "\n{\n";
    auto single = [&](const char *key, unsigned at, bool angle = false) {
        out << "        " << key << ' ' << (angle ? v[at] * degrees : v[at]) << '\n';
    };
    auto pair = [&](const char *key, unsigned at, bool angle = false) {
        out << "        " << key << ' ' << (angle ? v[at] * degrees : v[at]) << ' '
            << (angle ? v[at + 1] * degrees : v[at + 1]) << '\n';
    };
    auto tip = [&](bool flexible) {
        out << "    " << (flexible ? "is_flexible" : "is_rigid") << "\n    {\n";
        single("length", 0);
        single("tip_mass", 1);
        if (jiggle.apex)
        {
            single("tip_friction", 2);
            if (!(jiggle.flags & 2))
                out << "        no_flex\n";
        }
        if (flexible)
        {
            single("yaw_stiffness", 3);
            single("yaw_damping", 4);
            single("pitch_stiffness", 5);
            single("pitch_damping", 6);
            single("along_stiffness", 7);
            single("along_damping", 8);
            if (!(jiggle.flags & 32))
                out << "        allow_length_flex\n";
        }
        if (jiggle.flags & 16)
            single("angle_constraint", 9, true);
        if (jiggle.flags & 4)
        {
            pair("yaw_constraint", 10, true);
            single("yaw_friction", 12);
            single("yaw_bounce", 13);
        }
        if (jiggle.flags & 8)
        {
            pair("pitch_constraint", 14, true);
            single("pitch_friction", 16);
            single("pitch_bounce", 17);
        }
        out << "    }\n";
    };
    if (jiggle.apex)
        tip((jiggle.flags & 1) != 0);
    else
    {
        if (jiggle.flags & 1)
            tip(true);
        if (jiggle.flags & 2)
            tip(false);
    }
    if (jiggle.flags & 64)
    {
        out << "    has_base_spring\n    {\n";
        single("base_mass", 18);
        single("stiffness", 19);
        single("damping", 20);
        pair("left_constraint", 21);
        single("left_friction", 23);
        pair("up_constraint", 24);
        single("up_friction", 26);
        pair("forward_constraint", 27);
        single("forward_friction", 29);
        out << "    }\n";
    }
    out << "}\n";
}
std::string metadata_directives(const ModelMetadata &metadata, const ModelPreview &model,
                                std::vector<std::string> &warnings)
{
    if (metadata.bones.size() != model.bones.size())
        throw Error("QC metadata/model skeleton count mismatch");
    for (size_t i = 0; i < model.bones.size(); ++i)
        if (metadata.bones[i].name != model.bones[i].name)
            throw Error("QC metadata/model bone order mismatch");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << "\n// Native Studio metadata\n";
    if (metadata.flags & 16)
        out << "$staticprop\n";
    if (metadata.flags & 4)
        out << "$opaque\n";
    if (metadata.flags & 0x10000)
        out << "$ambientboost\n";
    if (metadata.flags & 0x20000)
        out << "$donotcastshadows\n";
    out << "$eyeposition ";
    point_text(out, metadata.eye);
    out << "\n$illumposition ";
    if (metadata.illumination_attachment)
    {
        const auto index = size_t(metadata.illumination_attachment - 1);
        if (index >= model.attachments.size())
            throw Error("Illumination attachment exceeds native attachment table");
        const auto &a = model.attachments[index];
        if (a.bone >= model.bones.size())
            throw Error("Illumination attachment bone is invalid");
        out << a.local[3] << ' ' << a.local[7] << ' ' << a.local[11] << ' ' << quoted(model.bones[a.bone].name);
    }
    else
    {
        point_text(out, PreviewVec3{-metadata.illumination[1], metadata.illumination[0], metadata.illumination[2]});
    }
    out << "\n$bbox ";
    point_text(out, metadata.hull_min);
    out << ' ';
    point_text(out, metadata.hull_max);
    out << "\n$cbox ";
    point_text(out, metadata.view_min);
    out << ' ';
    point_text(out, metadata.view_max);
    out << '\n';
    if (!metadata.surface.empty())
        out << "$surfaceprop " << quoted(metadata.surface) << '\n';
    if (auto contents = contents_text(metadata.contents))
        out << "$contents " << *contents << '\n';
    else
        warnings.push_back(
            "Native contents include bits without a declared QC token; exact mask is retained in metadata JSON");
    out << "// Native mass: " << metadata.mass
        << "; applied to collision compiler input only when collision coordinates are verified.\n";
    bool skipBone = false;
    for (const auto &set : metadata.hitbox_sets)
    {
        out << "$hboxset " << quoted(set.name) << '\n';
        for (const auto &box : set.boxes)
        {
            if (box.bone >= model.bones.size())
                throw Error("QC hitbox bone is invalid");
            out << "$hbox " << box.group << ' ' << quoted(model.bones[box.bone].name) << ' ';
            point_text(out, box.minimum);
            out << ' ';
            point_text(out, box.maximum);
            if (!box.name.empty())
                out << ' ' << quoted(box.name);
            if (box.force_crit)
                out << " force_crit";
            if (!box.hitdata_group.empty())
                out << " hitdata_group " << quoted(box.hitdata_group);
            out << '\n';
            for (unsigned axis = 0; axis < 3; ++axis)
                skipBone |= box.minimum[axis] > 0 || box.maximum[axis] < 0;
        }
    }
    if (skipBone)
        out << "$skipboneinbbox\n";
    for (const auto &chain : metadata.ik_chains)
    {
        if (chain.links.size() != 3)
            throw Error("QC IK chain does not have the native three links");
        out << "$ikchain " << quoted(chain.name) << ' ' << quoted(model.bones.at(chain.links[2].bone).name);
        if (chain.links[0].knee != PreviewVec3{})
        {
            out << " knee ";
            point_text(out, chain.links[0].knee);
        }
        out << " angle_unknown " << std::acos(std::clamp(double(chain.angle_cosine), -1., 1.)) * degrees << '\n';
    }
    for (const auto &lock : metadata.ik_locks)
        out << "$ikautoplaylock " << quoted(metadata.ik_chains.at(lock.chain).name) << ' ' << lock.position << ' '
            << lock.rotation << '\n';
    for (const auto &parameter : metadata.pose_parameters)
    {
        out << "$poseparameter " << quoted(parameter.name) << ' ' << parameter.start << ' ' << parameter.end;
        if (parameter.loop != 0)
            out << " loop " << parameter.loop;
        out << '\n';
    }
    for (const auto &include : metadata.includes)
        out << "$includemodel " << quoted(include) << '\n';
    for (const auto &bone : metadata.bones)
    {
        if (bone.flags & 0x40000)
            out << "$bonemerge " << quoted(bone.name) << '\n';
        if (!bone.surface.empty() && bone.surface != metadata.surface)
            out << "$jointsurfaceprop " << quoted(bone.name) << ' ' << quoted(bone.surface) << '\n';
        if (bone.contents != metadata.contents)
        {
            if (auto contents = contents_text(bone.contents))
                out << "$jointcontents " << quoted(bone.name) << ' ' << *contents << '\n';
            else
                warnings.push_back("Bone " + bone.name +
                                   " has native contents with no declared QC token; retained in metadata JSON");
        }
        if (bone.jiggle)
            jiggle_text(out, bone.name, *bone.jiggle);
    }
    return out.str();
}
}
ExportResult export_model_script(const BlenderTransferAsset &item, BlenderTransferOptions options, bool include_only)
{
    return compiler_input(item, options, include_only, false);
}
ExportResult export_model_script(const Package &package, const Asset &asset, const BlenderTransferAsset &item,
                                 BlenderTransferOptions options, bool include_only)
{
    auto metadata = model_metadata(package, asset);
    auto result = compiler_input(item, options, include_only, true);
    const auto stem = script_stem(item);
    auto directives = metadata_directives(metadata, *item.model, result.warnings);
    for (auto &file : result.files)
        if (fs::path(file.path).extension() == ".qci")
            file.bytes.insert(file.bytes.end(), directives.begin(), directives.end());
    result.files.push_back({stem + ".metadata.json", text_bytes(model_metadata_json(metadata))});
    if (!metadata.keyvalues.empty())
        result.files.push_back({stem + ".keyvalues.txt", text_bytes(metadata.keyvalues)});
    if (!metadata.physics.empty())
        result.files.push_back({stem + ".phy", metadata.physics});
    if (metadata.collision)
    {
        auto geometry = export_collision(*metadata.collision, stem + "_collision", "obj");
        for (auto &file : geometry.files)
            result.files.push_back(std::move(file));
        bool identity = item.model->bones.size() <= 1;
        if (!item.model->bones.empty())
        {
            const PreviewMatrix expected{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            for (size_t i = 0; i < 12; ++i)
                identity &= std::abs(item.model->bones.front().world[i] - expected[i]) < 1e-5f;
        }
        std::set<unsigned> solids;
        for (const auto &triangle : metadata.collision->triangles)
            solids.insert(triangle.solid);
        if (metadata.collision->profile == "Respawn PHY20 hulls" && solids.size() == 1 && identity &&
            metadata.mass >= 0)
        {
            auto model = std::make_shared<ModelPreview>(collision_preview(*metadata.collision, stem + "_collision"));
            BlenderTransferAsset collision{stem + "_collision", model, {}, {}};
            auto smd = export_blender_smd(collision);
            if (smd.files.empty())
                throw Error("Collision SMD export produced no file");
            result.files.push_back(std::move(smd.files.front()));
            std::ostringstream physics;
            physics.imbue(std::locale::classic());
            physics << std::setprecision(9) << "\n$collisionmodel " << quoted(stem + "_collision.smd")
                    << "\n{\n    $mass " << metadata.mass << "\n    $concave\n}\n";
            auto text = physics.str();
            for (auto &file : result.files)
                if (fs::path(file.path).extension() == ".qci")
                    file.bytes.insert(file.bytes.end(), text.begin(), text.end());
        }
        else
            result.warnings.push_back("Native PHY and decoded collision OBJ preserved; coordinate placement or joint "
                                      "constraints are outside the verified collision-QC profile");
    }
    result.warnings.insert(result.warnings.end(), metadata.warnings.begin(), metadata.warnings.end());
    result.warnings.push_back("QC/QCI includes native bounds, illumination, surface/contents, hitbox sets, IK, "
                              "pose parameters and supported jiggle controls. Metadata JSON and native PHY retain "
                              "source facts; compilation remains target-specific.");
    return result;
}

}
