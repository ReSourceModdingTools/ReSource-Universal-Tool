#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
// Game/format profile id that ReBuild project and draft documents target (the S3 rBSP 47 runtime).
inline constexpr const char *map_target_profile_id = "apex-s3";
inline constexpr std::size_t map_project_max_bytes = ~std::size_t(0);
// Original versioned project interchange; preserves terrain, IDs and brush data.
bool parse_project(std::string_view input, Document &output, std::string &error);
// editor_annotations = false leaves the editor-only notes out (build snapshots and runtime documents).
bool serialize_project(const Document &input, std::string &output, std::string &error,
                       bool editor_annotations = true);
}
