#include "formats/map_material_tiling.hpp"
#include "foundation/core.hpp"
#include "engine/ui_thumbnails.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace rsr::map
{
namespace
{
constexpr std::size_t grid = 128; // the image is judged at this size, so texture resolution does not matter
constexpr std::size_t bands = 8;
// Checked on 46 exported game textures: the plain ones (wood, rock, sand, metal) scored up to about 1.86, and the
// trim sheets and panels seen among them scored 2.12 or more on at least one count.
constexpr double limit = 2;
constexpr double noise = .5; // of 255: keeps a flat image from dividing by nothing
} // namespace
bool image_tiles(const std::uint8_t *rgba, std::size_t width, std::size_t height)
{
    if (!rgba || width < grid || height < grid)
        return false;
    std::vector<double> image(grid * grid);
    for (std::size_t y = 0; y < grid; ++y)
        for (std::size_t x = 0; x < grid; ++x)
        {
            const std::size_t x0 = x * width / grid, x1 = (x + 1) * width / grid, y0 = y * height / grid,
                              y1 = (y + 1) * height / grid;
            double sum = 0;
            for (auto v = y0; v < y1; ++v)
                for (auto u = x0; u < x1; ++u)
                    for (std::size_t c = 0; c < 3; ++c)
                        sum += rgba[(v * width + u) * 4 + c];
            image[y * grid + x] = sum / double(3 * (x1 - x0) * (y1 - y0));
        }
    for (const bool turned : {false, true})
    {
        const auto at = [&](std::size_t row, std::size_t i) {
            row %= grid, i %= grid;
            return turned ? image[i * grid + row] : image[row * grid + i];
        };
        std::array<double, grid> step{}; // from each row to the next one; the last goes around to the first
        for (std::size_t row = 0; row < grid; ++row)
        {
            for (std::size_t i = 0; i < grid; ++i)
                step[row] += std::abs(at(row, i) - at(row + 1, i));
            step[row] /= grid;
        }
        auto inner = std::vector<double>(step.begin(), step.end() - 1);
        std::sort(inner.begin(), inner.end());
        if (step.back() > limit * (inner[inner.size() * 9 / 10] + noise))
            return false;
        std::array<double, bands> along{}, across{};
        constexpr std::size_t rows = grid / bands;
        for (std::size_t b = 0; b < bands; ++b)
        {
            for (std::size_t row = b * rows; row < (b + 1) * rows; ++row)
                for (std::size_t i = 0; i < grid; ++i)
                    along[b] += std::abs(at(row, i) - at(row, i + 1)) / double(rows * grid);
            for (std::size_t row = b * rows; row + 1 < (b + 1) * rows; ++row)
                across[b] += step[row] / double(rows - 1);
        }
        for (const auto &detail : {along, across})
        {
            const auto [low, high] = std::minmax_element(detail.begin(), detail.end());
            if (*high > limit * (*low + noise))
                return false;
        }
    }
    return true;
}
std::optional<bool> texture_tiles(std::span<const Package> packages, std::uint64_t texture)
{
    if (!texture)
        return std::nullopt;
    for (const auto &pkg : packages)
        for (const auto &a : pkg.assets)
            if (a.guid == texture && a.type == "txtr")
                try
                {
                    for (const auto &f : export_rpak_texture(pkg, a).files)
                    {
                        if (!rsr::lower(f.path).ends_with(".dds") || f.bytes.size() < 128)
                            continue;
                        const auto field = [&](std::size_t at) {
                            std::uint32_t v = 0;
                            std::memcpy(&v, f.bytes.data() + at, sizeof v);
                            return v;
                        };
                        const auto height = field(12), width = field(16), mips = field(28); // DDS_HEADER
                        std::uint32_t mip = 0;
                        while (mip + 1 < mips && (std::min(width, height) >> (mip + 1)) >= grid)
                            ++mip;
                        ui::ThumbSource source;
                        source.dds = std::make_shared<const std::vector<std::uint8_t>>(f.bytes.begin(), f.bytes.end());
                        const auto image = ui::decode_texture_mip(source, mip);
                        const std::size_t w = std::max(1u, width >> mip), h = std::max(1u, height >> mip);
                        if (image.rgba.size() < w * h * 4)
                            return std::nullopt;
                        return image_tiles(image.rgba.data(), w, h);
                    }
                }
                catch (const std::exception &)
                {
                    return std::nullopt;
                }
    return std::nullopt;
}
} // namespace rsr::map
