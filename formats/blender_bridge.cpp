// Reuses the authored Alpha Blender assets/options/request/CLI protocols and
// import script. Model serialization below is original code over our native
// decoded core; no unchanged stock RSX SMD/SourceModel exporter is incorporated.
#include "formats/blender_bridge.hpp"
#include "formats/staging.hpp"
#include "formats/cast_export.hpp"
#include "formats/parallel_open.hpp"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace rsr
{
namespace
{
constexpr const char *import_script =
#include "foundation/blender_import_script.inl"
    ;
void safe_name(std::string_view text)
{
    if (text.empty() || text.find_first_of("\"\r\n\0", 0, 4) != std::string_view::npos)
        throw Error("SMD name contains an unsupported quote or line separator");
}
void scalar(float n)
{
    if (!std::isfinite(n))
        throw Error("SMD transform has a non-finite scalar");
}
void scale(const PreviewVec3 &value)
{
    for (auto n : value)
    {
        scalar(n);
        if (std::abs(n - 1) > 1e-4f)
            throw Error("SMD cannot preserve non-unit bone scale; use a scale-capable interchange profile");
    }
}
PreviewVec3 euler(const std::array<float, 4> &q)
{
    for (auto n : q)
        scalar(n);
    const double length = double(q[0]) * q[0] + double(q[1]) * q[1] + double(q[2]) * q[2] + double(q[3]) * q[3];
    if (std::abs(length - 1) > 1e-3)
        throw Error("SMD quaternion is not normalized");
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    return {float(std::atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y))),
            float(std::asin(std::clamp(2 * (w * y - z * x), -1., 1.))),
            float(std::atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)))};
}
void transform(std::ostream &out, unsigned index, const PreviewVec3 &pos, const std::array<float, 4> &rotation)
{
    auto angles = euler(rotation);
    out << index;
    for (auto n : pos)
    {
        scalar(n);
        out << ' ' << n;
    }
    for (auto n : angles)
        out << ' ' << n;
    out << '\n';
}
Bytes bytes(std::string_view value)
{
    return Bytes(value.begin(), value.end());
}
std::wstring quote(std::wstring_view text)
{
    std::wstring out = L"\"";
    unsigned slashes = 0;
    for (auto c : text)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        if (c == L'\"')
        {
            out.append(slashes * 2 + 1, L'\\');
            out += c;
        }
        else
        {
            out.append(slashes, L'\\');
            out += c;
        }
        slashes = 0;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
std::uint32_t launch(const fs::path &executable, std::wstring arguments, bool background)
{
    auto exe = fs::absolute(executable);
    if (!fs::is_regular_file(exe) || lower(exe.extension().string()) != ".exe")
        throw Error("Select an existing Blender executable");
    auto command = quote(exe.wstring()) + L" " + arguments;
    if (command.size() >= 32767)
        // CreateProcessW lpCommandLine maximum: 32767 characters including the terminator.
        throw Error("Blender command exceeds Windows argument limit");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, background ? CREATE_NO_WINDOW : 0,
                        nullptr, exe.parent_path().c_str(), &startup, &process))
        throw Error("Cannot start selected Blender");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return process.dwProcessId;
}
void write_exclusive(const fs::path &path, std::string_view text)
{
    auto h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw Error("Cannot create Blender bridge file: " + path_text(path));
    DWORD written = 0;
    bool okay = text.size() <= MAXDWORD &&
                WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
    CloseHandle(h);
    if (!okay)
    {
        DeleteFileW(path.c_str());
        throw Error("Incomplete Blender bridge write");
    }
}
}
ExportResult export_blender_smd(const BlenderTransferAsset &asset, BlenderTransferOptions options)
{
    if (!asset.model)
        throw Error("Blender transfer needs a decoded model or rig");
    const auto &model = *asset.model;
    if (model.bones.empty() && asset.animation)
        throw Error("Animation SMD requires the actual decoded skeleton");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << "version 1\nnodes\n";
    for (std::size_t i = 0; i < model.bones.size(); ++i)
    {
        const auto &bone = model.bones[i];
        safe_name(bone.name);
        if (bone.parent < -1 || bone.parent >= static_cast<int>(model.bones.size()) ||
            bone.parent == static_cast<int>(i))
            throw Error("SMD bone parent is invalid");
        out << i << " \"" << bone.name << "\" " << bone.parent << '\n';
    }
    if (model.bones.empty())
        out << "0 \"root\" -1\n";
    out << "end\nskeleton\n";
    if (asset.animation)
    {
        const auto &info = animation_info(*asset.animation);
        if (!info.frames || !std::isfinite(info.fps) || info.fps <= 0)
            throw Error("Animation SMD has an invalid frame/skeleton contract");
        if (info.delta && !asset.base_animation && !options.bake_delta_reference)
            throw Error("Additive Blender export requires an explicit base animation to bake the pose");
        // Frames sample and format independently; blocks are joined in frame order (deterministic text).
        std::vector<std::string> frames(info.frames);
        parallel_for_budgeted(info.frames, nullptr, 0, [&](std::size_t frame) {
            const auto time = double(frame) / info.fps;
            auto pose = info.delta && asset.base_animation
                            ? sample_animation_additive(*asset.animation, time,
                                                        sample_animation(*asset.base_animation, time, false), 1, false)
                            : sample_animation(*asset.animation, time, false);
            if (pose.local.size() != model.bones.size())
                throw Error("Animation pose does not match transfer rig");
            std::ostringstream block;
            block.imbue(std::locale::classic());
            block << std::setprecision(9) << "time " << frame << '\n';
            for (unsigned i = 0; i < pose.local.size(); ++i)
            {
                scale(pose.local[i].scale);
                transform(block, i, pose.local[i].position, pose.local[i].rotation);
            }
            frames[frame] = std::move(block).str();
        });
        for (auto &block : frames)
        {
            out << block;
            std::string{}.swap(block);
        }
    }
    else
    {
        out << "time 0\n";
        for (unsigned i = 0; i < model.bones.size(); ++i)
        {
            scale(model.bones[i].scale);
            transform(out, i, model.bones[i].position, model.bones[i].rotation);
        }
        if (model.bones.empty())
            out << "0 0 0 0 0 0 0\n";
    }
    out << "end\n";
    if (!asset.animation && !model.indices.empty())
    {
        if (options.skin >= std::max<std::size_t>(1, model.skin_families.size()))
            throw Error("Selected SMD skin is out of range");
        bool selected = false;
        out << "triangles\n";
        for (const auto &mesh : model.submeshes)
        {
            if (mesh.lod != options.lod || (options.bodypart && mesh.bodypart != *options.bodypart) ||
                mesh.bodymodel != (asset.bodies
                                       ? (asset.bodies->contains(mesh.bodypart) ? asset.bodies->at(mesh.bodypart) : 0u)
                                       : options.bodymodel.value_or(0)))
                continue;
            selected = true;
            if (mesh.first_index > model.indices.size() || mesh.index_count > model.indices.size() - mesh.first_index ||
                mesh.index_count % 3)
                throw Error("SMD submesh index extent is invalid");
            auto slot = mesh.material_slot;
            if (!model.skin_families.empty())
            {
                const auto &family = model.skin_families[options.skin];
                if (slot >= family.size())
                    throw Error("SMD material slot is outside skin family");
                slot = family[slot];
            }
            if (slot >= model.materials.size())
                throw Error("SMD material slot is absent");
            auto material = model.materials[slot].name;
            safe_name(material);
            for (unsigned n = 0; n < mesh.index_count; n += 3)
            {
                out << material << '\n';
                for (unsigned c = 0; c < 3; ++c)
                {
                    auto index = model.indices[mesh.first_index + n + c];
                    if (index >= model.vertices.size())
                        throw Error("SMD vertex index is invalid");
                    const auto &vertex = model.vertices[index];
                    out << (vertex.influences.empty() ? 0 : vertex.influences.front().bone);
                    for (auto x : vertex.position)
                    {
                        scalar(x);
                        out << ' ' << x;
                    }
                    for (auto x : vertex.normal)
                    {
                        scalar(x);
                        out << ' ' << x;
                    }
                    for (auto x : vertex.uv)
                    {
                        scalar(x);
                        out << ' ' << x;
                    }
                    out << ' ' << vertex.influences.size();
                    float total = 0;
                    for (const auto &weight : vertex.influences)
                    {
                        if (weight.bone >= model.bones.size() || !std::isfinite(weight.weight) || weight.weight < 0)
                            throw Error("SMD bone influence is invalid");
                        out << ' ' << weight.bone << ' ' << weight.weight;
                        total += weight.weight;
                    }
                    if (!vertex.influences.empty() && std::abs(total - 1) > 1e-3)
                        throw Error("SMD bone weights are not normalized");
                    out << '\n';
                }
            }
        }
        if (!selected)
            throw Error("Selected SMD LOD/body model filters have no exportable geometry");
        out << "end\n";
    }
    auto text = std::move(out).str();
    auto stem = path_text(path_utf8(asset.name.empty() ? model.name : asset.name).stem());
    if (stem.empty() || stem == "." || stem == "..")
        stem = "asset";
    auto relative = path_text(checked_relative(stem + ".smd"));
    ExportResult result;
    result.files.push_back({relative, bytes(text)});
    if (model.bones.empty())
        result.warnings.push_back("SMD geometry uses a compatibility root because the source has no skeleton.");
    result.warnings.push_back(
        "SMD preserves decoded geometry, weights and selected animation poses; native materials, IK/procedural "
        "controllers and scale cannot be represented. The selected LOD, skin and body models are exported.");
    return result;
}
BlenderTransfer prepare_blender_transfer(const fs::path &directory, std::span<const BlenderTransferAsset> assets,
                                         BlenderTransferOptions options)
{
    if (assets.empty())
        throw Error("Blender transfer needs at least 1 decoded asset");
    BlenderTransfer transfer;
    transfer.directory = fs::absolute(directory);
    transfer.format = options.format;
    StagedExport staged(transfer.directory);
    std::map<const ModelPreview *, unsigned> rigs;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < assets.size(); ++i)
        if (!assets[i].animation)
            order.push_back(i);
    for (std::size_t i = 0; i < assets.size(); ++i)
        if (assets[i].animation)
            order.push_back(i);
    std::ostringstream manifest;
    manifest << '[';
    bool comma = false;
    for (auto i : order)
    {
        const auto &asset = assets[i];
        auto local = options;
        if (asset.lod)
            local.lod = *asset.lod;
        if (asset.skin)
            local.skin = *asset.skin;
        auto result =
            local.format == BlenderFormat::cast ? export_blender_cast(asset, local) : export_blender_smd(asset, local);
        auto [rig, inserted] = rigs.emplace(asset.model.get(), static_cast<unsigned>(rigs.size()));
        if (inserted && asset.animation && options.format == BlenderFormat::cast)
        {
            auto skeleton = std::make_shared<ModelPreview>();
            skeleton->name = asset.model->name;
            skeleton->bones = asset.model->bones;
            BlenderTransferAsset reference{asset.name, skeleton, {}, {}};
            auto rigOptions = options;
            rigOptions.skin = 0;
            rigOptions.bodypart.reset();
            rigOptions.bodymodel.reset();
            auto rigResult = export_blender_cast(reference, rigOptions);
            auto rigPath = std::to_string(i + 1) + "/skeleton/" + rigResult.files.front().path;
            rigResult.files.front().path = rigPath;
            staged.accept(std::move(rigResult));
            if (comma)
                manifest << ',';
            comma = true;
            manifest << "{\"path\":" << json_string(path_text(transfer.directory / rigPath))
                     << ",\"rig\":" << rig->second << ",\"animation\":false}";
            ++transfer.files;
        }
        auto path = std::to_string(i + 1) + "/" + result.files.front().path;
        result.files.front().path = path;
        transfer.warnings.insert(transfer.warnings.end(), result.warnings.begin(), result.warnings.end());
        staged.accept(std::move(result));
        if (comma)
            manifest << ',';
        comma = true;
        manifest << "{\"path\":" << json_string(path_text(transfer.directory / path)) << ",\"rig\":" << rig->second
                 << ",\"source_name\":" << json_string(asset.name) << ",\"source_guid\":"
                 << (asset.model->source_guid ? json_string("0x" + hex64(asset.model->source_guid)) : "null")
                 << ",\"animation\":" << (asset.animation ? "true" : "false") << '}';
        ++transfer.files;
    }
    manifest << ']';
    staged.accept({{{"assets.json", bytes(manifest.str())},
                    {"options.json", bytes(std::string("{\"rotate_x_90\":") + (options.rotate_x_90 ? "true" : "false") +
                                           ",\"merge_weapon\":" + (options.merge_weapon ? "true}" : "false}"))},
                    {"import_assets.py", bytes(import_script)}},
                   {}});
    staged.publish("{\"schema\":\"resource-blender-transfer-v1\",\"format\":" +
                   json_string(options.format == BlenderFormat::cast ? "CAST" : "SMD") + "}");
    return transfer;
}
BlenderTransfer prepare_blender_probe(const fs::path &directory, BlenderFormat format)
{
    BlenderTransfer transfer;
    transfer.directory = fs::absolute(directory);
    transfer.format = format;
    StagedExport staged(transfer.directory);
    staged.accept({{{"assets.json", bytes("[]")},
                    {"options.json", bytes("{\"rotate_x_90\":false}")},
                    {"import_assets.py", bytes(import_script)}},
                   {}});
    staged.publish("{\"schema\":\"resource-blender-probe-v1\"}");
    return transfer;
}
std::uint32_t launch_blender_transfer(const fs::path &executable, const BlenderTransfer &transfer, bool probe,
                                      const fs::path &connection)
{
    auto directory = fs::absolute(transfer.directory);
    if (!fs::is_regular_file(directory / "assets.json") || !fs::is_regular_file(directory / "import_assets.py"))
        throw Error("Blender transfer is incomplete");
    std::wstring args = probe ? L"--background " : L"";
    args += L"--python-exit-code 23 --python " + quote((directory / "import_assets.py").wstring()) + L" -- " +
            (probe ? L"probe" : L"import") + L" " + (transfer.format == BlenderFormat::cast ? L"CAST" : L"SMD") + L" " +
            quote(directory.wstring());
    if (!probe && !connection.empty())
    {
        install_blender_connection(connection);
        install_blender_startup(executable, connection);
        args += L" " + quote(fs::absolute(connection).wstring());
    }
    return launch(executable, args, probe);
}
void install_blender_connection(const fs::path &directory)
{
    auto root = fs::absolute(directory);
    if (!fs::exists(root))
    {
        fs::create_directories(root);
        write_exclusive(root / ".resource-blender-bridge-v1", "Original ReSource ReSearch Blender bridge\n");
    }
    if (!fs::is_regular_file(root / ".resource-blender-bridge-v1"))
        throw Error("Blender connection directory is not an owned ReSearch bridge");
    auto pending = root / ("connect_rsx." + std::to_string(GetCurrentProcessId()) + ".tmp");
    write_exclusive(pending, import_script);
    if (!MoveFileExW(pending.c_str(), (root / "connect_rsx.py").c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(pending.c_str());
        throw Error("Cannot publish Blender connection script");
    }
}
void install_blender_startup(const fs::path &executable, const fs::path &directory)
{
    const auto exe = fs::absolute(executable);
    if (!fs::is_regular_file(exe))
        return;
    std::vector<fs::path> targets;
    const auto variable = [](const wchar_t *name) {
        std::wstring value(32768, L'\0');
        value.resize(GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size())));
        return value;
    };
    if (const auto scripts = variable(L"BLENDER_USER_SCRIPTS"); !scripts.empty())
        targets.push_back(fs::path(scripts));
    else if (fs::is_directory(exe.parent_path() / "portable"))
        targets.push_back(exe.parent_path() / "portable" / "scripts");
    else if (const auto appdata = variable(L"APPDATA"); !appdata.empty())
        for (const auto &item : fs::directory_iterator(exe.parent_path()))
        {
            const auto version = item.path().filename().string();
            if (item.is_directory() && !version.empty() &&
                version.find_first_not_of("0123456789.") == std::string::npos &&
                fs::is_directory(item.path() / "scripts"))
                targets.push_back(fs::path(appdata) / "Blender Foundation" / "Blender" / version / "scripts");
        }
    const auto script = path_text(fs::absolute(directory) / "connect_rsx.py");
    const auto text =
        "# Written by ReSource ReSearch: connects every Blender window so sends need no focus.\nimport os\nimport "
        "runpy\nimport bpy\n\n\ndef register():\n    script = " +
        json_string(script) +
        "\n    if bpy.app.background or not os.path.isfile(script):\n        return\n    bridge = "
        "runpy.run_path(script, run_name='rsx_bridge_library')\n    "
        "bridge['connect'](bridge['pathlib'].Path(script).parent)\n\n\ndef unregister():\n    pass\n";
    for (const auto &target : targets)
    {
        const auto startup = target / "startup";
        fs::create_directories(startup);
        const auto pending = startup / ("resource_retriever_bridge." + std::to_string(GetCurrentProcessId()) + ".tmp");
        write_exclusive(pending, text);
        if (!MoveFileExW(pending.c_str(), (startup / "resource_retriever_bridge.py").c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(pending.c_str());
            throw Error("Cannot publish Blender startup script");
        }
    }
}
std::uint32_t launch_blender_connection(const fs::path &executable, const fs::path &directory)
{
    install_blender_connection(directory);
    install_blender_startup(executable, directory);
    return launch(executable,
                  L"--python-exit-code 23 --python " + quote((fs::absolute(directory) / "connect_rsx.py").wstring()),
                  false);
}
std::vector<fs::path> blender_connection_inboxes(const fs::path &directory, const fs::path &executable)
{
    std::vector<fs::path> result;
    if (!fs::is_directory(directory))
        return result;
    for (const auto &item : fs::directory_iterator(directory))
    {
        if (item.path().extension() != ".ready" || !item.is_regular_file() || item.file_size() != 32)
            continue;
        const auto pid = item.path().stem().string();
        if (pid.empty() || pid.size() > 10 || pid.find_first_not_of("0123456789") != std::string::npos)
            continue;
        const auto value = std::stoull(pid);
        if (value > MAXDWORD)
            continue;
        auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(value));
        if (!process)
            continue;
        DWORD exit = 0, count = 32768;
        std::wstring path(count, L'\0');
        const bool match = GetExitCodeProcess(process, &exit) && exit == STILL_ACTIVE &&
                           QueryFullProcessImageNameW(process, 0, path.data(), &count) &&
                           _wcsicmp(path.substr(0, count).c_str(), fs::absolute(executable).c_str()) == 0;
        CloseHandle(process);
        if (!match)
            continue;
        auto raw = read_file(item.path());
        std::string token(raw.begin(), raw.end());
        if (token.find_first_not_of("0123456789abcdef") != std::string::npos)
            continue;
        const auto inbox = directory / token;
        if (fs::is_directory(inbox) && fs::is_regular_file(inbox / ".rotation-v1"))
            result.push_back(fs::absolute(inbox));
    }
    return result;
}
void queue_blender_transfer(const fs::path &inbox, const BlenderTransfer &transfer)
{
    auto directory = fs::absolute(transfer.directory);
    if (!fs::is_directory(inbox) || !fs::is_regular_file(inbox / ".rotation-v1") ||
        !fs::is_regular_file(directory / "assets.json"))
        throw Error("Blender connection/transfer is incomplete");
    const auto name = "transfer-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
    auto temporary = inbox / (name + ".tmp"), request = inbox / (name + ".json");
    write_exclusive(temporary, "{\"directory\":" + json_string(path_text(directory)) + ",\"format\":" +
                                   json_string(transfer.format == BlenderFormat::cast ? "CAST" : "SMD") + "}");
    if (!MoveFileExW(temporary.c_str(), request.c_str(), MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(temporary.c_str());
        throw Error("Cannot queue Blender transfer");
    }
}
}
