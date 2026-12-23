// Included inside Canvas. CPU ranges always address the original corner stream; the GPU copy of
// every chunk holds its page-local offset. Solid corners and line vertices are each cut into pages of
// world.page_corners (world_page_corners(): the device's largest buffer, on whole upload blocks), so a map
// of any size draws: page p owns solid corners and line vertices [p*page,(p+1)*page) of their streams.
static constexpr UINT argument_stride = sizeof(D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS);
static_assert(argument_stride == 20);
using Frame = map::NativeTangent;
struct WorldStreams
{
    struct Slot
    {
        UINT base{}, capacity{};
    }; // page-local representative range of one solid upload block
    struct Page
    {
        ComPtr<ID3D11Buffer> vertices, frames, indices, lines;
        UINT used{}, capacity{}; // representatives
    };
    std::vector<Page> pages;
    std::vector<Slot> slots;
    std::vector<std::uint64_t> hashes;
    std::vector<UINT> boundaries;
    std::size_t solid{}, line_count{}, page_corners{};
    std::size_t solid_page{}, line_page{}; // pages currently bound to the input assembler
    bool valid{};
} world;

static std::size_t world_page_count(std::size_t n, std::size_t page)
{
    return (n + page - 1) / page;
}
// Position of a chunk inside its own stream (solid corners or line vertices).
std::size_t chunk_stream_first(const RenderChunk &c, std::size_t solid) const
{
    return c.draw[3] ? c.draw[0] - solid : c.draw[0];
}
std::size_t chunk_page(const RenderChunk &c) const
{
    return chunk_stream_first(c, world.solid) / world.page_corners;
}
UINT chunk_first(const RenderChunk &c) const
{
    return UINT(chunk_stream_first(c, world.solid) % world.page_corners);
}
// Rebind the tracked page (after anything else used the input assembler).
void bind_world_streams()
{
    static_assert(map::kNativeTangentSlot == 2);
    ID3D11Buffer *buffers[] = {nullptr, nullptr, nullptr};
    ID3D11Buffer *indices = nullptr;
    if (world.solid_page < world.pages.size())
    {
        const auto &p = world.pages[world.solid_page];
        buffers[0] = p.vertices.Get();
        buffers[2] = p.frames.Get();
        indices = p.indices.Get();
    }
    const UINT strides[] = {sizeof(Vertex), 0, sizeof(Frame)}, offsets[] = {0, 0, 0};
    context->IASetVertexBuffers(0, 3, buffers, strides, offsets);
    context->IASetIndexBuffer(indices, DXGI_FORMAT_R32_UINT, 0);
}
void bind_line_vertices()
{
    UINT stride = sizeof(Vertex), offset = 0;
    auto *v = world.line_page < world.pages.size() ? world.pages[world.line_page].lines.Get() : nullptr;
    context->IASetVertexBuffers(0, 1, &v, &stride, &offset);
}
// Before each chunk draw: switch pages only when this chunk lives on another one.
void bind_chunk(std::size_t index)
{
    const auto &c = chunks[index];
    const auto p = chunk_page(c);
    if (c.draw[3])
    {
        if (p != world.line_page)
        {
            world.line_page = p;
            bind_line_vertices();
        }
    }
    else if (p != world.solid_page)
    {
        world.solid_page = p;
        bind_world_streams();
    }
}
// Solid pages for the shadow services: count is the page's index count.
std::vector<MapViewportShadowPage> world_shadow_pages() const
{
    std::vector<MapViewportShadowPage> out(world.pages.size());
    for (std::size_t p = 0; p < out.size(); ++p)
    {
        const auto first = p * world.page_corners;
        out[p] = {world.pages[p].vertices.Get(), world.pages[p].indices.Get(),
                  UINT(first < world.solid ? std::min(world.page_corners, world.solid - first) : 0)};
    }
    return out;
}
auto gpu_chunks(std::size_t solid) const
{
    const auto page = world_page_corners();
    auto copy = chunks;
    for (auto &c : copy)
        c.draw[0] = UINT(chunk_stream_first(c, solid) % page);
    return copy;
}
ComPtr<ID3D11Buffer> world_buffer(UINT bytes, UINT bind)
{
    ComPtr<ID3D11Buffer> buffer;
    if (bytes)
    {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = bytes;
        d.BindFlags = bind;
        d.Usage = D3D11_USAGE_DEFAULT;
        check(create_gpu_buffer(device.Get(), d, nullptr, &buffer), "Create indexed world stream");
    }
    return buffer;
}
template <class T> void write_world(ID3D11Buffer *buffer, std::size_t first, const T *data, std::size_t n)
{
    if (!n)
        return;
    D3D11_BOX box{UINT(first * sizeof(T)), 0, 0, UINT((first + n) * sizeof(T)), 1, 1};
    context->UpdateSubresource(buffer, 0, &box, data, 0, 0);
}

