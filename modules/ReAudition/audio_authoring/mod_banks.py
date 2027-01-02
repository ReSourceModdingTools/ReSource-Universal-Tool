"""A sound bank inside a mod folder, made from the user's own source game.

The game plays a bank only when its sound project (audio/ship/audio.mprj) has a row for it, and the bank holds the
number of that row. So a bank is made for the project of the user's game: a new bank gets the next row, a bank that is
made again keeps its row. A bank that was made earlier, or for another game folder, gets its place in this game from
fit() when it is installed. The changed project only grows; the installer checks that with grows() before it puts it in.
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
import rut_scratch  # noqa: E402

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


def _settings(project):
    """The header of a project without its size and its bank rows: what a bank with effects of its own changes."""
    data = bytearray(Path(project).read_bytes()[:HEADER])
    struct.pack_into('<I', data, BODY, 0)
    struct.pack_into('<Q', data, ROWS, 0)
    data[COUNT] = 0
    return bytes(data)


def fit(game, output, work, more=None):
    """Give the finished banks in output their place in this game: the row in its sound project and state numbers no other
    bank has. Other banks can have come in since they were made. Returns the names of the banks that were moved.

    Several mods can share 1 bank. One made without the sounds another mod put into the installed bank of its name gets
    those too, as add_bank() would have given them, so finished mods go in one after another in any order.

    more: {bank: [paths]} of banks of the same name that other mods of output bring, in their order after the one in output. All of them
    and the installed one are joined at once.

    A bank whose project has settings of its own stays as it is, and so does one for another version of the sound project."""
    from bank_states import crowded, game_layout, is_authored, misfit, ranges, shared
    from shared_bank import Bank, merge, with_row

    game, output, work = Path(game), Path(output), Path(work)
    installed, made, ship = game / PROJECT, output / PROJECT, output / SHIP
    banks = [p for p in sorted(ship.glob('*.mbnk')) if installed.is_file() and is_authored(p, installed)]
    if not banks:
        return []
    at = installed
    if made.is_file():
        if grows(installed, made):
            at = made
        elif _settings(installed) != _settings(made):
            return []
    work.mkdir(parents=True, exist_ok=True)
    project, moved = work / 'audio.mprj', []
    data = at.read_bytes()
    there, group = ranges(game / SHIP), game_layout(game / SHIP)
    for bank in banks:
        project.write_bytes(data)
        data, slot, bank_hash = with_row(project, bank.stem)
        head = bank.read_bytes()[:0xA1]
        new = {path.stem.casefold() for path in banks}
        found = {**{name: r for name, r in there.items() if name.casefold() not in new}, **ranges(ship)}
        clash = any(bank.stem in pair for pair in shared(found))
        before, same = game / SHIP / bank.name, [bank, *(more or {}).get(bank.stem.casefold(), ())]
        join = before.is_file() and is_authored(before, installed) and not Bank(before).by_name.keys() <= {n for path in same for n in Bank(path).by_name}
        # An earlier build joined banks with too little room for each state: written again, the bank has it.
        clash = clash or crowded(bank.read_bytes())
        # A bank made for another build of the game has its plays in that build's layout: written again, it has this game's.
        clash = clash or misfit(bank, group)
        if (head[0xA0], struct.unpack_from('<I', head, 0x14)[0]) == (slot, bank_hash) and not clash and not join and len(same) == 1:
            continue
        project.write_bytes(data)
        merge([before, *same] if join else same, bank.stem, slot, bank_hash, read_project(project)[1], work / 'moved', found, group, installed)
        for path in (work / 'moved').iterdir():
            if (target := ship / path.name).exists() and path.samefile(target):
                path.unlink()
            else:
                rut_scratch.replace(path, target)  # never into the file there: it can be a link of the mod it came from
        moved.append(bank.stem)
    if data != installed.read_bytes():
        made.write_bytes(data)
    else:
        made.unlink(missing_ok=True)
    return moved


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
    The bank replaces the installed one of the same name, so fit() joins them: other mods play the events of that one too.
    Another installed mod may bank the same event, so the result does not depend on the order of installs: the client
    plays the row of the bank loaded last (r5apex 0x1409AFB70, 0x14095B480) and the server keeps 1 row (0x14103DDF0).
    Returns the report of port_sounds.deliver(). Sounds that could not be brought are listed there.
    """
    import port_sounds

    game, output, work = Path(game), Path(output), Path(work)
    banks, project, known = _place(game, work, name, needs)
    installed, bank = game / PROJECT, name + '_audio'
    names, old = bank_names(installed), installed.read_bytes()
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
    fit(game, output, work / 'joined')
    write_lists(folder, bank)
    for path in sorted((package / 'mods').rglob('scripts/vscripts/*')):
        raise ValueError(f'The bank needs a script the mod does not load: {path.name}')
    return report
