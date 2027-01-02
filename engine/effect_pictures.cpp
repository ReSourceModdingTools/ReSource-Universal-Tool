// The shared source of effect pictures for lists: what is on disk is read, the rest is drawn by 1 thread with 1 device,
// what is on screen first. The device, packages and textures go as soon as there is nothing left to draw.
#include "engine/effect_thumbnails.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/replace_file.hpp"
#include "foundation/resource_pool.hpp"
#include "foundation/runtime_settings.hpp"
#include "engine/map_asset_preview.hpp"
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <thread>
#include <unordered_map>

namespace rsr::ui
{
namespace
{
using Clock = std::chrono::steady_clock;
// Part of every record: raise it when the renderer draws effects differently, and every picture is made again.
constexpr unsigned kRevision = 1;
constexpr auto kIdle = std::chrono::seconds(3); // without work before the device and the packages are given back
constexpr std::size_t kAhead = 64;              // effects off screen whose packages are opened together

struct Known
{
    EffectPictureKind kind = EffectPictureKind::Failed;
    fs::path file; // of a drawn one
    ThumbKey key = 0;
    std::string reason;
};
struct Entry
{
    std::string effect;
    fs::path package;
    std::optional<Known> known;
    std::uint64_t asked = 0;      // the last frame that showed it
    std::uint64_t checked = 0;    // the index version it was last compared with; 0 = never
    bool redraw = false;          // the file on disk turned out to be unreadable
};
struct Work
{
    std::string id, effect;
    fs::path package;
    bool redraw = false;
};
std::string id_of(const std::string &effect, const fs::path &package)
{
    return package.empty() ? lower(effect) : lower(effect) + '|' + lower(path_text(package));
}
const fs::path &folder()
{
    static const auto pictures = cache_folder(L"effect-pictures");
    return pictures;
}
// A file's version: its path, size and time.
std::uint64_t file_version(const fs::path &file)
{
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    return thumb_key(path_text(file) + '|' + std::to_string(ec ? 0 : size), thumb_key_file(file));
}
// What the disk says about an effect. A text file per effect, beside its picture.
struct Record
{
    unsigned revision = 0;
    int kind = 0;
    std::uint64_t holders = 0;   // the packages the index finds the effect in, and their versions
    std::uint64_t installed = 0; // everything installed, for effects without a picture: what they lack may arrive
    std::string id, reason, detail;
    std::vector<std::pair<std::uint64_t, fs::path>> packages; // what the picture was drawn from
};
std::string one_line(std::string text)
{
    std::ranges::replace_if(text, [](unsigned char c) { return c < 32; }, ' ');
    return text;
}
std::optional<Record> read_record(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    Record r;
    std::string line;
    if (!in || !std::getline(in, line) ||
        !(std::istringstream(line) >> r.revision >> r.kind >> r.holders >> r.installed) || !std::getline(in, r.id) ||
        !std::getline(in, r.reason) || !std::getline(in, r.detail))
        return {};
    while (std::getline(in, line))
    {
        std::istringstream row(line);
        std::uint64_t version = 0;
        if (!(row >> version) || row.get() != ' ' || !std::getline(row, line))
            return {};
        r.packages.emplace_back(version, path_utf8(line));
    }
    return r;
}
void write_record(const fs::path &file, const Record &r)
{
    std::string text = std::to_string(r.revision) + ' ' + std::to_string(r.kind) + ' ' + std::to_string(r.holders) + ' ' +
                       std::to_string(r.installed) + '\n' + one_line(r.id) + '\n' + one_line(r.reason) + '\n' +
                       one_line(r.detail) + '\n';
    for (const auto &[version, package] : r.packages)
        text += std::to_string(version) + ' ' + path_text(package) + '\n';
    replace_file(file, {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}
fs::path file_named(const std::string &id, const char *extension)
{
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(thumb_key(id)));
    return folder() / (std::string(name) + extension);
}
// Under its own name only when it is whole.
void save_picture(const SceneReadback &image, const fs::path &picture)
{
    fs::create_directories(picture.parent_path());
    auto part = picture;
    part += '.' + std::to_string(GetCurrentProcessId());
    save_preview_png(image, part);
    std::error_code ec, gone;
    publish_rename(part, picture, ec);
    if (ec)
    {
        fs::remove(part, gone);
        throw Error(path_text(picture) + ": " + ec.message());
    }
}
// Half the size, each pixel the mean of 4: the size of the largest card.
SceneReadback halved(const SceneReadback &image)
{
    SceneReadback out{image.width / 2, image.height / 2, {}};
    out.rgba.resize(std::size_t(out.width) * out.height * 4);
    const std::size_t pitch = std::size_t(image.width) * 4;
    for (std::size_t y = 0, to = 0; y < out.height; ++y)
        for (std::size_t x = 0; x < out.width; ++x)
            for (std::size_t c = 0; c < 4; ++c, ++to)
            {
                const auto *p = image.rgba.data() + y * 2 * pitch + x * 8 + c;
                out.rgba[to] = std::uint8_t((p[0] + p[4] + p[pitch] + p[pitch + 4] + 2) / 4);
            }
    return out;
}

class Maker
{
    std::mutex mutex;
    std::condition_variable wake;
    std::unordered_map<std::string, Entry> entries;
    std::vector<std::pair<const std::string, Entry> *> shown, before; // asked for in this frame and in the last one
    std::vector<std::string> ahead; // the open list, in its order
    std::size_t ahead_at = 0, ahead_from = 0; // the next one, and where the part being drawn began
    const std::string *ahead_data = nullptr;
    std::uint64_t ahead_frame = 0;
    std::uint64_t frame = 0, version = 0;
    Clock::time_point framed{};
    bool stop = false, parked = false;
    std::string index_failure;
    std::stop_source leave; // ends a wait for the shared job budget
    std::thread thread;

    // ---- The maker thread's own ----
    std::unique_ptr<EffectStillRenderer> renderer;
    std::shared_ptr<const std::vector<Package>> packages; // of the last batch; more are added while cards wait
    std::shared_ptr<const AssetLocator> index;
    std::uint64_t index_version = 0, installed = 0;

    bool waits(const Entry &e) const { return !e.known || e.checked != version || e.redraw; }
    void release()
    {
        renderer.reset();
        packages.reset();
        index.reset();
        index_version = 0;
    }
    // Cards on screen now, else the next ones of the open list.
    std::vector<Work> take(bool &visible)
    {
        std::vector<Work> out;
        visible = true;
        for (const auto *list : {&shown, &before})
            for (const auto *one : *list)
                if (const auto &e = one->second; waits(e) && (list == &shown || e.asked != frame))
                    out.push_back({one->first, e.effect, e.package, e.redraw});
        if (!out.empty())
            return out;
        visible = false;
        // A closed list needs no more pictures.
        if (ahead_frame + 1 < frame || Clock::now() - framed > kIdle)
            return out;
        for (ahead_from = ahead_at; ahead_at < ahead.size() && out.size() < kAhead; ++ahead_at)
        {
            auto id = id_of(ahead[ahead_at], {});
            auto &e = entries[id];
            if (e.effect.empty())
                e.effect = ahead[ahead_at];
            if (waits(e))
                out.push_back({std::move(id), e.effect, {}, e.redraw});
        }
        return out;
    }
    void store(const Work &work, Known known)
    {
        std::lock_guard lock(mutex);
        auto &e = entries[work.id];
        e.known = std::move(known);
        e.checked = index_version;
        e.redraw = false;
    }
    bool interrupted(bool visible)
    {
        std::lock_guard lock(mutex);
        if (stop || parked)
            return true;
        const auto waiting = [&](const auto *one) { return waits(one->second); };
        return !visible && (std::ranges::any_of(shown, waiting) || std::ranges::any_of(before, waiting));
    }
    bool still_wanted(const Work &work, bool visible)
    {
        std::lock_guard lock(mutex);
        const auto e = entries.find(work.id);
        return !visible || (e != entries.end() && e->second.asked + 1 >= frame);
    }
    static Known known_of(const Record &r, const fs::path &picture)
    {
        Known k;
        k.kind = EffectPictureKind(r.kind);
        k.reason = r.reason;
        if (k.kind == EffectPictureKind::Drawn)
        {
            k.file = picture;
            k.key = thumb_key_file(picture);
        }
        return k;
    }
    void batch(const std::vector<Work> &work, bool visible)
    {
        // The names as the packages spell them, and where they are.
        std::vector<std::string> names(work.size());
        std::vector<std::uint64_t> holders(work.size(), 0);
        std::map<fs::path, std::uint64_t> versions;
        const auto version_of = [&](const fs::path &file) {
            auto at = versions.find(file);
            if (at == versions.end())
                at = versions.emplace(file, file_version(file)).first;
            return at->second;
        };
        {
            std::vector<std::string> asked;
            for (const auto &w : work)
                asked.push_back(w.effect);
            index->each_holder(asked, [&](std::size_t n, const fs::path &package, std::string_view asset,
                                          std::string_view type) {
                if (type != "efct" || !work[n].package.empty())
                    return;
                if (names[n].empty())
                    names[n] = asset;
                holders[n] = thumb_key(std::to_string(holders[n]), version_of(package));
            });
            for (std::size_t i = 0; i < work.size(); ++i)
            {
                if (names[i].empty())
                    names[i] = work[i].effect;
                if (!work[i].package.empty())
                    holders[i] = version_of(work[i].package);
            }
        }
        const auto file_of = [](const Work &w, const char *extension) { return file_named(w.id, extension); };
        std::vector<std::size_t> draw;
        for (std::size_t i = 0; i < work.size(); ++i)
        {
            const auto &w = work[i];
            const auto picture = file_of(w, ".png");
            const auto r = w.redraw ? std::nullopt : read_record(file_of(w, ".txt"));
            const bool good = r && r->revision == kRevision && r->id == w.id && r->holders == holders[i] &&
                              (r->kind == int(EffectPictureKind::Drawn) ? fs::exists(picture)
                                                                        : r->installed == installed) &&
                              std::ranges::all_of(r->packages,
                                                  [&](const auto &p) { return version_of(p.second) == p.first; });
            if (good)
                store(w, known_of(*r, picture));
            else
                draw.push_back(i);
        }
        if (draw.empty() || interrupted(visible))
            return;
        std::uint64_t package_bytes = 0;
        for (const auto &[file, unused] : versions)
        {
            std::error_code ec;
            if (const auto size = fs::file_size(file, ec); !ec)
                package_bytes += size;
        }
        if (!visible)
        {
            // A long list would pile up every package of the game: each part starts again from none.
            if (renderer)
                renderer->release_materials();
            packages.reset();
        }
        // An effect of a file that was picked by hand is drawn from that file; the installed game gives the rest.
        std::ranges::stable_sort(draw, {}, [&](std::size_t i) { return work[i].package; });
        for (std::size_t from = 0; from < draw.size();)
        {
            std::size_t to = from + 1;
            while (to < draw.size() && work[draw[to]].package == work[draw[from]].package)
                ++to;
            const auto &own = work[draw[from]].package;
            std::string unread;
            // Drawn within the budget all jobs of RUT share: as much memory as the packages that hold the effects.
            NativeResourceRequest request;
            request.memory_bytes = package_bytes;
            {
                std::lock_guard lock(mutex);
                if (stop || parked)
                    return;
                leave = {};
                request.cancel = leave.get_token();
            }
            std::optional<NativeResourceLease> lease;
            try
            {
                lease.emplace(request);
            }
            catch (const std::exception &)
            {
                if (request.cancel.stop_requested())
                    return;
                throw;
            }
            std::shared_ptr<const std::vector<Package>> set = own.empty() ? packages : nullptr;
            try
            {
                if (!own.empty())
                {
                    auto one = std::make_shared<std::vector<Package>>();
                    one->push_back(map::open_package_file(own));
                    set = std::move(one);
                }
                std::vector<std::string> wanted;
                for (std::size_t k = from; k < to; ++k)
                    wanted.push_back(names[draw[k]]);
                set = map::complete_effect_providers(wanted, set);
                if (own.empty())
                    packages = set;
            }
            catch (const std::exception &e)
            {
                unread = e.what();
            }
            for (std::size_t k = from; k < to; ++k)
            {
                if (interrupted(visible))
                    return;
                const auto &w = work[draw[k]];
                if (!still_wanted(w, visible))
                    continue; // scrolled away
                const auto begun = Clock::now();
                EffectStill still;
                if (unread.empty())
                {
                    if (!renderer)
                        renderer = std::make_unique<EffectStillRenderer>();
                    still = renderer->draw(names[draw[k]], set);
                }
                else
                {
                    still.reason = "The packages of this effect cannot be read.";
                    still.detail = unread;
                }
                if (still.kind != EffectPictureKind::Drawn)
                    load_trace("effect picture: " + names[draw[k]] + ": " + still.reason + ' ' + still.detail);
                Record r{kRevision, int(still.kind), holders[draw[k]], installed, w.id, still.reason, still.detail, {}};
                for (const auto &p : still.packages)
                    r.packages.emplace_back(version_of(p), p);
                store(w, save(r, still, file_of(w, ".png"), file_of(w, ".txt")));
                // Off screen it shares the graphics card with whatever the user is doing.
                if (!visible)
                    rest(Clock::now() - begun);
            }
            from = to;
        }
    }
    static Known save(const Record &r, const EffectStill &still, const fs::path &picture, const fs::path &record)
    {
        try
        {
            if (still.kind == EffectPictureKind::Drawn)
                save_picture(halved(still.image), picture);
            else
                fs::create_directories(record.parent_path());
            write_record(record, r);
            return known_of(r, picture);
        }
        catch (const std::exception &e)
        {
            load_trace(std::string("effect picture not saved: ") + e.what());
            if (still.kind != EffectPictureKind::Drawn)
                return {still.kind, {}, 0, still.reason};
            return {EffectPictureKind::Failed, {}, 0, "The picture of this effect could not be saved on this PC."};
        }
    }
    void rest(Clock::duration time)
    {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, time, [&] { return stop || parked; });
    }
    void run()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        bool held = false;
        auto busy = Clock::now();
        for (;;)
        {
            std::vector<Work> work;
            bool visible = false;
            {
                std::unique_lock lock(mutex);
                if (stop)
                    break;
                if (!parked)
                    work = take(visible);
                if (work.empty())
                {
                    if (held && (parked || Clock::now() - busy > kIdle))
                    {
                        lock.unlock();
                        release();
                        held = false;
                        continue;
                    }
                    if (held)
                        wake.wait_for(lock, kIdle);
                    else
                        wake.wait(lock);
                    continue;
                }
            }
            held = true;
            busy = Clock::now();
            try
            {
                std::string why;
                // The version first: an index that is replaced in between is looked at again.
                const auto now = installed_asset_index_status().version;
                if (!index || index_version != now)
                {
                    index = installed_asset_index(&why);
                    index_version = now;
                    if (index)
                    {
                        const auto stats = index->stats();
                        installed = thumb_key(std::to_string(stats.packages) + '|' + std::to_string(stats.assets),
                                              stats.serialized_bytes);
                    }
                }
                {
                    std::lock_guard lock(mutex);
                    version = index_version;
                    index_failure = index ? std::string{} : why;
                }
                if (index)
                    batch(work, visible);
                else // being read, or there is none until the user picks a game
                {
                    std::unique_lock lock(mutex);
                    wake.wait_for(lock, std::chrono::milliseconds(200), [&] { return stop || parked; });
                }
                if (!visible)
                    take_back(work);
            }
            catch (const std::exception &e)
            {
                // No graphics device, or a disk that does not answer: every card of the batch says so.
                load_trace(std::string("effect pictures: ") + e.what());
                renderer.reset();
                for (const auto &w : work)
                    store(w, {EffectPictureKind::Failed, {}, 0, "Effect pictures cannot be drawn on this PC right now."});
            }
            busy = Clock::now();
        }
        release();
    }
    // A part of the list that was left for a card on screen is taken up again.
    void take_back(const std::vector<Work> &work)
    {
        std::lock_guard lock(mutex);
        for (const auto &w : work)
            if (const auto e = entries.find(w.id); e != entries.end() && waits(e->second))
            {
                ahead_at = ahead_from;
                return;
            }
    }
    void tick() // locked
    {
        const auto now = std::uint64_t(ImGui::GetFrameCount());
        if (now == frame)
            return;
        before = std::move(shown);
        shown.clear();
        if (now != frame + 1)
            before.clear();
        frame = now;
        framed = Clock::now();
        const auto current = installed_asset_index_status().version;
        if (current != version)
        {
            version = current;
            ahead_at = 0;
        }
    }
    void start() // locked
    {
        if (!thread.joinable() && !stop)
            thread = std::thread([this] { run(); });
        wake.notify_all();
    }

