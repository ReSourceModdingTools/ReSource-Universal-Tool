#pragma once
#include "blender_bridge.hpp"
#include "model_metadata.hpp"
namespace rsr
{
ExportResult export_model_script(const BlenderTransferAsset &, BlenderTransferOptions = {}, bool include_only = false);
ExportResult export_model_script(const Package &, const Asset &, const BlenderTransferAsset &,
                                 BlenderTransferOptions = {}, bool include_only = false);
}
