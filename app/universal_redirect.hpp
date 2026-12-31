#pragma once
// ReDirect (sequence editor, namespace skit) types and entry points, defined in universal_redirect_ui.inl
// (compiled by universal_redirect_ui.cpp) and used by universal.cpp and its ReConnect, ReWire, ReDeploy and
// ReArmory pages.
#include "universal_internal.hpp"
namespace rsr
{
namespace universal_internal
{
namespace skit
{
using ui::Tone;

struct Param
{
    std::string name;
    const V *spec = nullptr;
};
struct ClipType
{
    std::string type, label, help, group, receiver, status;
    std::vector<std::string> categories, reasons, apis;
    std::vector<Param> params;
    bool anyCategory = true;
};
struct EntityClass
{
    std::string classname, native, category;
};
enum class Kind
{
    Project,
    Actor,
    Node,
    Trigger,
    Marker,
    Track,
    Clip
};
struct Sel
{
    Kind kind = Kind::Project;
    int a = -1, b = -1;
    bool operator==(const Sel &) const = default;
};
struct Run
{
    int code = -1;
    std::string out, error, detail; /* detail: technical text for the log only */
};
struct Check
{
    Run validate, preview;
    unsigned long long rev = 0;
    bool full = false;
};
struct Registry
{
    Run inspect, schema;
};
struct Problem
{
    Tone tone;
    std::string code, message, path;
    Sel sel;
    std::string fix; /* what to do about it, shown under the message */
};

/* Viewport: the scene view and the actor models and clips the data names. */
struct ActorModel
{
    std::shared_ptr<const ModelPreview> model;
    bool packaged = false;
    std::uint64_t guid = 0;
    std::string error;
};
struct ActorClip
{
    std::shared_ptr<const AnimationClip> clip;
    std::string error;
};
/* The game packages preview-data located for the actors' models and sequences, opened together. */
struct PackSet
{
    std::shared_ptr<const std::vector<Package>> packages;
    std::string error;
};
struct Vp
{
    HWND scene = nullptr;
    std::string error;
    bool staged = false, framed = false, frameRequest = false, posed = false, drag = false, focus = false;
    std::map<std::string, std::shared_future<ActorModel>> models;
    std::map<std::string, std::shared_future<ActorClip>> clips;
    std::map<std::string, std::shared_future<PackSet>> packs;
    std::map<std::string, std::shared_future<PackSet>> closures;
    std::string cameraKey;
    std::vector<std::string> bound;
    const void *boundOwner = nullptr;
    std::shared_ptr<const void> looseOwner = std::make_shared<int>(0);
    std::map<std::string, std::shared_ptr<const ModelPreview>> actorModels; /* the model shown for each actor id */
};
enum Pane
{
    PaneProperties = 0,
    PaneProblems = 1,
    PaneExport = 2
};
struct Ui
{
    J doc;
    bool open = false;
    std::string path;
    bool dirty = false;
    std::string noticeDetail; /* technical reason for u.notice, shown on hover */
    std::string assetFilter; /* search text of the asset name list */
    int leaveAsk = 0; /* a Leave waiting for the unsaved-changes answer */
    std::vector<std::string> undo, redo;
    std::string armed;
    J inspect, schema;
    bool registry = false;
    std::string registryError, registryDetail; /* detail: technical cause, for the log only */
    std::string pendingMap; /* map file for the scene being created */
    bool mapPending = false; /* the open scene's map still has to be (re)loaded */
    std::vector<std::string> logQueue;          /* technical details, moved to the shell log by draw() */
    std::vector<ClipType> types;
    std::vector<EntityClass> classes;
    std::vector<std::string> categories, groups, entityModes;
    std::future<Registry> registryJob;
    std::future<Check> checkJob;
    std::future<Run> newJob;
    std::string newFrom; /* the open scene when newJob started */
    J validation, preview;
    bool hasValidation = false, hasPreview = false, checkedFull = false;
    std::string checkError;
    unsigned long long rev = 1, checkedRev = 0, loadedRev = 0; /* loadedRev: rev the open document started at */
    double editAt = -1;
    bool fullPending = false;
    /* Package lookup (preview-data with the asset locator) runs apart from the per-edit check, only when the
    models or sequences the preview names change; its result supplies package model and animation sources. */
    std::future<Run> pkgJob;
    std::string pkgKey, pkgError;
    J pkg;
    bool hasPkg = false;
    /* The locator index is brought up to date over the whole game root (base, mod and VPK packages) once per
    root before lookups; unchanged packages are reused from the cache. */
    std::future<Run> indexJob;
    std::string indexedRoot, indexRoot, indexError;
    Sel sel;
    std::string focus;
    bool focusScroll = false;
    double time = 0;
    bool playing = false, snap = true;
    double pxPerSec = 0, scroll = 0;
    int drag = 0, dragTrack = -1, dragClip = -1, dragMarker = -1;
    double dragGrab = 0, dragStart = 0, dragLength = 0, dragLo = 0, dragHi = 0;
    bool dragMoved = false;
    int menuTrack = -1;
    double menuTime = 0;
    double target[3]{}; /* where new actors, nodes and triggers are placed */
    double spacing = 0; /* step used to keep a new entity off one already there, from the view's scale */
    /* Every model the package index names, for the model picker. */
    std::shared_future<std::vector<std::string>> modelNames;
    std::string modelNamesStamp; /* locator_stamp_now() when modelNames was requested */
    std::shared_future<std::vector<std::string>> modelNamesNext; /* replaces modelNames once it is ready */
    /* Per model name, the source it resolves to (asset and package file state): the key of its stored thumbnail. */
    std::map<std::string, std::string> modelSources;
    std::shared_future<std::map<std::string, std::string>> modelSourcesJob;
    std::string modelFilter, filtered;
    std::vector<std::size_t> modelMatches;
    std::vector<std::string> modelLabels; /* plain name per modelNames entry, searched with the path */
    bool modelsFiltered = false;
    Vp vp;
    std::string entityMode; /* empty: the worker's default */
    std::string exportDir;
    bool exportQueued = false;
    bool exportInstall = false; /* the running or last result is an install into the game, not a folder save */
    J exportResult;
    bool hasExport = false;
    std::string exportError;
    int tab = 0;
    std::string notice;
    std::string idText, idPointer;
    bool idEditing = false;
    Sel shownSel; /* the selection the side panel last showed; a new one brings Properties forward */
    fs::path scratch;
    ~Ui()
    {
        std::error_code ec;
        if (!scratch.empty())
            fs::remove_all(scratch.parent_path(), ec);
    }
};
struct AnimEntry
{
    std::string name;   /* the sequence name the clip stores (file stem) */
    std::string search; /* lower-case text the search matches: name words and activity */
    std::uint64_t guid = 0;
    fs::path rseq, rig; /* local preview files */
    double length = 0;
    unsigned frames = 0;
    bool looping = false, additive = false, unread = false;
};
struct AnimList
{
    std::vector<AnimEntry> items;
    std::string error;
    int unread = 0;
};
/* What the scene view knows about an actor: the package set its model was opened from and the model itself. */
struct AnimContext
{
    std::shared_ptr<const std::vector<Package>> scene;
    std::uint64_t model = 0;
    std::shared_ptr<const ModelPreview> preview;
};

Ui &view();
bool save(Ui &u, bool as);
bool loading();
void draw(State &s);
void capture_sample(State &s);
// JSON helpers.
const V *member(const V &o, const char *k);
std::string text_of(const V *v);
double num(const V *v, double fallback = 0);
std::string dump(const V &v);
std::string pretty(const V &v);
bool parse_object(J &d, const std::string &text);
bool read3(const V *v, double out[3]);
// Worker.
Run run(const std::string &python, std::vector<std::string> args);
/* An install stopped because mods RUT did not make use names it replaces (replaced_names.py): asks what to do with them.
   answer: what to add to the same command. False: Cancel. All lines go to the log, as many as fit are in the box. */
bool ask_other_mods(State &s, const V &question, const wchar_t *title, std::vector<std::string> &answer);
template <class T> bool ready(const std::shared_future<T> &f)
{
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
template <class T> bool ready(const std::future<T> &f)
{
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
std::string game_root(const State &s);
// Scene packages, actor models and clips.
std::string asset_key(std::string_view name);
ActorModel load_actor_model(const std::string &ref, const fs::path &file,
                            const std::shared_ptr<const std::vector<Package>> &packages);
std::string locator_stamp();
std::shared_ptr<const AssetLocator> scene_locator();
PackSet package_closure(std::shared_ptr<const std::vector<Package>> base, std::vector<std::uint64_t> seeds);
ActorClip load_package_clip(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                            const std::string &name, std::shared_ptr<const ModelPreview> model);
AnimationPose bind_reference_pose(const ModelPreview &model, const AnimationPose &rootSource);
ActorClip load_default_clip(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                            std::shared_ptr<const ModelPreview> model);
AnimList package_animations(AnimContext c, std::shared_ptr<std::atomic<int>> done,
                            std::shared_ptr<std::atomic<int>> total);
} // namespace skit
} // namespace universal_internal
} // namespace rsr
