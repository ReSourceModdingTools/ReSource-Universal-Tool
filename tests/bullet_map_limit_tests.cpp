// Where a bullet that hits nothing ends: the arithmetic alone, then the game's own code for the end of a bullet and its
// check, before and after the patch. The executable is mapped, never started.
// Usage: bullet_map_limit_tests <r5apex.exe>
#include "../plugins/engine_capacity/bullet_map_limit.hpp"
#include <cstdio>
#include <limits>
#include <random>
#include <string>
using resource::assettracker::BulletMapLimit;
namespace native = resource::assettracker::native;
namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
// Read and written by the code around the game's.
struct Shot
{
    float start[3], direction[3], reached, length;
    float end[3], distance;
    float room[8];
};
static_assert(offsetof(Shot, end) == 0x20 && offsetof(Shot, distance) == 0x2c);
Shot shot(std::initializer_list<float> start, std::initializer_list<float> direction, float reached, float length)
{
    Shot s{};
    std::copy(start.begin(), start.end(), s.start);
    std::copy(direction.begin(), direction.end(), s.direction);
    s.reached = reached;
    s.length = length;
    return s;
}
void aim(Shot &s)
{
    const auto size = std::sqrt(s.direction[0] * s.direction[0] + s.direction[1] * s.direction[1] +
                                s.direction[2] * s.direction[2]);
    for (auto &d : s.direction)
        d /= size;
}
bool same(const float *a, const float *b, std::size_t count) { return !std::memcmp(a, b, count * sizeof(float)); }
constexpr float full = 227023.359375f, inf = std::numeric_limits<float>::infinity(),
                notNumber = std::numeric_limits<float>::quiet_NaN();

void arithmetic()
{
    constexpr float low = -100, high = 100;
    const auto reach = [](const Shot &s) {
        return BulletMapLimit::Reach(s.start, s.direction, s.reached, s.length, low, high);
    };
    check(reach(shot({0, 0, 0}, {1, 0, 0}, 50, 50)) == 50, "a miss inside the limits keeps its length");
    check(reach(shot({0, 0, 0}, {1, 0, 0}, 100, 100)) == 100, "an end exactly at the limit is inside");
    check(reach(shot({0, 0, 0}, {1, 0, 0}, 500, 500)) == 100, "one axis, upper limit");
    check(reach(shot({20, 0, 0}, {-1, 0, 0}, 500, 500)) == 120, "one axis, lower limit");
    check(reach(shot({0, 50, 0}, {0.6f, 0.8f, 0}, 500, 500)) == 62.5f, "the nearest limit counts");
    const auto corner = shot({0, 0, 0}, {0.5f, 0.5f, -0.5f}, 500, 500);
    check(reach(corner) == 200, "corner");
    check(reach(shot({100, 0, 0}, {1, 0, 0}, 500, 500)) == 0, "start at the limit, outwards");
    check(reach(shot({100, 0, 0}, {-1, 0, 0}, 500, 500)) == 200, "start at the limit, inwards");
    check(reach(shot({100, 0, 0}, {0, 1, 0}, 500, 500)) == 100, "start at the limit, along it");
    check(reach(shot({5, 5, 5}, {0, 0, 0}, 500, 500)) == 500, "no direction, inside");
    check(reach(shot({101, 5, 5}, {0, 0, 0}, 500, 500)) == 500, "no direction, outside: left to the game's check");
    check(reach(shot({101, 0, 0}, {1, 0, 0}, 500, 500)) == 500, "outside, going away: left to the game's check");
    check(reach(shot({101, 0, 0}, {0, 1, 0}, 500, 500)) == 500, "outside, going past: left to the game's check");
    check(reach(shot({101, 0, 0}, {-1, 0, 0}, 500, 500)) == 201, "outside, going through");
    check(reach(shot({0, 0, 0}, {1, 0, 0}, 300, 500)) == 300, "a hit is never moved");
    check(std::isnan(reach(shot({0, 0, 0}, {1, 0, 0}, notNumber, 500))), "a distance that is not a number stays one");
    check(reach(shot({0, notNumber, 0}, {1, 0, 0}, 500, 500)) == 500, "a start that is not a number is left alone");
    check(reach(shot({0, 0, 0}, {1, notNumber, 0}, 500, 500)) == 500, "a direction that is not a number is left alone");
    check(reach(shot({0, 0, 0}, {1, 0, 0}, inf, inf)) == inf, "an endless distance is left alone");
}

