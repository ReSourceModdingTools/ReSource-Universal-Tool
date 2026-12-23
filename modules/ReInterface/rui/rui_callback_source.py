"""Compile a widget author's own S3 callback source into the adjacent UI DLL."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import re
import shutil
from pathlib import Path

IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]{0,62}")
HEADER = Path(__file__).with_name("rui_callback_abi.hpp")


def build_callback(source, working, output, name, transform_bytes, native_version=39):
    from native_analysis import Image
    from rui_image_layer import compile_callback

    if not IDENTIFIER.fullmatch(name):
        raise ValueError("A source callback needs a native asset name that is a C++ identifier.")
    source = Path(source).resolve(strict=True)
    if source.suffix.lower() not in (".cpp", ".cc", ".cxx"):
        raise ValueError("Select a C++ callback source file.")
    cpp_path = source.as_posix()
    if '"' in cpp_path or any(ord(char) < 32 for char in cpp_path):
        raise ValueError("Invalid callback source path.")
    shutil.copyfile(HEADER, working / HEADER.name)
    translation_unit = working / "rui_authored.cpp"
    translation_unit.write_text(
        f'#define RUI_WIDGET_EXPORT {name}\n#define RUI_WIDGET_HIDDEN_EXPORT {name}__hidden\n'
        f'#define RUI_TRANSFORM_BYTES {transform_bytes}\n'
        f'#define RUI_NATIVE_VERSION {native_version}\n'
        f'#include "{HEADER.name}"\n#include "{cpp_path}"\n',
        encoding="utf-8",
    )
    compile_callback(working, translation_unit, output)
    exports = {item["name"] for item in Image(output).inventory()["exports"] if not item["forwarder"]}
    if name not in exports:
        raise ValueError(f'The authored DLL must export {name}. Define the function with RUI_VISIBLE.')
    return sorted(exports)


def export_template(output):
    output = Path(output)
    if output.suffix.lower() != ".cpp":
        raise ValueError("Choose a .cpp file for the callback template.")
    with output.open("x", encoding="utf-8") as file:
        file.write("""// Compiled by Build UI RPAK Bundle using the project's native asset name.
// RUI_CONTEXT exposes widget data and the utilities for the selected game.
RUI_VISIBLE
{
    const auto widget = RUI_CONTEXT;
    // Read or write the data offsets shown in the Native Components inspector.
    // Call widget.transforms(RUI_TRANSFORM_BYTES) to evaluate the compiled program.
    (void)widget;
}

RUI_HIDDEN
{
    // Optional updates while the widget is hidden.
}
""")
    return {"output": str(output.resolve())}
