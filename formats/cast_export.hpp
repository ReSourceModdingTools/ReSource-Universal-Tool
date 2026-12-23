#pragma once
#include "formats/blender_bridge.hpp"
namespace rsr
{
// Original CAST v1 serializer over decoded native assets; no RSX exporter code.
ExportResult export_blender_cast(const BlenderTransferAsset &, BlenderTransferOptions = {});
void test_cast_export();
}
