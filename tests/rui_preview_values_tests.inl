// Included in modules/ReInterface/universal_rui.cpp. Run by rui_preview_values_tests.py, needs the game's UI packages.
namespace interact
{
/* ReConnect's preview draws the prompt's own texts and times, not the values the RUI shows without a script. */
void test_preview_values(const fs::path &game, const std::string &python)
{
    const auto need = [](bool ok, const std::string &why) {
        if (!ok)
            throw Error("RUI preview values self-test: " + why);
    };
    need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &previewDeviceHud, nullptr, nullptr)),
         "no Direct3D device");
    struct Context
    {
        ImGuiContext *held = ImGui::CreateContext();
        ~Context()
        {
            previewDeviceHud.Reset();
            ImGui::DestroyContext(held);
        }
    } context;
    auto &s = state();
    s.python = python;
    s.deps["gamePaks"] = path_text(game, false);
    Ui u;
    u.capture = true; // wait for the RUIs
    J document;
    document.CopyFrom(samples(), document.GetAllocator());
    const std::string busy = gs(document["items"][0]["hold"], "busy");
    J pictured;
    pictured.CopyFrom(document, pictured.GetAllocator());
    pictured["items"][0]["hold"].AddMember("icon", "rui/hud/gametype_icons/survival/data_knife",
                                           pictured.GetAllocator());
    set_doc(u, std::move(document), "", false);
    u.cur = 0;
    auto &hud = hud_update(u);
    const auto drawn = [&](const std::string &name, double time) {
        const auto found = hud.slots.find(name);
        need(found != hud.slots.end(), name + " was not asked for");
        need(found->second.error.empty(), name + ": " + found->second.error);
        need(found->second.rui != nullptr, name + " did not load");
        auto &rui = *found->second.rui;
        rui.shown = -1;
        hud_frame(rui, python, time);
        need(rui.preview.error.empty(), name + ": " + rui.preview.error);
        std::vector<std::string> texts;
        for (const auto &layer : rui.preview.layers)
            if (layer.type == 0)
                texts.push_back(layer.text);
        return texts;
    };
    const auto shows = [&](const std::string &name, double time, const std::string &wanted) {
        std::string all;
        for (const auto &text : drawn(name, time))
        {
            if (lower(text).find(lower(wanted)) != std::string::npos) // a RUI may draw capitals
                return;
            all += " [" + text + "]";
        }
        need(false, name + " does not draw \"" + wanted + "\" but" + all);
    };
    shows("prompt", kRuiStart, "check the zipline");
    /* The game's own hold ring: the bound key, the text and an arc that follows the prompt's own duration. */
    const double seconds = hold_seconds(u);
    shows("hold", kRuiStart, busy);
    shows("hold", kRuiStart, binding_key("use_long", u.pad));
    const auto arcs = [&](double time) {
        drawn("hold", time);
        std::string all;
        for (const auto &layer : hud.slots.at("hold").rui->preview.layers)
            if (layer.type == 2)
                for (const auto word : layer.style.shape)
                    all += std::to_string(word) + " ";
        return all;
    };
    const auto start = arcs(kRuiStart);
    need(!start.empty() && start != arcs(kRuiStart + seconds / 2), "the hold ring does not fill");
    need(!hud.messages.empty(), "the message was not asked for");
    for (const auto &[text, name] : hud.messages)
        shows(name, kRuiStart + kMessageSeconds / 2, text);
    /* A document that names a picture gets the bar with a picture, a text and the time left. */
    set_doc(u, std::move(pictured), "", false);
    u.cur = 0;
    hud_update(u);
    shows("hold", kRuiStart, busy);
    char left[32];
    std::snprintf(left, sizeof left, "%.1f", seconds);
    shows("hold", kRuiStart, left);
}
} // namespace interact
