"""Compile an S3 callback adapter around a retail widget's original program."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
import json
import math
import re
import shutil

from rui_image_layer import compile_callback

SOURCE_PROFILES = ('classic-tf2-v30', 'classic-s3-v39')
_TOKEN = re.compile(r'\w+|\S')


def _layout_pattern(snippet):
    """Match a C++ snippet independent of formatter whitespace."""
    tokens = _TOKEN.findall(snippet)
    parts = [re.escape(tokens[0])]
    for prev, token in zip(tokens, tokens[1:]):
        words = prev[-1].isalnum() or prev[-1] == '_'
        parts.append(r'\s+' if words and (token[0].isalnum() or token[0] == '_') else r'\s*')
        parts.append(re.escape(token))
    return ''.join(parts)


def _patch(template, snippet, replacement, *, pattern=None):
    """Apply a required template substitution; a missing anchor is an error."""
    template, count = re.subn(pattern or _layout_pattern(snippet), lambda _: replacement, template)
    if not count:
        raise ValueError(f'Retail bridge template is missing {snippet!r}.')
    return template


def build_bridge(
    project,
    source_dll,
    work,
    destination,
    *,
    image_aliases=None,
    source_profile='classic-tf2-v30',
    scalar_overrides=None,
    compile_adapter=True,
):
    """Keep the source module under a content-derived name and emit both exports."""
    if source_profile not in SOURCE_PROFILES:
        raise ValueError('Unsupported callback source ABI profile.')
    source_dll = Path(source_dll).resolve(strict=True)
    work, destination = Path(work), Path(destination)
    work.mkdir(parents=True, exist_ok=True)
    destination.mkdir(parents=True, exist_ok=True)
    from native_analysis import Image

    image = Image(source_dll)
    inventory = image.inventory()
    exports = {row['name'] for row in inventory['exports'] if not row['forwarder']}
    source_name = project['retail_conversion']['source_name']
    if source_name not in exports:
        raise ValueError(f'The retail module does not export {source_name}.')
    # These RUI modules are self-contained native programs. New imported DLL
    # contracts need an explicit dependency handler, rather than a search-path guess.
    if inventory['imports']:
        raise ValueError('Retail callback module has external imports requiring dependency conversion.')
    # Image already hashed the file (SHA-256 hex); reuse it instead of a second read.
    leaf = 'resource_retail_' + image.sha[:16] + '.dll'
    retained = destination / leaf
    if not retained.exists():
        shutil.copyfile(source_dll, retained)
    template = Path(__file__).with_suffix('.cpp').read_text(encoding='utf-8')
    image_aliases = image_aliases or {}
    job_offsets = project['retail_conversion']['job_offsets']
    aliases = ', '.join(
        '{' + json.dumps(a) + ', ' + json.dumps(b) + '}' for a, b in sorted(image_aliases.items())
    )
    replacements = {
        '@JOB_OFFSETS@': ', '.join(f'{{{a}, {b}}}' for a, b in job_offsets),
        '@RETAIL_MODULE@': leaf,
        '@VISIBLE_EXPORT@': project['name'],
        '@HIDDEN_EXPORT@': project['name'] + '__hidden',
        '@SOURCE_EXPORT@': source_name,
        '@IMAGE_ALIASES@': aliases or '{nullptr, nullptr}',
    }
    for key, value in replacements.items():
        template = _patch(template, key, value)
    if source_profile == 'classic-s3-v39':
        # Native v39 programs already speak the target utility ABI. Preserve
        # four-argument bounds and the native sine/localization service slots.
        template = _patch(
            template,
            'utilitySlots[21] = {...}',
            'utilitySlots[24] = {' + ', '.join(map(str, range(24))) + '}',
            pattern=r'utilitySlots\s*\[\s*21\s*\]\s*=\s*\{[^}]*\}',
        )
        template = _patch(template, 'void *retailApi[21];', 'void *retailApi[24];')
        template = _patch(template, 'slot < 21;', 'slot < 24;')
        template = _patch(template, 'retailApi[5] = reinterpret_cast<void *>(&measureBounds);', '')
        template = _patch(template, 'retailApi[11] = reinterpret_cast<void *>(&retailSine);', '')
        template = _patch(
            template,
            'retailApi[15] = reinterpret_cast<void *>(&lookupImage)',
            'retailApi[18] = reinterpret_cast<void *>(&lookupImage)',
        )
        template = _patch(template, 'targetApi[utilitySlots[15]]', 'targetApi[utilitySlots[18]]')

    overrides = []
    instance_bytes = project['counts']['instance_bytes']
    for index, (offset, value) in enumerate(sorted((scalar_overrides or {}).items())):
        if not isinstance(offset, int) or offset < 0 or offset % 4 or offset + 4 > instance_bytes:
            raise ValueError('Scalar compatibility override is outside the source instance.')
        if not math.isfinite(value):
            raise ValueError('Scalar compatibility override must be finite.')
        literal = repr(float(value)) + 'f'
        overrides.append(f'    const float sourceOverride{index} = {literal};')
        overrides.append(f'    std::memcpy(data + {offset}, &sourceOverride{index}, sizeof(float));')
    if overrides:
        call = 'callback(retailApi, context, instance, data);'
        template = _patch(template, call, call + '\n' + '\n'.join(overrides))
    cpp = work / 'retail_bridge.cpp'
    cpp.write_text(template, encoding='utf-8')
    adapter = work / (project['name'] + '.dll')
    if compile_adapter:
        compile_callback(work, cpp, adapter)
        shutil.copyfile(adapter, destination / adapter.name)
    return dict(
        adapter=adapter.name,
        retail_module=leaf,
        source_callback=source_name,
        source_sha256=image.sha,
        source_profile=source_profile,
        target_profile='classic-s3-v39',
        adapter_built=bool(compile_adapter),
        source_cpp=str(cpp),
        scalar_overrides=scalar_overrides or {},
        source_hidden_callback=(source_name + '__hidden') in exports,
        image_aliases=image_aliases,
        image_translation='lookup-service',
    )
