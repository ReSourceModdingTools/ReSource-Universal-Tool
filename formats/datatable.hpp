#pragma once
#include "foundation/core.hpp"
#include <array>
#include <variant>

namespace rsr
{
enum class DataColumnType : std::uint32_t
{
    boolean = 0,
    integer = 1,
    real = 2,
    vector = 3,
    string = 4,
    asset = 5,
    asset_noprecache = 6
};
struct DataColumn
{
    std::string name;
    DataColumnType type;
    std::uint32_t row_offset = 0;
    Range source;
};
using DataValue = std::variant<bool, std::int32_t, float, std::array<float, 3>, std::string>;
struct DataCell
{
    DataValue value;
    Range source;
    // Preserve the exact original scalar/vector bits and PagePtr words. This
    // model is read-only; these fields do not authorize a package edit writer.
    std::array<std::uint32_t, 3> words{};
};
struct DataTable
{
    std::string logical_name;
    std::uint64_t guid = 0;
    std::uint32_t row_count = 0, row_stride = 0;
    std::vector<DataColumn> columns;
    std::vector<DataCell> cells; // row-major; stable owned values, no Package lifetime dependency
    const DataCell &at(std::size_t row, std::size_t column) const;
};
std::string_view datatable_type_name(DataColumnType type);
std::string datatable_name(const Asset &asset);
DataTable read_datatable(const Package &package, const Asset &asset);
// Eligibility concerns native CSV export. The typed reader also supports
// vector columns; their Alpha CSV spelling is not established by saved data.
std::string datatable_blocker(const Package &package, const Asset &asset);
ExportResult export_datatable(const Package &package, const Asset &asset);
// RPak v8 with 1 DTBL1 asset. path is what a script passes to GetDataTable ("datatable/....rpak"); every cell is a text.
// created is the FILETIME of the header.
Bytes write_text_datatable_pak(std::string_view path, const std::vector<std::string> &columns,
                               const std::vector<std::vector<std::string>> &rows, std::uint64_t created);
void test_datatable();
}
