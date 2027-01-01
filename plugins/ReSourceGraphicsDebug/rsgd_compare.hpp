// What changed between pictures of the same view: measured against how much the pictures from before differ among
// themselves, because a game moves without anybody doing something.
#pragma once
#include "rsgd_screens.hpp"
#include <array>
#include <numeric>
namespace rsgd_compare
{
namespace fs = std::filesystem;
using namespace rsgd_screens;
struct Box
{
    int x = 0, y = 0, w = 0, h = 0; // w 0: everything
};
struct Picture
{
    int w = 0, h = 0;
    std::vector<uint32_t> pixels; // BGRX
};
// Averages away grain, small enough to follow a letter of the HUD.
constexpr int kBlock = 8;
inline Picture Read(IWICImagingFactory *factory, const fs::path &path, Box part)
{
    ComPtr<IWICBitmapSource> plain;
    Check(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, Load(factory, path).Get(), &plain), "Picture conversion");
    UINT w{}, h{};
    Check(plain->GetSize(&w, &h), "Picture size");
    if (!part.w)
        part = {0, 0, int(w), int(h)};
    if (part.x < 0 || part.y < 0 || part.w < 1 || part.h < 1 || part.x + part.w > int(w) || part.y + part.h > int(h))
        throw std::runtime_error("The area is not inside the picture of " + std::to_string(w) + " x " + std::to_string(h));
    Picture out{part.w, part.h, std::vector<uint32_t>(size_t(part.w) * part.h)};
    const WICRect rect{part.x, part.y, part.w, part.h};
    Check(plain->CopyPixels(&rect, UINT(part.w * 4), UINT(out.pixels.size() * 4), reinterpret_cast<BYTE *>(out.pixels.data())),
          "Picture pixels");
    return out;
}
inline void Write(IWICImagingFactory *factory, const Picture &picture, const fs::path &path)
{
    ComPtr<IWICBitmap> bitmap;
    Check(factory->CreateBitmapFromMemory(UINT(picture.w), UINT(picture.h), GUID_WICPixelFormat32bppBGR,
                                          UINT(picture.w * 4), UINT(picture.pixels.size() * 4),
                                          reinterpret_cast<BYTE *>(const_cast<uint32_t *>(picture.pixels.data())), &bitmap),
          "Picture");
    WritePng(factory, bitmap.Get(), path);
}
inline Picture Cut(const Picture &from, const Box &part)
{
    Picture out{part.w, part.h, {}};
    for (int y = 0; y < part.h; ++y)
    {
        const auto row = from.pixels.begin() + ptrdiff_t(part.y + y) * from.w + part.x;
        out.pixels.insert(out.pixels.end(), row, row + part.w);
    }
    return out;
}
inline int Difference(uint32_t a, uint32_t b)
{
    int most = 0;
    for (int shift = 0; shift < 24; shift += 8)
        most = std::max(most, std::abs(int(a >> shift & 255) - int(b >> shift & 255)));
    return most;
}
struct Grid
{
    int columns = 0, rows = 0;
    std::vector<float> values;
};
// The mean difference of each block.
inline Grid Blocks(const Picture &a, const Picture &b)
{
    if (a.w != b.w || a.h != b.h)
        throw std::runtime_error("The pictures differ in size, so they cannot be compared");
    Grid grid{(a.w + kBlock - 1) / kBlock, (a.h + kBlock - 1) / kBlock, {}};
    grid.values.resize(size_t(grid.columns) * grid.rows);
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x)
        {
            const size_t at = size_t(y) * a.w + x;
            grid.values[size_t(y / kBlock) * grid.columns + x / kBlock] += float(Difference(a.pixels[at], b.pixels[at]));
        }
    for (int y = 0; y < grid.rows; ++y)
        for (int x = 0; x < grid.columns; ++x)
            grid.values[size_t(y) * grid.columns + x] /=
                float(std::min(kBlock, a.w - x * kBlock) * std::min(kBlock, a.h - y * kBlock));
    return grid;
}
inline void Merge(Grid &into, const Grid &other, bool most)
{
    if (into.values.empty())
        into = other;
    for (size_t i = 0; i < into.values.size(); ++i)
        into.values[i] = most ? std::max(into.values[i], other.values[i]) : std::min(into.values[i], other.values[i]);
}
// How far a block may differ: as far as it or a block beside it did by itself, plus the spread over the whole picture.
inline Grid Limit(const Grid &noise)
{
    const double count = double(noise.values.size());
    const double mean = std::accumulate(noise.values.begin(), noise.values.end(), 0.0) / count;
    double spread = 0;
    for (float value : noise.values)
        spread += (value - mean) * (value - mean);
    spread = std::sqrt(spread / count);
    Grid limit = noise;
    for (int y = 0; y < noise.rows; ++y)
        for (int x = 0; x < noise.columns; ++x)
        {
            float most = 0;
            for (int v = std::max(0, y - 1); v <= std::min(noise.rows - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(noise.columns - 1, x + 1); ++u)
                    most = std::max(most, noise.values[size_t(v) * noise.columns + u]);
            limit.values[size_t(y) * noise.columns + x] = most + float(spread);
        }
    return limit;
}
using Area = std::vector<int>; // block numbers that touch each other
inline std::vector<Area> Areas(const Grid &difference, const Grid &limit)
{
    std::vector<Area> out;
    std::vector<bool> open(difference.values.size());
    for (size_t i = 0; i < open.size(); ++i)
        open[i] = difference.values[i] > limit.values[i];
    for (size_t first = 0; first < open.size(); ++first)
    {
        if (!open[first])
            continue;
        open[first] = false;
        Area area{int(first)};
        for (size_t next = 0; next < area.size(); ++next)
        {
            const int x = area[next] % difference.columns, y = area[next] / difference.columns;
            for (int v = std::max(0, y - 1); v <= std::min(difference.rows - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(difference.columns - 1, x + 1); ++u)
                    if (const int at = v * difference.columns + u; open[size_t(at)])
                    {
                        open[size_t(at)] = false;
                        area.push_back(at);
                    }
        }
        out.push_back(std::move(area));
    }
    return out;
}
struct Change
{
    Box box;
    uint64_t pixels = 0;
};
struct Result
{
    std::vector<Change> changes; // the largest first
    uint64_t pixels = 0;
    std::vector<bool> marked; // each pixel
};
// Pixels of the areas that are larger than ignore blocks and differ from every picture before by more than the limit.
inline Result Find(const std::vector<Picture> &before, const Picture &after, const Grid &limit, size_t ignore)
{
    Grid difference;
    for (const Picture &one : before)
        Merge(difference, Blocks(one, after), false);
    Result out;
    out.marked.resize(after.pixels.size());
    for (const Area &area : Areas(difference, limit))
    {
        if (area.size() <= ignore)
            continue;
        int left = after.w, top = after.h, right = 0, bottom = 0;
        uint64_t count = 0;
        for (int block : area)
        {
            const int bx = block % limit.columns * kBlock, by = block / limit.columns * kBlock;
            for (int y = by; y < std::min(after.h, by + kBlock); ++y)
                for (int x = bx; x < std::min(after.w, bx + kBlock); ++x)
                {
                    const size_t at = size_t(y) * after.w + x;
                    int least = 255;
                    for (const Picture &one : before)
                        least = std::min(least, Difference(one.pixels[at], after.pixels[at]));
                    if (float(least) <= limit.values[size_t(block)])
                        continue;
                    out.marked[at] = true;
                    ++count;
                    left = std::min(left, x), right = std::max(right, x + 1);
                    top = std::min(top, y), bottom = std::max(bottom, y + 1);
                }
        }
        if (count)
            out.changes.push_back({{left, top, right - left, bottom - top}, count});
        out.pixels += count;
    }
    // Boxes that overlap or touch show 1 thing.
    for (bool again = true; again;)
    {
        again = false;
        for (size_t i = 0; i < out.changes.size(); ++i)
            for (size_t j = i + 1; j < out.changes.size();)
            {
                Box &a = out.changes[i].box;
                const Box b = out.changes[j].box;
                if (a.x > b.x + b.w + kBlock || b.x > a.x + a.w + kBlock || a.y > b.y + b.h + kBlock ||
                    b.y > a.y + a.h + kBlock)
                {
                    ++j;
                    continue;
                }
                const int right = std::max(a.x + a.w, b.x + b.w), bottom = std::max(a.y + a.h, b.y + b.h);
                a.x = std::min(a.x, b.x), a.y = std::min(a.y, b.y);
                a.w = right - a.x, a.h = bottom - a.y;
                out.changes[i].pixels += out.changes[j].pixels;
                out.changes.erase(out.changes.begin() + ptrdiff_t(j));
                again = true;
            }
    }
    std::sort(out.changes.begin(), out.changes.end(), [](const Change &a, const Change &b) { return a.pixels > b.pixels; });
    return out;
}
// The picture in dark grey with the changed pixels in full colour and a frame around each area.
inline Picture Marked(const Picture &after, const Result &result)
{
    Picture out = after;
    for (size_t i = 0; i < out.pixels.size(); ++i)
        if (!result.marked[i])
        {
            const uint32_t p = out.pixels[i];
            const uint32_t grey = ((p & 255) + (p >> 8 & 255) + (p >> 16 & 255)) / 9;
            out.pixels[i] = grey * 0x010101;
        }
    const int thick = std::max(1, out.h / 360); // still seen when the picture is made small
    for (const Change &change : result.changes)
        for (int y = change.box.y - thick; y < change.box.y + change.box.h + thick; ++y)
            for (int x = change.box.x - thick; x < change.box.x + change.box.w + thick; ++x)
                if (x >= 0 && y >= 0 && x < out.w && y < out.h &&
                    (x < change.box.x || y < change.box.y || x >= change.box.x + change.box.w ||
                     y >= change.box.y + change.box.h))
                    out.pixels[size_t(y) * out.w + x] = 0xFF8A1E;
    return out;
}
// Room around an area, so it can be recognised, inside the picture.
inline Box Around(const Box &box, int w, int h)
{
    const int room = std::max({box.w, box.h, h / 8}) / 2;
    const int left = std::max(0, box.x - room), top = std::max(0, box.y - room);
    return {left, top, std::min(w, box.x + box.w + room) - left, std::min(h, box.y + box.h + room) - top};
}
// before: at least 3 pictures without a change, in their order. Writes compare.json and, when something changed, sheets.
inline void Compare(const std::vector<fs::path> &before, const std::vector<fs::path> &after, const fs::path &folder,
                    const Box &part, unsigned tileWidth)
{
    if (before.size() < 3 || after.empty())
        throw std::runtime_error("A comparison needs 3 pictures from before and 1 from after");
    ComScope com;
    auto factory = Factory();
    std::vector<Picture> old;
    for (const fs::path &path : before)
        old.push_back(Read(factory.Get(), path, part));
    // Each picture from before stands in once for a change that did nothing, seen from the ones before it: what is found
    // then is noise. Only 1 of them would often miss a slow movement, such as a weapon that sways.
    Grid noise;
    size_t ignore = 0;
    uint64_t still = 0;
    for (size_t j = 1; j < old.size(); ++j)
    {
        Grid closest, farthest;
        for (size_t i = 0; i < j; ++i)
        {
            const Grid one = Blocks(old[i], old[j]);
            Merge(closest, one, false), Merge(farthest, one, true);
        }
        if (j > 1)
        {
            const Grid limit = Limit(noise);
            for (const Area &area : Areas(closest, limit))
                ignore = std::max(ignore, area.size());
            still = std::max(still, Find({old.begin(), old.begin() + ptrdiff_t(j)}, old[j], limit, 0).pixels);
        }
        Merge(noise, farthest, true);
    }
    const Grid limit = Limit(noise);
    const double total = double(old[0].pixels.size());
    rapidjson::StringBuffer text;
    rapidjson::Writer<rapidjson::StringBuffer> w(text);
    auto number = [&](const char *key, double value) { w.Key(key), w.Double(value); };
    auto whole = [&](const char *key, int value) { w.Key(key), w.Int(value); };
    w.StartObject();
    whole("width", old[0].w), whole("height", old[0].h);
    whole("left", part.x), whole("top", part.y);
    number("noiseShare", double(still) / total);
    number("noiseMean", std::accumulate(noise.values.begin(), noise.values.end(), 0.0) / double(noise.values.size()));
    whole("noiseArea", int(ignore) * kBlock * kBlock);
    w.Key("after");
    w.StartArray();
    Result best;
    Picture shown;
    size_t which = 0;
    for (size_t i = 0; i < after.size(); ++i)
    {
        Picture now = Read(factory.Get(), after[i], part);
        Result found = Find(old, now, limit, ignore);
        w.StartObject();
        number("share", double(found.pixels) / total);
        w.Key("areas");
        w.StartArray();
        for (const Change &change : found.changes)
        {
            w.StartObject();
            whole("x", part.x + change.box.x), whole("y", part.y + change.box.y);
            whole("width", change.box.w), whole("height", change.box.h);
            w.Key("pixels"), w.Uint64(change.pixels);
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
        if (found.pixels > best.pixels)
            best = std::move(found), shown = std::move(now), which = i;
    }
    w.EndArray();
    whole("shown", int(which));
    w.EndObject();
    if (best.pixels)
    {
        const std::vector<std::wstring> labels{L"Before", L"After", L"Changed"};
        Write(factory.Get(), Marked(shown, best), folder / L"changed.png");
        fs::path first = before.back(), second = after[which];
        if (part.w)
        {
            Write(factory.Get(), old.back(), first = folder / L"area-before.png");
            Write(factory.Get(), shown, second = folder / L"area-after.png");
        }
        ContactSheet({first, second, folder / L"changed.png"}, labels, folder / L"sheet.png", 3, tileWidth);
        const Box around = Around(best.changes[0].box, shown.w, shown.h);
        const std::vector<fs::path> cuts{folder / L"cut-before.png", folder / L"cut-after.png"};
        Write(factory.Get(), Cut(old.back(), around), cuts[0]);
        Write(factory.Get(), Cut(shown, around), cuts[1]);
        ContactSheet(cuts, labels, folder / L"look.png", 2, std::min(tileWidth, unsigned(around.w)));
        for (const fs::path &path : cuts)
            fs::remove(path);
    }
    std::ofstream(folder / L"compare.json", std::ios::binary) << text.GetString() << '\n';
}
}
