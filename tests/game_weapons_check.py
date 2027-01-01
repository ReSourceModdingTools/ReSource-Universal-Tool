"""Check every weapon of a ported weapon mod in the running game: give it, fire it, read its models, numbers, mods and sounds.

python tests/game_weapons_check.py RUT_CHECKOUT GAME_COPY [--mod TitanfallOneWeapons] [--holder tf1weapons] [--seconds 90] [--print]

The game must run already: it is started with runtime-diagnostics start --follow (see PROOF_QUEUE.md). Weapons, numbers and sounds come
from the files of the installed mod, so the same script tests any mod with weapon files.
"""
import argparse, json, re, subprocess, sys, tempfile, time
from pathlib import Path


def weapons(folder):
    for path in sorted((folder / 'scripts/weapons').glob('mp_*.txt')):
        text = re.sub(r'(?m)^\s*//.*$', '', path.read_text('utf-8', 'replace'))
        base, _, mods = re.split(r'(?im)^\s*"?(Mods)"?\s*$', text, maxsplit=1) if re.search(r'(?im)^\s*"?Mods"?\s*$', text) else (text, '', '')

        def value(key, missing=''):
            found = re.search(rf'(?im)^\s*"?{key}"?\s+"?([^"\r\n]*?)"?\s*$', base)
            return (found[1].strip() if found else '') or missing

        names, depth = [], 0
        for line in mods.splitlines():
            line = line.strip()
            if line == '{': depth += 1
            elif line == '}':
                depth -= 1
                if depth <= 0: break
            elif depth == 1 and line: names.append(line.strip('"').split('"')[0].strip())
        sounds = set(re.findall(r'(?im)^\s*"?[a-z0-9_]*sound[a-z0-9_]*"?\s+"([A-Za-z][^"]*)"', text))
        yield dict(name=path.stem, mode=value('fire_mode'), charge=float(value('charge_time', '0')), clip=int(float(value('ammo_clip_size', '-9'))),
                   damage=int(float(value('damage_near_value', '-9'))), view=value('viewmodel').lower(), world=value('playermodel').lower(), mods=names, sounds=sounds)


def listed(kind, name, values):
    return f'array<{kind}> {name} = [ ' + ', '.join(json.dumps(v) for v in values) + ' ]\n'


SERVER = r'''
thread void function() : ( names, modes, charges, clips, damages, views, worlds, mods )
{
	entity player = GetPlayerArray()[0]
	player.SetInvulnerable()
	float started = Time()
	int ok = 0
	int index = 0
	for ( index = 0; index < names.len() && Time() - started < LIMIT; index++ )
	{
		string name = names[index]
		bool offhand = modes[index].find( "offhand" ) == 0
		foreach ( entity old in player.GetMainWeapons() )
			player.TakeWeaponByEntNow( old )
		foreach ( entity old in player.GetOffhandWeapons() )
			player.TakeWeaponByEntNow( old )
		if ( !WeaponIsPrecached( name ) )
		{
			printt( "[tf1w] FAIL " + name + " not_precached" )
			continue
		}
		entity weapon
		if ( offhand )
		{
			if ( IsValid( player.GetOffhandWeapon( OFFHAND_LEFT ) ) )
				player.TakeOffhandWeapon( OFFHAND_LEFT )
			player.GiveOffhandWeapon( name, OFFHAND_LEFT, [] )
			weapon = player.GetOffhandWeapon( OFFHAND_LEFT )
		}
		else
		{
			player.GiveWeapon( name, WEAPON_INVENTORY_SLOT_PRIMARY_0, [] )
			player.SetActiveWeaponBySlot( eActiveInventorySlot.mainHand, WEAPON_INVENTORY_SLOT_PRIMARY_0 )
			weapon = player.GetActiveWeapon( eActiveInventorySlot.mainHand )
		}
		if ( !IsValid( weapon ) )
		{
			printt( "[tf1w] FAIL " + name + " not_given" )
			continue
		}
		string wrong = ""
		if ( clips[index] > 0 && weapon.GetWeaponPrimaryClipCountMax() != clips[index] )
			wrong += " clip=" + weapon.GetWeaponPrimaryClipCountMax() + "/" + clips[index]
		if ( damages[index] != -9 && weapon.GetWeaponSettingInt( eWeaponVar.damage_near_value ) != damages[index] )
			wrong += " damage=" + weapon.GetWeaponSettingInt( eWeaponVar.damage_near_value ) + "/" + damages[index]
		int clip = weapon.GetWeaponPrimaryClipCount()
		float given = Time()
		bool cloaked = player.IsCloaked( true )
		string fired = ""
		string view = ""
		while ( fired == "" && IsValid( weapon ) && Time() - given < 5.0 + charges[index] )
		{
			WaitFrame()
			if ( !IsValid( weapon ) )
				break
			if ( weapon.GetWeaponPrimaryClipCount() < clip )
				fired = "clip"
			else if ( player.GetLastFiredTime() > given )
				fired = "bullet"
			else if ( weapon.GetWeaponChargeFraction() > 0.0 && offhand )
				fired = "charge"
			else if ( !cloaked && player.IsCloaked( true ) )
				fired = "cloak"
			else
			{
				foreach ( entity shot in GetProjectileArrayEx( "any", TEAM_ANY, TEAM_ANY, player.GetOrigin(), 20000 ) )
				{
					if ( shot.ProjectileGetWeaponClassName() == name )
						fired = "projectile"
				}
			}
			entity held = weapon.GetWeaponViewmodel()
			if ( IsValid( held ) )
				view = string( held.GetModelName() ).tolower()
		}
		if ( fired == "" )
			wrong += " not_fired"
		if ( !IsValid( weapon ) )
			wrong += " weapon_gone"
		else
		{
			string world = string( weapon.GetModelName() ).tolower()
			if ( worlds[index] != "" && world.find( worlds[index] ) < 0 && world.find( views[index] ) < 0 ) // the gun in the hand names its view model
				wrong += " world=" + world
			foreach ( string one in split( mods[index], " " ) )
				weapon.SetMods( [ one ] )
			weapon.SetMods( [] )
		}
		if ( !offhand && views[index] != "" && view.find( views[index] ) < 0 )
			wrong += " view=" + view
		if ( wrong == "" )
			ok++
		printt( "[tf1w] " + ( wrong == "" ? "ok " : "FAIL " ) + name + " fired=" + fired + " seconds=" + ( Time() - given ) + wrong )
	}
	for ( int left = index; left < names.len(); left++ )
		printt( "[tf1w] NOT TESTED " + names[left] )
	printt( "[tf1w] done ok=" + ok + " of=" + names.len() + " seconds=" + ( Time() - started ) )
}()
'''

