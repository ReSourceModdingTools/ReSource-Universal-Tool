"""Run a portable subset of the direct RePak 1.4.0 compatibility matrix."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import struct
import tempfile

from smoke_test import fixture
from verify_package import compare, inspect

REPAK_140_SHA256 = "20eb97ca25c7a54cc8eabdaeb863ebee529794d47bcb6d40881129a8361629ac"


def call(exe, *arguments):
    result = subprocess.run(
        [str(exe), *map(str, arguments)],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=90,
        text=True,
        errors="replace",
    )
    if result.returncode:
        raise RuntimeError(f"{exe.name} returned {result.returncode}\n{result.stdout}{result.stderr}")
    return result.stdout.strip()


def check(oracle, candidate, root):
    identity_count = 0
    for route in ("", "models/first.rmdl", "Models\\First.rmdl", "ui//atlas", "café/réseau.rpak", "țărm.rpak"):
        for command in ("-pakguid", "-uimghash"):
            assert call(oracle, command, route) == call(candidate, command, route), (command, route)
            identity_count += 1

    source, document = fixture(root)
    texture = root / "assets" / "texture" / "test.dds"
    dds = bytearray(texture.read_bytes())
    # Spell out the one mip so the fixture uses RePak's accepted DDS profile.
    struct.pack_into("<I", dds, 8, 0x2100F)
    struct.pack_into("<I", dds, 28, 1)
    texture.write_bytes(dds)
    document["files"][0]["images"][0]["path"] = "ui//first"
    document["files"][0]["images"][0]["cropInsetTop"] = 0.125
    fixtures = {}
    for version in (7, 8):
        files = []
        for label, tool in (("repak", oracle), ("repackage", candidate)):
            destination = root / f"{label}-{version}"
            output = dict(
                document,
                version=version,
                assetsDir=str(root / "assets"),
                outputDir=str(destination),
                keepDevOnly=version == 8,
            )
            source.write_text(json.dumps(output), encoding="utf-8")
            call(tool, source)
            files.append(destination / "atlas_test.rpak")
        normalized = compare(inspect(files[1], True), inspect(files[0], True), True)
        assert not any(normalized.values()), normalized
        fixtures[version] = files[0]

    results = {
        "identity_matches": identity_count,
        "normalized_atlas_matches": len(fixtures),
        "raw_zstd_roundtrips": 0,
        "oracle_v7_reserved_field_rewrites": 0,
    }
    for version, path in fixtures.items():
        raw = path.read_bytes()
        for level in (-5, 6, 22):
            for encoder, decoder in ((oracle, candidate), (candidate, oracle)):
                target = root / "roundtrip.rpak"
                shutil.copyfile(path, target)
                call(encoder, "-compress", target, level, 1)
                assert target.read_bytes()[7] & 0x80
                call(decoder, "-decompress", target)
                decoded = target.read_bytes()
                if decoded == raw:
                    results["raw_zstd_roundtrips"] += 1
                else:
                    # RePak's v7 standalone decoder can set bytes 48..55
                    # (the v8 decoded-size slot). Validate the whole rest of the file.
                    assert version == 7 and decoder == oracle and len(decoded) == len(raw)
                    assert decoded[:48] == raw[:48] and decoded[56:] == raw[56:]
                    assert int.from_bytes(decoded[48:56], "little") == len(raw)
                    results["oracle_v7_reserved_field_rewrites"] += 1
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repak_140", type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("repackage", type=lambda path: Path(path).resolve(strict=True))
    args = parser.parse_args()
    digest = hashlib.sha256(args.repak_140.read_bytes()).hexdigest()
    if digest != REPAK_140_SHA256:
        parser.error("Reference executable SHA-256 does not match the pinned RePak 1.4.0 release.")
    with tempfile.TemporaryDirectory(prefix="repackage-oracle-") as folder:
        print(json.dumps(check(args.repak_140, args.repackage, Path(folder)), indent=2))


if __name__ == "__main__":
    main()
