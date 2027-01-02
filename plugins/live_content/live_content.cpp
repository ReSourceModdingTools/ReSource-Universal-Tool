// Loads what mods supply as loose files: ordinary files before their VPK copies, and assets of every type the
// engine registers, packed on the fly and swapped in while the game runs where the engine allows it.
// Addresses come from the operands of unique instructions, so nothing is tied to 1 executable.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include "foundation/guid.hpp"
#include "foundation/plugin_output.hpp"
#include "live_content_core.hpp"

namespace fs = std::filesystem;
namespace
{
struct Factory
{
    virtual void AddFactory(void *(*)(), const char *) const = 0;
    virtual void *GetFactory(const char *) const = 0;
    virtual const char *GetVersion() const = 0;
};

fs::path gameRoot, logPath;
void writeLog(const std::string &message)
{
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    static const auto started = GetTickCount64();
    static std::ofstream out(plugin_output::own_file(logPath), std::ios::trunc);
    out << "ms=" << GetTickCount64() - started << ' ' << message << '\n';
    out.flush();
}
void log(const std::string &message)
{
    writeLog(message);
    plugin_output::say(plugin_output::Level::log, message);
}
void fail(const std::string &message)
{
    writeLog(message);
    plugin_output::say(plugin_output::Level::warn, message);
}
// Engine memory can be freed by another thread at any time; a failed copy is an answer, not a fault.
template <class T> std::optional<T> peek(std::uint64_t address)
{
    T value{};
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), &value, sizeof(value),
                             &got) &&
                   got == sizeof(value)
               ? std::optional<T>(value)
               : std::nullopt;
}
std::atomic<bool> stopping = false;

// ---- Ordinary files ----

using Names = std::unordered_set<std::string>;
std::atomic<std::shared_ptr<const Names>> looseFiles;
bool isLoose(const char *name)
{
    const auto names = looseFiles.load();
    return name && names && !stopping && names->contains(live::gameName(name));
}

using ReadVpk = void *(*)(void *, void *, const char *);
using ReadCache = bool (*)(void *, const char *, void *);
using MountedVpk = void *(*)(void *, int);
using ReadKeyValues = std::uint64_t (*)(void *, void *, const char *, const char *, void *);
ReadVpk originalReadVpk = nullptr;
ReadCache originalReadCache = nullptr;
MountedVpk originalMountedVpk = nullptr;
ReadKeyValues originalReadKeyValues = nullptr;
// KeyValues refuses a material that is not in the cache while a VPK is mounted. For a loose one it is told, 1 time,
// that none is.
thread_local bool hideMountedVpk = false;

void *hookedReadVpk(void *self, void *result, const char *name)
{
    if (!isLoose(name))
        return originalReadVpk(self, result, name);
    const std::int64_t missing = -1;
    std::memcpy(result, &missing, sizeof(missing));
    return result;
}
bool hookedReadCache(void *self, const char *name, void *cache)
{
    return !isLoose(name) && originalReadCache(self, name, cache);
}
void *hookedMountedVpk(void *self, int index)
{
    // Another plugin can hook this too. It is asked every time, so its own 1 time is over with this one's.
    const auto vpk = originalMountedVpk(self, index);
    return std::exchange(hideMountedVpk, false) ? nullptr : vpk;
}
std::uint64_t hookedReadKeyValues(void *self, void *files, const char *name, const char *pathID, void *symbols)
{
    const auto before = std::exchange(hideMountedVpk, isLoose(name));
    const auto result = originalReadKeyValues(self, files, name, pathID, symbols);
    hideMountedVpk = before;
    return result;
}

// ---- The engine's packages ----

struct Binding
{
    std::uint32_t type, version;
    std::uint64_t name, load, unload, replace, allocator;
    std::uint32_t diskSize, nativeSize, align, kind;
};
static_assert(sizeof(Binding) == 0x40);
struct CommonPak
{
    std::int32_t handle;
    bool unloading;
    char name[260];
    const char *wanted;
};
static_assert(sizeof(CommonPak) == 0x118 && offsetof(CommonPak, name) == 5 &&
              offsetof(CommonPak, wanted) == 0x110);

struct Engine
{
    using Load = std::int32_t (*)(const char *, void *, int, int);
    using Unload = void (*)(std::int32_t);
    static constexpr int freed = 0, loaded = 9, failed = 13, invalid = 14;

