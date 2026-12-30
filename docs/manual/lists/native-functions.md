# Native functions

[Back to the contents](../README.md)

The functions that the game itself gives to scripts: 3255 rows. The ones you need most are explained in [Script functions](../script-functions.md).

- On: what the function is called on. "global" is called by its name alone, for example `Time()`. The others are called on an entity, for example `player.GetOrigin()`.
- VM: where the function was found in the game file. "not checked" means that the function exists, but this list does not know where it may run or what it is called on.
- Parameters are shown the way the game's own registration names them. Some have only a type and no name.

## A

| Function | On | Gives back | VM |
|---|---|---|---|
| `AbortMatchSearchesForPlayer( string, entity )` | global | void | SERVER |
| `ActivateOffhandWeaponByIndex( int offhandIndex )` | global | void | not checked |
| `AddBulletToSphere()` | vortex sphere | void | SERVER |
| `AddCommandForMenuToPassThrough( var, string )` | not checked | void | not checked |
| `AddDamageIndicator( vector, float )` | global | void | not checked |
| `AddDoorFlags( int )` | not checked | void | not checked |
| `AddGrenadeIndicator( entity, float, float, bool )` | global | void | not checked |
| `AddMod( string )` | weapon | void | CLIENT, SERVER |
| `AddPINTelemetryEvent( string eventName, table headerKeyValuePairs, table bodyKeyValuePairs )` | not checked | var | not checked |
| `AddPlayerHint( float, float, asset, string, [param1, param2, param3...] )` | global | void | not checked |
| `AddProjectileToSphere()` | vortex sphere | void | SERVER |
| `AddSharedEnergy( int )` | player or NPC | void | CLIENT, SERVER |
| `AddTether( vector )` | player or NPC | int | SERVER |
| `AddTitanSoulSpawnFlag( int )` | Titan soul | void | SERVER |
| `AddToAllRealms()` | not checked | void | not checked |
| `AddToFireteam( entity, int )` | NPC | void | SERVER |
| `AddToOtherEntitysRealms( entity otherEntity )` | any entity | var | CLIENT, SERVER |
| `AddToPlayerGameStat( int, int )` | player | void | SERVER |
| `AddToRealm( int realmIndex )` | not checked | void | not checked |
| `AddToScriptManagedEntArray( int, entity )` | not checked | void | not checked |
| `AddToTitanHudDamageHistory( int, float )` | Titan_Cockpit | void | not checked |
| `AddUsableValue( int )` | not checked | void | not checked |
| `AddXP( int, int )` | player | void | SERVER |
| `AI_CreateDangerousArea( entity lifetimeEnt, entity weaponOrProjectile, float radius, int safeTeam, bool affectsNormalArmor, bool affectsHeavyArmor )` | global | var | SERVER |
| `AI_CreateDangerousArea_DamageDef( int damageDef, entity lifetimeEnt, int safeTeam, bool affectsNormalArmor, bool affectsHeavyArmor )` | global | void | SERVER |
| `AI_CreateDangerousArea_Static( entity lifetimeEnt, entity weaponOrProjectile, float radius, int safeTeam, bool affectsNormalArmor, bool affectsHeavyArmor, vector staticOrigin )` | global | var | SERVER |
| `AimTurret( float, float )` | Turret | void | SERVER |
| `AINExists()` | not checked | bool | not checked |
| `AINFileIsUpToDate()` | not checked | bool | not checked |
| `AISetting_BaseHealth()` | NPC | int | SERVER |
| `AISetting_GetDefaultWeapon()` | NPC | string | SERVER |
| `AISetting_GetGrenadeWeapon()` | NPC | string | SERVER |
| `AISetting_LeechAnimSet()` | NPC | string | CLIENT, SERVER |
| `AISetting_LeechAnimTag()` | NPC | string | CLIENT, SERVER |
| `AISetting_LeechDataKnifeTag()` | NPC | string | CLIENT, SERVER |
| `AISetting_MaxFlyingSpeed()` | NPC | float | CLIENT, SERVER |
| `AISetting_MeleeChargeSet()` | NPC | string | CLIENT, SERVER |
| `AISetting_OnLeechFunc()` | NPC | var | SERVER |
| `AISetting_ShootableByFriendlyPlayer()` | NPC | bool | SERVER |
| `AISetting_SummonDrone()` | NPC | string | SERVER |
| `AllowMantle()` | any entity | void | SERVER |
| `AllowNPCGroundEnt( bool )` | script mover | void | SERVER |
| `AllowUse( bool )` | weapon | void | CLIENT, SERVER |
| `AllowZiplines()` | any entity | void | SERVER |
| `AmIPartyLeader()` | not checked | bool | not checked |
| `AmmoPool_GetCapacity()` | player | int | CLIENT, SERVER |
| `AmmoPool_GetCount( int )` | player | int | CLIENT, SERVER |
| `AmmoPool_SetCapacity( int )` | player | void | SERVER |
| `AmmoPool_SetCount( int, int )` | player | void | SERVER |
| `AngleNormalize( float )` | not checked | float | not checked |
| `Anim_AdvanceCycleEveryFrame( bool )` | NPC | void | SERVER |
| `Anim_ChangePlaybackRate( float )` | entity with a model | void | CLIENT, SERVER |
| `Anim_DisableAnimDelta()` | entity with a model | void | SERVER |
| `Anim_DisableSequenceTransition()` | entity with a model | void | SERVER |
| `Anim_DisableSequenceTransitioner()` | entity with a model | void | CLIENT |
| `Anim_DisableUpdatePosition()` | entity with a model | void | SERVER |
| `Anim_EnableCollision()` | entity with a model | void | SERVER |
| `Anim_EnableFadeOut()` | entity with a model | void | SERVER |
| `Anim_EnablePlanting()` | entity with a model | void | SERVER |
| `Anim_EnablePrediction()` | entity with a model | void | CLIENT, SERVER |
| `Anim_EnableSequenceTransitioner()` | entity with a model | void | CLIENT |
| `Anim_EnableUseAnimatedRefAttachmentInsteadOfRootMotion()` | entity with a model | void | CLIENT, SERVER |
| `Anim_GetActivity()` | entity with a model | int | SERVER |
| `Anim_GetAttachmentAtTime( string animName, string attachName, float time )` | entity with a model | var | CLIENT, SERVER |
| `Anim_GetPlaybackRate()` | entity with a model | float | CLIENT, SERVER |
| `Anim_GetRefLocalOffset( string )` | entity with a model | vector | SERVER |
| `Anim_GetStartForRefEntity( string animName, entity ent, string attachment )` | entity with a model | var | CLIENT, SERVER |
| `Anim_GetStartForRefEntity_Old( animName, referenceEntity, referenceAttachment )` | entity with a model | table | CLIENT, SERVER |
| `Anim_GetStartForRefPoint( string animName, vector origin, vector angles )` | entity with a model | var | CLIENT, SERVER |
| `Anim_GetStartForRefPoint_Old( animName, referencePosition, referenceAngles )` | entity with a model | table | CLIENT, SERVER |
| `Anim_GetStartTime()` | entity with a model | float | CLIENT, SERVER |
| `Anim_HasActivity( string )` | entity with a model | bool | CLIENT, SERVER |
| `Anim_HasSequence( string )` | entity with a model | bool | CLIENT, SERVER |
| `Anim_IgnoreParentRotation( bool )` | entity with a model | void | CLIENT, SERVER |
| `Anim_IsActive()` | entity with a model | bool | CLIENT, SERVER |
| `Anim_NonScriptedPlay( string )` | entity with a model | void | CLIENT, SERVER |
| `Anim_PauseAtEnd()` | entity with a model | void | SERVER |
| `Anim_Play( string )` | entity with a model | void | CLIENT, SERVER |
| `Anim_PlayGesture( string, float, float, float )` | player | void | SERVER |
| `Anim_PlayOnly( string )` | entity with a model | void | CLIENT, SERVER |
| `Anim_PlayWithRefPoint( string, vector, vector, float )` | entity with a model | void | CLIENT, SERVER |
| `Anim_ScriptedAddGestureActivity( string, bool )` | NPC | void | SERVER |
| `Anim_ScriptedAddGestureSequence( string, bool )` | NPC | void | SERVER |
| `Anim_ScriptedJump( vector )` | NPC | void | SERVER |
| `Anim_ScriptedPlay( string )` | NPC | void | SERVER |
| `Anim_ScriptedPlayActivityByName( string, bool, float )` | NPC | void | SERVER |
| `Anim_ScriptedPlayActivityByNameWithRefPoint( string, vector, vector, float )` | NPC | void | SERVER |
| `Anim_ScriptedPlayWithRefPoint( string, vector, vector, float )` | NPC | void | SERVER |
| `Anim_ScriptedRemoveAllGestures()` | NPC | void | SERVER |
| `Anim_ScriptedRemoveGestureActivity( string )` | NPC | void | SERVER |
| `Anim_SetInitialTime( float )` | entity with a model | void | CLIENT, SERVER |
| `Anim_SetPaused( bool )` | entity with a model | void | CLIENT |
| `Anim_SetPlaybackRate( float )` | entity with a model | void | CLIENT, SERVER |
| `Anim_SetSafePushMode( bool )` | entity with a model | void | SERVER |
| `Anim_SetStartTime( float )` | entity with a model | void | CLIENT, SERVER |
| `Anim_SetVelocityOnEnd()` | entity with a model | void | SERVER |
| `Anim_SnapForLocalPlayer()` | entity with a model | void | SERVER |
| `Anim_Stop()` | entity with a model | void | CLIENT, SERVER |
| `Anim_StopGesture( float )` | player | void | SERVER |
| `AnimPropDebugData()` | entity with a model | void | CLIENT |
| `AnimSyncScriptProp_Begin( entity parentEntity, float startCycle, float endCycle, string windowName )` | entity with a model | void | CLIENT, SERVER |
| `AnimSyncScriptProp_End( entity parentEntity )` | entity with a model | void | CLIENT, SERVER |
| `AnimViewEntity_Clear()` | player | void | SERVER |
| `AnimViewEntity_DrawPlayer()` | player | void | SERVER |
| `AnimViewEntity_EnableThirdPersonCameraVisibilityChecks()` | player | void | SERVER |
| `AnimViewEntity_SetEntity( entity )` | player | void | SERVER |
| `AnimViewEntity_SetLerpInTime( float )` | player | void | SERVER |
| `AnimViewEntity_SetLerpOutTime( float )` | player | void | SERVER |
| `AnimViewEntity_SetThirdPersonCameraAttachments( array < string > )` | player | var | SERVER |
| `AnimWindowDebugData()` | entity with a model | void | CLIENT |
| `ApplyMissileControlledDrift( float, float )` | missile | vector | CLIENT, SERVER |
| `AreSpectatorControlsActiveForLocalClientPlayer()` | global | bool | CLIENT |
| `AreWeMatchmaking()` | global | bool | not checked |
| `AssaultClearArrivalTolerance()` | NPC | void | SERVER |
| `AssaultGetArrivalTolerance()` | NPC | float | SERVER |
| `AssaultGetFightRadius()` | NPC | float | SERVER |
| `AssaultGetGoalHeight()` | NPC | float | SERVER |
| `AssaultGetGoalRadius()` | NPC | float | SERVER |
| `AssaultPoint( vector )` | NPC | void | SERVER |
| `AssaultPointClamped( vector )` | NPC | void | SERVER |
| `AssaultPointClampedExtents( vector, vector )` | NPC | void | SERVER |
| `AssaultPointToAnim( vector point, vector angles, string animName, bool doArrival, float tolerance )` | NPC | var | SERVER |
| `AssaultPointToAnimSetCallback( string )` | NPC | void | SERVER |
| `AssaultSetAngles( vector, bool )` | NPC | void | SERVER |
| `AssaultSetArrivalTolerance( float )` | NPC | void | SERVER |
| `AssaultSetFightRadius( float )` | NPC | void | SERVER |
| `AssaultSetFinalDestination( bool )` | NPC | void | SERVER |
| `AssaultSetGoalHeight( float )` | NPC | void | SERVER |
| `AssaultSetGoalRadius( float )` | NPC | void | SERVER |
| `AssertNoPlayerChildren( entity )` | global | void | SERVER |
| `AutoExposureSetExposureCompensationBias( float )` | not checked | void | not checked |
| `AutoExposureSetMaxExposureMultiplier( float )` | not checked | void | not checked |
| `AutoExposureSnap()` | not checked | void | not checked |
| `AutoSprintForcedValue()` | global | bool | UI |

## B

| Function | On | Gives back | VM |
|---|---|---|---|
| `BecomeRagdoll( vector, bool )` | entity with a model | bool | SERVER |
| `BeginPrivateMatchSearchForPlayer( entity )` | global | void | SERVER |
| `BlockMapEntityParseCreationOf( string className, string scriptName, string editorClass )` | global | void | SERVER |
| `BotButtonPress( int )` | player | void | SERVER |
| `BotButtonRelease( int )` | player | void | SERVER |
| `BotsSetSkydiveTargetPos( vector targetPos )` | global | void | SERVER |
| `BreakSphere( vector, float )` | not checked | void | not checked |
| `BuildingCubeMaps()` | not checked | bool | not checked |

## C

| Function | On | Gives back | VM |
|---|---|---|---|
| `CalcAnglesRelativeToAbsOriginAngles( vector, vector, vector )` | global | vector | SERVER, UI |
| `CalcAnglesRelativeToEntity( entity, vector )` | global | vector | SERVER, UI |
| `CalcOriginRelativeToAbsOriginAngles( vector, vector, vector )` | global | vector | SERVER, UI |
| `CalcOriginRelativeToEntity( entity, vector )` | global | vector | SERVER, UI |
| `CalcRelativeAngles( vector, vector )` | global | vector | SERVER, UI |
| `CalcRelativeVector( vector, vector )` | not checked | vector | not checked |
| `CalcWeaponDamage( entity, entity, entity, float, int )` | global | float | SERVER |
| `CameraAngles()` | player | vector | CLIENT, SERVER |
| `CameraPosition()` | player | vector | CLIENT, SERVER |
| `CanBeGroundExecuted()` | NPC | bool | CLIENT, SERVER |
| `CanBeMeleed()` | any entity | bool | CLIENT, SERVER |
| `CanBeMeleeExecuted()` | NPC | bool | CLIENT, SERVER |
| `CancelMatchmaking()` | global | void | not checked |
| `CanCloak()` | not checked | bool | not checked |
| `CanGetLocalPlayer()` | global | bool | CLIENT |
| `CanInviteToparty()` | not checked | int | not checked |
| `CanRunClientScript()` | not checked | bool | not checked |
| `CanSee( entity )` | NPC | bool | SERVER |
| `CanStand()` | player | bool | CLIENT, SERVER |
| `CanUseJetpack( vector )` | player | bool | CLIENT, SERVER |
| `CanUseSharedEnergy( int )` | player or NPC | bool | CLIENT, SERVER |
| `CenterPrintAll( string )` | not checked | void | not checked |
| `ChangeNPCPathsOnMove( bool )` | script mover | void | SERVER |
| `CheckForLOS()` | not checked | void | not checked |
| `CheckPassThroughDir( entity, vector, vector )` | not checked | bool | not checked |
| `CheckWeaponIsDisabled( entity )` | weapon | bool | CLIENT, SERVER |
| `Chroma_AddOverlay( int CHROMALOOP_anim, int CHROMAWAVE_alpha, table< float, vector > gradient, float duration, float animRate = 1.0 )` | not checked | var | not checked |
| `Chroma_AddPersistentOverlay( int CHROMALOOP_anim, int CHROMALOOP_alpha, int CHROMATRANS_transition, table< float, vector > gradient, float transitionTime, float animRate = 1.0, float alphaRate = 1.0 )` | not checked | var | not checked |
| `Chroma_RemovePersistentOverlay( int handle, int CHROMATRANS_transition, float transitionTime )` | not checked | var | not checked |
| `Chroma_SetBaseLayer( int CHROMALOOP_anim, int CHROMATRANS_transition, table< float, vector > gradient, float transitionTime, float animRate = 1.0 )` | not checked | var | not checked |
| `Chroma_SetPersistentOverlayAlpha( int handle, float alpha )` | not checked | var | not checked |
| `clamp( float, float, float )` | not checked | float | not checked |
| `ClearAllBulletsFromSphere()` | vortex sphere | void | SERVER |
| `ClearAllEnemyMemory()` | NPC | void | SERVER |
| `ClearAlternateThreatPositions()` | NPC | void | SERVER |
| `ClearAnimNearZ()` | player | void | SERVER |
| `ClearAnnouncementIsActive()` | not checked | void | not checked |
| `ClearAttackAnim()` | NPC | void | SERVER |
| `ClearBoneMerge()` | any entity | void | SERVER |
| `ClearBossPlayer()` | any entity | void | SERVER |
| `ClearDeathActivity()` | NPC | void | SERVER |
| `ClearEnemy()` | NPC | void | SERVER |
| `ClearEnemyMemory()` | NPC | void | SERVER |
| `ClearFacingEntity()` | BaseHelicopter | void | not checked |
| `ClearFirstDeployForAllWeapons()` | player or NPC | void | SERVER |
| `ClearForcedADS()` | weapon | void | CLIENT, SERVER |
| `ClearHitboxAttachedChildren()` | any entity | void | SERVER |
| `ClearHologram()` | NPC | void | SERVER |
| `ClearHotDropImpactTime()` | player | void | SERVER |
| `ClearIdleAnim()` | NPC | void | SERVER |
| `ClearInventoryIsOpen()` | player | void | SERVER |
| `ClearInvulnerable()` | not checked | void | not checked |
| `ClearLookStickDebounce()` | player | void | CLIENT |
| `ClearMeleeDisabled()` | player | void | CLIENT, SERVER |
| `ClearMenuCameraEntity()` | player | void | CLIENT |
| `ClearMissileTargetPosition()` | missile | void | CLIENT, SERVER |
| `ClearMoveAnim()` | NPC | void | SERVER |
| `ClearNPCPriorityOverride()` | player or NPC | void | SERVER |
| `ClearOffhand( int )` | player or NPC | void | CLIENT, SERVER |
| `ClearParent()` | any entity | void | CLIENT, SERVER |
| `ClearPlaylistVarOverrides()` | global | void | SERVER |
| `ClearPredictiveHideForPickup()` | not checked | void | not checked |
| `ClearPulsate()` | not checked | void | not checked |
| `ClearReplayDelay()` | player | void | SERVER |
| `ClearSpawnPoint()` | player | void | SERVER |
| `ClearStreamingRelativeEntity()` | global | void | CLIENT |
| `ClearTrackEntitySettings()` | player | void | SERVER |
| `ClearTraverse()` | player | void | SERVER |
| `ClearViewEntity()` | player | void | SERVER |
| `ClearWeaponCharm()` | weapon | void | CLIENT, SERVER |
| `ClearWorldOrigin()` | HUD element | void | UI |
| `ClientCockpitShake( float, float, float, vector )` | not checked | void | not checked |
| `ClientCommand( string )` | player | void | CLIENT |
| `ClientPakFile_RequestAsyncLoad( string rpakPath )` | not checked | int | not checked |
| `ClientPakFile_Unload( int pakId )` | not checked | int | not checked |
| `ClientScreenShake( float, float, float, vector )` | not checked | void | not checked |
| `ClipScreenPositionToBox( int x, int y, int left, int right, int top, int bottom )` | not checked | array< int > | not checked |
| `CloseDoor( entity activatorOrNull )` | not checked | void | not checked |
| `CloseMenu( var )` | not checked | void | not checked |
| `CockpitJolt( vector, float )` | player | void | CLIENT |
| `CockpitStartBoot()` | player | void | SERVER |
| `CockpitStartDisembark()` | player | void | SERVER |
| `CockpitStartEject()` | player | void | SERVER |
| `Code_Anim_Stop()` | entity with a model | void | SERVER |
| `Code_RespawnPlayer( entity )` | player | void | SERVER |
| `Code_SetPlayerSettings( string )` | player | void | SERVER |
| `Code_SetTeam( int )` | any entity | bool | SERVER |
| `Code_SetTeam( int )` | any entity | void | CLIENT |
| `ColorCorrection_AssignMonitor( int, int )` | not checked | bool | not checked |
| `ColorCorrection_LoadAsync( string )` | not checked | int | not checked |
| `ColorCorrection_PollAsync( int )` | not checked | bool | not checked |
| `ColorCorrection_Register( string )` | not checked | int | not checked |
| `ColorCorrection_RegisterPhaseShift( string )` | not checked | bool | not checked |
| `ColorCorrection_Release( int )` | not checked | void | not checked |
| `ColorCorrection_SetExclusive( int, bool )` | not checked | void | not checked |
| `ColorCorrection_SetWeight( int, float )` | not checked | void | not checked |
| `ColorCorrection_UnassignMonitor( int )` | not checked | bool | not checked |
| `ColorOverTime( r, g, b, a, duration, [interpolator] )` | not checked | void | not checked |
| `ColorPalette_GetColorFromID( int colorID )` | not checked | var | not checked |
| `CondenseText( string text, int maxWordLen, int maxTextLen )` | not checked | var | not checked |
| `ConnectOutput( string eventName, void functionref( entity self, entity activator, entity caller, var value ) )` | not checked | var | not checked |
| `Console_HasPermissionToPlayMultiplayer()` | global | bool | not checked |
| `Console_IsOnline()` | not checked | bool | not checked |
| `Console_IsSignedIn()` | not checked | bool | not checked |
| `Console_SkippedSignIn()` | not checked | bool | not checked |
| `ConsumableInventory_Add( int, int )` | player | void | SERVER |
| `ConsumableInventory_Get()` | player | var | CLIENT, SERVER |
| `ConsumableInventory_GetCount()` | player | int | CLIENT, SERVER |
| `ConsumableInventory_Remove( int, int )` | player | void | SERVER |
| `ConsumableInventory_Set( array< ConsumableInventoryItem > )` | player | var | SERVER |
| `ConsumeDoubleJump()` | player | void | SERVER |
| `ContainsHull( vector, vector, vector )` | BaseTrigger | bool | SERVER |
| `ContainsPoint( vector )` | not checked | bool | not checked |
| `ContextAction_ClearBeingRevived()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_ClearBusy()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_ClearFastball()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_ClearInVehicle()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_ClearReviving()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_IsActive()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsBeingRevived()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsBusy()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsFastball()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsInVehicle()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsLeeching()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsMeleeExecution()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsMeleeExecutionAttacker()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsMeleeExecutionTarget()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsRequisitionBattery()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsReviving()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsRodeo()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_IsZipline()` | player or NPC | bool | CLIENT, SERVER |
| `ContextAction_RequisitionBatteryEnd()` | player or NPC | void | SERVER |
| `ContextAction_RequisitionBatteryStart()` | player or NPC | void | SERVER |
| `ContextAction_SetBeingRevived()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_SetBusy()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_SetFastball()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_SetInVehicle()` | player or NPC | void | CLIENT, SERVER |
| `ContextAction_SetReviving()` | player or NPC | void | CLIENT, SERVER |
| `CopyHighlightState( entity ent )` | not checked | void | not checked |
| `CreateAnimatedPlayerDecoy( string )` | player | entity | SERVER |
| `CreateClientPointCamera( vector, vector, float )` | player | entity | CLIENT |
| `CreateClientSideAmbientGeneric( vector vecOrigin, string soundName, float radius )` | not checked | entity | not checked |
| `CreateClientSideDynamicLight( vector, vector, vector, float )` | not checked | entity | not checked |
| `CreateClientsideGib( asset modelName, vector origin, vector angles, vector forceDir, vector velAngles, float duration, float cullFarDist, float cullRadius )` | global | void | CLIENT |
| `CreateClientsideGibWithBodyGroupGibs( asset modelName, vector origin, vector angles, vector forceDir, vector velAngles, float duration, float cullFarDist, float cullRadius )` | global | void | CLIENT |
| `CreateClientSidePointCamera( vector, vector, float )` | global | entity | CLIENT |
| `CreateClientSidePropDynamic( vector vecOrigin, vector vecAngles, asset model )` | not checked | entity | not checked |
| `CreateClientsideScriptMover( asset modelName, vector pos, vector angles )` | global | entity | not checked |
| `CreateClientsideVGuiScreen( string, int, vector, vector, float, float )` | not checked | entity | not checked |
| `CreateKeyBindingPanel( var parentPanel, string name, asset resFile )` | not checked | var | not checked |
| `CreateMenu( string name, asset resFile )` | not checked | var | not checked |
| `CreateMimicPlayerDecoy( float yawOffset )` | player | entity | SERVER |
| `CreateNPCSquad( string )` | global | void | SERVER |
| `CreatePINTelemetryHeader( int versionMajor, int versionMinor, table keyValuePairs )` | not checked | var | not checked |
| `CreatePlayAnimationEntityBlocker( entity, bool )` | global | void | SERVER |
| `CreatePlayerDecoy( asset settingsName, asset modelName, int reserve, int camo, float stickPercentToRun, bool hasMovement )` | player | entity | SERVER |
| `CreatePlayerPOI( int waypointType, int poiType, vector pos, entity ent, int teamNum, int priority, entity realmsEntity )` | global | void | SERVER |
| `CreatePlayerPOIAndReturnEntity( int waypointType, int poiType, vector pos, entity ent, int teamNum, int priority, entity realmsEntity )` | global | entity | SERVER |
| `CreatePlayerTasklist()` | global | entity | SERVER |
| `CreatePlayerWaypoint( int waypointType )` | global | entity | SERVER |
| `CreateProp( string, vector, string, int )` | global | entity | SERVER |
| `CreateRope( vector start, vector end, float length = 0, entity startEnt = null, entity endEnt = null, int startAttachment = 0, int endAttachment = 0, int width = 2, string material = "", int segmentCount = 0 )` | global | var | SERVER |
| `CreateScriptManagedEntArray()` | not checked | int | not checked |
| `CreateTableFromModelKeyValues( var )` | any entity | table | CLIENT, SERVER |
| `CreateTargetedPlayerDecoy( vector targetPos, asset settingsName, asset modelName, int reserve, int camo )` | player | entity | SERVER |
| `CreateVideoOptionsPanel( var parentPanel, string name, asset resFile )` | not checked | var | not checked |
| `CreateVisGroup()` | not checked | int | not checked |
| `CreateWeaponEntityByName( string, vector, vector )` | global | entity | SERVER |
| `CreateWeaponEntityByNameConstrained( string, vector, vector )` | global | entity | SERVER |
| `CreateWeaponEntityByNameWithPhysics( string, vector, vector )` | global | entity | SERVER |
| `Crosshair_GetState()` | global | int | CLIENT |
| `Crosshair_SetState( int )` | global | void | CLIENT |
| `CustomActivityAttachModel( string, string )` | weapon | void | CLIENT, SERVER |
| `CustomActivityClearAttachedModel()` | weapon | void | CLIENT, SERVER |

## D

