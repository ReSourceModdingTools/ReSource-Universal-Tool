"""Assemble converted assets, original weapon UI bindings and generated runtime."""

from __future__ import annotations

import copy
import json
import os
from pathlib import Path
import re
import shutil
import sys

TOOL = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/ReInterface/rui'))
sys.path.insert(0, str(TOOL / 'foundation/scripts'))
from rut_scratch import make, own
from universal_mod_files import add_start_functions, mod_id_error, mod_id_of, mod_init_callback, mod_vdf
from weapon_config import rewrite_weapon_config, scalar_settings, adapt_s3_weapon_config
from script_lifetime_shots import patch_mod


def _read(path):
    return Path(path).read_text(encoding="utf-8-sig")


def _identifier(value):
    if not isinstance(value, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", value):
        raise ValueError("Weapon/mod identifiers must contain letters, digits and underscores.")
    return value


def _path(root, value):
    path = Path(value).expanduser()
    return (root / path).resolve() if not path.is_absolute() else path.resolve()


def _same_file_bytes(a, b):
    # Streamed byte comparison; packages can be large, so never load both into memory.
    import filecmp

    return filecmp.cmp(a, b, shallow=False)


def _copy_unique(source, target, conflict):
    """Copy source to target unless an identical file is already there; differing content is a conflict."""
    if target.exists():
        if not _same_file_bytes(target, source):
            raise ValueError(conflict)
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)


def _route_strings(text, routes):
    # Replace complete authored string values, preserving surrounding source.
    return re.sub(r'"([^"\r\n]*)"', lambda m: '"' + routes.get(m[1], m[1]) + '"', text)


def _hook_source(source, name, hook, arguments):
    pattern = re.compile(r"(\bfunction\s+" + re.escape(name) + r"\s*\(([^)]*)\)\s*\{)")
    matches = list(pattern.finditer(source))
    if len(matches) != 1:
        raise ValueError(f"Expected one callback definition for {name}.")
    match = matches[0]
    names = [re.search(r"([A-Za-z_]\w*)\s*(?:=.*)?$", p.strip()).group(1) for p in match[2].split(",") if p.strip()]
    if len(names) < arguments:
        raise ValueError(f"Callback {name} has too few parameters for its runtime hook.")
    call = "\n " + hook + "(" + ", ".join(names[:arguments]) + ")\n"
    return source[: match.end()] + call + source[match.end() :]


