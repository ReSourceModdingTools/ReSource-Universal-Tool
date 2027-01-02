"""Makes the HUD of an older Source game from its VGUI files: layouts, pictures, fonts and texts, and a script that lists every
element for the mod ResourceHudElements. Nothing in here knows a HUD: which screens there are and where they stand is data.

Each part is done for itself. What can not be made is named with its reason, and the rest is made without it.
"""

import fnmatch
import json
import re
import shutil
import sys
import time
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

for folder in ('modules/ReInterface/rui', 'modules/ReInterface/vgui', 'modules/ReInterface', 'modules/RePort/porting', 'modules/RePort/porting/pilots', 'modules/RePort/porting/shader_tool/converter-prototype', 'modules/ReDeploy/scripts', 'app/scripts'):
    if (place := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(place)

import config_edits  # noqa: E402
import package_listings  # noqa: E402
import rui_fonts  # noqa: E402
import rui_universal_port  # noqa: E402
import rut_job_log  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import vgui_fonts  # noqa: E402
import vgui_text  # noqa: E402
from pilot_menu.kv import parse  # noqa: E402
from import_spline_vmt import vtf_to_dds  # noqa: E402
from vfont import Face  # noqa: E402
from vgui_hud import SCREENS, Converter, SourceScheme, known_to, on_this_pc, screens_of  # noqa: E402

PAKS = 'paks/Win64'
DRAW_FAMILY = 'rgdu'  # the materials that the image control of the game draws
CALLS = 200  # in 1 function of the script: its compiler has 1 table of constants for each function
TEXT_KEY = re.compile(r'#(\w+)')
SLOT_KEY = re.compile(r'(%\+?offhand)(\d+)(?=%)', re.IGNORECASE)


def quoted(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n') + '"'


# ---------------------------------------------------------------- fonts


def font_files(scheme_text):
    """The routes of the font files that a scheme loads."""
    block = next((n for n in on_this_pc(parse(scheme_text))[0].children if n.key.casefold() == 'customfontfiles'), None)
    return [n.value.replace('\\', '/') for n in block.children if n.value] if block else []


def difference(widths, other):
    """How much wider or narrower the characters of another font are, as a mean share. Every character that it lacks counts as 1."""
    shares = [abs(other[c] / width - 1) if c in other else 1 for c, width in widths.items() if width]
    return sum(shares) / len(shares) if shares else 1


def nearest(widths, faces):
    """(place in the font table, difference) of the font of the game that is most like this one."""
    return min(((slot, difference(widths, other)) for slot, other in faces.items()), key=lambda row: (row[1], row[0]))


def give_places(wanted, opened, faces, free):
    """({typeface: place in the font table}, [typefaces that are made], [(typeface, why it is another font)]).

    wanted: {typeface: number of texts}, opened: {typeface: widths of its characters}, faces: {place: widths} of the game.
    A typeface that the game has keeps that one. The most used of the others get the free places."""
    places, made, replaced, free = {}, [], [], list(free)
    for name, _ in sorted(wanted.items(), key=lambda row: (-row[1], row[0])):
        widths = opened.get(name)
        if widths is None:
            places[name] = min(faces)
            replaced.append((name, 'The source game has no file of this font. The first font of the game is used'))
            continue
        slot = next((s for s, other in sorted(faces.items()) if rui_fonts.same_font(widths, other)), None)
        if slot is None and free:
            slot = free.pop(0)
            made.append(name)
        elif slot is None:
            slot, share = nearest(widths, faces)
            replaced.append((name, f'The font table of the game is full. Font {slot} is used, whose characters differ by {share:.1%} in width'))
        places[name] = slot
    return places, made, replaced


def font_packages(tools, game, own):
    """The packages with fonts of the game and of its mods, without those of this mod."""
    mods = [folder for name, folder in packs.entries(game / 'mods').items() if name.casefold() != own.casefold()]
    paks = [*package_listings.opened(game / PAKS, 'ui*.rpak'), *(p for folder in mods for p in sorted((folder / PAKS).glob('*.rpak')))]
    return list(dict.fromkeys(Path(row['package']) for row in tools.listed([str(p) for p in paks]) if row['type'] == 'font'))


def make_fonts(tools, result, files, scheme_text, game, own, title, work):
    """({look as in Result.fonts: look with its place in the font table}, [pak])"""
    wanted = Counter(part.text['look']['face'] for parts in result.parts.values() for part in parts if part.text)
    packages = font_packages(tools, game, own)
    faces = {}
    for package in packages:
        for slot, widths in rui_fonts.all_advances(package).items():
            faces.setdefault(slot, widths)
    opened, paths = {}, {}
    for route in font_files(scheme_text):
        try:
            path = files.unpack([route])[route.casefold()]
            with Face(path.read_bytes()) as face:
                for name in (n for n in wanted if n.casefold() in face.names):
                    opened[name], paths[name] = {c: face.glyph(c)[0] for c in face.characters()}, path
        except ValueError as error:
            result.problem(f'A font could not be read: {error}', route)
    free = [slot for slot in range(rui_fonts.SLOTS) if slot not in faces]
    places, made, replaced = give_places(wanted, opened, faces, free)
    for face, why in replaced:
        result.problem(why, f'{face} ({wanted[face]} texts)')
    paks = [vgui_fonts.build_fonts([(face, paths[face], places[face]) for face in made], game / PAKS / 'ui.rpak', work, title)] if made else []
    return {key: {**look, 'face': places[look['face']]} for key, look in result.fonts.items()}, paks


# ---------------------------------------------------------------- pictures


def stage_pictures(images, files):
    """([material of a picture], [(picture, why it is missing)]). Each picture is a copy of the material with a name of its own."""
    ready, missing = [], []
    for name, source in sorted(images.items()):
        route = f'materials/{source}.vmt'
        try:
            path = files.unpack([route])[route]
            textures = [t for t in files.material_names(path.read_text('utf-8', 'replace')).values() if t.endswith('.vtf')]
            files.unpack(textures)
        except ValueError as error:
            missing.append((name, str(error)))
            continue
        target = files.work / f'materials/{name}.vmt'
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)
        ready.append(target)
    return ready, missing


def stage_sprites(names, prefix, files, name, work):
    """([pak], [(picture, why it is missing)]). Pictures for the RUI system, which draws over the screens: textures below materials/vgui,
    each as <prefix>/<its name>. A row {"picture": name, "tall": share} has only this much of the height, from the top, as "$scale" of a material does."""
    sheets, missing, seen = {}, [], {}
    for row in names:
        sprite, tall = (row['picture'], float(row.get('tall', 1))) if isinstance(row, dict) else (row, 1.0)
        seen[f'{prefix}/{sprite}'.casefold()] = tall
        route = f'materials/vgui/{sprite}.vtf'.casefold()
        try:
            sheets[f'{prefix}/{sprite}'.casefold()] = vtf_to_dds(files.unpack([route])[route].read_bytes(), name=sprite)
        except (ValueError, OSError, KeyError) as error:
            missing.append((sprite, str(error)))
    return rui_universal_port.pack_sheets(sheets, work, name, seen) if sheets else [], missing


def port_pictures(tools, materials, target, name, work):
    """(pak or None, [(material, why it could not be converted)]). A material that fails is found by halves and left out."""
    failed = []

    def run(rows):
        return tools.porter(['port', *rows, '--vmt-draw-family', DRAW_FAMILY, '--target-package', target, '--name', name, '--pack', '--keep-material-names', '-o', work])

    def good(rows):
        """The rows that convert."""
        shutil.rmtree(work, ignore_errors=True)
        result = run(rows)
        if result.get('status') != 'failed' and not result.get('error'):
            return rows
        if len(rows) == 1:
            failed.append((rows[0], tf2port.porter_reason(result)))
            return []
        middle = len(rows) // 2
        return good(rows[:middle]) + good(rows[middle:])

    if not materials:
        return None, failed
    usable = good(materials)
    if failed and usable:
        shutil.rmtree(work, ignore_errors=True)
        if (result := run(usable)).get('status') == 'failed':
            raise ValueError('The pictures could not be packed: ' + tf2port.porter_reason(result))
    pak = next(Path(work).rglob(f'{name}.rpak'), None) if usable else None
    if usable and pak is None:
        raise ValueError('The porter made no package of the pictures')
    return pak, failed


# ---------------------------------------------------------------- texts


def own_key(prefix, key):
    return f'{prefix}_{key}'.upper()


def slot_keys(text, first):
    """The text with the key of each ability under the number that it has in Season 3, which counts from 0. first: the number of the first one in the source game."""
    return SLOT_KEY.sub(lambda m: f'{m[1]}{max(0, int(m[2]) - first)}', text)


def write_texts(files, pattern, used, prefix, folder, name, first_slot=0):
    """The texts of the source game in each of its languages, under keys of their own: a game can have the same key with another text.
    pattern: route with a {} for the language. Gives the line for mod.vdf and {key: own key}."""
    before, after = pattern.casefold().split('{}')
    used, keys, route_of = {k.casefold() for k in used}, {}, f'resource/localization/{name}_{{}}.txt'
    for route in sorted(r for r in files.names if r.startswith(before) and r.endswith(after)):
        language = route[len(before) : -len(after)]
        found = {key: text for key, text in config_edits.translations(files.unpack([route])[route].read_bytes()).items() if key.casefold() in used}
        if not found:
            continue
        keys |= {key.casefold(): own_key(prefix, key) for key in found}
        path = folder / route_of.format(language)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(mod_files.localization_bytes(mod_files.localization_text({own_key(prefix, k): slot_keys(text, first_slot) for k, text in sorted(found.items())}, language)))
    return ([route_of.format('%language%')] if keys else []), keys


# ---------------------------------------------------------------- the list for scripts


def vector(values):
    return '<' + ', '.join(f'{float(v):g}' for v in values) + '>'


def screen_call(name, kind, size, place):
    """ResourceHud_AddScreen() of a screen. place: wide (0 = fills the view), center, angles, warp, attachment and tall, all but the first 2 can be left out."""
    warp = '[ ' + ', '.join(f'{float(v)}' for v in place['warp']) + ' ]' if place.get('warp') else '[]'
    return (f'ResourceHud_AddScreen( {quoted(name)}, {quoted(kind)}, {float(size[0])}, {float(size[1])}, {float(place["wide"])}, {vector(place["center"])}, '
            f'{vector(place.get("angles", (0, 0, 0)))}, {warp}, {quoted(place.get("attachment", "CAMERA_BASE"))}, {float(place.get("tall", 0))} )')


def part_calls(screen, parts, widgets, keys, first_slot=0):
    """The calls for the parts of 1 screen. widgets: {look: route of its text widget}"""
    for part in parts:
        yield f'ResourceHud_AddPart( {quoted(screen)}, {quoted(part.path)}, {quoted(part.control)}, {str(part.shown).lower()} )'
        if text := part.text:
            widget = widgets.get(json.dumps(text['look'], sort_keys=True))
            if widget is None:
                continue
            shown = TEXT_KEY.sub(lambda m: '#' + keys.get(m[1].casefold(), m[1]), slot_keys(text['text'], first_slot))
            yield (f'ResourceHud_AddText( {quoted(screen)}, {quoted(part.path)}, $"{widget}", {text["height"]}, {float(text["align"])}, '
                   f'{vgui_text.VERTICAL[text["look"]["vertical"]]}, {quoted(shown)}, {str(text["caps"]).lower()}, {str(text["wrap"]).lower()}, {text["inset"]}, {text["order"]} )')


PICTURES = 'materials/vgui/'


def named_pictures(asked, names):
    """The pictures of a list whose names can have a * for all that the source game has there. names: of its files."""
    there = sorted({name[len(PICTURES) : -len('.vmt')] for name in names if name.startswith(PICTURES) and name.endswith('.vmt')})
    return list(dict.fromkeys(found for name in asked for found in (fnmatch.filter(there, name.casefold()) if '*' in name else [name])))


def picture_calls(prefix, own, tables, image):
    """The calls for the pictures that scripts name. own: names as the source game has them, tables: {table: {name: picture}}."""
    for group, rows in ((prefix, {name: name for name in own}), *((f'{prefix}_{table}', rows) for table, rows in tables.items())):
        for name, picture in sorted(rows.items()):
            yield f'ResourceHud_AddPicture( {quoted(group)}, {quoted(name)}, $"{image(picture)}" )'


def constant(value, kind, keys, image, first_slot=0):
    """A value of the data as 1 of the script. kind: the input that gets it."""
    if kind == 'image':
        return f'$"{image(value)}"'
    if isinstance(value, bool):
        return str(value).lower()
    if isinstance(value, str):
        return quoted(TEXT_KEY.sub(lambda m: '#' + keys.get(m[1].casefold(), m[1]), slot_keys(value, first_slot)))
    return vector(value) if isinstance(value, list) else str(float(value))


def set_calls(prefix, sets, parts, keys, image, problem, first_slot=0):
    """The calls for the HUDs, each a set of parts, with the functions that move them.

    sets: {name: {screens: […], role: who can have it when his own HUD is not there, start: {part: {input: value that it starts with}}, parts: {part: {input: value of the game,
    or [value of the game, from, from, to, to]}}, replaces: [parts of the HUD of the game that are not shown with it,
    see game-parts.json of the HUD elements], drivers: [functions]}}. A part that the layouts do not have is named and left out."""
    for name, row in sets.items():
        screens = [f'{prefix}/{screen}' for screen in row['screens']]
        there = {part.path for screen in row['screens'] for part in parts.get(screen, ())}
        more = f'[ {", ".join(map(quoted, screens[1:]))} ]' if screens[1:] else '[]'
        yield f'ResourceHud_AddSet( {quoted(name)}, {quoted(screens[0])}, {more}, {quoted(row.get("role", ""))} )'
        for block in ('start', 'parts'):
            for path, inputs in row.get(block, {}).items():
                if path not in there:
                    problem('A HUD names a part that no layout has', f'{name}: {path}')
                    continue
                for kind, value in (inputs or {'': ''}).items():
                    if block == 'start':
                        yield f'ResourceHud_SetInput( {quoted(name)}, {quoted(path)}, {quoted(kind)}, {constant(value, kind, keys, image, first_slot)} )'
                        continue
                    value, *reach = value if isinstance(value, list) else [value]
                    yield f'ResourceHud_SetPart( {", ".join([*map(quoted, (name, path, kind, value)), *(str(float(v)) for v in reach)])} )'
        for part in row.get('replaces', ()):
            yield f'ResourceHud_ReplaceGamePart( {quoted(name)}, {quoted(part)} )'
        for driver in row.get('drivers', ()):
            yield f'ResourceHud_AddDriver( {quoted(name)}, {quoted(driver)}, {driver} )'


def script(calls, function):
    """A client script whose function makes all calls."""
    calls = list(calls)
    groups = [calls[at : at + CALLS] for at in range(0, len(calls), CALLS)]
    lines = ['// Made by RUT from the HUD files of the game: every screen and every element. ResourceHud_PrintParts() lists them.', '', f'global function {function}', '']
    lines += [f'void function {function}()', '{', *(f'\tGroup{i}()' for i in range(len(groups))), '}', '']
    for i, group in enumerate(groups):
        lines += [f'void function Group{i}()', '{', *('\t' + call for call in group), '}', '']
    return '\n'.join(lines)


def screen_rows(stock, rows):
    """vgui_screens.txt with more screens. rows: {name: (width, height, layout)}"""
    added = ''.join(
        f'\t{name}\n\t{{\n\t\ttype\t\t"vgui_screen_panel"\n\t\tpixelswide\t{w}\n\t\tpixelshigh\t{h}\n\t\tresfile\t\t"{route}"\n\t}}\n' for name, (w, h, route) in rows.items())
    at = stock.rindex('}')
    return stock[:at].rstrip() + '\n\n' + added + stock[at:]


# ---------------------------------------------------------------- all of it


def port_hud(tools, files, data, game, work, mod, function, used=(), report=print):
    """Write a whole HUD into the folder of a mod. Gives its Result and what the mod must name: {'texts': […], 'keys': {…}}.

    files: SourceFiles of the source game, used: keys of texts that the scripts of the mod show.
    data: prefix, scheme, texts (see write_texts), first_offhand (see slot_keys), screens {name: {layout, size, only: [elements]}} beside those in the source's own list, and
    places {name: where a screen stands, '*' for all others}, pictures [names] tables {name: {name: picture}} that scripts
    ask for by name (a * in a name takes all that fit), sprites [textures that are drawn over the screens, see stage_sprites], and sets (see set_calls)."""
    started, game, work, mod = time.perf_counter(), Path(game), Path(work), Path(mod)
    prefix, scheme_text, first_slot = data['prefix'], files.text(data['scheme']), data.get('first_offhand', 0)
    layouts = screens_of(files.text(SCREENS)) if SCREENS in files.names else {}
    layouts |= {name: (*row['size'], row['layout']) for name, row in data.get('screens', {}).items()}

    chosen = {name: row.get('only', ()) for name, row in data.get('screens', {}).items()}

    report('Converting the layouts')
    converter = Converter(files.text, SourceScheme(scheme_text), known_to(game / 'r5apex.exe'), prefix)
    made = {name: route for name, (wide, tall, source) in layouts.items() if (route := converter.screen(name, source, (wide, tall), chosen.get(name, ())))}
    result = converter.result
    sets = data.get('sets', {})
    pictures = list(picture_calls(prefix, named_pictures(data.get('pictures', ()), files.names), data.get('tables', {}), converter.image))
    starts = [inputs for row in sets.values() for inputs in row.get('start', {}).values()]
    for inputs in starts:
        if 'image' in inputs:
            converter.image(inputs['image'])
    used = {key for inputs in starts for kind, value in inputs.items() if kind != 'image' and isinstance(value, str) for key in TEXT_KEY.findall(value)} | set(used)
    for route, text in result.layouts.items():
        path = mod / 'overrides' / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')

    report(f'Converting {len(result.images)} pictures')
    materials, missing = stage_pictures(result.images, files)
    pak, failed = port_pictures(tools, materials, game / PAKS / 'common_early.rpak', f'{mod.name.casefold()}_pictures', work / 'pictures')
    sprites, unmade = stage_sprites(data.get('sprites', ()), prefix, files, f'{mod.name.casefold()}_sprites', work / 'sprites')
    for what, why in [*missing, *failed, *unmade]:
        result.problem(f'A picture is left out: {why}', Path(what).name)
    paks = [*([pak] if pak else []), *sprites]

    report('Converting the fonts')
    widgets = {}
    try:
        looks, fonts = make_fonts(tools, result, files, scheme_text, game, mod.name, f'{mod.name.casefold()}_fonts', work / 'fonts')
        titles = {f'{prefix}_text_{i}': look for i, look in enumerate(looks.values())}
        drawn = work / 'widgets'
        drawn.mkdir(parents=True, exist_ok=True)
        routes = vgui_text.build_text_widgets(titles, game / PAKS / 'ui.rpak', work / 'texts', drawn, f'{mod.name.casefold()}_text')
        widgets = dict(zip(looks, (routes[t] for t in titles)))
        paks += [*fonts, *sorted(drawn.glob('*.rpak'))]
        (mod / PAKS).mkdir(parents=True, exist_ok=True)
        for program in drawn.glob('*.dll'):
            shutil.copyfile(program, mod / PAKS / program.name)
    except (ValueError, OSError, KeyError) as error:
        result.problem(f'The texts can not be drawn: {error}', f'{len(result.fonts)} looks')

    texts = {m for parts in result.parts.values() for p in parts if p.text for m in TEXT_KEY.findall(p.text['text'])}
    lines, keys = write_texts(files, data['texts'], texts | set(used), prefix, mod, mod.name.casefold(), first_slot)
    for key in sorted((texts | set(used)) - {k for k in texts | set(used) if k.casefold() in keys}):
        result.problem('The source game has no text for this key', key)

    rows = {f'{prefix}_{name}': (*layouts[name][:2], route) for name, route in made.items()}
    places = data['places']
    calls = []
    for name in made:
        calls.append(screen_call(f'{prefix}/{name}', f'{prefix}_{name}', layouts[name][:2], places.get(name, places['*'])))
        calls += part_calls(f'{prefix}/{name}', result.parts[name], widgets, keys, first_slot)
    calls += pictures + list(set_calls(prefix, sets, result.parts, keys, converter.image, result.problem, first_slot))
    path = mod / 'scripts/vscripts' / f'cl_{function.casefold()}.gnut'
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(script(calls, function), encoding='utf-8', newline='\n')
    stock = (game / 'platform' / SCREENS).read_text('utf-8', 'replace').replace('\r\n', '\n')
    (mod / 'overrides' / SCREENS).parent.mkdir(parents=True, exist_ok=True)
    (mod / 'overrides' / SCREENS).write_text(screen_rows(stock, rows), encoding='utf-8', newline='\n')
    if paks:
        tf2port.stage_paks(paks, mod, 'Win64')

    for what, where in sorted(result.problems.items()):
        report(f'{what}: {len(where)} ({", ".join(where[:3])}{", …" if len(where) > 3 else ""})')
    rut_job_log.step(f'{len(made)} screens, {sum(map(len, result.parts.values()))} parts, {len(materials) - len(failed)} pictures in {time.perf_counter() - started:.1f} s')
    return result, {'texts': lines, 'keys': keys}
