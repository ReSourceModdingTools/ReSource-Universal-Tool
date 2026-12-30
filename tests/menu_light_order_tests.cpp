// Runs the Menu Light plugin and a second plugin that gives files (tests/menu_light_order_other.cpp) in a small stand-in
// of the engine's file system, in both load orders, with the map in a VPK, loose, and in the other plugin.
// menu_light_order_tests <mod with a menu light> <maps folder>
// Every open must give what formats/scene_light_merge.cpp makes, everything else must stay as it is, and a map that
// cannot take the light must be opened as it is.
#define engine_files files_of_menu_light
#include "foundation/engine_files.cpp"
#include "plugins/menu_light/menu_light.cpp"
#include <iostream>

extern std::map<std::string, std::vector<std::uint8_t>> otherFiles;
void attachOther(const std::map<std::string_view, std::uint64_t> &places, const std::string &root);
std::uint64_t failuresOfOther();

namespace
{
using Files = std::map<std::string, Bytes>;
Files vpk;
std::string disk; // folder of the loose files
int failures = 0;

// Slot order of the engine's CStdFilesystemFile.
struct EngineFile
{
    virtual ~EngineFile() = default;
    virtual void setbufsize(unsigned) {}
    virtual void close() {}
    virtual void seek(std::int64_t to, int) { place = std::size_t(to); }
    virtual std::int64_t tell() { return std::int64_t(place); }
    virtual int eof() { return 0; }
    virtual std::size_t read(void *to, std::size_t, std::size_t size)
    {
        const auto count = (std::min)(size, data.size() - place);
        std::memcpy(to, data.data() + place, count);
        place += count;
        return count;
    }
    Bytes data;
    std::size_t place = 0;
};
struct Handle
{
    std::unique_ptr<EngineFile> file;
    std::int64_t size = 0;
};
template <int Id, class R, class... A> struct Function
{
    inline static R (*top)(A...) = nullptr;
    static R entry(A... a) { return top(a...); }
    static std::uint64_t reset(R (*own)(A...))
    {
        top = own;
        detourTops[reinterpret_cast<void *>(&entry)] = &reinterpret_cast<void *&>(top);
        return reinterpret_cast<std::uint64_t>(&entry);
    }
};
using Open = Function<0, void *, void *, const char *, const char *, unsigned, const char *, char **>;
using Vpk = Function<1, void *, void *, void *, const char *>;
using Disk = Function<2, void *, void *, const char *, const char *, unsigned, std::int64_t *>;
using Size = Function<3, std::int64_t, void *, void *, const char *, void *>;
using StatF = Function<4, int, void *, const char *, struct _stat64i32 *>;
using Cache = Function<5, bool, void *, const char *, void *>;
using Time = Function<6, std::int64_t, BaseFiles *, const char *, const char *>;
using Async = Function<7, int, const char *, int, std::size_t *>;

void *engineOpen(void *self, const char *name, const char *options, unsigned flags, const char *, char **)
{
    std::uint8_t entry[0x48]{};
    Vpk::entry(self, entry, name);
    auto handle = std::make_unique<Handle>();
    std::int32_t index;
    std::memcpy(&index, entry, 4);
    if (index != -1)
    {
        handle->file = std::make_unique<EngineFile>();
        handle->file->data = vpk.at(name);
        handle->size = std::int64_t(vpk.at(name).size());
        return handle.release();
    }
    handle->file.reset(static_cast<EngineFile *>(Disk::entry(self, (disk + "/" + name).c_str(), options, flags, &handle->size)));
    return handle->file ? handle.release() : nullptr;
}
void *engineVpk(void *, void *result, const char *name)
{
    const std::int32_t index = vpk.contains(name) ? 0 : -1;
    std::memcpy(result, &index, 4);
    return result;
}
void *engineDisk(void *, const char *place, const char *, unsigned, std::int64_t *size)
{
    std::error_code gone;
    if (!fs::is_regular_file(place, gone))
        return nullptr;
    auto file = std::make_unique<EngineFile>();
    file->data.resize(std::size_t(fs::file_size(place)));
    std::ifstream(place, std::ios::binary).read(reinterpret_cast<char *>(file->data.data()), std::streamsize(file->data.size()));
    *size = std::int64_t(file->data.size());
    return file.release();
}
std::int64_t engineSize(void *, void *, const char *name, void *)
{
    std::error_code gone;
    if (const auto found = vpk.find(name); found != vpk.end())
        return std::int64_t(found->second.size());
    const auto size = fs::file_size(disk + "/" + name, gone);
    return gone ? -1 : std::int64_t(size);
}
std::int64_t engineRead(void *, void *to, std::int64_t size, void *handle)
{
    return std::int64_t(static_cast<Handle *>(handle)->file->read(to, std::size_t(size), std::size_t(size)));
}
void engineClose(void *, void *handle) { delete static_cast<Handle *>(handle); }
std::int64_t engineLength(void *, void *handle) { return static_cast<Handle *>(handle)->size; }
void *baseTable[8]{reinterpret_cast<void *>(&engineRead), nullptr, nullptr, reinterpret_cast<void *>(&engineClose), nullptr, nullptr,
                   nullptr, reinterpret_cast<void *>(&engineLength)};
struct
{
    void *first = nullptr;
    void **base = baseTable;
} engine;

std::optional<Bytes> open(const std::string &name)
{
    const auto handle = static_cast<Handle *>(Open::entry(&engine, name.c_str(), "rb", 0, "GAME", nullptr));
    if (!handle)
        return std::nullopt;
    Bytes out(std::size_t(handle->size));
    engineRead(nullptr, out.data(), handle->size, handle);
    engineClose(nullptr, handle);
    return out;
}
void expect(bool ok, const std::string &what)
{
    if (!ok)
        ++failures, std::cout << "FAIL " << what << '\n';
}
std::uint64_t failuresOfLight()
{
    std::uint64_t out = 0;
    for (const auto &route : engine_files::routes)
        out += route.failed;
    return out;
}
void start(bool lightFirst)
{
    const std::map<std::string_view, std::uint64_t> places{
        {"open", Open::reset(&engineOpen)},
        {"read from VPK", Vpk::reset(&engineVpk)},
        {"open on disk", Disk::reset(&engineDisk)},
        {"size per path", Size::reset(&engineSize)},
        {"stat", StatF::reset([](void *, const char *, struct _stat64i32 *) { return -1; })},
        {"read from cache", Cache::reset([](void *, const char *, void *) { return true; })},
        {"file time", Time::reset([](BaseFiles *, const char *, const char *) { return std::int64_t(1); })},
        {"open async", Async::reset([](const char *, int, std::size_t *) { return 0; })}};
    if (!lightFirst)
        attachOther(places, mod_packages::rootKey(disk));
    at = places;
    roots = {mod_packages::rootKey(disk)};
    litMap = nullptr;
    fileSystem = nullptr;
    serve(lightSource());
    if (lightFirst)
        attachOther(places, mod_packages::rootKey(disk));
}
}