def assemble_weapon(request_file, output, *, emit=None, cancel=None):
    request_file = Path(request_file).resolve(strict=True)
    root = request_file.parent
    request = json.loads(_read(request_file))
    if request.get("schema") != "resource-weapon-port-v1":
        raise ValueError("Expected resource-weapon-port-v1.")
    namespace = _identifier(request["namespace"])
    mod_id = request.get("mod_id") or namespace
    if mod_id_error(mod_id):
        mod_id = mod_id_of(_identifier(mod_id))
    source_config = _path(root, request["source_config"])
    weapon = _identifier(request.get("weapon", source_config.stem))
    output = Path(output).resolve()
    if output.exists():
        raise ValueError("Choose a fresh weapon output directory.")
    routes = dict(request.get("asset_routes", {}))
    if any(not isinstance(k, str) or not isinstance(v, str) for k, v in routes.items()):
        raise ValueError("Asset routes must map source strings to converted strings.")
    sources = []
    for row in request.get("source_scripts", []):
        when = row.get("when", ["SERVER", "CLIENT"])
        if not isinstance(when, list) or not when or any(v not in ("SERVER", "CLIENT") for v in when):
            raise ValueError("Script scope must contain SERVER and/or CLIENT.")
        sources.append(dict(path=_path(root, row["path"]), when=when))
    function_names = set()
    for row in sources:
        row["text"] = _read(row["path"])
        function_names.update(re.findall(r"\bfunction\s+([A-Za-z_]\w*)\s*\(", row["text"]))
    symbols = {name: namespace + "_" + name for name in function_names}
    for row in sources:
        text = _route_strings(row["text"], routes)
        row["text"] = re.sub(r"\b[A-Za-z_]\w*\b", lambda m: symbols.get(m[0], m[0]), text)
    config = _read(source_config)
    settings = scalar_settings(config)
    callbacks = {key: symbols[value] for key, value in settings.items() if value in symbols}
    particle_document = None
    particle_options = request.get("particles")
    if particle_options:
        from particle_render_routes import prepare_world_refraction

        document = json.loads(_read(_path(root, particle_options["manifest"])))
        materials = particle_options.get("materials")
        rules = particle_options["render_routes"]
        if document.get("schema") == "resource-efct-pack-v1":
            particle_document = prepare_world_refraction(document, rules, materials)
        else:
            from pcf_to_efct import convert

            particle_document = convert(
                document,
                namespace=namespace,
                systems=particle_options.get("systems"),
                render_routes=rules,
                material_profiles=materials,
            )
            if particle_document.get("unsupportedFeatures"):
                raise ValueError("Particle conversion has unsupported source operators.")
        for effect in particle_document["effects"]:
            for element in effect["elements"]:
                element["material"] = routes.get(element["material"], element["material"])
    runtime = None
    profile = request.get("runtime")
    if profile:
        from weapon_runtime import generate_runtime

        profile = copy.deepcopy(profile)
        profile.setdefault("namespace", namespace)
        profile.setdefault("weapon_class", weapon)
        world_effect = profile.get("heat", {}).get("world_effect")
        if world_effect and "source_effect" in world_effect:
            if particle_document is None:
                raise ValueError("A source effect binding requires the particle manifest.")
            source_effect = world_effect.pop("source_effect")
            source_names = {e["name"] for e in particle_document["effects"] if e.get("sourceName") == source_effect}
            source_names.add(source_effect)
            companion = [r for r in particle_document["worldRenderRoutes"] if r["sourceEffect"] in source_names]
            if len(companion) != 1:
                raise ValueError("Expected one generated world companion for " + source_effect)
            world_effect["asset"] = companion[0]["effect"]
            if "controlPoint" in companion[0]:
                world_effect.setdefault("control_point", companion[0]["controlPoint"])

        # Hook references to original source callbacks must follow namespacing.
        def remap(value):
            if isinstance(value, dict):
                return {k: remap(v) for k, v in value.items()}
            if isinstance(value, list):
                return [remap(v) for v in value]
            return symbols.get(value, value) if isinstance(value, str) else value

        runtime = generate_runtime(remap(profile), settings)
        signatures = {"OnWeaponActivate": 1, "OnWeaponDeactivate": 1, "OnWeaponPrimaryAttack": 1, "OnWeaponReload": 2}
        for key, hook in runtime["callback_hooks"].items():
            original = settings.get(key)
            renamed = symbols.get(original)
            if renamed:
                owners = [s for s in sources if re.search(r"\bfunction\s+" + re.escape(renamed) + r"\s*\(", s["text"])]
                if len(owners) != 1:
                    raise ValueError(f"Cannot locate original callback {original}.")
                owners[0]["text"] = _hook_source(owners[0]["text"], renamed, hook, signatures[key])
            else:
                if key == "OnWeaponPrimaryAttack":
                    raise ValueError("The original primary-attack callback source is required to preserve firing.")
                callbacks[key] = hook
    config = rewrite_weapon_config(
        config,
        routes=routes,
        slot_map=request.get("slot_map", {}),
        settings={**request.get("settings", {}), **(runtime["config_updates"] if runtime else {}), **callbacks},
        mods={**request.get("mods", {}), **(runtime.get("mod_updates", {}) if runtime else {})},
        callbacks=symbols,
    )
    config = adapt_s3_weapon_config(_route_strings(config, routes))
    output.parent.mkdir(parents=True, exist_ok=True)
    stage = own(make(output.name + "-", output.parent))
    try:
        mod = stage / "mods" / mod_id
        script_dir = mod / "scripts/vscripts"
        script_dir.mkdir(parents=True)
        (mod / "overrides/scripts/weapons").mkdir(parents=True)
        config_path = mod / "overrides/scripts/weapons" / (weapon + ".txt")
        config_path.write_text(config, encoding="utf-8", newline="\n")
        slot_report = {"skipped": "request has no target_game"}
        known_to_game = False
        if request.get("target_game"):
            from weapon_slots import reconcile, destination, engine_capacity, ui_references

            target, engine = destination(_path(root, request["target_game"]))
            known_to_game = (target / config_path.name).is_file()
            config, slot_report = reconcile(
                config_path,
                source_config,
                [target],
                [source_config.parent],
                engine_capacity(engine) if engine else {},
                ui_references([target]) | {v.casefold() for v in routes.values()},
                routes,
            )
            config_path.write_text(config, encoding="utf-8", newline="\n")
        spring_report = {"skipped": "request has no target_game"}
        if request.get("target_game"):
            from rut_paths import bootstrap

            bootstrap()
            from universal_mod_merge import decode, encode
            from weapons import springs

            source_list = _path(root, request.get("source_springs", source_config.with_name(Path(springs.FILE).name)))
            target_list = target / Path(springs.FILE).name
            if absent := [str(p) for p in (source_list, target_list) if not p.is_file()]:
                spring_report = {"skipped": "no list of view kick springs: " + ", ".join(absent)}
            else:
                text, encoding = decode(target_list.read_bytes())
                config, text = springs.brought(config, decode(source_list.read_bytes())[0], text)
                spring_report = {"added": text is not None}
                if text is not None:
                    config_path.write_text(config, encoding="utf-8", newline="\n")
                    config_path.with_name(target_list.name).write_bytes(encode(text, encoding))
            if emit and "skipped" in spring_report:
                emit({"kind": "log", "message": "Warning: " + spring_report["skipped"]})
        (mod / "mod.vdf").write_text(
            mod_vdf(dict(id=mod_id, name=request.get("mod_name") or namespace, author="ReSource", version="1.0.0",
                         description=f"The weapon {weapon}, made with ReSource Universal Tool.")),
            encoding="utf-8",
            newline="\n",
        )
        scopes = {"SERVER": [], "CLIENT": []}
        for number, row in enumerate(sources):
            name = namespace + "_" + str(number) + "_" + row["path"].name
            (script_dir / name).write_text(row["text"], encoding="utf-8")
            for scope in row["when"]:
                scopes[scope].append(name)
        if runtime:
            for relative, text in runtime["files"].items():
                target = (mod / relative).resolve()
                if not target.is_relative_to(mod.resolve()):
                    raise ValueError("Runtime output escaped the mod directory.")
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(text, encoding="utf-8")
            for scope, names in runtime["script_includes"].items():
                scopes[scope].extend(names)
        initializers = request.get("init_functions", {"SERVER": [], "CLIENT": []})
        init_lines = []
        for scope in ("SERVER", "CLIENT"):
            missing = [name for name in initializers.get(scope, []) if name not in symbols]
            if missing:
                raise ValueError(f"{scope} init functions are not defined by the source scripts: {', '.join(missing)}")
            calls = [symbols[name] + "()" for name in initializers.get(scope, [])]
            if runtime:
                calls.insert(0, runtime["init_hook"] + "()")
            if not known_to_game:
                # The game reads the settings of a weapon of its own by itself; a new one is unknown to it until this.
                calls.insert(0, f'PrecacheWeapon( "{weapon}" )')
            if calls:
                name = mod_init_callback(mod_id, scope)
                init_lines.append(
                    "#if "
                    + scope
                    + "\nglobal function "
                    + name
                    + "\nvoid function "
                    + name
                    + "()\n{\n"
                    + "".join(" " + call + "\n" for call in calls)
                    + "}\n#endif\n"
                )
        if init_lines:
            init_name = namespace + "_init.gnut"
            (script_dir / init_name).write_text("\n".join(init_lines), encoding="utf-8")
            for scope in scopes:
                scopes[scope].append(init_name)
        rson = "".join(
            'When: "' + scope + '"\nScripts:\n[\n' + "".join("    " + name + "\n" for name in names) + "]\n"
            for scope, names in scopes.items()
            if names
        )
        (script_dir / "scripts.rson").write_text(rson, encoding="utf-8")
        add_start_functions(mod)
        patch_mod(mod)
        paks = mod / "paks/Win64"
        paks.mkdir(parents=True)
        package_names = []
        packages = [_path(root, p) for p in request.get("asset_packages", [])]
        if request.get("asset_conversion"):
            from porting_cli import parser, execute

            job = request["asset_conversion"]
            args = [
                "port",
                *[str(_path(root, p)) for p in job["inputs"]],
                "--output",
                str(stage / "converted-assets"),
                "--name",
                namespace,
                "--pack",
                "--no-sounds",
            ]
            for name in ("source_package", "target_package"):
                for path in job.get(name + "s", []):
                    args.extend(["--" + name.replace("_", "-"), str(_path(root, path))])
            if job.get("deps"):
                args.extend(["--deps", str(_path(root, job["deps"]))])
            result, code = execute(parser().parse_args(args), emit or (lambda event: None), cancel)
            if code or result.get("status") != "complete" or not result.get("rpak"):
                raise ValueError("The shared asset conversion did not produce a complete package.")
            packages.append(Path(result["rpak"]))
        for source in packages:
            if source.suffix.lower() != ".rpak":
                raise ValueError("Asset packages must name existing converted RPAKs.")
            companions = [source]
            companions.extend(
                p
                for p in (source.with_suffix(".starpak"), source.with_name(source.stem + ".opt.starpak"))
                if p.is_file()
            )
            if source.with_suffix(".dll").is_file():
                companions.append(source.with_suffix(".dll"))
            for item in companions:
                _copy_unique(item, paks / item.name, "Conflicting package companion name " + item.name)
            package_names.append(source.name)
        if particle_document:
            from efct_pack import pack

            package_name = namespace + "_effects.rpak"
            if (paks / package_name).exists():
                raise ValueError("Generated particle package collides with a supplied package.")
            (paks / package_name).write_bytes(pack(particle_document))
            package_names.append(package_name)
        if request.get("audio"):
            sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/ReAudition/audio_authoring'))
            from miles_s3_mod import export_mod

            audio = request["audio"]
            audio_spec = json.loads(_read(_path(root, audio["project"])))
            audio_output = stage / "audio-package"
            export_mod(
                _path(root, audio["ship"]),
                audio_spec,
                _path(root, audio.get("base", ".")),
                audio_output,
                stock_project=_path(root, audio["stock_project"]) if audio.get("stock_project") else None,
            )
            for source in audio_output.rglob("*"):
                if not source.is_file():
                    continue
                target = stage / source.relative_to(audio_output)
                _copy_unique(source, target, "Audio package output collides with weapon files.")
            shutil.rmtree(audio_output)
        # Explicit audio above comes first; whatever the weapon still asks for is derived from its own files.
        import port_sounds

        # A weapon of the game itself names that game's sounds: another game's sounds of the same name are not its own.
        sounds = dict(status="not-applicable") if request.get("source_is_target") else port_sounds.deliver_or_warn(
            namespace,
            stage / "sounds-package",
            target=[_path(root, request[key]) for key in ("target_game",) if request.get(key)]
            + ([_path(root, request["audio"]["ship"])] if request.get("audio") else []),
            sources=[source_config, *(row["path"] for row in sources)],
            scripts=[mod],
            packages=[paks / name for name in dict.fromkeys(package_names)],
            supplied=sorted((stage / "audio/ship").glob("*.mbnk")),
        )
        if sounds.get("output") and (stage / "audio-mod.json").exists():
            # The weapon's own audio project is 1 installable package already; keep this one beside it.
            os.rename(sounds["output"], stage / "sounds")
            sounds["output"] = str(output / "sounds")
        elif sounds.get("output"):
            for source in Path(sounds["output"]).rglob("*"):
                if source.is_file():
                    _copy_unique(
                        source, stage / source.relative_to(sounds["output"]), "Sound package collides with weapon files."
                    )
            shutil.rmtree(sounds["output"])
            sounds["output"] = str(output)
        if emit:
            for warning, text in port_sounds.messages(sounds):
                emit({"kind": "log", "message": ("Warning: " if warning else "") + text})
        (paks / "preload.rson").write_text(
            "Paks:\n[\n" + "".join("    " + name + "\n" for name in dict.fromkeys(package_names)) + "]\n",
            encoding="utf-8",
        )
        runtime_files = dict(request.get("runtime_files", {}))
        if runtime and "material_runtime_plugin" in runtime["required_features"]:
            runtime_files.setdefault(
                "bin/x64_retail/plugins/ResourceMaterial.dll",
                str(Path(__file__).resolve().parents[3] / 'plugins/material_runtime_plugin/build/ResourceMaterial.dll'),
            )
            catalog = "bin/x64_retail/plugins/ResourceMaterial.catalog.json"
            if catalog not in runtime_files:
                sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'plugins/material_runtime_plugin'))
                import make_catalog

                if (body := make_catalog.make()) is not None:
                    (stage / catalog).parent.mkdir(parents=True, exist_ok=True)
                    (stage / catalog).write_bytes(body)
        for relative, supplied in runtime_files.items():
            target = (stage / relative).resolve()
            if not target.is_relative_to(stage.resolve()) or target == stage:
                raise ValueError("Runtime dependency path escaped the output directory.")
            source = _path(root, supplied)
            if not source.is_file():
                raise ValueError(f"Supply {relative} in runtime_files. Missing local dependency: {source}")
            _copy_unique(source, target, "Runtime dependency collides with generated files.")
        report = dict(
            schema="resource-weapon-port-result-v1",
            status="complete",
            output=str(output),
            weapon=weapon,
            mod_id=mod_id,
            namespace=namespace,
            source_config=str(source_config),
            asset_packages=package_names,
            callbacks=callbacks,
            runtime=bool(runtime),
            required_features=["core_script_overrides"] + (runtime["required_features"] if runtime else []),
            weapon_slots=slot_report,
            view_kick_springs=spring_report,
            sounds=sounds,
            in_game_verified=False,
        )
        (stage / "weapon-port.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        if cancel is not None and cancel.is_set():
            raise InterruptedError("Weapon port cancelled.")
        os.rename(stage, output)
        if emit:
            emit({"kind": "log", "message": "Weapon scripts, original UI bindings and converted packages assembled."})
        return report
    finally:
        if stage.exists():
            shutil.rmtree(stage)
