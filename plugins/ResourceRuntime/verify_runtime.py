"""Check, as file data, that a game build has the unique client-state pattern the plugin discovers at runtime.

Works on any build; never loads or runs Apex. The tested-build hashes are reported, not required."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('game', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    image = (args.game/'r5apex.exe').read_bytes()
    executable_hash = hashlib.sha256(image).hexdigest()
    sdk_hash = hashlib.sha256((args.game/'gamesdk.dll').read_bytes()).hexdigest()
    tested = (executable_hash == '40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f' and
              sdk_hash == '0b2c4f8000b6a9fcbe6f23760dec5e4cd2b25ce53e1434c0c21676e307cbdc3e')
    nt = struct.unpack_from('<I', image, 0x3c)[0]
    count = struct.unpack_from('<H', image, nt+6)[0]
    optional_size = struct.unpack_from('<H', image, nt+20)[0]
    image_size = struct.unpack_from('<I', image, nt+24+56)[0]
    sections = nt+24+optional_size
    pattern = re.compile(re.escape(b'\x0f\x84')+b'.{4}'+re.escape(b'\x48\x8d\x0d')+b'.{4}'+re.escape(b'\x48\x83\xc4\x28'), re.DOTALL)
    matches = []
    for i in range(count):
        section = sections+40*i
        virtual_size, rva, raw_size, raw_offset = struct.unpack_from('<IIII', image, section+8)
        flags = struct.unpack_from('<I', image, section+36)[0]
        if not flags & 0x20000000: continue
        for match in pattern.finditer(image[raw_offset:raw_offset+min(raw_size, virtual_size)]):
            source_rva = rva+match.start()
            displacement = struct.unpack_from('<i', match.group(), 9)[0]
            matches.append((source_rva, source_rva+13+displacement))
    if len(matches) != 1 or not 0 <= matches[0][1] <= image_size-0x34a20:
        raise RuntimeError(f'Native client anchor is missing/ambiguous/outside image: {matches}')
    result = {'profile':'s3-native-channel-v1', 'tested_build':tested, 'executable_sha256':executable_hash,
              'sdk_sha256':sdk_hash, 'client_anchor_rva':hex(matches[0][0]), 'client_state_rva':hex(matches[0][1]),
              'file_anchor_validation':'passed', 'runtime_vtable_hook_tested':False, 'game_executed':False}
    args.output.write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(('Tested build' if tested else 'Other build') + ': unique client-state pattern found; no game execution.')

if __name__ == '__main__': main()
