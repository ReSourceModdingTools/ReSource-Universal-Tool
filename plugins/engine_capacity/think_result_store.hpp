#pragma once
#include "native_patch.hpp"

namespace resource::assettracker
{
// C_BaseEntity::ThinkSet hands back the new think function in 24 bytes that the caller provides. Without a think context
// it writes the first 16 of them with an instruction that only takes addresses divisible by 16, although the caller
// promises 8. The client's grenade explosion passes such an address, so the game crashed whenever a grenade predicted
// by the client ran out of fuse there. The path with a context already stores without that demand; now both do.
class ThinkResultStore
{
  public:
    native::Patch Prepare(std::uintptr_t host)
    {
        // movaps [rcx],xmm0, then movsd [rdx+710],xmm1 and movsd [rcx+10],xmm1
        patch_ = native::Expect(host + 0x7d71b9, {0x0f, 0x29, 0x01, 0xf2, 0x0f, 0x11, 0x8a, 0x10, 0x07, 0x00, 0x00,
                                                  0xf2, 0x0f, 0x11, 0x49, 0x10},
                                "Client think code differs");
        patch_.after[1] = 0x11; // movups [rcx],xmm0
        return patch_;
    }
    void Publish() { published_ = true; }
    bool Active() const
    {
        return published_ && !std::memcmp(reinterpret_cast<const void *>(patch_.address), patch_.after.data(),
                                          patch_.after.size());
    }

  private:
    native::Patch patch_{};
    bool published_ = false;
};
} // namespace resource::assettracker
