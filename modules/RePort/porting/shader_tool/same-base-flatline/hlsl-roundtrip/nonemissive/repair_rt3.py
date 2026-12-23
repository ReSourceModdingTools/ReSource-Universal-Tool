"""Keep the native RT3 material ID and mip word in an integer register."""

import argparse
from pathlib import Path


def repair(source):
    old = (
        '  r0.y = min(0x0000ffff, (uint)r0.w);\n'
        '  bitmask.y = ((~(-1 << 16)) << 16) & 0xffffffff;'
        '  r0.y = (((uint)c_materialID << 16) & bitmask.y) | ((uint)r0.y & ~bitmask.y);\n'
        '  o3.x = r0.x ? r0.y : 0;'
    )
    new = '''  uint textureMipWord = min(65535u, (uint)r0.w);
  uint materialWord = ((uint)c_materialID & 65535u) << 16u;
  o3.x = r0.x != 0 ? materialWord | textureMipWord : 0u;'''
    found = source.count(old)
    if found != 1:  # not an assert: must still hold under python -O
        raise ValueError(f'Expected 1 RT3 material/mip pack sequence, found {found}')
    return source.replace(old, new)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(repair(args.source.read_text(encoding="utf-8")), encoding='utf-8')