  public:
    ~Maker() { shutdown(); }
    EffectPicture picture(const std::string &effect, float side, const fs::path &package)
    {
        EffectPicture out;
        if (effect.empty())
            return out;
        std::optional<Known> known;
        auto id = id_of(effect, package);
        {
            std::lock_guard lock(mutex);
            tick();
            auto &one = *entries.try_emplace(id).first;
            auto &e = one.second;
            if (e.effect.empty())
            {
                e.effect = effect;
                e.package = package;
            }
            if (e.asked != frame)
                shown.push_back(&one);
            e.asked = frame;
            if (waits(e) && !parked)
                start();
            known = e.known;
            if (!known)
            {
                out.reason = index_failure;
                out.pending = out.reason.empty();
                return out;
            }
        }
        if (known->kind != EffectPictureKind::Drawn)
        {
            out.reason = known->reason;
            return out;
        }
        const auto size = side > float(thumb_side(ThumbSize::Small)) ? ThumbSize::Large : ThumbSize::Small;
        out.thumb = thumbnail(known->key, [&] { return ThumbSource{.file = known->file, .label = effect}; }, size);
        out.pending = !out.thumb.ready;
        if (out.thumb.failed)
        {
            // Deleted or damaged since it was looked up.
            thumbnail_invalidate(known->key);
            std::lock_guard lock(mutex);
            auto &e = entries[id];
            e.known.reset();
            e.redraw = true;
            start();
        }
        return out;
    }
    void list(std::span<const std::string> effects)
    {
        std::lock_guard lock(mutex);
        tick();
        ahead_frame = frame;
        if (ahead_data != effects.data() || ahead.size() != effects.size())
        {
            ahead.assign(effects.begin(), effects.end());
            ahead_data = effects.data();
            ahead_at = 0;
        }
        if (ahead_at < ahead.size() && !parked)
            start();
    }
    void hibernate(bool suspend)
    {
        std::lock_guard lock(mutex);
        parked = suspend;
        if (suspend)
            leave.request_stop();
        wake.notify_all();
    }
    void shutdown()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
            leave.request_stop();
        }
        wake.notify_all();
        if (thread.joinable())
            thread.join();
    }
};
Maker &maker()
{
    static Maker m;
    return m;
}
bool used = false; // nobody asked for a picture: nothing to stop
}
EffectPicture effect_picture(const std::string &effect, float side, const fs::path &package)
{
    used = true;
    return maker().picture(effect, side, package);
}
void effect_pictures_ahead(std::span<const std::string> effects)
{
    used = true;
    maker().list(effects);
}
namespace
{
// A name no effect has: '|' stands in none, and here it comes first.
std::string set_id(const std::string &name)
{
    return "|set|" + name;
}
fs::path set_picture(const std::string &name, std::size_t n)
{
    return file_named(set_id(name) + '|' + std::to_string(n), ".png");
}
}
void keep_effect_pictures(const std::string &name, const std::string &about, const std::vector<fs::path> &packages,
                          std::span<const SceneReadback> pictures)
{
    Record r{kRevision, int(EffectPictureKind::Drawn), pictures.size(), 0, set_id(name), {}, about, {}};
    for (const auto &package : packages)
        r.packages.emplace_back(file_version(package), package);
    // No record while its pictures change.
    const auto record = file_named(r.id, ".txt");
    std::error_code ec;
    fs::remove(record, ec);
    for (std::size_t i = 0; i < pictures.size(); ++i)
        save_picture(pictures[i], set_picture(name, i));
    write_record(record, r);
}
std::optional<KeptPictures> kept_effect_pictures(const std::string &name)
{
    const auto r = read_record(file_named(set_id(name), ".txt"));
    if (!r || r->revision != kRevision || r->id != one_line(set_id(name)))
        return {};
    KeptPictures out{r->detail, {}, {}};
    for (const auto &[version, package] : r->packages)
    {
        if (file_version(package) != version)
            return {};
        out.packages.push_back(package);
    }
    std::error_code ec;
    for (std::uint64_t i = 0; i < r->holders; ++i)
        if (out.files.push_back(set_picture(name, std::size_t(i))); !fs::exists(out.files.back(), ec))
            return {};
    return out;
}
std::span<const std::string> installed_effects()
{
    static std::vector<std::string> names;
    static std::uint64_t version = 0, asked = 0;
    static rsr::map::Task<std::vector<std::string>> job;
    if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        version = asked;
        names = job.get();
    }
    if (const auto now = installed_asset_index_status().version; !job.valid() && (now != version || !version))
        if (auto index = installed_asset_index())
        {
            asked = std::max<std::uint64_t>(now, 1);
            // Some 10,000 names in every package of the game.
            job = rsr::map::map_async([index = std::move(index)] {
                auto all = index->names_of_type("efct");
                const auto known = all;
                std::vector<char> spelled(all.size(), 0);
                index->each_holder(known, [&](std::size_t n, const fs::path &, std::string_view asset, std::string_view type) {
                    if (type == "efct" && !std::exchange(spelled[n], char(1)))
                        all[n] = asset;
                });
                return all;
            });
        }
    return names;
}
bool effect_installed(std::string_view effect)
{
    const auto names = installed_effects();
    const auto spell = [](const std::string &name) { return lower(name); };
    const auto name = lower(std::string(effect));
    const auto at = std::ranges::lower_bound(names, name, {}, spell);
    return at != names.end() && lower(*at) == name;
}
void apply_effect_picture(ThumbCard &card, const EffectPicture &picture)
{
    apply_thumb(card, picture.thumb);
    card.aspect = 1;
    card.reason = picture.thumb.ready ? nullptr : picture.pending ? "Loading..." : picture.reason.c_str();
}
void effect_pictures_hibernate(bool suspend)
{
    maker().hibernate(suspend); // also before the first picture is asked for: it must not start while the page rests
}
void effect_pictures_shutdown()
{
    if (used)
        maker().shutdown();
}
}
