"""Run workflow jobs with the wires of the project graph.

The graph editor keeps its edits in PROJECT.graph.json: the command every rewired job
runs now, and which newer job took over from a rewired one. A workflow writes to fresh
folders, so its jobs are matched to graph jobs by what they do (tool, options and where
each input came from), never by output path.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
import hashlib, json, os
import universal_project as graph
from universal_project_hooks import OUTPUT_OPTIONS, REPORT_OPTIONS, command_paths

SCHEMA = 'resource-project-graph-v1'
CACHES = {'--cache', '--cache-dir'}
# Parallelism is chosen for each run and never changes a result.
WORKER_FLAGS = {'models': '--workers', 'porting': '--model-workers', 'particles': '--workers'}


class Blocked(ValueError):
    """The graph shows a command that cannot run. The message says why."""


class Waiting(Exception):
    """The command reads a file another job of this workflow has not made yet."""


def _key(raw):
    return os.path.normcase(os.path.abspath(os.path.expanduser(str(raw))))


def _plain(module, argv):
    values = list(map(str, argv))
    return values[1:] if values[:1] == [module] else values


def _output(args):
    """The value of the command's output option."""
    for i, a in enumerate(args[:-1]):
        if a in OUTPUT_OPTIONS:
            return args[i + 1]
    for a in args:
        name, equals, value = a.partition('=')
        if equals and name in OUTPUT_OPTIONS:
            return value
    return None


def _split(arg):
    """(option=, value): the part of an argument that can name a file."""
    if arg.startswith('-'):
        name, equals, value = arg.partition('=')
        return (name + equals, value) if equals else (arg, '')
    return '', arg


def _path_like(value):
    return bool(value) and '\0' not in value and os.path.isabs(os.path.expanduser(value))


class Role:
    """1 job of the running workflow, as its recipe describes it."""

    def __init__(self, signature, job):
        self.signature = signature
        self.job = job

    def root(self):
        return self.job.get('result_root') or self.job['output']


