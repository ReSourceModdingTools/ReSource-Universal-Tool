#include "foundation/model_material_indexed.hpp"
#include <algorithm>
#include <cstring>
#include <map>

namespace rsr
{
namespace
{

// ---- DXBC checksum: MD5 over bytes [20,size) with the container's own tail layout ----------
inline std::uint32_t rotl(std::uint32_t x, unsigned c)
{
    return (x << c) | (x >> (32 - c));
}
void md5_block(std::uint32_t s[4], const std::uint8_t *block)
{
    static constexpr std::uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static constexpr unsigned R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                       5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                       4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                       6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    std::uint32_t m[16];
    std::memcpy(m, block, 64);
    std::uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    for (unsigned i = 0; i < 64; ++i)
    {
        std::uint32_t f;
        unsigned g;
        if (i < 16)
        {
            f = (b & c) | (~b & d);
            g = i;
        }
        else if (i < 32)
        {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) & 15;
        }
        else if (i < 48)
        {
            f = b ^ c ^ d;
            g = (3 * i + 5) & 15;
        }
        else
        {
            f = c ^ (b | ~d);
            g = (7 * i) & 15;
        }
        const std::uint32_t t = d;
        d = c;
        c = b;
        b = b + rotl(a + f + K[i] + m[g], R[i]);
        a = t;
    }
    s[0] += a;
    s[1] += b;
    s[2] += c;
    s[3] += d;
}

inline std::uint32_t rd(const std::vector<std::uint8_t> &b, std::size_t at)
{
    std::uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}
inline void wr(std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t v)
{
    std::memcpy(b.data() + at, &v, 4);
}

constexpr std::uint32_t tag(char a, char b, char c, char d)
{
    return std::uint32_t(std::uint8_t(a)) | std::uint32_t(std::uint8_t(b)) << 8 | std::uint32_t(std::uint8_t(c)) << 16 |
           std::uint32_t(std::uint8_t(d)) << 24;
}

// Operand token fields (d3d11TokenizedProgramFormat).
constexpr unsigned kTypeTemp = 0, kTypeInput = 1, kTypeImm32 = 4, kTypeImm64 = 5, kTypeResource = 7,
                   kTypeConstantBuffer = 8;
inline unsigned op_type(std::uint32_t t)
{
    return (t >> 12) & 0xff;
}
inline unsigned op_dim(std::uint32_t t)
{
    return (t >> 20) & 3;
}
inline unsigned op_rep(std::uint32_t t, unsigned d)
{
    return (t >> (22 + 3 * d)) & 7;
}

struct Rewriter
{
    unsigned cb_slot = 3, temp_base = 0, rows = 0, array_id = 0;
    bool relative = false;
    std::map<unsigned, unsigned> shift; // input register renames
    std::vector<unsigned> used;         // cb vector per new temp
    std::string why;
    unsigned temp_for(unsigned vector)
    {
        for (unsigned k = 0; k < used.size(); ++k)
            if (used[k] == vector)
                return temp_base + k;
        used.push_back(vector);
        return temp_base + unsigned(used.size() - 1);
    }
    // Copies (and rewrites) one operand starting at t[i]; advances i.
    bool operand(const std::uint32_t *t, std::size_t &i, std::size_t end, std::vector<std::uint32_t> &out)
    {
        if (i >= end)
        {
            why = "operand past instruction end";
            return false;
        }
        const std::uint32_t tok = t[i++];
        std::vector<std::uint32_t> ext;
        for (bool more = tok >> 31; more;)
        {
            if (i >= end)
            {
                why = "extended operand past end";
                return false;
            }
            const auto e = t[i++];
            ext.push_back(e);
            more = e >> 31;
        }
        const unsigned type = op_type(tok), dim = op_dim(tok), comps = tok & 3;
        if (type == kTypeImm32 || type == kTypeImm64)
        {
            const std::size_t n = (comps == 1 ? 1u : comps == 2 ? 4u : 0u) * (type == kTypeImm64 ? 2u : 1u);
            if (!n || i + n > end)
            {
                why = "bad immediate operand";
                return false;
            }
            out.push_back(tok);
            out.insert(out.end(), ext.begin(), ext.end());
            out.insert(out.end(), t + i, t + i + n);
            i += n;
            return true;
        }
        // Indices: immediates are read here; relative ones recurse.
        struct Index
        {
            unsigned rep;
            std::uint32_t imm[2]{};
            std::vector<std::uint32_t> rel;
        };
        Index idx[3];
        for (unsigned d = 0; d < dim; ++d)
        {
            auto &x = idx[d];
            x.rep = op_rep(tok, d);
            const unsigned imm = x.rep == 0 || x.rep == 3 ? 1u : x.rep == 1 || x.rep == 4 ? 2u : x.rep == 2 ? 0u : 9u;
            if (imm == 9)
            {
                why = "unknown index representation";
                return false;
            }
            if (i + imm > end)
            {
                why = "index past end";
                return false;
            }
            for (unsigned k = 0; k < imm; ++k)
                x.imm[k] = t[i++];
            if (x.rep >= 2 && !operand(t, i, end, x.rel))
                return false;
        }
        if (type == kTypeConstantBuffer && dim == 2 && idx[0].rep == 0 && idx[0].imm[0] == cb_slot)
        {
            if (!rows || rows > kIndexedRecordStride / 16)
            {
                why = "invalid record size";
                return false;
            }
            if (idx[1].rep == 2 || idx[1].rep == 3)
            {
                // xN uses the same two-dimensional indexing as cbN. Preserve the
                // entire row expression, including immediate base and modifiers.
                relative = true;
                out.push_back((tok & ~(0xffu << 12)) | (3u << 12));
                out.insert(out.end(), ext.begin(), ext.end());
                out.push_back(array_id);
                if (idx[1].rep == 3)
                    out.push_back(idx[1].imm[0]);
                out.insert(out.end(), idx[1].rel.begin(), idx[1].rel.end());
                return true;
            }
            if (idx[1].rep != 0 || idx[1].imm[0] >= rows)
            {
                why = "invalid record row";
                return false;
            }
            const std::uint32_t temp =
                (tok & ~((0xffu << 12) | (3u << 20) | (0x1ffu << 22))) | (kTypeTemp << 12) | (1u << 20);
            out.push_back(temp);
            out.insert(out.end(), ext.begin(), ext.end());
            out.push_back(temp_for(idx[1].imm[0]));
            return true;
        }
        std::uint32_t first = idx[0].imm[0];
        if (type == kTypeInput && dim >= 1 && !shift.empty())
        {
            if (idx[0].rep != 0)
            {
                why = "relative input read with moved inputs";
                return false;
            }
            if (auto s = shift.find(first); s != shift.end())
                first = s->second;
        }
        out.push_back(tok);
        out.insert(out.end(), ext.begin(), ext.end());
        for (unsigned d = 0; d < dim; ++d)
        {
            const auto &x = idx[d];
            const unsigned imm = x.rep == 0 || x.rep == 3 ? 1u : x.rep == 1 || x.rep == 4 ? 2u : 0u;
            for (unsigned k = 0; k < imm; ++k)
                out.push_back(d == 0 && k == 0 ? first : x.imm[k]);
            out.insert(out.end(), x.rel.begin(), x.rel.end());
        }
        return true;
    }
};

inline bool is_declaration(unsigned op)
{
    return (op >= 0x58 && op <= 0x6a) || (op >= 0x8f && op <= 0xa2) || op == 0x35;
}

}

