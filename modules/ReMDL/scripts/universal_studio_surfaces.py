"""The surface lists that ReMDL reads next to the files of a command: collision surfaces go from game to game by name."""

from pathlib import Path

OPTION = '--surface-list'


def compiles_for_season_3(args):
    target = next((args[i + 1] for i, arg in enumerate(args[:-1]) if arg == '--target'), None)
    return args[:1] in (['compile'], ['append'], ['--target']) and target in ('apex-s3', 'both')


def target_list():
    """The surface list of the Season 3 game that RUT uses, or None."""
    import universal_redeploy
    import universal_tf2port

    try:
        game = universal_redeploy.game_root()
    except ValueError:  # no game is set or found; Compile says what that means for the surfaces of the model
        return None
    return universal_tf2port.surface_manifest(universal_tf2port.load_profile(), game)


def with_list(args):
    """The arguments of a compile for Season 3 with the surface list of the game, when they do not name one."""
    if not compiles_for_season_3(args) or OPTION in args or not (listed := target_list()):
        return args
    # Everything after -- is a source.
    end = args.index('--') if '--' in args else len(args)
    return [*args[:end], OPTION, listed, *args[end:]]


def inputs(args):
    """The files of the surface lists a command reads although its arguments do not name them."""
    listed, engine = None, 'apex-s3'
    if compiles_for_season_3(args):
        found = with_list(args)
        listed = found[found.index(OPTION) + 1] if OPTION in found[:-1] else None
    elif args[:1] == ['decompile']:
        import universal_studio_source

        for arg in args[1:]:
            if not arg.startswith('-') and Path(arg).is_file() and universal_studio_source.described(arg):
                listed, engine = universal_studio_source.surface_list(arg), 'titanfall2'
                break
    if not listed or not Path(listed).is_file():
        return []
    from resource_model.surface_catalog import SurfaceCatalogError, load_surface_catalog

    try:
        return [Path(listed).resolve(), *(Path(row['path']) for row in load_surface_catalog(
            listed, engine_profile=engine)['inputs'])]
    except (SurfaceCatalogError, OSError):  # the command itself says what is wrong with the list
        return [Path(listed).resolve()]
