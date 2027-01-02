"""The C++ and .NET programs share 1 pool each, and with it the account of cores. Nobody starts workers of their own beside it."""

import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOPS = 'app', 'blender', 'engine', 'formats', 'foundation', 'modules', 'plugins'
MADE = {'bin', 'obj', 'obj-local-port', 'third_party'}  # build output and the code of others
OWN = re.compile(r'\bstd::(?:jthread|async)\b|\bstd::thread\b(?!::id)|std::execution::|hardware_concurrency|\bCreateThread\b|_beginthreadex'
                 r'|QueueUserWorkItem|\bParallel\.\w|AsParallel|(?<!Active)ProcessorCount|\bTask\.Run\b|new Thread\(|dwNumberOfProcessors')
HELP = ('C++: map_parallel_for, map_async, map_async_later, rsr::map::Worker or map_parallel_post of foundation/map_parallel.hpp; '
        '.NET: SharedCores of foundation/SharedCores.cs')
POOL = 'the shared pool itself, and threads of its tests'
CLOCK = 'wakes by the clock, looks and sleeps again'
PIPE = 'waits for what a pipe or another program sends'
GPU = 'owns a graphics device or waits for it'
GAME = 'runs inside the game, where the pool and the account of RUT are not loaded'
TEST = 'threads of a test that have to begin at the same time'
# {file: (how many, why it does not use the shared pool)}. A row whose thread is gone fails too.
STAY = {
    'engine/effect_pictures.cpp': (2, GPU),
    'engine/main_cli_run.cpp': (1, CLOCK),
    'engine/resource_pool.cpp': (2, POOL),
    'engine/texture_streaming.cpp': (1, CLOCK),
    'engine/ui_drive.cpp': (2, PIPE),
    'engine/ui_job_log.cpp': (1, CLOCK),
    'engine/ui_texture_inspector.cpp': (1, TEST),
    'formats/game_session.cpp': (2, PIPE),
    'foundation/SharedCores.cs': (3, POOL),
    'foundation/cpu_sample.hpp': (2, CLOCK),
    'foundation/job_log.cpp': (3, CLOCK),
    'foundation/process_lock.hpp': (1, 'waits for a lock of another program'),
    'foundation/texture_residency.inl': (1, CLOCK),
    'modules/ReAudition/universal_reaudition.inl': (2, 'waits for the sound device'),
    'modules/ReBuild/load_sampler.hpp': (2, CLOCK),
    'modules/ReBuild/map_baked_bounce.cpp': (2, GPU),
    'modules/ReBuild/map_baked_lighting.cpp': (2, GPU),
    'modules/ReBuild/map_gpu_profile.hpp': (2, 'writes reports in their order, so that no frame waits for the disk'),
    'modules/ReBuild/map_parallel.cpp': (13, POOL),
    'modules/ReDeploy/redeploy_ui.inl': (1, 'a result that never comes, for a picture of the running state; no thread'),
    'modules/ReInterface/universal_rui_preview_composite.inl': (1, GPU),
    'modules/ReInterface/universal_rui_preview_live.inl': (2, PIPE),
    'modules/ReMDL/studio/source/StudioGui/StudioWindow.cs': (1, 'the number that the window proposes; no thread'),
    'plugins/ReSourceGraphicsDebug/rsgd_main.cpp': (1, GAME),
    'plugins/ReSourceGraphicsDebug/rsgd_screens.hpp': (8, GAME),
    'plugins/live_console/live_console.cpp': (1, GAME),
    'plugins/live_content/live_content.cpp': (2, GAME),
    'plugins/npc_intellect/kernel/kernel.cpp': (5, GAME),
    'plugins/plugin_loader/tests/TestOutput.cpp': (1, TEST),
    'plugins/rscpud/rscpud.cpp': (4, GAME),
    'plugins/rui_scene_capture/s3_capture_plugin.cpp': (1, GAME),
}


class Pool(unittest.TestCase):
    def test_nobody_has_workers_of_its_own(self):
        found, read = {}, 0
        for top in TOPS:
            for folder, below, files in os.walk(ROOT / top):
                below[:] = [name for name in below if name not in MADE]
                for file in files:
                    if not file.endswith(('.cpp', '.hpp', '.h', '.inl', '.cs')):
                        continue
                    read += 1
                    path = Path(folder, file)
                    lines = [f'{number}: {line.strip()}' for number, line in
                             enumerate(path.read_text(encoding='utf-8', errors='replace').splitlines(), 1)
                             for _ in OWN.findall(line.split('//')[0])]
                    if lines:
                        found[path.relative_to(ROOT).as_posix()] = lines
        self.assertGreater(read, 1000)
        wrong = [f'{name}: {len(found.get(name, []))} places, {STAY.get(name, (0,))[0]} known\n  ' + '\n  '.join(found.get(name, []))
                 for name in sorted(found.keys() | STAY) if len(found.get(name, [])) != STAY.get(name, (0,))[0]]
        self.assertFalse(wrong, HELP + '\n' + '\n'.join(wrong))
        print(f'{read} files: {sum(map(len, found.values()))} known places in {len(found)} files, nothing else has workers of its own')

    def test_no_package_asks_for_the_folder_of_every_other_one(self):
        """940 packages in 1 folder: each resolved the folder of all others, and 14 of 32 workers waited for that."""
        program = os.environ.get('RUT_EXE')
        if not program:
            self.skipTest('RUT_EXE names no program')
        for count in (8, 32):
            with tempfile.TemporaryDirectory() as folder:
                folder = Path(folder)
                for n in range(count):  # the head of a Titanfall 2 patch; the rest is missing, and the scan says so
                    head = bytearray(4096)
                    struct.pack_into('<IH', head, 0, 0x6B615052, 7)
                    struct.pack_into('<QQ', head, 24, len(head), 0)
                    struct.pack_into('<Q', head, 40, len(head))
                    struct.pack_into('<H', head, 62, 1)
                    (folder / f'part({n + 1:02}).rpak').write_bytes(head)
                trace = folder / 'trace.txt'
                done = subprocess.run([program, 'index', str(folder), '--cache', str(folder / 'index.bin')], text=True,
                                      capture_output=True, env=os.environ | {'RUT_LOADTIME_LOG': str(trace)})
                self.assertIn('part(01).rpak', done.stdout + done.stderr)
                asked = trace.read_text(errors='replace').count('folder of a family resolved')
                self.assertGreater(asked, 0)
                self.assertLessEqual(asked, 2 * count, 'each package asks for its own folder only')

    def test_the_rows_of_a_list_are_not_written_with_streams(self):
        """Every stream takes the lock of the locale: on all cores a list took 4 times the CPU time and was not faster."""
        text = (ROOT / 'engine/main_cli_run.cpp').read_text(encoding='utf-8')
        body = text[text.index('void append_asset_json('):text.index('std::string csv(')]
        self.assertNotIn('stream', body.split('\n', 1)[1])


if __name__ == '__main__':
    sys.exit(unittest.main())