| Function | On | Gives back | VM |
|---|---|---|---|
| `DamageAliveOnly( bool )` | projectile | void | CLIENT, SERVER |
| `DamageDef_GetCount()` | global | int | CLIENT, SERVER |
| `DamageDef_GetDeathProtection( int )` | global | bool | CLIENT, SERVER |
| `DamageDef_GetName( int )` | global | string | CLIENT, SERVER |
| `DamageDef_GetObituary( int )` | global | string | CLIENT, SERVER |
| `DamageInfo_AddCustomDamageType( var, int )` | global | void | SERVER |
| `DamageInfo_AddDamageFlags( var, int )` | global | void | SERVER |
| `DamageInfo_FlagTypicalCase( var )` | global | void | CLIENT, SERVER |
| `DamageInfo_GetAttacker( var )` | global | entity | CLIENT, SERVER |
| `DamageInfo_GetCustomDamageType( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetDamage( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetDamageCriticalHitScale( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetDamageFlags( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetDamageForce( var )` | global | vector | CLIENT, SERVER |
| `DamageInfo_GetDamageForceDirection( var )` | global | vector | CLIENT, SERVER |
| `DamageInfo_GetDamagePosition( var )` | global | vector | CLIENT, SERVER |
| `DamageInfo_GetDamageShieldScale( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetDamageSourceIdentifier( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetDamageType( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetDamageWeaponName( var )` | global | string ornull | CLIENT, SERVER |
| `DamageInfo_GetDeathPackage( var )` | global | string | CLIENT, SERVER |
| `DamageInfo_GetDistFromAttackOrigin( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetDistFromExplosionCenter( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetForceKill( var )` | global | bool | CLIENT, SERVER |
| `DamageInfo_GetHitBox( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetHitGroup( var )` | global | int | CLIENT, SERVER |
| `DamageInfo_GetInflictor( var )` | global | entity | CLIENT, SERVER |
| `DamageInfo_GetViewPunchMultiplier( var )` | global | float | CLIENT, SERVER |
| `DamageInfo_GetWeapon( var )` | global | entity | CLIENT, SERVER |
| `DamageInfo_HasDamageFlags( var, int )` | global | bool | CLIENT, SERVER |
| `DamageInfo_IsRagdollAllowed( var )` | global | bool | CLIENT, SERVER |
| `DamageInfo_Print( var, string )` | global | void | CLIENT, SERVER |
| `DamageInfo_RemoveCustomDamageType( var, int )` | global | void | SERVER |
| `DamageInfo_SetCustomDamageType( var, int )` | global | void | SERVER |
| `DamageInfo_SetDamage( var, float )` | global | void | SERVER |
| `DamageInfo_SetDamageForce( var, vector )` | global | void | SERVER |
| `DamageInfo_SetDamageForce2( var, float, vector )` | global | void | SERVER |
| `DamageInfo_SetDamageForceDirection( var, vector )` | global | void | SERVER |
| `DamageInfo_SetDamageForceMagnitude( var, float )` | global | void | SERVER |
| `DamageInfo_SetDamageSourceIdentifier( var, int )` | global | void | SERVER |
| `DamageInfo_SetDeathPackage( var, string )` | global | void | SERVER |
| `DamageInfo_SetDidDamage( var, int )` | global | void | CLIENT, SERVER |
| `DamageInfo_SetFlinchDirection( var, int )` | global | void | SERVER |
| `DamageInfo_SetForceKill( var, bool )` | global | void | SERVER |
| `DamageInfo_ShouldRecordStatsForWeapon( var )` | global | bool | CLIENT, SERVER |
| `DeathField_GetRadiusForNow()` | not checked | float | not checked |
| `DeathField_GetRadiusForTime( float time )` | not checked | float | not checked |
| `DeathField_IsActive()` | not checked | bool | not checked |
| `DeathField_PointDistanceFromFrontier( vector point )` | not checked | float | not checked |
| `DeathHintsSettingIsEnabled()` | not checked | bool | not checked |
| `DebugDrawBox( vector, vector, vector, int, int, int, int, float )` | not checked | void | not checked |
| `DebugDrawLine( vector, vector, int, int, int, bool, float )` | not checked | void | not checked |
| `DebugDrawText( vector, string, bool, float )` | not checked | void | not checked |
| `DebugScreenText( float posX, float posY, string text )` | not checked | void | not checked |
| `DebugVictimClientDamageFeedbackIsEnabled()` | global | bool | CLIENT |
| `Decoy_Die()` | not checked | void | not checked |
| `Decoy_Dissolve()` | not checked | void | not checked |
| `DeferredTraceHull( vector startPos, vector endPos, vector mins, vector maxs, var ignoreEnt = null, int traceMask = 0, int collisionGroup = 0 )` | global | var | CLIENT |
| `DeferredTraceLine( vector startPos, vector endPos, var ignoreEnt = null, int traceMask = 0, int collisionGroup = 0 )` | global | var | CLIENT |
| `DeferredTraceLineHighDetail( vector startPos, vector endPos, var ignoreEnt = null, int traceMask = 0, int collisionGroup = 0 )` | global | var | CLIENT |
| `DeferredTraceLineSimple( vector startPos, vector endPos, var ignoreEnt = null )` | global | var | CLIENT |
| `DelayEnableWeaponWithSlowDeploy( float )` | player | void | CLIENT, SERVER |
| `Deploy()` | weapon | bool | CLIENT, SERVER |
| `DeployInstant()` | weapon | bool | CLIENT, SERVER |
| `DeployWeapon()` | player | void | CLIENT, SERVER |
| `DequeueMonitorSnapshot()` | not checked | void | not checked |
| `DeregisterButtonPressedCallback( buttonID, callback )` | global | void | not checked |
| `DeregisterButtonReleasedCallback( buttonID, callback )` | global | void | not checked |
| `DeregisterConCommandTriggeredCallback( commandName, callback )` | not checked | void | not checked |
| `DeregisterStickMovedCallback( axisID, callback )` | global | void | not checked |
| `Despawn()` | player | void | SERVER |
| `Destroy()` | HUD element | void | UI |
| `Destroy()` | any entity | void | CLIENT, SERVER |
| `DestroyPlayAnimationEntityBlocker( entity )` | global | void | SERVER |
| `Dev_CommandLineAddParm( string, string )` | not checked | void | not checked |
| `Dev_CommandLineHasParm( string )` | not checked | bool | not checked |
| `Dev_DamageDef_GetSettingByKeyField( int, string )` | global | var | CLIENT, SERVER |
| `Dev_GetAISettingAssetByKeyField( string )` | NPC | asset | SERVER |
| `Dev_GetAISettingAssetByKeyField_Global( string, string )` | not checked | asset | not checked |
| `Dev_GetAISettingByKeyField( string )` | NPC | var | SERVER |
| `Dev_GetAISettingByKeyField_Global( string, string )` | not checked | var | not checked |
| `DevP4Add( string )` | not checked | void | not checked |
| `DevP4Checkout( string )` | not checked | void | not checked |
| `DevTextBufferClear()` | not checked | void | not checked |
| `DevTextBufferDumpToFile( string )` | not checked | bool | not checked |
| `DevTextBufferWrite( string )` | not checked | void | not checked |
| `Die( entity attacker = null, entity inflictor = null, table additionalParams = null )` | not checked | var | not checked |
| `Disable()` | not checked | void | not checked |
| `DisableAllIDLightsFriendly()` | player | void | SERVER |
| `DisableArrivalOnce( bool )` | NPC | void | SERVER |
| `DisableAttackableByAI()` | any entity | void | SERVER |
| `DisableAutoReloadNoAmmo()` | player | void | SERVER |
| `DisableAutoText()` | not checked | void | not checked |
| `DisableBackgroundMovie()` | not checked | void | not checked |
| `DisableBehavior( string )` | NPC | void | SERVER |
| `DisableDoomed()` | not checked | void | not checked |
| `DisableDraw()` | not checked | void | not checked |
| `DisableGrappleAttachment()` | any entity | void | SERVER |
| `DisableHealthChangedCallback()` | any entity | void | CLIENT |
| `DisableHibernation()` | not checked | void | not checked |
| `DisableIdLights()` | not checked | void | not checked |
| `DisableLocalGrav()` | NPC | void | SERVER |
| `DisableLookDistOverride()` | NPC | void | SERVER |
| `DisableMantle()` | player | void | SERVER |
| `DisableMaxEnemyDistHeavyArmorOverride()` | NPC | void | SERVER |
| `DisableMaxEnemyDistOverride()` | NPC | void | SERVER |
| `DisableNPCFlag( int )` | NPC | void | SERVER |
| `DisableNPCMoveFlag( int )` | NPC | void | SERVER |
| `DisablePhaseShiftFlags()` | player or NPC | void | CLIENT, SERVER |
| `DisablePhysics()` | any entity | void | SERVER |
| `DisablePrediction()` | player | void | SERVER |
| `DisableRenderAlways()` | not checked | void | not checked |
| `DisableRenderWithViewModels()` | any entity | void | CLIENT |
| `DisableRenderWithViewModelsNoZoom()` | any entity | void | CLIENT |
| `DisableSlowMo()` | player | void | CLIENT, SERVER |
| `DisableSquadHalting()` | NPC | void | SERVER |
| `DisableTitanStepDamage()` | player or NPC | void | SERVER |
| `DisableTurret()` | not checked | void | not checked |
| `DisableVelocityShakeAlwaysOn()` | player | void | SERVER |
| `DisableVortexBlockLOS()` | vortex sphere | void | SERVER |
| `DisableWeapon()` | player | void | CLIENT, SERVER |
| `DisableWeaponViewModel()` | player | void | CLIENT, SERVER |
| `DisableWeaponWithSlowHolster()` | player | void | CLIENT, SERVER |
| `DisableWorldSpacePlayerEyeAngles()` | player | void | SERVER |
| `DisallowZiplines()` | any entity | void | SERVER |
| `DisconnectOutput( string eventName, void functionref( entity self, entity activator, entity caller, var value ) )` | not checked | var | not checked |
| `DispatchImpactEffects( entity, vector, vector, vector, int, int, int, int, entity, int )` | not checked | void | not checked |
| `DispatchSpawn( entity )` | not checked | bool | not checked |
| `Dissolve( int, vector, int )` | not checked | void | not checked |
| `DoBodyGroupChangeScriptCallback( bool, int )` | not checked | void | not checked |
| `DoDeathCallback( bool )` | not checked | void | not checked |
| `DoDryfire()` | weapon | void | CLIENT, SERVER |
| `DoEntFire( string, string, string, float, entity, entity )` | not checked | void | not checked |
| `DoesAliasExist( string )` | not checked | bool | not checked |
| `DoesCurrentCommunitySupportInvites()` | not checked | bool | not checked |
| `DoesShareRealms( entity otherEntity )` | not checked | var | not checked |
| `DoesUserHaveTwitchPrimeReward( string )` | player | bool | CLIENT, SERVER |
| `DoF_LerpFarDepth( float, float, float )` | not checked | void | not checked |
| `DoF_LerpFarDepthToDefault( float )` | not checked | void | not checked |
| `DoF_LerpNearDepth( float, float, float )` | not checked | void | not checked |
| `DoF_LerpNearDepthToDefault( float )` | not checked | void | not checked |
| `DoF_SetFarDepth( float, float )` | not checked | void | not checked |
| `DoF_SetFarDepthToDefault()` | not checked | void | not checked |
| `DoF_SetNearDepth( float, float )` | not checked | void | not checked |
| `DoF_SetNearDepthToDefault()` | not checked | void | not checked |
| `DoFSetDilateInfocus( bool )` | not checked | void | not checked |
| `DoInviteToBeFriend( string )` | not checked | bool | not checked |
| `DoInviteToParty( array< string > to_be_invited )` | not checked | bool | not checked |
| `DoMeleeHitConfirmation( float )` | weapon | void | CLIENT, SERVER |
| `DoModelChangeScriptCallback( bool )` | entity with a model | void | CLIENT |
| `DoNotCreateFXOnRestore()` | not checked | void | not checked |
| `DontIncludeParentBbox()` | any entity | void | CLIENT, SERVER |
| `DoRodeoAttack( bool )` | NPC | void | SERVER |
| `DoTraceCoordCheck( bool )` | global | void | CLIENT, SERVER |
| `DropWeapon( entity )` | player or NPC | void | SERVER |
| `DumpParentingState()` | any entity | void | SERVER |
| `Durango_CanInviteFriends()` | not checked | bool | not checked |
| `Durango_GetErrorString()` | not checked | string | not checked |
| `Durango_GetGameDisplayName()` | not checked | string | not checked |
| `Durango_GetXUID()` | global | string | not checked |
| `Durango_GoToSplashScreen()` | not checked | void | not checked |
| `Durango_InErrorScreen()` | not checked | bool | not checked |
| `Durango_IsDurango()` | not checked | bool | not checked |
| `Durango_IsGuest()` | not checked | bool | not checked |
| `Durango_IsJoinable()` | not checked | bool | not checked |
| `Durango_IsSigningIn()` | not checked | bool | not checked |
| `Durango_LeaveParty()` | not checked | void | not checked |
| `Durango_OnLobbySessionStart( int, int )` | not checked | void | not checked |
| `Durango_OnMultiplayerRoundStart( int, int, int, int, int )` | global | void | not checked |
| `Durango_OpenPartyApp()` | not checked | void | not checked |
| `Durango_SetGameProgress( float )` | not checked | void | not checked |
| `Durango_ShowAccountPicker()` | not checked | void | not checked |
| `Durango_ShowHelpWindow()` | not checked | bool | not checked |
| `Durango_VerifyMultiplayerPermissions()` | global | void | not checked |

## E

| Function | On | Gives back | VM |
|---|---|---|---|
| `EffectAddTrackingForControlPoint( entity, int, entity, int, int )` | not checked | void | not checked |
| `EffectAddTrackingForControlPoint( int, int, entity, int, int, vector )` | not checked | void | not checked |
| `EffectDoesExist( int )` | not checked | bool | not checked |
| `Effects_SetParticleFlag( int, int, bool )` | not checked | void | not checked |
| `Effects_SetTimeScrubSyncEntity( entity )` | global | void | not checked |
| `EffectSetControlPointAngles( entity, int, vector )` | global | void | SERVER |
| `EffectSetControlPointAngles( int, int, vector )` | global | void | not checked |
| `EffectSetControlPointColorById( entity, int, int )` | not checked | void | not checked |
| `EffectSetControlPointColorById( int, int, int )` | not checked | void | not checked |
| `EffectSetControlPointEntity( entity, int, entity )` | global | void | SERVER |
| `EffectSetControlPointEntity( int, int, entity )` | global | void | not checked |
| `EffectSetControlPointVector( entity, int, vector )` | not checked | void | not checked |
| `EffectSetControlPointVector( int, int, vector )` | not checked | void | not checked |
| `EffectSetDontKillForReplay( int )` | global | void | not checked |
| `EffectSetIsWithCockpit( int, bool )` | not checked | void | not checked |
| `EffectSetPlayEnemyOnly( int )` | global | void | not checked |
| `EffectSetPlayFriendlyOnly( int )` | not checked | void | not checked |
| `EffectSleep( entity )` | not checked | void | not checked |
| `EffectSleep( int )` | not checked | void | not checked |
| `EffectStop( entity )` | not checked | void | not checked |
| `EffectStop( int, bool, bool )` | not checked | void | not checked |
| `EffectStopByEntity( entity )` | global | void | not checked |
| `EffectWake( entity )` | not checked | void | not checked |
| `EffectWake( int )` | not checked | void | not checked |
| `EmitAISoundWithOwner( entity ownerEnt, int soundFlags, int contextFlags, vector pos, float radius, float duration )` | global | void | SERVER |
| `EmitAISoundWithOwnerToTarget( entity ownerEnt, entity targetEnt, int soundFlags, int contextFlags, vector pos, float radius, float duration )` | global | void | SERVER |
| `EmitSoundAtPosition( int teamNumber, vector position, string soundName )` | not checked | var | not checked |
| `EmitSoundAtPosition( int teamNumber, vector position, string soundName, entity realmsEntity = null )` | not checked | var | not checked |
| `EmitSoundAtPositionExceptToPlayer( int, vector, entity, string )` | global | float | SERVER |
| `EmitSoundAtPositionOnlyToPlayer( int, vector, entity, string )` | global | float | SERVER |
| `EmitSoundOnEntity( entity ent, string soundName )` | global | var | CLIENT |
| `EmitSoundOnEntity( entity, string )` | global | float | SERVER |
| `EmitSoundOnEntityAfterDelay( entity ent, string soundName, float delayTime )` | global | var | CLIENT |
| `EmitSoundOnEntityAfterDelay( entity, string, float )` | global | float | SERVER |
| `EmitSoundOnEntityExceptToPlayer( entity, entity, string )` | global | float | SERVER |
| `EmitSoundOnEntityExceptToPlayerNotPredicted( entity, entity, string )` | global | float | SERVER |
| `EmitSoundOnEntityExceptToPlayerWithSeek( entity, entity, string, float )` | global | float | SERVER |
| `EmitSoundOnEntityNoSave( entity, string )` | global | float | SERVER |
| `EmitSoundOnEntityOnlyToPlayer( entity, entity, string )` | global | float | SERVER |
| `EmitSoundOnEntityOnlyToPlayerWithFadeIn( entity, entity, string, float )` | global | float | SERVER |
| `EmitSoundOnEntityOnlyToPlayerWithSeek( entity, entity, string, float )` | global | float | SERVER |
| `EmitSoundOnEntityToEnemies( entity, string, int )` | global | float | SERVER |
| `EmitSoundOnEntityToTeam( entity, string, int )` | global | float | SERVER |
| `EmitSoundOnEntityWithSeek( entity ent, string soundName, float seekTime )` | global | var | CLIENT |
| `EmitSoundOnEntityWithTimeOffset( entity ent, string soundName, float timeOffset )` | global | var | CLIENT |
| `EmitUISound( string soundName )` | not checked | var | not checked |
| `EmitWeaponNpcSound( float, float )` | weapon | void | CLIENT, SERVER |
| `EmitWeaponNpcSound_DontUpdateLastFiredTime( float, float )` | weapon | void | CLIENT, SERVER |
| `EmitWeaponSound( string )` | weapon | void | CLIENT, SERVER |
| `EmitWeaponSound_1p3p( string soundName1p, string soundName3p )` | weapon | void | CLIENT, SERVER |
| `Enable()` | not checked | void | not checked |
| `EnableAllIDLightsFriendly()` | player | void | SERVER |
| `EnableAttackableByAI( int, int, int )` | any entity | void | SERVER |
| `EnableAutoReloadNoAmmo()` | player | void | SERVER |
| `EnableBackgroundMovie()` | not checked | void | not checked |
| `EnableBehavior( string )` | NPC | void | SERVER |
| `EnableCatchAnimation()` | weapon | void | SERVER |
| `EnableDoomed()` | not checked | void | not checked |
| `EnableDraw()` | not checked | void | not checked |
| `EnableGrappleAttachment()` | any entity | void | SERVER |
| `EnableHealthChangedCallback()` | any entity | void | CLIENT |
| `EnableLocalGrav( vector, vector )` | NPC | void | SERVER |
| `EnableMantle()` | player | void | SERVER |
| `EnableNonPhysicsMoveInterpolation( bool )` | ScriptMoverLightweight | void | SERVER |
| `EnableNPCFlag( int )` | NPC | void | SERVER |
| `EnableNPCMoveFlag( int )` | NPC | void | SERVER |
| `EnablePhaseShiftFlags()` | player or NPC | void | CLIENT, SERVER |
| `EnablePrediction()` | player | void | SERVER |
| `EnableRenderAlways()` | not checked | void | not checked |
| `EnableRenderWithCockpit()` | not checked | void | not checked |
| `EnableRenderWithHud()` | not checked | void | not checked |
| `EnableRenderWithViewModels()` | any entity | void | CLIENT |
| `EnableRenderWithViewModelsNoZoom()` | any entity | void | CLIENT |
| `EnableSlowMo()` | player | void | CLIENT, SERVER |
| `EnableSquadHalting()` | NPC | void | SERVER |
| `EnableTitanStepDamage()` | player or NPC | void | SERVER |
| `EnableTurret()` | not checked | void | not checked |
| `EnableVelocityShakeAlwaysOn()` | player | void | SERVER |
| `EnableWeapon()` | player | void | CLIENT, SERVER |
| `EnableWeaponDestroyNoAmmo()` | player | void | SERVER |
| `EnableWeaponViewModel()` | player | void | CLIENT, SERVER |
| `EnableWeaponWithSlowDeploy()` | player | void | CLIENT, SERVER |
| `EnableWorldSpacePlayerEyeAngles()` | player | void | SERVER |
| `EnterShadowForm()` | player | void | SERVER |
| `EntFireByHandle( entity, string, string, float, entity, entity )` | not checked | void | not checked |
| `EntFireByHandleNow( entity, string, string, entity, entity )` | not checked | void | not checked |
| `entindex()` | not checked | int | not checked |
| `Entities_CreateByClassname( string )` | not checked | entity | not checked |
| `Entities_CreateProjectileByClassname( string, string )` | global | entity | SERVER |
| `Entities_FindByClassname( entity, string )` | not checked | entity | not checked |
| `Entities_FindByClassnameNearest( string, vector, float )` | not checked | entity | not checked |
| `Entities_FindByModel( entity, string )` | global | entity | SERVER |
| `Entities_FindByName( entity, string )` | not checked | entity | not checked |
| `Entities_FindByTarget( entity, string )` | global | entity | SERVER |
| `Entities_FindInSphere( entity, vector, float )` | not checked | entity | not checked |
| `Entities_First()` | not checked | entity | not checked |
| `Entities_Next( entity )` | not checked | entity | not checked |
| `EntityHealResource_Add( entity ent, float duration, float healRatePerSecond, float delay, string refName, entity healSource )` | global | int | SERVER |
| `EntityHealResource_GetRemainingHeals( entity ent, int handle )` | global | int | SERVER |
| `EntityHealResource_Remove( entity ent, int handle )` | global | void | SERVER |
| `Event_LeechEnd()` | player or NPC | void | SERVER |
| `Event_LeechStart()` | player or NPC | void | SERVER |
| `EverythingUnlockedConVarEnabled()` | not checked | bool | not checked |
| `ExecConfig( string )` | not checked | void | not checked |
| `ExplodeForCollisionCallback( vector )` | BaseGrenade | void | CLIENT, SERVER |
| `Explosion( vector, entity, entity, float, float, float, float, int, vector, float, int, int, string )` | global | void | SERVER |
| `Explosion_DamageDef( int, vector, entity, entity, float, float, float, float, vector )` | global | void | SERVER |
| `Explosion_DamageDefSimple( int, vector, entity, entity, vector )` | global | void | SERVER |
| `ExponentialDeltaAngle( float, float, float, float )` | not checked | float | not checked |
| `EyeAngles()` | any entity | vector | CLIENT, SERVER |
| `EyePosition()` | not checked | vector | not checked |

## F

| Function | On | Gives back | VM |
|---|---|---|---|
| `FadeOutSoundOnEntity( entity ent, string soundName, float fadeTime )` | global | var | CLIENT |
| `FadeOutSoundOnEntity( entity, string, float )` | global | void | SERVER |
| `FadeOutSoundOnEntityByName( entity ent, string soundName, float fadeTime )` | global | var | CLIENT |
| `FadeOverTime( a, duration, [interpolator] )` | not checked | void | not checked |
| `FadeOverTimeDelayed( a, duration, delay, [interpolator] )` | not checked | void | not checked |
| `FindBodygroup( string )` | not checked | int | not checked |
| `FindBodygroupModelIndex( int, string )` | entity with a model | int | CLIENT, SERVER |
| `FindVisibleEntitiesInCone( vector coneApex, vector coneAxis, float coneHeight, float coneAngleToAxis, array< entity > ignoredEntities, int traceMask, int flags, entity antilagPlayer, entity weapon = null )` | not checked | var | not checked |
| `FireWeapon_Default( vector pos, vector dir, float speed, float patternScale, bool ignoreSpread )` | weapon | var | CLIENT, SERVER |
| `FireWeaponBolt( WeaponFireBoltParams )` | weapon | var | CLIENT, SERVER |
| `FireWeaponBoltAndReturnEntity( WeaponFireBoltParams )` | weapon | var | CLIENT, SERVER |
| `FireWeaponBullet( vector, vector, int, int )` | weapon | void | CLIENT, SERVER |
| `FireWeaponBullet_Special( WeaponFireBulletSpecialParams )` | weapon | var | CLIENT, SERVER |
| `FireWeaponGrenade( WeaponFireGrenadeParams )` | weapon | var | CLIENT, SERVER |
| `FireWeaponMissile( WeaponFireMissileParams )` | weapon | var | CLIENT, SERVER |
| `FirstMoveChild()` | any entity | entity | SERVER |
| `FlashGameWindow()` | not checked | void | not checked |
| `FlyPath( entity )` | AI_TrackPather | void | not checked |
| `FlyPathBackward( entity )` | AI_TrackPather | void | not checked |
| `FlyToNodeUseNodeSpeed( entity )` | AI_TrackPather | void | not checked |
| `FlyToNodeViaPath( entity )` | AI_TrackPather | void | not checked |
| `FlyToPointToAnim( vector, string )` | AI_TrackPather | void | not checked |
| `FocusDefaultMenuItem( var )` | not checked | void | not checked |
| `ForceAutoSprintOff()` | player | void | SERVER |
| `ForceAutoSprintOn()` | player | void | SERVER |
| `ForceChargeEndNoAttack()` | weapon | void | SERVER |
| `ForceCheckGroundEntity()` | NPC | void | SERVER |
| `ForceCooldownMilestone( int newMilestone )` | weapon | void | CLIENT, SERVER |
| `ForceCrouch()` | player | void | SERVER |
| `ForceDryfireEvent()` | weapon | void | SERVER |
| `ForceMPAimassist()` | player | void | SERVER |
| `ForceRechamberMilestone( int newMilestone )` | weapon | void | CLIENT, SERVER |
| `ForceRelease()` | weapon | void | CLIENT, SERVER |
| `ForceReleaseFromServer()` | weapon | void | SERVER |
| `ForceShadowVisible( bool )` | not checked | void | not checked |
| `ForceSlide()` | player | void | SERVER |
| `ForceStand()` | player | void | SERVER |
| `ForceSustainedDischargeEnd()` | weapon | void | SERVER |
| `ForceUpdateHUDAnimations()` | global | void | UI |
| `ForceUseEntity( entity, int )` | player | void | SERVER |
| `ForceVGUIFocusUpdate()` | not checked | void | not checked |
| `ForceWeaponReload()` | player | void | SERVER |
| `FrameCount()` | not checked | int | not checked |
| `FrameTime()` | not checked | float | not checked |
| `Freefall_ShouldBeInLandingMode( entity, float, float, float )` | not checked | bool | not checked |
| `Freeze()` | NPC | void | SERVER |
| `FreezeControlsOnClient()` | player | void | CLIENT |
| `FreezeControlsOnServer()` | player | void | SERVER |
| `FXEnableRenderAlways()` | not checked | void | not checked |

## G