    Load load = nullptr;
    Unload unload = nullptr;
    void *allocator = nullptr, *frame = nullptr;
    bool *finished = nullptr;
    CommonPak *common = nullptr;
    std::size_t commonCount = 0;
    std::uint64_t registry = 0, slots = 0;
    std::uint32_t guidMask = 0, slotMask = 0, slotStride = 0;

    std::int32_t status(std::int32_t handle) const
    {
        const auto at = slots + std::uint64_t(std::uint32_t(handle) & slotMask) * slotStride;
        return peek<std::int32_t>(at) == handle ? peek<std::int32_t>(at + 4).value_or(freed) : freed;
    }
    std::uint64_t newest() const
    {
        std::uint64_t out = 0;
        for (std::uint32_t i = 0; i <= slotMask; ++i)
            if (const auto at = slots + std::uint64_t(i) * slotStride; peek<std::int32_t>(at + 4) == loaded)
                out = std::max(out, peek<std::uint64_t>(at + 0x58).value_or(0));
        return out;
    }
    live::EngineType type(std::uint32_t type) const
    {
        const auto slot = ((type * 0x1020601u) >> 24) & 0x3f;
        const auto b = peek<Binding>(registry + slot * sizeof(Binding));
        if (!b || b->type != type || !b->kind)
            return {};
        return {true, b->version, b->load != 0, b->replace != 0};
    }
    bool isLive(std::uint64_t guid) const
    {
        for (std::uint64_t i = 0; i <= guidMask; ++i)
        {
            const auto entry = registry + 0x1000 + ((guid + i) & guidMask) * 0x20;
            const auto key = peek<std::uint64_t>(entry);
            if (!key || !*key)
                return false;
            if (*key == guid)
                return peek<std::uint64_t>(entry + 0x10).value_or(0) != 0;
        }
        return false;
    }
    // The next frame of the engine unloads a package, so everything loaded after it has to go first.
    bool unloadsNext() const
    {
        return std::any_of(common, common + commonCount, [](const CommonPak &pak) {
            return pak.unloading || (pak.name[0] && pak.wanted && std::strcmp(pak.name, pak.wanted) != 0);
        });
    }
} engine;

// ---- The thread that watches and packs ----

struct Batch
{
    std::uint64_t generation = 0;
    bool nothingInUse = false;
    std::vector<live::Staged> paks;
};
struct Request
{
    enum class Kind
    {
        all,     // everything, for a new map
        missing, // what lacked something it uses
        without  // `staged` again, without the assets in `guids`
    } kind = Kind::all;
    std::uint64_t generation = 0;
    bool nothingInUse = false;
    live::Staged staged;
    std::set<std::uint64_t> guids, lacking;
};

class Worker
{
  public:
    void start(live::Config config, const fs::path &packer, const fs::path &cache, bool assets)
    {
        config_ = std::move(config);
        assets_ = assets;
        stager_ = std::make_unique<live::Stager>(config_, packer, cache,
                                                 live::text(cache.lexically_relative(gameRoot)), log);
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        watch(gameRoot / "mods");
        for (const auto &root : config_.roots)
            watch(gameRoot / root);
        rescan(); // before the engine opens its first file through the hooks
        std::thread([this] { loop(); }).detach();
    }
    void ask(Request request)
    {
        {
            const std::lock_guard lock(mutex_);
            requests_.push_back(std::move(request));
            ++working_;
        }
        SetEvent(wake_);
    }
    std::optional<Batch> take()
    {
        const std::lock_guard lock(mutex_);
        if (batches_.empty())
            return std::nullopt;
        auto out = std::move(batches_.front());
        batches_.pop_front();
        return out;
    }
    bool busy()
    {
        const std::lock_guard lock(mutex_);
        return working_ || !batches_.empty();
    }
    std::atomic<std::uint64_t> generation = 0;

  private:
    // From root number to the assets it supplies.
    using Supply = std::vector<std::vector<live::LooseAsset>>;

