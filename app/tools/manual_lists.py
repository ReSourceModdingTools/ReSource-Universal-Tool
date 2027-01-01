"""Writes 2 pages of the manual from RUT's own code, so that they cannot say anything else than the program does:

docs/manual/lists/commands.md      the commands of resource_universal.exe. Every tool, action and option comes from the parser
                                   that reads it: the catalog of universal_worker.py for the tools of the catalog, the parser
                                   of the tool itself for the others. The built-in commands are the text of the help command.
docs/manual/lists/bundled-mods.md  the mods that RUT installs, from their mod.json files.

    python app/tools/manual_lists.py          write the pages
    python app/tools/manual_lists.py --check  exit 1 when a page is not what the code says
"""

import argparse
import ast
import inspect
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / folder) for folder in ('app/scripts', 'foundation/scripts', 'modules/ReAudition/audio_authoring')]
import rut_job_log  # noqa: E402
import rut_paths  # noqa: E402
import universal_worker as worker  # noqa: E402

# Tools that _run answers itself, before it opens a project.
EARLY = set(
    re.findall(r"^    if tool == '([a-z0-9-]+)':", inspect.getsource(worker._run).split('import universal_project\n    import')[0], re.M)
)
LISTS = ROOT / 'docs/manual/lists'
GAMES = {'tf1': 'Titanfall 1', 'tf2': 'Titanfall 2'}
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')


def native_help():
    """The text that `resource_universal.exe help` prints."""
    code = (ROOT / 'engine/main_cli_run.cpp').read_text(encoding='utf-8')
    code = code[code.index('<< "ReSource ReSearch "') :]
    code = code[: code.index('return 0;')]
    text = ''.join(json.loads(f'"{part}"') for part in LITERAL.findall(code))
    return text[text.index('\n') + 1 :].rstrip('\n')


def forwarded():
    """The tools that the program itself passes on (universal_command)."""
    code = (ROOT / 'app/universal.cpp').read_text(encoding='utf-8')
    code = code[code.index('bool universal_command(') :]
    return [name for name in LITERAL.findall(code[: code.index('})')]) if not name.startswith('-')]


def worker_tools():
    """Every tool name that universal_worker.py answers to, and the names by which it knows renamed modules."""
    code = (ROOT / 'app/scripts/universal_worker.py').read_text(encoding='utf-8')
    names = set(re.findall(r"^    if tool == '([a-z0-9-]+)'", code, re.M))
    names |= set(re.findall(r"^    if args\[:1\] == \['([a-z0-9-]+)'\]", code, re.M))
    return names, ast.literal_eval(re.search(r"tool = (\{.*?\})\.get\(tool, tool\)", code)[1])


def helps(parser, path=()):
    """The line each parser gives for its actions."""
    for action in parser._actions:
        if isinstance(action, argparse._SubParsersAction):
            for row in action._choices_actions:
                yield ' '.join((*path, row.dest)), row.help or ''
            for name, child in action.choices.items():
                yield from helps(child, (*path, name))


PARSED = worker.parser_actions


def described(parser, prefix=None):
    """parser_actions with the parser's own words, and none where it has none."""
    rows = PARSED(parser, prefix)
    if not prefix:
        lines = dict(helps(parser))
        for row in rows:
            row['description'] = lines.get(row['id']) or own_words(row)
    return rows


def own_words(row):
    text = row.get('description') or ''
    return '' if text.startswith('Configure ') and text.endswith(' options, then run the action.') else text


def outside_program(*_, **__):
    raise LookupError('a program of its own')


def tool_actions(tool):
    """(description, actions) of a tool outside the catalog, or None when it reads its commands without a parser."""
    call, rut_job_log.call = rut_job_log.call, outside_program
    try:
        if tool == 'jobs':
            parser = worker.capture_parser(lambda: rut_job_log.main([]))
        elif tool == 'audio':
            import miles_audio_cli

            parser = worker.capture_parser(lambda: miles_audio_cli.main([]))
        else:
            # _run answers for the tools that record nothing in a project; the others are asked without a project.
            quiet = tool in EARLY
            parser = worker.capture_parser(
                lambda: worker._run(tool, ['--help'], None) if quiet else worker._dispatch(tool, ['--help'])
            )
    except (LookupError, ValueError):
        return None
    finally:
        rut_job_log.call = call
    return parser.description or '', described(parser)


def cell(text):
    text = re.sub(r'^resource_universal \S+: ', '', worker.game_display_name(' '.join(str(text).split())))
    text = text.replace('TF|2', 'Titanfall 2')
    text = re.split(r'(?<=[.!?])\s', text)[0]  # the first sentence; GROUP --help has the rest
    return text.replace('|', '\\|').replace('<', '&lt;')


def option(field):
    name = field['options'][-1] if field['options'] else field['key'].replace('_', '-').upper()
    if field['choices']:
        name += (' ' if field['options'] else ': ') + ', '.join(field['choices'])
    name = '`' + name.replace('|', '\\|') + '`'
    return name if field['required'] else '[' + name + ']'