| Function | On | Gives back | VM |
|---|---|---|---|
| `GameRules_ChangeMap( string, string )` | not checked | void | not checked |
| `GameRules_GetGameMode()` | not checked | string | not checked |
| `GameRules_GetRecentTeamScore( int, int )` | global | int | SERVER |
| `GameRules_GetTeamDeaths( int )` | global | int | CLIENT, SERVER |
| `GameRules_GetTeamKills( int )` | global | int | CLIENT, SERVER |
| `GameRules_GetTeamName( int )` | global | string | CLIENT, SERVER |
| `GameRules_GetTeamScore( int )` | global | int | CLIENT, SERVER |
| `GameRules_GetTeamScore2( int )` | global | int | CLIENT, SERVER |
| `GameRules_OnPlayerGotRevived( entity, entity )` | global | void | SERVER |
| `GameRules_SetDeadPlayersCanOnlySpeakToDeadPlayersInHudChat( bool )` | global | void | SERVER |
| `GameRules_SetGameMode( string )` | not checked | void | not checked |
| `GameRules_SetTeamScore( int, int )` | global | void | SERVER |
| `GameRules_SetTeamScore2( int, int )` | global | void | SERVER |
| `GenChanged()` | player | void | SERVER |
| `GetAbilityDownBinding( int, int )` | player | string | CLIENT |
| `GetAbilityUpBinding( int, int )` | player | string | CLIENT |
| `GetAboveHeight()` | not checked | float | not checked |
| `GetAbsPos()` | not checked | var | not checked |
| `GetAbsX()` | not checked | int | not checked |
| `GetAbsY()` | not checked | int | not checked |
| `GetAccelScale()` | script mover | float | SERVER |
| `GetActiveAmmoSource()` | weapon | int | CLIENT, SERVER |
| `GetActiveWeapon( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetActiveWeaponPrimaryAmmoLoaded( int )` | player or NPC | int | CLIENT, SERVER |
| `GetAdsFraction()` | player | float | CLIENT |
| `GetAIClass()` | NPC | int | SERVER |
| `GetAIClassName()` | NPC | string | SERVER |
| `GetAimAssistCurrentTarget()` | global | entity | CLIENT |
| `GetAINScriptVersion()` | not checked | int | not checked |
| `GetAISettingHullType( string aiSettingsName )` | global | int | SERVER |
| `GetAISettingsName()` | NPC | string | SERVER |
| `GetAllActiveWeapons()` | player or NPC | var | CLIENT, SERVER |
| `GetAllowHeadShots()` | weapon | bool | CLIENT, SERVER |
| `GetAllowMelee()` | NPC | bool | SERVER |
| `GetAmmoDisplay()` | weapon | string | CLIENT, SERVER |
| `GetAmmoPerShot()` | weapon | int | CLIENT, SERVER |
| `GetAngles()` | any entity | vector | CLIENT, SERVER |
| `GetAngularVelocity()` | any entity | vector | SERVER |
| `GetAnimDeltas( int, float, float )` | entity with a model | vector | SERVER |
| `GetAnimEndPos( int, float, float )` | entity with a model | vector | SERVER |
| `GetAnimEventCycleFrac( string, string )` | entity with a model | float | CLIENT, SERVER |
| `GetAntiTitanWeapon()` | player or NPC | entity | CLIENT, SERVER |
| `GetArmorType()` | any entity | int | CLIENT, SERVER |
| `GetAssaultPointOrigin()` | NPC | vector | SERVER |
| `GetAssetFromString( string assetPath )` | not checked | var | not checked |
| `GetAttachmentAngles( int )` | entity with a model | vector | CLIENT, SERVER |
| `GetAttachmentForward( int )` | entity with a model | vector | CLIENT, SERVER |
| `GetAttachmentOrigin( int )` | entity with a model | vector | CLIENT, SERVER |
| `GetAttachmentOrigin_ViewModelNoFOVAdjust( int )` | entity with a model | vector | CLIENT |
| `GetAttachmentRight( int )` | entity with a model | vector | CLIENT, SERVER |
| `GetAttachmentUp( int )` | entity with a model | vector | CLIENT, SERVER |
| `GetAttackDirection()` | weapon | vector | CLIENT, SERVER |
| `GetAttackPosition()` | weapon | vector | CLIENT, SERVER |
| `GetAttackSpreadAngle()` | weapon | float | CLIENT, SERVER |
| `GetBackendError()` | not checked | var | not checked |
| `GetBaseAlpha()` | not checked | int | not checked |
| `GetBaseHeight()` | not checked | int | not checked |
| `GetBasePos()` | not checked | var | not checked |
| `GetBaseSize()` | not checked | var | not checked |
| `GetBaseVelocity()` | any entity | vector | SERVER |
| `GetBaseWidth()` | not checked | int | not checked |
| `GetBaseX()` | not checked | int | not checked |
| `GetBaseY()` | not checked | int | not checked |
| `GetBeginStationAnglesForZiplineGrenade( entity )` | weapon | vector | CLIENT, SERVER |
| `GetBeginStationOriginForZiplineGrenade( entity )` | weapon | vector | CLIENT, SERVER |
| `GetBelowHeight()` | not checked | float | not checked |
| `GetBigMapZoomScale()` | not checked | float | not checked |
| `GetBleedoutState()` | player | int | CLIENT, SERVER |
| `GetBlocksRadiusDamage()` | any entity | bool | SERVER |
| `GetBodygroupBlankModelIndex( int )` | entity with a model | int | CLIENT, SERVER |
| `GetBodygroupModel( int )` | entity with a model | string | CLIENT, SERVER |
| `GetBodygroupModelCount( int )` | entity with a model | int | CLIENT, SERVER |
| `GetBodygroupModelIndex( int )` | entity with a model | int | CLIENT, SERVER |
| `GetBodygroupModelNameForIndex( int, int )` | entity with a model | string | CLIENT, SERVER |
| `GetBodyType()` | NPC | string | SERVER |
| `GetBoneFollowerForBone( string )` | DynamicProp | entity | not checked |
| `GetBoneFollowers()` | DynamicProp | var | not checked |
| `GetBossPlayer()` | any entity | entity | CLIENT, SERVER |
| `GetBossPlayerName()` | any entity | string | CLIENT |
| `GetBoundingMaxs()` | not checked | vector | not checked |
| `GetBoundingMins()` | not checked | vector | not checked |
| `GetBoundsMax( int )` | global | vector | SERVER |
| `GetBoundsMin( int )` | global | vector | SERVER |
| `GetBTLoadoutsUnlockedBitfield()` | global | int | SERVER |
| `GetBugReproNum()` | not checked | int | not checked |
| `GetBulletAbsorbedCount()` | VortexSphere | int | CLIENT |
| `GetBulletAbsorbedCount()` | vortex sphere | int | SERVER |
| `GetBurstFireShotsPending()` | weapon | int | CLIENT, SERVER |
| `GetCanStand()` | not checked | bool | not checked |
| `GetCanStand()` | not checked | int | not checked |
| `GetCapabilityFlag( int )` | NPC | bool | SERVER |
| `GetCenter()` | not checked | vector | not checked |
| `GetChanceToHitEnabled()` | NPC | bool | SERVER |
| `GetChargeAnimIndex()` | weapon | int | CLIENT, SERVER |
| `GetChargeDuration()` | weapon | float | CLIENT, SERVER |
| `GetCharmModelName()` | weapon | string | CLIENT, SERVER |
| `GetChatroomMicStatus( string )` | not checked | int | not checked |
| `GetChild( string )` | HUD element | var | UI |
| `GetChildren()` | any entity | var | CLIENT |
| `GetCinematicEventFlags()` | player | int | CLIENT, SERVER |
| `GetClassName()` | not checked | string | not checked |
| `GetClassPosCount()` | player | int | CLIENT, SERVER |
| `GetClientEntArrayBySignifier( string signifier )` | not checked | var | not checked |
| `GetClientFPS()` | not checked | float | not checked |
| `GetClipCount()` | PropSurvival | int | CLIENT, SERVER |
| `GetClosestEnemy()` | NPC | entity | SERVER |
| `GetClosestEnemyNPC()` | NPC | entity | SERVER |
| `GetClosestEnemyPlayer()` | NPC | entity | SERVER |
| `GetCockpit()` | player | entity | CLIENT |
| `GetCodeClassName()` | not checked | string | not checked |
| `GetCommunityClanTag()` | player | string | SERVER |
| `GetCommunityId()` | player | int | SERVER |
| `GetCommunityName()` | player | string | CLIENT, SERVER |
| `GetConnectingAndConnectedPlayerArray()` | global | var | SERVER |
| `GetControlPanel()` | not checked | entity | not checked |
| `GetConVarBool( string )` | not checked | bool | not checked |
| `GetConVarFloat( string )` | not checked | float | not checked |
| `GetConVarInt( string )` | not checked | int | not checked |
| `GetConVarString( string )` | not checked | string | not checked |
| `GetCooldownMilestone()` | weapon | int | CLIENT, SERVER |
| `GetCoreChargeExpireTime()` | Titan soul | float | CLIENT, SERVER |
| `GetCoreChargeStartTime()` | Titan soul | float | CLIENT, SERVER |
| `GetCoreDuration()` | weapon | float | CLIENT, SERVER |
| `GetCritsPrevented()` | not checked | bool | not checked |
| `GetCrosshairPos()` | player | var | CLIENT |
| `GetCrosshairTraceEndPos()` | player | vector | CLIENT |
| `GetCrouchingHullMax()` | player | vector | SERVER |
| `GetCrouchingHullMin()` | player | vector | SERVER |
| `GetCrouchingViewHeight()` | player | float | SERVER |
| `GetCurrentAltFireIndex()` | weapon | int | CLIENT, SERVER |
| `GetCurrentEULAVersion()` | not checked | int | not checked |
| `GetCurrentFaction()` | global | string | UI |
| `GetCurrentPlaylistGamemodeByIndex( int )` | global | string | not checked |
| `GetCurrentPlaylistGamemodeByIndexMapByIndex( int, int )` | global | string | not checked |
| `GetCurrentPlaylistGamemodeByIndexMapsCount( int )` | global | int | not checked |
| `GetCurrentPlaylistGamemodeByIndexVar( int, string, bool )` | global | string | not checked |
| `GetCurrentPlaylistGamemodesCount()` | global | int | not checked |
| `GetCurrentPlaylistMapsCount()` | global | int | not checked |
| `GetCurrentPlaylistName()` | global | string | not checked |
| `GetCurrentPlaylistVarBool( string, bool )` | global | bool | not checked |
| `GetCurrentPlaylistVarFloat( string, float )` | global | float | not checked |
| `GetCurrentPlaylistVarInt( string, int )` | global | int | not checked |
| `GetCurrentPlaylistVarOrUseValueOriginal( string, string )` | global | string | not checked |
| `GetCurrentPlaylistVarString( string, string )` | global | string | not checked |
| `GetCurrentSequenceName()` | entity with a model | string | CLIENT, SERVER |
| `GetCurrentWeaponCharm()` | weapon | entity | CLIENT |
| `GetCurScheduleName()` | NPC | string | SERVER |
| `GetCursorPosition()` | not checked | var | not checked |
| `GetCustomActivityDuration()` | weapon | float | CLIENT, SERVER |
| `GetCustomActivityFraction()` | weapon | float | CLIENT, SERVER |
| `GetCustomOwnerName()` | DeathBoxProp | string | not checked |
| `GetCycle()` | not checked | float | not checked |
| `GetDamage()` | any entity | float | SERVER |
| `GetDamageAccumulator()` | player or NPC | float | SERVER |
| `GetDamageAmount( int )` | BaseGrenade | float | CLIENT, SERVER |
| `GetDamageAmountForArmorType( int )` | weapon | int | CLIENT, SERVER |
| `GetDamageIndicatorStyle_Pilot()` | global | int | UI |
| `GetDamageIndicatorStyle_Titan()` | global | int | UI |
| `GetDamageRadius()` | BaseGrenade | float | CLIENT, SERVER |
| `GetDamageSourceID()` | weapon | int | CLIENT, SERVER |
| `GetDangerousAreaWeapon()` | NPC | string | SERVER |
| `GetDatacenterDownloadStatusCode()` | not checked | int | not checked |
| `GetDatacenterMinPing()` | not checked | int | not checked |
| `GetDatacenterName()` | not checked | string | not checked |
| `GetDatacenterPacketLoss()` | not checked | int | not checked |
| `GetDatacenterPing()` | not checked | int | not checked |
| `GetDatacenterSelectedReasonSymbol()` | not checked | string | not checked |
| `GetDataTable( asset datatablepath )` | not checked | var | not checked |
| `GetDataTableAsset( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDataTableBool( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDataTableColumnByName( var datatable, string columnName )` | not checked | var | not checked |
| `GetDataTableFloat( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDataTableInt( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDatatableRowCount( var datatable )` | not checked | var | not checked |
| `GetDataTableRowMatchingAssetValue( var datatable, int column, asset value )` | not checked | var | not checked |
| `GetDataTableRowMatchingStringValue( var datatable, int column, string value )` | not checked | var | not checked |
| `GetDataTableString( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDataTableVector( var datatable, int row, int column )` | not checked | var | not checked |
| `GetDecal()` | not checked | int | not checked |
| `GetDeferredTraceResult( var deferredTrace )` | global | var | CLIENT |
| `GetDeferredTraceResultFraction( var deferredTrace )` | global | var | CLIENT |
| `GetDesiredVelocity()` | script mover | vector | SERVER |
| `GetDeveloperLevel()` | not checked | int | not checked |
| `GetDistanceAlongPath( array< vector > points, vector pos )` | global | var | CLIENT, SERVER |
| `GetDodgePower()` | player | float | CLIENT, SERVER |
| `GetDoorFlags()` | not checked | int | not checked |
| `GetDoorIsLocked()` | not checked | bool | not checked |
| `GetDpadNavigationActive()` | global | bool | UI |
| `GetElementsByClassname( var menu, string classname )` | not checked | array< var > | not checked |
| `GetEncodedEHandle()` | not checked | int | not checked |
| `GetEnemy()` | NPC | entity | SERVER |
| `GetEnemyLastTimeSeen()` | NPC | float | SERVER |
| `GetEnemyLKP()` | NPC | vector | SERVER |
| `GetEnemyLSP()` | NPC | vector | SERVER |
| `GetEntArrayByClass_Expensive( string classname )` | not checked | var | not checked |
| `GetEntArrayByClassAndTargetname( string signifier, string targetname )` | not checked | var | not checked |
| `GetEntArrayByScriptName( string name )` | not checked | var | not checked |
| `GetEntArrayByScriptNameInInstance( string scriptName, string instanceName )` | not checked | var | not checked |
| `GetEntByIndex( int )` | not checked | entity | not checked |
| `GetEntByScriptName( string )` | not checked | entity | not checked |
| `GetEntByScriptNameInInstance( string, string )` | not checked | entity | not checked |
| `GetEntByScriptNameInstance( string, string )` | not checked | entity | not checked |
| `GetEntIndex()` | not checked | int | not checked |
| `GetEntitlementBalances( array< int > )` | global | var | UI |
| `GetEntitlementOriginalPricesAsStr( array< int > )` | global | var | UI |
| `GetEntitlementPricesAsInt( array< int > )` | global | var | UI |
| `GetEntitlementPricesAsStr( array< int > )` | global | var | UI |
| `GetEntityAtPhaseShiftExitPosition()` | player or NPC | entity | CLIENT, SERVER |
| `GetEntityForGUID( string guid )` | global | entity | SERVER |
| `GetEntityFromEncodedEHandle( int eHandle )` | global | entity | CLIENT, SERVER |
| `GetEULAVersionAccepted()` | not checked | int | not checked |
| `GetExplosionRadius()` | not checked | float | not checked |
| `GetExtraWeaponMods( var )` | player | array | SERVER |
| `GetFaction()` | player | string | CLIENT, SERVER |
| `GetFadeParams()` | not checked | var | not checked |
| `GetFinalClientMainViewOrigin()` | global | vector | CLIENT |
| `GetFirstObserverTarget()` | player | entity | SERVER |
| `GetFirstPersonProxy()` | player | entity | CLIENT, SERVER |
| `GetFocus()` | not checked | var | not checked |
| `GetFocusedWaypointEnt()` | not checked | entity | not checked |
| `GetFollowTarget()` | NPC | entity | SERVER |
| `GetForcedADS()` | weapon | int | CLIENT, SERVER |
| `GetForcedDialogueOnly()` | player | bool | CLIENT, SERVER |
| `GetForwardVector()` | not checked | vector | not checked |
| `GetFOV()` | player | float | CLIENT |
| `GetFreecamAngles()` | global | vector | CLIENT |
| `GetFreecamPos()` | not checked | vector | not checked |
| `GetFriendInfo()` | not checked | var | not checked |
| `GetFriendInfoAndPresence()` | global | var | UI |
| `GetFullBodygroup()` | not checked | int | not checked |
| `GetGameAverageLatency()` | player | float | SERVER |
| `GetGameFullyInstalledProgress()` | not checked | float | not checked |
| `GetGameMaxLatency()` | player | float | SERVER |
| `GetGamemodeVarOrUseValue( string, string, string )` | not checked | string | not checked |
| `GetGamePacketLoss()` | player | float | SERVER |
| `GetGen()` | player | int | CLIENT, SERVER |
| `GetGlideMeter()` | player | float | CLIENT, SERVER |
| `GetGlobalNetBool( string )` | not checked | bool | not checked |
| `GetGlobalNetEnt( string )` | not checked | entity | not checked |
| `GetGlobalNetInt( string )` | not checked | int | not checked |
| `GetGlobalNetTime( string )` | not checked | float | not checked |
| `GetGlobalSettingsAsset( asset, string )` | not checked | asset | not checked |
| `GetGlobalSettingsBool( asset, string )` | not checked | bool | not checked |
| `GetGlobalSettingsFloat( asset, string )` | not checked | float | not checked |
| `GetGlobalSettingsInt( asset, string )` | not checked | int | not checked |
| `GetGlobalSettingsString( asset, string )` | not checked | string | not checked |
| `GetGlobalSettingsStringAsAsset( asset, string )` | not checked | asset | not checked |
| `GetGlobalSettingsVector( asset, string )` | not checked | vector | not checked |
| `GetGoalEnt()` | NPC | entity | SERVER |
| `GetGPTrustFailsRspn()` | player | int | SERVER |
| `GetGrade()` | not checked | int | not checked |
| `GetGrappleAutoAimTarget()` | player | entity | CLIENT, SERVER |
| `GetGrappleHook()` | player | entity | CLIENT, SERVER |
| `GetGrappleWeapon()` | player | entity | CLIENT, SERVER |
| `GetGrenadeFuseTime()` | weapon | float | CLIENT, SERVER |
| `GetGrenadeIgnitionTime()` | weapon | float | CLIENT, SERVER |
| `GetGroundEntity()` | any entity | entity | CLIENT, SERVER |
| `GetGroundFrictionScale()` | player | float | SERVER |
| `GetGroundRelativePos()` | any entity | vector | SERVER |
| `GetHardpointEntity()` | player | entity | CLIENT, SERVER |
| `GetHardpointPlayerCount( int )` | HardPointEntity | int | not checked |
| `GetHardpointPlayerTitanCount( int )` | HardPointEntity | int | not checked |
| `GetHardware()` | player | string | CLIENT, SERVER |
| `GetHealth()` | any entity | int | CLIENT, SERVER |
| `GetHealthFrac( entity )` | global | float | CLIENT, SERVER |
| `GetHealthPerSegment()` | player or NPC | int | SERVER |
| `GetHearingSensitivity()` | NPC | float | SERVER |
| `GetHeavyWeightEntityFromEncodedEHandle( int )` | global | entity | CLIENT |
| `GetHeight()` | not checked | int | not checked |
| `GetHitgroupForHitboxOnEntity( var, int )` | global | int | SERVER, UI |
| `GetHomingSpeed()` | missile | float | CLIENT, SERVER |
| `GetHomingSpeedAtDodgingPlayer()` | missile | float | CLIENT, SERVER |
| `GetHotDropImpactTime()` | player | float | CLIENT |
| `GetHudName()` | not checked | string | not checked |
| `GetIdealDataCenter()` | player | string | SERVER |
| `GetIdleTime()` | player | float | SERVER |
| `GetImpactEffectTable( string )` | not checked | int | not checked |
| `GetImpactTableIndex()` | weapon | int | CLIENT, SERVER |
| `GetIndexForEntity()` | any entity | int | SERVER |
| `GetInputAxisForward()` | player | float | CLIENT, SERVER |
| `GetInputAxisRight()` | player | float | CLIENT, SERVER |
| `GetInstanceName()` | not checked | string | not checked |
| `GetIntroViewedVersion()` | global | int | UI |
| `GetInvalidHealthBarEnt()` | Titan soul | bool | CLIENT, SERVER |
| `GetInventoryIndex()` | weapon | int | CLIENT, SERVER |
| `GetIPString()` | player | string | SERVER |
| `GetKeyCodeForBinding( string )` | not checked | int | not checked |
| `GetKeyHeldBinding( int )` | not checked | string | not checked |
| `GetKeyTappedBinding( int )` | not checked | string | not checked |
| `GetKeyValueAsAsset( table<string, string> kvPairs, string keyName )` | not checked | var | not checked |
| `GetLanguage()` | not checked | string | not checked |
| `GetLastCycleSlot()` | player | int | CLIENT, SERVER |
| `GetLastFiredTime()` | player or NPC | float | CLIENT, SERVER |
| `GetLastRenderOrigin( int )` | global | vector | CLIENT |
| `GetLastRodeoHitTime()` | not checked | float | not checked |
| `GetLastTimeDamagedByNPC()` | player | float | CLIENT, SERVER |
| `GetLastTimeDamagedByOtherPlayer()` | player | float | CLIENT, SERVER |
| `GetLastTimeDidDamageToNPC()` | player | float | CLIENT, SERVER |
| `GetLastTimeDidDamageToOtherPlayer()` | player | float | CLIENT, SERVER |
| `GetLatency()` | player | float | SERVER |
| `GetLatestPrimaryWeapon( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetLatestPrimaryWeaponForIndexZeroOrOne( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetLevel()` | player | int | CLIENT, SERVER |
| `GetLevelTransitionStruct()` | not checked | var | not checked |
| `GetLifeState()` | any entity | int | CLIENT, SERVER |
| `GetLifetimeShotsRemaining()` | weapon | int | CLIENT, SERVER |
| `GetLightEnvironmentEntity()` | global | entity | CLIENT |
| `GetLinkEnt()` | not checked | entity | not checked |
| `GetLinkEntArray()` | not checked | array< entity > | not checked |
| `GetLinkParent()` | any entity | entity | CLIENT, SERVER |
| `GetLinkParentArray()` | any entity | array< entity > | CLIENT, SERVER |
| `GetLobbyTeamsShowAsBalanced()` | global | bool | not checked |
| `GetLobbyType()` | not checked | string | not checked |
| `GetLocalAngles()` | any entity | vector | CLIENT, SERVER |
| `GetLocalClientPlayer()` | global | var | UI |
| `GetLocalClientPlayer()` | global | entity | CLIENT |
| `GetLocalGravityDirection()` | player | vector | CLIENT, SERVER |
| `GetLocalGravityStrength()` | player | float | CLIENT, SERVER |
| `GetLocalOrigin()` | any entity | vector | CLIENT, SERVER |
| `GetLocalVelocity()` | any entity | vector | CLIENT, SERVER |
| `GetLocalViewPlayer()` | global | entity | CLIENT |
| `GetLookDist()` | NPC | float | SERVER |
| `GetLookDistOverride()` | NPC | float | SERVER |
| `GetMainMenuPromos()` | not checked | var | not checked |
| `GetMainWeapons()` | player or NPC | var | CLIENT, SERVER |
| `GetMantlingEndPosition()` | player | vector | SERVER |
| `GetMapName()` | not checked | string | not checked |
| `GetMatchmakingCurrentDatacenterETA( string playlistName )` | global | var | UI |
| `GetMatchmakingCurrentRankedDatacenterETA( string playlistName )` | global | var | UI |
| `GetMatchmakingDatacenterETAs( string playlistName )` | global | var | UI |
| `GetMaxDamageFarDist()` | weapon | float | CLIENT, SERVER |
| `GetMaxEnemyDist()` | NPC | float | SERVER |
| `GetMaxEnemyDistHeavyArmor()` | NPC | float | SERVER |
| `GetMaxHealth()` | any entity | int | CLIENT, SERVER |
| `GetMaxPlayersForPlaylistName( string )` | global | int | not checked |
| `GetMaxSpeed()` | script mover | float | SERVER |
| `GetMaxTeamPlayers()` | global | int | CLIENT, SERVER |
| `GetMaxTeamsForPlaylistName( string )` | global | int | not checked |
| `GetMaxTurretYaw()` | NPC | float | SERVER |
| `GetMeleeAnim3p()` | weapon | string | CLIENT, SERVER |
| `GetMeleeAttackAngle()` | weapon | float | CLIENT, SERVER |
| `GetMeleeAttackRange()` | weapon | float | CLIENT, SERVER |
| `GetMeleeCanHitHumanSized()` | weapon | bool | CLIENT, SERVER |
| `GetMeleeCanHitTitans()` | weapon | bool | CLIENT, SERVER |
| `GetMeleeDamageMaxForTarget( entity )` | NPC | int | CLIENT, SERVER |
| `GetMeleeDisabled()` | player | int | CLIENT, SERVER |
| `GetMeleeLungeTargetAngle()` | weapon | float | CLIENT, SERVER |
| `GetMeleeLungeTargetRange()` | weapon | float | CLIENT, SERVER |
| `GetMinDatacenterPacketLoss()` | player | string | SERVER |
| `GetMinGoalRadius()` | NPC | float | SERVER |
| `GetMinimapCurrentZoomScale()` | player | float | CLIENT |
| `GetMinimapTargetZoomScale()` | player | float | CLIENT |
| `GetMinimapZoomScale()` | player | float | SERVER |
| `GetMissileTarget()` | missile | entity | CLIENT, SERVER |
| `GetMissileTargetPosition()` | missile | vector | CLIENT, SERVER |
| `GetMMDbgFlags()` | player | int | SERVER |
| `GetModBitField()` | weapon | int | CLIENT, SERVER |
| `GetModelIndex( string )` | global | int | CLIENT, SERVER |
| `GetModelName()` | any entity | asset | CLIENT, SERVER |
| `GetModelScale()` | entity with a model | float | CLIENT, SERVER |
| `GetModelViewerList()` | global | var | CLIENT, SERVER |
| `GetMods()` | weapon | var | CLIENT, SERVER |
| `GetMods_WithQueued()` | weapon | var | CLIENT, SERVER |
| `GetMouseFocus()` | not checked | var | not checked |
| `GetMoveToPositionWorld()` | script mover | vector | SERVER |
| `GetMyMatchmakingStatus()` | global | string | UI |
| `GetMyMatchmakingStatusParam( int )` | global | string | UI |
| `GetNearbyPlayerWaypointPOIs()` | global | var | CLIENT |
| `GetNearestVisibleFriendlyPlayer()` | NPC | entity | SERVER |
| `GetNetBool( string )` | not checked | bool | not checked |
| `GetNetInt( string )` | not checked | int | not checked |
| `GetNetworkedClassName()` | not checked | string ornull | not checked |
| `GetNetworkedVariableIndex( string name )` | not checked | var | not checked |
| `GetNextAttackAllowedTime()` | weapon | float | CLIENT, SERVER |
| `GetNextAttackAllowedTimeRaw()` | weapon | float | CLIENT, SERVER |
| `GetNextCoreChargeAvailable()` | Titan soul | float | CLIENT, SERVER |
| `GetNextTitanRespawnAvailable()` | player | float | CLIENT, SERVER |
| `GetNextTrainNode()` | ScriptMoverTrainNode | entity | not checked |
| `GetNormalWeapon( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetNoTarget()` | not checked | bool | not checked |
| `GetNoTargetSmartAmmo()` | any entity | bool | CLIENT, SERVER |
| `GetNPCArray()` | global | var | CLIENT, SERVER |
| `GetNPCArrayByClass( string classname )` | global | var | CLIENT, SERVER |
| `GetNPCArrayByClassAndSubclass( string classname, array< int > subclasses )` | global | var | CLIENT, SERVER |
| `GetNPCArrayBySquad( string squadname )` | global | var | SERVER |
| `GetNPCArrayEx( string classname, int onSameTeamAsNum, int enemiesOfTeamNum, vector origin, float maxdist )` | global | var | CLIENT, SERVER |
| `GetNPCArrayOfEnemies( int team )` | global | var | CLIENT, SERVER |
| `GetNPCArrayOfTeam( int team )` | global | var | CLIENT, SERVER |
| `GetNPCArrayWithSubclassEx( string classname, int onSameTeamAsNum, int enemiesOfTeamNum, vector origin, float maxdist, array< int > subclasses )` | global | var | CLIENT, SERVER |
| `GetNPCFlag( int )` | NPC | bool | SERVER |
| `GetNPCMissFastPlayer()` | weapon | bool | CLIENT, SERVER |
| `GetNPCMoveFlag( int )` | NPC | bool | SERVER |
| `GetNPCSquadSize( string )` | global | int | SERVER |
| `GetNPCState()` | NPC | string | SERVER |
| `GetNPCVelocity()` | NPC | vector | SERVER |
| `GetNPCViewForward()` | NPC | vector | SERVER |
| `GetNPCViewRight()` | NPC | vector | SERVER |
| `GetNPCViewUp()` | NPC | vector | SERVER |
| `GetNPCViewVector()` | NPC | vector | SERVER |
| `GetObjectiveEndTime()` | player | float | CLIENT, SERVER |
| `GetObjectiveEntity()` | player | entity | CLIENT, SERVER |
| `GetObjectiveIndex()` | player | int | CLIENT, SERVER |
| `GetObserverMode()` | player | int | CLIENT, SERVER |
| `GetObserverTarget()` | player | entity | CLIENT, SERVER |
| `GetObstructedEndTime()` | not checked | float | not checked |
| `GetOffhandWeapon( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetOffhandWeapons()` | player or NPC | var | CLIENT, SERVER |
| `GetOrCreateHudElement( string )` | not checked | var | not checked |
| `GetOrigin()` | any entity | vector | CLIENT, SERVER |
| `GetOriginOutOfTraversal()` | player | vector | SERVER |
| `GetOutOfBoundsDeadTime()` | player | float | CLIENT |
| `GetOutOfBoundsDeadTime()` | player or NPC | float | SERVER |
| `GetOwner()` | any entity | entity | CLIENT, SERVER |
| `GetOwnerWeapon()` | vortex sphere | entity | SERVER |
| `GetPanel()` | not checked | var | not checked |
| `GetParent()` | HUD element | var | UI |
| `GetParent()` | any entity | entity | CLIENT, SERVER |
| `GetParentAttachment()` | any entity | string | CLIENT, SERVER |
| `GetParentAttachmentIndex()` | any entity | int | CLIENT, SERVER |
| `GetParentHitbox()` | any entity | int | CLIENT, SERVER |
| `GetParentMenu( var )` | global | var | UI |
| `GetParentRelativePos()` | HUD element | var | UI |
| `GetParticleSystemIndex( asset )` | not checked | int | not checked |
| `GetParty()` | not checked | var | not checked |
| `GetPartyLeaderClientIndex()` | player | int | SERVER |
| `GetPartyRoomName()` | player | string | SERVER |
| `GetPartySize()` | player | int | SERVER |
| `GetPassDamageToParent()` | any entity | bool | SERVER |
| `GetPathLength( array< vector > points )` | global | var | CLIENT, SERVER |
| `GetPersistentDataDefScriptVersion()` | not checked | int | not checked |
| `GetPersistentVar( "variableName" )` | player | var | CLIENT, SERVER |
| `GetPersistentVarAsInt( "variableName" )` | player | int | CLIENT, SERVER |
| `GetPetTitan()` | player | entity | CLIENT, SERVER |
| `GetPetTitanMode()` | player | int | CLIENT, SERVER |
| `GetPhysics()` | any entity | int | CLIENT, SERVER |
| `GetPhysicsSolidMask()` | any entity | int | SERVER |
| `GetPilotClassIndex()` | player | int | CLIENT, SERVER |
| `GetPINAdditionalData()` | player | var | SERVER |
| `GetPINNucleusId()` | player | string | CLIENT, SERVER |
| `GetPINNucleusPid()` | player | string | CLIENT, SERVER |
| `GetPINPlatformId()` | player | string | CLIENT, SERVER |
| `GetPINSessionId()` | player | string | SERVER |
| `GetPlatformUID()` | player | string | CLIENT, SERVER |
| `GetPlayerArray()` | global | var | CLIENT, SERVER |
| `GetPlayerArray_Alive()` | global | var | CLIENT, SERVER |
| `GetPlayerArray_AlivePilots()` | global | var | CLIENT, SERVER |
| `GetPlayerArray_Pilots()` | global | var | CLIENT, SERVER |
| `GetPlayerArrayEx( string classname, int onSameTeamAsNum, int enemiesOfTeamNum, vector origin, float maxdist )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfEnemies( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfEnemies_Alive( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfEnemies_AlivePilots( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfEnemies_Pilots( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfTeam( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfTeam_Alive( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfTeam_AlivePilots( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerArrayOfTeam_Pilots( int team )` | global | var | CLIENT, SERVER |
| `GetPlayerByIndex( int )` | global | entity | SERVER |
| `GetPlayerClass()` | player | string | CLIENT, SERVER |
| `GetPlayerDecoyArray()` | global | var | CLIENT, SERVER |
| `GetPlayerGameStat( int )` | player | int | CLIENT, SERVER |
| `GetPlayerHardware()` | global | string | UI |
| `GetPlayerIndex()` | player | int | SERVER |
| `GetPlayerMachineName()` | player | string | SERVER |
| `GetPlayerMaxs()` | player | vector | CLIENT, SERVER |
| `GetPlayerMicStatus( entity )` | global | int | CLIENT |
| `GetPlayerMins()` | player | vector | CLIENT, SERVER |
| `GetPlayerModHealth()` | player | float | CLIENT, SERVER |
| `GetPlayerModHealthPerSegment()` | player | float | CLIENT, SERVER |
| `GetPlayerName()` | global | string | UI |
| `GetPlayerName()` | player | string | CLIENT, SERVER |
| `GetPlayerNameOriginal()` | player | string | SERVER |
| `GetPlayerNameWithClanTag()` | global | string | UI |
| `GetPlayerNameWithClanTag()` | player | string | CLIENT |
| `GetPlayerNetBool( string )` | player | bool | CLIENT, SERVER |
| `GetPlayerNetEnt( string )` | player | entity | CLIENT, SERVER |
| `GetPlayerNetFloat( string )` | player | float | CLIENT, SERVER |
| `GetPlayerNetInt( string )` | player | int | CLIENT, SERVER |
| `GetPlayerNetTime( string )` | player | float | CLIENT, SERVER |
| `GetPlayerOrNPCViewForward()` | player or NPC | vector | SERVER |
| `GetPlayerOrNPCViewRight()` | player or NPC | vector | SERVER |
| `GetPlayerOrNPCViewUp()` | player or NPC | vector | SERVER |
| `GetPlayerOrNPCViewVector()` | player or NPC | vector | CLIENT, SERVER |
| `GetPlayerPINPlatformName()` | global | string | UI |
| `GetPlayerPINPlatformName()` | player | string | CLIENT, SERVER |
| `GetPlayerPINTitleId()` | global | string | UI |
| `GetPlayerPINTitleId()` | player | string | CLIENT, SERVER |
| `GetPlayerPlatformName()` | player | string | SERVER |
| `GetPlayerRagdoll()` | player | entity | CLIENT |
| `GetPlayerRequestedClass()` | player | asset | CLIENT, SERVER |
| `GetPlayerRequestedSettings()` | player | asset | CLIENT, SERVER |
| `GetPlayerSettingAsset( string )` | player | asset | CLIENT, SERVER |
| `GetPlayerSettingBool( string )` | player | bool | CLIENT, SERVER |
| `GetPlayerSettingFloat( string )` | player | float | CLIENT, SERVER |
| `GetPlayerSettingInt( string )` | player | int | CLIENT, SERVER |
| `GetPlayerSettings()` | player | asset | CLIENT, SERVER |
| `GetPlayerSettingsBlock()` | player | var | CLIENT, SERVER |
| `GetPlayerSettingsMods()` | player | var | CLIENT, SERVER |
| `GetPlayerSettingsName()` | Titan soul | asset | CLIENT, SERVER |
| `GetPlayerSettingString( string )` | player | string | CLIENT, SERVER |
| `GetPlayerSettingStringAsAsset( string )` | player | asset | CLIENT, SERVER |
| `GetPlayerSettingVector( string )` | player | vector | CLIENT, SERVER |
| `GetPlayerStateStats()` | player | var | SERVER |
| `GetPlayerSubClass()` | player | string | CLIENT, SERVER |
| `GetPlayerUID()` | global | string | UI |
| `GetPlaylistCount()` | global | int | not checked |
| `GetPlaylistDisplayName( string )` | global | string | UI |
| `GetPlaylistGamemodeByIndex( string, int )` | global | string | not checked |
| `GetPlaylistGamemodeByIndexMapByIndex( string, int, int )` | global | string | not checked |
| `GetPlaylistGamemodeByIndexMapsCount( string, int )` | global | int | not checked |
| `GetPlaylistGamemodeByIndexVar( string, int, string )` | global | string | not checked |
| `GetPlaylistGamemodesCount( string )` | global | int | not checked |
| `GetPlaylistMapsCount( string )` | global | int | not checked |
| `GetPlaylistName( int )` | global | string ornull | not checked |
| `GetPlaylistVarBool( string, string, bool )` | global | bool | not checked |
| `GetPlaylistVarFloat( string, string, float )` | global | float | not checked |
| `GetPlaylistVarInt( string, string, int )` | global | int | not checked |
| `GetPlaylistVarOrUseValueOriginal( string, string, string )` | global | string | not checked |
| `GetPlaylistVarOverrideNameByIndex( int )` | global | string | UI |
| `GetPlaylistVarOverridesCount()` | global | int | UI |
| `GetPlaylistVarString( string, string, string )` | global | string | not checked |
| `GetPointAtDistanceAlongPath( array< vector > points, float dist )` | global | var | CLIENT, SERVER |
| `GetPos()` | not checked | var | not checked |
| `GetPoseParameter( int )` | entity with a model | float | SERVER |
| `GetPredictedFirstPersonProxy()` | player | entity | CLIENT, SERVER |
| `GetPreferredDataCenter()` | player | string | SERVER |
| `GetPreviousTrainNode()` | ScriptMoverTrainNode | entity | not checked |
| `GetPrevNPCState()` | NPC | string | SERVER |
| `GetPrevScheduleName()` | NPC | string | SERVER |
| `GetProjectileAbsorbedCount()` | VortexSphere | int | CLIENT |
| `GetProjectileAbsorbedCount()` | vortex sphere | int | SERVER |
| `GetProjectileAllowHeadShots()` | projectile | bool | CLIENT, SERVER |
| `GetProjectileArray()` | global | var | CLIENT, SERVER |
| `GetProjectileArrayEx( string classname, int onSameTeamAsNum, int enemiesOfTeamNum, vector origin, float maxdist )` | global | var | CLIENT, SERVER |
| `GetProjectileCreationTime()` | projectile | float | CLIENT, SERVER |
| `GetProjectileCreationTimeServer()` | projectile | float | CLIENT, SERVER |
| `GetProjectileSpeed()` | projectile | float | CLIENT, SERVER |
| `GetProjectilesPerShot()` | weapon | int | CLIENT, SERVER |
| `GetProjectileWeaponSettingAsset( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProjectileWeaponSettingBool( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProjectileWeaponSettingFloat( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProjectileWeaponSettingInt( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProjectileWeaponSettingString( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProjectileWeaponSettingVector( int eWeaponVar )` | projectile | var | CLIENT, SERVER |
| `GetProScreenFloatValForIndex( int index )` | weapon | float | CLIENT |
| `GetProScreenIntValForIndex( int index )` | weapon | int | CLIENT |
| `GetProScreenOwner()` | weapon | entity | SERVER |
| `GetPublicGameVersion()` | not checked | string | not checked |
| `GetPusher()` | not checked | bool | not checked |
| `GetRadius()` | not checked | float | not checked |
| `GetRank()` | player | int | CLIENT, SERVER |
| `GetRealms()` | not checked | var | not checked |
| `GetRechamberMilestone()` | weapon | int | CLIENT, SERVER |
| `GetRecordedAnimationDuration( var recordedAnim )` | global | var | SERVER |
| `GetRecordedAnimationStartForRefPoint( var recordedAnim, vector refOrg, vector refAng )` | global | var | SERVER |
| `GetReloadMilestoneIndex()` | weapon | int | CLIENT, SERVER |
| `GetRemoteMatchInfo()` | not checked | var | not checked |
| `GetReplayDelay()` | player | float | SERVER |
| `GetRightVector()` | not checked | vector | not checked |
| `GetRodeoDamage()` | weapon | int | CLIENT, SERVER |
| `GetRootMoveParent()` | any entity | entity | SERVER |
| `GetRotation()` | HUD element | float | UI |
| `GetSafeHint()` | NPC | entity | SERVER |
| `GetScreenSize()` | not checked | array< int > | not checked |
| `GetScriptedAnimEventCycleFrac( string, string )` | entity with a model | float | CLIENT, SERVER |
| `GetScriptFlags0()` | weapon | int | CLIENT, SERVER |
| `GetScriptInt0()` | weapon | int | CLIENT, SERVER |
| `GetScriptManagedEntArray( int index )` | not checked | var | not checked |
| `GetScriptManagedEntArrayLen( int )` | not checked | int | not checked |
| `GetScriptManagedEntArrayWithinCenter( int index, int notTeam, vector origin, float dist )` | not checked | var | not checked |
| `GetScriptName()` | not checked | string | not checked |
| `GetScriptPropFlags()` | not checked | int | not checked |
| `GetScriptTime0()` | weapon | float | CLIENT, SERVER |
| `GetSelectedNPC()` | global | entity | SERVER |
| `GetSelectedWeapon( int )` | player or NPC | entity | CLIENT, SERVER |
| `GetSendInputCallbacks()` | player | bool | SERVER |
| `GetSendMovementCallbacks()` | player | bool | SERVER |
| `GetSequence()` | entity with a model | int | CLIENT, SERVER |
| `GetSequenceDuration( string )` | entity with a model | float | CLIENT, SERVER |
| `GetServerWaypointClusters( vector nearbyPos, float maxClusterDist, int minClusterSize, int teamToIgnore )` | not checked | var | not checked |
| `GetSettingModelName()` | NPC | asset | SERVER |
| `GetSettingsArrayElem( var settingsArray, int index )` | not checked | var | not checked |
| `GetSettingsArraySize( var settingsArray )` | not checked | var | not checked |
| `GetSettingsBlockArray( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockAsset( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockBool( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockFloat( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockForAsset( asset settingsAssetName )` | not checked | var | not checked |
| `GetSettingsBlockInt( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockString( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockStringAsAsset( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsBlockVector( var settingsBlock, string fieldName )` | not checked | var | not checked |
| `GetSettingsHeadshotFX()` | player or NPC | asset | SERVER |
| `GetSettingTitle()` | NPC | string | SERVER |
| `GetSharedEnergyCount()` | player or NPC | int | CLIENT, SERVER |
| `GetSharedEnergyRegenDelay()` | player or NPC | float | CLIENT, SERVER |
| `GetSharedEnergyRegenRate()` | player or NPC | float | CLIENT, SERVER |
| `GetSharedEnergyTotal()` | player or NPC | int | CLIENT, SERVER |
| `GetShieldHealth()` | any entity | int | CLIENT, SERVER |
| `GetShieldHealthMax()` | any entity | int | CLIENT, SERVER |
| `GetShotCount()` | weapon | int | CLIENT, SERVER |
| `GetSidearmWeapon()` | player or NPC | entity | CLIENT, SERVER |
| `GetSideForce()` | script mover | float | SERVER |
| `GetSkill()` | player | float | SERVER |
| `GetSkillMU()` | player | float | CLIENT |
| `GetSkitNodeArray_NearHardpoints()` | global | var | SERVER |
| `GetSkitNodeArray_NearPlayers()` | global | var | SERVER |
| `GetSkitNodeArray_NearPos()` | global | var | SERVER |
| `GetSmartAmmoLockType()` | ScriptProp | int | CLIENT, SERVER |
| `GetSmoothedVelocity()` | any entity | vector | SERVER |
| `GetSmoothPositionAtDistance( float )` | not checked | vector | not checked |
| `GetSoundDuration( string )` | not checked | float | not checked |
| `GetSpawnCount()` | not checked | int | not checked |
| `GetSpawnEntityClassName()` | Spawner | string | not checked |
| `GetSpawnEntityKeyValues()` | Spawner | table | not checked |
| `GetSpawner()` | any entity | entity | SERVER |
| `GetSpawnerArrayByClassName( string name )` | global | var | SERVER |
| `GetSpawnerArrayByScriptName( string name )` | global | var | SERVER |
| `GetSpawnerByScriptName( string )` | global | entity | SERVER |
| `GetSpawnerModelName()` | Spawner | asset | not checked |
| `GetSPDifficulty()` | player | int | SERVER |
| `GetSPHighestDifficultyCompleted()` | player | int | SERVER |
| `GetSPLastMission()` | player | int | SERVER |
| `GetSPStartPoint()` | player | int | SERVER |
| `GetSPTitanLoadoutCurrent()` | player | int | SERVER |
| `GetSPTitanLoadoutsSelected()` | player | int | SERVER |
| `GetSPTitanLoadoutsUsed()` | player | int | SERVER |
| `GetSPUnlockedMission()` | player | int | SERVER |
| `GetSquadCentroid()` | NPC | vector | SERVER |
| `GetSquadEnemy()` | NPC | entity | SERVER |
| `GetSquadID()` | any entity | int | CLIENT, SERVER |
| `GetStance()` | not checked | int | not checked |
| `GetStandingHullMax()` | player | vector | SERVER |
| `GetStandingHullMin()` | player | vector | SERVER |
| `GetStandingViewHeight()` | player | float | SERVER |
| `GetSteamAccountStatus()` | global | int | UI |
| `GetSubclass()` | NPC | int | SERVER |
| `GetSuitGrapplePower()` | player | float | CLIENT, SERVER |
| `GetSuitJumpPower()` | player | float | CLIENT, SERVER |
| `GetSuitPower()` | player | float | CLIENT, SERVER |
| `GetSurfacePropForEntity( entity ent )` | global | int | CLIENT, SERVER |
| `GetSurprisedReactionReason()` | NPC | int | SERVER |
| `GetSurvivalArmorType()` | player | int | SERVER |
| `GetSurvivalHelmetType()` | player | int | SERVER |
| `GetSurvivalInt()` | not checked | int | not checked |
| `GetSurvivalLootNearbyPlayer( entity player, float distToCheck, bool traceToPlayer, bool sortByDistToPlayer )` | global | var | CLIENT, SERVER |
| `GetSurvivalLootNearbyPos( vector pos, float distToCheck, bool traceToPos, bool sortByDistToPos )` | not checked | var | not checked |
| `GetSurvivalProperty()` | not checked | int | not checked |
| `GetSustainedDischargeDuration()` | weapon | float | CLIENT, SERVER |
| `GetSustainedDischargeFraction()` | weapon | float | CLIENT, SERVER |
| `GetSustainedDischargePulseFrequency()` | weapon | float | CLIENT, SERVER |
| `GetSustainedDischargeRemainder()` | weapon | float | CLIENT, SERVER |
| `GetSyncedEntity()` | player | entity | CLIENT, SERVER |
| `GetTarget_Deprecated()` | not checked | string | not checked |
| `GetTargetInCrosshairRange()` | player | entity | CLIENT |
| `GetTargetName()` | not checked | string | not checked |
| `GetTasklistCountGoal( int index )` | PlayerTasklist | int | not checked |
| `GetTasklistEntity( int index )` | PlayerTasklist | entity | not checked |
| `GetTeam()` | global | int | UI |
| `GetTeam()` | any entity | int | CLIENT, SERVER |
| `GetTeamEnt( int )` | global | entity | SERVER |
| `GetTeamMemberIndex()` | any entity | int | CLIENT, SERVER |
| `GetTeamMicStatus( string )` | global | int | UI |
| `GetTeamPendingPlayersConnecting( int )` | global | int | not checked |
| `GetTeamPendingPlayersLoading( int )` | global | int | not checked |
| `GetTeamPendingPlayersReserved( int )` | global | int | not checked |
| `GetTeamPlayerCount( int )` | global | int | CLIENT, SERVER |
| `GetTeamSize( int )` | global | int | UI |
| `GetTeamSkill( int )` | global | float | SERVER |
| `GetTeslaLinkFXIdx()` | not checked | int | not checked |
| `GetTeslaTrapEnd()` | not checked | entity | not checked |
| `GetTeslaTrapStart()` | not checked | entity | not checked |
| `GetTextWidth()` | not checked | int | not checked |
| `GetThirdPersonAttackFocus()` | player | vector | CLIENT, SERVER |
| `GetThrower()` | not checked | entity | not checked |
| `GetTimeFirstAttackAfterReacquire()` | NPC | float | SERVER |
| `GetTimeInCockpit()` | not checked | float | not checked |
| `GetTimeLastAcquired( entity ent )` | NPC | float | SERVER |
| `GetTimeSinceLoadStart()` | player | float | SERVER |
| `GetTimeSinceSpawning()` | not checked | float | not checked |
| `GetTimeToProjectileDeath()` | projectile | float | CLIENT, SERVER |
| `GetTitan()` | Titan soul | entity | CLIENT, SERVER |
| `GetTitanArray()` | global | var | CLIENT, SERVER |
| `GetTitanArrayOfEnemies( int team )` | global | var | CLIENT, SERVER |
| `GetTitanArrayOfTeam( int team )` | global | var | CLIENT, SERVER |
| `GetTitanBubbleShieldTime()` | player | float | CLIENT, SERVER |
| `GetTitanBuildTime()` | player | float | CLIENT, SERVER |
| `GetTitanCountForTeam( int team )` | global | int | CLIENT, SERVER |
| `GetTitanDisembarkEnabled()` | player | bool | CLIENT, SERVER |
| `GetTitanEmbarkEnabled()` | player | bool | CLIENT, SERVER |
| `GetTitanSoul()` | player or NPC | entity | CLIENT, SERVER |
| `GetTitanSoulArray()` | global | var | CLIENT, SERVER |
| `GetTitanSoulNetBool( string )` | Titan soul | bool | CLIENT, SERVER |
| `GetTitanSoulNetEnt( string )` | Titan soul | entity | CLIENT, SERVER |
| `GetTitanSoulNetFloat( string )` | Titan soul | float | CLIENT, SERVER |
| `GetTitanSoulNetInt( string )` | Titan soul | int | CLIENT, SERVER |
| `GetTitanSoulNetTime( string )` | Titan soul | float | CLIENT, SERVER |
| `GetTitanTarget( bool, float, float )` | player | entity | CLIENT, SERVER |
| `GetTitle()` | not checked | string | not checked |
| `GetTitleForUI()` | not checked | string | not checked |
| `GetTooltipRui()` | not checked | var | not checked |
| `GetTotalPendingPlayersConnecting()` | global | int | not checked |
| `GetTotalPendingPlayersLoading()` | global | int | not checked |
| `GetTotalPendingPlayersReserved()` | global | int | not checked |
| `GetTouchingEntities()` | not checked | var | not checked |
| `GetTrackEntity()` | player | entity | SERVER |
| `GetTrackEntityDistanceMode()` | player | string | CLIENT, SERVER |
| `GetTrackEntityLookaheadLerpAheadRate()` | player | float | SERVER |
| `GetTrackEntityLookaheadLerpToCenterRate()` | player | float | SERVER |
| `GetTrackEntityLookaheadLowerEntSpeed()` | player | float | SERVER |
| `GetTrackEntityLookaheadMaxAngle()` | player | float | SERVER |
| `GetTrackEntityLookaheadUpperEntSpeed()` | player | float | SERVER |
| `GetTrackEntityMaxPitch()` | player | float | SERVER |
| `GetTrackEntityMaxYaw()` | player | float | SERVER |
| `GetTrackEntityMinPitch()` | player | float | SERVER |
| `GetTrackEntityMinYaw()` | player | float | SERVER |
| `GetTrackEntityOffsetDistance()` | player | float | CLIENT, SERVER |
| `GetTrackEntityOffsetHeight()` | player | float | CLIENT, SERVER |
| `GetTrackEntityPitchLookMode()` | player | string | SERVER |
| `GetTrackEntityShouldViewAnglesFollowTrackedEntity()` | player | bool | SERVER |
| `GetTrackEntitySpringViewToCenterRate()` | player | float | SERVER |
| `GetTrackEntityYawLookMode()` | player | string | SERVER |
| `GetTriggerType()` | not checked | int | not checked |
| `GetTweakLightOrigin()` | TweakLight | vector | not checked |
| `GetUID()` | player | string | SERVER |
| `GetUniqueIdForSettingsAsset( asset settingsAssetName )` | not checked | int | not checked |
| `GetUnixTimestamp()` | not checked | int | not checked |
| `GetUpVector()` | not checked | vector | not checked |
| `GetUsableValue()` | not checked | int | not checked |
| `GetUseEntity()` | player | entity | CLIENT, SERVER |
| `GetUsePromptEntity()` | player | entity | CLIENT |
| `GetUsePromptPosition()` | player | vector | CLIENT |
| `GetUserInfo( string, string )` | not checked | var | not checked |
| `GetValueForKey( string )` | not checked | string | not checked |
| `GetValueForModelKey()` | any entity | asset | CLIENT, SERVER |
| `GetVehicleVelocity()` | PlayerVehicle | vector | CLIENT |
| `GetVehicleVelocity()` | vehicle | vector | SERVER |
| `GetVelocity()` | any entity | vector | CLIENT, SERVER |
| `GetViewEntity()` | global | entity | CLIENT |
| `GetViewForward()` | player | vector | CLIENT, SERVER |
| `GetViewModelArmsAttachment()` | player | entity | CLIENT |
| `GetViewModelEntity()` | player | entity | CLIENT, SERVER |
| `GetViewPunchSqrd()` | player | float | SERVER |
| `GetViewRight()` | player | vector | CLIENT, SERVER |
| `GetViewUp()` | player | vector | CLIENT, SERVER |
| `GetViewVector()` | player | vector | CLIENT, SERVER |
| `GetVisGroupID()` | not checked | int | not checked |
| `GetVoicePackIndex()` | player | int | CLIENT, SERVER |
| `GetWallrunFrictionScale()` | player | float | SERVER |
| `GetWaypointCustomType()` | not checked | string | not checked |
| `GetWaypointEntity( int index )` | PlayerWaypoint | entity | not checked |
| `GetWaypointFloat( int index )` | not checked | float | not checked |
| `GetWaypointGametime( int index )` | not checked | float | not checked |
| `GetWaypointInt( int index )` | not checked | int | not checked |
| `GetWaypointString( int index )` | not checked | string | not checked |
| `GetWaypointType()` | not checked | int | not checked |
| `GetWaypointVector( int index )` | not checked | vector | not checked |
| `GetWeaponActivity()` | weapon | int | CLIENT, SERVER |
| `GetWeaponAmmoPoolType()` | weapon | int | CLIENT, SERVER |
| `GetWeaponArray( bool onlyNotOwned )` | global | var | SERVER |
| `GetWeaponBurstFireCount()` | weapon | int | CLIENT, SERVER |
| `GetWeaponChargeEnergyCost()` | weapon | int | CLIENT, SERVER |
| `GetWeaponChargeFraction()` | weapon | float | CLIENT, SERVER |
| `GetWeaponChargeLevel()` | weapon | int | CLIENT, SERVER |
| `GetWeaponChargeLevelMax()` | weapon | int | CLIENT, SERVER |
| `GetWeaponChargeTime()` | weapon | float | CLIENT, SERVER |
| `GetWeaponChargeTimeRemaining()` | weapon | float | CLIENT, SERVER |
| `GetWeaponCharmIndex()` | weapon | int | CLIENT, SERVER |
| `GetWeaponClass()` | weapon | string | CLIENT, SERVER |
| `GetWeaponClassName()` | weapon | string | CLIENT, SERVER |
| `GetWeaponCurrentEnergyCost()` | weapon | int | CLIENT, SERVER |
| `GetWeaponDamageFlags()` | weapon | int | CLIENT, SERVER |
| `GetWeaponDamageForce()` | weapon | float | CLIENT, SERVER |
| `GetWeaponDefaultEnergyCost( int )` | weapon | int | CLIENT, SERVER |
| `GetWeaponDescription()` | weapon | string ornull | CLIENT, SERVER |
| `GetWeaponDisableFlags()` | player or NPC | int | CLIENT, SERVER |
| `GetWeaponExplosionDamageFlags()` | weapon | int | CLIENT, SERVER |
| `GetWeaponInfoFileKeyField( string )` | weapon | var | CLIENT, SERVER |
| `GetWeaponInfoFileKeyField_Global( string, string )` | global | var | SERVER, UI |
| `GetWeaponInfoFileKeyField_WithMods_Global( string weaponName, array< string > modArray, string key )` | global | var | SERVER, UI |
| `GetWeaponInfoFileKeyFieldAsset( string key )` | weapon | asset | CLIENT, SERVER |
| `GetWeaponInfoFileKeyFieldAsset_Global( string weaponname, string key )` | global | asset | SERVER, UI |
| `GetWeaponInfoFileKeyFieldAsset_WithMods_Global( string weaponName, array< string > modArray, string key )` | global | asset | SERVER, UI |
| `GetWeaponModBitField()` | PropSurvival | int | CLIENT, SERVER |
| `GetWeaponMods()` | PropSurvival | var | CLIENT, SERVER |
| `GetWeaponMods_Global( string weaponName )` | global | array< string > | SERVER, UI |
| `GetWeaponName()` | PropSurvival | string | CLIENT, SERVER |
| `GetWeaponOwner()` | weapon | entity | CLIENT, SERVER |
| `GetWeaponPrimaryAmmoCount( int )` | weapon | int | CLIENT, SERVER |
| `GetWeaponPrimaryAmmoCountMax( int )` | weapon | int | CLIENT, SERVER |
| `GetWeaponPrimaryClipCount()` | weapon | int | CLIENT, SERVER |
| `GetWeaponPrimaryClipCountMax()` | weapon | int | CLIENT, SERVER |
| `GetWeaponPrintName()` | weapon | string ornull | CLIENT, SERVER |
| `GetWeaponReadyHint()` | weapon | string | CLIENT, SERVER |
| `GetWeaponReadyMsg()` | weapon | string | CLIENT, SERVER |
| `GetWeaponReadyToFireProgress()` | weapon | float | CLIENT, SERVER |
| `GetWeaponSettingAsset( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingBool( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingEnum( int eWeaponVar, table enumType )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingFloat( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingInt( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingString( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponSettingVector( int eWeaponVar )` | weapon | var | CLIENT, SERVER |
| `GetWeaponShieldScale()` | weapon | float | CLIENT, SERVER |
| `GetWeaponSource()` | projectile | entity | CLIENT, SERVER |
| `GetWeaponType()` | weapon | int | CLIENT, SERVER |
| `GetWeaponTypeFlags()` | weapon | int | CLIENT, SERVER |
| `GetWeaponUtilityEntity()` | weapon | entity | CLIENT, SERVER |
| `GetWeaponViewmodel()` | weapon | entity | CLIENT, SERVER |
| `GetWeaponZoomFOV()` | weapon | float | CLIENT, SERVER |
| `GetWidth()` | not checked | int | not checked |
| `GetWorldDirectionFor2DPoint( int, int )` | not checked | vector | not checked |
| `GetWorldSpaceCenter()` | not checked | vector | not checked |
| `GetX()` | not checked | int | not checked |
| `GetXP()` | player | int | CLIENT, SERVER |
| `GetXPRate()` | player | float | SERVER |
| `GetY()` | not checked | int | not checked |
| `GetYawRate()` | not checked | float | not checked |
| `GetZoomFrac()` | player | float | CLIENT, SERVER |
| `GfxDesaturate( bool )` | not checked | void | not checked |
| `Gib( vector impulseforce )` | entity with a model | void | SERVER |
| `GiveExistingOffhandWeapon( entity, int )` | player or NPC | void | SERVER |
| `GiveExistingWeapon( entity )` | player or NPC | void | SERVER |
| `GiveOffhandWeapon( string weaponName, int slotIndex, array< string > mods = null )` | player or NPC | var | SERVER |
| `GivePassive( int )` | player | void | SERVER |
| `GiveWeapon( string weaponname, int inventorySlot, array< string > mods = null, bool doFirstDeploy = true )` | player or NPC | var | SERVER |
| `GiveWeapon_NoDeploy( string weaponname, int inventorySlot, array< string > mods = null, bool doFirstDeploy = true )` | player | var | SERVER |
| `Graph( float, float, float, float, float )` | not checked | float | not checked |
| `GraphCapped( float, float, float, float, float )` | not checked | float | not checked |
| `GraphCappedVector( float, float, float, vector, vector )` | not checked | vector | not checked |
| `Grapple( vector )` | player | bool | CLIENT, SERVER |
| `GrappleAutoAim_AddTarget( entity target )` | global | void | SERVER |
| `GrappleAutoAim_FindTarget( entity player )` | global | entity | SERVER |
| `GrappleAutoAim_IsTarget( entity target )` | global | bool | SERVER |
| `GrappleAutoAim_RemoveTarget( entity target )` | global | void | SERVER |
| `GrappleDetach()` | player | void | CLIENT, SERVER |
| `GrappleNPC( vector )` | NPC_Titan | bool | SERVER |
| `GrenadeExplode( vector )` | BaseGrenade | void | CLIENT, SERVER |
| `GrenadeHasIgnited()` | BaseGrenade | bool | CLIENT, SERVER |
| `GrenadeIgnite()` | BaseGrenade | void | CLIENT, SERVER |
| `GRX_CraftItem( int queryScriptId, int itemIdx )` | not checked | var | not checked |
| `GRX_GetConsumableCount( int itemIdx )` | not checked | var | not checked |
| `GRX_GetPackCount( int itemIdx )` | not checked | var | not checked |
| `GRX_GetUserInfo()` | not checked | var | not checked |
| `GRX_HasItem( int itemIdx )` | not checked | var | not checked |
| `GRX_OpenPack( int queryScriptId, int itemIdx )` | not checked | var | not checked |
| `GRX_PurchaseStoreOffer( int queryScriptId, int queryGoal, int purchaseQuantity, array< int > itemIdx, array< int > GRX_CURRENCY_ )` | not checked | var | not checked |
| `GRX_RegisterItem( string itemAlias, int GRX_ITEMFLAVORMODE_ )` | not checked | var | not checked |

