#include "projected_decal_native.h"

#include <Windows.h>
#include <cmath>
#include <cstring>

namespace resource::materials::native
{
namespace
{

constexpr std::size_t MaxRouteLength = 240;
constexpr std::uint8_t RigidUnlitMaterialType = 0;
constexpr std::uint64_t WorldDecalVertexSignature = 0x02000911;
constexpr std::uint32_t QueueCapacityLimit = 4096;
constexpr std::uintptr_t QueueCount = 0x2069bd38;
constexpr std::uintptr_t QueueData = 0x2069bd20;
constexpr std::size_t RecordBytes = 0x88;

bool Region(const void *address, std::size_t size, bool write = false) noexcept
{
    MEMORY_BASIC_INFORMATION page{};
    if (!address || VirtualQuery(address, &page, sizeof(page)) != sizeof(page) || page.State != MEM_COMMIT ||
        (page.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    if (write && !(page.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(page.BaseAddress);
    return size <= page.RegionSize && offset <= page.RegionSize - size;
}

template <typename T> T Read(const void *address, std::size_t offset = 0) noexcept
{
    T value{};
    if (address)
    {
        const auto *source = static_cast<const char *>(address) + offset;
        if (Region(source, sizeof(T)))
            std::memcpy(&value, source, sizeof(T));
    }
    return value;
}

bool ValidHit(const ProjectionVector &position, const ProjectionVector &normal) noexcept
{
    float normalLengthSquared = 0;
    for (std::size_t i = 0; i < position.size(); ++i)
    {
        if (!std::isfinite(position[i]) || std::abs(position[i]) > 131072 || !std::isfinite(normal[i]))
            return false;
        normalLengthSquared += normal[i] * normal[i];
    }
    return normalLengthSquared > 0.98f && normalLengthSquared < 1.02f;
}

} // namespace

// The caller checks the audited executable and active client script thread.
const char *ProjectWorldDecal(std::string_view route, const ProjectionVector &position, const ProjectionVector &normal,
                              float scale, float fadeDelay, float fadeDuration) noexcept
{
    if (!route.starts_with("material/") || !route.ends_with(".rpak") || route.size() > MaxRouteLength ||
        route.find('\0') != std::string_view::npos)
        return "invalid_route";
    if (!ValidHit(position, normal))
        return "invalid_hit";
    if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(fadeDelay) || fadeDelay < 0 ||
        !std::isfinite(fadeDuration) || fadeDuration <= 0 || !std::isfinite(fadeDelay + fadeDuration))
        return "invalid_parameters";
    const float reciprocalScale = 1.0f / scale;
    if (!std::isfinite(reciprocalScale))
        return "invalid_parameters";

    const auto *image = reinterpret_cast<const char *>(GetModuleHandleW(nullptr));
    if (!image)
        return "engine_unavailable";
    const auto *world = Read<const void *>(image, 0x1740d50);
    const auto *brush = Read<const void *>(image, 0x1740d58);
    if (!world || !brush || Read<std::uint32_t>(world, 0x110) != 1 || Read<const void *>(world, 0x140) != brush)
        return "world_model";

    using FindAsset = const void *(*)(std::uint64_t);
    const auto find = Read<FindAsset>(image, 0xd40b9d0);
    if (find != reinterpret_cast<FindAsset>(image + 0x442170))
        return "pak_lookup";
    using HashRoute = std::uint64_t (*)(const char *);
    // The stock aligned RPak hash reads complete words, including the terminator.
    alignas(16) char name[MaxRouteLength + 4]{};
    std::memcpy(name, route.data(), route.size());
    const auto hashRoute = reinterpret_cast<HashRoute>(image + 0x46cd60);
    const auto guid = hashRoute(name);
    const auto *material = find(guid);
    if (!material)
        return "material_not_loaded";
    if (!Region(material, 0xf3) || Read<const void *>(material) != image + 0x1358bc8 ||
        Read<std::uint64_t>(material, 0x10) != guid)
        return "not_a_material";
    const auto *shader = Read<const void *>(material, 0x58);
    const auto width = Read<std::uint16_t>(material, 0x72);
    const auto height = Read<std::uint16_t>(material, 0x74);
    // The projector emits a rigid world-decal vertex stream. Preserve the
    // material's own blend, depth, and raster state and native draw-list flags.
    if (!width || !height || Read<std::uint8_t>(material, 0xf2) != RigidUnlitMaterialType ||
        Read<std::uint64_t>(shader, 0x10) != WorldDecalVertexSignature)
        return "incompatible_vertex_layout";
    if (static_cast<float>(width) * scale > 131072.0f || static_cast<float>(height) * scale > 131072.0f)
        return "invalid_projected_size";

    using Submit =
        void (*)(const void *, int, const void *, const float *, const float *, const float *, std::uint32_t, float);
    const auto *entry = image + 0x27c0b0;
    constexpr unsigned char EntryBytes[]{0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x10};
    if (!Region(entry, sizeof(EntryBytes)) || std::memcmp(entry, EntryBytes, sizeof(EntryBytes)) != 0)
        return "projector_entry";

    const auto before = Read<std::uint32_t>(image, QueueCount);
    if (before >= QueueCapacityLimit)
        return "queue_full";
    const auto submit = reinterpret_cast<Submit>(entry);
    submit(material, 0, world, position.data(), normal.data(), nullptr, 0xffffffffu, scale);
    if (Read<std::uint32_t>(image, QueueCount) != before + 1)
        return "queue_rejected";

    auto *queue = Read<char *>(image, QueueData);
    if (!queue)
        return "queue_record";
    auto *record = queue + before * RecordBytes;
    if (!Region(record, RecordBytes, true) || Read<const void *>(record, 0x18) != world ||
        Read<const void *>(record, 0x20) != brush || Read<const void *>(record, 0x28) != material ||
        Read<std::uint32_t>(record, 0x34) != 0 || Read<float>(record, 0x38) != reciprocalScale)
        return "queue_record";

    // Fill only the missing fade parameters on the verified row appended by
    // the stock client projector. The frame pipeline consumes the row.
    std::memcpy(record + 0x3c, &fadeDuration, sizeof(fadeDuration));
    std::memcpy(record + 0x40, &fadeDelay, sizeof(fadeDelay));
    return "queued";
}

} // namespace resource::materials::native
