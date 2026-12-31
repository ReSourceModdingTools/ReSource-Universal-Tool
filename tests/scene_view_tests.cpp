#include "engine/scene_view.hpp"
#include "formats/efct_edit.hpp"
#include "formats/efct.hpp"
#include "engine/preview_canvas_input.hpp"
#include "formats/model_preview.hpp"
#include "formats/preview_settings.hpp"
#include <cmath>
#include <future>
#include <sstream>
#include <thread>
#include <chrono>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

namespace rsr
{
namespace
{
void check(bool ok, std::string_view why)
{
    if (!ok)
        throw Error("Scene view selftest: " + std::string(why));
}
// The software rasterizer, as DXGI itself reports it.
bool software_device(ID3D11Device *device)
{
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> described;
    DXGI_ADAPTER_DESC1 desc{};
    check(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
              SUCCEEDED(adapter.As(&described)) && SUCCEEDED(described->GetDesc1(&desc)),
          "test device adapter");
    return desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE;
}
struct Window
{
    HWND parent = nullptr, view = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Window(bool offscreen = false)
    {
        parent = CreateWindowExW(0, L"STATIC", L"Scene component test", WS_OVERLAPPEDWINDOW, 0, 0, 480, 360, nullptr,
                                 nullptr, GetModuleHandleW(nullptr), nullptr);
        check(parent != nullptr, "parent creation");
        SceneCreateOptions options;
        options.debug_device = true;
        options.offscreen = offscreen;
        if (offscreen)
        {
            auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                        &device, nullptr, &context);
            check(SUCCEEDED(hr), "shared hardware device creation");
            options.shared_device = device.Get();
            options.shared_context = context.Get();
        }
        view = create_scene_view(parent, 501, options);
        MoveWindow(view, 0, 0, 440, 320, TRUE);
        if (offscreen)
            render_scene_canvas(view, 440, 320);
    }
    ~Window()
    {
        if (parent)
            DestroyWindow(parent);
    }
};
size_t changed(const SceneReadback &before, const SceneReadback &after)
{
    check(before.width == after.width && before.height == after.height, "readback dimensions differ");
    size_t count = 0;
    for (size_t i = 0; i < after.rgba.size(); i += 4)
        if (std::abs(int(before.rgba[i]) - int(after.rgba[i])) > 3 ||
            std::abs(int(before.rgba[i + 1]) - int(after.rgba[i + 1])) > 3 ||
            std::abs(int(before.rgba[i + 2]) - int(after.rgba[i + 2])) > 3)
            ++count;
    return count;
}
}
void test_preview_canvas_capture()
{
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *context;
        ImGuiContext *previous;
        ~Cleanup()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    } cleanup{context, previous};
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {640, 480};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImVec2 canvas{}, origin{};
    bool active = false, keyboard = false;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({20, 20}, ImGuiCond_Once);
        ImGui::SetNextWindowSize({400, 320}, ImGuiCond_Once);
        ImGui::Begin("Preview input regression");
        canvas = ImGui::GetCursorScreenPos();
        origin = ImGui::GetWindowPos();
        auto item = preview_scene_canvas(ImTextureID{}, {300, 220});
        active = item.active;
        keyboard = preview_scene_keyboard_allowed(item.active);
        ImGui::End();
        ImGui::Render();
    };
    frame();
    const auto start = origin;
    for (auto button : {ImGuiMouseButton_Left, ImGuiMouseButton_Right})
    {
        io.AddMousePosEvent(canvas.x + 50, canvas.y + 50);
        frame();
        io.AddMouseButtonEvent(button, true);
        io.AddKeyEvent(ImGuiKey_W, true);
        frame();
        frame();
        check(active && keyboard && ImGui::IsKeyDown(ImGuiKey_W),
              "held camera button blocked WASD input: button=" + std::to_string(button) +
                  " active=" + std::to_string(active) + " keyboard=" + std::to_string(keyboard) +
                  " W=" + std::to_string(ImGui::IsKeyDown(ImGuiKey_W)));
        io.AddMousePosEvent(canvas.x + 85, canvas.y + 70);
        frame();
        check(active && origin.x == start.x && origin.y == start.y, "camera drag moved the preview window");
        io.AddMouseButtonEvent(button, false);
        io.AddKeyEvent(ImGuiKey_W, false);
        frame();
        frame();
        check(!active, "camera retained mouse capture after release");
    }
}
void test_scene_view()
{
    test_preview_canvas_capture();
    { // Package-less template: unresolved particle materials preview as placeholders (ready, live, noted).
        std::size_t found = 0;
        for (const auto &tpl : efct_edit::templates())
            if (tpl.id == "sprite_continuous" || tpl.id == "sparks")
            {
                ++found;
                Window window(true);
                auto def = efct_edit::instantiate(tpl, "placeholder_" + tpl.id);
                const auto compiled = compile_efct(def, std::span<const Package>{});
                check(bool(compiled.program), "template compiles without packages: " + tpl.id);
                auto owner = std::make_shared<const std::vector<Package>>();
                auto status = set_scene_effect(window.view, compiled.program, owner, *owner, 0x1234);
                check(status.ready && status.playing,
                      "package-less template scene readiness (" + tpl.id + "): " + status.blocker);
                check(status.blocker.find("placeholder") != std::string::npos,
                      "placeholder note recorded (" + tpl.id + ")");
                // Prepared on a worker, the same effect opens at the same camera and the view builds no library.
                reset_scene_camera(window.view);
                const auto own = scene_view_status(window.view);
                Microsoft::WRL::ComPtr<ID3D11Device> device;
                render_scene_canvas(window.view, 64, 64)->GetDevice(&device);
                auto again = std::make_shared<const std::vector<Package>>();
                const auto prepared = std::async(std::launch::async, [&] {
                    return prepare_scene_effect(device.Get(), compiled.program, again, *again, true);
                }).get();
                check(prepared->framing && prepared->framing->found, "prepared effect has bounds: " + tpl.id);
                status = set_scene_effect(window.view, compiled.program, again, *again, 0x1234, prepared);
                reset_scene_camera(window.view, prepared);
                const auto ahead = scene_view_status(window.view);
                check(ahead.eye == own.eye && ahead.forward == own.forward,
                      "prepared effect opens at another camera: " + tpl.id);
                check(ahead.library_builds == own.library_builds, "the view built the prepared materials again");
                std::size_t live = 0;
                for (double f : {.1, .25, .5, .9})
                {
                    seek_scene_view(window.view, f * status.window);
                    render_scene_canvas(window.view, 440, 320);
                    live = std::max(live, scene_view_status(window.view).live_particles);
                }
                check(live > 0, "package-less template has live particles (" + tpl.id + ")");
            }
        check(found == 2, "placeholder test templates present");
    }
    Window window(true);
    const auto initial = scene_view_status(window.view);
    check(initial.warp == software_device(window.device.Get()) && !initial.ready &&
              initial.width == 440 && initial.height > 0,
          "startup/WARP/empty scene status: warp=" + std::to_string(initial.warp) +
              " ready=" + std::to_string(initial.ready) + " size=" + std::to_string(initial.width) + "x" +
              std::to_string(initial.height));
    const auto empty = read_scene_view(window.view);
    check(empty.width == 440 && empty.rgba.size() == size_t(empty.width) * empty.height * 4,
          "actual empty HDR/postprocess readback");
    auto failure = set_scene_effect(window.view, {}, {}, {}, 123);
    check(!failure.ready && !failure.blocker.empty() && failure.source_guid == 123,
          "invalid scene retained stale readiness/identity");
    clear_scene_view(window.view);
    check(!scene_view_status(window.view).ready, "clear scene readiness");
    const auto epoch = scene_view_status(window.view).visibility_epoch;
    seek_scene_view(window.view, .5);
    check(scene_view_status(window.view).time == .5 && scene_view_status(window.view).visibility_epoch > epoch,
          "seek clock/history epoch");
    restart_scene_view(window.view);
    check(scene_view_status(window.view).time == 0, "restart clock");
    set_scene_camera(window.view, SceneCameraMode::orbit);
    reset_scene_camera(window.view);
    auto camera = scene_view_status(window.view);
    check(camera.eye[2] > 0 && camera.forward[2] < 0, "default LH camera faces away from origin");
    set_scene_camera(window.view, SceneCameraMode::free_roam);
    auto beforeMove = scene_view_status(window.view);
    SceneCanvasInput input;
    input.forward = 1;
    input.seconds = .1f;
    scene_canvas_input(window.view, input);
    auto moved = scene_view_status(window.view);
    check(moved.eye != beforeMove.eye, "offscreen free-roam movement was ignored");
    input.forward = 0;
    input.look_x = 40;
    scene_canvas_input(window.view, input);
    check(scene_view_status(window.view).forward != moved.forward, "offscreen look was ignored");
    reset_scene_camera(window.view);
    const auto edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 20, 20, window.view, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
    const auto playing = scene_view_status(window.view).playing;
    SendMessageW(edit, WM_KEYDOWN, VK_SPACE, 0);
    check(scene_view_status(window.view).playing == playing, "text control consumed global SPACE");
    DestroyWindow(edit);
    MoveWindow(window.view, 0, 0, 260, 280, TRUE);
    render_scene_canvas(window.view, 260, 280);
    const auto smallFrame = read_scene_view(window.view);
    check(smallFrame.width == 260 && smallFrame.height > 0, "resizable wrapped controls/viewport");
    set_scene_background(window.view, RGB(32, 24, 16));
    set_scene_lighting(window.view, {false, 1, 0, .9f, 1.5f});
    const auto background = read_scene_view(window.view);
    check(changed(smallFrame, background) > 0, "background/postprocess setting did not affect actual pixels");
    check(scene_view_status(window.view).debug_errors == 0, "D3D11 debug error on startup/resize/close path");
    MoveWindow(window.view, 0, 0, 440, 320, TRUE);
    render_scene_canvas(window.view, 440, 320);
    auto model = std::make_shared<ModelPreview>();
    model->name = "authored_triangle";
    for (const auto position : std::array<PreviewVec3, 3>{{{0, -10, 0}, {0, 10, 0}, {0, 0, 20}}})
    {
        PreviewVertex vertex;
        vertex.position = position;
        vertex.normal = {1, 0, 0}; // faces the studio front
        model->vertices.push_back(vertex);
    }
    model->indices = {0, 1, 2};
    model->submeshes = {{0, 3, 0, 3, 0, 0, 0, 0, 0}, {0, 3, 0, 3, 1, 0, 0, 0, 0}};
    model->materials = {{"material/a", 0x11}, {"material/b", 0x6f3322}};
    model->skin_families = {{0}, {1}};
    PreviewBone root;
    root.parent = -1;
    root.world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -5};
    PreviewBone child = root;
    child.parent = 0;
    child.world[11] = 7;
    model->bones = {root, child};
    auto owner = std::make_shared<std::vector<Package>>(1);
    auto priorView = scene_viewmodel_settings(window.view);
    priorView.firstPerson = true;
    set_scene_viewmodel_settings(window.view, priorView);
    const auto modelStatus = set_scene_model(window.view, model, owner, *owner, 0xabc);
    check(modelStatus.ready && modelStatus.model && !modelStatus.blocker.empty(),
          "neutral model geometry readiness/appearance warning: " + modelStatus.blocker);
    check(!scene_viewmodel_settings(window.view).firstPerson, "new model inherited a previous first-person camera");
    const auto front = scene_view_status(window.view);
    check(front.forward[0] < -.99f && std::abs(front.forward[1]) < 1e-5f,
          "model reset did not face the studio front (Source +X) at zero elevation");
    const auto first = read_scene_view(window.view);
    auto lit = scene_lighting_settings(window.view);
    lit.bloom = false;
    lit.ambient = lit.key_intensity = lit.fill_intensity = 0;
    lit.reflections = false;
    set_scene_lighting(window.view, lit);
    const auto unlit = read_scene_view(window.view);
    lit.ambient = 1;
    set_scene_lighting(window.view, lit);
    const auto ambient = read_scene_view(window.view);
    check(changed(unlit, ambient) > 0, "ambient lighting controls did not affect GPU pixels");
    lit.ambient = 0;
    lit.reflections = true;
    lit.reflection_strength = 2;
    set_scene_lighting(window.view, lit);
    const auto reflected = read_scene_view(window.view);
    check(changed(unlit, reflected) > 0, "generated cubemap reflections did not affect GPU pixels");
    set_scene_lighting(window.view, {});
    check(scene_view_status(window.view).model_triangles == 1, "all LODs rendered simultaneously");
    set_scene_model_lod(window.view, 1);
    set_scene_model_skin(window.view, 1);
    const auto skin = read_scene_view(window.view);
    check(changed(first, skin) > 0, "skin family did not change material-slot visualization");
    set_scene_model_bones(window.view, true);
    const auto bones = read_scene_view(window.view);
    check(changed(skin, bones) > 0 && scene_view_status(window.view).model_bones == 2, "actual bone overlay absent");
    set_scene_playing(window.view, true);
    check(!scene_view_status(window.view).playing, "rest model falsely offered animation playback");
    check(scene_view_status(window.view).debug_errors == 0, "model D3D11 debug error");
}
std::string test_scene_view_real(const fs::path &common, const fs::path &effects)
{
    auto packages = std::make_shared<std::vector<Package>>();
    packages->push_back(open_rpak(common));
    packages->push_back(open_rpak(effects));
    constexpr uint64_t guid = 0x0001200a0ce083b7;
    const Asset *asset = nullptr;
    for (const auto &a : packages->at(1).assets)
        if (a.guid == guid)
        {
            asset = &a;
            break;
        }
    check(asset != nullptr, "genuine effect absent");
    const auto compiled = compile_efct(inspect_efct(packages->at(1), *asset));
    check(bool(compiled.program), "genuine CPU admission");
    Window window;
    const auto empty = read_scene_view(window.view);
    std::shared_ptr<const void> owner = packages;
    std::weak_ptr<const void> weak = owner;
    auto status = set_scene_effect(window.view, compiled.program, owner, *packages, guid);
    check(status.ready, "genuine viewport readiness: " + status.blocker);
    check(status.library_builds == 1, "initial material library count");
    status = set_scene_effect(window.view, compiled.program, owner, *packages, guid);
    check(status.ready && status.library_builds == 1, "material library reindexed same snapshot/device");
    set_scene_playing(window.view, false);
    seek_scene_view(window.view, .1);
    // The real GPU query/history starts at zero on seek. Advance real frames
    // and wall time; never replace its cached result with synthetic visibility.
    for (unsigned frame = 0; frame < 12; ++frame)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        (void)read_scene_view(window.view);
    }
    const auto picture = read_scene_view(window.view);
    const auto visible = changed(empty, picture);
    status = scene_view_status(window.view);
    check(status.live_particles > 0 && visible > 0, "genuine effect produced no measured pixels");
    check(status.debug_errors == 0, "genuine scene D3D11 debug errors");
    owner.reset();
    packages.reset();
    check(!weak.expired(), "snapshot owner not retained while material library borrows packages");
    check(!read_scene_view(window.view).rgba.empty(), "borrowed snapshot died before another frame");
    clear_scene_view(window.view);
    check(weak.expired(), "clear retained old package snapshot/library");
    const auto cleared = read_scene_view(window.view);
    check(changed(empty, cleared) == 0, "cleared scene retained stale effect pixels");
    std::ostringstream report;
    report << "{\"guid\":" << json_string(hex64(guid))
           << ",\"warp\":" << (status.warp ? "true" : "false")
           << ",\"ready\":true,\"time\":0.1,\"live\":" << status.live_particles
           << ",\"pixelsChanged\":" << visible << ",\"rgbaSha256\":" << json_string(sha256_hex(picture.rgba))
           << ",\"debugAvailable\":" << (status.debug_available ? "true" : "false")
           << ",\"debugErrors\":" << status.debug_errors << ",\"libraryBuilds\":" << status.library_builds
           << ",\"snapshotLifetime\":true,\"clearRemovesPixels\":true}";
    return report.str();
}
std::string test_scene_view_model_real(const fs::path &common)
{
    auto owner = std::make_shared<std::vector<Package>>();
    owner->push_back(open_rpak(common));
    const Asset *selected = nullptr;
    for (const auto &a : owner->front().assets)
        if (a.type == "mdl_" && lower(a.name).find("bottle") != std::string::npos)
        {
            selected = &a;
            break;
        }
    check(selected != nullptr, "genuine Bottle model absent");
    const auto guid = selected->guid;
    const auto name = selected->name;
    auto model = std::make_shared<ModelPreview>(preview_model(owner->front(), *selected));
    Window window;
    const auto background = read_scene_view(window.view);
    const auto status = set_scene_model(window.view, model, owner, *owner, guid);
    check(status.ready && status.model, "genuine model viewport: " + status.blocker);
    const auto frame = read_scene_view(window.view);
    const auto observation = scene_view_status(window.view);
    check(observation.model_triangles > 0 && observation.debug_errors == 0, "genuine model geometry/debug gate");
    check(frame.width == background.width && frame.height <= background.height,
          "genuine model viewport comparison dimensions");
    SceneReadback empty{frame.width, frame.height,
                        Bytes(background.rgba.begin(), background.rgba.begin() + frame.rgba.size())};
    const auto pixels = changed(empty, frame);
    clear_scene_view(window.view);
    check(pixels > 0, "genuine model produced no measured pixels");
    std::ostringstream report;
    report << "{\"kind\":\"neutral-model\",\"guid\":" << json_string(hex64(guid)) << ",\"name\":" << json_string(name)
           << ",\"vertices\":" << model->vertices.size() << ",\"drawnTriangles\":" << observation.model_triangles
           << ",\"bones\":" << model->bones.size() << ",\"pixelsChanged\":" << pixels
           << ",\"rgbaSha256\":" << json_string(sha256_hex(frame.rgba))
           << ",\"debugErrors\":" << observation.debug_errors << ",\"nativeMaterialsApplied\":false}";
    return report.str();
}
}