## H

| Function | On | Gives back | VM |
|---|---|---|---|
| `HasAISettings()` | NPC | bool | SERVER |
| `HasBadReputation()` | player | bool | CLIENT, SERVER |
| `HasChild( string )` | HUD element | bool | UI |
| `HasClassMod( string )` | player | bool | CLIENT, SERVER |
| `HasEntitlement( int )` | player | bool | SERVER |
| `HasGibModel()` | any entity | bool | CLIENT, SERVER |
| `HasGrapple()` | player | bool | CLIENT, SERVER |
| `HasKey( string )` | not checked | bool | not checked |
| `HasMic()` | player | bool | CLIENT |
| `HasMod( string )` | weapon | bool | CLIENT, SERVER |
| `HasNonFullyInstalledAssetsLoaded()` | not checked | bool | not checked |
| `HasPassive( int )` | player | bool | CLIENT, SERVER |
| `HasPredictiveHideForPickup()` | not checked | bool | not checked |
| `HasPusherAncestor()` | not checked | bool | not checked |
| `HasSilencer()` | weapon | bool | CLIENT, SERVER |
| `HasThirdPersonAttackFocus()` | player | bool | CLIENT, SERVER |
| `HasUsePrompt()` | player | bool | CLIENT |
| `HasValidTitan()` | Titan soul | bool | CLIENT, SERVER |
| `HasWeaponMod( string )` | projectile | bool | SERVER |
| `Hide()` | not checked | void | not checked |
| `HideCrosshairNames()` | player | void | CLIENT |
| `HideFirstPersonProxy()` | not checked | void | not checked |
| `HideGameCursor()` | not checked | void | not checked |
| `HideOverTime( duration, [interpolator] )` | not checked | void | not checked |
| `HidePlayer()` | player | void | SERVER |
| `HidePlayerHint( string )` | global | void | not checked |
| `HideTooltipRui()` | not checked | void | not checked |
| `HideVideos( int )` | not checked | void | not checked |
| `HideWeapon()` | weapon | void | CLIENT |
| `Highlight_Enable()` | not checked | void | not checked |
| `Highlight_GetCurrentContext()` | not checked | int | not checked |
| `Highlight_GetCurrentInsideOpacity()` | not checked | float | not checked |
| `Highlight_GetCurrentOutlineOpacity()` | not checked | float | not checked |
| `Highlight_GetInheritHighlight()` | not checked | bool | not checked |
| `Highlight_GetInsideFunction( int )` | not checked | int | not checked |
| `Highlight_GetNearFadeDist()` | not checked | float | not checked |
| `Highlight_GetOutlineFunction( int )` | not checked | int | not checked |
| `Highlight_GetOutlineRadius( int )` | not checked | float | not checked |
| `Highlight_GetParam( int, int )` | not checked | vector | not checked |
| `Highlight_GetState( int )` | not checked | int | not checked |
| `Highlight_HideInside( float )` | not checked | void | not checked |
| `Highlight_HideOutline( float )` | not checked | void | not checked |
| `Highlight_IsAfterPostProcess( int )` | not checked | bool | not checked |
| `Highlight_IsEntityVisible( int )` | any entity | bool | CLIENT, SERVER |
| `Highlight_PopPingedState()` | not checked | void | not checked |
| `Highlight_PushPingedState()` | not checked | void | not checked |
| `Highlight_ResetFlags()` | not checked | void | not checked |
| `Highlight_SetCurrentContext( int )` | not checked | void | not checked |
| `Highlight_SetFadeInTime( float )` | not checked | void | not checked |
| `Highlight_SetFadeOutTime( float )` | not checked | void | not checked |
| `Highlight_SetFarFadeDist( float )` | not checked | void | not checked |
| `Highlight_SetFlag( int, bool )` | not checked | void | not checked |
| `Highlight_SetFunctions( int, int, bool, int, float, int, bool )` | not checked | void | not checked |
| `Highlight_SetInheritHighlight( bool )` | not checked | void | not checked |
| `Highlight_SetLifeTime( float )` | not checked | void | not checked |
| `Highlight_SetNearFadeDist( float )` | not checked | void | not checked |
| `Highlight_SetParam( int, int, vector )` | not checked | void | not checked |
| `Highlight_SetVisibilityType( int )` | any entity | void | CLIENT |
| `Highlight_ShowInside( float )` | not checked | void | not checked |
| `Highlight_ShowOutline( float )` | not checked | void | not checked |
| `Highlight_StartOn()` | not checked | void | not checked |
| `HighlightDisableForTeam( int )` | any entity | void | CLIENT, SERVER |
| `HighlightEnableForTeam( int )` | any entity | void | CLIENT, SERVER |
| `HighlightSetTeamBitField( int )` | any entity | void | CLIENT, SERVER |
| `HolsterWeapon()` | player | void | CLIENT, SERVER |
| `Hud_AddEventHandler( var, int, var )` | not checked | void | not checked |
| `Hud_AddKeyPressHandler( var hudelem, bool functionref( var hudelem, int keyId, bool isDown ) handlerFunc )` | not checked | void | not checked |
| `Hud_ClearPulsate( var )` | not checked | void | not checked |
| `Hud_DialogList_AddListItem( var, string, string )` | not checked | void | not checked |
| `Hud_EnableAutoText( var )` | not checked | void | not checked |
| `Hud_EnableKeyBindingIcons( var )` | not checked | void | not checked |
| `Hud_FadeOverTime( a, duration, [interpolator] )` | not checked | void | not checked |
| `Hud_FadeOverTimeDelayed( a, duration, delay, [interpolator] )` | not checked | void | not checked |
| `Hud_GetAbsPos( var )` | not checked | var | not checked |
| `Hud_GetAbsX( var )` | not checked | int | not checked |
| `Hud_GetAbsY( var )` | not checked | int | not checked |
| `Hud_GetAlpha( var )` | not checked | int | not checked |
| `Hud_GetBaseAlpha( var )` | not checked | int | not checked |
| `Hud_GetBaseHeight( var )` | not checked | int | not checked |
| `Hud_GetBasePos( var )` | not checked | var | not checked |
| `Hud_GetBaseSize( var )` | not checked | var | not checked |
| `Hud_GetBaseWidth( var )` | not checked | int | not checked |
| `Hud_GetBaseX( var )` | not checked | int | not checked |
| `Hud_GetBaseY( var )` | not checked | int | not checked |
| `Hud_GetChild( var, string )` | not checked | var | not checked |
| `Hud_GetDialogListItemCount( var )` | not checked | int | not checked |
| `Hud_GetHeight( var )` | not checked | int | not checked |
| `Hud_GetHudName( var )` | not checked | string | not checked |
| `Hud_GetPanelAlpha( var )` | not checked | int | not checked |
| `Hud_GetParent( var )` | not checked | var | not checked |
| `Hud_GetParentRelativePos( var )` | not checked | var | not checked |
| `Hud_GetPos( var )` | not checked | var | not checked |
| `Hud_GetRui( var hudElem )` | not checked | var | not checked |
| `Hud_GetScriptID( var )` | not checked | string | not checked |
| `Hud_GetSize( var )` | not checked | var | not checked |
| `Hud_GetTextWidth( var )` | not checked | int | not checked |
| `Hud_GetUTF8Text( var )` | not checked | string | not checked |
| `Hud_GetWidth( var )` | not checked | int | not checked |
| `Hud_GetX( var )` | not checked | int | not checked |
| `Hud_GetY( var )` | not checked | int | not checked |
| `Hud_HasChild( var, string )` | not checked | bool | not checked |
| `Hud_Hide( var )` | not checked | void | not checked |
| `Hud_HideOverTime( duration, [interpolator] )` | not checked | void | not checked |
| `Hud_InitGridButtons( var hudelem, int )` | not checked | void | not checked |
| `Hud_InitGridButtonsDetailed( var hudelem, int, int, int )` | not checked | void | not checked |
| `Hud_IsAutoText( var )` | not checked | bool | not checked |
| `Hud_IsEnabled( var )` | not checked | bool | not checked |
| `Hud_IsFocused( var )` | not checked | bool | not checked |
| `Hud_IsLabel( var )` | not checked | bool | not checked |
| `Hud_IsLocked( var )` | not checked | bool | not checked |
| `Hud_IsRuiPanel( var )` | not checked | bool | not checked |
| `Hud_IsSelected( var )` | not checked | bool | not checked |
| `Hud_IsVisible( var )` | not checked | bool | not checked |
| `Hud_MoveOverTime( x, y, duration, [interpolator] )` | not checked | void | not checked |
| `Hud_OffsetX( var, int )` | not checked | void | not checked |
| `Hud_RemoveEventHandler( var, int, var )` | not checked | void | not checked |
| `Hud_ReturnToBaseColor( var )` | not checked | void | not checked |
| `Hud_ReturnToBasePos( var )` | not checked | void | not checked |
| `Hud_ReturnToBasePosOverTime( var, float, int )` | not checked | void | not checked |
| `Hud_ReturnToBaseSize( var )` | not checked | void | not checked |
| `Hud_ScaleOverTime( wScale, hScale, duration, [interpolator] )` | not checked | void | not checked |
| `Hud_ScrollToItemIndex( var hudelem, int )` | not checked | void | not checked |
| `Hud_SetAboveBlur( var, bool )` | not checked | void | not checked |
| `Hud_SetADSFade( var, float, float, float, float )` | global | void | not checked |
| `Hud_SetAlpha( var, int )` | not checked | void | not checked |
| `Hud_SetAutoText( var, string, int, float )` | not checked | void | not checked |
| `Hud_SetBaseColor( var, int, int, int, int )` | not checked | void | not checked |
| `Hud_SetBasePos( var, int, int )` | not checked | void | not checked |
| `Hud_SetBaseSize( var, int, int )` | not checked | void | not checked |
| `Hud_SetClampToScreen( var, int )` | not checked | void | not checked |
| `Hud_SetColor( var, var, var, var, var, var )` | not checked | void | not checked |
| `Hud_SetColorBG( var, var, var, var, var, var )` | not checked | void | not checked |
| `Hud_SetCommandHandler( var, var )` | not checked | void | not checked |
| `Hud_SetDistanceFade( var, float, float, float, float )` | not checked | void | not checked |
| `Hud_SetEnabled( var, bool )` | not checked | void | not checked |
| `Hud_SetEntity( var, entity, vector, float, float )` | not checked | void | not checked |
| `Hud_SetEntityOverhead( var, entity, vector, float, float )` | not checked | void | not checked |
| `Hud_SetFocused( var )` | not checked | bool | not checked |
| `Hud_SetFOVFade( var, float, float, float, float )` | not checked | void | not checked |
| `Hud_SetHeight( var, int )` | not checked | void | not checked |
| `Hud_SetImage( var hudelem, asset )` | not checked | void | not checked |
| `Hud_SetLocked( var, bool )` | not checked | void | not checked |
| `Hud_SetNavDown( var, var )` | not checked | void | not checked |
| `Hud_SetNavLeft( var, var )` | not checked | void | not checked |
| `Hud_SetNavRight( var, var )` | not checked | void | not checked |
| `Hud_SetNavUp( var, var )` | not checked | void | not checked |
| `Hud_SetNew( var, bool )` | not checked | void | not checked |
| `Hud_SetOrigin( var, vector )` | not checked | void | not checked |
| `Hud_SetPanelAlpha( var, int )` | not checked | void | not checked |
| `Hud_SetPinSibling( var, string )` | not checked | void | not checked |
| `Hud_SetPos( var, int, int )` | not checked | void | not checked |
| `Hud_SetPulsate( var, float, float, float )` | not checked | void | not checked |
| `Hud_SetRotation( var, float )` | not checked | void | not checked |
| `Hud_SetScale( var, float, float )` | not checked | void | not checked |
| `Hud_SetSelected( var, bool )` | not checked | void | not checked |
| `Hud_SetSize( var, int, int )` | not checked | void | not checked |
| `Hud_SetText( index, string, [param1, param2, param3...] )` | not checked | void | not checked |
| `Hud_SetTextTypeWriter( var, string, float )` | not checked | void | not checked |
| `Hud_SetVisible( var, bool )` | not checked | void | not checked |
| `Hud_SetWidth( var, int )` | not checked | void | not checked |
| `Hud_SetWorldSpaceScale( var, float, float, float, float )` | not checked | void | not checked |
| `Hud_SetX( var, int )` | not checked | void | not checked |
| `Hud_SetY( var, int )` | not checked | void | not checked |
| `Hud_SetYOverTime( y, duration, [interpolator] )` | not checked | void | not checked |
| `Hud_SetZ( var, int )` | not checked | void | not checked |
| `Hud_Show( var )` | not checked | void | not checked |
| `Hud_StartMessageMode( var )` | not checked | void | not checked |
| `Hud_StopMessageMode( var )` | not checked | void | not checked |
| `Hud_UpdateVisibility( var )` | not checked | void | not checked |
| `HudChat_ClearTextFromAllChatPanels()` | not checked | void | not checked |
| `HudChat_HasAnyMessageModeStoppedRecently()` | not checked | bool | not checked |
| `HudElement( string )` | not checked | var | not checked |
| `HudInput_PopContext()` | not checked | void | not checked |
| `HudInput_PushContext( HudInputContext context )` | not checked | var | not checked |

