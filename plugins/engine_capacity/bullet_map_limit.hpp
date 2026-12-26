#pragma once
#include "native_patch.hpp"
#include <algorithm>
#include <cmath>

namespace resource::assettracker
{
// The server traces every bullet over the full diagonal of the coordinate space. Where nothing solid stops one, on any
// map without a closed sky, its end lies outside the coordinates the engine accepts and FireBullets ends the match with
// "Geo bug: bullet trace ended at ...". A bullet that hit nothing ends at that limit here, on its own line. The check
// itself stays and still reports everything else, such as an end that is not a number.
class BulletMapLimit
{
  public:
    using Patch = native::Patch;
    // How far the bullet goes: `reached` for a hit and for a miss that ends inside the limits, else the distance to the
    // first limit on its way. `length` is the length of the trace; a trace that hit nothing reached all of it.
    static float Reach(const float *start, const float *direction, float reached, float length, float low,
                       float high) noexcept
    {
        if (!(reached >= length))
            return reached;
        // The same arithmetic as the game's, so what is inside here is inside for its check.
        const auto end = [&](int axis, float distance) { return distance * direction[axis] + start[axis]; };
        const auto inside = [&](float distance) {
            for (int axis = 0; axis < 3; ++axis)
                if (!(end(axis, distance) >= low && end(axis, distance) <= high))
                    return false;
            return true;
        };
        if (inside(reached))
            return reached;
        double room = reached;
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!std::isfinite(end(axis, reached)))
                return reached;
            if (direction[axis] == 0)
                continue;
            const auto wall = direction[axis] > 0 ? high : low;
            room = (std::min)(room, (double(wall) - start[axis]) / direction[axis]);
        }
        // A bullet from outside that never comes inside has no valid end; the game's check reports it.
        if (room < 0)
            return reached;
        auto distance = float(room);
        // Rounding can put the end a step past the wall it runs into. The start is not past any of them, so this ends.
        const auto past = [&] {
            for (int axis = 0; axis < 3; ++axis)
                if (direction[axis] > 0 ? end(axis, distance) > high : direction[axis] < 0 && end(axis, distance) < low)
                    return true;
            return false;
        };
        while (past())
            distance = std::nextafter(distance, 0.0f);
        return inside(distance) ? distance : reached;
    }

    std::vector<Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        Need(!stub_, "Bullet limit already prepared");
        static constexpr const char *differs = "Bullet trace code differs";
        // What the new code relies on: the trace length is in xmm7, and the check reads its 2 limits here.
        Expect(host + 0xb5696c, {0xf3, 0x41, 0x0f, 0x10, 0x7e, 0x20}, differs); // movss xmm7,[r14+20]
        const auto low = Expect(host + 0xb575fb, {0xf3, 0x0f, 0x10, 0x05, 0xa5, 0x50, 0xa6, 0x00, // movss xmm0,[low]
                                                  0x44, 0x0f, 0x2f, 0xf0},                        // comiss xmm14,xmm0
                                differs);
        const auto high = Expect(host + 0xb57609, {0xf3, 0x0f, 0x10, 0x0d, 0xa3, 0x4c, 0xa6, 0x00, // movss xmm1,[high]
                                                   0x41, 0x0f, 0x2f, 0xce},                        // comiss xmm1,xmm14
                                 differs);
        low_ = *reinterpret_cast<const float *>(Target(low, 0, 4, 8));
        high_ = *reinterpret_cast<const float *>(Target(high, 0, 4, 8));
        Need(std::isfinite(low_) && std::isfinite(high_) && low_ < high_, "Bullet trace limits are not usable");
        // movss xmm14,[rbp+1a4]: the distance the trace reached, from which the game works out the end.
        auto load = Expect(host + 0xb56dce, {0xf3, 0x44, 0x0f, 0x10, 0xb5, 0xa4, 0x01, 0x00, 0x00}, differs);
        // The end itself: xmm12, xmm15 and xmm14 = distance * direction + start, direction in xmm9, 10 and 11.
        Expect(host + 0xb56dd7, {0x0f, 0x57, 0xff}, differs);
        Expect(host + 0xb56de1, {0x45, 0x0f, 0x28, 0xe6, 0x45, 0x0f, 0x28, 0xfe, 0xf3, 0x45, 0x0f, 0x59, 0xe1}, differs);
        stub_ = AllocateNear(host, stubBytes);
        Need(stub_ != nullptr, "Could not allocate the bullet limit near the game code");
        Jump(load, Address(stub_));
        Code code(stub_, stubBytes);
        code.Bytes({0x49, 0x8b, 0xcd});                                           // mov rcx,r13: start
        code.Bytes({0x48, 0x8d, 0x54, 0x24, 0x68});                               // lea rdx,[rsp+68]: direction
        code.Bytes({0xf3, 0x0f, 0x10, 0x95, 0xa4, 0x01, 0x00, 0x00});             // movss xmm2,[rbp+1a4]
        code.Bytes({0x0f, 0x28, 0xdf});                                           // movaps xmm3,xmm7
        code.Bytes({0x48, 0xb8});                                                 // mov rax,<Limited>
        code.U64(reinterpret_cast<std::uint64_t>(&Limited));
        code.Bytes({0xff, 0xd0});                                                 // call rax
        code.Bytes({0xf3, 0x0f, 0x11, 0x85, 0xa4, 0x01, 0x00, 0x00});             // movss [rbp+1a4],xmm0
        code.Bytes({0x44, 0x0f, 0x28, 0xf0});                                     // movaps xmm14,xmm0
        code.JumpTo(host + 0xb56dd7);
        DWORD old = 0;
        Need(VirtualProtect(stub_, stubBytes, PAGE_EXECUTE_READ, &old) != 0, "Could not publish the bullet limit");
        FlushInstructionCache(GetCurrentProcess(), stub_, stubBytes);
        patch_ = load;
        return {std::move(load)};
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !stub_)
            return;
        VirtualFree(stub_, 0, MEM_RELEASE);
        stub_ = nullptr;
    }
    bool Active() const
    {
        return published_ && !std::memcmp(reinterpret_cast<const void *>(patch_.address), patch_.after.data(),
                                          patch_.after.size());
    }
    static float Low() { return low_; }
    static float High() { return high_; }

  private:
    static float Limited(const float *start, const float *direction, float reached, float length) noexcept
    {
        return Reach(start, direction, reached, length, low_, high_);
    }

    static constexpr std::size_t stubBytes = 0x1000;
    static inline float low_ = 0, high_ = 0;
    unsigned char *stub_ = nullptr;
    Patch patch_{};
    bool published_ = false;
};
} // namespace resource::assettracker