class Wires:
    @classmethod
    def load(cls, project):
        file = Path(str(project) + '.graph.json')
        if not file.is_file():
            return None
        try:
            data = json.loads(file.read_text(encoding='utf-8-sig'))
        except ValueError:
            data = None
        if not isinstance(data, dict) or data.get('schema') != SCHEMA:
            raise ValueError('The project graph wires could not be read: ' + str(file))
        if not data.get('wires') and not data.get('follow'):
            return None
        with graph.query(project) as view:
            jobs = view.jobs()
        # A job that left the project no longer has wires to follow.
        if any(j['id'] in data.get('wires', {}) and j['id'] not in data.get('commands', {}) for j in jobs):
            raise ValueError('Open the project graph once so its changed wires can be saved with their commands')
        return cls(jobs, data.get('commands', {}), data.get('follow', {}))

    def __init__(self, jobs, commands, follow):
        self.jobs = jobs
        self.at = {job['id']: i for i, job in enumerate(jobs)}
        self.commands = {self.at[k]: v for k, v in commands.items() if k in self.at}
        self.origins = {}
        for old, new in follow.items():
            if old in self.at and new in self.at and old != new:
                self.origins.setdefault(self.at[new], []).append(self.at[old])
        self.roles = []
        self.known = {}
        self.writers = {}
        self.outputs = {}
        for i, job in enumerate(jobs):
            args = _plain(job['module'], job.get('argv', []))
            root = _output(args) or next(iter(job.get('declaredOutputs', [])), None)
            if args and root:
                self.outputs[i] = _key(root)
                self.writers.setdefault(_key(root), []).append(i)
        self.by_signature = {}
        for i, job in enumerate(jobs):
            if job.get('argv'):
                for signature in self.signatures(i):
                    self.by_signature.setdefault(signature, []).append(i)

    # -- what a job is, independent of the folder it wrote to

    def writer(self, raw, before=None):
        """(graph job, path inside its output) that made this file; the newest one before the reader."""
        path = _key(raw)
        root = path
        while True:
            found = [i for i in self.writers.get(root, ()) if before is None or i < before]
            if found:
                return found[-1], '' if root == path else os.path.relpath(path, root)
            parent = os.path.dirname(root)
            if parent == root:
                return None
            root = parent

    def signatures(self, i, active=()):
        """A run that took over from rewired jobs keeps their place in the graph."""
        if i in self.known:
            return self.known[i]
        active = (*active, i)
        result = []
        for old in sorted(self.origins.get(i, [])):
            if old not in active:
                result += [x for x in self.signatures(old, active) if x not in result]
        if not result:
            job = self.jobs[i]

            def source(value):
                found = self.writer(value, i)
                if found and found[0] not in active and self.jobs[found[0]].get('argv'):
                    return self.signatures(found[0], active)[0], found[1]
                return None

            result = [self.sign(job['module'], _plain(job['module'], job.get('argv', [])), source)]
        self.known[i] = result
        return result

    def sign(self, module, args, source):
        own = _output(args)
        own = _key(own) if own else None
        out = [module]
        flag = WORKER_FLAGS.get(module)
        skip = hide = False
        for arg in args:
            if skip:
                skip = False
                continue
            if hide:
                hide = False
                out.append('{output}')
                continue
            if arg == flag:
                skip = True
                continue
            hide = arg in OUTPUT_OPTIONS | REPORT_OPTIONS | CACHES
            option, value = _split(arg)
            if option and option[:-1] in OUTPUT_OPTIONS | REPORT_OPTIONS | CACHES:
                out.append(option + '{output}')
                continue
            if _path_like(value):
                path = _key(value)
                if own and (path == own or path.startswith(own + os.sep)):
                    value = '{output}' + path[len(own) :]
                elif made := source(value):
                    value = '{' + made[0] + '}' + os.path.normcase(made[1])
                else:
                    value = path
            out.append(option + value)
        return hashlib.sha256('\n'.join(out).encode('utf-8', 'surrogatepass')).hexdigest()

    def upstream(self, i):
        """Every graph job whose files reach this job, itself included."""
        seen = {i}
        work = [i]
        while work:
            i = work.pop()
            for arg in _plain(self.jobs[i]['module'], self.jobs[i].get('argv', [])):
                value = _split(arg)[1]
                made = self.writer(value, i) if _path_like(value) else None
                if made and made[0] not in seen:
                    seen.add(made[0])
                    work.append(made[0])
        return seen

    # -- the running workflow

    def role_of(self, raw, sources):
        path = _key(raw)
        for role in (*sources, *reversed(self.roles)):
            root = _key(role.root())
            if path == root or path.startswith(root + os.sep):
                return role, os.path.relpath(path, root) if path != root else ''
        return None

    def add(self, job, sources=()):
        """Register a job as its recipe made it, before any rewiring."""

        def source(value):
            if found := self.role_of(value, sources):
                return found[0].signature, found[1]
            if (found := self.writer(value)) and self.jobs[found[0]].get('argv'):
                return self.signatures(found[0])[0], found[1]
            return None

        role = Role(self.sign(job['tool'], job['args'], source), job)
        self.roles.append(role)
        job_index = self.edited(role.signature)
        if job_index is not None:
            job['graphJob'] = self.jobs[job_index]['id']
        return role

    def edited(self, signature):
        """The graph job whose command replaces the recipe's: the newest with changed wires, or the newest run."""
        found = self.by_signature.get(signature, [])
        pending = [i for i in found if i in self.commands]
        if pending:
            return pending[-1]
        return found[-1] if found and found[-1] in self.origins else None

    def resolve(self, role, outside=False):
        """(args, inputs) of a rewired job for this run. Raises Waiting until every file it reads exists."""
        i = self.at[role.job['graphJob']]
        module = self.jobs[i]['module']
        command = self.commands.get(i)
        if command is None:
            args = _plain(module, self.jobs[i]['argv'])
        elif command.get('error'):
            raise Blocked(command['error'])
        else:
            args = _plain(module, command['args'])
        if module != role.job['tool']:
            raise Blocked('The rewired job belongs to a different tool')
        output = role.job['output']
        recorded = _output(args)
        if recorded is None:
            raise Blocked('The rewired command has no output option')
        own = _key(recorded)
        folder = os.path.dirname(own)
        result = []
        previous = ''
        for arg in args:
            option, value = _split(arg)
            name = option[:-1] if option.endswith('=') else previous
            previous = arg
            if _path_like(value):
                path = _key(value)
                if path == own:
                    value = output
                elif path.startswith(own + os.sep):
                    value = os.path.join(output, os.path.relpath(path, own))
                elif name in REPORT_OPTIONS | CACHES:
                    inside = path.startswith(folder + os.sep)
                    relative = os.path.relpath(path, folder) if inside else os.path.basename(path)
                    value = os.path.join(os.path.dirname(output), relative)
                else:
                    value = self.file(value, i, role, outside)
            result.append(option + value)
        inputs = [str(p) for p in command_paths(module, result)[0]]
        for arg in result:
            option, value = _split(arg)
            if option and _path_like(value) and os.path.isfile(value) and _key(value) != _key(output):
                inputs.append(str(Path(value).resolve()))
        inputs = list(dict.fromkeys(inputs))
        named = {_key(p): p for p in inputs}
        result = [option + named.get(_key(value), value) if _path_like(value) else arg
                  for arg in result for option, value in (_split(arg),)]
        if not inputs:
            raise Blocked('The rewired command reads no file that exists')
        return result, inputs

    def file(self, value, reader, role, outside):
        """The file of this run that stands for a file shown in the graph."""
        # A pending edit can read a newer job than its own record.
        made = self.writer(value, None if reader in self.commands else reader)
        if made is None or made[0] == reader or not self.jobs[made[0]].get('argv'):
            return value
        wanted = self.signatures(made[0])
        name = os.path.basename(value)
        found = [r for r in self.roles if r is not role and r.signature in wanted]
        if not found:
            if not outside:
                raise Waiting(name)
            # Nothing left in this workflow makes it unless its own inputs come from a job that has not finished.
            open_roles = {r.signature for r in self.roles if r.job['status'] != 'passed'}
            if any(open_roles.intersection(self.signatures(i)) for i in self.upstream(made[0])):
                raise Blocked(name + ' is made by a later job that needs this one first. Change that wire')
            return value
        states = [r.job['status'] for r in found]
        if 'passed' in states:
            root = found[states.index('passed')].root()
            file = os.path.join(root, made[1]) if made[1] else root
            if not os.path.exists(file):
                raise Blocked(name + ' was not made by this run')
            return file
        if all(state == 'failed' for state in states):
            raise Blocked('The job that makes ' + name + ' failed')
        raise Waiting(name)
