"""The sound work of a merge, done beside the work on the scripts of the mods.

The shared sound bank and the voice banks read only sounds, and the scripts are read by nothing of them, so they need not wait for each
other. They are made in a worker of the shared runner, in a folder of their own: nothing of the game changes before the merge itself puts
the result in, in its own order and transaction. A result counts only while everything it was made from is still the same; otherwise,
and when a step fails here, the merge makes that part itself as before and reports what is wrong with it there.
"""

import contextlib
import os
import shutil
from concurrent.futures import Future
from pathlib import Path
import sys
import threading

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402
import step_graph  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_shared_audio as sharedaudio  # noqa: E402
from universal_transactions import sha256  # noqa: E402

LIST = 'scripts/audio/banks.rson'
MOD_FILES = ('mod.vdf', LIST)


def _view(game, folder, audio, text, bank, settings):
    """The game as the voices will find it, as links to its files: with the new shared bank, the lists of the mods and the status list."""
    import mod_banks

    made = {} if bank is None else {f'{mod_banks.SHIP}/{path.name}': path for path in Path(bank['ship']).iterdir()}
    if bank is not None:
        made[mod_banks.PROJECT] = Path(bank['project'])
    changed = {**audio['writes'], **dict.fromkeys(made)}
    chosen = {path for one in settings for path in game.glob(one)}
    # By name: a pattern of the settings can name a file that is there already.
    files = {path.relative_to(game).as_posix(): path for where in (game.iterdir(), (game / mod_banks.SHIP).iterdir(),
             game.glob('platform/scripts/audio/*'), *(game.glob(one) for one in settings)) for path in where if path.is_file()}
    files |= {f'{packs._redeploy().MODS_DIR}/{name}/{route}': path for name, root in packs.entries(game / packs._redeploy().MODS_DIR).items()
              for route in MOD_FILES if (path := root / route).is_file()}
    for route, source in ({route: path for route, path in files.items() if route not in changed} | made).items():
        target = folder / route
        target.parent.mkdir(parents=True, exist_ok=True)
        if source in chosen:
            shutil.copyfile(source, target)  # a link would change along with an edit in place, and differs() would not see it
        else:
            os.link(source, target)  # a drive without links: the step ends here and the merge does it in the game itself
    for route, data in audio['writes'].items():
        if data is not None and route not in made:
            (folder / route).parent.mkdir(parents=True, exist_ok=True)
            (folder / route).write_bytes(data)
    status = folder / packs._redeploy().MODS_DIR / packs._redeploy().STATUS_LIST
    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_bytes(text.encode('utf-8'))
    return folder


def _same(one, other):
    try:
        return os.path.samefile(one, other) or one.stat().st_size == other.stat().st_size and sha256(one) == sha256(other)
    except OSError:
        return False


def differs(view, game, settings):
    """What the voices read that is not in the game as it was in the folder they were made from: names, none when it all fits."""
    import mod_banks
    import port_sounds

    lists = [[path.name for path in port_sounds.loaded_banks(root / mod_banks.SHIP)] for root in (view, game)]
    own = [port_sounds.own_banks(root / mod_banks.SHIP) for root in (view, game)]
    out = [what for what, (one, other) in (('the banks that are loaded', lists), ('the banks of the game', own)) if one != other]
    for pattern in settings:
        one, other = ({path.relative_to(root).as_posix() for path in root.glob(pattern)} for root in (view, game))
        out += sorted(one ^ other)
    files = [path for path in view.rglob('*') if path.is_file() and not path.is_relative_to(view / packs._redeploy().MODS_DIR)]
    return out + [path.relative_to(view).as_posix() for path in files if not _same(path, game / path.relative_to(view))]


def _bank(game, audio, folder):
    with contextlib.redirect_stdout(sys.stderr):
        return sharedaudio.make(game, audio, Path(folder))


def _voices(game, rules, source, audio, text, bank, folder):
    """The package of 1 set of voices, for the game as it will be."""
    import universal_replug as replug

    tool, folder = replug._voice_tool()[0], Path(folder)
    settings = tool.settings_read(rules)
    with contextlib.redirect_stdout(sys.stderr):
        view = _view(game, folder / 'game', audio, text, bank, settings)
        result = tool.deliver(rules_path=rules, bank=source, game=view, out=folder / 'voices', install=False)
    return {'view': view, 'settings': settings, 'source': source, 'result': result}


