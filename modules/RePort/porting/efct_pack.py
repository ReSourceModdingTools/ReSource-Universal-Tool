"""JSON-driven S3 EFCT2 / RPAK8 packer (native encoder via the RUT host).

Consumes explicit compiled EFCT records, never PCF values or guessed defaults.
Structural output requires separate native/runtime validation before release.
"""

import hashlib
import json
import subprocess
import tempfile
from pathlib import Path


def host_executable():
    """RUT host whose verified EFCT encoder (rsr::efct_edit::encode_efct_asset) writes the package."""
    from porting_core import host_executable as shared_host

    return shared_host()


def pack(document):
    """Pack a resource-efct-pack-v1 document into a standalone RPak8 of EFCT assets.

    Delegates to the native `efct-pack` command, whose encoder reproduces the shipped
    effects.rpak layout (22086/22090 assets byte-identical; the rest differ only by dead
    child-link bytes the loader ignores). The former Python layout wrote the child count
    into the scripts pointer (+0x20) and reordered elements, and was retired 2026-12-12.
    """
    host = host_executable()
    if not host.is_file():
        raise FileNotFoundError(f'RUT host not found for EFCT packing: {host}')
    with tempfile.TemporaryDirectory(prefix='rut-efct-pack-') as work:
        source = Path(work) / 'effects.json'
        target = Path(work) / 'effects.rpak'
        source.write_text(json.dumps(document), encoding='utf-8')
        done = subprocess.run(
            [str(host), 'efct-pack', str(source), str(target)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if done.returncode != 0 or not target.is_file():
            raise ValueError(
                'EFCT packing failed: ' + ((done.stderr or done.stdout).strip()[-2000:] or f'exit {done.returncode}')
            )
        return target.read_bytes()


def pack_file(manifest, output):
    source = Path(manifest)
    output = Path(output)
    from porting_core import fits_in_memory

    if not fits_in_memory(source.stat().st_size):
        raise ValueError('EFCT manifest does not fit in available memory')
    payload = pack(json.loads(source.read_text(encoding='utf-8-sig')))
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(payload)
    return dict(
        schema='resource-efct-pack-receipt-v1',
        output=str(output.resolve()),
        bytes=len(payload),
        sha256=hashlib.sha256(payload).hexdigest(),
        nativeValidated=False,
        inGameValidated=False,
    )
