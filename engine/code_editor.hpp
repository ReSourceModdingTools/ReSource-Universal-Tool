#pragma once
#include "foundation/text.hpp"
#include "imgui.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rsr
{
// The source view shared by ReSearch text assets and rewire: rsr::highlight_text colouring
// over an ImGui multiline input, with a line number gutter.
struct CodeSpan
{
    std::size_t first = 0, last = 0;
    ImU32 color = 0;
};
struct CodeCache
{
    std::string source;
    TextSyntax syntax = TextSyntax::script;
    std::vector<std::size_t> lines;
    std::vector<CodeSpan> spans;
};
struct CodeMark
{
    std::size_t first = 0, last = 0;
    ImU32 fill = 0;
}; // byte range, drawn behind the text
struct CodeLineMark
{
    std::size_t line = 0;
    ImU32 color = 0;
}; // zero based line, tinted row and gutter bar
// Optional help while typing: a completion list, a line with the signature of the call at the cursor and hover text.
struct CodeAssistItem
{
    std::string label, insert;
    std::size_t id = 0; // the provider's own
    ImU32 color = 0;
};
class CodeAssist
{
  public:
    virtual ~CodeAssist() = default;
    // Names for the word that ends at cursor; first receives its start. Empty: no list.
    virtual std::vector<CodeAssistItem> complete(std::string_view text, std::size_t cursor, std::size_t &first) = 0;
    virtual std::string detail(const CodeAssistItem &item) = 0; // asked for visible rows only
    // first and last receive the range of the current argument in the returned line.
    virtual std::string signature(std::string_view text, std::size_t cursor, std::size_t &first, std::size_t &last) = 0;
    virtual std::string hover(std::string_view text, std::size_t offset) = 0;
};
struct CodeAssistState
{
    std::vector<CodeAssistItem> items;
    std::size_t first = 0, last = 0; // bytes the chosen item replaces
    int selected = 0, move = 0, apply = -1;
    bool open = false, moved = false, applied = false, scroll = false;
    std::string signature, hover;
    std::size_t signature_at = SIZE_MAX, mark_first = 0, mark_last = 0, hover_at = SIZE_MAX;
};
struct CodeEditor
{
    TextSyntax syntax = TextSyntax::script; // what the text is, for its colours
    CodeCache cache;
    std::vector<CodeMark> marks; // sorted or not; drawn when visible
    std::vector<CodeLineMark> line_marks;
    std::size_t goto_offset = SIZE_MAX, goto_length = 0;
    std::size_t cursor = 0, selection_first = 0, selection_last = 0;
    bool focus = false;  // take keyboard focus on a goto
    bool reload = false; // the caller changed the text outside the widget
    CodeAssist *assist = nullptr; // null: no list, no signature line, no hover text
    CodeAssistState assisting;
};
// Draws into the remaining content region. Returns true when the user changed the text.
bool code_editor(CodeEditor &editor, ImFont *mono, std::string &text, bool editable);
}
