"""Console commands, console variables and script code in a running Season 3 game, each with what it printed.

Works through request files that the ResourceLiveConsole plugin (plugins/live_console) takes and answers.
"""

from __future__ import annotations

from datetime import datetime
import json
import os
from pathlib import Path
import re
import secrets
import time

from . import live_files, live_game
from .live_log import FOLDER, GAMES, SCRIPT_ERROR, PluginLog, Reader, count_errors, expect, group_errors, open_log, wait, want

# ConVar flags of the SDK, public/tier1/iconvar.h.
FLAGS = (
    'unregistered', 'developmentonly', 'gamedll', 'clientdll', 'hidden', 'protected', 'sponly', 'archive', 'notify',
    'userinfo', 'printableonly', 'unlogged', 'never_as_string', 'replicated', 'cheat', 'ss', 'demo', 'dontrecord',
    'ss_added', 'release', 'reload_materials', 'reload_textures', 'not_connected', 'material_system_thread',
    'archive_playerprofile', 'accessible_from_threads', 'studio_system', 'server_frame_thread', 'server_can_execute',
    'server_cannot_query', 'clientcmd_can_execute', 'platform_system',
)  # fmt: skip


def flag_names(bits):
    return [name for bit, name in enumerate(FLAGS) if bits >> bit & 1]


def about(value):
    """A command or console variable as the game describes it."""
    out = dict(value, flags=flag_names(value['flags']))
    if value['kind'] == 'convar':
        out['changed'] = value['value'] != value['default']
    return {key: v for key, v in out.items() if v not in ('', []) or key in ('value', 'default')}