class Ahead:
    """with Ahead(game, audio, text, wanted) as ahead: the steps run while the block does its own work.

    audio: a plan of universal_shared_audio, text: the status list with it. wanted(hash): the rules of the voices that have to be made
    when the sound project has this hash."""

    def __init__(self, game, audio, text, wanted):
        self.game, self.audio, self.text, self.wanted = Path(game), audio, text, wanted
        self.open, self.done, self.thread, self.project = contextlib.ExitStack(), {}, None, None

    def __enter__(self):
        import mod_banks
        import universal_replug as replug
        from resource_model.concurrency import process_pool

        try:
            before = sha256(self.game / mod_banks.PROJECT) if (self.game / mod_banks.PROJECT).is_file() else None
            rules = self.wanted(None if self.audio['build'] else before) if before else []
            source = replug._voice_source() if rules else None
            rules = rules if source else []
            if not self.audio['build'] and not rules:
                return self
            folder = Path(self.open.enter_context(rut_scratch.TemporaryDirectory(prefix='merge-ahead-', dir=rut_paths.WORKSPACE)))
            pool, shared = process_pool(None if len(rules) else 1)
            if not shared:
                self.open.callback(pool.shutdown, wait=True, cancel_futures=True)
        except Exception as error:
            self._tell('The sounds are made after the scripts', error)
            return self
        self.project = before

        def voices(rule, number):
            def work(bank=None):
                if bank is not None and rule not in self.wanted(sha256(bank['project'])):
                    return None  # the project stays as it was, and so do the voices
                place = folder / f'voices-{number}'
                place.mkdir()
                return pool.submit(_voices, self.game, rule, source, self.audio, self.text, bank, str(place)).result()
            return work

        steps = [step_graph.Step('shared bank', lambda: pool.submit(_bank, self.game, self.audio, str(folder / 'bank')).result())] if self.audio['build'] else []
        steps += [step_graph.Step(f'voices {rule}', voices(rule, at), reads=[step.name for step in steps[:1] if step.name == 'shared bank'])
                  for at, rule in enumerate(rules)]
        if steps:
            self.done = {step.name: Future() for step in steps}
            self.thread = threading.Thread(target=self._run, args=(steps,), name='merge ahead', daemon=True)
            self.thread.start()
        return self

    def _run(self, steps):
        try:
            for step, value, error in step_graph.results(steps, 'sounds of a merge'):
                if error is not None:
                    self._tell(f'{step.name} is made in the merge itself', error)
                self.done[step.name].set_result(value)
        except BaseException as error:  # whoever waits for a step must not wait for ever
            self._tell('The sounds are made after the scripts', error)
        finally:
            for row in self.done.values():
                if not row.done():
                    row.set_result(None)

    @staticmethod
    def _tell(what, error):
        rut_job_log.info(f'{what}: {type(error).__name__}: {error}')

    def _value(self, name):
        return self.done[name].result() if name in self.done else None

    def bank(self, audio):
        """The files of the shared bank for this plan, or None when they have to be made."""
        import mod_banks

        made = self._value('shared bank') if audio['build'] else None
        if made and (audio['name'], audio['row']) == (self.audio['name'], self.audio['row']) and sha256(self.game / mod_banks.PROJECT) == self.project:
            return made
        if made:
            rut_job_log.info('The shared bank is made again: its plan or the sound project changed meanwhile')
        return None

    def voices(self, rule, source):
        """What deliver() of these voices gave, for an installation now, or None when they have to be made."""
        made = self._value(f'voices {rule}')
        if not made or Path(made['source']) != Path(source):
            return None
        if other := differs(made['view'], self.game, made['settings']):
            rut_job_log.info(f'The voices are made again, other than when they were made ahead: {", ".join(other[:5])}')
            return None
        return made['result']

    def __exit__(self, *failure):
        if self.thread:
            self.thread.join()
        return self.open.__exit__(*failure)