void upload_world(const Geometry &g, const std::vector<std::pair<std::size_t, std::size_t>> *edits = nullptr)
{
    StallTimer timer{"upload-vertices"};
    constexpr auto block = geometry_upload_block;
    static_assert(block % 6 == 0); // whole triangles and line pairs per block, hence per page
    const auto page = world_page_corners(), per_page = page / block;
    const auto solid = g.solid.size(), line_total = g.lines.size(), count = solid + line_total;
    const auto blocks = (count + block - 1) / block, solid_blocks = (solid + block - 1) / block;
    const auto page_total = std::max(world_page_count(solid, page), world_page_count(line_total, page));
    const bool native = bool(native_stages);
    const bool layout =
        !world.valid || world.solid != solid || world.page_corners != page || world.pages.size() != page_total;
    const bool had_frames = !world.pages.empty() && bool(world.pages.front().frames);
    bool rebuild = layout || had_frames != (native && solid);
    const bool new_lines = layout || world.line_count != line_total;
    world.valid = false; // retry with a complete rebuild after an allocation failure
    if (world.pages.size() != page_total)
    {
        world.pages.clear();
        world.pages.resize(page_total);
    }
    world.page_corners = page;
    std::vector<std::size_t> dirty;
    if (edits)
    {
        for (auto [first, end] : *edits)
            for (auto b = first / block; b < blocks && b * block < end; ++b)
                if (dirty.empty() || dirty.back() != b)
                    dirty.push_back(b);
        for (auto b : dirty)
            world.hashes[b] = geometry_block_hash(g, b * block, std::min(count, (b + 1) * block));
    }
    else
    {
        std::vector<UINT> cuts;
        auto add = [&](const auto &ranges) {
            for (const auto &r : ranges)
            {
                cuts.push_back(UINT(r.first));
                cuts.push_back(UINT(r.first + r.count));
            }
        };
        add(g.solid_objects);
        add(g.material_ranges);
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
        std::vector<std::uint64_t> hashes;
        if (g.vertex_serial && g.vertex_block_hashes_serial == g.vertex_serial &&
            g.vertex_block_hashes.size() == blocks)
            hashes = g.vertex_block_hashes;
        else
        {
            hashes.resize(blocks);
            parallel_ranges(blocks, 4, [&](auto begin, auto end) {
                for (auto b = begin; b < end; ++b)
                    hashes[b] = geometry_block_hash(g, b * block, std::min(count, (b + 1) * block));
            });
        }
        // Even byte-identical meshes may have split or joined at an edit.
        std::vector<UINT> changed;
        std::set_symmetric_difference(cuts.begin(), cuts.end(), world.boundaries.begin(), world.boundaries.end(),
                                      std::back_inserter(changed));
        auto edge = changed.begin();
        for (std::size_t b = 0; b < blocks; ++b)
        {
            while (edge != changed.end() && *edge < b * block)
                ++edge;
            if (rebuild || b >= world.hashes.size() || world.hashes[b] != hashes[b] ||
                (edge != changed.end() && *edge < (b + 1) * block))
                dirty.push_back(b);
        }
        world.hashes = std::move(hashes);
        world.boundaries = std::move(cuts);
    }
    last_upload_blocks = dirty.size();
    // Line-local range, split at page boundaries.
    auto write_lines = [&](std::size_t first, std::size_t n) {
        while (n)
        {
            const auto p = first / page, offset = first % page, take = std::min(n, page - offset);
            write_world(world.pages[p].lines.Get(), offset, g.lines.data() + first, take);
            first += take;
            n -= take;
        }
    };
    if (new_lines)
    {
        for (std::size_t p = 0; p < page_total; ++p)
        {
            const auto first = p * page, n = first < line_total ? std::min(page, line_total - first) : 0;
            world.pages[p].lines = world_buffer(UINT(n * sizeof(Vertex)), D3D11_BIND_VERTEX_BUFFER);
        }
        write_lines(0, line_total);
    }
    else
    {
        for (auto b : dirty)
            if ((b + 1) * block > solid)
            {
                const auto first = std::max(solid, b * block);
                write_lines(first - solid, std::min(count, (b + 1) * block) - first);
            }
    }
    dirty.erase(std::lower_bound(dirty.begin(), dirty.end(), solid_blocks), dirty.end());
    const bool pre = native && g.solid_tangents_serial && g.solid_tangents_serial == g.vertex_serial &&
                     g.solid_tangents.size() == solid;
    struct Packed
    {
        world_index::Page page;
        std::vector<Frame> generated;
    };
    std::vector<Packed> packed(dirty.empty() && !rebuild ? 0 : solid_blocks);
    auto frames = [&](std::size_t b, std::size_t n) -> std::span<const Frame> {
        if (pre)
            return {g.solid_tangents.data() + b * block, n};
        return packed[b].generated;
    };
    auto prepare = [&](const auto &work) {
        parallel_ranges(work.size(), 4, [&](auto begin, auto end) {
            for (auto i = begin; i < end; ++i)
            {
                const auto b = work[i], first = b * block, n = std::min(block, solid - first);
                auto v = std::span<const Vertex>(g.solid).subspan(first, n);
                if (native && !pre)
                    packed[b].generated = map::native_vertex_tangents(reinterpret_cast<const float *>(v.data()),
                                                                      sizeof(Vertex) / sizeof(float), n);
                auto cut = std::lower_bound(world.boundaries.begin(), world.boundaries.end(), first);
                packed[b].page = world_index::pack(v, frames(b, n), {cut, world.boundaries.end()}, first);
            }
        });
    };
    prepare(dirty);
    auto size = [&](auto b) {
        return UINT(packed[b].page.representatives.size());
    };
    auto page_of = [&](std::size_t b) {
        return b / per_page;
    };
    // A page whose grown blocks overflow its spare tail is repacked on its own; other pages stay.
    std::vector<char> repack(page_total, rebuild ? 1 : 0);
    if (!rebuild)
    {
        std::vector<std::size_t> cursor(page_total);
        for (std::size_t p = 0; p < page_total; ++p)
            cursor[p] = world.pages[p].used;
        for (auto b : dirty)
            if (size(b) > world.slots[b].capacity)
                cursor[page_of(b)] += size(b);
        for (std::size_t p = 0; p < page_total; ++p)
            if (cursor[p] > world.pages[p].capacity)
                repack[p] = 1;
    }
    else
        world.slots.assign(solid_blocks, {});
    if (std::find(repack.begin(), repack.end(), 1) != repack.end())
    {
        std::vector<std::size_t> missing, all;
        for (std::size_t b = 0; b < solid_blocks; ++b)
            if (repack[page_of(b)] && packed[b].page.corners.empty())
                missing.push_back(b);
        prepare(missing);
        for (std::size_t b = 0; b < solid_blocks; ++b)
            if (repack[page_of(b)] || std::binary_search(dirty.begin(), dirty.end(), b))
                all.push_back(b);
        dirty = std::move(all);
        for (std::size_t p = 0; p < page_total; ++p)
        {
            if (!repack[p])
                continue;
            auto &pg = world.pages[p];
            const auto first = p * page, corners = first < solid ? std::min(page, solid - first) : 0;
            UINT used = 0;
            for (auto b = p * per_page; b < std::min(solid_blocks, (p + 1) * per_page); ++b)
            {
                world.slots[b] = {};
                used += size(b);
            }
            pg.capacity = UINT(std::min<std::size_t>(corners, used + 4 * block));
            pg.vertices = world_buffer(UINT(pg.capacity * sizeof(Vertex)), D3D11_BIND_VERTEX_BUFFER);
            pg.frames = world_buffer(native ? UINT(pg.capacity * sizeof(Frame)) : 0, D3D11_BIND_VERTEX_BUFFER);
            pg.indices = world_buffer(UINT(corners * sizeof(UINT)), D3D11_BIND_INDEX_BUFFER);
            pg.used = 0;
        }
    }
    // A growing block relocates into its page's spare tail space.
    for (auto b : dirty)
    {
        auto &slot = world.slots[b];
        auto &pg = world.pages[page_of(b)];
        if (size(b) > slot.capacity)
        {
            slot = {pg.used, size(b)};
            pg.used += size(b);
        }
    }
    // Coalesce adjacent blocks of one page, bounding transient CPU storage. Index offsets
    // never change, even for direct draws spanning multiple relocated blocks.
    std::vector<Vertex> vertices;
    std::vector<Frame> tangents;
    std::vector<UINT> indices;
    for (std::size_t i = 0; i < dirty.size();)
    {
        vertices.clear();
        tangents.clear();
        indices.clear();
        const auto start = dirty[i], p = page_of(start);
        const auto base = world.slots[start].base;
        do
        {
            const auto b = dirty[i++];
            const auto &packed_page = packed[b].page;
            const auto f = frames(b, packed_page.corners.size());
            for (auto j : packed_page.representatives)
            {
                vertices.push_back(g.solid[b * block + j]);
                if (native)
                    tangents.push_back(f[j]);
            }
            for (auto j : packed_page.corners)
                indices.push_back(world.slots[b].base + j);
        } while (i < dirty.size() && dirty[i] == dirty[i - 1] + 1 && page_of(dirty[i]) == p && dirty[i] < start + 64 &&
                 world.slots[dirty[i]].base == base + vertices.size());
        auto &pg = world.pages[p];
        write_world(pg.vertices.Get(), base, vertices.data(), vertices.size());
        write_world(pg.frames.Get(), base, tangents.data(), tangents.size());
        write_world(pg.indices.Get(), start * block - p * page, indices.data(), indices.size());
    }
    std::vector<Frame>().swap(g.solid_tangents);
    g.solid_tangents_serial = 0;
    world.solid = solid;
    world.line_count = line_total;
    world.solid_page = world.line_page = 0;
    world.valid = true;
}
