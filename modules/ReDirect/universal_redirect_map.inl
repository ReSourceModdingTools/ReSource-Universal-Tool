// ReDirect: open a map (any file ReBuild opens) and show its world in the sequence 3D view, so entities
// sit at real heights. Included inside namespace skit of universal_redirect_ui.inl after the playback include.
// Requires #include "rsr/map_world_view.hpp" in universal.cpp. Loading runs off the UI thread; the view only swaps a
// pointer when the world is ready.

struct SeqMap
{
    std::string path;                                     // file being shown or loading
    std::shared_future<std::shared_ptr<rsr::map::MapWorldView>> job;
    std::shared_ptr<std::atomic_bool> cancel;
    std::shared_ptr<rsr::map::MapWorldView> view;         // shown map
    HWND shownIn = nullptr;                               // scene view the world was handed to
    std::string error;
};
inline SeqMap &seq_map()
{
    static SeqMap m;
    return m;
}

// File picker for every map form ReBuild opens. Empty when the user cancels.
inline std::string seq_map_pick_file(const std::string &current = {})
{
    std::vector<wchar_t> p(32768, 0);
    if (!current.empty())
    {
        auto w = wide(current);
        std::copy_n(w.c_str(), std::min(w.size(), p.size() - 1), p.data());
    }
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.hwndOwner = studio_owner_window();
    o.lpstrFile = p.data();
    o.nMaxFile = DWORD(p.size());
    o.lpstrFilter = rsr::map::map_open_filter;
    o.lpstrTitle = L"Open a map";
    o.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
    if (!rsr::dialogs::open_file(&o))
        return {};
    return path_text(fs::path(p.data()), false);
}

// Starts loading a map in the background (replaces any load in progress). packages: the loaded game files
// (s.ruiPackages); the map's own asset list adds more.
inline void seq_map_open(const std::string &path, std::shared_ptr<const std::vector<rsr::Package>> packages)
{
    auto &m = seq_map();
    if (m.cancel)
        m.cancel->store(true);
    m.error.clear();
    m.path = path;
    if (path.empty())
    {
        m.job = {};
        return;
    }
    auto *device = studio_device();
    if (!device)
    {
        m.error = "The 3D view is not ready yet";
        m.job = {};
        return;
    }
    device->AddRef();
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m.cancel = cancel;
    m.job = std::async(std::launch::async, [path, packages, device, cancel] {
                struct Release
                {
                    ID3D11Device *d;
                    ~Release() { d->Release(); }
                } release{device};
                return rsr::job_log::run("redirect", "map view of " + path, cancel.get(), [&] {
                    return std::make_shared<rsr::map::MapWorldView>(
                        rsr::map::load_map_world_view(rsr::path_utf8(path), packages, device, cancel.get()));
                });
            }).share();
}

// Removes the map from the view and stops any load.
inline void seq_map_close(HWND scene)
{
    auto &m = seq_map();
    if (m.cancel)
        m.cancel->store(true);
    m.job = {};
    m.view.reset();
    m.path.clear();
    m.error.clear();
    if (scene)
        rsr::set_scene_world(scene, nullptr);
    m.shownIn = nullptr;
}

// Call once per frame before drawing the view: hands a finished world to the scene. Returns true when a new map
// became visible this frame (frame the camera on seq_map_bounds then if wanted).
inline bool seq_map_poll(HWND scene)
{
    auto &m = seq_map();
    bool fresh = false;
    if (m.job.valid() && m.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            m.view = m.job.get();
            fresh = true;
        }
        catch (const std::exception &e)
        {
            m.error = e.what();
            m.view.reset();
        }
        m.job = {};
        m.shownIn = nullptr;
    }
    if (scene && m.shownIn != scene)
    {
        try
        {
            rsr::set_scene_world(scene, m.view ? m.view->world : nullptr);
            m.shownIn = scene;
        }
        catch (const std::exception &e)
        {
            m.error = e.what();
            m.view.reset();
        }
    }
    return fresh;
}

inline bool seq_map_loading()
{
    return seq_map().job.valid();
}
inline const rsr::map::MapWorldView *seq_map_view()
{
    return seq_map().view.get();
}

// Plain status line for the view: loading, error or what is shown.
inline std::string seq_map_status()
{
    auto &m = seq_map();
    if (m.job.valid())
        return "Opening map " + fs::path(rsr::path_utf8(m.path)).filename().string();
    if (!m.error.empty())
        return "Map not opened: " + m.error;
    if (!m.view)
        return {};
    auto text = "Map " + m.view->level + ": " + std::to_string(m.view->triangles) + " triangles, " +
                std::to_string(m.view->textured) + " of " + std::to_string(m.view->materials) + " surfaces textured";
    if (!m.view->first_material_blocker.empty())
        text += ". Untextured surfaces show plain colour: " + m.view->first_material_blocker;
    return text;
}

// Map surface under a screen point in the sequence view (closest hit along the camera ray). false without a map or a
// hit: fall back to the plane ground() then.
inline bool seq_map_surface(HWND scene, ImVec2 minimum, ImVec2 screen, std::array<float, 3> &point)
{
    auto &m = seq_map();
    if (!scene || !m.view || !m.view->pick)
        return false;
    std::array<float, 3> origin{}, direction{};
    if (!rsr::scene_view_ray(scene, {minimum.x, minimum.y}, {screen.x, screen.y}, origin, direction))
        return false;
    auto hit = m.view->pick->ray({origin[0], origin[1], origin[2]}, {direction[0], direction[1], direction[2]});
    if (!hit)
        return false;
    point = {float(hit->point[0]), float(hit->point[1]), float(hit->point[2])};
    return true;
}

// Ground height at x, y: highest map surface at or below z, else the lowest above it. Without a map, z is kept.
inline float seq_map_ground(float x, float y, float z)
{
    auto &m = seq_map();
    if (!m.view || !m.view->pick)
        return z;
    auto h = m.view->pick->ground({x, y, z});
    return h ? float(*h) : z;
}

// Map bounds in Source space; false without a map or with no solid surfaces.
inline bool seq_map_bounds(std::array<double, 3> &low, std::array<double, 3> &high)
{
    auto &m = seq_map();
    if (!m.view || !m.view->pick || !m.view->pick->triangles())
        return false;
    low = m.view->pick->minimum();
    high = m.view->pick->maximum();
    return true;
}
