"""Finished objects of the C++ build, shared by every copy of the source on this PC.

build.ps1 asks for the objects of the sources it would compile. One is taken over when it was made from the same bytes:
the source, every file it included, the compiler, its options and the precompiled header. Folder and file times do not
count. What a build compiled itself is put there for the others. A copy holds a hard link, so an object takes its room
once; it is deleted when no copy uses it any more.

    python build_objects.py take|keep JOB.json      prints 1 JSON line
JOB: project, objects (folder), compiler, options, pch (its source), sources [{source, kind: cxx|c, ticks}]
ticks: when the object was compiled (UTC, .NET ticks), 0 when it does not fit its source any more.
"""
import hashlib, json, os, re, shutil, sys, time, uuid
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

UNUSED_SECONDS = 24 * 3600  # an object that no copy links to stays this long, for a copy that is being made anew
EPOCH_TICKS = 621355968000000000  # 1970 in .NET ticks
HAS_INCLUDE = re.compile(rb'__has_include\s*\(\s*["<]([^">]+)[">]')


def store_folder():
    given = os.environ.get('RUT_OBJECT_STORE')
    return Path(given) if given else Path(os.environ['LOCALAPPDATA']) / 'ReSource' / 'build-objects'


def digest(*parts):
    whole = hashlib.sha256()
    for part in parts:
        part = part if isinstance(part, bytes) else str(part).encode()
        whole.update(len(part).to_bytes(8, 'little') + part)
    return whole.hexdigest()


class Files:
    """What is in each file, read once per state of the file."""

    def __init__(self, project, kept):
        self.root = os.path.normcase(os.path.abspath(project)).rstrip('\\') + '\\'
        self.project, self.kept, self.now = os.path.abspath(project), kept, {}
        try:
            self.known = json.loads(kept.read_text('utf-8'))
        except (OSError, ValueError):
            self.known = {}

    def name(self, path):
        full = os.path.normcase(os.path.abspath(path))
        return '<project>/' + full[len(self.root):].replace('\\', '/') if full.startswith(self.root) else full

    def path(self, name):
        return os.path.join(self.project, name[10:].replace('/', '\\')) if name.startswith('<project>/') else name

    def state(self, name):
        """[content, asks for its own path, [the files it asks for with __has_include]], None without the file."""
        if name not in self.now:
            try:
                info = os.stat(self.path(name))
                stamp = [info.st_size, info.st_mtime_ns]
                known = self.known.get(name)
                if not known or known[0] != stamp:
                    data = Path(self.path(name)).read_bytes()
                    asked = sorted({m.decode('utf-8', 'replace') for m in HAS_INCLUDE.findall(data)})
                    self.known[name] = known = [stamp, hashlib.sha256(data).hexdigest(), b'__FILE__' in data, asked]
                self.now[name] = known
            except OSError:
                self.now[name] = None
        return self.now[name]

    def content(self, name):
        state = self.state(name)
        return state[1] if state else ''

    def read_all(self, names):
        with ThreadPoolExecutor() as pool:
            list(pool.map(self.state, set(names)))

    def save(self):
        self.kept.write_text(json.dumps(self.known), 'utf-8')


