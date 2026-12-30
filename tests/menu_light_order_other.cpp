// The other plugin of menu_light_order_tests: it gives files the way RPAK-Only Maps does, with a copy of
// foundation/engine_files.cpp of its own, as every plugin has.
#define engine_files files_of_other
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define GetModuleHandleW(name) GetModuleHandleW(nullptr) // Menu Light is a part of the test program
#include "foundation/engine_files.cpp"

std::map<std::string, std::vector<std::uint8_t>> otherFiles;
void attachOther(const std::map<std::string_view, std::uint64_t> &places, const std::string &root)
{
    using namespace engine_files;
    at = places;
    roots = {root};
    Source mine;
    mine.lookup = [](const char *request, bool, std::string *) -> std::optional<File> {
        for (const auto &name : mod_packages::candidates(request, roots))
            if (const auto found = otherFiles.find(name); found != otherFiles.end() && !mapLightHas(name, nullptr))
            {
                const auto data = std::make_shared<const Bytes>(found->second);
                return File{name, "other", nullptr, data, data->data(), data->size(), 7};
            }
        return std::nullopt;
    };
    mine.leave = [](void *self, const File &file) { return mapLightHas(file.name, self); };
    serve(mine);
}
std::uint64_t failuresOfOther()
{
    std::uint64_t out = 0;
    for (const auto &route : files_of_other::routes)
        out += route.failed;
    return out;
}
