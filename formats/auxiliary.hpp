#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct AuxiliaryDocument
{
    std::string type, name, text, json;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    std::vector<std::vector<std::string>> atlas_slices; // original UIMG auxiliary eight-float records
    std::vector<uint64_t> dependencies;
    std::vector<Range> extents; // tables the reader has sized
    Bytes script_bytes; // exact declared RTK script; preview text can omit trailing NUL
};
AuxiliaryDocument inspect_auxiliary(const Package &, const Asset &);
ExportResult export_auxiliary(const Package &, const Asset &);
std::string auxiliary_blocker(const Package &, const Asset &);
void test_auxiliary();
}
