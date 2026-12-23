#pragma once
#include "formats/blender_bridge.hpp"
namespace rsr
{
// Original RMAX v3 serializer over the decoded model/clip facade.
ExportResult export_blender_rmax(const BlenderTransferAsset &, BlenderTransferOptions = {});
void test_rmax_export();
}
