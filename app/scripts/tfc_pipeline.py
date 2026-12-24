"""Receipt conversion and standalone lump analysis.

Explicit analysis functions receive (Source, read-only target
mapping) and returns Stage(name, consumed TF2 ids, {S3 id: Lump}). A stage can
read shared inputs without claiming them. Claim all records it replaces.
Only unchanged index spaces qualify for the automatic copies below.
"""

from dataclasses import dataclass
from hashlib import sha256
from struct import iter_unpack
from types import MappingProxyType

from tfc_container import COUNT, ENTRY, Lump, encode
from tfc_lighting import unlit_page


@dataclass(frozen=True)
class Stage:
    name: str
    consumes: tuple[int, ...]
    writes: dict[int, Lump]


# Dependency order. The scene writer consumes the final bootstrap, including
# player starts. Build these inputs before freezing scene and collision hashes.
STAGES = (
    'recover',
    'troot',
    'convert-materials',
    'bind-materials',
    'model-export',
    'porting',
    'plan-models',
    'isolate-package',
    'private-model-export',
    'bind-models',
    'serialize-props',
    'preserve-render',
    'bind-render',
    'bind-source-lighting',
    'assemble-render',
    'assemble-render-native32',
    'inspect-entities',
    'convert-tf2-s3-entities',
    'bootstrap-player-spawns',
    'assemble-scene',
    'collision-ir',
    'collision-brushes',
    'prepare-collision-base',
    'bsp-collision',
    'apply-collision',
    'convert-environment',
    'prepare-audio',
    'assemble-audio',
    'assemble-particles',
    'assemble-entities',
    'prepare-source-test',
    'package-source-test',
    'tf2-s3-delivery',
)

# These stages are selected automatically, never through recipe options.
_entities = STAGES.index('assemble-entities')
_env = STAGES.index('convert-environment')
_scene = STAGES.index('assemble-scene')
RESUME_STAGES = (
    'native-class-facts',
    *STAGES[:_scene],
    'prepare-particles',
    *STAGES[_scene:_env],
    'environment-inventory',
    'environment-assets',
    'color-correction-assets',
    'convert-environment',
    'cubemap-assets',
    'assemble-cubemaps',
    *STAGES[_env + 1 : _entities],
    'assemble-color-correction',
    *STAGES[_entities:],
)


# modules/ReBuild/map_bsp_import.cpp (records and vertex), map_bsp_geometry.cpp (writer).
# Shared version-0 record shapes. Render/collision stages can explicitly own
# these instead, e.g. when appending collision positions or changing indices.
COPY = {3: 12, 0x1E: 12, 0x47: 20, 0x4F: 2}

# Crosswalk of *roles*, never an implicit byte copy. Source IDs from
# map_bsp_import.cpp and map_bsp_import_props.cpp. Target IDs from
# map_bsp_import_apex.cpp ApexProfile and map_bsp_container.cpp readiness.
ROLES = {
    0: ('entities', 0),
    2: ('texture records', 2),
    3: ('positions', 3),
    14: ('models', 14),
    30: ('normals', 30),
    35: ('game directory', 35),
    43: ('texture strings', 15),
    44: ('texture string offsets', 2),
    71: ('unlit vertices', 71),
    72: ('lit flat vertices', None),
    73: ('lit bump vertices', None),
    74: ('unlit tangent vertices', None),
    79: ('indices', 79),
    80: ('meshes', 80),
    82: ('material sorts', 82),
    # map_bsp_source_lighting.cpp and map_bsp_source_sky_transfer.cpp
    54: ('world lights', 54),
    55: ('parented world lights', 55),
    83: ('lightmap headers', 83),
    98: ('sky lightmaps', 98),
    105: ('realtime lightmaps', 105),
    122: ('local light tables', 122),
}
# map_native_bsp_collision.py STRIDES. These tables need a collision
# translator. Their numeric slots cannot establish S3 correspondence.
for slot in (1, 0x42, 0x44, 0x45, *range(0x55, 0x62)):
    ROLES[slot] = ('TF|2 collision input', None)