void dxbc_checksum(const std::uint8_t *data, std::size_t size, std::uint32_t digest[4])
{
    std::uint32_t s[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    // The digest covers everything after the 20-byte magic+checksum header; shorter input hashes as empty.
    const std::size_t len = size > 20 ? size - 20 : 0;
    const std::uint8_t *msg = len ? data + 20 : data;
    std::size_t at = 0;
    for (; at + 64 <= len; at += 64)
        md5_block(s, msg + at);
    const std::size_t left = len - at;
    const std::uint32_t bits = std::uint32_t(len * 8), tail = (bits >> 2) | 1;
    std::uint8_t block[64]{};
    if (left >= 56)
    {
        std::memcpy(block, msg + at, left);
        block[left] = 0x80;
        md5_block(s, block);
        std::memset(block, 0, 64);
        std::memcpy(block, &bits, 4);
        std::memcpy(block + 60, &tail, 4);
        md5_block(s, block);
    }
    else
    {
        std::memcpy(block, &bits, 4);
        std::memcpy(block + 4, msg + at, left);
        block[4 + left] = 0x80;
        std::memcpy(block + 60, &tail, 4);
        md5_block(s, block);
    }
    std::memcpy(digest, s, 16);
}

bool make_indexed_pixel_shader(const std::vector<std::uint8_t> &code, unsigned cb_slot, IndexedPixelShader &out,
                               std::string &why)
{
    out = IndexedPixelShader{};
    if (code.size() < 32 || rd(code, 0) != tag('D', 'X', 'B', 'C') || rd(code, 24) != code.size())
    {
        why = "not a DXBC container";
        return false;
    }
    {
        std::uint32_t h[4];
        dxbc_checksum(code.data(), code.size(), h);
        if (std::memcmp(h, code.data() + 4, 16) != 0)
        {
            why = "container checksum mismatch";
            return false;
        }
    }
    const std::uint32_t chunks = rd(code, 28);
    if (32 + 4 * std::size_t(chunks) > code.size())
    {
        why = "bad chunk table";
        return false;
    }
    struct Chunk
    {
        std::uint32_t tag;
        std::vector<std::uint8_t> data;
    };
    std::vector<Chunk> list;
    int isgn = -1, shex = -1;
    for (std::uint32_t c = 0; c < chunks; ++c)
    {
        const std::uint32_t at = rd(code, 32 + 4 * c);
        if (std::size_t(at) + 8 > code.size())
        {
            why = "chunk out of range";
            return false;
        }
        const std::uint32_t t = rd(code, at), n = rd(code, at + 4);
        if (std::size_t(at) + 8 + n > code.size())
        {
            why = "chunk out of range";
            return false;
        }
        if (t == tag('I', 'S', 'G', 'N'))
            isgn = int(list.size());
        if (t == tag('S', 'H', 'E', 'X') || t == tag('S', 'H', 'D', 'R'))
            shex = int(list.size());
        if (t == tag('I', 'S', 'G', '1'))
        {
            why = "ISG1 signature";
            return false;
        }
        list.push_back({t, std::vector<std::uint8_t>(code.begin() + at + 8, code.begin() + at + 8 + n)});
    }
    if (isgn < 0 || shex < 0)
    {
        why = "missing ISGN/SHEX";
        return false;
    }

    // ---- input signature: new uint RSRREC0.x after the last VS-provided register ----
    struct Element
    {
        std::string name;
        std::uint32_t index, sv, comp, reg;
        std::uint8_t mask, rw, b2, b3;
    };
    std::vector<Element> elements;
    {
        const auto &s = list[isgn].data;
        if (s.size() < 8)
        {
            why = "short ISGN";
            return false;
        }
        const std::uint32_t n = rd(s, 0), first = rd(s, 4);
        if (first != 8 || 8 + 24 * std::size_t(n) > s.size())
        {
            why = "bad ISGN";
            return false;
        }
        for (std::uint32_t e = 0; e < n; ++e)
        {
            const std::size_t at = 8 + 24 * e;
            const std::uint32_t name = rd(s, at);
            if (name >= s.size())
            {
                why = "bad ISGN name";
                return false;
            }
            Element x{std::string(reinterpret_cast<const char *>(s.data() + name),
                                  strnlen(reinterpret_cast<const char *>(s.data() + name), s.size() - name)),
                      rd(s, at + 4),
                      rd(s, at + 8),
                      rd(s, at + 12),
                      rd(s, at + 16),
                      s[at + 20],
                      s[at + 21],
                      s[at + 22],
                      s[at + 23]};
            if (x.sv == 7)
            {
                why = "SV_PrimitiveID input";
                return false;
            }
            if (x.name == kIndexedRecordSemantic)
            {
                why = "record semantic already present";
                return false;
            }
            elements.push_back(std::move(x));
        }
    }
    auto rasterizer = [](const Element &e) {
        return e.sv == 9 || e.sv == 10;
    }; // SV_IsFrontFace, SV_SampleIndex (map_native_vs rasterizerInput)
    unsigned reg = 0;
    for (const auto &e : elements)
        if (!rasterizer(e))
            reg = std::max(reg, e.reg + 1);
    Rewriter rw;
    rw.cb_slot = cb_slot;
    {
        std::vector<unsigned> moved;
        for (const auto &e : elements)
            if (rasterizer(e) && e.reg >= reg)
                moved.push_back(e.reg);
        std::sort(moved.begin(), moved.end());
        moved.erase(std::unique(moved.begin(), moved.end()), moved.end());
        for (const auto r : moved)
            rw.shift[r] = r + 1;
    }
    for (auto &e : elements)
        if (auto s = rw.shift.find(e.reg); s != rw.shift.end())
            e.reg = s->second;
    for (const auto &[from, to] : rw.shift)
    {
        if (to >= 32)
        {
            why = "no free input register";
            return false;
        }
        out.moved_inputs.push_back({from, to});
    }
    if (reg >= 32)
    {
        why = "no free input register";
        return false;
    }
    elements.push_back({kIndexedRecordSemantic, 0, 0, 1 /*UINT32*/, reg, 1, 1, 0, 0});
    std::stable_sort(elements.begin(), elements.end(),
                     [](const Element &a, const Element &b) { return a.reg < b.reg; });
    {
        std::vector<std::uint8_t> s(8 + 24 * elements.size());
        wr(s, 0, std::uint32_t(elements.size()));
        wr(s, 4, 8);
        std::map<std::string, std::uint32_t> names;
        for (std::size_t k = 0; k < elements.size(); ++k)
        {
            const auto &e = elements[k];
            auto [it, fresh] = names.try_emplace(e.name, 0);
            if (fresh)
            {
                it->second = std::uint32_t(s.size());
                s.insert(s.end(), e.name.begin(), e.name.end());
                s.push_back(0);
            }
            const std::size_t at = 8 + 24 * k;
            wr(s, at, it->second);
            wr(s, at + 4, e.index);
            wr(s, at + 8, e.sv);
            wr(s, at + 12, e.comp);
            wr(s, at + 16, e.reg);
            s[at + 20] = e.mask;
            s[at + 21] = e.rw;
            s[at + 22] = e.b2;
            s[at + 23] = e.b3;
        }
        while (s.size() & 3)
            s.push_back(0xab);
        list[isgn].data = std::move(s);
    }

    // ---- program ----
    const auto &raw = list[shex].data;
    if (raw.size() < 8 || (raw.size() & 3))
    {
        why = "bad program chunk";
        return false;
    }
    std::vector<std::uint32_t> t(raw.size() / 4);
    std::memcpy(t.data(), raw.data(), raw.size());
    if ((t[0] >> 16) != 0 || ((t[0] >> 4) & 0xf) != 5 || t[1] != t.size())
    {
        why = "not a ps_5_x program";
        return false;
    }
    std::vector<std::uint32_t> decls, body;
    std::size_t temps_at = SIZE_MAX, first_input = SIZE_MAX, last_input = SIZE_MAX, above = SIZE_MAX;
    bool in_body = false;
    for (std::size_t p = 2; p < t.size();)
    {
        const std::uint32_t tok = t[p];
        const unsigned op = tok & 0x7ff;
        const std::size_t len = op == 0x35 ? (p + 1 < t.size() ? t[p + 1] : 0) : (tok >> 24) & 0x7f;
        if (!len || p + len > t.size())
        {
            why = "bad instruction length";
            return false;
        }
        const std::uint32_t *ins = t.data() + p;
        // Some S3 programs pad resource declarations with single-word NOPs.
        if (!in_body && tok == 0x0100003au)
        {
            ++p;
            continue;
        }
        if (!in_body && !is_declaration(op))
            in_body = true;
        if (!in_body || op == 0x35)
        {
            if (op == 0x69 && len == 4)
            {
                if (ins[1] == UINT32_MAX)
                {
                    why = "bad indexable temp id";
                    return false;
                }
                rw.array_id = std::max(rw.array_id, ins[1] + 1);
            }
            if (op == 0x59 && len >= 3 && op_type(ins[1]) == kTypeConstantBuffer && ins[2] == cb_slot)
            {
                if (len != 4)
                {
                    why = "unsupported record declaration";
                    return false;
                }
                rw.rows = ins[3];
                p += len;
                continue;
            } // dcl_constantbuffer of the record: dropped
            if ((op == 0x58 || op == 0xa1 || op == 0xa2) && len >= 3 && op_type(ins[1]) == kTypeResource &&
                ins[2] == kIndexedRecordSlot)
            {
                why = "record SRV slot in use";
                return false;
            }
            if (op == 0x5b)
            {
                why = "index range declaration";
                return false;
            }
            if (op == 0x68)
            {
                if (len != 2)
                {
                    why = "bad dcl_temps";
                    return false;
                }
                rw.temp_base = ins[1];
                temps_at = decls.size();
            }
            if (!in_body && op >= 0x5f && op <= 0x64)
            {
                if (first_input == SIZE_MAX)
                    first_input = decls.size();
            }
            if ((op == 0x62 || op == 0x63 || op == 0x64) && len >= 3 && op_type(ins[1]) == kTypeInput)
            {
                std::vector<std::uint32_t> copy(ins, ins + len);
                if (auto s = rw.shift.find(copy[2]); s != rw.shift.end())
                    copy[2] = s->second;
                if (copy[2] == reg)
                {
                    why = "record register declared";
                    return false;
                }
                (in_body ? body : decls).insert((in_body ? body : decls).end(), copy.begin(), copy.end());
                if (!in_body)
                {
                    last_input = decls.size();
                    if (above == SIZE_MAX && copy[2] > reg)
                        above = decls.size() - len;
                }
                p += len;
                continue;
            }
            (in_body ? body : decls).insert((in_body ? body : decls).end(), ins, ins + len);
            p += len;
            continue;
        }
        std::size_t i = 1;
        std::vector<std::uint32_t> ops;
        for (bool more = tok >> 31; more;)
        {
            if (i >= len)
            {
                why = "extended opcode past end";
                return false;
            }
            more = ins[i] >> 31;
            ++i;
        }
        const std::size_t head = i;
        while (i < len)
            if (!rw.operand(ins, i, len, ops))
            {
                why = rw.why + " (opcode " + std::to_string(op) + ")";
                return false;
            }
        const std::size_t n = head + ops.size();
        if (n > 127)
        {
            why = "instruction too long";
            return false;
        }
        body.push_back((tok & ~(0x7fu << 24)) | std::uint32_t(n) << 24);
        body.insert(body.end(), ins + 1, ins + head);
        body.insert(body.end(), ops.begin(), ops.end());
        p += len;
    }
    if (rw.relative)
        for (unsigned row = 0; row < rw.rows; ++row)
            rw.temp_for(row);
    if (rw.used.empty())
    {
        why = "shader does not read the record";
        return false;
    }
    const unsigned temps = rw.temp_base + unsigned(rw.used.size());
    if (temps > 4096)
    {
        why = "temp limit";
        return false;
    }
    // Declarations keep FXC order: resources before inputs, the record input after the last input, temps updated.
    if (temps_at == SIZE_MAX)
    {
        temps_at = decls.size();
        decls.push_back(0x02000068u);
        decls.push_back(0);
    }
    decls[temps_at + 1] = temps;
    if (first_input == SIZE_MAX || last_input == SIZE_MAX || last_input > temps_at || first_input > temps_at)
    {
        why = "unexpected declaration order";
        return false;
    }
    const std::uint32_t resource[] = {0x040000a2u, 0x00107000u, kIndexedRecordSlot,
                                      kIndexedRecordStride};       // dcl_resource_structured t127, 256
    const std::uint32_t input[] = {0x03000862u, 0x00101012u, reg}; // dcl_input_ps constant vR.x
    if (above != SIZE_MAX)
        last_input = above; // inputs stay in register order
    std::vector<std::uint32_t> program = {t[0], 0};
    program.insert(program.end(), decls.begin(), decls.begin() + std::ptrdiff_t(first_input));
    program.insert(program.end(), std::begin(resource), std::end(resource));
    program.insert(program.end(), decls.begin() + std::ptrdiff_t(first_input),
                   decls.begin() + std::ptrdiff_t(last_input));
    program.insert(program.end(), std::begin(input), std::end(input));
    program.insert(program.end(), decls.begin() + std::ptrdiff_t(last_input), decls.end());
    if (rw.relative)
        program.insert(program.end(), {0x04000069u, rw.array_id, rw.rows, 4u});
    for (unsigned k = 0; k < rw.used.size(); ++k)
    {
        // ld_structured_indexable(structured_buffer, stride=256) r[base+k].xyzw, vR.x, l(16*N), t127.xyzw
        const std::uint32_t load[] = {0x8b0000a7u,
                                      0x80000302u | (kIndexedRecordStride << 11),
                                      0x00199983u,
                                      0x001000f2u,
                                      rw.temp_base + k,
                                      0x0010100au,
                                      reg,
                                      0x00004001u,
                                      rw.used[k] * 16u,
                                      0x00107e46u,
                                      kIndexedRecordSlot};
        program.insert(program.end(), std::begin(load), std::end(load));
        if (rw.relative)
        {
            // mov xN[row].xyzw, r[base+k].xyzw
            program.insert(program.end(),
                           {0x06000036u, 0x002030f2u, rw.array_id, rw.used[k], 0x00100e46u, rw.temp_base + k});
        }
    }
    program.insert(program.end(), body.begin(), body.end());
    program[1] = std::uint32_t(program.size());
    list[shex].data.resize(program.size() * 4);
    std::memcpy(list[shex].data.data(), program.data(), program.size() * 4);

    // ---- container ----
    std::size_t size = 32 + 4 * list.size();
    for (const auto &c : list)
        size += 8 + c.data.size();
    std::vector<std::uint8_t> b(size, 0);
    std::memcpy(b.data(), code.data(), 24);
    wr(b, 24, std::uint32_t(size));
    wr(b, 28, std::uint32_t(list.size()));
    std::size_t at = 32 + 4 * list.size();
    for (std::size_t c = 0; c < list.size(); ++c)
    {
        wr(b, 32 + 4 * c, std::uint32_t(at));
        wr(b, at, list[c].tag);
        wr(b, at + 4, std::uint32_t(list[c].data.size()));
        std::memcpy(b.data() + at + 8, list[c].data.data(), list[c].data.size());
        at += 8 + list[c].data.size();
    }
    std::uint32_t h[4];
    dxbc_checksum(b.data(), b.size(), h);
    std::memcpy(b.data() + 4, h, 16);
    out.code = std::move(b);
    out.record_register = reg;
    out.record_vectors = unsigned(rw.used.size());
    return true;
}

}
