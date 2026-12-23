"""Create a small source-inclusive delivery; exclude objects, test EXEs and caches."""
import argparse
import json
import hashlib
from pathlib import Path
import zipfile

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    receipt = json.loads((root / "build/test-results.json").read_text(encoding="utf-8-sig"))
    if not receipt.get("offline_tests_passed"):
        raise RuntimeError("Run the build and offline tests before packaging")
    manifest = json.loads((root / "build/delivery.json").read_text(encoding="utf-8-sig"))
    for row in manifest["files"] + manifest["sources"]:
        path = (root / row["path"]).resolve()
        if not path.is_relative_to(root) or hashlib.sha256(path.read_bytes()).hexdigest().lower() != row["sha256"].lower():
            raise RuntimeError(f"Source/payload changed since tested build: {row['path']}")
    files = [root / n for n in ("README.md", "Build.ps1", "Install.ps1", "generate_schema.py", "package.py", "schema.json", "mod.vdf",
             "build/ResourceRuntime.dll", "build/delivery.json", "build/test-results.json")]
    for folder in ("src", "include", "scripts", "tests"):
        files.extend(p for p in (root / folder).rglob("*") if p.is_file() and "__pycache__" not in p.parts)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(set(files)):
            archive.write(path, "ResourceRuntime-0.1.0/" + path.relative_to(root).as_posix())
    print(f"{args.output}: {args.output.stat().st_size:,} bytes")

if __name__ == "__main__": main()
