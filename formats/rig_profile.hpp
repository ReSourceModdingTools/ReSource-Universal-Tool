#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct NativeRigProfile
{
    Range studio;
    unsigned studio_profile = 0, bones = 0;
    std::uint64_t bone_headers = 0, bone_data = 0, linear_bones = 0, attachments = 0;
    unsigned attachment_count = 0;
    std::string native_export_blocker;
};
// Compact Studio16+ referenced ranges; offsets remain relative to studio.
// Empty native_export_blocker proves all nonempty regions admitted by this
// exact native profile. Otherwise studio is only a bounded preview window.
NativeRigProfile inspect_native_rig_profile(const Package &, const Asset &);
void test_rig_profiles();
}