## I

| Function | On | Gives back | VM |
|---|---|---|---|
| `IgnoreEntityForMovementUntilNotTouching( entity )` | player | void | SERVER |
| `IgnoresPlayers()` | PhysicsProp | bool | SERVER |
| `InitDLCStore()` | not checked | void | not checked |
| `InitFollowBehavior( entity, int )` | NPC | void | SERVER |
| `InitGridButtons( int numButtons )` | HUD element | void | not checked |
| `InitGridButtonsDetailed( int numButtons, int rows, int cols )` | HUD element | void | not checked |
| `InitMagnetic( float, string )` | not checked | void | not checked |
| `InitMissileExpandContract( vector, vector, float, float, float, float, vector, bool )` | missile | void | CLIENT, SERVER |
| `InitMissileForRandomDrift( vector, vector, float, float, float, float, float, float, float )` | missile | void | CLIENT, SERVER |
| `InitMissileForRandomDriftFromWeaponSettings( vector, vector )` | missile | void | CLIENT, SERVER |
| `InitMissileSpiral( vector, vector, int, bool, bool )` | missile | void | CLIENT, SERVER |
| `InitSquadAssaultInterupt()` | NPC | void | SERVER |
| `InPartyChat()` | player | bool | CLIENT |
| `InPrediction()` | not checked | bool | not checked |
| `InputGetAxis( int )` | global | float | not checked |
| `InputIsButtonDown( int )` | global | bool | not checked |
| `Interpolate( startTime, moveTime, easeIn, easeOut )` | not checked | float | not checked |
| `IsActivityModifierActive( int )` | NPC | bool | SERVER |
| `IsAllowedToAttachZiplines( entity )` | global | bool | CLIENT, SERVER |
| `IsAtShootingCoverHint()` | NPC | bool | SERVER |
| `IsAutoSprintForced()` | global | bool | UI |
| `IsAutoText()` | not checked | bool | not checked |
| `IsBoosting()` | player | bool | CLIENT, SERVER |
| `IsBot()` | player | bool | CLIENT, SERVER |
| `IsBreakableGlass()` | not checked | bool | not checked |
| `IsBTLoadoutUnlocked( int loadoutIndex )` | global | bool | CLIENT, SERVER, UI |
| `IsBuddhaMode()` | player | bool | SERVER |
| `IsBurstFireInProgress()` | weapon | bool | CLIENT, SERVER |
| `IsChargeWeapon()` | weapon | bool | CLIENT, SERVER |
| `IsChatroomMuted()` | global | bool | UI |
| `IsChild( entity )` | any entity | bool | SERVER |
| `IsClassModAvailableForPlayerSetting( string, string )` | player | bool | CLIENT, SERVER |
| `IsClient()` | not checked | bool | not checked |
| `IsClientOnly()` | not checked | bool | not checked |
| `IsCloaked( bool )` | not checked | bool | not checked |
| `IsConnected()` | not checked | bool | not checked |
| `IsConnectionWiFi()` | player | int | SERVER |
| `IsControllerModeActive()` | not checked | bool | not checked |
| `IsCooldownPending()` | weapon | bool | CLIENT, SERVER |
| `IsCriticalHit( entity, entity, int, int, int )` | not checked | bool | not checked |
| `IsCrouched()` | player | bool | CLIENT, SERVER |
| `IsCrouching()` | NPC | bool | SERVER |
| `IsDatacenterMatchmakingOk()` | global | int | UI |
| `IsDeferredTraceFinished( var deferredTrace )` | global | var | CLIENT |
| `IsDiscarding()` | weapon | bool | CLIENT, SERVER |
| `IsDischarging()` | weapon | bool | CLIENT, SERVER |
| `IsDissolving()` | not checked | bool | not checked |
| `IsDLCStoreInitialized()` | not checked | bool | not checked |
| `IsDodging()` | player | bool | CLIENT, SERVER |
| `IsDoomed()` | not checked | bool | not checked |
| `IsDoorOpen()` | not checked | bool | not checked |
| `IsDoubleJumping()` | player | bool | CLIENT, SERVER |
| `IsDownloadedFileReadyForPakLoad( string rpakName )` | not checked | bool | not checked |
| `IsEAAccessMember( entity )` | not checked | bool | not checked |
| `IsEjecting()` | not checked | bool | not checked |
| `IsEnemyTeam( int teamNumber, int otherTeam )` | global | bool | CLIENT, SERVER |
| `IsEntAlive()` | any entity | bool | CLIENT, SERVER |
| `IsFirstTimePredicted()` | not checked | bool | not checked |
| `IsForceRelease()` | weapon | bool | CLIENT, SERVER |
| `IsForceReleaseFromServer()` | weapon | bool | SERVER |
| `IsFreeSpace( vector )` | player | bool | SERVER |
| `IsFriendlyTeam( int teamNumber, int otherTeam )` | global | bool | CLIENT, SERVER |
| `IsFrozen()` | NPC | bool | SERVER |
| `IsFullyConnected()` | not checked | bool | not checked |
| `IsFuncBrush()` | not checked | bool | not checked |
| `IsGameFromReload()` | global | bool | CLIENT, SERVER |
| `IsGamepadEnabled()` | not checked | bool | not checked |
| `IsGamepadPS4()` | not checked | bool | not checked |
| `IsGliding()` | player | bool | CLIENT, SERVER |
| `IsGodMode()` | player | bool | SERVER |
| `IsGrappleActive()` | player | bool | CLIENT, SERVER |
| `IsGrappleAttached()` | player | bool | CLIENT, SERVER |
| `IsGrapplePulling()` | player | bool | CLIENT, SERVER |
| `IsGrapplingZipline()` | player | bool | CLIENT, SERVER |
| `IsHeavyWeightEntityFromEncodedEHandle( int )` | global | bool | CLIENT |
| `IsHidden()` | not checked | bool | not checked |
| `IsHighlightEnabledForTeam( int )` | any entity | bool | CLIENT, SERVER |
| `IsHologram()` | not checked | bool | not checked |
| `IsHoverEnabled()` | player | bool | CLIENT, SERVER |
| `IsHovering()` | player | bool | CLIENT, SERVER |
| `IsHoverTankMover( entity )` | global | bool | SERVER |
| `IsHuman()` | not checked | bool | not checked |
| `IsHumanSized( entity )` | not checked | bool | not checked |
| `IsIgnoredByAimAssist()` | any entity | bool | CLIENT |
| `IsInAirSlowMo()` | player | bool | CLIENT, SERVER |
| `IsInCooldown()` | weapon | bool | CLIENT, SERVER |
| `IsInCustomActivity()` | weapon | bool | CLIENT, SERVER |
| `IsInOverviewMode()` | global | bool | CLIENT |
| `IsInputCommandHeld( int )` | player | bool | CLIENT, SERVER |
| `IsInputCommandPressed( int )` | player | bool | CLIENT, SERVER |
| `IsInputCommandReleased( int )` | player | bool | CLIENT, SERVER |
| `IsInRealm( int realmIndex )` | not checked | bool | not checked |
| `IsInterruptable()` | NPC | bool | SERVER |
| `IsInThirdPersonReplay()` | player | bool | CLIENT |
| `IsInventoryOpen()` | player | bool | CLIENT, SERVER |
| `IsInvulnerable()` | not checked | bool | not checked |
| `IsJetpack()` | player | bool | SERVER |
| `IsJetWakeFXEnabled()` | not checked | bool | not checked |
| `IsLeviathanMover( entity )` | global | bool | SERVER |
| `IsLinkedToEnt( entity )` | not checked | bool | not checked |
| `IsLoadoutPickup()` | weapon | bool | CLIENT, SERVER |
| `IsLocalClientPlayer( entity )` | global | bool | CLIENT |
| `IsLocalViewPlayer( entity )` | global | bool | CLIENT |
| `IsLocked()` | not checked | bool | not checked |
| `IsMagneticTarget( entity )` | not checked | bool | not checked |
| `IsMantling()` | player | bool | CLIENT, SERVER |
| `IsMarkedForDeletion()` | not checked | bool | not checked |
| `IsMatchmakingServer()` | global | bool | SERVER |
| `IsMechanical()` | not checked | bool | not checked |
| `IsMountingZipline()` | player | bool | CLIENT, SERVER |
| `IsNetOptimized()` | weapon | bool | CLIENT, SERVER |
| `IsNoclipping()` | player | bool | SERVER |
| `IsNonCombatAI()` | NPC | bool | CLIENT, SERVER |
| `IsNPC()` | any entity | bool | CLIENT, SERVER |
| `IsObserver()` | player | bool | CLIENT, SERVER |
| `IsOccupied()` | not checked | bool | not checked |
| `IsOnGround()` | any entity | bool | CLIENT, SERVER |
| `IsOverheated()` | weapon | bool | CLIENT, SERVER |
| `IsPartyLeader()` | player | bool | CLIENT |
| `IsPartyMember( entity )` | not checked | bool | not checked |
| `IsPersistenceAvailable()` | not checked | bool | not checked |
| `IsPhaseShifted()` | not checked | bool | not checked |
| `IsPhaseShiftedOrPending()` | player or NPC | bool | CLIENT, SERVER |
| `IsPlayback()` | player | bool | CLIENT, SERVER |
| `IsPlayer()` | any entity | bool | CLIENT, SERVER |
| `IsPlayerDecoy()` | any entity | bool | CLIENT, SERVER |
| `IsPlayerInVehicle( entity )` | PlayerVehicle | bool | CLIENT |
| `IsPlayerInVehicle( entity )` | vehicle | bool | SERVER |
| `IsPlayerSafeFromNPCs( entity )` | global | bool | SERVER |
| `IsPlayerSafeFromProjectiles( entity, vector )` | global | bool | SERVER |
| `IsPlayerTextMutedForUID( string )` | global | bool | CLIENT, UI |
| `IsPlayerVoiceMutedForUID( string )` | global | bool | CLIENT, UI |
| `IsPlayingDemo()` | not checked | bool | not checked |
| `IsPlayingFirstAndThirdPersonAnimation( entity )` | global | bool | CLIENT, SERVER |
| `IsPlayingFirstPersonAnimation( entity )` | global | bool | CLIENT, SERVER |
| `IsPlayingParentedFirstAndThirdPersonAnimation( entity )` | global | bool | CLIENT, SERVER |
| `IsPlayingRanked()` | player | bool | CLIENT, SERVER |
| `IsPlayingThirdPersonAnimation( entity )` | global | bool | SERVER |
| `IsPlayingVideo( string )` | not checked | bool | not checked |
| `IsPredictedProjectile()` | any entity | bool | CLIENT |
| `IsPredicting()` | player | bool | SERVER |
| `IsPrivateMatch()` | not checked | bool | not checked |
| `IsProjectile()` | any entity | bool | CLIENT, SERVER |
| `IsPvELoadingForcedOn()` | not checked | bool | not checked |
| `IsReadyToFire()` | weapon | bool | CLIENT, SERVER |
| `IsReloading()` | weapon | bool | CLIENT, SERVER |
| `IsRenderingWithViewModels()` | any entity | bool | CLIENT, SERVER |
| `IsReplay()` | player | bool | SERVER |
| `IsReplayRoundWinning()` | not checked | bool | not checked |
| `IsRopeZipline()` | any entity | bool | CLIENT |
| `IsScriptMenuOn()` | player | bool | CLIENT |
| `IsSecondaryAttack()` | NPC | bool | SERVER |
| `IsSendingDatacenterPings()` | not checked | bool | not checked |
| `IsSequenceFinished()` | entity with a model | bool | CLIENT, SERVER |
| `IsServer()` | not checked | bool | not checked |
| `IsShadowForm()` | player | bool | CLIENT, SERVER |
| `IsSliding()` | player | bool | CLIENT, SERVER |
| `IsSoftenedLocale()` | not checked | bool | not checked |
| `IsSolid()` | any entity | bool | SERVER |
| `IsSoundStillPlaying( var soundSignalingHandle )` | not checked | var | not checked |
| `IsSprinting()` | player | bool | CLIENT, SERVER |
| `IsStanding()` | player | bool | CLIENT, SERVER |
| `IsSustainedDischargeWeapon()` | weapon | bool | CLIENT, SERVER |
| `IsSustainedLaserWeapon()` | weapon | bool | CLIENT, SERVER |
| `IsSwitching( int )` | player or NPC | bool | CLIENT, SERVER |
| `IsTalking()` | player | bool | CLIENT |
| `IsTeamCivil( int teamNum )` | global | bool | CLIENT, SERVER |
| `IsTeamRabid( int teamNum )` | global | bool | CLIENT, SERVER |
| `IsTeslaTrapObstructed()` | not checked | bool | not checked |
| `IsTestMap()` | not checked | bool | not checked |
| `IsTextMuted()` | player | bool | CLIENT |
| `IsThirdPersonObserver()` | player | bool | CLIENT |
| `IsThirdPersonShoulderModeOn()` | player | bool | CLIENT, SERVER |
| `IsTitan()` | any entity | bool | CLIENT, SERVER |
| `IsTossWeapon()` | weapon | bool | CLIENT, SERVER |
| `IsTouched()` | not checked | bool | not checked |
| `IsTouching( entity )` | not checked | bool | not checked |
| `IsTraversing()` | player | bool | CLIENT, SERVER |
| `IsTurret( entity )` | not checked | bool | not checked |
| `IsUISoundStillPlaying( var soundSignalingHandle )` | not checked | var | not checked |
| `IsUserCommandButtonHeld( int )` | player | bool | CLIENT |
| `IsUsingDoomedAnims()` | entity with a model | bool | SERVER |
| `IsUsingOffhandWeapon( int )` | player or NPC | bool | CLIENT, SERVER |
| `IsValidAIMeleeTarget()` | any entity | bool | SERVER |
| `IsValidHealthBarTarget()` | NPC | bool | SERVER |
| `IsValidTetherID( int )` | player or NPC | bool | SERVER |
| `IsViewModel()` | entity with a model | bool | CLIENT |
| `IsVisible()` | not checked | bool | not checked |
| `IsVisibleToEnemies( int )` | not checked | bool | not checked |
| `IsVoiceMuted()` | player | bool | CLIENT |
| `IsWallHanging()` | player | bool | CLIENT, SERVER |
| `IsWallRunning()` | player | bool | CLIENT, SERVER |
| `IsWatchingKillReplay()` | global | bool | CLIENT |
| `IsWatchingKillReplay()` | player | bool | SERVER |
| `IsWatchingSpecReplay()` | player | bool | SERVER |
| `IsWatchingThirdPersonKillReplay()` | global | bool | CLIENT |
| `IsWeaponAdsButtonPressed()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponChangeLocked()` | player | bool | SERVER |
| `IsWeaponCharging()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponInAds()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponMelee()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponOffhand()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponRegenDraining()` | weapon | bool | CLIENT, SERVER |
| `IsWeaponSlotDisabled( int )` | player or NPC | bool | CLIENT, SERVER |
| `IsWorld()` | not checked | bool | not checked |
| `IsWorldSpacePlayerEyeAngles()` | player | bool | SERVER |
| `IsZipline()` | any entity | bool | CLIENT, SERVER |
| `IsZiplining()` | player | bool | CLIENT, SERVER |
| `IsZipliningInReverse()` | player | bool | CLIENT, SERVER |

## J

| Function | On | Gives back | VM |
|---|---|---|---|
| `JoinUserParty( string, string, bool )` | not checked | bool | not checked |
| `JoltCockpitAngles( float offsetPitch, float offsetYaw, float offsetRoll, float velocityPitch, float velocityYaw, float velocityRoll )` | player | void | CLIENT |
| `JoltCockpitOrigin( vector offset, vector velocity )` | player | void | CLIENT |

## K

| Function | On | Gives back | VM |
|---|---|---|---|
| `KeyBindings_AddTappedHeldPair( var, string, string )` | not checked | void | not checked |
| `KeyBindings_ClearTappedHeldPairs( var )` | not checked | void | not checked |
| `KeyBindings_FillInCurrent( var )` | not checked | void | not checked |
| `KeyBindings_IsBindingOverlayPanelVisible( var )` | not checked | bool | not checked |
| `KeyBindings_ResetToDefault( var )` | not checked | void | not checked |
| `KnockBack( vector, float )` | player | void | CLIENT, SERVER |

## L

| Function | On | Gives back | VM |
|---|---|---|---|
| `LagCompensate( bool )` | not checked | void | not checked |
| `LastKnownPosition( entity enemy )` | NPC | var | SERVER |
| `LastSeenPosition( entity enemy )` | NPC | var | SERVER |
| `LaunchExternalWebBrowser( string urlText, int flags )` | not checked | void | not checked |
| `LeaveShadowForm()` | player | void | SERVER |
| `Leech_ClearLeechable( entity )` | not checked | void | not checked |
| `Leech_IsLeechable( entity )` | not checked | bool | not checked |
| `Leech_SetLeechable( entity )` | not checked | void | not checked |
| `LerpSkyScale( float, float )` | not checked | void | not checked |
| `LerpVector( vecFrom, vecTo, percent )` | not checked | vector | not checked |
| `LevelInfo_SetPlaneHeight( float )` | not checked | void | not checked |
| `LevelInfo_SetSeaHeight( float )` | not checked | void | not checked |
| `LinkButtonPair( int, int, int )` | global | void | not checked |
| `LinkSteamAccount()` | global | void | UI |
| `LinkToEnt( entity )` | not checked | void | not checked |
| `LoadRecordedAnimation( asset recordedAnimPath )` | global | var | SERVER |
| `Localize( string format, ... )` | not checked | var | not checked |
| `LocalPlayerHasEntitlement( int )` | global | bool | CLIENT, UI |
| `LockEnemy( entity )` | NPC | void | SERVER |
| `LockWeaponChange()` | player | void | SERVER |
| `LogPlayerMatchStat_Death( entity )` | global | void | SERVER |
| `LogPlayerMatchStat_EarnedXP( entity, int )` | global | void | SERVER |
| `LogPlayerMatchStat_HappyHourMeritsGiven( entity, int )` | global | void | SERVER |
| `LogPlayerMatchStat_KilledAPilot( entity )` | global | void | SERVER |
| `LogPlayerMatchStat_UsedBurncard( entity, int )` | global | void | SERVER |
| `LookupAttachment( string )` | any entity | int | CLIENT |
| `LookupAttachment( string )` | entity with a model | int | SERVER |
| `LookupPoseParameterIndex( string )` | entity with a model | int | SERVER |
| `LookupRankedPosForPlayers( string rankedPeriodName, array<entity> )` | global | var | SERVER |
| `LookupSequence( string )` | entity with a model | int | CLIENT, SERVER |
| `LookupViewModelAttachment( string )` | weapon | int | CLIENT, SERVER |
| `LookupWorldModelAttachment( string )` | weapon | int | CLIENT, SERVER |
| `LowHealthEffectsEnabled()` | player | bool | CLIENT |
| `Lunge_ClearTarget()` | player | void | CLIENT, SERVER |
| `Lunge_EnableFlying()` | player | void | CLIENT, SERVER |
| `Lunge_GetEndPositionOffset()` | player | vector | CLIENT, SERVER |
| `Lunge_GetSmoothTime()` | player | float | CLIENT |
| `Lunge_GetStartPositionOffset()` | player | vector | CLIENT, SERVER |
| `Lunge_GetTargetEntity()` | player | entity | CLIENT, SERVER |
| `Lunge_GetTargetPosition()` | player | vector | CLIENT, SERVER |
| `Lunge_IsActive()` | player | bool | CLIENT, SERVER |
| `Lunge_IsGroundExecute()` | player | bool | CLIENT, SERVER |
| `Lunge_IsLungingToEntity()` | player | bool | CLIENT, SERVER |
| `Lunge_IsLungingToPosition()` | player | bool | CLIENT, SERVER |
| `Lunge_LockPitch( bool )` | player | void | CLIENT, SERVER |
| `Lunge_SetEndPositionOffset( vector )` | player | void | CLIENT, SERVER |
| `Lunge_SetMaxEndSpeed( float )` | player | void | CLIENT, SERVER |
| `Lunge_SetMaxTime( float )` | player | void | CLIENT, SERVER |
| `Lunge_SetSmoothTime( float )` | player | void | CLIENT, SERVER |
| `Lunge_SetTargetEntity( entity )` | player | bool | CLIENT, SERVER |
| `Lunge_SetTargetPosition( vector )` | player | void | CLIENT, SERVER |

## M

| Function | On | Gives back | VM |
|---|---|---|---|
| `MakeInvisible()` | not checked | void | not checked |
| `MakeSafeForUIScriptHack()` | not checked | void | not checked |
| `MakeVisible()` | not checked | void | not checked |
| `ManuallyAddToWeaponDropManager( bool isPlayerDropped )` | weapon | void | SERVER |
| `MarkAsAttached()` | not checked | void | not checked |
| `MarkAsLoadoutPickup()` | weapon | void | SERVER |
| `MarkAsNonMovingAttachment()` | any entity | void | CLIENT, SERVER |
| `MatchmakePlayer( entity )` | global | void | SERVER |
| `MatchmakingCancel()` | global | void | UI |
| `MayAttachZiplineAtPoint( vector )` | global | bool | SERVER |
| `MayGrapple()` | player | bool | CLIENT, SERVER |
| `Minimap_AlwaysShow( int, entity )` | not checked | void | not checked |
| `Minimap_DisplayDefault( int, entity )` | not checked | void | not checked |
| `Minimap_GetAssetForKey( string key )` | not checked | asset | not checked |
| `Minimap_GetCustomState()` | not checked | int | not checked |
| `Minimap_GetFloatForKey( string key )` | not checked | float | not checked |
| `Minimap_GetZOrder()` | not checked | int | not checked |
| `Minimap_Hide( int, entity )` | not checked | void | not checked |
| `Minimap_SetAlignUpright( bool )` | not checked | void | not checked |
| `Minimap_SetClampToEdge( bool )` | not checked | void | not checked |
| `Minimap_SetCustomState( int )` | not checked | void | not checked |
| `Minimap_SetHeightTracking( bool )` | not checked | void | not checked |
| `Minimap_SetObjectScale( float )` | not checked | void | not checked |
| `Minimap_SetZOrder( int )` | not checked | void | not checked |
| `MissileExplode()` | missile | void | CLIENT, SERVER |
| `ModelFX_AddTagBreakFX( int stateIndex, string tagName, asset fxName, string soundName )` | global | void | CLIENT |
| `ModelFX_AddTagBreakGib( int stateIndex, string tagName, asset modelName, int gibType, float minVelocity, float maxVelocity )` | global | void | CLIENT |
| `ModelFX_AddTagDamageFX( int stateIndex, string tagName, asset fxName, float minDelay, float maxDelay, string soundName )` | global | void | CLIENT |
| `ModelFX_AddTagHealthDamageFX( int stateIndex, float healthFrac, string tagName, asset fxName, float minDelay, float maxDelay )` | global | void | CLIENT |
| `ModelFX_AddTagHealthDamageFXLoop( int stateIndex, float healthFrac, string tagName, asset fxName )` | global | void | CLIENT |
| `ModelFX_AddTagHealthFX( float healthFrac, string tagName, asset fxName, bool oneShotOnly )` | global | void | CLIENT |
| `ModelFX_AddTagHealthFXAndSound( float healthFrac, string tagName, asset fxName, bool oneShotOnly, string soundName, string oneShotSoundName )` | global | void | CLIENT |
| `ModelFX_AddTagSpawnFX( string, asset )` | global | void | CLIENT |
| `ModelFX_BeginData( string modelFXGroup, asset modelName, string visibleTo, bool startActive )` | global | void | CLIENT |
| `ModelFX_DisableAllGroups( entity )` | global | void | CLIENT |
| `ModelFX_DisableGroup( entity, string )` | global | void | CLIENT |
| `ModelFX_EnableGroup( entity, string )` | global | void | CLIENT |
| `ModelFX_EndData()` | global | void | CLIENT |
| `ModelFX_HideFromLocalPlayer()` | global | void | CLIENT |
| `ModelIsPrecached( asset modelAssetName )` | global | bool | SERVER |
| `ModelViewerModeEnabled()` | global | void | CLIENT |
| `ModInventory_Add( string, string, int )` | player | void | SERVER |
| `ModInventory_Get()` | player | var | CLIENT, SERVER |
| `ModInventory_GetCount()` | player | int | CLIENT, SERVER |
| `ModInventory_Remove( int, int )` | player | void | SERVER |
| `ModInventory_Set( array< ModInventoryItem > )` | player | var | SERVER |
| `MovementDisable()` | player | void | SERVER |
| `MovementEnable()` | player | void | SERVER |
| `MoveOverTime( x, y, duration, [interpolator] )` | HUD element | void | UI |
| `MyPing()` | not checked | int | not checked |

## N

| Function | On | Gives back | VM |
|---|---|---|---|
| `NavMesh_ClampPointForAI( vector pointToClamp, entity contextAI )` | global | var | SERVER |
| `NavMesh_ClampPointForAIWithExtents( vector pointToClamp, entity contextAI, vector extents )` | global | var | SERVER |
| `NavMesh_ClampPointForHull( vector pointToClamp, int hull )` | global | var | SERVER |
| `NavMesh_ClampPointForHullWithExtents( vector pointToClamp, int hull, vector extents )` | global | var | SERVER |
| `NavMesh_FindMeshPath( vector startPos, int hull, vector goalPos )` | global | var | SERVER |
| `NavMesh_GetNeighborPositions( vector startPos, int hull, int numPositionsRequested )` | global | var | SERVER |
| `NavMesh_IsPosReachableForAI( entity, vector )` | global | bool | SERVER |
| `NavMesh_IsUpToDate()` | global | bool | SERVER |
| `NavMesh_RandomPositions( vector startPos, int hull, int numPositionsRequested, float minDist, float maxDist )` | global | var | SERVER |
| `NavMesh_RandomPositions_LargeArea( vector startPos, int hull, int numPositionsRequested, float minDist, float maxDist )` | global | var | SERVER |
| `NavMeshNode_GetBestNodeForPos( vector, int, int )` | global | int | SERVER |
| `NavMeshNode_GetBestNodeForPosInWedge( vector, vector, float, float, float, float, int, int )` | global | int | SERVER |
| `NavMeshNode_GetBooleanData( int, int )` | global | bool | SERVER |
| `NavMeshNode_GetNearestNodeToPos( vector )` | global | int | SERVER |
| `NavMeshNode_GetNodeCount()` | global | int | SERVER |
| `NavMeshNode_GetNodePos( int )` | global | vector | SERVER |
| `NavmeshNode_GetValidDataSlots( int nodeIndex, int dataSlotsStart, int dataSlotsCount )` | global | var | SERVER |
| `NavMeshNode_SetBooleanData( int, int, bool )` | global | void | SERVER |
| `NearbyEnemyDistance( int, string )` | TeamSpawnPoint | float | SERVER |
| `NearbyEnemyScore( int, string )` | TeamSpawnPoint | float | SERVER |
| `NextMovePeer()` | any entity | entity | SERVER |
| `NonPhysicsMoveInWorldSpaceToLocalPos( vector, float, float, float )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsMoveTo( vector, float, float, float )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsMoveWithGravity( vector, vector )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsRotate( vector, float )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsRotateTo( vector, float, float, float )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsSetMoveModeLocal( bool )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsSetRotateModeLocal( bool )` | script mover | void | CLIENT, SERVER |
| `NonPhysicsStop()` | script mover | void | CLIENT, SERVER |
| `NotifyCharacterSelectBeginEnd( bool )` | not checked | void | not checked |
| `NotifyDidDamage( entity, int, vector, int, float, int, int, entity, float )` | player | void | SERVER |
| `NotifyDropSequence( bool )` | global | void | CLIENT |
| `NotSolid()` | any entity | void | SERVER |
| `NPCGetSearchPathUseDist()` | global | float | SERVER |
| `NPCSetAimConeFocusParams( float, float )` | global | void | SERVER |
| `NPCSetAimPatternFocusParams( float, float, float )` | global | void | SERVER |
| `NPCSetReacquireParams( float, float )` | global | void | SERVER |
| `NPCSetSearchPathUseDist( float )` | global | void | SERVER |
| `NPCSetSquadNoFlankThreshold( string, float, float )` | global | void | SERVER |

## O

| Function | On | Gives back | VM |
|---|---|---|---|
| `OffsetFromViewAngles( vector )` | player or NPC | vector | CLIENT, SERVER |
| `OffsetPositionFromView( vector, vector )` | player or NPC | vector | CLIENT, SERVER |
| `OffsetX( int )` | not checked | void | not checked |
| `OffsetYOverTime( y, duration, [interpolator] )` | not checked | void | not checked |
| `OnCloseDLCStore()` | not checked | void | not checked |
| `OnOpenDLCStore()` | not checked | void | not checked |
| `OpenDoor( entity activatorOrNull )` | not checked | void | not checked |
| `OpenMenu( var )` | not checked | void | not checked |
| `Origin_IsEnabled()` | global | bool | not checked |
| `Origin_IsJoinable()` | global | bool | not checked |
| `Origin_IsOnline()` | global | bool | not checked |
| `Origin_IsOverlayAvailable()` | global | bool | not checked |
| `Origin_IsReady()` | global | bool | not checked |
| `Origin_IsUpToDate()` | global | bool | not checked |
| `Origin_ShowInviteFriendsDialog()` | global | bool | not checked |
| `OverrideAngles( float, float )` | CascadeLight | void | not checked |
| `OverrideNextAttackTime( float )` | weapon | void | CLIENT, SERVER |

## P