    void watch(const fs::path &folder)
    {
        const auto change = FindFirstChangeNotificationW(folder.c_str(), TRUE,
                                                         FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                                             FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (change == INVALID_HANDLE_VALUE)
            return fail(live::text(folder) + " is not watched for changes, Windows error " +
                       std::to_string(GetLastError()));
        std::thread([this, change] {
            while (WaitForSingleObject(change, INFINITE) == WAIT_OBJECT_0)
            {
                SetEvent(changed_);
                if (!FindNextChangeNotification(change))
                    return fail("a folder is no longer watched, Windows error " + std::to_string(GetLastError()));
            }
        }).detach();
    }
    void loop()
    {
        const HANDLE events[] = {wake_, changed_};
        for (;;)
        {
            const auto event = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            try
            {
                if (event == WAIT_OBJECT_0)
                    while (auto request = next())
                        serve(*request);
                else if (event == WAIT_OBJECT_0 + 1)
                {
                    // A program that saves writes more than 1 time; wait until the folder is quiet.
                    while (WaitForSingleObject(changed_, settle) == WAIT_OBJECT_0)
                        ;
                    edited();
                }
            }
            catch (const std::exception &error)
            {
                fail(std::string("loose files were not updated: ") + error.what());
            }
        }
    }
    std::optional<Request> next()
    {
        const std::lock_guard lock(mutex_);
        if (requests_.empty())
            return std::nullopt;
        auto out = std::move(requests_.front());
        requests_.pop_front();
        return out;
    }
    void serve(const Request &request)
    {
        Batch batch{request.generation, request.nothingInUse, {}};
        try
        {
            if (request.kind == Request::Kind::all)
            {
                rescan();
                lacking_.clear();
                batch.paks = stage(supply_, false);
            }
            else if (request.kind == Request::Kind::missing)
            {
                Supply again(supply_.size());
                for (std::size_t i = 0; i < supply_.size(); ++i)
                    for (const auto &asset : supply_[i])
                        if (lacking_.contains(asset.key))
                            again[i].push_back(asset);
                lacking_.clear();
                batch.paks = stage(again, true);
            }
            else
                batch.paks = without(request);
        }
        catch (const std::exception &error)
        {
            fail(std::string("loose assets were not packed: ") + error.what());
        }
        for (const auto &pak : batch.paks)
            used_.insert(pak.path);
        if (request.kind == Request::Kind::all && request.generation)
            stager_->clean(used_); // the first map of this start has shown which older packages are still used
        const std::lock_guard lock(mutex_);
        --working_;
        if (!batch.paks.empty())
            batches_.push_back(std::move(batch));
    }
    std::vector<live::Staged> without(const Request &request)
    {
        const auto root = std::find_if(roots_.begin(), roots_.end(),
                                       [&](const live::Root &item) { return item.id == request.staged.root; });
        if (root == roots_.end())
            return {};
        for (const auto &asset : stager_->owners(*root, request.staged, request.lacking))
            lacking_.insert(asset.key);
        const auto out = stager_->owners(*root, request.staged, request.guids);
        auto left = request.staged.assets;
        std::erase_if(left, [&](const live::LooseAsset &asset) {
            return std::find(out.begin(), out.end(), asset) != out.end();
        });
        if (left.size() == request.staged.assets.size())
        {
            fail(request.staged.root + ": the loose files of the rejected assets were not found, so this package is " +
                "not loaded");
            return {};
        }
        return left.empty() ? std::vector<live::Staged>() : complete(stager_->stage(*root, left, true));
    }
    std::vector<live::Staged> stage(const Supply &supply, bool edit)
    {
        std::vector<live::Staged> out;
        for (std::size_t i = 0; i < supply.size(); ++i)
            for (auto &pak : stager_->stage(roots_[i], supply[i], edit))
                out.push_back(std::move(pak));
        return complete(std::move(out));
    }
    // Without the packages whose stream files the engine would not find where the SDK looks for them.
    std::vector<live::Staged> complete(std::vector<live::Staged> paks) const
    {
        std::erase_if(paks, [&](const live::Staged &pak) {
            for (const auto &stream : pak.info.streams)
            {
                std::error_code ignored;
                if (fs::is_regular_file(stream, ignored) ||
                    std::any_of(roots_.begin(), roots_.end(), [&](const live::Root &root) {
                        return root.mod && fs::is_regular_file(root.path / stream, ignored);
                    }))
                    continue;
                log(pak.root + ": " + live::text(pak.path.filename()) +
                    (pak.assets.size() == 1 ? " of " + pak.assets[0].path : std::string()) +
                    " is not loaded, because its stream file " + stream + " is in no enabled mod or the game folder");
                return true;
            }
            return false;
        });
        return paks;
    }
    // Reads the folders again and tells the hooks which files are loose.
    void rescan()
    {
        roots_ = live::findRoots(gameRoot, config_.roots, log);
        live::readFeatures(config_, roots_, log);
        if (const auto on = std::string("loose files ") + (config_.files ? "on" : "off") + ", asset types " +
                            std::to_string(config_.types.size());
            on != features_)
            log("turned on by the enabled mods: " + (features_ = on));
        auto names = std::make_shared<Names>();
        std::map<std::string, std::string> suppliers;
        supply_.assign(roots_.size(), {});
        for (std::size_t i = 0; i < roots_.size(); ++i)
        {
            live::scan(roots_[i], log);
            for (const auto &[name, state] : roots_[i].files)
                if (config_.files && !config_.isManaged(name))
                    names->insert(name);
            if (!assets_)
                continue;
            for (auto &asset : live::findAssets(config_, roots_[i], log))
                if (const auto [first, added] = suppliers.emplace(asset.key, roots_[i].id); added)
                    supply_[i].push_back(std::move(asset));
                else if (!conflicts_.contains(asset.key + '\n' + roots_[i].id))
                {
                    conflicts_.insert(asset.key + '\n' + roots_[i].id);
                    log(roots_[i].id + ": " + asset.path + " is not used, because " + first->second +
                        " supplies it first");
                }
        }
        const auto before = looseFiles.load();
        if (!before || before->size() != names->size())
            log("loose files " + std::to_string(names->size()) + " in " + std::to_string(roots_.size()) +
                " folders, loose assets " + std::to_string(suppliers.size()));
        looseFiles.store(std::move(names));
    }
    void edited()
    {
        const auto oldRoots = std::move(roots_);
        const auto oldSupply = std::move(supply_);
        rescan();
        if (!assets_)
            return;
        std::map<std::string, std::string> before; // asset to the root that supplied it
        for (std::size_t i = 0; i < oldSupply.size(); ++i)
            for (const auto &asset : oldSupply[i])
                before.emplace(asset.key, oldRoots[i].id);
        Supply again(supply_.size());
        bool any = false;
        for (std::size_t i = 0; i < roots_.size(); ++i)
        {
            const auto old = std::find_if(oldRoots.begin(), oldRoots.end(),
                                          [&](const live::Root &root) { return root.id == roots_[i].id; });
            std::set<std::string> changed;
            for (const auto &[name, state] : roots_[i].files)
                if (old == oldRoots.end() || !old->files.contains(name) || old->files.at(name) != state)
                    changed.insert(name);
            if (old != oldRoots.end())
                for (const auto &[name, state] : old->files)
                    if (!roots_[i].files.contains(name))
                        changed.insert(name);
            if (!changed.empty())
                again[i] = live::affected(supply_[i], roots_[i], changed);
            for (const auto &asset : supply_[i])
            {
                const auto from = before.find(asset.key);
                if ((from == before.end() || from->second != roots_[i].id) &&
                    std::find(again[i].begin(), again[i].end(), asset) == again[i].end())
                    again[i].push_back(asset);
                if (from != before.end())
                    before.erase(from);
            }
            any = any || !again[i].empty();
        }
        for (const auto &[key, root] : before)
            log(root + ": " + key + " was removed; the original returns at the next map change");
        if (!any)
            return;
        Batch batch{generation, false, stage(again, true)};
        for (const auto &pak : batch.paks)
            used_.insert(pak.path);
        const std::lock_guard lock(mutex_);
        if (!batch.paks.empty())
            batches_.push_back(std::move(batch));
    }

    static constexpr DWORD settle = 100; // milliseconds without a change after which a save is complete
    live::Config config_;
    bool assets_ = false;
    std::unique_ptr<live::Stager> stager_;
    HANDLE wake_ = nullptr, changed_ = nullptr;
    std::vector<live::Root> roots_;
    Supply supply_;
    std::set<std::string> lacking_, conflicts_;
    std::string features_;
    std::set<fs::path> used_;
    std::mutex mutex_;
    std::deque<Request> requests_;
    std::deque<Batch> batches_;
    std::size_t working_ = 0;
} worker;

// ---- Loading, on the engine's main thread ----

class Loader
{
  public:
    void prepare() { worker.ask({Request::Kind::all, worker.generation, true, {}, {}, {}}); }
    void begin()
    {
        if (begun_)
            worker.ask({Request::Kind::missing, worker.generation, false, {}, {}, {}});
        begun_ = true;
    }
    // Nothing more can be loaded until a file changes.
    bool busy() { return loading_ || !queue_.empty() || worker.busy(); }
    void pump()
    {
        for (;;)
        {
            if (loading_ && !arrived())
                return;
            if (!queue_.empty())
            {
                load(std::move(queue_.front()));
                queue_.pop_front();
                if (loading_)
                    return;
                continue;
            }
            auto batch = worker.take();
            if (!batch)
                return;
            if (batch->generation == worker.generation)
                accept(*batch);
        }
    }
    bool begun() const { return begun_; }
    // Call every frame until it returns true.
    bool unloadAll()
    {
        if (loading_ && !arrived())
            return false;
        queue_.clear();
        if (!unloading_)
        {
            for (auto pak = loaded_.rbegin(); pak != loaded_.rend(); ++pak)
                engine.unload(*pak);
            unloading_ = true;
        }
        if (std::any_of(loaded_.begin(), loaded_.end(),
                        [](std::int32_t handle) { return engine.status(handle) != Engine::freed; }))
            return false;
        if (!loaded_.empty())
            log("unloaded " + std::to_string(loaded_.size()) + " loose packages for the map change");
        loaded_.clear();
        unloading_ = begun_ = false;
        ++worker.generation;
        prepare();
        return true;
    }

