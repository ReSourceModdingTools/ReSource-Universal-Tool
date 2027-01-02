// The ability that calls a Titan to the place a player aims at, for a game without it.
global function ShTitanfallAbility_Init
global function OnWeaponPrimaryAttack_call_for_titan
global function OnWeaponActivate_titanfall
global function OnWeaponDeactivate_titanfall

const string ABILITY = "mp_ability_titanfall"
const string PROMPT = "CALL IN TITAN"
const float THROW_SPEED = 1800.0
const float THROW_TIME = 2.25
const float PITCH_UP = -20.0
const float PITCH_DOWN = 75.0
const float NEAREST = 72.0

struct TitanPlace
{
	vector origin
	vector angles
	bool allowed = true
	bool shown = true
}

void function ShTitanfallAbility_Init()
{
	PrecacheWeapon( $"mp_ability_titanfall" )
	#if CLIENT
		RegisterSignal( "ResourceTitanPlacementEnds" )
		StatusEffect_RegisterEnabledCallback( eStatusEffect.placing_titan, PlacementStarts )
		StatusEffect_RegisterDisabledCallback( eStatusEffect.placing_titan, PlacementEnds )
	#endif
	printt( "[Titan] The call ability is ready:", ABILITY )
}

// A throw along the view, steadied near the level so that the place does not jump about.
TitanPlace function PlaceInView( entity player )
{
	TitanPlace place
	vector eyes = player.EyeAngles()
	float part = GraphCapped( eyes.x, PITCH_UP, PITCH_DOWN, 0.0, 1.0 )
	part = part < 0.5 ? Tween_QuadEaseOut( part * 2.0 ) * 0.35 : 0.35 + Tween_QuadEaseIn( part * 2.0 - 1.0 ) * 0.65
	vector direction = AnglesToForward( < GraphCapped( part, 0.0, 1.0, PITCH_UP, PITCH_DOWN ), eyes.y, eyes.z > )
	place.angles = ClampAngles( VectorToAngles( FlattenVector( player.GetViewVector() ) ) + < 0, 180, 0 > )

	GravityLandData landing = GetGravityLandData( player.EyePosition(), < 0, 0, 0 >, direction * THROW_SPEED, THROW_TIME, false )
	place.origin = landing.traceResults.endPos
	if ( !IsValid( landing.traceResults.hitEnt ) )
	{
		place.origin = landing.points.top()
		place.allowed = false
	}
	if ( DistanceSqr( player.GetOrigin(), place.origin ) < NEAREST * NEAREST )
	{
		place.allowed = false
		place.shown = false
	}
	if ( place.allowed )
		place.allowed = VerifyAirdropPoint( place.origin, place.angles.y, true, player )
	return place
}

var function OnWeaponPrimaryAttack_call_for_titan( entity weapon, WeaponPrimaryAttackParams attackParams )
{
	entity player = weapon.GetWeaponOwner()
	if ( !IsValid( player ) || !player.IsPlayer() || player.IsPhaseShifted() )
		return 0

	TitanPlace place = PlaceInView( player )
	if ( !place.allowed )
		return 0

	#if SERVER
		thread ResourceTF2TitanCall_AtPoint( player, place.origin, place.angles )
		PlayerUsedOffhand( player, weapon, true, null, { pos = place.origin } )
	#else
		PlayerUsedOffhand( player, weapon )
	#endif
	return weapon.GetAmmoPerShot()
}

void function OnWeaponActivate_titanfall( entity weapon )
{
	#if SERVER
		StatusEffect_AddEndless( weapon.GetWeaponOwner(), eStatusEffect.placing_titan, 1.0 )
	#endif
}

void function OnWeaponDeactivate_titanfall( entity weapon )
{
	#if SERVER
		StatusEffect_StopAllOfType( weapon.GetWeaponOwner(), eStatusEffect.placing_titan )
	#endif
}

#if CLIENT
void function PlacementStarts( entity player, int statusEffect, bool actuallyChanged )
{
	if ( player == GetLocalViewPlayer() )
		thread ShowPlace( player )
}

void function PlacementEnds( entity player, int statusEffect, bool actuallyChanged )
{
	if ( player == GetLocalViewPlayer() )
		player.Signal( "ResourceTitanPlacementEnds" )
}

// The Titan of the player, as a picture of where it will land.
void function ShowPlace( entity player )
{
	player.Signal( "ResourceTitanPlacementEnds" )
	player.EndSignal( "ResourceTitanPlacementEnds" )
	player.EndSignal( "OnDestroy" )

	asset model = GetGlobalSettingsAsset( ResourceTF2Titan_Chosen( player ), "bodyModel" )
	entity picture = CreateClientSidePropDynamic( < 0, 0, 0 >, < 0, 0, 0 >, model )
	OnThreadEnd( function() : ( picture )
	{
		if ( IsValid( picture ) )
			picture.Destroy()
		HidePlayerHint( PROMPT )
	} )

	picture.kv.rendermode = 3
	picture.kv.renderamt = 255
	picture.kv.rendercolor = "255 255 255 255"
	picture.EnableRenderAlways()
	picture.Anim_Play( "at_MP_embark_idle" )
	AddPlayerHint( 3.0, 0.25, $"", PROMPT )

	while ( true )
	{
		TitanPlace place = PlaceInView( player )
		picture.SetOrigin( place.origin )
		picture.SetAngles( place.angles )
		if ( place.allowed )
			DeployableModelHighlight( picture )
		else
			DeployableModelInvalidHighlight( picture )
		if ( place.shown )
			picture.Show()
		else
			picture.Hide()
		WaitFrame()
	}
}
#endif