| Function | On | Gives back | VM |
|---|---|---|---|
| `PauseSoundOnEntity( entity ent, string soundName )` | global | var | CLIENT |
| `PauseVideos( int )` | not checked | void | not checked |
| `PerfClearAll()` | not checked | void | not checked |
| `PerfEnd( int )` | not checked | void | not checked |
| `PerfInitLabel( int, string )` | not checked | void | not checked |
| `PerfStart( int )` | not checked | void | not checked |
| `PersistenceEnumValueIsValid( string, string )` | global | bool | SERVER, UI |
| `PersistenceGetArrayCount( string )` | not checked | int | not checked |
| `PersistenceGetEnumCount( string )` | not checked | int | not checked |
| `PersistenceGetEnumItemNameForIndex( string, int )` | not checked | string | not checked |
| `PhaseShiftBegin( float, float )` | player or NPC | void | CLIENT, SERVER |
| `PhaseShiftCancel()` | player or NPC | void | CLIENT, SERVER |
| `PhaseShiftTimePassed()` | player or NPC | float | CLIENT, SERVER |
| `PhaseShiftTimeRemaining()` | player or NPC | float | CLIENT, SERVER |
| `PhysicsSetAutoDisableNotifications( bool )` | any entity | void | SERVER |
| `PhysicsSetDamping( float, float )` | any entity | void | SERVER |
| `PhysicsSetFriction( float )` | any entity | void | SERVER |
| `PIN_GetSessionDuration()` | not checked | int | not checked |
| `PIN_GetSessionId()` | not checked | string | not checked |
| `PingCommandExecuteEnemySpotted( entity ent, int userTicketId )` | global | void | not checked |
| `PingCommandExecuteQueued( int pingType, int userTicketId )` | not checked | void | not checked |
| `PingCommandExecuteUsePrompt( int pingType, vector pingOrigin, entity pingEnt, int userTicketId )` | not checked | void | not checked |
| `PingCommandQueueTrace()` | global | void | not checked |
| `PingTraceForPlayer( entity player, float traceDist, int traceMask, int collGroup )` | global | var | CLIENT, SERVER |
| `Plat_IsSystemMessageDialogOpen()` | not checked | bool | not checked |
| `Plat_ShowChatRestrictionNotice()` | not checked | void | not checked |
| `Plat_UnlockAchievementByID( int )` | not checked | void | not checked |
| `PlatformTime()` | not checked | float | not checked |
| `Player_BeginFreefall( vector )` | player | void | SERVER |
| `Player_BeginFreefallAnticipate()` | player | void | SERVER |
| `Player_EndFreefall()` | player | void | SERVER |
| `Player_EndFreefallAnticipate()` | player | void | SERVER |
| `Player_GetFreefallAnticipateEndTime()` | player | float | CLIENT |
| `Player_GetFreefallAnticipateStartTime()` | player | float | CLIENT |
| `Player_GetFreefallDistanceToLand()` | player | float | CLIENT, SERVER |
| `Player_GetFreefallEndTime()` | player | float | CLIENT, SERVER |
| `Player_GetFreefallStartTime()` | player | float | CLIENT, SERVER |
| `Player_GetWorldViewAngles()` | player | vector | SERVER |
| `Player_IsFreefallAnticipating()` | player | bool | CLIENT, SERVER |
| `Player_IsFreefalling()` | player | bool | CLIENT, SERVER |
| `PlayerCone_Disable()` | player | void | SERVER |
| `PlayerCone_FromAnim()` | player | void | SERVER |
| `PlayerCone_SetLerpTime( float )` | player | void | SERVER |
| `PlayerCone_SetMaxPitch( float )` | player | void | SERVER |
| `PlayerCone_SetMaxYaw( float )` | player | void | SERVER |
| `PlayerCone_SetMinPitch( float )` | player | void | SERVER |
| `PlayerCone_SetMinYaw( float )` | player | void | SERVER |
| `PlayerCone_SetSpecific( vector )` | player | void | SERVER |
| `PlayerMelee_AttackTrace( entity player, float range, bool functionref( entity attacker, entity target ) isValidTargetFunc )` | global | var | SERVER |
| `PlayerMelee_EndAttack()` | player | void | CLIENT, SERVER |
| `PlayerMelee_ExecutionEndAttacker()` | player or NPC | bool | CLIENT, SERVER |
| `PlayerMelee_ExecutionEndTarget()` | player or NPC | bool | CLIENT, SERVER |
| `PlayerMelee_ExecutionStartAttacker( float )` | player or NPC | bool | CLIENT, SERVER |
| `PlayerMelee_ExecutionStartTarget( entity )` | player or NPC | bool | CLIENT, SERVER |
| `PlayerMelee_FindVisibleEntitiesInCone( entity playerTitan, entity meleeWeapon )` | global | var | SERVER |
| `PlayerMelee_FinishLagCompensateTarget( entity )` | global | void | SERVER |
| `PlayerMelee_GetAttackHitEntity()` | player | entity | CLIENT, SERVER |
| `PlayerMelee_GetState()` | player | int | CLIENT, SERVER |
| `PlayerMelee_IsAttackActive()` | player | bool | CLIENT, SERVER |
| `PlayerMelee_IsExecutionReachable( entity, entity, float )` | global | bool | SERVER |
| `PlayerMelee_IsSprintAttack()` | player | bool | CLIENT, SERVER |
| `PlayerMelee_LungeConeTrace( entity player, entity meleeWeapon, int callback )` | global | entity | SERVER |
| `PlayerMelee_SetAttackHitEntity( entity )` | player | void | CLIENT, SERVER |
| `PlayerMelee_SetAttackRecoveryShouldBeQuick( bool )` | player | void | CLIENT, SERVER |
| `PlayerMelee_SetState( int )` | player | void | CLIENT, SERVER |
| `PlayerMelee_StartAttack( int )` | player | void | CLIENT, SERVER |
| `PlayerMelee_StartLagCompensateTarget( entity, entity )` | global | void | SERVER |
| `PlayFirstAndThirdPersonAnimation( entity, string, string )` | global | void | SERVER |
| `PlayFirstPersonAnimation( entity, string )` | global | void | SERVER |
| `PlayGrappleAttachedAnimation( entity, string )` | global | void | CLIENT, SERVER |
| `PlayParentedFirstAndThirdPersonAnimation( entity, entity, string, string, string )` | global | void | SERVER |
| `PlayRecordedAnimation( var recordedAnim, vector origin, vector angles, float blendtime = 0, entity ref = null )` | entity with a model | var | SERVER |
| `PlayTextToSpeech( string )` | not checked | void | not checked |
| `PlayThirdPersonAnimation( entity, string )` | global | void | SERVER |
| `PlayVideo( string, int, int, int, int, string, int, bool, bool, bool )` | not checked | void | not checked |
| `PlayVideoScaled( string, int, int, int, int, int, string, int, bool, bool, bool )` | not checked | void | not checked |
| `PlayWeaponEffect( asset, asset, string, bool persistent = false )` | weapon | var | CLIENT, SERVER |
| `PlayWeaponEffectNoCull( asset, asset, string, bool persistent = false )` | weapon | var | CLIENT, SERVER |
| `PlayWeaponEffectOnOwner( asset, int )` | weapon | void | CLIENT, SERVER |
| `PlayWeaponEffectReturnViewEffectHandle( asset, asset, string )` | weapon | int | CLIENT |
| `PrecacheHUDMaterial( asset )` | not checked | void | not checked |
| `PrecacheImpactEffectTable( string tableName )` | not checked | int | not checked |
| `PrecacheMaterial( asset )` | not checked | void | not checked |
| `PrecacheModel( asset modelFile )` | global | void | CLIENT, SERVER |
| `PrecacheParticleSystem( asset )` | not checked | int | not checked |
| `PrecacheWeapon( string weaponFile )` | global | void | CLIENT, SERVER |
| `PreventWeaponDestroyNoAmmo()` | player | void | SERVER |
| `PrintInventory()` | player or NPC | void | SERVER |
| `ProjectileGetDamageSourceID()` | projectile | int | SERVER |
| `ProjectileGetMods()` | projectile | var | CLIENT, SERVER |
| `ProjectileGetRodeoDamage()` | projectile | int | CLIENT, SERVER |
| `ProjectileGetWeaponChargeLevel()` | projectile | int | CLIENT, SERVER |
| `ProjectileGetWeaponClassName()` | projectile | string | CLIENT, SERVER |
| `ProjectileGetWeaponInfoFileKeyField( string )` | projectile | var | CLIENT, SERVER |
| `ProjectileGetWeaponInfoFileKeyFieldAsset( string )` | projectile | asset | CLIENT, SERVER |
| `ProjectileSetDamageSourceID( int )` | projectile | void | SERVER |
| `PS4_canInviteFriends()` | not checked | bool | not checked |
| `Ps4_CheckPlus_Allowed()` | not checked | bool | not checked |
| `Ps4_CheckPlus_GetLastRequestResults()` | not checked | int | not checked |
| `Ps4_CheckPlus_Running()` | not checked | bool | not checked |
| `Ps4_CheckPlus_Schedule()` | not checked | bool | not checked |
| `PS4_getUserNetworkingErrorStatus()` | not checked | int | not checked |
| `PS4_getUserNetworkingResolution()` | not checked | int | not checked |
| `PS4_is_NetworkStatusAgeRestriction()` | not checked | bool | not checked |
| `PS4_isNetworkingDown()` | not checked | bool | not checked |
| `PS4_isUserNetworkingEnabled()` | not checked | bool | not checked |
| `PS4_isUserNetworkingResolved()` | not checked | bool | not checked |
| `Ps4_LoginDialog_Running()` | not checked | bool | not checked |
| `Ps4_LoginDialog_Schedule()` | not checked | bool | not checked |
| `Ps4_PSN_Is_Loggedin()` | not checked | bool | not checked |
| `PS4_ScheduleUserNetworkingEnabledTest()` | not checked | void | not checked |
| `Ps4_ScreenPlusDialog_Allowed()` | not checked | bool | not checked |
| `Ps4_ScreenPlusDialog_Running()` | not checked | bool | not checked |
| `Ps4_ScreenPlusDialog_Schedule()` | not checked | bool | not checked |
| `PurchaseEntitlement( int )` | global | void | UI |
| `PutEntityInSafeSpot( entity, entity, entity, vector, vector )` | global | bool | CLIENT, SERVER |
| `PutEntityInSafeSpot_Hullsize( entity testEnt, entity referenceEnt, entity movingGroundEnt, vector safeStartingLocationForEntity, vector positionAtEndOfAnimationForEntity, vector mins, vector maxs )` | global | bool | CLIENT, SERVER |
| `PutPlayerInSafeSpot( entity, entity, entity, vector, vector )` | global | bool | CLIENT, SERVER |
| `PutPlayerVehicleInSafeSpot( entity vehicle, entity referenceEnt, entity movingGroundEnt, vector safeStartingLocationForEntity, vector positionAtEndOfAnimationForEntity )` | global | bool | CLIENT, SERVER |

## Q

| Function | On | Gives back | VM |
|---|---|---|---|
| `QueueMeleeAttack()` | player | void | SERVER |
| `QueueMonitorSnapshot( int )` | not checked | void | not checked |

## R

