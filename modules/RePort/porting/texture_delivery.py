"""Original nonblocking texture comparison orchestration for completed deliveries."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
import json
import sys


def _read(path):
    return json.loads(Path(path).resolve(strict=True).read_text(encoding='utf-8-sig'))


def compare_delivery(
    configuration,
    output,
    cache,
    *,
    source_exports=(),
    isolations=(),
    target_package=None,
    target_guids=None,
    source_packages=(),
    emit=None,
    cancel=None,
):
    """Use job-wide receipts; changed/unsupported textures never veto delivery.

    Explicit mappings may use previously decoded PNG+metadata endpoints, avoiding
    native exports. Native provider endpoints retain compare_batch's actual
    decoded-content cache, including external texture streams.
    """
    if configuration is False or configuration == 'off':
        return dict(status='skipped', reason='Texture comparison disabled for this job')
    settings = {} if configuration in (None, True, 'auto') else configuration
    if not isinstance(settings, dict):
        return dict(status='unavailable', reason='Texture comparison options must be an object, auto or off')
    if settings.get('enabled') is False:
        return dict(status='skipped', reason='Texture comparison disabled for this job')
    output = Path(output)
    try:
        try:
            import universal_project
        except ModuleNotFoundError as error:
            if error.name != 'universal_project':
                raise
            universal_project = None
        if universal_project is not None:
            cache = universal_project.cache_path('texture-comparisons', fallback=cache)
        request = dict(settings.get('request', {}))
        if 'mappings' in settings:
            request['mappings'] = settings['mappings']
        if not request and isolations and not source_exports and not settings.get('source_export_receipts'):
            module_root = str(Path(__file__).resolve().parent)
            if module_root not in sys.path:
                sys.path.insert(0, module_root)
            from map_texture_comparison import compare_map

            mapped = compare_map(isolations, output, cache, _read, emit, cancel)
            if mapped is not None:
                return mapped
        if not request:
            originals = {}
            receipts = list(source_exports) + list(settings.get('source_export_receipts', []))
            if not receipts and universal_project is not None:
                receipts = universal_project.resolve_export_receipts(
                    roots=[path for path, _ in isolations] + ([target_package] if target_package else [])
                )
            for path in dict.fromkeys(map(str, receipts)):
                for asset in _read(path).get('assets', []):
                    if asset.get('type') != 'txtr' or not asset.get('guid'):
                        continue
                    package = asset.get('package')
                    if not package and len(source_packages) == 1:
                        package = source_packages[0]
                    if package:
                        identity = (str(Path(package).resolve()), str(asset['guid']).lower().removeprefix('0x'))
                        originals.setdefault(int(asset['guid'], 16), {})[identity] = asset
            if not originals:
                return dict(
                    status='unavailable',
                    reason='No original texture provider receipts available; conversion/delivery retained',
                )
            rows = []
            if isolations:
                for path, receipt in isolations:
                    packs = [r for r in receipt['files'] if r['path'].lower().endswith('.rpak')]
                    if len(packs) != 1:
                        raise ValueError('Texture comparison requires an explicit single target package per isolation')
                    target = str(Path(path).resolve().parent / packs[0]['path'])
                    for asset in receipt.get('identities', []):
                        if asset.get('type') != 'txtr':
                            continue
                        candidates = originals.get(int(asset['source_guid'], 16), {})
                        if len(candidates) != 1:
                            rows.append(
                                dict(
                                    name=asset['private_name'],
                                    error='Original texture provider missing or ambiguous in job receipts',
                                )
                            )
                            continue
                        package, guid = next(iter(candidates))
                        rows.append(
                            dict(
                                name=asset['private_name'],
                                source=dict(package=package, guid=guid),
                                target=dict(package=target, guid=asset['private_guid']),
                            )
                        )
            elif target_package:
                allowed = None if target_guids is None else set(target_guids)
                for guid, candidates in originals.items():
                    if allowed is not None and guid not in allowed:
                        continue
                    if len(candidates) != 1:
                        rows.append(dict(name=f'{guid:016x}', error='Ambiguous original texture provider'))
                        continue
                    package, source_guid = next(iter(candidates))
                    rows.append(
                        dict(
                            name=f'{guid:016x}',
                            source=dict(package=package, guid=source_guid),
                            target=dict(package=str(target_package), guid=f'{guid:016x}'),
                        )
                    )
            if not rows:
                return dict(status='unavailable', reason='No converted texture pairs in this job')
            request['mappings'] = rows
        module_root = str(Path(__file__).resolve().parent)
        if module_root not in sys.path:
            sys.path.insert(0, module_root)
        from texture_comparison import compare_batch

        report = compare_batch(request, output, cache, emit=emit, cancel=cancel)
        if cancel is not None and cancel.is_set():
            raise InterruptedError('Port cancelled during texture comparison')
        return dict(
            status='complete',
            report=str(output / 'texture-comparison.json'),
            summary=report['summary'],
            cache_hits=report['cache_hits'],
            cache=str(cache),
            source_export_receipts=(
                list(dict.fromkeys(map(str, receipts)))
                if not settings.get('request') and 'mappings' not in settings
                else []
            ),
            blocking=False,
            scope=report['scope'],
        )
    except InterruptedError:
        raise
    except Exception as error:
        if cancel is not None and cancel.is_set():
            raise InterruptedError('Port cancelled during texture comparison') from error
        # A visual discrepancy, unsupported decode or missing old provider must
        # remain visible without discarding a successfully converted package.
        return dict(status='unavailable', reason=str(error), blocking=False)
