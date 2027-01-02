"""python tests/sound_banks_check.py GAME: every sound bank RUT made in a game folder, 1 process per bank.

Checks against the game's own files (its biggest stock bank and audio.mprj): the groups of every play have the game's layout,
no route names a bus number the project lacks, every name and expression reference points at a real one. The banks the game
loads (banks.rson of the game and of its mods) must be clean: exit code 1 otherwise. Banks that only lie in the folder are listed.
"""
import mmap, re, sys
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('modules/ReAudition/audio_authoring', 'modules/ReDeploy/scripts', 'foundation/scripts', 'app/scripts')]
import bank_states as bs
from bank_states import NONE, event_records, records, u32, _walk, _play_references
import project_rows
def check(args):
    path, head, buses = args
    c = Counter()
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        strings, expressions = u32(data, 0x80), u32(data, 0x88)
        name = lambda ref: strings + ref < len(data) and (not ref or not data[strings + ref - 1])
        expression = lambda ref: not ref & 3 and expressions + ref + 8 <= len(data) and (u32(data, expressions + ref + 4) == NONE or name(u32(data, expressions + ref + 4)))
        for _, raw in event_records(data):
            c['events'] += 1
            for at, op, size in records(raw):
                if op: continue
                play = bytes(raw[at:at + size]); c['plays'] += 1
                try: c['groups'] += len(_walk(play, head))
                except (ValueError, IndexError): c['plays not in the layout'] += 1; continue
                for place, kind in _play_references(play, head):
                    ref = u32(play, place)
                    if kind in ('name', 'expression') and ref != NONE: c['references'] += 1; c['bad references'] += not (name if kind == 'name' else expression)(ref)
                for row in project_rows.routes(play): c['routes'] += 1; c['routes to a bus the game lacks'] += u32(play, row) >= buses
    return Path(path).stem, dict(c)
if __name__ == '__main__':
    ship = Path(sys.argv[1]) / 'audio/ship'; project = (ship / 'audio.mprj').read_bytes()
    head, buses = bs.game_layout(ship)[0], u32(project, 0xE8)
    game = Path(sys.argv[1])
    lists = [game / 'platform/scripts/audio/banks.rson', *game.glob('mods/*/scripts/audio/banks.rson'), *game.glob('platform/mods/*/scripts/audio/banks.rson')]
    loaded = {name for f in lists if f.is_file() for line in f.read_text(encoding='utf-8', errors='replace').splitlines()
              if not line.strip().startswith('//') for name in re.findall(r'name:\s*"([^"]+)"', line)}
    banks = sorted(p for p in ship.glob('*.mbnk') if bs.is_authored(p))
    print('game head', hex(head), 'buses', buses, 'banks RUT made', len(banks), 'in the bank lists', sorted(loaded))
    bad = 0
    with ProcessPoolExecutor() as pool:
        for stem, c in pool.map(check, [(str(p), head, buses) for p in banks]):
            wrong = c.get('plays not in the layout', 0) + c.get('bad references', 0) + c.get('routes to a bus the game lacks', 0)
            if stem in loaded: bad += wrong
            if wrong or stem in loaded: print('LOADED' if stem in loaded else 'on disk only', stem, c)
            else: print('on disk only', stem, 'fine', c.get('plays'))
    print('LOADED BANKS', 'BAD' if bad else 'ALL GOOD')
    sys.exit(bool(bad))
