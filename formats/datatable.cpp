#include "formats/datatable.hpp"
#include <bit>
#include <charconv>
#include <cmath>
#include <sstream>
#include <locale>

// Original reader from original S3 v1 DTBL package bytes, independently
// correlated with saved CSV output data. No existing exporter implementation.
namespace rsr
{
namespace
{
using U = std::uint64_t;
constexpr std::array<unsigned, 7> widths{4, 4, 4, 12, 8, 8, 8};
Range pointer(const Package &p, U field, U size)
{
    const auto v = p.view();
    const auto page = v.u32(field), offset = v.u32(field + 4);
    if (page >= p.segments.size())
        throw Error("DTBL PagePtr page index is invalid");
    const auto &s = p.segments[page];
    if (offset > s.size || size > s.size - offset)
        throw Error("DTBL PagePtr crosses its declared page");
    v.require(s.file_offset, s.size);
    return {s.file_offset + offset, size};
}
std::string string(const Package &p, U field, U &text_size)
{
    const auto location = pointer(p, field, 1);
    const auto page = p.view().u32(field);
    const auto &segment = p.segments[page];
    const auto limit = segment.size - (location.offset - segment.file_offset); // a string ends inside its page
    auto value = p.view().cstring(location.offset, static_cast<std::size_t>(limit));
    text_size += value.size();
    return value;
}
void quoted(std::string &output, std::string_view value)
{
    output += '"';
    for (char c : value)
    {
        if (c == '"')
            output += '"';
        output += c;
    }
    output += '"';
}
template <class T> std::string number(T value)
{
    std::array<char, 64> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec != std::errc{})
        throw Error("DTBL number could not be serialized");
    return {buffer.data(), result.ptr};
}
void csv_supported(const DataTable &table)
{
    for (const auto &c : table.cells)
    {
        if (const auto vector = std::get_if<std::array<float, 3>>(&c.value))
            for (const auto axis : *vector)
                if (!std::isfinite(axis))
                    throw Error("DTBL nonfinite vector CSV spelling is not admitted; "
                                "original axis bits remain in typed preview");
        if (const auto f = std::get_if<float>(&c.value); f && !std::isfinite(*f))
            throw Error("DTBL nonfinite float CSV spelling is not verified; "
                        "original bits remain available in typed preview");
    }
}
}
const DataCell &DataTable::at(std::size_t row, std::size_t column) const
{
    if (row >= row_count || column >= columns.size())
        throw Error("DTBL row or column index is out of range");
    return cells.at(row * columns.size() + column);
}
std::string_view datatable_type_name(DataColumnType type)
{
    constexpr std::array<std::string_view, 7> names{"bool",   "int",   "float",           "vector",
                                                    "string", "asset", "asset_noprecache"};
    const auto code = static_cast<unsigned>(type);
    if (code >= names.size())
        throw Error("DTBL column type is unsupported");
    return names[code];
}
std::string datatable_name(const Asset &asset)
{
    // DTBL v1 has no declared name pointer. Use the observed Alpha output's
    // unpadded uppercase GUID route, without inventing a friendly source name.
    auto guid = hex64(asset.guid);
    const auto first = guid.find_first_not_of('0');
    guid = first == std::string::npos ? "0" : guid.substr(first);
    for (auto &c : guid)
        if (c >= 'a' && c <= 'f')
            c = static_cast<char>(c - 'a' + 'A');
    return "datatable/0x" + guid + ".rpak";
}
DataTable read_datatable(const Package &p, const Asset &a)
{
    const bool titanfall = p.version == 7 && a.version == 0 && a.header.size == 32;
    const bool apex = p.version == 8 && a.version == 1 && a.header.size == 40;
    if (p.format != "rpak" || a.type != "dtbl" || (!titanfall && !apex))
        throw Error("DTBL reader requires RPak7 DTBL0/header32 or RPak8 DTBL1/header40");
    if (!p.storage)
        throw Error("DTBL package storage is absent");
    const auto v = p.view();
    v.require(a.header.offset, a.header.size);
    const auto h = a.header.offset;
    const auto columns = v.u32(h), rows = v.u32(h + 4), stride = v.u32(h + (titanfall ? 24 : 32));
    auto cell_widths = widths;
    if (titanfall)
        cell_widths[0] = 1;
    // Native DTBL0 ends with stride/alignment at 24; DTBL1 inserts opaque 8-byte metadata before them
    // and ends with an alignment word. Alpha does not interpret that metadata as row/column ownership,
    // so it is not rejected when nonzero. PagePtrs, strides and cell extents are checked independently;
    // column and row tables are page-extent checked below, so only the cell index must not overflow.
    if (columns && U(rows) > (std::numeric_limits<U>::max)() / columns)
        throw Error("DTBL dimensions overflow the cell index");
    if (rows && (!columns || !stride))
        throw Error("DTBL nonempty rows lack columns or a row stride");
    DataTable result;
    result.logical_name = datatable_name(a);
    result.guid = a.guid;
    result.row_count = rows;
    result.row_stride = stride;
    U text_size = 0;
    Range column_data{}, row_data{};
    if (columns)
        column_data = pointer(p, h + 8, U(columns) * 16);
    if (rows)
        row_data = pointer(p, h + 16, U(rows) * stride);
    result.columns.reserve(columns);
    for (U i = 0; i < columns; ++i)
    {
        const U at = column_data.offset + i * 16;
        const auto code = v.u32(at + 8), offset = v.u32(at + 12);
        if (code >= widths.size())
            throw Error("DTBL unknown column type " + std::to_string(code));
        if (offset > stride || cell_widths[code] > stride - offset)
            throw Error("DTBL column exceeds its declared row stride");
        result.columns.push_back({string(p, at, text_size), static_cast<DataColumnType>(code), offset, {at, 16}});
    }
    result.cells.reserve(static_cast<std::size_t>(U(columns) * rows));
    for (U r = 0; r < rows; ++r)
        for (const auto &column : result.columns)
        {
            const U at = row_data.offset + r * stride + column.row_offset;
            const auto code = static_cast<unsigned>(column.type);
            DataCell cell;
            cell.source = {at, cell_widths[code]};
            for (unsigned i = 0; i < cell_widths[code] / 4; ++i)
                cell.words[i] = v.u32(at + i * 4);
            if (titanfall && code == 0)
                cell.words[0] = v.u8(at);
            switch (column.type)
            {
            case DataColumnType::boolean:
                cell.value = cell.words[0] != 0;
                break;
            case DataColumnType::integer:
                cell.value = std::bit_cast<std::int32_t>(cell.words[0]);
                break;
            case DataColumnType::real:
                cell.value = std::bit_cast<float>(cell.words[0]);
                break;
            case DataColumnType::vector:
                cell.value =
                    std::array<float, 3>{std::bit_cast<float>(cell.words[0]), std::bit_cast<float>(cell.words[1]),
                                         std::bit_cast<float>(cell.words[2])};
                break;
            default:
                cell.value = string(p, at, text_size);
                break;
            }
            result.cells.push_back(std::move(cell));
        }
    return result;
}
std::string datatable_blocker(const Package &p, const Asset &a)
{
    try
    {
        csv_supported(read_datatable(p, a));
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ExportResult export_datatable(const Package &p, const Asset &a)
{
    const auto table = read_datatable(p, a);
    csv_supported(table);
    std::string output;
    for (std::size_t c = 0; c < table.columns.size(); ++c)
    {
        if (c)
            output += ',';
        quoted(output, table.columns[c].name);
    }
    output += '\n';
    // One classic-locale stream reused for every vector cell (decimal commas never corrupt CSV).
    std::ostringstream text;
    text.imbue(std::locale::classic());
    for (std::size_t r = 0; r < table.row_count; ++r)
    {
        for (std::size_t c = 0; c < table.columns.size(); ++c)
        {
            if (c)
                output += ',';
            const auto &value = table.at(r, c).value;
            if (const auto b = std::get_if<bool>(&value))
                output += *b ? "true" : "false";
            else if (const auto i = std::get_if<std::int32_t>(&value))
                output += number(*i);
            else if (const auto f = std::get_if<float>(&value))
                output += number(*f);
            else if (const auto vector = std::get_if<std::array<float, 3>>(&value))
            {
                // Alpha's declared CSV field is a quoted <x,y,z>, with ordinary
                // ostream defaultfloat/precision6 formatting and no axis spaces.
                text.str({});
                text << '<' << (*vector)[0] << ',' << (*vector)[1] << ',' << (*vector)[2] << '>';
                quoted(output, text.str());
            }
            else
                quoted(output, std::get<std::string>(value));
        }
        output += '\n';
    }
    for (std::size_t c = 0; c < table.columns.size(); ++c)
    {
        if (c)
            output += ',';
        quoted(output, datatable_type_name(table.columns[c].type));
    }
    auto path = table.logical_name;
    path.replace(path.size() - 5, 5, ".csv");
    ExportResult result;
    result.files.push_back({std::move(path), Bytes(output.begin(), output.end())});
    return result;
}
}