def table(tool, actions):
    where = any('module' in action for action in actions)
    lines = ['| Action | What it does | Values |' + (' In the window |' if where else ''), '|---|---|---|' + ('---|' if where else '')]
    for action in actions:
        name = '' if action['id'] == 'run' else ' ' + action['id']
        row = [f'`{tool}{name}`', cell(own_words(action)), ' '.join(map(option, action['fields']))]
        if where:
            row.append(cell(f"{action['module']}: {action['place']}") if 'module' in action else 'No')
        lines.append('| ' + ' | '.join(row) + ' |')
    return lines


def commands():
    worker.parser_actions = described
    try:
        catalog = worker.catalog()
        tools = {g['id']: (g['label'], g['actions']) for g in catalog['tools'] + catalog['auxiliaryTools']}
        names, renamed = worker_tools()
        passed, without = set(forwarded()), []
        for tool in sorted(names | passed):
            # catalog prints this list as JSON; a renamed module is listed under its new name.
            if tool in tools or tool == 'catalog' or tool in renamed or tool.startswith('-'):
                continue
            found = tool_actions(tool)
            shown = next((new for new, old in renamed.items() if old == tool), tool)
            if found:
                tools[shown] = found
            else:
                without.append(shown)
    finally:
        worker.parser_actions = PARSED
    lines = [
        '# Commands',
        '',
        'Every command of RUT with its actions and options. For how to call them, see [Command line](../command-line.md).',
        '',
        'This page is written by `app/tools/manual_lists.py` from the code that reads the commands.',
        '',
        '- A value in [ ] can be left out. A value in capitals is a file, a folder, a name or a number.',
        '- "What it does" is the text of the tool itself. It is empty where the tool has none.',
        '- "In the window" says where the same job is in RUT. "No" means that only the command line has it.',
        '- `GROUP ACTION --help` explains every option.',
        '',
        '## Groups',
        '',
        '| Group | What it is for | Called with |',
        '|---|---|---|',
    ]
    for tool in sorted(tools):
        what = f'[{tool}](#{tool})'
        lines.append(f"| {what} | {cell(tools[tool][0])} | {'the program' if tool in passed else 'the script'} |")
    lines += ['', f"Not listed here, because they have no list of options: {', '.join(f'`{x}`' for x in sorted(without))}."]
    lines += ['', f"Old names that still work: {', '.join(f'`{old}` is `{new}`' for new, old in sorted(renamed.items()))}."]
    lines += ['', '## Built-in commands', '', 'The text of `resource_universal.exe help`:', '', '```text', native_help(), '```']
    for tool in sorted(tools):
        lines += ['', f'## {tool}', '', *table(tool, tools[tool][1])]
    return '\n'.join(line.rstrip() for line in lines) + '\n'


def bundled_mods():
    mods = {ident: json.loads(file.read_text(encoding='utf-8')) for ident, file in rut_paths.mod_entries(ROOT / 'mods').items()}
    lines = [
        '# Mods that come with RUT',
        '',
        'What each mod of the "Add" list in ReDeploy does. For how to install them, see [Installing the mods](../steps/bundled-mods.md).',
        '',
        'This page is written by `app/tools/manual_lists.py` from the description of each mod.',
        '',
        '- "Made from" is the game of which you need your own files. It is empty for a mod that needs none.',
        '- "Also installs" is what RUT adds by itself. The Plugin Loader comes with your first mod.',
        '- "ID" is the name for the command line.',
    ]
    for category, title in (('general', 'General'), ('titanfall2', 'Titanfall 2')):
        lines += ['', f'## {title}', '', '| Mod | What it does | Made from | Also installs | ID |', '|---|---|---|---|---|']
        listed = [(mod.get('order', 0), mod['label'], name) for name, mod in mods.items() if mod['category'] == category]
        for _, label, name in sorted(listed):
            needs = ', '.join(mods[need]['label'] for need in mods[name].get('needs') or ())
            made = ', '.join(GAMES[source] for source in mods[name].get('sources') or ())
            cells = (label, mods[name]['about'], made, needs, f'`{name}`')
            lines.append('| ' + ' | '.join(text.replace('|', '\\|') for text in cells) + ' |')
    return '\n'.join(lines) + '\n'


PAGES = {'commands.md': commands, 'bundled-mods.md': bundled_mods}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='compare, and write nothing')
    check, stale = parser.parse_args().check, 0
    for name, write in PAGES.items():
        text = write()
        if not check:
            (LISTS / name).write_text(text, encoding='utf-8', newline='\n')
        elif (LISTS / name).read_text(encoding='utf-8') != text:
            print(f'{name} is not what the code says. Run python app/tools/manual_lists.py')
            stale = 1
    return stale


if __name__ == '__main__':
    raise SystemExit(main())