int main(int argc, char **argv)
{
    if (argc != 3)
    {
        std::cout << "SKIP: give <mod with a menu light> <maps folder>\n";
        return 0;
    }
    readScenes({fs::path(argv[1])});
    if (scenes.empty())
    {
        std::cout << "FAIL the mod has no menu light\n";
        return 1;
    }
    // The smallest map that is 1 file, and the smallest that has its lumps as files.
    std::map<bool, std::pair<std::uint64_t, fs::path>> picked;
    for (const auto &entry : fs::recursive_directory_iterator(argv[2], fs::directory_options::skip_permission_denied))
        if (entry.is_regular_file() && entry.path().extension() == ".bsp")
        {
            const bool split = fs::exists(entry.path().string() + ".0001.bsp_lump");
            const auto found = picked.find(split);
            if (found == picked.end() || entry.file_size() < found->second.first)
                picked[split] = {entry.file_size(), entry.path()};
        }
    if (picked.empty())
        std::cout << "SKIP: no map in the maps folder\n";
    for (const auto &[split, row] : picked)
    {
        const auto root = row.second.parent_path().parent_path();
        const auto map = "maps/" + modfiles::lower(row.second.filename().string());
        const auto stem = map.substr(0, map.size() - 4);
        Files whole;
        for (const auto &entry : fs::directory_iterator(row.second.parent_path()))
            if (const auto name = "maps/" + modfiles::lower(entry.path().filename().string());
                entry.is_regular_file() && (name.starts_with(map) || (name.starts_with(stem + "_") && name.ends_with(".ent"))))
            {
                Bytes data(std::size_t(entry.file_size()));
                std::ifstream(entry.path(), std::ios::binary).read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()));
                whole[name] = std::move(data);
            }
        for (const bool damaged : {false, true})
        {
            auto files = whole;
            if (damaged)
                files[map].resize(scene_light::headerSize / 2);
            scene_light::Merged want;
            const scene_light::ReadFile read = [&](const std::string &name) -> std::optional<Bytes> {
                const auto found = files.find(name);
                return found == files.end() ? std::nullopt : std::optional(found->second);
            };
            if (!damaged)
                want = scene_light::merge(scenes[0].data, map, [&](std::uint64_t from, std::uint64_t size) {
                    const auto &bsp = files.at(map);
                    const auto start = bsp.begin() + std::ptrdiff_t((std::min)(from, std::uint64_t(bsp.size())));
                    return Bytes(start, start + std::ptrdiff_t((std::min)(size, std::uint64_t(bsp.end() - start))));
                }, read);
            for (const std::string place : {"VPK", "loose", "other plugin"})
                for (const bool lightFirst : {false, true})
                {
                    const auto label = map + (damaged ? " damaged, " : ", ") + place + ", Menu Light loaded " + (lightFirst ? "first: " : "last: ");
                    const auto before = failures;
                    vpk.clear(), otherFiles.clear();
                    disk = modfiles::text(fs::temp_directory_path() / ("menu_light_order_" + std::to_string(GetCurrentProcessId())));
                    fs::create_directories(disk + "/maps");
                    if (place == "VPK")
                        vpk = files;
                    else if (place == "other plugin")
                        otherFiles = files;
                    else
                        for (const auto &[name, data] : files)
                            std::ofstream(disk + "/" + name, std::ios::binary).write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
                    otherFiles["scripts/of_other.txt"] = Bytes{1, 2, 3};
                    start(lightFirst);
                    const auto failedBefore = failuresOfOther(), lightFailedBefore = failuresOfLight();
                    auto expected = files;
                    for (const auto &[name, data] : want.files)
                        expected[name] = data;
                    std::copy(want.header.begin(), want.header.end(), expected[map].begin());
                    expected["scripts/of_other.txt"] = otherFiles["scripts/of_other.txt"];
                    // The size of a lump can be asked for before the map is opened, and again after it.
                    for (int round = 0; round < 2; ++round)
                        for (const auto &[name, data] : expected)
                        {
                            expect(Size::entry(&engine, nullptr, name.c_str(), nullptr) == std::int64_t(data.size()), label + name + " has another size");
                            const auto got = open(name);
                            expect(got && *got == data, label + name + (got ? " is not what it must be" : " does not open"));
                        }
                    expect(!open("maps/none.bsp"), label + "a map that does not exist opens");
                    expect(failuresOfOther() == failedBefore, label + "the other plugin reports a failure");
                    expect(failuresOfLight() == lightFailedBefore, label + "Menu Light reports a failure");
                    std::error_code gone;
                    fs::remove_all(disk, gone);
                    if (failures == before)
                        std::cout << "PASS " << label << expected.size() << " files\n";
                }
        }
    }
    std::cout << (failures ? "FAILED " : "ALL PASSED ") << failures << " failures\n";
    return failures != 0;
}