class Console:
    def __init__(self, game, timeout=30.0, server_wait=5.0):
        self.game = Path(game)
        self.requests = self.game / FOLDER / 'requests'
        self.timeout, self.server_wait = timeout, server_wait
        self.given = set()  # numbers of the log lines the answers have already
        self.running = live_game.running_in(self.game)
        if not self.running:
            raise live_game.Ended(f'No game runs from {self.game}. This is how the last one ended', live_game.ending(self.game))
        log = open_log(self.game)
        if not isinstance(log, PluginLog) or not self.alive(log.header):
            raise ValueError(
                'The Live Console plugin is not loaded in this game. Install it with RePlug and start the game with '
                '-dev or -devsdk'
            )
        self.log = log
        self.reader = Reader(self.game, 'now')  # knows where the logs of mods end before the first request

    def alive(self, header=None):
        header = header or self.log.header
        return live_game.started_at(header['pid']) == header['started']

    def ask(self, items):
        """Send items and wait for the answer. Returns (answers, the log cursor from before them, milliseconds)."""
        self.reader.at = self.log.end()
        cursor = self.reader.cursor
        name = f'{time.time_ns()}-{os.getpid()}-{secrets.token_hex(4)}'
        part, request = self.requests / f'{name}.part', self.requests / f'{name}.json'
        reply = self.requests / f'{name}.answer'
        part.write_bytes(json.dumps(dict(serverWaitMs=self.server_wait * 1000, items=items)).encode('utf-8'))
        began, self.sent = time.perf_counter(), time.time() * 1000
        part.replace(request)
        while True:
            try:
                text = reply.read_bytes()
                break
            except (FileNotFoundError, PermissionError):
                pass
            waited = time.perf_counter() - began
            if waited > self.timeout or not self.alive():
                taken = not request.exists()
                request.unlink(missing_ok=True)
                if not self.alive():
                    raise live_game.Ended('The game ended before it answered', dict(cursor=cursor) | live_game.ending(self.game))
                raise RuntimeError(
                    f'No answer in {self.timeout:g} s. The game '
                    + ('took the request and still works on it' if taken else 'did not take the request; it is busy or loading')
                )
            time.sleep(0.001 if waited < 1 else 0.02)
        took = (time.perf_counter() - began) * 1000
        reply.unlink(missing_ok=True)
        answer = json.loads(text.decode('utf-8', 'replace'), strict=False)
        if error := answer.get('error'):
            raise RuntimeError(error)
        self.given |= numbers_of(answer['items'])
        return answer['items'], cursor, round(took, 1)

    # ---- Commands ----

    def run(self, lines):
        items, cursor, took = self.ask([{'do': 'command', 'text': line} for line in lines])
        done = dict(cursor=cursor, milliseconds=took, commands=[command_result(t, i, self.sent) for t, i in zip(lines, items)])
        expect(self.game, [e for one in done['commands'] for e in one.get('scriptErrors', ())])
        return done, numbers_of(items)

    def followed(self, done, known, seconds, match=None):
        """Add what the game printed besides the answers, from the commands on, until a line matches or the time is up."""
        reader = Reader(self.game, done['cursor'])
        rows, found, why = wait(reader, match or (lambda one: False), seconds, self.alive, known=known)
        self.reader = reader
        self.given |= {one.get('number') for one in rows}
        done |= dict(cursor=reader.cursor, followed=rows, **({'notRead': reader.problems} if reader.problems else {}))
        if not self.alive():
            done['ended'] = live_game.ending(self.game)
        own = done['commands'] if 'commands' in done else [done]
        done['scriptErrors'] = count_errors([e for one in own for e in one.get('scriptErrors', ())] + rows)
        done['warnings'] = [r['text'] for r in rows if 'warning' in r['kind'] or r['kind'] == 'error']
        if match:
            done |= dict(found=found is not None, line=found) | ({} if found or 'why' in done else dict(why=why))
        return done

    def list(self, text=(), kind=None, flags=(), changed=False):
        (item,), _, _ = self.ask([{'do': 'list'}])
        found = []
        for entry in map(about, item['commands']):
            words = f"{entry['name']} {entry.get('help', '')} {entry.get('usage', '')}".casefold()
            if all(t.casefold() in words for t in text) and kind in (None, entry['kind']):
                if set(flags) <= set(entry.get('flags', ())) and (not changed or entry.get('changed')):
                    found.append(entry)
        return sorted(found, key=lambda e: e['name'].casefold())

    # ---- Console variables ----

    @property
    def _changed(self):
        return self.game / FOLDER / 'convars-before.json'

    def changed(self):
        """{name: value from before the first change} of this start of the game."""
        try:
            kept = json.loads(self._changed.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return {}
        return kept['values'] if kept['started'] == self.log.header['started'] else {}

    def _remember(self, values):
        if values:
            text = json.dumps(dict(started=self.log.header['started'], values=values), indent=1)
            live_files.write(self._changed, text)
        else:
            self._changed.unlink(missing_ok=True)

    def convars(self, names, values=None):
        """Read console variables, or set them when values are given (None leaves one as it is)."""
        values = values or [None] * len(names)
        items, _, took = self.ask(
            [{'do': 'convar', 'name': n} | ({} if v is None else {'set': v}) for n, v in zip(names, values)]
        )
        out, before = [], self.changed()
        for name, value, item in zip(names, values, items):
            if not item['known']:
                out.append(dict(name=name, status='unknown', why='The game has no console variable with this name'))
                continue
            entry = about(item['about'])
            if entry['kind'] == 'command':
                out.append(entry | dict(status='command', why='This is a command, not a console variable'))
                continue
            entry['status'] = 'read'
            if value is not None:
                entry['before'], entry['value'] = entry['value'], item['after']
                entry['changed'] = entry['value'] != entry['default']
                before.setdefault(entry['name'], entry['before'])
                same = item['after'] == value or number(item['after']) == number(value) != None  # noqa: E711
                entry['status'] = 'set' if same else 'not set'
                if not same:
                    entry['why'] = f"The game kept {item['after']!r}"
                if printed := texts(item['lines']):
                    entry['output'] = printed
            out.append(entry)
        if any(v is not None for v in values):
            self._remember(before)
        return dict(milliseconds=took, convars=out)

    def restore(self, names=()):
        before = self.changed()
        unknown = [n for n in names if n not in before]
        if unknown:
            raise ValueError(f"Not changed by RUT in this game: {', '.join(unknown)}")
        chosen = list(names or before)
        done = self.convars(chosen, [before[n] for n in chosen]) if chosen else dict(convars=[])
        self._remember({n: v for n, v in before.items() if n not in chosen})
        return done | dict(restored=len(chosen))

    # ---- Script ----

    def sides(self):
        """{side: whether it has its scripts now}. A side whose scripts do not compile has none."""
        return self.ask([{'do': 'sides'}])[0][0]['sides']

    def declare(self, texts):
        """Errors with these texts are caused on purpose: mark them from now on, and say so in the console of the game."""
        want(self.game, errors=texts)
        self.run([announcement(text) for text in texts])

    def script(self, code, side='server', value=None):
        """Run script code and return its value. value: True an expression, False only statements, None find out."""
        return self.script_and_lines(code, side, value)[0]

    def script_and_lines(self, code, side='server', value=None):
        """script, and the numbers of the log lines its answer holds."""
        items, cursor, took = self.ask([{'do': 'script', 'side': side, 'code': wrap(code, value)}])
        done = script_result(side, items[0], self.sent)
        expect(self.game, done.get('scriptErrors', ()))
        return done | dict(cursor=cursor, milliseconds=took), numbers_of(items)

    def scripts(self, parts):
        """[(code, side, value)] in 1 request, so they run right after each other in the same frame."""
        items, cursor, took = self.ask(
            [{'do': 'script', 'side': side, 'code': wrap(code, value)} for code, side, value in parts]
        )
        return [script_result(side, i, self.sent) for (_, side, _), i in zip(parts, items)], cursor, took


def announcement(text):
    """The console command that tells whoever looks at the game that an error comes on purpose."""
    plain = re.sub(r'[";\r\n]+', ' ', text)
    return f"{GAMES['apex']['liveTest']['echo']} RUT test: the next error is deliberate: {plain}"


def parts_of(line):
    """The commands of a console line: the game ends one at every ; outside of quotes."""
    parts = re.findall(r'(?:"[^"]*"?|[^;"])+', line)
    return [part.strip() for part in parts if part.strip()] or [line]


def numbers_of(items):
    return {line['n'] for item in items for line in item['lines']}


def number(text):
    try:
        return float(text)
    except ValueError:
        return None


def texts(lines):
    return [r['text'] for r in map(PluginLog.row, lines) if r['text'].strip()]


def times(item, sent):
    """When it was sent, when the game ran it, when its first line came and when it was done."""
    iso = lambda ms: None if ms is None else datetime.fromtimestamp(ms / 1000).isoformat(sep=' ', timespec='milliseconds')
    first = item['lines'][0]['t'] if item['lines'] else None
    return dict(sent=iso(sent), run=iso(item['at']), firstOutput=iso(first), done=iso(item['at'] + item['ms']))


def command_result(line, item, sent=None):
    out = dict(command=line, status='ok', at=item['at'], milliseconds=round(item['ms'], 1), times=times(item, sent))
    if limit := item.get('tooLong'):
        return out | dict(status='not sent', why=f'A console command has 1 to {limit} characters and at most 64 words')
    rows = group_errors(map(PluginLog.row, item['lines']))
    output = [r['text'] for r in rows if r['text'].strip()]
    entry = item.get('about')
    if entry:
        entry = about(entry)
        out['about'] = {key: entry[key] for key in ('kind', 'help', 'flags') if key in entry}
    flags = entry.get('flags', ()) if entry else ()
    out['output'] = output
    if errors := [r for r in rows if r['kind'] == SCRIPT_ERROR]:
        out['scriptErrors'] = errors
    if not item['known']:
        out |= dict(status='unknown', why='The game has no such command or console variable')
        if not output:
            out['why'] += '. It may have been passed on to the server; look at the log after the cursor'
    elif item.get('serverRan') is False:
        out |= dict(status='not run', why='This is a server command, and no server ran it in time. Is a map loaded?')
    elif not output:
        out |= dict(status='no output', why='The command ran and printed nothing')
        if 'cheat' in flags and not item['cheats']:
            out |= dict(status='blocked', why='It needs sv_cheats 1')
        elif 'developmentonly' in flags:
            out |= dict(status='blocked', why='It works only in a game started with -devsdk')
    if entry and entry['kind'] == 'convar':
        # A console variable answers with its value, which the game itself does not always print.
        after = item.get('after', entry['value'])
        out['value'] = after
        if len(line.split(None, 1)) > 1:
            out['before'] = entry['value']
        if out['status'] == 'no output' or after != entry['value']:
            out['status'] = 'ok'
            out.pop('why', None)
    return out


RETURNS = re.compile(r'\breturn\b\s*[^\s;}]')
STATEMENTS = re.compile(r'^\s*(if|for|foreach|while|do|switch|try|thread|wait|return|delete|void|var|{)\b|[;\n]|(?<![=!<>+\-*/])=(?!=)|\+\+|--')


def wrap(code, value=None):
    """Script code that hands its value to the plugin. Its lines keep their numbers for the messages of the game."""
    code = code.strip().rstrip(';')
    if value is None:
        plain = re.sub(r'"(?:\\.|[^"\\])*"', '""', code)
        value = 'body' if RETURNS.search(plain) else not STATEMENTS.search(plain)
    if not value:
        return code
    if value == 'body':
        code = f'(var function() {{ {code}\n}})()'
    return f'{{ var liveConsoleValue = {code}\nLiveConsole_Result( liveConsoleValue, string( liveConsoleValue ) )\n}}'


# Why the plugin did not run script code. An older plugin gives no reason.
REFUSED = {
    'no machine': 'The {side} side has no scripts now: no level is loaded, or its scripts did not compile. The lines script_started '
                  'and script_ended of the Live Console plugin say when that changed',
    'not reached': 'The game did not carry out its own script command for the {side} side, although its scripts are there',
    'other machine': 'The game ran the script command on another script machine than the one of the {side} side that is known',
    None: 'The {side} script did not run the code, and the plugin in this game is too old to say why',
}  # fmt: skip


def script_result(side, item, sent=None):
    rows = group_errors(map(PluginLog.row, item['lines']))
    errors = [r for r in rows if r['kind'] == SCRIPT_ERROR]
    output = [r['text'] for r in rows if r['text'].strip() and r not in errors]
    out = dict(side=side, status='ok', at=item['at'], milliseconds=round(item['ms'], 1), times=times(item, sent), output=output)
    if not item['known']:
        return out | dict(status='not run', why='This game has no script command for this side')
    if not item['ran']:
        why = REFUSED.get(item.get('refused'), REFUSED[None]).format(side=side)
        return out | dict(status='not run', why=why, refused=item.get('refused'))
    if errors or not item['ok']:
        out |= dict(status='error', why=errors[0]['message'] if errors else 'The code did not run', scriptErrors=errors)
    if result := item.get('result'):
        out |= dict(type=result['type'], value=result['value'], text=item.get('text', ''))
    return out


def stamp():
    return datetime.now().isoformat(sep=' ', timespec='milliseconds')