class Store:
    def __init__(self, job):
        self.job, self.folder = job, store_folder()
        self.objects = Path(job['objects'])
        self.files = Files(job['project'], self.objects / 'contents.json')
        plain = re.compile(re.escape(os.path.abspath(job['project'])).replace(r'\\', r'[\\/]'), re.I)
        compiler = os.stat(job['compiler'])
        self.options = digest(job['compiler'].lower(), compiler.st_size, compiler.st_mtime_ns,
                              *(plain.sub('<project>', option) for option in job['options']))

    # The entries of 1 source with these bytes; they differ in the files it included.
    def place(self, source, pch):
        name = self.files.name(source)
        state = self.files.state(name)
        # A source that asks for its own path holds the folder of the copy that compiled it.
        own = self.files.root if state and state[2] else ''
        return self.folder / (Path(source).stem + '-' + digest(name, state and state[1], self.options, pch, own)[:32])

    def fits(self, entry):
        return all(self.files.content(name) == content for name, content in entry['includes'].items()) and \
            all(os.path.exists(os.path.join(self.files.project, name)) == there for name, there in entry['asked'].items())

    def entries(self, source, pch):
        for record in sorted(self.place(source, pch).glob('*.json')):
            try:
                entry = json.loads(record.read_text('utf-8'))
                whole = all([os.stat(record.parent / file).st_size, os.stat(record.parent / file).st_mtime_ns] == stamp
                            for file, stamp in entry['files'].items())
            except (OSError, ValueError):
                continue  # another build writes or deletes it at this moment
            if whole and self.fits(entry):
                yield record, entry

    def find(self, source, pch):
        return next(self.entries(source, pch), None)

    def dependencies(self, source):
        return self.objects / 'deps' / (Path(source).name + '.json')

    def take(self, source, found):
        record, entry = found
        for file in entry['files']:
            target = self.objects / (Path(source).stem + Path(file).suffix)
            target.unlink(missing_ok=True)
            link(record.parent / file, target)
        listed = json.loads(json.dumps(entry['dependencies']))
        data = listed['Data']
        data['Source'] = self.files.path(data['Source'])
        data['Includes'] = [self.files.path(name) for name in data['Includes']]
        data.pop('PCH', None)
        self.dependencies(source).write_text(json.dumps(listed, indent=4), 'utf-8')
        os.utime(record)

    def keep(self, source, pch, ticks, suffixes, same=lambda found: True):
        """same: whether an entry that fits is this very object. True when the store has the object now, None when it cannot tell what the object was made of."""
        listed = json.loads(self.dependencies(source).read_text('utf-8'))
        data = listed['Data']
        data['Source'] = self.files.name(data['Source'])
        data['Includes'] = [self.files.name(name) for name in data['Includes']]
        data.pop('PCH', None)
        before = self.before()
        names = [data['Source'], *data['Includes']]
        states = [self.files.state(name) for name in names]
        # A file that was changed since the compiler started may not be what it read.
        if not all(states) or any(state[0][1] // 100 + EPOCH_TICKS >= ticks or before.get(name, state[0]) != state[0]
                                  for name, state in zip(names, states)):
            return None
        if any(same(found) for found in self.entries(source, pch)):
            return True
        folder = self.place(source, pch)
        folder.mkdir(parents=True, exist_ok=True)
        own, files = uuid.uuid4().hex, {}
        for suffix in suffixes:
            link(self.objects / (Path(source).stem + suffix), folder / (own + suffix))
            info = os.stat(folder / (own + suffix))
            files[own + suffix] = [info.st_size, info.st_mtime_ns]
        asked = {name: os.path.exists(os.path.join(self.files.project, name)) for state in states for name in state[3]}
        entry = {'includes': {name: state[1] for name, state in zip(names, states)}, 'asked': asked, 'files': files,
                 'dependencies': listed}
        part = folder / (own + '.part')
        part.write_text(json.dumps(entry), 'utf-8')
        os.replace(part, folder / (own + '.json'))
        return True

    def note_before(self):
        """The files of the project as they are before the compiler starts: one can be replaced by an older one meanwhile."""
        found, folders = {}, [self.files.project]
        while folders:
            for item in os.scandir(folders.pop()):
                if item.is_dir(follow_symlinks=False):
                    if item.name[0] != '.' and item.path != str(self.objects.parent):
                        folders.append(item.path)
                elif item.is_file():
                    info = item.stat()
                    found[self.files.name(item.path)] = [info.st_size, info.st_mtime_ns]
        (self.objects / 'before.json').write_text(json.dumps(found), 'utf-8')

    def before(self):
        if not hasattr(self, 'noted'):
            try:
                self.noted = json.loads((self.objects / 'before.json').read_text('utf-8'))
            except (OSError, ValueError):
                self.noted = {}
        return self.noted

    def drop_unused(self):
        dropped = 0
        for record in self.folder.glob('*/*.json'):
            try:
                if time.time() - record.stat().st_mtime < UNUSED_SECONDS:
                    continue
                files = [record.parent / file for file in json.loads(record.read_text('utf-8'))['files']]
                if any(file.exists() and file.stat().st_nlink > 1 for file in files):
                    continue
                for file in [record, *files]:
                    file.unlink(missing_ok=True)
                dropped += 1
                record.parent.rmdir()
            except (OSError, ValueError):
                continue  # other states of the source are still in the folder, or another build is at it
        return dropped


def link(source, target):
    try:
        os.link(source, target)
    except OSError:  # another drive, or one that has no links
        shutil.copy2(source, target)


def header_name(found):
    """Which precompiled header an entry is: 2 of the same bytes are still 2, and each has objects of its own."""
    record, entry = found
    return digest(next(record.parent / f for f in entry['files'] if f.endswith('.obj')).read_bytes())


def take(store):
    job, files = store.job, store.files
    store.note_before()
    sources = job['sources']
    pch = job['pch']
    files.read_all([files.name(s['source']) for s in sources] + [files.name(pch['source'])])
    own = digest((store.objects / 'rut_pch.obj').read_bytes()) if pch['ticks'] else None
    ready = {own: None} if own else {}
    for found in store.entries(pch['source'], ''):
        ready.setdefault(header_name(found), found)
    # Objects fit only the precompiled header they were made with. The one that leaves the least to compile is used.
    best = None
    for name, made in ready.items():
        rows = {s['source']: store.find(s['source'], name if s['kind'] == 'cxx' else '') for s in sources
                if not s['ticks'] or (s['kind'] == 'cxx' and name != own)}
        missing = sum(found is None for found in rows.values())
        if best is None or missing < best[0]:
            best = missing, name, made, rows
    if best is None:
        best = 0, None, None, {s['source']: store.find(s['source'], '') for s in sources if s['kind'] == 'c' and not s['ticks']}
    _, _, made, rows = best
    if made:
        store.take(pch['source'], made)
    taken = [source for source, found in rows.items() if found]
    for source in taken:
        store.take(source, rows[source])
    return {'pch': bool(made), 'taken': taken}


def keep(store):
    job = store.job
    store.files.read_all([store.files.name(s['source']) for s in job['sources']])
    pch = job['pch']
    kept, unclear = [], []
    name = digest((store.objects / 'rut_pch.obj').read_bytes())
    if pch['ticks'] and store.keep(pch['source'], '', pch['ticks'], ['.obj', '.pch'],
                                     lambda found: header_name(found) == name):
        kept.append(pch['source'])
    for s in job['sources']:
        done = store.keep(s['source'], name if s['kind'] == 'cxx' else '', s['ticks'], ['.obj'])
        (kept if done else unclear).append(s['source'])
    return {'kept': kept, 'unclear': unclear, 'dropped': store.drop_unused()}


if __name__ == '__main__':
    store = Store(json.loads(Path(sys.argv[2]).read_text('utf-8-sig')))
    result = {'take': take, 'keep': keep}[sys.argv[1]](store)
    store.files.save()
    print(json.dumps(result))