| Function | On | Gives back | VM |
|---|---|---|---|
| `RadiusDamage( vector, entity, entity, float, float, float, float, int, float, float, int, int )` | global | void | SERVER |
| `RadiusDamage_DamageDef( int, vector, entity, entity, float, float, float, float, float )` | global | void | SERVER |
| `RadiusDamage_DamageDefSimple( int, vector, entity, entity, float )` | global | void | SERVER |
| `Raise()` | weapon | bool | CLIENT, SERVER |
| `RandomFloat( float )` | not checked | float | not checked |
| `RandomFloatRange( float, float )` | not checked | float | not checked |
| `RandomInt( int )` | not checked | int | not checked |
| `RandomIntRange( int, int )` | not checked | int | not checked |
| `RandomIntRangeInclusive( int, int )` | not checked | int | not checked |
| `RankedChanged()` | player | void | SERVER |
| `RealtimeMod_Add( string )` | weapon | void | SERVER |
| `RealtimeMod_GetPendingCommands()` | weapon | var | CLIENT, SERVER |
| `RealtimeMod_Remove( string )` | weapon | void | SERVER |
| `RefillAllAmmo()` | player or NPC | void | SERVER |
| `RegenerateAmmoReset()` | weapon | void | CLIENT, SERVER |
| `RegenerateSmoothPoints()` | not checked | void | not checked |
| `RegisterButtonPressedCallback( buttonID, callback )` | global | void | not checked |
| `RegisterButtonReleasedCallback( buttonID, callback )` | global | void | not checked |
| `RegisterConCommandTriggeredCallback( commandName, callback )` | not checked | void | not checked |
| `RegisterMenuButtonPressedCallback( buttonID, callback )` | global | void | not checked |
| `RegisterMenuButtonReleasedCallback( buttonID, callback )` | global | void | not checked |
| `RegisterNetworkedVariable( string name, int SNDC_category, int SNVT_type, var defaultValue = 0, float rangemin = 0, float rangemax = 0 )` | not checked | var | not checked |
| `RegisterNetworkedVariableChangeCallback_bool( string name, void functionref( entity ent, bool oldval, bool newval, bool actuallyChanged ) )` | not checked | var | not checked |
| `RegisterNetworkedVariableChangeCallback_ent( string name, void functionref( entity ent, entity oldval, entity newval, bool actuallyChanged ) )` | not checked | var | not checked |
| `RegisterNetworkedVariableChangeCallback_int( string name, void functionref( entity ent, int oldval, int newval, bool actuallyChanged ) )` | not checked | var | not checked |
| `RegisterNetworkedVariableChangeCallback_time( string name, void functionref( entity ent, float oldval, float newval, bool actuallyChanged ) )` | not checked | var | not checked |
| `RegisterStickMovedCallback( axisID, callback )` | global | void | not checked |
| `ReloadingScriptsBegin()` | global | void | SERVER, UI |
| `ReloadingScriptsEnd()` | global | void | SERVER, UI |
| `ReloadScriptCallbacks()` | global | void | CLIENT, SERVER |
| `Remote_BeginRegisteringFunctions()` | not checked | void | not checked |
| `Remote_CallFunction_NonReplay( player, functionName, [param1], [param2], [param3], ... )` | global | void | SERVER |
| `Remote_CallFunction_Replay( player, functionName, [param1], [param2], [param3], ... )` | global | void | SERVER |
| `Remote_CallFunction_UI( player, functionName, [param1], [param2], [param3], ... )` | not checked | void | not checked |
| `Remote_EndRegisteringFunctions()` | not checked | void | not checked |
| `Remote_RegisterClientFunction( string functionName, ... )` | not checked | var | not checked |
| `Remote_RegisterClientFunction_Optional( string functionName, ... )` | not checked | var | not checked |
| `Remote_RegisterUntypedFunction_deprecated( string )` | not checked | void | not checked |
| `RemoveAllItems()` | player | void | SERVER |
| `RemoveAllRagdolls()` | global | void | UI |
| `RemoveBulletFromSphere()` | vortex sphere | void | SERVER |
| `RemoveDoorFlags( int )` | not checked | void | not checked |
| `RemoveFromAllRealms()` | not checked | void | not checked |
| `RemoveFromFireteam()` | NPC | void | SERVER |
| `RemoveFromRealm( int realmIndex )` | not checked | void | not checked |
| `RemoveFromScriptManagedEntArray( int, entity )` | not checked | void | not checked |
| `RemoveFromSpatialPartition()` | not checked | void | not checked |
| `RemoveGrenadeIndicator( entity )` | global | void | not checked |
| `RemoveMod( string )` | weapon | void | CLIENT, SERVER |
| `RemoveOnMovement()` | DynamicProp | void | not checked |
| `RemovePassive( int )` | player | void | SERVER |
| `RemoveProjectileFromSphere()` | vortex sphere | void | SERVER |
| `RemoveTether( int )` | player or NPC | void | SERVER |
| `RemoveUsableValue( int )` | any entity | void | SERVER |
| `RenderWithViewModels( bool )` | any entity | void | CLIENT, SERVER |
| `ReplaceActiveWeapon( int activeInventorySlot, string weaponName, array< string > mods = null )` | player or NPC | var | SERVER |
| `ReportAbusiveChat( string, string, string )` | global | void | SERVER |
| `RequestCallbackWhenPlayerHasBeenConnectedForDuration( float )` | player | void | SERVER |
| `RequestFaction( string )` | global | void | UI |
| `RequestMainMenuPromos()` | not checked | void | not checked |
| `RequestSpecialRangeAttack( int )` | NPC | void | SERVER |
| `RequireVolumetricLighting( bool )` | not checked | void | not checked |
| `ReserveSpawnPoint( entity )` | player | void | SERVER |
| `ResetAttackRestTimes( float fireDelay )` | NPC | void | SERVER |
| `ResetFirstDeployForAllWeapons()` | player or NPC | void | SERVER |
| `ResetHealthChangeRate()` | player or NPC | void | SERVER |
| `ResetIdleTimer()` | player | void | SERVER |
| `ResetKeyRepeater()` | not checked | void | not checked |
| `ResetWaypointVisibilities()` | not checked | void | not checked |
| `ResetWeaponToDefaultEnergyCost()` | weapon | void | CLIENT, SERVER |
| `ResumeSoundOnEntity( entity ent, string soundName )` | global | var | CLIENT |
| `ReturnToBaseColor()` | not checked | void | not checked |
| `ReturnToBasePos()` | not checked | void | not checked |
| `ReturnToBaseSize()` | not checked | void | not checked |
| `Rope_ActivateEndDirectionConstraints( bool )` | rope | void | SERVER |
| `Rope_ActivateStartDirectionConstraints( bool )` | rope | void | SERVER |
| `Rope_AttachPoint( int )` | rope | void | SERVER |
| `Rope_DetachPoint( int )` | rope | void | SERVER |
| `Rope_GetLength()` | rope | int | SERVER |
| `Rope_SetCanEnterRestingState( bool )` | rope | void | SERVER |
| `Rope_SetCollisionEnabled( bool )` | rope | void | SERVER |
| `Rope_SetDirectionConstraintFalloff( int )` | rope | void | SERVER |
| `Rope_SetDirectionConstraintStrength( float )` | rope | void | SERVER |
| `Rope_SetGravityEnabled( bool )` | rope | void | SERVER |
| `Rope_SetLength( float )` | rope | void | SERVER |
| `Rope_SetPhysicsDampening( float )` | rope | void | SERVER |
| `Rope_SetSlack( int )` | rope | void | SERVER |
| `Rope_SetSubdivisionSliceCount( int )` | rope | void | SERVER |
| `Rope_SetSubdivisionStackCount( int )` | rope | void | SERVER |
| `Rope_SetTension( float )` | rope | void | SERVER |
| `RopeWiggle( float, float, float, float, float )` | rope | void | SERVER |
| `RopeZipline_Disable()` | rope | void | SERVER |
| `RopeZipline_Enable()` | rope | void | SERVER |
| `RotateAnglesAboutAxis( vector, vector, float )` | global | vector | SERVER, UI |
| `RoundOriginAndAnglesToNearestNetworkValue()` | any entity | void | SERVER |
| `RuiCalculateDistanceSortKey( vector eye, vector pos )` | not checked | var | not checked |
| `RuiCreate( asset uiName, var topo, int drawGroup, int sortKey )` | not checked | var | not checked |
| `RuiCreateEmbedded( asset uiName, string macroName )` | not checked | var | not checked |
| `RuiCreateNested( var ruiHandle, string argName, asset uiName )` | not checked | var | not checked |
| `RuiCreateOnStaticProp( StaticPropRui propRui )` | not checked | var | not checked |
| `RuiDestroy( var uiInst )` | not checked | var | not checked |
| `RuiDestroyIfAlive( var uiInst )` | not checked | var | not checked |
| `RuiDestroyNested( var uiInstParent, string argName )` | not checked | var | not checked |
| `RuiDestroyNestedIfAlive( var uiInstParent, string argName )` | not checked | var | not checked |
| `RuiImageExists( string )` | not checked | bool | not checked |
| `RuiKeepSortKeyUpdated( var uiInst, bool update, string argName )` | not checked | var | not checked |
| `RuiSetAsset( var uiInst, string argName, asset value )` | not checked | var | not checked |
| `RuiSetBool( var uiInst, string argName, bool value )` | not checked | var | not checked |
| `RuiSetColorAlpha( var uiInst, string argName, vector color, float alpha )` | not checked | var | not checked |
| `RuiSetEmbeddedRuiString( var embeddedHandle, string argName, string value )` | not checked | var | not checked |
| `RuiSetFloat( var uiInst, string argName, float value )` | not checked | var | not checked |
| `RuiSetFloat2( var uiInst, string argName, vector value )` | not checked | var | not checked |
| `RuiSetFloat3( var uiInst, string argName, vector value )` | not checked | var | not checked |
| `RuiSetGameTime( var uiInst, string argName, float value )` | not checked | var | not checked |
| `RuiSetImage( var uiInst, string argName, asset value )` | not checked | var | not checked |
| `RuiSetInt( var uiInst, string argName, int value )` | not checked | var | not checked |
| `RuiSetResolution( var uiInst, float resX, float resY )` | not checked | var | not checked |
| `RuiSetString( var uiInst, string argName, string value )` | not checked | var | not checked |
| `RuiSetVisible( var uiInst, bool visible )` | not checked | var | not checked |
| `RuiTopology_CreatePlane( vector org, vector right, vector down, bool clip )` | not checked | var | not checked |
| `RuiTopology_CreateSphere( vector org, vector right, vector down, float radius, float arcHorzDeg, float arcVertDeg, float arcSubdivDeg )` | not checked | var | not checked |
| `RuiTopology_Destroy( var topo )` | not checked | var | not checked |
| `RuiTopology_SetParent( var topo, entity parentEnt, string attachment = "" )` | not checked | var | not checked |
| `RuiTopology_ShareWithCode( var topo, int codeCat )` | not checked | var | not checked |
| `RuiTopology_UpdatePos( var topo, vector org, vector right, vector down )` | not checked | var | not checked |
| `RuiTopology_UpdateSphereArcs( var topo, float arcHorzDeg, float arcVertDeg, float arcSubdivDeg )` | not checked | var | not checked |
| `RuiTrackBool( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackFloat( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackFloat2( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackFloat3( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackGameTime( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackImage( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackInt( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `RuiTrackString( var uiInst, string argName, entity trackEnt, int trackProp, int customInt = 0 )` | not checked | var | not checked |
| `Rumble_CreateGraph360( string graphName, array<vector> leftMotor, array<vector> rightMotor )` | not checked | var | not checked |
| `Rumble_CreateGraphAll( string graphName, array<vector> leftMotor, array<vector> rightMotor )` | not checked | var | not checked |
| `Rumble_CreateGraphPS4( string graphName, array<vector> leftMotor, array<vector> rightMotor )` | not checked | var | not checked |
| `Rumble_CreateGraphXB1( string graphName, array<vector> leftMotor, array<vector> rightMotor, array<vector> leftTriggerMotor, array<vector> rightTriggerMotor )` | not checked | var | not checked |
| `Rumble_CreatePlayParams360( string rumbleName, table params )` | not checked | var | not checked |
| `Rumble_CreatePlayParamsAll( string rumbleName, table params )` | not checked | var | not checked |
| `Rumble_CreatePlayParamsPS4( string rumbleName, table params )` | not checked | var | not checked |
| `Rumble_CreatePlayParamsXB1( string rumbleName, table params )` | not checked | var | not checked |
| `Rumble_Play( ( name, paramsOverrides ) )` | not checked | var | not checked |
| `RumbleEffect( int, int, int )` | player | void | CLIENT, SERVER |
| `RunAnimationCommand( string, float, float, float, int, float )` | HUD element | void | not checked |
| `RunAnimationScript( string )` | global | void | UI |
| `RunAnimationScript( string )` | HUD element | void | not checked |
| `RunAnimationScript( string )` | Hud | void | not checked |
| `RunClientScript( string funcName, ... )` | not checked | var | not checked |
| `RunUIScript( string funcName, ... )` | not checked | var | not checked |

## S

| Function | On | Gives back | VM |
|---|---|---|---|
| `SavePlayerSettings()` | global | void | UI |
| `ScaleOverTime( wScale, hScale, duration, [interpolator] )` | not checked | void | not checked |
| `ScaleSunSkyIntensity( float, float )` | not checked | void | not checked |
| `scope()` | not checked | var | not checked |
| `ScreenFade( entity, int, int, int, int, float, float, int )` | not checked | void | not checked |
| `ScreenFlash( float colorR, float colorG, float colorB, float holdTime, float fadeTime )` | not checked | void | not checked |
| `Script_GetHighSpeedViewmodelAnims( bool )` | player | bool | SERVER |
| `Script_SetHighSpeedViewmodelAnims( bool )` | player | void | SERVER |
| `Script_UserHasEAAccess()` | not checked | bool | not checked |
| `ScriptMover_UseNewTrain()` | global | bool | not checked |
| `SearchForNewTouchingEntity()` | BaseTrigger | void | SERVER |
| `SearchForPartyServer()` | not checked | void | not checked |
| `SendAllPlayersBackToPartyScreen()` | global | void | SERVER |
| `SendHudMessage( player, text, xPos, yPos, r1, g1, b1, a1, r2, g2, b2, a2, fadeTimeIn, holdTime, fadeTimeOut )` | not checked | void | not checked |
| `SendPlayersToPartyScreen( var, var )` | global | void | SERVER |
| `SendTeamChatMessage( string )` | global | void | CLIENT |
| `SequenceTransitionFromEntity( entity )` | entity with a model | void | SERVER |
| `Server_DisableAbilities()` | player | void | SERVER |
| `Server_EnableAbilities()` | player | void | SERVER |
| `Server_InvalidateLagCompensationRecords()` | player | void | SERVER |
| `Server_IsAbilitiesDisabled()` | player | bool | SERVER |
| `Server_IsOffhandWeaponsDisabled()` | player | bool | SERVER |
| `Server_SetDodgePower( float )` | player | void | SERVER |
| `Server_TurnDodgeDisabledOff()` | player | void | SERVER |
| `Server_TurnDodgeDisabledOn()` | player | void | SERVER |
| `Server_TurnOffhandWeaponsDisabledOff()` | player | void | SERVER |
| `Server_TurnOffhandWeaponsDisabledOn()` | player | void | SERVER |
| `ServerCommand( string )` | not checked | void | not checked |
| `SetAbilityBinding( entity, int, string, string, int )` | global | void | CLIENT |
| `SetAbilityBinding( var, int, string, string, int )` | global | void | UI |
| `SetAboveHeight( float )` | not checked | void | not checked |
| `SetAbsAngles( vector )` | any entity | void | SERVER |
| `SetAbsAnglesSmooth( vector )` | any entity | void | SERVER |
| `SetAbsOrigin( vector )` | any entity | void | SERVER |
| `SetAbsOriginSmooth( vector )` | any entity | void | SERVER |
| `SetAccelerationScale( float )` | player | void | SERVER |
| `SetAccelScale( float )` | script mover | void | SERVER |
| `SetActivateBoost( bool )` | player | void | CLIENT, SERVER |
| `SetActivateJetpack( bool )` | player | void | CLIENT, SERVER |
| `SetActive( bool )` | not checked | void | not checked |
| `SetActiveWeaponByName( int, string )` | player or NPC | void | SERVER |
| `SetActiveWeaponBySlot( int, int )` | player or NPC | void | SERVER |
| `SetActiveWeaponPrimaryAmmoLoaded( int, int )` | player or NPC | void | SERVER |
| `SetActiveWeaponPrimaryAmmoTotal( int, int )` | player or NPC | void | SERVER |
| `SetActivityModifier( int, bool )` | NPC | void | SERVER |
| `SetADSFade( float, float, float, float )` | HUD element | void | UI |
| `SetAimAssistAllowed( bool )` | any entity | void | SERVER |
| `SetAimAssistForcePullPitchEnabled( bool forcePitchEnabled )` | NPC | void | SERVER |
| `SetAimingPrecisionAdjustment( float )` | NPC | void | SERVER |
| `SetAINScriptVersion( int )` | not checked | void | not checked |
| `SetAISettings( string )` | NPC | void | SERVER |
| `SetAlert()` | NPC | void | SERVER |
| `SetAlive( bool )` | not checked | void | not checked |
| `SetAllowMelee( bool )` | NPC | void | SERVER |
| `SetAllowSpecialJump( bool )` | NPC | void | SERVER |
| `SetAlpha( int )` | not checked | void | not checked |
| `SetAngles( vector )` | any entity | void | CLIENT, SERVER |
| `SetAngularVelocity( float, float, float )` | any entity | void | SERVER |
| `SetAnimateInStaticShadow( entity, bool )` | global | void | CLIENT |
| `SetAnimNearZ( float )` | player | void | SERVER |
| `SetAnnouncementIsActive()` | not checked | void | not checked |
| `SetArmorType( int )` | ScriptProp | void | not checked |
| `SetArmsModelOverride( asset armsModel )` | player | void | SERVER |
| `SetAttachOffsetAngles( vector )` | any entity | void | CLIENT |
| `SetAttachOffsetOrigin( vector )` | any entity | void | CLIENT |
| `SetAttackAnim( string )` | NPC | void | SERVER |
| `SetAttackMode( bool )` | NPC_Drone | void | SERVER |
| `SetAutoSquad()` | NPC | void | SERVER |
| `SetAutoTextEntity( string, int, entity )` | HUD element | void | UI |
| `SetBarProgressSourceEntity( entity )` | HUD element | void | UI |
| `SetBaseColor( int, int, int, int )` | not checked | void | not checked |
| `SetBasePos( int, int )` | not checked | void | not checked |
| `SetBaseSize( int, int )` | not checked | void | not checked |
| `SetBaseVelocity( vector )` | any entity | void | SERVER |
| `SetBehaviorSelector( string )` | NPC | void | SERVER |
| `SetBelowHeight( float )` | not checked | void | not checked |
| `SetBigMapZoomAnchor( float, float )` | not checked | void | not checked |
| `SetBigMapZoomScale( float )` | not checked | void | not checked |
| `SetBleedoutState( int )` | player | void | SERVER |
| `SetBlocksLOS( bool )` | not checked | void | not checked |
| `SetBlocksRadiusDamage( bool )` | any entity | void | SERVER |
| `SetBlurEnabled( bool )` | not checked | void | not checked |
| `SetBobFrequency( float )` | not checked | void | not checked |
| `SetBobScale( float )` | not checked | void | not checked |
| `SetBodygroupModel( int, string )` | entity with a model | void | CLIENT, SERVER |
| `SetBodygroupModelByIndex( int, int )` | entity with a model | void | CLIENT, SERVER |
| `SetBodyGroupsForWeaponConfig( entity ent, string weaponName, array< string > modArray )` | global | void | SERVER, UI |
| `SetBodyModelOverride( asset bodyModel )` | player | void | SERVER |
| `SetBoneFollowersSolid( bool )` | DynamicProp | void | not checked |
| `SetBoneMerge( entity )` | any entity | void | SERVER |
| `SetBoostMeter( float )` | player | void | CLIENT, SERVER |
| `SetBossPlayer( entity )` | any entity | void | SERVER |
| `SetBoundingBox( vector, vector )` | any entity | void | SERVER |
| `SetBox( vector, vector )` | ScriptTraceVolume | void | SERVER |
| `SetBTLoadoutsUnlockedBitfield( int unlockBits )` | global | void | SERVER |
| `SetBTLoadoutUnlocked( int loadoutIndex )` | global | void | SERVER |
| `SetCallingCard( int )` | player | void | SERVER |
| `SetCallSign( int )` | player | void | SERVER |
| `SetCallSignStyle( int )` | player | void | SERVER |
| `SetCanBeAimAssistTrackedWhilePhased( bool )` | any entity | void | CLIENT, SERVER |
| `SetCanBeGroundExecuted( bool )` | NPC | void | SERVER |
| `SetCanBeMeleed( bool )` | any entity | void | SERVER |
| `SetCanBeMeleeExecuted( bool )` | NPC | void | SERVER |
| `SetCanCloak( bool )` | not checked | void | not checked |
| `SetCanStand( bool )` | not checked | void | not checked |
| `SetCapabilityFlag( int, bool )` | NPC | void | SERVER |
| `SetCaptureScreenBeforeViewmodels( bool )` | Titan_Cockpit | void | not checked |
| `SetChanceToHitEnabled( bool newSetting )` | NPC | void | SERVER |
| `SetChargeAnimIndex( int )` | weapon | void | CLIENT, SERVER |
| `SetCinematicEventFlags( int )` | player | void | SERVER |
| `SetClampBounds( float, float )` | HUD element | void | UI |
| `SetClampToScreen( int )` | not checked | void | not checked |
| `SetClientEnterCallback( void functionref( entity trig, entity ent ) )` | not checked | var | not checked |
| `SetClipCount( int )` | PropSurvival | void | SERVER |
| `SetCloakDuration( float, float, float )` | not checked | void | not checked |
| `SetCloakFlicker( float, float )` | not checked | void | not checked |
| `SetCloakReactEndTime( float )` | player or NPC | void | SERVER |
| `SetCockpitLight( bool )` | not checked | void | not checked |
| `SetCockpitLightingEnabled( int, bool )` | not checked | void | not checked |
| `SetCollisionAllowed( bool )` | any entity | void | SERVER |
| `SetCollisionDetailHigh()` | any entity | void | SERVER |
| `SetColor( var, var, var, var, var )` | not checked | void | not checked |
| `SetContinueAnimatingAfterRagdoll( bool )` | entity with a model | void | SERVER |
| `SetControlPointEnt( int, entity )` | not checked | void | not checked |
| `SetConVarBool( string, bool )` | not checked | void | not checked |
| `SetConVarFloat( string, float )` | not checked | void | not checked |
| `SetConVarInt( string, int )` | not checked | void | not checked |
| `SetConVarString( string, string )` | not checked | void | not checked |
| `SetConVarToDefault( string )` | not checked | void | not checked |
| `SetCoreChargeExpireTime( float )` | Titan soul | void | SERVER |
| `SetCoreChargeStartTime( float )` | Titan soul | void | SERVER |
| `SetCoreUseDuration( float )` | not checked | void | not checked |
| `SetCrosshairTeamColoringDisabled( entity, bool )` | global | void | SERVER |
| `SetCurrentPlaylist( string )` | global | bool | CLIENT, SERVER |
| `SetCursorPosition( vector )` | not checked | var | not checked |
| `SetCustomLoadScreen( asset )` | not checked | void | not checked |
| `SetCustomOwnerName( string )` | DeathBoxProp | void | not checked |
| `SetCustomSmartAmmoTarget( entity, bool )` | global | void | SERVER |
| `SetCycle( float )` | not checked | void | not checked |
| `SetDamage( float )` | missile | void | SERVER |
| `SetDamageNotifications( bool )` | any entity | void | SERVER |
| `SetDangerousAreaRadius( float )` | NPC | void | SERVER |
| `SetDangerousAreaReactionTime( float )` | NPC | void | SERVER |
| `SetDeathActivity( string )` | NPC | void | SERVER |
| `SetDeathFieldParams( vector center, float radiusStart, float radiusEnd, float timeStart, float timeEnd )` | not checked | void | not checked |
| `SetDeathNotifications( bool )` | not checked | void | not checked |
| `SetDecal( int decalIndex )` | not checked | void | not checked |
| `SetDecoyRandomPulseRateMax( float )` | not checked | void | not checked |
| `SetDefaultSchedule( string )` | NPC | void | SERVER |
| `SetDefendFromThreatPos( vector )` | NPC | void | SERVER |
| `SetDefensiveAttachment( float, float, float, bool )` | Titan soul | void | SERVER |
| `SetDefensivePlacement( float, float, float, bool, vector, vector )` | not checked | void | not checked |
| `SetDesiredVelocity3D( vector )` | script mover | void | SERVER |
| `SetDesiredVelocityHorizontal( vector )` | script mover | void | SERVER |
| `SetDesiredYaw( float )` | not checked | void | not checked |
| `SetDistanceFade( float, float, float, float )` | not checked | void | not checked |
| `SetDoDestroyCallback( bool )` | not checked | void | not checked |
| `SetDodgePowerDelayScale( float )` | player | void | SERVER |
| `SetDoesExplode( bool )` | not checked | void | not checked |
| `SetDoFaceAnimations( bool )` | entity with a model | void | CLIENT, SERVER |
| `SetDoorFlags( int )` | not checked | void | not checked |
| `SetDoorLocked( bool state )` | not checked | void | not checked |
| `SetDroppedModel( asset )` | weapon | void | CLIENT, SERVER |
| `SetDumbFireMode( bool )` | NPC_SentryTurret | void | SERVER |
| `SetEfficientMode( bool )` | NPC | void | SERVER |
| `SetEjecting( bool )` | not checked | void | not checked |
| `SetEnabled( bool )` | not checked | void | not checked |
| `SetEnableNPCs( bool )` | global | void | SERVER |
| `SetEnemy( entity )` | NPC | void | SERVER |
| `SetEnemyChangeCallback( void functionref( entity self ) )` | NPC | void | SERVER |
| `SetEnemyLKP( entity, vector )` | NPC | void | SERVER |
| `SetEngagementDistVsStrong( float, float )` | NPC | void | SERVER |
| `SetEngagementDistVsWeak( float, float )` | NPC | void | SERVER |
| `SetEnterCallback( void functionref( entity trig, entity ent ) )` | not checked | var | not checked |
| `SetEntity( entity, vector, float, float )` | HUD element | void | UI |
| `SetEntityOverhead( entity, vector, float, float )` | HUD element | void | UI |
| `SetEULAVersionAccepted( int )` | not checked | void | not checked |
| `SetExtraWeaponMods( ["modName4", "modname1", ...] )` | player | void | SERVER |
| `SetFacingEntity( entity )` | BaseHelicopter | void | not checked |
| `SetFadeDistance( float )` | not checked | void | not checked |
| `SetFeetAngles( vector )` | player | void | SERVER |
| `SetFlickerRate( float )` | not checked | void | not checked |
| `SetFocusedWaypointForced( entity wp )` | not checked | void | not checked |
| `SetFocusedWaypointForcedClear()` | not checked | void | not checked |
| `SetFogEnable( bool )` | not checked | void | not checked |
| `SetFollowGoalCombatTolerance( float )` | NPC | void | SERVER |
| `SetFollowGoalTolerance( float )` | NPC | void | SERVER |
| `SetFollowTargetMoveTolerance( float )` | NPC | void | SERVER |
| `SetFootstepType( string )` | ScriptProp | void | not checked |
| `SetForcedADS()` | weapon | void | CLIENT, SERVER |
| `SetForcedDialogueOnly( bool )` | player | void | SERVER |
| `SetForceDrawWhileParented( entity, bool )` | global | void | CLIENT, SERVER |
| `SetForceVisibleInPhaseShift( bool )` | not checked | void | not checked |
| `SetForwardVector( vector )` | not checked | void | not checked |
| `SetForwardVectorWithUp( vector, vector )` | not checked | void | not checked |
| `SetFOV( float )` | not checked | void | not checked |
| `SetFOVFade( float, float, float, float )` | not checked | void | not checked |
| `SetFOVScale( float, float )` | player | void | CLIENT |
| `SetFriendlyFire( bool )` | not checked | void | not checked |
| `SetFullBodygroup( int )` | not checked | void | not checked |
| `SetGlobalNetBool( string, bool )` | not checked | void | not checked |
| `SetGlobalNetEnt( string, entity )` | not checked | void | not checked |
| `SetGlobalNetInt( string, int )` | not checked | void | not checked |
| `SetGlobalNetTime( string, float )` | not checked | void | not checked |
| `SetGoalEnt( entity )` | NPC | void | SERVER |
| `SetGrade( int grade )` | not checked | void | not checked |
| `SetGrappleAutoAimTarget( entity )` | player | void | CLIENT, SERVER |
| `SetGrenadeIgnitionDuration( float )` | BaseGrenade | void | SERVER |
| `SetGrenadeTargetDebounce( float )` | any entity | void | SERVER |
| `SetGrenadeTimer( float )` | BaseGrenade | void | SERVER |
| `SetGroundEffectTable( string )` | entity with a model | void | CLIENT |
| `SetGroundEntity( entity )` | any entity | void | SERVER |
| `SetGroundFrictionScale( float )` | player | void | SERVER |
| `SetGunVortexAttachment( string )` | vortex sphere | void | SERVER |
| `SetHandsEffectControlPoint( int, vector )` | player | void | CLIENT |
| `SetHardpointEntity( entity )` | player | void | SERVER |
| `SetHardpointPlayerCount( int, int )` | HardPointEntity | void | not checked |
| `SetHardpointPlayerTitanCount( int, int )` | HardPointEntity | void | not checked |
| `SetHealth( int )` | any entity | void | SERVER |
| `SetHealthPerSegment( int )` | player or NPC | void | SERVER |
| `SetHearingSensitivity( float )` | NPC | void | SERVER |
| `SetHeight( int )` | not checked | void | not checked |
| `SetHideOnEntityOverheadCloak( bool )` | HUD element | void | UI |
| `SetHoldToSwapSlot( int )` | player | void | CLIENT |
| `SetHologram()` | NPC | void | SERVER |
| `SetHomingSpeeds( float, float )` | missile | void | CLIENT, SERVER |
| `SetHotDropImpactDelay( float )` | player | void | SERVER |
| `SetHoverTankMover( entity, bool )` | global | void | SERVER |
| `SetHudInfoVisibilityTestAlwaysPasses( bool alwaysPasses )` | player or NPC | void | SERVER |
| `SetHullType( string )` | NPC | void | SERVER |
| `SetIdleAnim( string )` | NPC | void | SERVER |
| `SetIgnorePlayers( bool )` | PhysicsProp | void | SERVER |
| `SetIgnorePredictedTriggerTypes( int )` | not checked | void | not checked |
| `SetIKWeapon( entity )` | DynamicProp | void | CLIENT |
| `SetImage( asset imageName )` | not checked | void | not checked |
| `SetImpactEffectTable( int )` | projectile | void | CLIENT, SERVER |
| `SetInMenuForButtonCallbacks( inMenu )` | global | void | not checked |
| `SetInteriorCameraOffset( float, float, float, float, float, float )` | Titan_Cockpit | void | not checked |
| `SetIntroViewedVersion( int version )` | global | void | UI |
| `SetInvalidHealthBarEnt( bool )` | Titan soul | void | SERVER |
| `SetInventoryChangedCallbackEnabled( bool )` | player or NPC | void | SERVER |
| `SetInventoryIsOpen()` | player | void | SERVER |
| `SetInvisibleForLocalPlayer( int )` | any entity | void | CLIENT |
| `SetInvulnerable()` | not checked | void | not checked |
| `SetIsConsideredSonyMultiplayer( bool )` | global | void | CLIENT |
| `SetIsReplayRoundWinning( bool )` | player | void | SERVER |
| `SetIsValidAIMeleeTarget( bool )` | any entity | void | SERVER |
| `SetIsValidChaseObserverTarget( bool )` | player | void | SERVER |
| `SetIsValidRodeoTarget( bool )` | Titan soul | void | SERVER |
| `SetJumpDelay( float )` | PlayerDecoy | void | not checked |
| `SetKillNPCOnPush( bool )` | any entity | void | SERVER |
| `SetKillOnCollision( bool )` | PlayerDecoy | void | SERVER |
| `SetKillReplayDelay( float delay, bool forceThirdPerson )` | player | void | SERVER |
| `SetKillReplayInflictorEHandle( int encodedEHandle )` | player | void | SERVER |
| `SetKillReplayVictim( entity )` | player | void | SERVER |
| `SetLastRodeoHitTime( float )` | not checked | void | not checked |
| `SetLastSpawnPoint( entity )` | player | void | SERVER |
| `SetLaunchDir( vector )` | not checked | void | not checked |
| `SetLauncherOwner( entity )` | BaseGrenade | void | SERVER |
| `SetLaunchScaleValues( float, float )` | not checked | void | not checked |
| `SetLCDPlayerClassSettingsEnabled( bool isEnabled )` | player | void | CLIENT |
| `SetLeaveCallback( void functionref( entity trig, entity ent ) )` | not checked | var | not checked |
| `SetLegendaryModelIndex( int legendaryIndex )` | weapon | void | CLIENT, SERVER |
| `SetLeviathanMover( entity, bool )` | global | void | SERVER |
| `SetLifetimeShotsRemaining( int newCount )` | weapon | void | CLIENT, SERVER |
| `SetLifetimeShotsRemainingInfinite()` | weapon | void | CLIENT, SERVER |
| `SetLightColor( vector )` | not checked | void | not checked |
| `SetLightEmitRadius( float )` | not checked | void | not checked |
| `SetLightExponent( int )` | not checked | void | not checked |
| `SetLightRadius( float )` | not checked | void | not checked |
| `SetLocalAngles( vector )` | any entity | void | CLIENT, SERVER |
| `SetLocalOrigin( vector )` | any entity | void | CLIENT, SERVER |
| `SetLocalVortexAngles( vector )` | vortex sphere | void | SERVER |
| `SetLookDistOverride( float )` | NPC | void | SERVER |
| `SetLookStickDebounce()` | player | void | CLIENT |
| `SetMapSetting_BloomScale( float )` | not checked | void | not checked |
| `SetMapSetting_CsmStartDistance( float )` | not checked | void | not checked |
| `SetMapSetting_CsmTexelScale( float, float )` | not checked | void | not checked |
| `SetMapSetting_FogEnabled( bool )` | not checked | void | not checked |
| `SetMatchmakingPlaylist( string )` | global | void | not checked |
| `SetMaxEnemyDistHeavyArmorOverride( float )` | NPC | void | SERVER |
| `SetMaxEnemyDistOverride( float )` | NPC | void | SERVER |
| `SetMaxHealth( int )` | any entity | void | SERVER |
| `SetMaxSpeed( float )` | script mover | void | SERVER |
| `SetMeleeDisabled()` | player | void | CLIENT, SERVER |
| `SetMenuCameraEntity( entity )` | player | void | CLIENT |
| `SetMenuCameraEntityWithAudio( entity )` | player | void | CLIENT |
| `SetMenuCameraNearZ( float nearZval )` | player | void | CLIENT |
| `SetMenuNavigationDisabled( bool )` | not checked | void | not checked |
| `SetMenuReceivesCommands( var, bool )` | not checked | void | not checked |
| `SetMinimalHeightGround( float, float )` | script mover | void | SERVER |
| `SetMinimalHeightWorld( float, float )` | script mover | void | SERVER |
| `SetMinimapZoomScale( float, float )` | player | void | SERVER |
| `SetMissileTarget( entity, vector )` | missile | void | CLIENT, SERVER |
| `SetMissileTargetPosition( vector )` | missile | void | CLIENT, SERVER |
| `SetModBitField( int )` | weapon | void | CLIENT, SERVER |
| `SetModel( asset )` | any entity | bool | CLIENT, SERVER |
| `SetModelScale( float scale )` | entity with a model | void | CLIENT, SERVER |
| `SetMods( array< string > mods )` | weapon | var | CLIENT, SERVER |
| `SetMonitorExposure( float )` | not checked | void | not checked |
| `SetMonitorId( int )` | not checked | void | not checked |
| `SetMonitorZFar( float )` | not checked | void | not checked |
| `SetMouseCursorVisible( bool )` | not checked | void | not checked |
| `SetMoveAnim( string )` | NPC | void | SERVER |
| `SetMoveSpeedScale( float )` | player | void | SERVER |
| `SetMoveToPositionGround( vector, entity )` | script mover | void | SERVER |
| `SetMoveToPositionWorld( vector )` | script mover | void | SERVER |
| `SetMovieVisibility( bool )` | MovieDisplay | void | not checked |
| `SetNameVisibleToEnemy( bool )` | any entity | void | SERVER |
| `SetNameVisibleToFriendly( bool )` | not checked | void | not checked |
| `SetNameVisibleToNeutral( bool )` | not checked | void | not checked |
| `SetNameVisibleToOwner( bool )` | any entity | void | SERVER |
| `SetNavDown( var )` | HUD element | void | UI |
| `SetNavLeft( var )` | HUD element | void | UI |
| `SetNavRight( var )` | HUD element | void | UI |
| `SetNavUp( var )` | HUD element | void | UI |
| `SetNetBool( string, bool )` | not checked | void | not checked |
| `SetNetInt( string, int )` | not checked | void | not checked |
| `SetNetworkDistanceCull( bool )` | not checked | void | not checked |
| `SetNextAttackAllowedTime( float )` | weapon | void | CLIENT, SERVER |
| `SetNextCoreChargeAvailable( float )` | Titan soul | void | SERVER |
| `SetNextThinkNow()` | not checked | void | not checked |
| `SetNextTitanRespawnAvailable( float )` | player | void | SERVER |
| `SetNoTarget( bool )` | not checked | void | not checked |
| `SetNoTargetSmartAmmo( bool )` | any entity | void | SERVER |
| `SetNPCFlag( int, bool )` | NPC | void | SERVER |
| `SetNPCMoveFlag( int, bool )` | NPC | void | SERVER |
| `SetNPCMoveSpeedScale( float )` | NPC | void | SERVER |
| `SetNPCPriorityOverride( int )` | player or NPC | void | SERVER |
| `SetNPCPriorityOverride_NoThreat()` | player or NPC | void | SERVER |
| `SetNPCSquadMode( string, int )` | global | void | SERVER |
| `SetObjectiveEndTime( float )` | player | void | SERVER |
| `SetObjectiveEntity( entity )` | player | void | SERVER |
| `SetObjectiveIndex( int )` | player | void | SERVER |
| `SetObserverModeStaticAngles( vector )` | player | void | SERVER |
| `SetObserverModeStaticFOVOverride( float )` | player | void | SERVER |
| `SetObserverModeStaticPosition( vector )` | player | void | SERVER |
| `SetObserverTarget( entity )` | player | void | SERVER |
| `SetObstructedEndTime( float )` | not checked | void | not checked |
| `SetOneHandedWeaponUsageOff()` | player | void | CLIENT, SERVER |
| `SetOneHandedWeaponUsageOn()` | player | void | CLIENT, SERVER |
| `SetOnlyTransmitToOnePlayer( entity player )` | PlayerWaypoint | void | not checked |
| `SetOnlyTransmitToSingleTeam( int teamNum )` | PlayerWaypoint | void | not checked |
| `SetOpenViewmodelOffset( float, float, float )` | Titan_Cockpit | void | not checked |
| `SetOpticAppearanceOverride( string opticAppearanceName, int overrideIndex )` | weapon | void | SERVER |
| `SetOrigin( vector )` | HUD element | void | UI |
| `SetOrigin( vector )` | any entity | void | CLIENT, SERVER |
| `SetOutOfBoundsDeadTime( float )` | player or NPC | void | SERVER |
| `SetOwner( entity )` | any entity | void | SERVER |
| `SetOwnerWeapon( entity )` | vortex sphere | void | SERVER |
| `SetParams( float, float, float, float, float, float )` | TriggerPointGravity | void | SERVER |
| `SetParent( entity parentEnt, string attachment = "", bool maintainOffset = null, float blendTime = 0 )` | any entity | var | CLIENT, SERVER |
| `SetParentWithHitbox( entity parentEnt, int hitboxIdx, bool maintainOffset = false, float blendTime = 0 )` | any entity | var | SERVER |
| `SetParentWithHitbox( entity parentEnt, int hitboxIdx, bool maintainOffset = null, float blendTime = 0 )` | any entity | var | CLIENT |
| `SetPassDamageToParent( bool )` | any entity | void | SERVER |
| `SetPassThroughDirection( float )` | not checked | void | not checked |
| `SetPassThroughFlags( int )` | not checked | void | not checked |
| `SetPassThroughThickness( int )` | not checked | void | not checked |
| `SetPersistentVar( "variableName", newVal )` | player | void | SERVER |
| `SetPetTitan( entity )` | player | void | SERVER |
| `SetPetTitanMode( int )` | player | void | SERVER |
| `SetPhaseShiftCanTouch( bool )` | not checked | void | not checked |
| `SetPhysics( int )` | any entity | void | CLIENT, SERVER |
| `SetPilotClassIndex( int )` | player | void | SERVER |
| `SetPlayerBan( entity player, int MATCHBANREASON_, int banSeconds )` | global | var | SERVER |
| `SetPlayerCanToggleObserverMode( bool )` | player | void | SERVER |
| `SetPlayerCharData( int, array< int > )` | player | var | SERVER |
| `SetPlayerGameStat( int, int )` | player | void | SERVER |
| `SetPlayerMatchResult( entity player, int lossForgiveness, int rank, int kills )` | global | var | SERVER |
| `SetPlayerNetBool( string, bool )` | player | void | SERVER |
| `SetPlayerNetEnt( string, entity )` | player | void | SERVER |
| `SetPlayerNetFloat( string, float )` | player | void | SERVER |
| `SetPlayerNetFloatOverTime( string, float, float )` | player | void | SERVER |
| `SetPlayerNetInt( string, int )` | player | void | SERVER |
| `SetPlayerNetTime( string, float )` | player | void | SERVER |
| `SetPlayerOneHits( bool )` | PlayerDecoy | void | not checked |
| `SetPlayerRankScoreDiff( entity player, int rankScoreDiff, int rankScore, int killScore, int placementScore )` | global | var | SERVER |
| `SetPlayerRequestedSettings( asset requestedClass )` | player | void | SERVER |
| `SetPlayerSettingsName( asset )` | Titan soul | void | SERVER |
| `SetPlayerSettingsWithMods( asset settingsAsset, array< string > mods )` | player | var | SERVER |
| `SetPlaylistVarOverride( string, string )` | global | void | SERVER |
| `SetPlayThroughKillReplay( var activeSoundHandle )` | global | var | CLIENT |
| `SetPos( int, int )` | not checked | void | not checked |
| `SetPoseParameter( int, float )` | entity with a model | void | SERVER |
| `SetPoseParameter( string, float )` | entity with a model | void | CLIENT |
| `SetPoseParameterOverTime( int, float, float )` | entity with a model | void | SERVER |
| `SetPoseParametersSameAs( entity )` | entity with a model | void | SERVER |
| `SetPotentialThreatPos( vector )` | NPC | void | SERVER |
| `SetPowerRegenRateScale( float )` | player | void | SERVER |
| `SetPredictionEnabled( bool )` | player | void | SERVER |
| `SetPredictiveHideForPickup()` | not checked | void | not checked |
| `SetPreventCrits( bool )` | not checked | void | not checked |
| `SetPreventSmartAmmoLock( entity, bool )` | global | void | SERVER |
| `SetProjectileDestructionDistance( float )` | projectile | void | CLIENT, SERVER |
| `SetProjectileImpactDamageOverride( float damage )` | projectile | void | SERVER |
| `SetProjectileLifetime( float )` | projectile | void | CLIENT, SERVER |
| `SetProjectileSpeed( float )` | projectile | void | CLIENT, SERVER |
| `SetProjectilTrailEffectIndex( int )` | projectile | void | CLIENT, SERVER |
| `SetProScreenFloatValForIndex( int index, float val )` | weapon | void | SERVER |
| `SetProScreenIntValForIndex( int index, int val )` | weapon | void | SERVER |
| `SetProScreenOwner( entity proScreenOwner )` | weapon | void | SERVER |
| `SetPulsate( float, float, float )` | not checked | void | not checked |
| `SetPusher( bool )` | not checked | void | not checked |
| `SetRadius( float )` | not checked | void | not checked |
| `SetRagdollImpactFX( int )` | entity with a model | void | SERVER |
| `SetRankedDatacenter( int datacenterIndex )` | not checked | void | not checked |
| `SetRecordedAnimationPlaybackRate( float )` | entity with a model | void | SERVER |
| `SetRefract( bool )` | not checked | void | not checked |
| `SetRodeoAllowed( bool )` | NPC | void | SERVER |
| `SetRollSoundName( string )` | PhysicsProp | void | SERVER |
| `SetRotation( float )` | HUD element | void | UI |
| `SetSafeHealthFrac( float )` | player | void | CLIENT |
| `SetScale( float, float )` | not checked | void | not checked |
| `SetScreenBlur( float, float, int )` | not checked | void | not checked |
| `SetScriptFlags0( int )` | weapon | void | CLIENT, SERVER |
| `SetScriptInt0( int )` | weapon | void | CLIENT, SERVER |
| `SetScriptMenuOff()` | player | void | CLIENT |
| `SetScriptMenuOn()` | player | void | CLIENT |
| `SetScriptName( string )` | not checked | void | not checked |
| `SetScriptPropFlags( int flags )` | not checked | void | not checked |
| `SetScriptTime0( float )` | weapon | void | CLIENT, SERVER |
| `SetSecondaryEnemy( entity )` | NPC | void | SERVER |
| `SetSeeOtherNonShifters( bool )` | not checked | void | not checked |
| `SetSegmentEndpoints( vector, vector )` | not checked | void | not checked |
| `SetSelectedOffhand( int, entity )` | player or NPC | void | CLIENT, SERVER |
| `SetSendInputCallbacks( bool )` | player | void | SERVER |
| `SetSendMovementCallbacks( bool )` | player | void | SERVER |
| `SetSharedEnergyLockoutThreshold( int threshold )` | player or NPC | void | CLIENT, SERVER |
| `SetSharedEnergyPenaltyDuration( float duration )` | player or NPC | void | CLIENT, SERVER |
| `SetSharedEnergyRegenDelay( float )` | player or NPC | void | CLIENT, SERVER |
| `SetSharedEnergyRegenRate( float )` | player or NPC | void | CLIENT, SERVER |
| `SetSharedEnergyTotal( int )` | player or NPC | void | CLIENT, SERVER |
| `SetShieldHealth( int )` | any entity | void | SERVER |
| `SetShieldHealthMax( int )` | any entity | void | SERVER |
| `SetSideForce( float )` | script mover | void | SERVER |
| `SetSize( float, float )` | not checked | void | not checked |
| `SetSize( int, int )` | not checked | void | not checked |
| `SetSize( vector, vector )` | not checked | void | not checked |
| `SetSkyCamera( entity )` | player | void | SERVER |
| `SetSmartAmmoLockFromTitansOnly( entity, bool )` | global | void | SERVER |
| `SetSmartAmmoLockType( int )` | ScriptProp | void | CLIENT, SERVER |
| `SetSoundCodeControllerEntity( entity )` | AmbientGeneric | void | not checked |
| `SetSoundCodeControllerValue( float )` | not checked | void | not checked |
| `SetSoundName( string )` | not checked | void | not checked |
| `SetSpecReplayDelay( float )` | player | void | SERVER |
| `SetSpeedImmediate( float )` | BaseHelicopter | void | not checked |
| `SetSphere( float )` | ScriptTraceVolume | void | SERVER |
| `SetSquad( string )` | NPC | void | SERVER |
| `SetSquadID( int newID )` | any entity | void | SERVER |
| `SetStaggering()` | player | void | SERVER |
| `SetStance( int )` | not checked | void | not checked |
| `SetStopType( string )` | not checked | void | not checked |
| `SetStreamingRelativeEntity( entity relativeEntity, vector baseOrigin, vector baseAngles )` | global | void | CLIENT |
| `SetSubclass( int )` | NPC | void | SERVER |
| `SetSuitGrapplePower( float )` | player | void | SERVER |
| `SetSuitJumpPower( float )` | player | void | SERVER |
| `SetSuitPower( float )` | player | void | SERVER |
| `SetSurvivalArmorType( int )` | player | void | SERVER |
| `SetSurvivalHelmetType( int )` | player | void | SERVER |
| `SetSurvivalInt( int )` | not checked | void | not checked |
| `SetSurvivalProperty( int )` | not checked | void | not checked |
| `SetSustainedDischargeFractionForced( float )` | weapon | void | CLIENT, SERVER |
| `SetSyncedEntity( entity )` | player | void | SERVER |
| `SetTakeDamageType( int )` | any entity | void | CLIENT, SERVER |
| `SetTarget( entity, float, bool, int, float )` | not checked | void | not checked |
| `SetTargetAngles( vector, bool, int, float )` | PointCamera | void | not checked |
| `SetTargetFOV( float, bool, int, float )` | PointCamera | void | not checked |
| `SetTargetInfoIcon( asset newIcon )` | player or NPC | void | SERVER |
| `SetTasklistCountGoal( int index, int intVal )` | PlayerTasklist | void | not checked |
| `SetTasklistEntity( int index, entity ent )` | PlayerTasklist | void | not checked |
| `SetTasklistOnlyTransmitToSingleTeam( int teamNum )` | PlayerTasklist | void | not checked |
| `SetTeamIsCivil( int teamNum, bool isMarked )` | global | void | SERVER |
| `SetTeamIsRabid( int teamNum, bool isMarked )` | global | void | SERVER |
| `SetTeamMemberIndex( int newIndex )` | any entity | void | SERVER |
| `SetTeamRelationshipRulesForPVE()` | global | void | SERVER |
| `SetTeslaLink( entity, entity, vector, float )` | not checked | void | not checked |
| `SetTeslaLinkFXIdx( int )` | not checked | void | not checked |
| `SetText( index, string, [param1, param2, param3...] )` | not checked | void | not checked |
| `SetTextTypeWriter( string, float )` | not checked | void | not checked |
| `SetThinkEveryFrame( bool )` | NPC | void | SERVER |
| `SetThirdPersonModeOff()` | player | void | SERVER |
| `SetThirdPersonModeOn()` | player | void | SERVER |
| `SetThirdPersonShoulderModeOff()` | player | void | SERVER |
| `SetThirdPersonShoulderModeOn()` | player | void | SERVER |
| `SetTimeout( float )` | not checked | void | not checked |
| `SetTitanBubbleShieldTime( float )` | player | void | SERVER |
| `SetTitanBuildTime( float )` | player | void | SERVER |
| `SetTitanDisembarkEnabled( bool )` | player | void | CLIENT, SERVER |
| `SetTitanEmbarkEnabled( bool )` | player | void | CLIENT, SERVER |
| `SetTitanSoul( entity )` | player or NPC | void | SERVER |
| `SetTitanSoulNetBool( string, bool )` | Titan soul | void | SERVER |
| `SetTitanSoulNetEnt( string, entity )` | Titan soul | void | SERVER |
| `SetTitanSoulNetFloat( string, float )` | Titan soul | void | SERVER |
| `SetTitanSoulNetFloatOverTime( string, float, float )` | Titan soul | void | SERVER |
| `SetTitanSoulNetInt( string, int )` | Titan soul | void | SERVER |
| `SetTitanSoulNetTime( string, float )` | Titan soul | void | SERVER |
| `SetTitle( string )` | not checked | void | not checked |
| `SetTooltipRui( string ruiPath )` | not checked | var | not checked |
| `SetToSameParentAs( entity )` | any entity | void | CLIENT, SERVER |
| `SetTouchTriggers( bool )` | not checked | void | not checked |
| `SetTrackEntity( entity )` | player | void | SERVER |
| `SetTrackEntityBlendTimes( float, float, float )` | player | void | SERVER |
| `SetTrackEntityDistanceMode( string )` | player | void | SERVER |
| `SetTrackEntityLookaheadLerpAheadRate( float )` | player | void | SERVER |
| `SetTrackEntityLookaheadLerpToCenterRate( float )` | player | void | SERVER |
| `SetTrackEntityLookaheadLowerEntSpeed( float )` | player | void | SERVER |
| `SetTrackEntityLookaheadMaxAngle( float )` | player | void | SERVER |
| `SetTrackEntityLookaheadUpperEntSpeed( float )` | player | void | SERVER |
| `SetTrackEntityMaxPitch( float )` | player | void | SERVER |
| `SetTrackEntityMaxYaw( float )` | player | void | SERVER |
| `SetTrackEntityMinPitch( float )` | player | void | SERVER |
| `SetTrackEntityMinYaw( float )` | player | void | SERVER |
| `SetTrackEntityOffsetDistance( float )` | player | void | CLIENT, SERVER |
| `SetTrackEntityOffsetHeight( float )` | player | void | CLIENT, SERVER |
| `SetTrackEntityPitchLookMode( string )` | player | void | SERVER |
| `SetTrackEntityPushedInByGeo( bool )` | player | void | SERVER |
| `SetTrackEntityShouldViewAnglesFollowTrackedEntity( bool )` | player | void | SERVER |
| `SetTrackEntitySpringViewToCenterRate( float )` | player | void | SERVER |
| `SetTrackEntityYawLookMode( string )` | player | void | SERVER |
| `SetTriggerType( int )` | not checked | void | not checked |
| `SetTweakLightAngles( vector )` | TweakLight | void | not checked |
| `SetTweakLightBrightness( float )` | not checked | void | not checked |
| `SetTweakLightColor( vector )` | not checked | void | not checked |
| `SetTweakLightCone( float )` | not checked | void | not checked |
| `SetTweakLightDistance( float )` | not checked | void | not checked |
| `SetTweakLightHalfBrightFrac( float )` | not checked | void | not checked |
| `SetTweakLightInnerCone( float )` | not checked | void | not checked |
| `SetTweakLightOrigin( vector )` | TweakLight | void | not checked |
| `SetTweakLightPBRFalloff( bool )` | not checked | void | not checked |
| `SetTweakLightRealtimeShadows( bool )` | not checked | void | not checked |
| `SetTweakLightShadowFilterSize( int )` | not checked | void | not checked |
| `SetTweakLightSpecIntensity( float )` | not checked | void | not checked |
| `SetTweakLightUpdateShadowsEveryFrame( bool )` | not checked | void | not checked |
| `SetUsable()` | not checked | void | not checked |
| `SetUsableByGroup( string )` | not checked | void | not checked |
| `SetUsableDistanceOverride( float )` | not checked | void | not checked |
| `SetUsableFOVByDegrees( float )` | not checked | void | not checked |
| `SetUsablePriority( int )` | not checked | void | not checked |
| `SetUsableValue( int )` | not checked | void | not checked |
| `SetUseDoomedAnims( bool )` | entity with a model | void | SERVER |
| `SetUsePrompts( string, string )` | not checked | void | not checked |
| `SetValidHealthBarTarget( bool )` | NPC | void | SERVER |
| `SetValueForEffectNameKey( asset )` | not checked | void | not checked |
| `SetValueForKey( string, var )` | not checked | bool | not checked |
| `SetValueForModelKey( asset )` | any entity | void | CLIENT, SERVER |
| `SetVelocity( vector )` | any entity | void | CLIENT, SERVER |
| `SetViewEntity( entity, bool )` | player | void | SERVER |
| `SetViewIndex( int )` | player | void | SERVER |
| `SetViewmodelAmmoModelIndex( int )` | weapon | void | CLIENT |
| `SetViewPunchValues( float, float, float )` | TriggerCylinderHeavy | void | not checked |
| `SetVisGroupID( int )` | not checked | void | not checked |
| `SetVisibilityFlags( int )` | any entity | void | CLIENT, SERVER |
| `SetVisibleEntitiesInConeQueriableEnabled( entity, bool )` | not checked | void | not checked |
| `SetVisibleForLocalPlayer( int )` | any entity | void | CLIENT |
| `SetVoicePackIndex( int )` | player | void | SERVER |
| `SetVortexEffect( entity )` | vortex sphere | void | SERVER |
| `SetVortexRefired( bool )` | projectile | void | CLIENT, SERVER |
| `SetWallrunFrictionScale( float )` | player | void | SERVER |
| `SetWaypointAsset( int index, asset assetVal )` | not checked | void | not checked |
| `SetWaypointCustomType( string customType )` | not checked | void | not checked |
| `SetWaypointEntity( int index, entity ent )` | PlayerWaypoint | void | not checked |
| `SetWaypointFloat( int index, float floatVal )` | not checked | void | not checked |
| `SetWaypointGametime( int index, float gametimeVal )` | not checked | void | not checked |
| `SetWaypointGroupFlags( int flags )` | not checked | void | not checked |
| `SetWaypointInt( int index, int intVal )` | not checked | void | not checked |
| `SetWaypointString( int index, string stringVal )` | not checked | void | not checked |
| `SetWaypointVector( int index, vector vec )` | not checked | void | not checked |
| `SetWeaponBurstFireCount( int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponChargeFraction( float )` | weapon | void | CLIENT, SERVER |
| `SetWeaponChargeFractionForced( float )` | weapon | void | CLIENT, SERVER |
| `SetWeaponCharm( asset weaponCharmModel, string attachmentName )` | weapon | void | CLIENT, SERVER |
| `SetWeaponCharmIndex( int charmScriptIndex )` | weapon | void | CLIENT, SERVER |
| `SetWeaponClassName( string )` | projectile | bool | SERVER |
| `SetWeaponConstrained()` | weapon | void | SERVER |
| `SetWeaponEnergyCost( int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponLegendaryModel( string weaponName, int legendaryIndex, asset viewModelName, asset worldModelName )` | global | void | UI |
| `SetWeaponModBitField( int )` | PropSurvival | void | CLIENT, SERVER |
| `SetWeaponMods( array< string > mods )` | PropSurvival | var | CLIENT, SERVER |
| `SetWeaponName( string )` | PropSurvival | void | CLIENT, SERVER |
| `SetWeaponPrimaryAmmoCount( int, int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponPrimaryClipCount( int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponPrimaryClipCountAbsolute( int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponPrimaryClipCountNoRegenReset( int )` | weapon | void | CLIENT, SERVER |
| `SetWeaponUtilityEntity( entity )` | weapon | void | SERVER |
| `SetWorldSpaceScale( float, float, float, float )` | not checked | void | not checked |
| `SetX( int )` | not checked | void | not checked |
| `SetXPForLevel( int, int )` | not checked | void | not checked |
| `SetY( int )` | not checked | void | not checked |
| `SetYawRate( float )` | not checked | void | not checked |
| `SetZ( int )` | not checked | void | not checked |
| `ShortenNumber( string )` | not checked | string | not checked |
| `ShouldAutoCycleWhenOutOfAmmo()` | weapon | bool | CLIENT, SERVER |
| `ShouldPredictProjectiles()` | weapon | bool | CLIENT, SERVER |
| `ShouldUserSeeEULAForEU()` | not checked | bool | not checked |
| `Show()` | not checked | void | not checked |
| `ShowDLCStoreUnavailableNotice()` | global | void | UI |
| `ShowFirstPersonProxy()` | not checked | void | not checked |
| `ShowGameCursor()` | not checked | void | not checked |
| `ShowPlayerProfile( entity )` | global | void | CLIENT |
| `ShowPlayerProfileCardForUID( string )` | global | void | UI |
| `ShowTooltipRui()` | not checked | void | not checked |
| `ShowVideos( int )` | not checked | void | not checked |
| `ShowWeapon()` | weapon | void | CLIENT |
| `SignalSoundOnEntity( entity, string )` | global | void | SERVER |
| `Skydive_CalculatePitch( entity, vector, float, float )` | global | float | CLIENT |
| `Skydive_CalculateSpeed( entity, float, float, float, float )` | global | float | CLIENT |
| `Skydive_CalculateStrafeAngle( entity, float, float, float )` | global | float | CLIENT |
| `Skydive_CalculateVelocity( entity, float, float, float, float, float, float, float, float )` | global | vector | CLIENT, SERVER |
| `Skydive_CalculateYaw( entity, float, float, float, float )` | global | float | CLIENT |
| `Skydive_FollowPlayer( entity )` | player | void | CLIENT, SERVER |
| `Skydive_GetDiveAngle()` | player | float | CLIENT, SERVER |
| `Skydive_GetFreelookLockedAngle()` | player | vector | CLIENT, SERVER |
| `Skydive_GetSpeed()` | player | float | CLIENT, SERVER |
| `Skydive_GetStrafeAngle()` | player | float | CLIENT, SERVER |
| `Skydive_IsFollowing()` | player | bool | CLIENT, SERVER |
| `Skydive_IsFreelooking()` | player | bool | CLIENT, SERVER |
| `Skydive_QueueStopFollowing()` | player | void | CLIENT |
| `Skydive_SetFreelookMode( bool )` | player | void | CLIENT, SERVER |
| `Skydive_StopFollowing()` | player | void | CLIENT, SERVER |
| `Skydive_UpdatePoseParameters( entity, float )` | global | void | CLIENT |
| `Skydive_UpdatePoseParameterTargets( entity, float, float, float, float )` | global | void | CLIENT |
| `SmartAmmo_Clear( bool, bool )` | weapon | void | CLIENT, SERVER |
| `SmartAmmo_ClearCustomFractionSource( entity, entity )` | global | void | not checked |
| `SmartAmmo_GetCustomFractionSource( entity, entity )` | global | float | not checked |
| `SmartAmmo_GetFirePosition( entity, int )` | weapon | vector | CLIENT, SERVER |
| `SmartAmmo_GetHighestLockOnMeFraction()` | player | float | CLIENT, SERVER |
| `SmartAmmo_GetHighestLocksOnMeEntities()` | player | array< entity > | CLIENT, SERVER |
| `SmartAmmo_GetMaxTargetedBurst( entity )` | global | int | SERVER |
| `SmartAmmo_GetNewTargetTime()` | weapon | float | CLIENT, SERVER |
| `SmartAmmo_GetNumTrackersOnEntity( entity )` | weapon | int | CLIENT, SERVER |
| `SmartAmmo_GetPreviousHighestLockOnMeFraction()` | player | float | CLIENT, SERVER |
| `SmartAmmo_GetSearchAngle()` | weapon | float | CLIENT, SERVER |
| `SmartAmmo_GetStoredTargets()` | weapon | array< entity > | CLIENT, SERVER |
| `SmartAmmo_GetTargetingTime( entity, entity )` | global | float | SERVER |
| `SmartAmmo_GetTargetMaxLocks( entity, entity )` | global | float | SERVER |
| `SmartAmmo_GetTargets()` | weapon | array< SmartAmmoTarget > | CLIENT, SERVER |
| `SmartAmmo_GetTrackedEntities()` | weapon | array< entity > | CLIENT, SERVER |
| `SmartAmmo_IsEnabled()` | weapon | bool | CLIENT, SERVER |
| `SmartAmmo_IsTrackingEntity( entity, entity )` | global | bool | SERVER |
| `SmartAmmo_IsValidTarget( entity, entity )` | global | bool | SERVER |
| `SmartAmmo_IsVisibleTarget( entity )` | weapon | bool | CLIENT, SERVER |
| `SmartAmmo_SetCustomFractionSource( entity, entity, float )` | global | void | not checked |
| `SmartAmmo_SetNewTargetTime()` | weapon | void | CLIENT, SERVER |
| `SmartAmmo_SetTarget( entity, float )` | weapon | void | CLIENT, SERVER |
| `SmartAmmo_StoreTargets()` | weapon | void | CLIENT, SERVER |
| `SmartAmmo_TrackEntity( entity, float )` | weapon | void | CLIENT, SERVER |
| `SmartAmmo_UntrackEntity( entity )` | weapon | void | CLIENT, SERVER |
| `SmoothCD( float, float, float, float, float )` | global | var | SERVER, UI |
| `SmoothCDVector( vector, vector, vector, float, float )` | global | var | SERVER, UI |
| `SnapEyeAngles( vector )` | player | void | SERVER |
| `SnapEyesToFeet()` | player | void | SERVER |
| `SnapFeetAngles( vector )` | player | void | SERVER |
| `SnapFeetToEyes()` | player | void | SERVER |
| `SnapToAbsOrigin( vector )` | any entity | void | SERVER |
| `SniperCam_Activate( entity, float )` | player | bool | CLIENT |
| `SniperCam_Deactivate( float )` | player | bool | CLIENT |
| `SniperCam_GetParams()` | player | var | CLIENT |
| `SniperCam_IsActive()` | player | bool | CLIENT |
| `SniperCam_SetParams( var )` | player | bool | CLIENT |
| `Solid()` | any entity | void | SERVER |
| `SpamLog( ( string ) )` | not checked | void | not checked |
| `SpawnEntity()` | Spawner | entity | not checked |
| `SpawnPoints_GetDropPod()` | not checked | var | not checked |
| `SpawnPoints_GetPilot()` | global | var | SERVER |
| `SpawnPoints_GetPilotStart( int team )` | global | var | SERVER |
| `SpawnPoints_GetTitan()` | global | var | SERVER |
| `SpawnPoints_GetTitanStart( int team )` | global | var | SERVER |
| `SpawnPoints_SetRatingMultiplier_PetTitan( float )` | global | void | SERVER |
| `SpawnPoints_SetRatingMultipliers_Enemy( int, float, float, float )` | global | void | SERVER |
| `SpawnPoints_SetRatingMultipliers_Friendly( int, float, float, float )` | global | void | SERVER |
| `SpawnPoints_SortPilot()` | global | void | SERVER |
| `SpawnPoints_SortPilotStart()` | global | void | SERVER |
| `SpawnPoints_SortTitan()` | global | void | SERVER |
| `SpawnPoints_SortTitanStart()` | global | void | SERVER |
| `SquadLastKnownPosition( var )` | NPC | vector | SERVER |
| `SrgbToLinear( vector )` | not checked | var | not checked |
| `StartAnimationSequence( string )` | Titan_Cockpit | void | not checked |
| `StartArcCannon()` | player | void | CLIENT |
| `StartCustomActivity( string, int )` | weapon | bool | CLIENT, SERVER |
| `StartEffectOnPlayerHands( asset, string )` | player | void | CLIENT |
| `StartMatchmaking( string )` | global | void | not checked |
| `StartObserverMode( int )` | player | void | SERVER |
| `StartObservingPlayerInFirstPerson( entity )` | player | void | SERVER |
| `StartParticleEffectInWorld( int, vector, vector )` | not checked | void | not checked |
| `StartParticleEffectInWorld_ReturnEntity( int, vector, vector )` | global | entity | SERVER |
| `StartParticleEffectInWorldWithControlPoint( int, vector, vector, vector )` | not checked | void | not checked |
| `StartParticleEffectInWorldWithHandle( int, vector, vector )` | not checked | int | not checked |
| `StartParticleEffectOnEntity( entity, int, int, int )` | global | void | SERVER |
| `StartParticleEffectOnEntity( entity, int, int, int )` | global | int | not checked |
| `StartParticleEffectOnEntity_ReturnEntity( entity, int, int, int )` | global | entity | SERVER |
| `StartParticleEffectOnEntityWithControlPoint( entity, int, int, int, int, int )` | global | void | SERVER |
| `StartParticleEffectOnEntityWithPos( entity, int, int, int, vector, vector )` | global | void | SERVER |
| `StartParticleEffectOnEntityWithPos( entity, int, int, int, vector, vector )` | global | int | not checked |
| `StartParticleEffectOnEntityWithPos_ReturnEntity( entity, int, int, int, vector, vector )` | global | entity | SERVER |
| `StartParticleEffectOnEntityWithPosWithControlPoint( entity, int, int, int, vector, vector, int, int )` | global | void | SERVER |
| `StartRecordingAnimation( vector, vector )` | player | void | SERVER |
| `StartVideoOnChannel( int channelId, asset videoFile, bool isLooping, float startTimeDelay )` | not checked | void | not checked |
| `StatusEffect_AddEndless( entity ent, int eStatusEffect, float severity01 )` | not checked | int | not checked |
| `StatusEffect_AddTimed( entity ent, int eStatusEffect, float severity01, float duration, float easeOut )` | not checked | int | not checked |
| `StatusEffect_AddTimed_PredictionFriendly( entity ent, int eStatusEffect, float severity01, float duration, float easeOut )` | not checked | void | not checked |
| `StatusEffect_GetAllSeverity( entity ent )` | not checked | array< float > | not checked |
| `StatusEffect_GetSeverity( entity ent, int eStatusEffect )` | not checked | float | not checked |
| `StatusEffect_GetTimeRemaining( entity ent, int eStatusEffect )` | not checked | float | not checked |
| `StatusEffect_RegisterDisabledCallback( int eStatusEffect, void functionref( entity ent, int eStatusEffect, bool actuallyChanged ) )` | not checked | void | not checked |
| `StatusEffect_RegisterEnabledCallback( int eStatusEffect, void functionref( entity ent, int eStatusEffect, bool actuallyChanged ) )` | not checked | void | not checked |
| `StatusEffect_SetDuration( entity ent, int effectHandle, float newDuration )` | not checked | bool | not checked |
| `StatusEffect_Stop( entity ent, int effectHandle )` | not checked | bool | not checked |
| `StatusEffect_StopAll( entity ent )` | not checked | void | not checked |
| `StatusEffect_StopAllOfType( entity ent, int eStatusEffect )` | not checked | int | not checked |
| `StopArcCannon()` | player | void | CLIENT |
| `StopCustomActivity()` | weapon | void | CLIENT, SERVER |
| `StopEffectOnPlayerHands()` | player | void | CLIENT |
| `StopMatchmaking()` | global | void | not checked |
| `StopObserverMode()` | player | void | SERVER |
| `StopObservingPlayerInFirstPerson()` | player | void | SERVER |
| `StopPhysics()` | any entity | void | CLIENT, SERVER |
| `StopPlayingAnimation( entity )` | global | void | SERVER |
| `StopRecordingAnimation()` | player | var | SERVER |
| `StopSound( var activeSoundHandle )` | not checked | var | not checked |
| `StopSoundAtPosition( vector, string )` | not checked | void | not checked |
| `StopSoundOnEntity( entity ent, string soundName )` | global | var | CLIENT |
| `StopSoundOnEntity( entity, string )` | global | void | SERVER |
| `StopSoundOnEntityByName( entity ent, string soundName )` | global | var | CLIENT |
| `StopUIMusic()` | not checked | var | not checked |
| `StopUISound( string soundName )` | not checked | var | not checked |
| `StopUISoundByName( string soundName )` | not checked | var | not checked |
| `StopVideoOnChannel( int )` | not checked | void | not checked |
| `StopVideos( int )` | not checked | void | not checked |
| `StopWeaponEffect( asset, asset )` | weapon | void | CLIENT, SERVER |
| `StopWeaponSound( string )` | weapon | void | CLIENT, SERVER |
| `StreamModelHint( asset model )` | global | void | CLIENT |
| `StreamModelIsResident( asset model )` | global | bool | CLIENT |
| `SubscribeToChatroomPartyChannel( string, string )` | not checked | void | not checked |
| `SvDemo_ConsistencyCheckString( string )` | not checked | void | not checked |

## T

| Function | On | Gives back | VM |
|---|---|---|---|
| `TakeActiveWeapon( int )` | NPC | void | SERVER |
| `TakeDamage( int, entity, entity, var )` | any entity | void | SERVER |
| `TakeNormalWeaponByIndex( int )` | player or NPC | void | SERVER |
| `TakeNormalWeaponByIndexNow( int )` | player or NPC | void | SERVER |
| `TakeOffhandWeapon( int )` | player or NPC | void | SERVER |
| `TakeOffhandWeapon_NoDelete( int )` | player or NPC | entity | SERVER |
| `TakeSharedEnergy( int )` | player or NPC | void | CLIENT, SERVER |
| `TakeWeapon( string )` | player or NPC | void | SERVER |
| `TakeWeapon_NoDelete( string )` | player or NPC | entity | SERVER |
| `TakeWeaponByEnt( entity )` | player or NPC | void | SERVER |
| `TakeWeaponByEntNow( entity )` | player or NPC | void | SERVER |
| `TakeWeaponNow( string )` | player or NPC | void | SERVER |
| `TargetInfoDisableOff()` | player | void | SERVER |
| `TargetInfoDisableOn()` | player | void | SERVER |
| `TestAnimPath( int, float, float, bool )` | NPC | bool | SERVER |
| `TestAnimPathFrom( vector, float, int, float, float, bool )` | NPC | bool | SERVER |
| `ThreatDetection_CreateThreatZoneCylinder( int threatType, vector origin, float height, float radius, float durationUntilActive, float decayScalar, int team, float lifespan, entity owner )` | not checked | var | not checked |
| `ThreatDetection_RemoveThreatZone( int zoneID )` | global | var | SERVER |
| `ThreatDetection_StartMonitoringPlayer( entity player, array< int > exclusiveThreatTypes )` | global | var | SERVER |
| `ThreatDetection_StopMonitoringPlayer( entity player )` | global | var | SERVER |
| `ThreatDetection_UpdateThreatZoneOrigin( int zoneID, vector origin )` | global | var | SERVER |
| `ThrowWeapon( vector, vector, vector, vector )` | weapon | entity | SERVER |
| `Time()` | not checked | float | not checked |
| `TimerEnd()` | not checked | float | not checked |
| `TimerStart()` | not checked | void | not checked |
| `TimeSinceKnown( entity )` | NPC | float | SERVER |
| `TimeSinceSeen( entity )` | NPC | float | SERVER |
| `TimeUntilReadyToFire()` | weapon | float | CLIENT, SERVER |
| `ToggleMovieVisibility()` | MovieDisplay | void | not checked |
| `ToggleNPCPathsForEntity( entity, bool )` | global | void | SERVER |
| `TogglePlayerTextMute( entity )` | global | bool | CLIENT |
| `TogglePlayerTextMutedForUID( string )` | global | void | CLIENT, UI |
| `TogglePlayerVoiceMute( entity )` | global | bool | CLIENT |
| `TogglePlayerVoiceMutedForUID( string )` | global | void | CLIENT, UI |
| `ToScreenSpaceApproximateWithBounds( vector, float, float )` | Hud | var | not checked |
| `ToScreenSpaceClamped( vector pos )` | not checked | array< int > | not checked |
| `ToScreenSpaceClampedWithBounds( vector, float, float )` | Hud | var | not checked |
| `TouchGround()` | player | void | SERVER |
| `TraceAttackToTriggers( int, entity, entity, var, vector, vector, vector )` | any entity | void | SERVER |
| `TraceGetEntsAlongLine( vector startPos, vector endPos, int traceMask = 0, int collisionGroup = 0, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceHull( vector startPos, vector endPos, vector hullMins, vector hullMaxs, var ignoreEntOrArrayOfEnts = null, int traceMask = 0, int collisionGroup = 0, vector upDir = null, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceHullEntsOnly( vector startPos, vector endPos, vector hullMins, vector hullMaxs, var ignoreEntOrArrayOfEnts = null, int traceMask = 0, int collisionGroup = 0, vector upDir = null, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceHullSimple( vector startPos, vector endPos, vector hullMin, vector hullMax, entity ignore, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceLine( vector startPos, vector endPos, var ignoreEntOrArrayOfEnts = null, int traceMask = 0, int collisionGroup = 0, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceLineHighDetail( vector startPos, vector endPos, var ignoreEntOrArrayOfEnts = null, int traceMask = 0, int collisionGroup = 0, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceLineNoEnts( vector startPos, vector endPos, int traceMask = 0 )` | global | var | CLIENT, SERVER |
| `TraceLineSimple( vector startPos, vector endPos, entity ignore, entity tracingEntity = null )` | global | var | CLIENT, SERVER |
| `TraceLOSMultiple( starts array, ends array, ent ignoreEntity, TRACE_MASK_* mask, TRACE_COLLISION_GROUP_* group )` | global | bool | CLIENT, SERVER |
| `TraceToLocalPlayer()` | player or NPC | var | CLIENT |
| `TraceToLocalPlayerSimple()` | player or NPC | float | CLIENT |
| `TrackPlayerAllyRevives( int )` | player | void | SERVER |
| `TrackPlayerCharacter( int, string )` | player | void | SERVER |
| `TrackPlayerDamage( int, int )` | player | void | SERVER |
| `TrackPlayerEnemyPing()` | player | void | SERVER |
| `TrackPlayerHotDropped()` | player | void | SERVER |
| `TrackPlayerKills( int, int )` | player | void | SERVER |
| `TrackPlayerLevel( int )` | player | void | SERVER |
| `TrackPlayerLocationPing()` | player | void | SERVER |
| `TrackPlayerMatches( int, int, int, int, int )` | player | void | SERVER |
| `TrackPlayerPing()` | player | void | SERVER |
| `TrackPlayerRelinquished()` | player | void | SERVER |
| `TrackPlayerShots( int, int )` | player | void | SERVER |
| `TrackRankScore( string, int )` | player | void | SERVER |
| `Train_AutoRoll( float, float, float )` | not checked | void | not checked |
| `Train_Follow( entity, float )` | script mover | void | SERVER |
| `Train_GetCurrentSpeed()` | script mover | float | CLIENT, SERVER |
| `Train_GetGoalSpeed()` | script mover | float | CLIENT, SERVER |
| `Train_GetLastDistance()` | not checked | float | not checked |
| `Train_GetLastNode()` | script mover | entity | CLIENT, SERVER |
| `Train_GetLastSpeed()` | script mover | float | CLIENT, SERVER |
| `Train_GetStopNode()` | script mover | entity | CLIENT, SERVER |
| `Train_GetTotalTimeToGoalSpeed()` | script mover | float | CLIENT, SERVER |
| `Train_IsMovingToTrainNode()` | script mover | bool | CLIENT, SERVER |
| `Train_MoveToTrainNode( entity, float, float )` | script mover | void | SERVER |
| `Train_MoveToTrainNodeEx( entity, float, float, float, float )` | script mover | void | SERVER |
| `Train_SetStopNode( entity )` | script mover | void | SERVER |
| `Train_StopImmediately()` | not checked | void | not checked |
| `Train_StopSmoothly()` | not checked | void | not checked |
| `TransferChildrenTo( entity )` | any entity | void | SERVER |
| `TransferTethersToEntity( entity )` | player or NPC | void | SERVER |
| `TransformAttackSpreadToScreenSpace( float )` | player | float | CLIENT |
| `TransitionNPCPathsForEntity( entity, bool )` | global | void | SERVER |
| `TrueTeamSwitch()` | player | void | SERVER |
| `TryClearParent( entity )` | global | void | SERVER |
| `TurnLowHealthEffectsOff()` | player | void | SERVER |
| `TurnLowHealthEffectsOn()` | player | void | SERVER |
| `TurretForceFireWeapon( vector )` | NPC_SentryTurret | void | SERVER |

## U

| Function | On | Gives back | VM |
|---|---|---|---|
| `UnbindAllGamepad()` | not checked | void | not checked |
| `UnforceAutoSprint()` | player | void | SERVER |
| `UnforceCrouch()` | player | void | SERVER |
| `UnforceSlide()` | player | void | SERVER |
| `UnforceStand()` | player | void | SERVER |
| `Unfreeze()` | NPC | void | SERVER |
| `UnfreezeControlsOnClient()` | player | void | CLIENT |
| `UnfreezeControlsOnServer()` | player | void | SERVER |
| `UnhideCrosshairNames()` | player | void | CLIENT |
| `UnhidePlayer()` | player | void | SERVER |
| `UnlinkFromEnt( entity )` | not checked | void | not checked |
| `UnlinkSteamAccount()` | global | void | UI |
| `UnlockWeaponChange()` | player | void | SERVER |
| `UnpauseVideos( int )` | not checked | void | not checked |
| `UnsetUsable()` | not checked | void | not checked |
| `UpdateEnemyMemoryFromTeammates( entity )` | global | void | SERVER |
| `UpdateEnemyMemoryWithinRadius( entity, float )` | global | void | SERVER |
| `UpdateFriendsList()` | global | void | UI |
| `UpdateVisibility()` | HUD element | void | UI |
| `UseableEyePosition( entity )` | player | vector | CLIENT, SERVER |
| `UseButtonPressed()` | player | bool | SERVER |
| `UseHitBoxForTraceCheck()` | any entity | void | SERVER |
| `UsePointCollision()` | TriggerCylinderHeavy | void | SERVER |
| `UserWasGivenTwitchPrimeReward( string )` | player | void | SERVER |
| `UsesClipsForAmmo()` | weapon | bool | CLIENT, SERVER |
| `UseSequenceBounds( bool )` | NPC | void | SERVER |
| `UseServerAngles()` | CascadeLight | void | not checked |

## V

| Function | On | Gives back | VM |
|---|---|---|---|
| `ValidateDataTable( entity, string )` | not checked | void | not checked |
| `ValidateScriptScope()` | any entity | bool | CLIENT, SERVER |
| `ValidateSpottedEnemyForPlayer( entity player, entity target )` | global | bool | SERVER |
| `VectorRotateAxis( vector, vector, float )` | not checked | vector | not checked |
| `Vehicle_SetEyeAngles( vector )` | vehicle | void | SERVER |
| `VehicleForceLaunch()` | vehicle | void | SERVER |
| `VehicleGetPlayerArray()` | PlayerVehicle | var | not checked |
| `VehicleGetPlayerArray()` | vehicle | var | not checked |
| `VehicleGetPlayerCount()` | vehicle | int | not checked |
| `VehiclePlayReliableSoundOnEntityForOccupants( entity, string )` | vehicle | void | SERVER |
| `VehiclePlaySoundOnEntityForNonOccupants( entity, string )` | vehicle | void | SERVER |
| `VehiclePlaySoundOnEntityForOccupants( entity, string )` | vehicle | void | SERVER |
| `VehicleRemoveAllPlayers()` | vehicle | void | SERVER |
| `VehicleRemoveDriver()` | not checked | void | not checked |
| `VehicleSetDriver( entity )` | not checked | void | not checked |
| `VehicleSetType( int )` | not checked | void | not checked |
| `VehicleSetViewOffset( vector )` | vehicle | void | SERVER |
| `VideoOptions_AdaptiveResChanged( var )` | not checked | void | not checked |
| `VideoOptions_AdaptiveResTextChanged( var )` | not checked | void | not checked |
| `VideoOptions_Apply( var )` | not checked | void | not checked |
| `VideoOptions_FillInCurrent( var )` | not checked | void | not checked |
| `VideoOptions_FOVChanged( var )` | not checked | void | not checked |
| `VideoOptions_FOVTextChanged( var )` | not checked | void | not checked |
| `VideoOptions_GetGammaAdjustment()` | not checked | float | not checked |
| `VideoOptions_OnWindowedChanged( var )` | not checked | void | not checked |
| `VideoOptions_RejectNewSettings( var )` | not checked | void | not checked |
| `VideoOptions_ResetResolutionList( var )` | not checked | void | not checked |
| `VideoOptions_ResetToRecommended( var )` | not checked | void | not checked |
| `VideoOptions_ResolutionSelectionChanged( var )` | not checked | void | not checked |
| `VideoOptions_SetGammaAdjustment( float )` | not checked | void | not checked |
| `VideoOptions_TextureStreamBudgetChanged( var )` | not checked | void | not checked |
| `ViewOffsetEntity_Clear()` | player | void | SERVER |
| `ViewOffsetEntity_SetEntity( entity )` | player | void | CLIENT, SERVER |
| `ViewOffsetEntity_SetLerpInTime( float )` | player | void | CLIENT, SERVER |
| `ViewOffsetEntity_SetLerpOutTime( float )` | player | void | CLIENT, SERVER |
| `ViewPunch( vector, float, float, float )` | player | void | SERVER |
| `VortexBulletHitCheck( entity attacker, vector startPos, vector endPos )` | global | var | CLIENT, SERVER |
| `VPKNotifyFile( string )` | not checked | void | not checked |

## W

| Function | On | Gives back | VM |
|---|---|---|---|
| `WantsMatchmaking()` | player | bool | SERVER |
| `WarpEnable()` | not checked | void | not checked |
| `WarpGlobalSettings( float, float, float, float, float )` | not checked | void | not checked |
| `WaypointAddFlag( int )` | not checked | void | not checked |
| `WaypointFocusTracking_Deregister()` | not checked | void | not checked |
| `WaypointFocusTracking_Register()` | not checked | void | not checked |
| `WaypointFocusTracking_TrackPos( entity trackEnt, int trackProp, int customInt )` | not checked | void | not checked |
| `WaypointGetAttachedPOIEnt()` | not checked | entity | not checked |
| `WaypointGetCheckDist()` | not checked | float | not checked |
| `WaypointGetCreationTime()` | not checked | float | not checked |
| `WaypointGetID()` | not checked | int | not checked |
| `WaypointGetLifetime()` | not checked | float | not checked |
| `WaypointGetPOIPosition()` | not checked | vector | not checked |
| `WaypointGetPOIType()` | not checked | int | not checked |
| `WaypointInFocusPrevFrame()` | not checked | bool | not checked |
| `WaypointIsFlagSet( int flag )` | not checked | bool | not checked |
| `WaypointIsInFocus()` | not checked | bool | not checked |
| `WaypointIsVisible()` | not checked | bool | not checked |
| `WaypointRemoveFlag( int )` | PlayerWaypoint | void | not checked |
| `WaypointSetAlwaysVisibleEndTime( float endTime )` | not checked | void | not checked |
| `WaypointSetCheckDist( float dist )` | not checked | void | not checked |
| `WaypointSetID( int id )` | not checked | void | not checked |
| `Weapon_CreateClientOnlyModel( string, vector, vector, bool )` | weapon | entity | CLIENT |
| `Weapon_DestroyClientOnlyModel()` | weapon | void | CLIENT |
| `Weapon_GetClientOnlyModel()` | weapon | entity | CLIENT |
| `Weapon_SetDespawnTime( float )` | global | void | SERVER |
| `WeaponIsPrecached( string weaponName )` | global | bool | SERVER |
| `WeaponModCommand_Add( entity weapon, string modName )` | global | void | not checked |
| `WeaponModCommand_Remove( entity weapon, string modName )` | global | void | not checked |
| `WeaponModCommand_Toggle( string modName )` | global | void | not checked |
| `WhenBuildFlag( string flagName )` | not checked | bool | not checked |

## X

| Function | On | Gives back | VM |
|---|---|---|---|
| `XPChanged()` | player | void | SERVER |

## Z

| Function | On | Gives back | VM |
|---|---|---|---|
| `Zipline_Allow()` | player | void | SERVER |
| `Zipline_DetachEnd()` | Zipline | void | CLIENT, SERVER |
| `Zipline_Disable()` | Zipline | void | SERVER |
| `Zipline_DisableResting()` | Zipline | void | SERVER |
| `Zipline_Disallow()` | player | void | SERVER |
| `Zipline_Enable()` | Zipline | void | SERVER |
| `Zipline_EnableResting()` | Zipline | void | SERVER |
| `Zipline_FindZiplineStationSpotsForProjectile( entity ziplineProjectile, entity hitEntity, vector hitNormal, vector beginStationOrigin, vector beginStationAngles )` | global | var | CLIENT, SERVER |
| `Zipline_GetActiveZipline()` | player | entity | CLIENT, SERVER |
| `Zipline_GetBeginStation()` | player | entity | SERVER |
| `Zipline_GetLastZipline()` | player | entity | CLIENT, SERVER |
| `Zipline_IsEnabled()` | Zipline | bool | CLIENT, SERVER |
| `Zipline_IsEndDetached()` | Zipline | bool | CLIENT, SERVER |
| `Zipline_IsVertical()` | Zipline | bool | CLIENT, SERVER |
| `Zipline_IsZipliningVertically()` | player | bool | CLIENT, SERVER |
| `Zipline_SetBeginStation( entity, int )` | player | void | SERVER |
| `Zipline_Stop()` | player | void | SERVER |
| `Zipline_TryUse()` | player | bool | SERVER |
| `Zipline_WakeUp()` | Zipline | void | SERVER |
| `ZiplineGrenadeHasValidSpot()` | weapon | bool | CLIENT, SERVER |
