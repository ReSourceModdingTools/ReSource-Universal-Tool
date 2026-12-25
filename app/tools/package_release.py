"""Build the public Windows release zip from the git-publishable file set.

The publishable set is whatever git would publish (tracked plus untracked files that .gitignore
does not exclude). It is copied into a fresh staging folder and built there with
`build.ps1 -Release`. The release then holds every staged file except paths that a .gitattributes
file declares `export-ignore` (source code, tests, build scripts and other build-only material,
each declared beside the files it describes) and build intermediates. No local settings, caches or
user state can enter the zip because the staging folder never held any.

The zip carries MANIFEST.json (SHA-256 of every file) and SOURCE.txt (the source repository, from
--source or the git remote, for the GPL). It must pass a privacy scan built from the packaging machine's own
identity, and its unzipped copy must start: every Python import that resolves in the repository
must resolve in the release, and the host must run the CLI commands named by --check-command.

    python app/tools/package_release.py --out <folder>
"""

import argparse
import ast
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[2]
HOST = PurePosixPath("build/resource_universal.exe")
SCRIPTS = "scripts"

# Build scratch that build.ps1 and the .NET/MSVC toolchains leave beside their outputs; never runtime
# files. Applied only to files the build created; publishable files are always shipped.
INTERMEDIATE = re.compile(
    r'(?i)(^|/)(obj|obj-[^/]*|[^/]*-obj|dotnet-[^/]*|compiler-check|__pycache__|bin/(debug|release))/'
    r'|\.(obj|o|lib|exp|pdb|ilk|idb|iobj|ipdb|rsp|log|pyc)$|(^|/)(nuget\.config|compile\.cmd|compiler-environment\.cmd|build-result\.json)$'
)


def git(*args, check=True):
    result = subprocess.run(["git", "-c", "safe.directory=*", *args], cwd=ROOT, check=check, capture_output=True)
    return result.stdout.decode("utf-8").strip() if result.returncode == 0 else ""


def version():
    rc = (Path(__file__).resolve().parents[2] / 'foundation/res/rut.rc').read_text(encoding="utf-8")
    numbers = re.search(r"(?m)^PRODUCTVERSION\s+([\d,]+)$", rc)[1].split(",")
    while len(numbers) > 3 and numbers[-1] == "0":
        numbers.pop()
    return ".".join(numbers)


def source_url(given):
    remotes = git("remote", check=False).split()
    remote = given or (git("remote", "get-url", remotes[0], check=False) if remotes else "")
    if not remote:
        raise SystemExit("No git remote and no --source: the release must name its source repository")
    remote = re.sub(r"^git@([^:]+):", r"https://\1/", remote)
    remote = re.sub(r"^(https?://)[^/@]+@", r"\1", remote)
    return remote.removesuffix(".git")


def publishable():
    listing = git("ls-files", "-z", "--cached", "--others", "--exclude-standard")
    # Tracked files that .gitignore now excludes (e.g. game files kept only locally) are not published.
    excluded = set(git("ls-files", "-z", "--cached", "--ignored", "--exclude-standard").split("\0"))
    names = sorted({name for name in listing.split("\0") if name and name not in excluded and (ROOT / name).is_file()})
    for name in names:
        relative = PurePosixPath(name)
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError(f"Invalid publishable path {name}")
    return names


def export(names, staging):
    for name in names:
        target = staging / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, target)


def build(staging):
    command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(staging / "build.ps1"), "-Release"]
    subprocess.run(command, cwd=staging, check=True)


def export_ignored(names):
    # The .gitattributes declarations are read from the repository; paths need not exist there.
    result = subprocess.run(
        ["git", "-c", "safe.directory=*", "check-attr", "-z", "--stdin", "export-ignore"],
        cwd=ROOT, check=True, capture_output=True, input=("\0".join(names) + "\0").encode("utf-8"),
    ).stdout.decode("utf-8").split("\0")
    return {result[i] for i in range(0, len(result) - 2, 3) if result[i + 2] == "set"}


def runtime_files(staging, names):
    shipped = set(names)
    staged = []
    for folder, directories, files in os.walk(staging):
        directories.sort()
        for name in sorted(files):
            relative = Path(folder, name).relative_to(staging).as_posix()
            if relative in shipped or not INTERMEDIATE.search(relative):
                staged.append(relative)
    ignored = export_ignored(staged)
    return [(relative, staging / relative) for relative in staged if relative not in ignored]


def pack(target, files, release, rut_license, source):
    hashes = {}
    text = f"ReSource Universal Tool {release} is licensed under {rut_license}.\nSource code: {source}\n"
    files = [*files, ("SOURCE.txt", text.encode("utf-8"))]
    with ZipFile(target, "x", ZIP_DEFLATED, compresslevel=6) as archive:
        for name, item in files:
            data = item if isinstance(item, bytes) else item.read_bytes()
            hashes[name] = hashlib.sha256(data).hexdigest()
            archive.writestr("RUT/" + name, data)
        manifest = {"version": release, "kind": "win64", "rutLicense": rut_license, "source": source, "sha256": hashes}
        archive.writestr("RUT/MANIFEST.json", json.dumps(manifest, indent=2) + "\n")
    return hashes


