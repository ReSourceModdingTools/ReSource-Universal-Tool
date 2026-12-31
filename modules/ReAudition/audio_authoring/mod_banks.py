"""A sound bank inside a mod folder, made from the user's own source game.

The game plays a bank only when its sound project (audio/ship/audio.mprj) has a row for it, and the bank holds the
number of that row. So a bank is made for the project of the user's game: a new bank gets the next row, a bank that is
made again keeps its row. The changed project only grows; the installer checks that with grows() before it puts it in.
A row stays when its mod is removed, because later banks hold numbers behind it. Without a bank list that names the
bank, the row does nothing.
"""

from pathlib import Path
import shutil
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_job_log  # noqa: E402

for _folder in (rut_paths.ROOT / 'modules/RePort/porting', Path(__file__).resolve().parent):
    if str(_folder) not in sys.path:
        sys.path.append(str(_folder))

from reaudition_stock_catalog import read_project  # noqa: E402

SHIP = 'audio/ship'
PROJECT = SHIP + '/audio.mprj'
ROWS, COUNT, BODY, HEADER = 0x68, 0xF2, 8, 0x100
# The bank list the SDK reads, and the same list under the name that lets ReDeploy put the bank into the shared one.
LIST, SHARED_LIST = 'scripts/audio/banks.rson', 'scripts/audio/banks.shared.rson'


def bank_names(project):
    return [name.casefold() for name, _ in read_project(Path(project))[2]]


def write_lists(folder, bank, lists=(LIST, SHARED_LIST)):
    """Name the bank in the mod folder: the mod works on its own, and ReDeploy can put its sounds into the shared bank."""
    for name in lists:
        path = Path(folder) / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(f'{{\n    name: "{bank}"\n}}\n', encoding='ascii', newline='\n')


def grows(old, new):
    """The new project is the old one with more in it: every bank keeps its row, nothing the old one stores moved."""
    before, after = Path(old).read_bytes(), Path(new).read_bytes()
    body = struct.unpack_from('<I', before, BODY)[0]
    rows, more = read_project(Path(old)), read_project(Path(new))
    return rows[:2] == more[:2] and more[2][: len(rows[2])] == rows[2] and before[HEADER:body] == after[HEADER:body]


def _with_rows(project, rows, count):
    data = bytearray(project)
    struct.pack_into('<Q', data, ROWS, rows)
    data[COUNT] = count
    return bytes(data)


def stock_banks(game):
    """The names of the banks the game itself lists."""
    import port_sounds

    listing = Path(game) / 'platform/scripts/audio/banks.rson'
    return port_sounds.BANK_NAME.findall(port_sounds._uncommented(listing))


def _place(game, work, name, needs):
    """(banks to look in, project with a free row, whether the game has this bank already) for a new bank."""
    work.mkdir(parents=True, exist_ok=True)
    installed = game / PROJECT
    stock = stock_banks(game)
    names, project = bank_names(installed), installed
    known = name + '_audio' in names
    if known:
        # Made again: the project as it was before this bank, so the bank gets its own row.
        old, project = installed.read_bytes(), work / 'audio.mprj'
        project.write_bytes(_with_rows(old, struct.unpack_from('<Q', old, ROWS)[0], names.index(name + '_audio')))
    return [p for n in [*stock, *needs] if (p := game / SHIP / (n + '.mbnk')).is_file()], project, known


@rut_job_log.tracked('sound list', name=2)
def bank_ahead(game, work, name, *, sources, needs=(), events=(), scripts=()):
    """Work the bank out from the names a mod will ask for, while its packages are still converted. add_bank() takes the result."""
    import port_sounds

    ahead, game, work = port_sounds.Ahead(), Path(game), Path(work)
    banks, project, _ = _place(game, work, name, needs)
    port_sounds.deliver(name, work / 'package-ahead', target=[game], sources=sources, scripts=scripts, events=events, banks=banks,
                        project=project, copies=work / 'texts-ahead', ahead=ahead)
    return ahead


def replaced_events(bank):
    """The events of an installed bank that a new one of the same name takes the place of."""
    from universal_map_audio_names import miles_inventory

    return {event for _, event in miles_inventory(rut_paths.HOST, [bank])} if Path(bank).is_file() else set()


@rut_job_log.tracked('sound bank', name=4)
def add_bank(game, folder, output, work, name, *, sources, needs=(), events=(), renames=None, packages=(), models=(),
             scripts=(), ahead=None):
    """Bring the sounds these packages, scripts and events ask for and Season 3 lacks into the mod folder.

    folder: the mod folder in output, which is laid out like the game. needs: banks of mods this one needs.
    renames: source event -> its new name, for a name Season 3 uses for another sound.
    ahead: what bank_ahead() of the same game, work folder and name gave.
    The bank replaces the installed one of the same name, so it keeps every event of that: other mods play them too.
    Another installed mod may bank the same event, so the result does not depend on the order of installs: the client
    plays the row of the bank loaded last (r5apex 0x1409AFB70, 0x14095B480) and the server keeps 1 row (0x14103DDF0).
    Returns the report of port_sounds.deliver(). Sounds that could not be brought are listed there.
    """
    import port_sounds

    game, output, work = Path(game), Path(output), Path(work)
    banks, project, known = _place(game, work, name, needs)
    installed, bank = game / PROJECT, name + '_audio'
    names, old = bank_names(installed), installed.read_bytes()
    events = sorted({*events, *replaced_events(game / SHIP / f'{bank}.mbnk')})
    package = work / 'package'
    if package.exists():
        shutil.rmtree(package)
    report = port_sounds.deliver(
        name, package, target=[game], sources=sources, packages=packages, models=models, scripts=scripts, events=events,
        renames=renames,
        banks=banks, project=project, ahead=ahead,
    )
    if report['status'] == 'unavailable':
        raise ValueError('The sounds could not be made. ' + report['reason'])
    if 'output' not in report:
        return report
    ship = output / SHIP
    ship.mkdir(parents=True, exist_ok=True)
    for path in (package / SHIP).iterdir():
        if path.name != Path(PROJECT).name:
            shutil.copyfile(path, ship / path.name)
    new = (package / PROJECT).read_bytes()
    if known:
        new = _with_rows(new, struct.unpack_from('<Q', old, ROWS)[0], len(names))
    header = slice(BODY + 4, HEADER)
    if not known or new[header] != old[header]:
        (output / PROJECT).write_bytes(new)
        if not grows(installed, output / PROJECT):
            raise ValueError('The sound project of the game cannot take one more bank')
    write_lists(folder, bank)
    for path in sorted((package / 'mods').rglob('scripts/vscripts/*')):
        raise ValueError(f'The bank needs a script the mod does not load: {path.name}')
    return report
