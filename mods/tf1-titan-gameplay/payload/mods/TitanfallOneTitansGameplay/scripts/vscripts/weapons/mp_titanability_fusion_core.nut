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

	ResourceTF1TitanCore core = CoreOf( titan )
	int bonus = -1
	if ( core.damageBonus > 0 )
		bonus = StatusEffect_AddEndless( soul, eStatusEffect.titan_damage_amp, core.damageBonus )
	if ( core.fillShield )
		soul.SetShieldHealth( soul.GetShieldHealthMax() )
	bool dash = core.dashDelayScale != 1.0 || core.dashPowerScale != 1.0
	if ( dash )
		StartDash( titan, core )

	ResourceTF2Titan_GivePassive( soul, core.passive )

	OnThreadEnd(
		function() : ( weapon, titan, soul, core, bonus, dash )
		{
			if ( IsValid( soul ) )
			{
				ResourceTF2Titan_TakePassive( soul, core.passive )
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

// The core of a Titan that no row names only has the blast and the effects of the core.
ResourceTF1TitanCore function CoreOf( entity titan )
{
	string character = ResourceTF2Titan_CharacterName( ResourceTF2Titan_SettingsOf( titan ) )
	foreach ( ResourceTF1TitanCore row in ResourceTF1TitanCores() )
	{
		if ( row.titanClass == character )
			return row
	}

	ResourceTF1TitanCore none
	none.passive = "pas_fusion_core"
	return none
}

void function StartDash( entity titan, ResourceTF1TitanCore core )
{
	if ( titan.IsPlayer() )
	{
		titan.SetDodgePowerDelayScale( core.dashDelayScale )
		titan.SetPowerRegenRateScale( core.dashPowerScale )
		return
	}

	if ( core.npcType != "" )
		titan.SetAISettings( core.npcType )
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
