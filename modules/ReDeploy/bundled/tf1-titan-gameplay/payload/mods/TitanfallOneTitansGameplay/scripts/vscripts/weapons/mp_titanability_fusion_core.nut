untyped

// The core of Titanfall 1: 1 ability that does something else for each chassis.
global function OnCoreCharge_Fusion_Core
global function OnCoreChargeEnd_Fusion_Core
global function OnAbilityStart_Fusion_Core

#if SERVER
const float BLAST_RADIUS = 512.0
const int BLAST_MAGNITUDE = 2500
const int BLAST_FLAGS = 3 // force only, on players too
const vector BLAST_OFFSET = <0, 0, 32>
const float SHAKE_AMPLITUDE = 16.0
const float SHAKE_FREQUENCY = 5.0
const float SHAKE_DURATION = 2.0
const float SHAKE_RADIUS = 1500.0
const float DAMAGE_BONUS = 0.4 // the damage core makes 1.4 times the damage
const float DASH_DELAY_SCALE = 0.05
const float DASH_POWER_SCALE = 16.0
const string DASH_SETTINGS = "_dash_core" // the NPC type with this at the end of its name dodges as with the core
#endif

bool function OnCoreCharge_Fusion_Core( entity weapon )
{
	return OnAbilityCharge_TitanCore( weapon )
}

void function OnCoreChargeEnd_Fusion_Core( entity weapon )
{
#if SERVER
	OnAbilityChargeEnd_TitanCore( weapon )
#endif
}

var function OnAbilityStart_Fusion_Core( entity weapon, WeaponPrimaryAttackParams attackParams )
{
	entity titan = weapon.GetWeaponOwner()
	if ( !titan.IsTitan() )
		return 0

	OnAbilityStart_TitanCore( weapon )
#if SERVER
	thread FusionCore( weapon, titan, titan.GetTitanSoul() )
#endif
	return 1
}

#if SERVER
void function FusionCore( entity weapon, entity titan, entity soul )
{
	if ( !IsAlive( titan ) || !IsValid( soul ) )
		return

	weapon.EndSignal( "OnDestroy" )
	titan.EndSignal( "OnDestroy" )
	titan.EndSignal( "OnDeath" )
	titan.EndSignal( "TitanEjectionStarted" )
	titan.EndSignal( "DisembarkingTitan" )
	soul.EndSignal( "OnDestroy" )
	soul.EndSignal( "OnTitanDeath" )
	soul.EndSignal( "Doomed" )

	CreatePhysExplosion( titan.GetOrigin() + BLAST_OFFSET, BLAST_RADIUS, BLAST_MAGNITUDE, BLAST_FLAGS )
	CreateShake( titan.GetOrigin(), SHAKE_AMPLITUDE, SHAKE_FREQUENCY, SHAKE_DURATION, SHAKE_RADIUS )
	soul.nextRegenTime = Time() // the shield starts to charge right away

	string character = ResourceTF2Titan_CharacterName( ResourceTF2Titan_SettingsOf( titan ) )
	int passive = ePassives.PAS_FUSION_CORE
	int bonus = -1
	bool dash = false
	switch ( character )
	{
		case "tf1_atlas":
			bonus = StatusEffect_AddEndless( soul, eStatusEffect.titan_damage_amp, DAMAGE_BONUS )
			break

		case "tf1_ogre":
			passive = ePassives.PAS_SHIELD_BOOST
			soul.SetShieldHealth( soul.GetShieldHealthMax() )
			break

		case "tf1_stryder":
			dash = true
			StartDash( titan )
			break
	}

	GivePassive( soul, passive )

	OnThreadEnd(
		function() : ( weapon, titan, soul, passive, bonus, dash )
		{
			if ( IsValid( soul ) )
			{
				TakePassive( soul, passive )
				if ( bonus != -1 )
					StatusEffect_Stop( soul, bonus )
			}

			if ( dash && IsAlive( titan ) )
				EndDash( titan )

			if ( IsValid( weapon ) )
				OnAbilityEnd_TitanCore( weapon )
		}
	)

	wait weapon.GetWeaponSettingFloat( eWeaponVar.charge_cooldown_delay )
}

void function StartDash( entity titan )
{
	if ( titan.IsPlayer() )
	{
		titan.SetDodgePowerDelayScale( DASH_DELAY_SCALE )
		titan.SetPowerRegenRateScale( DASH_POWER_SCALE )
		return
	}

	string settings = GetSpawnAISettings( titan )
	if ( settings != "" )
		titan.SetAISettings( settings + DASH_SETTINGS )
}

void function EndDash( entity titan )
{
	if ( titan.IsPlayer() )
	{
		titan.SetDodgePowerDelayScale( 1.0 )
		titan.SetPowerRegenRateScale( 1.0 )
		return
	}

	string settings = GetSpawnAISettings( titan )
	if ( settings != "" )
		titan.SetAISettings( settings )
}
#endif
