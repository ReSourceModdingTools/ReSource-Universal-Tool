"""What a command changed in the picture: pictures from before and after it, compared against how the game moves by itself."""

from __future__ import annotations

import json
from pathlib import Path
import time

# Pictures from before. Each is checked against the earlier ones, and what differs then is the game moving by itself.
# Measured on a held view with a weapon that sways, 60 pictures without a change: 3 pictures half a second apart took
# this movement for a change in 33% of the cases, 8 in none of 44.
BEFORE = 8
LEAST = 3  # 2 show a movement, 1 more checks it
SCALE = 'host_timescale'
VIEW = 'entity p = GetPlayerArray()[0]; return [ p.EyePosition(), p.EyeAngles() ]'
HOLD = 'foreach ( entity p in GetPlayerArray() ) p.%sControlsOnServer()'
ROWS, COLUMNS = ('upper', 'middle', 'lower'), ('left', 'centre', 'right')


class Look:
    """with Look(...) as look: send something; look.after(answer)"""

    def __init__(self, console, order, take, compare):
        self.console, self.order, self.take, self.compare = console, order, take, compare
        self.folder = Path(order['output'] or console.game / 'platform/ReSourceGraphicsDebug' / time.strftime('look-%Y%m%d-%H%M%S')).resolve()
        if self.folder.exists() and any(self.folder.iterdir()):
            raise ValueError(f'The output folder is not empty: {self.folder}')
        self.held, self.scale, self.why = False, None, None

    def __enter__(self):
        try:
            if self.order['still']:
                self._script(HOLD % 'Freeze', False)
                self.held = True
            if self.order['slow'] is not None:
                (before,) = self.console.convars([SCALE])['convars']
                self.scale = before['value']
                self.console.convars([SCALE], [f"{self.order['slow']:g}"])
            self.view = self._script(VIEW, 'body')
            # The same time passes between the pictures from before as between the last of them and the change.
            self.old = self._series('before', self.order['before'], self.order['delay'])
        except (RuntimeError, ValueError, OSError) as error:
            self._failed(error)
        except BaseException:
            self._let_go()
            raise
        return self

    def _failed(self, error):
        """Pictures that do not work cost only themselves: the command is still sent and answered."""
        self.why = self.why or str(error)
        self._let_go()

    def __exit__(self, *_):
        self._let_go()

    def _let_go(self):
        """Put the speed back and let the players move again, as far as the game still runs."""
        try:
            if self.scale is not None:
                self.console.convars([SCALE], [self.scale])
        except (RuntimeError, ValueError, OSError) as error:
            self.why = self.why or f'{SCALE} was not put back: {error}'
        self.scale = None
        if self.held:
            self.held = False
            try:
                self._script(HOLD % 'Unfreeze', False)
            except (RuntimeError, ValueError, OSError) as error:
                self.why = self.why or f'The players are still held: {error}'

    def _script(self, code, value):
        done = self.console.script(code, 'server', value)
        if done['status'] != 'ok':
            raise RuntimeError('The view cannot be read or held: ' + str(done.get('why') or done.get('scriptErrors')))
        return done.get('value')

    def _series(self, name, count, seconds):
        order = dict(count=count, interval_ms=seconds * 1000, sheet=False, output=str(self.folder / name))
        return self.take(self.console.game, order)['pictures']

    def after(self, done, at):
        """Take the pictures from after the command and add to its answer what changed. at: when it ran."""
        if not self.why:
            try:
                self._after(done, at)
            except (RuntimeError, ValueError, OSError, KeyError) as error:
                self.why = str(error)
        self._let_go()
        if self.why:
            done['pictures'] = done.get('pictures', {}) | dict(failed=self.why)

    def _after(self, done, at):
        new = self._series('after', self.order['count'], self.order['delay'])
        found = self.compare([p['file'] for p in self.old], [p['file'] for p in new], self.folder, self.order['area'], self.order['tile_width'])
        for one, result in zip(new, found['after']):
            one |= dict(share=result['share'])
        shown = found['after'][found['shown']]
        areas = [area | dict(place=place(area, found)) for area in shown['areas']]
        view = self._script(VIEW, 'body')
        files = {key: self.folder / name for key, name in dict(look='look.png', sheet='sheet.png', marked='changed.png').items()}
        done['pictures'] = dict(
            changed=bool(areas), share=shown['share'], areas=areas, noiseShare=found['noiseShare'], noiseMean=found['noiseMean'],
            noiseArea=found['noiseArea'], viewMoved=view != self.view, folder=str(self.folder),
            before=[timed(p, at) for p in self.old], after=[timed(p, at) for p in new],
            **{key: str(path) for key, path in files.items() if path.is_file()},
        )  # fmt: skip


def timed(picture, at):
    """Its time in ms from the command on; before it below 0."""
    return {key: value for key, value in picture.items() if key not in ('ms', 'time')} | dict(ms=round(picture['time'] - at, 1))


def place(area, whole):
    """Where in the picture an area is, in words."""

    def part(start, size, first, length, names):
        if size * 3 < length:
            at = (start - first + size / 2) * 3 / length
            return [names[min(2, int(at))]]
        low, high = (start - first) * 3 / length, (start - first + size) * 3 / length
        return [name for i, name in enumerate(names) if low < i + 1 and high > i]

    rows = part(area['y'], area['height'], whole['top'], whole['height'], ROWS)
    columns = part(area['x'], area['width'], whole['left'], whole['width'], COLUMNS)
    if len(rows) == len(columns) == 3:
        return 'whole picture'
    if len(rows) == 3:
        return ' and '.join(columns) + ', full height'
    if len(columns) == 3:
        return ' and '.join(rows) + ', full width'
    return ' and '.join(rows) + ' ' + ' and '.join(columns)


def text(pictures):
    if 'folder' not in pictures:
        return [f"No pictures: {pictures['failed']}"]
    if pictures['changed']:
        out = [f"Changed in the picture: yes, {pictures['share']:.2%} of it. By itself it changes {pictures['noiseShare']:.2%}"]
        out += [f"  {a['place']}: {a['width']} x {a['height']} at {a['x']} {a['y']}, {a['pixels']} pixels" for a in pictures['areas'][:5]]
        if len(pictures['areas']) > 5:
            out.append(f"  {len(pictures['areas']) - 5} smaller areas more, all with --json")
        out.append(f"Before beside after, only the largest area: {pictures['look']}")
    else:
        out = ['Changed in the picture: no, nothing beyond how it moves by itself']
    if pictures['viewMoved']:
        out.append('The view of the player moved in between, so a change can come from that')
    out += [pictures['failed']] if 'failed' in pictures else []
    return [*out, f"All pictures: {pictures['folder']}"]


def read(folder):
    path = Path(folder) / 'compare.json'
    done = json.loads(path.read_text(encoding='utf-8'))
    path.unlink()
    return done