# Conservative presence check based on readiness(), not structural validation.
REQUIRED = {0, 2, 3, 14, 15, 16, 17, 18, 19, 24, 35, 107, 119, 123}
# Each set is required as a whole once the world has any of it.
RENDER_SET = {30, 79, 80, 81, 82}
OBJECT_SET = {120, 121}


def sky_pages(source):
    headers, sky = source.lumps[83], source.lumps[98]
    if headers.version != 1 or sky.version or not headers.data or len(headers.data) % 8:
        return None
    texels, lights = 0, bytearray()
    for kind, width, height in iter_unpack('<IHH', headers.data):
        # The low byte is the page type. Lightmaps hold type 1 pages.
        if kind & 255 != 1 or not width or not height:
            return None
        texels += width * height
        lights += unlit_page(width, height)
    if len(sky.data) == texels * 8:
        return {83: Lump(headers.data), 98: sky, 105: Lump(bytes(lights))}
    return None


def plan(source, stages=()):
    target, owners, consumed = {}, {}, {}
    for run in stages:
        stage = run(source, MappingProxyType(target))
        if not stage.name or not stage.writes:
            raise ValueError('Stage requires a name and output')
        for i in stage.consumes:
            if type(i) is not int or not 0 <= i < COUNT or i in consumed:
                raise ValueError(f'{stage.name} invalid or duplicate source claim {i}')
            consumed[i] = stage.name
        for i, lump in stage.writes.items():
            if type(i) is not int or not 0 <= i < COUNT or i in target:
                raise ValueError(f'{stage.name} invalid or duplicate target {i}')
            if not isinstance(lump, Lump) or not lump.data:
                raise ValueError(f'{stage.name} target {i} requires a populated Lump')
            owners[i] = stage.name
            target[i] = lump
    if all(i not in target and i not in consumed for i in (83, 98, 105)):
        pages = sky_pages(source)
        if pages:
            target.update(pages)
            for i in pages:
                owners[i] = 'sky-pages'
            # Local lights of the source are not converted here, so its lump 105 stays pending.
            consumed.update({83: 'sky-pages', 98: 'sky-pages'})
    rows, pending = [], []
    for i, lump in enumerate(source.lumps):
        if not lump.data:
            continue
        if i in COPY and i not in target and i not in consumed and lump.version == 0:
            if len(lump.data) % COPY[i]:
                raise ValueError(f'Trailing partial record at TF|2 slot {i}')
            target[i] = lump
            consumed[i] = owners[i] = 'copy'
        if i not in consumed:
            pending.append(i)
        role, destination = ROLES.get(i, ('unknown', None))
        rows.append(
            dict(
                slot=i,
                role=role,
                related_target=destination,
                version=lump.version,
                bytes=len(lump.data),
                stage=consumed.get(i),
                external=str(source.external[i]) if source.external[i] else None,
            )
        )
    required = set(REQUIRED)
    if RENDER_SET.intersection(target):
        required |= RENDER_SET
    if OBJECT_SET.intersection(target) or 80 in target:
        required |= OBJECT_SET
    missing = sorted(required.difference(target))
    if not {71, 73}.intersection(target):
        missing.append('71 or 73')
    image = encode(target)
    outputs = []
    for i in sorted(target):
        offset, length, version, _ = ENTRY.unpack_from(image, 16 + 16 * i)
        outputs.append(dict(slot=i, offset=offset, bytes=length, version=version, stage=owners[i]))
    report = dict(
        schema='rut-tfc-v1',
        source=str(source.path),
        source_version=37,
        source_revision=source.revision,
        source_digest=source.digest,
        target_version=47,
        target_revision=30,
        inputs=rows,
        targets=outputs,
        pending_source=pending,
        missing_target=missing,
        engine_ready=False,
        candidate_sha256=sha256(image).hexdigest(),
        candidate_bytes=len(image),
    )
    return image, report
