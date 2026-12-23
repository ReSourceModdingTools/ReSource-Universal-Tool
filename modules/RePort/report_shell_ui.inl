// RePort shell: lane strip (Packages, Models, Shaders, Materials) and lane dispatch. Merge 2026-12-19. Owner: P1 UI shell.
// The Packages lane draws the RePort header with its
// own menus and Port action; the other lanes draw it through report_header (report_common_ui.inl).

void report_ui(State &s)
{
    if (!report_lane_page(s.page))
        return;
    // Lanes opened directly (ReSearch handoff, project maps) still become the lane RePort reopens.
    s.reportLane = s.page;
    port_follow_log(s);
    reportSettling = !s.dropped[s.page].empty();
    switch (s.page)
    {
    case PortingPage:
        porting_ui(s);
        break;
    case ModelsPage:
        report_models_lane(s);
        break;
    case ReportShadersPage:
        report_shaders_lane(s);
        break;
    case ReportMaterialsPage:
        report_materials_lane(s);
        break;
    default:
        break;
    }
}
/* --ui-capture RePort / RePort lanes: RUT_CAPTURE_OPEN files or folders enter the lane's own drop queue (the Packages
   queue inspects them through porting inspect; the other lanes stage them); RUT_CAPTURE_SELECT picks the row.
   Returns false when no capture input is set. */
bool report_capture_open(State &s, int page)
{
    auto paths = capture_open_paths();
    if (paths.empty())
        return false;
    for (auto &path : paths)
        s.dropped[page].push_back(path);
    capture_select() = capture_select_env();
    if (page == PortingPage)
        port_view().captureWait = true;
    return true;
}
/* True until the capture input was consumed and the Packages inspection listed its rows. */
bool report_capture_loading(const State &s)
{
    const auto &view = port_view();
    if (s.page != PortingPage)
        return report_lane_page(s.page) && reportSettling;
    // porting_ui clears captureWait once the inspection listed rows; a failed inspection reports through s.error.
    return (view.captureWait && s.error.empty()) || view.settling;
}