  private:
    void accept(Batch &batch)
    {
        std::vector<const live::PakInfo *> infos;
        for (const auto &pak : batch.paks)
            infos.push_back(&pak.info);
        const auto plan = live::plan(
            infos, [](std::uint32_t type) { return engine.type(type); },
            [](std::uint64_t guid) { return engine.isLive(guid); }, batch.nothingInUse);
        for (std::size_t i = 0; i < batch.paks.size(); ++i)
        {
            if (plan.problems[i].empty())
                continue;
            Request request{Request::Kind::without, batch.generation, batch.nothingInUse, batch.paks[i], {}, {}};
            for (const auto &problem : plan.problems[i])
            {
                fail(batch.paks[i].root + ": " + nameOf(batch.paks[i], problem.guid) + " is not loaded now: " +
                    problem.why);
                request.guids.insert(problem.guid);
                if (problem.kind == live::Problem::Kind::missing)
                    request.lacking.insert(problem.guid);
            }
            worker.ask(std::move(request));
        }
        // The engine uses the newest copy of an asset, and the first mod has to win, so times rise from last to first.
        auto newest = std::max(engine.newest(), newest_);
        std::vector<std::size_t> order = plan.order;
        std::sort(order.begin(), order.end(), std::greater<>());
        for (const auto i : order)
        {
            auto &pak = batch.paks[i];
            if (pak.info.created <= newest)
            {
                try
                {
                    live::setCreated(pak.path, newest + 1);
                    pak.info.created = newest + 1;
                }
                catch (const std::exception &error)
                {
                    fail(std::string("an older copy of these assets can stay in use: ") + error.what());
                }
            }
            newest = std::max(newest, pak.info.created);
        }
        newest_ = newest;
        for (const auto i : plan.order)
            queue_.push_back(std::move(batch.paks[i]));
    }
    static std::string nameOf(const live::Staged &pak, std::uint64_t guid)
    {
        for (const auto &asset : pak.assets)
            if (rsr::string_to_guid(asset.path) == guid)
                return asset.path;
        char out[32];
        std::snprintf(out, sizeof(out), "asset 0x%016llx", guid);
        return out;
    }
    void load(live::Staged pak)
    {
        std::error_code ignored;
        const auto relative = pak.path.lexically_relative(gameRoot);
        const auto name = (fs::equivalent(fs::current_path(ignored), gameRoot, ignored) ? relative : pak.path).string();
        if (name.size() >= sizeof(CommonPak::name))
            return fail(pak.root + ": not loaded, because the path is longer than the engine can open: " + name);
        const auto handle = engine.load(name.c_str(), engine.allocator, 4, 0);
        if (handle == -1)
            return fail(pak.root + ": not loaded, because the engine has no free package slot. Change the map to " +
                       "free those of earlier edits");
        loading_.emplace(handle, std::move(pak));
    }
    bool arrived()
    {
        const auto status = engine.status(loading_->first);
        const auto &pak = loading_->second;
        const auto what = pak.root + ": " + std::to_string(pak.info.assets.size()) + " assets" +
                          (pak.assets.size() == 1 ? " of " + pak.assets[0].path : std::string());
        if (status == Engine::loaded)
        {
            log(what + " loaded");
            loaded_.push_back(loading_->first);
        }
        else if (status == Engine::failed || status == Engine::invalid || status == Engine::freed)
            fail(what + " failed to load, engine status " + std::to_string(status));
        else
            return false;
        loading_.reset();
        return true;
    }

