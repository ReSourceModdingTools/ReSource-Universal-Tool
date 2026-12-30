/* The tabs of ReDesign: Material, Camo and Sheets. Each tab is a page of its own (MaterialsPage, RePaintPage, AtlasPage),
   so saved windows, project maps and tutorials that name a page open the right tab. Included inside
   rsr::universal_internal by the translation unit of each page. */
struct RedesignTab
{
    ui::Module module;
    const char *label;
    ui::Icon icon;
};
inline constexpr RedesignTab kRedesignTabs[] = {{ui::Module::ReDesign, "Material", ui::Icon::Material},
                                                {ui::Module::RePaint, "Camo", ui::Icon::RePaint},
                                                {ui::Module::Atlas, "Sheets", ui::Icon::Atlas}};
/* Draws the tabs between area_header_begin and area_header_end, in the middle of the header when what is left of them
   leaves the room. A click puts the module of the tab in `next`, the same way as the module menu of the header. */
inline void redesign_tabs(ui::Module current, ui::Module &next)
{
    constexpr int count = int(std::size(kRedesignTabs));
    static float width = 0;
    const char *labels[count];
    ui::Icon icons[count];
    int at = 0;
    for (int i = 0; i < count; ++i)
    {
        labels[i] = kRedesignTabs[i].label;
        icons[i] = kRedesignTabs[i].icon;
        if (kRedesignTabs[i].module == current)
            at = i;
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float middle = ImGui::GetWindowPos().x + (ImGui::GetWindowWidth() - width) * .5f;
    if (width > 0 && middle > pos.x)
        ImGui::SetCursorScreenPos({std::floor(middle), pos.y});
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const int was = at;
    ui::segmented("redesign-tabs", &at, labels, count, icons);
    width = ImGui::GetCursorScreenPos().x - ImGui::GetStyle().ItemSpacing.x - start.x;
    RSR_TUT_TARGET_RECT("redesign.tabs", start, (ImVec2{start.x + width, start.y + ui::met().control_h}));
    if (at != was)
        next = kRedesignTabs[at].module;
    ui::header_gap();
}
/* The names these pages had as modules of their own still find them with F3. Called once, when the shell starts. */
inline void redesign_palette_tabs()
{
    for (const auto &tab : kRedesignTabs)
    {
        if (tab.module == ui::Module::ReDesign)
            continue;
        ui::palette::Entry e;
        e.id = std::string("redesign.tab.") + tab.label;
        e.label = std::string("ReDesign ") + tab.label;
        e.group = "ReDesign";
        e.keywords = std::string("open module ") + ui::module_info(tab.module).name + " " +
                     ui::module_info(tab.module).description;
        e.kind = ui::palette::Kind::Module;
        e.icon = tab.icon;
        e.run = [module = tab.module] { switch_module(state(), module); };
        ui::palette::add(std::move(e));
    }
}