def identity_markers():
    # The packaging machine's own identity: its home folder and the configured git author.
    home = Path.home()
    markers = {str(home).lower(), home.as_posix().lower(), "\\users\\" + home.name.lower() + "\\", "/users/" + home.name.lower() + "/"}
    for key in ("user.name", "user.email"):
        value = git("config", key, check=False).lower()
        markers |= {value, value.split("@")[0]} if value else set()
    return sorted(m for m in markers if len(m) >= 4)


def verify_archive(target, expected, source):
    # The declared source repository is public by design, even when its owner is the git author.
    public = [source.lower().removesuffix(".git").encode(enc) for enc in ("utf-8", "utf-16-le", "utf-16-be")]
    patterns = [m.encode(enc) for m in identity_markers() for enc in ("utf-8", "utf-16-le", "utf-16-be")]
    hits = []
    actual = {}
    with ZipFile(target) as archive:
        for entry in archive.infolist():
            data = archive.read(entry)
            name = entry.filename.removeprefix("RUT/")
            lower = data.lower()
            for url in public:
                lower = lower.replace(url, b"")
            if any(p in lower or p in entry.filename.lower().encode() for p in patterns):
                hits.append(f"{target.name}/{entry.filename}")
            if name == "MANIFEST.json":
                if json.loads(data)["sha256"] != expected:
                    raise ValueError(f"Manifest mismatch in {target.name}")
            else:
                actual[name] = hashlib.sha256(data).hexdigest()
        if actual != expected or len(archive.infolist()) != len(expected) + 1:
            raise ValueError(f"Archive verification failed for {target.name}")
    return hits


def imports(path):
    try:
        tree = ast.parse(path.read_bytes(), str(path))
    except SyntaxError:
        return
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            yield from (alias.name for alias in node.names)
        elif isinstance(node, ast.ImportFrom) and not node.level and node.module:
            yield node.module


def resolves(tree, origin, module):
    # Search order shared by RUT scripts: the importing folder and its parents, then scripts/.
    folders = [*origin.parents[: len(origin.relative_to(tree).parts)], *tree.glob("*/" + SCRIPTS), *tree.glob("*/*/" + SCRIPTS)]
    parts = module.split(".")
    for folder in folders:
        base = folder.joinpath(*parts[:-1])
        if (base / (parts[-1] + ".py")).is_file() or (base / parts[-1]).is_dir() or (folder / (parts[0] + ".py")).is_file():
            return True
    return False


def missing_imports(release):
    # Every import that the repository satisfies must also be satisfied by the release.
    missing = set()
    for path in sorted(release.rglob("*.py")):
        relative = path.relative_to(release)
        for module in set(imports(path)):
            if module.split(".")[0] in sys.stdlib_module_names:
                continue
            if resolves(ROOT, ROOT / relative, module) and not resolves(release, path, module):
                missing.add(f"{relative.as_posix()}: {module}")
    return sorted(missing)


def verify_unzipped(target, commands):
    with tempfile.TemporaryDirectory() as temporary:
        with ZipFile(target) as archive:
            archive.extractall(temporary)
        release = Path(temporary, "RUT")
        failures = [f"missing import {item}" for item in missing_imports(release)]
        host = release / HOST
        if not host.is_file():
            return failures + [f"missing host {HOST}"]
        for command in commands:
            result = subprocess.run([str(host), command, "--help"], cwd=release, capture_output=True, timeout=300)
            text = (result.stdout + result.stderr).decode("utf-8", "replace")
            if result.returncode or not text.strip():
                failures.append(f"{command}: exit {result.returncode} {text.strip()[-300:]}")
        return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True, help="folder that receives the zip")
    parser.add_argument("--staging", type=Path, help="empty folder for the export and build (default: temporary)")
    parser.add_argument("--source", help="source repository URL for SOURCE.txt (default: the first git remote)")
    parser.add_argument("--check-command", action="append", default=[], help="CLI command the unzipped host must run with --help (repeatable)")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    release = version()
    rut_license = "GPL-3.0-or-later"
    source = source_url(args.source)
    with tempfile.TemporaryDirectory() as temporary:
        staging = (args.staging or Path(temporary, "staging")).resolve()
        if staging.exists() and any(staging.iterdir()):
            raise SystemExit(f"Staging folder is not empty: {staging}")
        staging.mkdir(parents=True, exist_ok=True)
        names = publishable()
        export(names, staging)
        print(f"Exported {len(names)} publishable files")
        build(staging)
        files = runtime_files(staging, names)
        target = Path(temporary) / f"RUT-{release}-win64.zip"
        hashes = pack(target, files, release, rut_license, source)
        hits = verify_archive(target, hashes, source)
        if hits:
            raise SystemExit("Privacy scan failed\n" + "\n".join(hits))
        failures = verify_unzipped(target, args.check_command)
        if failures:
            raise SystemExit("Unzipped release check failed\n" + "\n".join(failures))
        size = target.stat().st_size
        shutil.copyfile(target, out / target.name)
        print(f"{target.name}  {size:,} bytes  {len(hashes)} files SHA-256 verified  0 privacy hits  "
              f"imports and {len(args.check_command)} commands verified")


if __name__ == "__main__":
    main()