    bool begun_ = false, unloading_ = false;
    std::uint64_t newest_ = 0;
    std::optional<std::pair<std::int32_t, live::Staged>> loading_;
    std::deque<live::Staged> queue_;
    std::vector<std::int32_t> loaded_;
} loader;

void (*originalFrame)() = nullptr;
// The engine calls this every frame. `finished` turns true when a map's packages are in; the game goes on to use
// them after that, so loose assets are loaded before the game sees it.
void frame()
{
    static bool holding = false;
    if (stopping && !holding)
        return originalFrame();
    if (holding)
    {
        loader.pump();
        if (loader.busy())
            return;
        holding = false;
        if (!engine.unloadsNext())
        {
            *engine.finished = true;
            return;
        }
    }
    if (!*engine.finished && loader.begun() && engine.unloadsNext() && !loader.unloadAll())
        return;
    const bool before = *engine.finished;
    originalFrame();
    if (!before && *engine.finished)
    {
        loader.begin();
        *engine.finished = false;
        holding = true;
    }
    else if (*engine.finished && loader.begun())
        loader.pump();
}

// ---- Start ----

bool resolve(const live::Code &code, std::uint64_t image, void *files, bool &assets)
{
    std::map<std::string_view, std::uint64_t> at;
    for (const auto &pattern : live::patterns)
        if (const auto found = code.find(pattern.bytes))
            at[pattern.name] = image + *found;
        else
            fail(std::string("not in this game exactly once: ") + pattern.name);
    const auto has = [&](std::initializer_list<const char *> names) {
        return std::all_of(names.begin(), names.end(), [&](const char *name) { return at.contains(name); });
    };
    // The address a relative operand means; `end` is where its instruction ends.
    const auto target = [&](const char *name, int operand, int end) {
        std::int32_t value;
        std::memcpy(&value, reinterpret_cast<const void *>(at[name] + operand), sizeof(value));
        return at[name] + end + value;
    };
    const auto value = [&](const char *name, int operand) {
        std::uint32_t out;
        std::memcpy(&out, reinterpret_cast<const void *>(at[name] + operand), sizeof(out));
        return out;
    };
    const bool ordinary = has({"read from VPK", "read from cache", "read KeyValues"});
    if (ordinary)
    {
        constexpr std::size_t mountedVpkSlot = 75;
        originalReadVpk = reinterpret_cast<ReadVpk>(at["read from VPK"]);
        originalReadCache = reinterpret_cast<ReadCache>(at["read from cache"]);
        originalReadKeyValues = reinterpret_cast<ReadKeyValues>(at["read KeyValues"]);
        originalMountedVpk = reinterpret_cast<MountedVpk>((*static_cast<void ***>(files))[mountedVpkSlot]);
    }
    assets = has({"pak load call", "pak unload call", "pak frame", "paks finished flag", "common paks", "asset lookup",
                  "pak slots"});
    if (assets)
    {
        engine.allocator = reinterpret_cast<void *>(target("pak load call", 3, 7));
        engine.load = reinterpret_cast<Engine::Load>(target("pak load call", 15, 19));
        engine.unload = reinterpret_cast<Engine::Unload>(target("pak unload call", 1, 5));
        engine.frame = reinterpret_cast<void *>(at["pak frame"]);
        engine.finished = reinterpret_cast<bool *>(target("paks finished flag", 2, 7));
        // The loop over the packages starts with the wanted and the loaded name of the first, and ends with a count.
        const auto first = target("common paks", 3, 7) - offsetof(CommonPak, wanted);
        engine.common = reinterpret_cast<CommonPak *>(first);
        engine.commonCount = value("common paks", 0x57) & 0xff;
        engine.registry = target("asset lookup", 5, 9);
        engine.guidMask = value("asset lookup", 11);
        engine.slots = target("pak slots", 19, 23);
        engine.slotMask = value("pak slots", 5);
        engine.slotStride = value("pak slots", 12);
        if (target("common paks", 15, 19) != first + offsetof(CommonPak, name))
        {
            fail("the engine's list of packages has another layout");
            assets = false;
        }
        originalFrame = reinterpret_cast<void (*)()>(engine.frame);
    }
    return ordinary;
}
bool attach(bool ordinary, bool assets)
{
    LONG error = DetourTransactionBegin();
    std::vector<std::pair<const char *, const void *>> wanted;
    const auto add = [&](const char *name, auto &original, auto hook) {
        wanted.emplace_back(name, reinterpret_cast<const void *>(original));
        if (error == NO_ERROR)
            error = DetourAttach(&reinterpret_cast<void *&>(original), reinterpret_cast<void *>(hook));
    };
    if (error == NO_ERROR)
        error = DetourUpdateThread(GetCurrentThread());
    if (ordinary)
    {
        add("read from VPK", originalReadVpk, &hookedReadVpk);
        add("read from cache", originalReadCache, &hookedReadCache);
        add("mounted VPK", originalMountedVpk, &hookedMountedVpk);
        add("read KeyValues", originalReadKeyValues, &hookedReadKeyValues);
    }
    if (assets)
        add("pak frame", originalFrame, &frame);
    if (error == NO_ERROR)
        error = DetourTransactionCommit();
    else
        DetourTransactionAbort();
    for (const auto &[name, place] : wanted)
        if (error == NO_ERROR)
            plugin_output::hook_set(name, place);
        else
            plugin_output::hook_failed(name, place, "Detours error " + std::to_string(error));
    if (error != NO_ERROR)
        fail("the game functions could not be hooked, error " + std::to_string(error));
    return error == NO_ERROR;
}
fs::path executablePath()
{
    std::wstring path(32768, L'\0'); // the longest path Windows has
    path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
    return fs::path(path);
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkName)
{
    try
    {
        plugin_output::start("ResourceLiveContent");
        const auto executable = executablePath();
        gameRoot = executable.parent_path();
        logPath = gameRoot / "platform" / "ResourceLiveContent.log";
        // Open files and threads inside a hook can outlive an unload, so the code stays mapped.
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<const wchar_t *>(&frame), &self))
        {
            fail("not started: the plugin could not keep itself loaded");
            return false;
        }
        using GetFactory = const Factory *(*)();
        const auto sdk = GetModuleHandleA(sdkName);
        const auto getFactory = sdk ? reinterpret_cast<GetFactory>(GetProcAddress(sdk, "GetFactorySystem")) : nullptr;
        const auto factory = getFactory ? getFactory() : nullptr;
        if (!factory || std::string_view(factory->GetVersion()) != "VFactorySystem002")
        {
            fail("not started: this SDK has another plugin interface");
            return false;
        }
        const auto files = factory->GetFactory("VFileSystem017");
        if (!files)
        {
            fail("not started: the game's filesystem was not found");
            return false;
        }
        if (std::wstring_view(GetCommandLineW()).find(L"-modsystem_disable") != std::wstring_view::npos)
        {
            log("not started: mods are turned off for this start");
            return false;
        }
        // Not beside the plugin: the SDK loads every DLL in its plugin folder and the folders in it.
        const auto folder = gameRoot / "platform" / "live_content";
        auto config = live::readConfig(folder / "live_content.json");
        bool assets = false;
        const bool ordinary =
            resolve(live::Code(executable), reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr)), files, assets);
        log(std::string("loose files before VPK copies: ") + (ordinary ? "on" : "OFF") + ", loose assets: " +
            (assets ? "on" : "OFF"));
        if (!ordinary && !assets)
            return false;
        const auto packer = (folder / config.packer).lexically_normal();
        if (assets && !fs::is_regular_file(packer))
            fail("source files cannot be packed, only finished packages load: " + live::text(packer) + " is missing");
        const auto cache = (folder / config.cache).lexically_normal();
        worker.start(std::move(config), packer, cache, assets);
        if (!attach(ordinary, assets))
            return false;
        plugin_output::value("loose_files", [] {
            const auto names = looseFiles.load();
            return std::to_string(names ? names->size() : 0);
        });
        plugin_output::value("loose_assets", assets ? "on" : "off");
        if (assets)
            loader.prepare();
        return true;
    }
    catch (const std::exception &error)
    {
        fail(std::string("not started: ") + error.what());
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    stopping = true;
    plugin_output::stop();
    return true;
}
