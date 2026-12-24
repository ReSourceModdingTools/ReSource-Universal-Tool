// Blender-style editing state (keys in engine/keybindings.cpp, "rebuild.select_mode.*", "rebuild.modal.*"):
// sub-element select modes on brushes, modal move/rotate with axis and plane locks, per-object hiding, overlays.
enum class ElementMode
{
    Object,
    Vertex,
    Edge,
    Face
};
enum class ModalOp
{
    None,
    Move,
    Rotate,
    Scale, // by a typed factor (map_editor_typed_transform.inl); the mouse scales with the gizmo handles
    Extrude,
    Inset,
    Bevel
};
// One selected sub-element of a brush: a vertex (1 point), an edge (2) or a face polygon (its vertices).
// Positions, not indices: brush planes are re-derived on every edit, positions survive the rebuild.
struct ElementPick
{
    ObjectId brush{};
    std::vector<Vec3> points;
};
// Gizmo axis colours, shared by the transform gizmo and the modal axis-lock guides.
constexpr ImU32 axis_colors[3] = {IM_COL32(255, 87, 87, 255), IM_COL32(93, 220, 128, 255), IM_COL32(91, 161, 255, 255)};
struct EditOps
{
    ElementMode mode = ElementMode::Object;
    std::vector<ElementPick> elements;
    std::uint64_t elements_serial{};
    ModalOp modal = ModalOp::None;
    bool modal_elements{}, gizmo_drag{}; // gizmo_drag: the modal started from a gizmo handle and applies on release
    int lock_axis = -1, lock_plane = -1; // world axis index; a plane lock stores its normal axis (Shift+Z locks XY: 2)
    ImVec2 mouse_start{};
    Vec3 pivot{}, delta{}, axis{0, 0, 1};
    double angle_total{}, angle_last{}, degrees{};
    std::uint64_t modal_revision{};
    Vec3 scale{1, 1, 1};
    // A value typed during move, rotate or scale replaces what the mouse gives. typed_only: the operation was taken
    // over from a gizmo handle, so the mouse no longer steers it and nothing changes until a number is typed.
    std::string typed;
    bool typed_only{};
    // A gizmo handle clicked without dragging waits for a value: the first number key starts its operation.
    struct ArmedHandle
    {
        ModalOp op = ModalOp::None; // None: nothing armed
        int axis = -1;              // -1 all axes (the centre scale handle)
        MapGizmoMode gizmo{};
        std::uint64_t revision{}, selection_revision{};
    } armed;
    // Extrude, inset and bevel (map_editor_edit_ops_shape.inl): the amount in units, dragged or typed, and the outline
    // of its result. An operation asked for by a key or a tool button starts on the next viewport frame.
    struct Shape
    {
        ModalOp pending = ModalOp::None;
        bool dragging{}; // the pointer has been over the viewport: the drag starts there, not at a tool button
        double amount{};
        int segments = 1;
        std::string typed;
        std::optional<double> previewed;
        std::vector<std::vector<Vec3>> outline;
        std::string error;
    } shape;
    // Mouse buttons (bit per ImGuiMouseButton) held when a modal ended: the click that confirmed or canceled it neither
    // selects, box-selects, grabs a gizmo nor flies until that button is released.
    unsigned block_buttons{};
    bool overlays_hidden{}, saved_grid{}, saved_labels{};
    // Vertex / edge box select (map_editor_element_box.inl): armed by the left press, a click if never dragged.
    bool box{}, box_dragged{}, box_additive{};
    ImVec2 box_start{};
    // Polygons of the brushes in sub-element editing, keyed by document/selection revision and element serial.
    struct EditBrush
    {
        ObjectId id{};
        std::vector<FacePolygon> faces;
    };
    std::vector<EditBrush> brushes;
    std::uint64_t cache_revision{~std::uint64_t{0}}, cache_selection{~std::uint64_t{0}},
        cache_serial{~std::uint64_t{0}};

    // Face tool selection, read by the Surface pane: brush faces (FaceRef) and mesh faces. A mesh face is the
    // connected set of coplanar triangles with one material that the hit triangle belongs to.
    std::vector<FaceRef> faces;
    struct MeshFace
    {
        ObjectId mesh{};
        std::vector<std::uint32_t> triangles;
    };
    std::vector<MeshFace> mesh_faces;
    struct MeshHover
    {
        ObjectId mesh{};
        std::size_t triangle{~std::size_t{0}};
        std::uint64_t revision{~std::uint64_t{0}};
        std::vector<std::uint32_t> triangles;
    } hover;
    // Mesh topology for mesh-face flood fill: triangles sharing an edge (vertices welded by exact position).
    struct MeshTopology
    {
        ObjectId id{};
        std::uint64_t key{};
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edges;
        std::vector<std::uint32_t> weld;
    } topology;
    // Material paint stroke: one undo step per drag; faces painted in this stroke are skipped.
    bool paint_stroke{};
    std::set<std::pair<ObjectId, std::uint64_t>> painted;
    // Clip tool: 2 points (plane through them along the view) or 3 points; keep front, back or both halves.
    bool clip{};
    std::vector<Vec3> clip_points;
    int clip_keep{};
    struct ClipPreview
    {
        std::vector<Vec3> points;
        int keep{-1};
        std::uint64_t revision{}, selection{};
        Vec3 forward{};
        std::vector<std::vector<Vec3>> kept, removed;
        std::size_t clipped{};
    } clip_preview;
};
