"""Compile every QC, SMD, DMX and MDL below the given folders with ReMDL and group the failures by cause.

    python tests/studio_corpus_report.py --remdl remdl.exe --out FOLDER [--kinds qc,smd] ROOT_OR_LIST...

A ROOT_OR_LIST is a folder, 1 source file, or a .txt file with 1 path per line. Outputs of each compile are
deleted as soon as it is judged; only the result table stays.
"""
import argparse
import collections
import json
import pathlib
import re
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor

MODEL_COMMAND = re.compile(r"^\s*\$(body|bodygroup|model)\b", re.I | re.M)


def sources(roots, kinds):
    seen = {}
    for root in roots:
        path = pathlib.Path(root)
        if path.suffix.lower() == ".txt":
            found = [pathlib.Path(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
        elif path.is_file():
            found = [path]
        else:
            found = [item for item in path.rglob("*") if item.is_file()]
        for item in found:
            if item.suffix.lower().lstrip(".") in kinds:
                seen.setdefault(str(item.resolve()).lower(), item)
    return sorted(seen.values())


def cause(message):
    """The message without the names and numbers of 1 asset, so equal causes group together."""
    message = re.sub(r"^ReMDL: ", "", message.strip().splitlines()[-1] if message.strip() else "no message")
    message = re.sub(r"[A-Za-z]:[\\/][^\r\n]*?\.(qci?|smd|dmx|mdl|rmdl)\b(\(\d+\))?", "<file>", message, flags=re.I)
    message = re.sub(r"'[^']*'", "<name>", message)
    return re.sub(r"(?<![\w$])-?\d[\d.,]*", "N", message)[:220]


def run(command, seconds):
    try:
        result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace",
                                timeout=seconds)
    except subprocess.TimeoutExpired:
        return 3, f"no result after {seconds} seconds"
    return result.returncode, result.stderr


def judge(remdl, source, target, seconds):
    with tempfile.TemporaryDirectory(prefix="remdl-corpus-") as folder:
        work = pathlib.Path(folder)
        if source.suffix.lower() in (".mdl", ".rmdl"):
            code, message = run([remdl, "decompile", "--out", str(work / "source"), "--jobs", "2", str(source)],
                                seconds)
            if code:
                return code, "decompile", message
            documents = sorted((work / "source").rglob("*.qc"))
            if not documents:
                return 1, "decompile", "no QC written"
            source, stage = documents[0], "recompile"
        else:
            stage = "compile"
        command = [remdl, "compile", "--target", target, "--out", str(work / "built"), "--jobs", "2"]
        if source.suffix.lower() == ".qc" and target != "tf2" \
                and not MODEL_COMMAND.search(source.read_text(encoding="latin-1")):
            command += ["--outputs", "rrig,rseq"]
        code, message = run(command + [str(source)], seconds)
        shutil.rmtree(work / "built", ignore_errors=True)
        return code, stage, message


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--remdl", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--kinds", default="qc")
    parser.add_argument("--target", default="apex-s3")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("roots", nargs="+")
    options = parser.parse_args()
    options.remdl = str(pathlib.Path(options.remdl).resolve())
    files = sources(options.roots, set(options.kinds.lower().split(",")))
    with ThreadPoolExecutor(options.jobs) as pool:
        results = list(pool.map(lambda item: judge(options.remdl, item, options.target, options.timeout), files))
    groups = collections.defaultdict(list)
    rows = []
    for item, (code, stage, message) in zip(files, results):
        reason = "" if code == 0 else f"{stage}: {cause(message)}"
        rows.append({"source": str(item), "code": code, "reason": reason, "message": message.strip()[-400:]})
        if code:
            groups[reason].append(item)
    pathlib.Path(options.out).write_text(json.dumps(rows, indent=1), encoding="utf-8")
    print(f"{len(files) - sum(map(len, groups.values()))} of {len(files)} sources compile for {options.target}")
    for reason, items in sorted(groups.items(), key=lambda group: -len(group[1])):
        print(f"{len(items):5}  {reason}\n         e.g. {items[0].name}")


if __name__ == "__main__":
    main()