# Holds the trigger as long as the weapon charges, for the gun in the hand and for the weapon of the left hand.
CLIENT = r'''
thread void function() : ()
{
	float started = Time()
	while ( Time() - started < LIMIT )
	{
		entity player = GetLocalClientPlayer()
		float hold = 0.3
		entity weapon = player.GetActiveWeapon( eActiveInventorySlot.mainHand )
		if ( IsValid( weapon ) )
			hold = max( hold, weapon.GetWeaponSettingFloat( eWeaponVar.charge_time ) + 0.3 )
		player.ClientCommand( "+attack" )
		player.ClientCommand( "+offhand1" )
		float pressed = Time()
		while ( Time() - pressed < hold && player.GetActiveWeapon( eActiveInventorySlot.mainHand ) == weapon ) // the next weapon needs its own press
			WaitFrame()
		player.ClientCommand( "-attack" )
		player.ClientCommand( "-offhand1" )
		wait 0.15
	}
}()
'''

SOUNDS = r'''
foreach ( string sound in sounds )
{
	if ( !DoesAliasExist( sound ) )
		printt( "[tf1w] NO SOUND " + sound )
}
printt( "[tf1w] sounds checked=" + sounds.len() )
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('rut', type=Path)
    parser.add_argument('game', type=Path)
    parser.add_argument('--mod', default='TitanfallOneWeapons')
    parser.add_argument('--holder', default='tf1weapons')
    parser.add_argument('--seconds', type=float, default=90)
    parser.add_argument('--print', action='store_true', help='only write the script code out')
    parser.add_argument('--only', default='', help='only the weapons whose name this expression finds')
    a = parser.parse_args()
    found = [p.parent.parent for p in a.game.rglob(f'mods/{a.mod}/scripts/weapons')]
    if not found: raise SystemExit(f'{a.mod} is not in {a.game}')
    rows = [r for r in weapons(found[0]) if re.search(a.only, r['name'])]
    sounds = sorted(set().union(*(r['sounds'] for r in rows)))
    data = (listed('string', 'names', [r['name'] for r in rows]) + listed('string', 'modes', [r['mode'] for r in rows])
            + listed('float', 'charges', [max(0.0, r['charge']) for r in rows]) + listed('int', 'clips', [r['clip'] for r in rows])
            + listed('int', 'damages', [r['damage'] for r in rows]) + listed('string', 'views', [r['view'] for r in rows])
            + listed('string', 'worlds', [r['world'] for r in rows]) + listed('string', 'mods', [' '.join(r['mods']) for r in rows]))
    parts = [('server', listed('string', 'sounds', sounds[i:i + 100]) + SOUNDS, '[tf1w] sounds checked', 10) for i in range(0, len(sounds), 100)]
    parts += [('client', CLIENT.replace('LIMIT', f'{a.seconds + 2:.1f}'), None, 0),
              ('server', data + SERVER.replace('LIMIT', f'{a.seconds:.1f}'), '[tf1w] done', a.seconds + 12)]
    print(len(rows), 'weapons,', len(sounds), 'sounds')
    with tempfile.TemporaryDirectory() as folder:
        for number, (side, code, until, seconds) in enumerate(parts):
            if a.print:
                print(f'// {side}\n{code}')
                continue
            file = Path(folder, f'{number}.nut')
            file.write_text(code, 'utf-8', newline='\n')
            command = [sys.executable, str(a.rut / 'app/scripts/universal_worker.py'), 'runtime-diagnostics', 'script', '--game-root', str(a.game), '--side', side,
                       '--file', str(file), '--mode', 'plain', '--holder', a.holder]
            if until: command += ['--until', until, '--listen', str(seconds)]
            began = time.time()
            subprocess.run(command)
            print(f'{side} part {number + 1} of {len(parts)}: {time.time() - began:.1f} s', flush=True)


main()
