"""Build the opt-in R5 SDK client capture bridge using the existing MSVC runner."""

from pathlib import Path
import shutil
import sys
import tempfile

source = Path(__file__).resolve().parent
root = source.parents[1]
sys.path[:0] = [str(root), str(Path(__file__).resolve().parents[2] / 'modules/ReInterface/rui')]
from rui_image_layer import compile_callback


def main():
    staging = root / "build"
    staging.mkdir(exist_ok=True)
    name = "ResourceRuiCapture.dll"
    output = source / "bin" / name
    output.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="rui-capture-", dir=staging) as directory:
        work = Path(directory)
        shutil.copyfile((Path(__file__).resolve().parents[2] / 'modules/ReInterface/rui_scene_protocol.hpp'), work / "rui_scene_protocol.hpp")
        for file in ("s3_capture_plugin.cpp", "scene_share.hpp"):
            shutil.copyfile(source / file, work / file)
        compile_callback(work, work / "s3_capture_plugin.cpp", work / name)
        shutil.copyfile(work / name, output)
    print(output)


if __name__ == "__main__":
    main()