void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old;
    native::Need(VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old) != 0,
                 "VirtualProtect");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
}
// Runs FireBullets from where the trace is done to the end of its arithmetic, then its check. Returns whether the game
// accepts the end.
using Fire = int (*)(Shot *);
Fire gameCode(std::uintptr_t host)
{
    auto *page = native::AllocateNear(host, 0x1000);
    native::Need(page != nullptr, "no memory near the image");
    native::Code code(page, 0x1000);
    constexpr unsigned frame = 0x708;
    // movups between xmm6 to xmm15 and the frame
    const auto registers = [&](unsigned char opcode) {
        for (unsigned i = 6; i < 16; ++i)
        {
            if (i >= 8)
                code.Bytes({0x44});
            code.Bytes({0x0f, opcode, static_cast<unsigned char>(0x84 | (i & 7) << 3), 0x24});
            code.U32(0x500 + i * 16);
        }
    };
    const auto leaveAt = [&](std::uintptr_t rva) {
        unsigned char bytes[5] = {0xe9};
        const auto value = native::Relative(code.Here(), host + rva + 5);
        std::memcpy(bytes + 1, &value, 4);
        write(host + rva, bytes, 5);
    };
    const auto result = [&](std::uint32_t value) {
        registers(0x10);
        code.Bytes({0xb8});
        code.U32(value);
        code.Bytes({0x48, 0x81, 0xc4});
        code.U32(frame);
        code.Bytes({0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3});
    };
    code.Bytes({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec});
    code.U32(frame);
    registers(0x11);
    code.Bytes({0x49, 0x89, 0xcd});                               // mov r13,rcx
    code.Bytes({0x48, 0x8d, 0xac, 0x24, 0x00, 0x01, 0x00, 0x00}); // lea rbp,[rsp+100]
    code.Bytes({0x4c, 0x89, 0xad, 0x58, 0x02, 0x00, 0x00});       // mov [rbp+258],r13: any readable memory
    code.Bytes({0xf3, 0x45, 0x0f, 0x10, 0x5d, 0x0c});             // movss xmm11,[r13+0c]
    code.Bytes({0xf3, 0x45, 0x0f, 0x10, 0x55, 0x10});             // movss xmm10,[r13+10]
    code.Bytes({0xf3, 0x45, 0x0f, 0x10, 0x4d, 0x14});             // movss xmm9,[r13+14]
    code.Bytes({0xf3, 0x44, 0x0f, 0x11, 0x5c, 0x24, 0x68});       // movss [rsp+68],xmm11
    code.Bytes({0xf3, 0x44, 0x0f, 0x11, 0x54, 0x24, 0x6c});       // movss [rsp+6c],xmm10
    code.Bytes({0xf3, 0x44, 0x0f, 0x11, 0x4c, 0x24, 0x70});       // movss [rsp+70],xmm9
    code.Bytes({0xf3, 0x41, 0x0f, 0x10, 0x45, 0x18});             // movss xmm0,[r13+18]
    code.Bytes({0xf3, 0x0f, 0x11, 0x85, 0xa4, 0x01, 0x00, 0x00}); // movss [rbp+1a4],xmm0
    code.Bytes({0xf3, 0x41, 0x0f, 0x10, 0x7d, 0x1c});             // movss xmm7,[r13+1c]
    code.JumpTo(host + 0xb56dce);
    leaveAt(0xb56e31);
    code.Bytes({0xf3, 0x45, 0x0f, 0x11, 0x75, 0x20});             // movss [r13+20],xmm14
    code.Bytes({0xf3, 0x45, 0x0f, 0x11, 0x7d, 0x24});             // movss [r13+24],xmm15
    code.Bytes({0xf3, 0x45, 0x0f, 0x11, 0x65, 0x28});             // movss [r13+28],xmm12
    code.Bytes({0xf3, 0x0f, 0x10, 0x85, 0xa4, 0x01, 0x00, 0x00}); // movss xmm0,[rbp+1a4]
    code.Bytes({0xf3, 0x41, 0x0f, 0x11, 0x45, 0x2c});             // movss [r13+2c],xmm0
    code.Bytes({0xf3, 0x44, 0x0f, 0x11, 0x74, 0x24, 0x60});       // movss [rsp+60],xmm14
    code.JumpTo(host + 0xb575bd);
    leaveAt(0xb57633);
    result(0);
    leaveAt(0xb57729);
    result(1);
    DWORD old;
    native::Need(VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &old) != 0, "VirtualProtect");
    return reinterpret_cast<Fire>(page);
}
}
int main(int argc, char **argv)
try
{
    arithmetic();
    if (argc < 2)
        return 2;
    const auto host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");

    static BulletMapLimit limit;
    // Another executable: one changed byte is enough, and nothing is written.
    const auto *site = reinterpret_cast<const unsigned char *>(host + 0xb56dce);
    const unsigned char original = *site, other = original ^ 1;
    write(host + 0xb56dce, &other, 1);
    bool refused = false;
    try
    {
        limit.Prepare(host);
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    check(refused && *site == other, "other code is refused");
    write(host + 0xb56dce, &original, 1);
    const auto patches = limit.Prepare(host);
    std::printf("     the game's limits: %g to %g\n", BulletMapLimit::Low(), BulletMapLimit::High());
    const auto fire = gameCode(host);

    auto reported = shot({-8341.395508f, -788.959717f, 53254.320312f},
                         {-191855.234375f + 8341.395508f, -134425.8125f + 788.959717f, 55116.507812f - 53254.320312f},
                         full, full);
    aim(reported);
    auto before = reported;
    check(!fire(&before), "unpatched: the game refuses the reported shot");
    std::printf("     ended at (%f, %f, %f)\n", before.end[0], before.end[1], before.end[2]);

    // Shots of all kinds: from inside the map, every direction, hits and misses, some along an axis.
    std::mt19937 random(1);
    std::uniform_real_distribution<float> place(BulletMapLimit::Low(), BulletMapLimit::High()), way(-1, 1), part(0, 1);
    std::vector<Shot> shots, stock;
    std::vector<int> accepted;
    for (int i = 0; i < 2000000; ++i)
    {
        auto s = shot({place(random), place(random), place(random)}, {way(random), way(random), way(random)}, full, full);
        if (i % 7 == 0)
            s.direction[i % 3] = 0;
        if (i % 11 == 0)
            s.direction[i % 3] *= 1e-6f;
        if (i % 13 == 0)
            s.start[i % 3] = i % 2 ? BulletMapLimit::High() : BulletMapLimit::Low();
        aim(s);
        if (i % 3 == 0)
            s.length = s.reached = full * part(random);
        if (i % 5 == 0)
            s.reached = s.length * part(random) * 0.999f;
        shots.push_back(s);
        accepted.push_back(fire(&s));
        stock.push_back(s);
    }
    for (auto &patch : patches)
        write(patch.address, patch.after.data(), patch.after.size());
    limit.Publish();
    check(limit.Active(), "patch is in place");

    auto after = reported;
    check(fire(&after) == 1, "patched: the game accepts the reported shot");
    std::printf("     ended at (%f, %f, %f)\n", after.end[0], after.end[1], after.end[2]);
    check(after.end[0] - BulletMapLimit::Low() < 0.02f, "it ends at the limit, up to the step between 2 distances");

    std::size_t kept = 0, changed = 0, moved = 0, wrong = 0, line = 0, hitsRefused = 0;
    for (std::size_t i = 0; i < shots.size(); ++i)
    {
        auto s = shots[i];
        const auto ok = fire(&s);
        const bool untouched = same(s.end, stock[i].end, 4);
        if (accepted[i])
            ++(untouched && ok ? kept : changed);
        else if (s.reached < s.length)
            ++(untouched && !ok ? hitsRefused : changed);
        else
        {
            ++moved;
            wrong += !ok;
            // On the line of the bullet, and at a limit up to the step between 2 floats there.
            float gap = inf;
            for (int axis = 0; axis < 3; ++axis)
            {
                line += std::fabs(double(s.start[axis]) + double(s.direction[axis]) * s.distance - s.end[axis]) > 0.02;
                gap = (std::min)(gap, (std::min)(BulletMapLimit::High() - s.end[axis], s.end[axis] - BulletMapLimit::Low()));
            }
            line += gap > 0.02f;
        }
    }
    check(kept && !changed, "ends the game accepted are the same bit for bit: " + std::to_string(kept));
    check(moved && !wrong, "misses past the limit are accepted now: " + std::to_string(moved));
    check(!line, "they end at the limit, on the line of the bullet");
    check(hitsRefused > 0, "hits are never moved, the check still sees them: " + std::to_string(hitsRefused));
    for (const float bad : {notNumber, inf})
        for (int part_ = 0; part_ < 3; ++part_)
        {
            auto s = reported;
            (part_ == 0 ? s.start[1] : part_ == 1 ? s.direction[1] : s.reached) = bad;
            check(!fire(&s), "a value that is no number is still refused");
        }
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}
