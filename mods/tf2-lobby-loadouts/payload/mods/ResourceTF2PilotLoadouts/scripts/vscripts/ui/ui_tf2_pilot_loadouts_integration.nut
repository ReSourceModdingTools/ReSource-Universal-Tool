untyped

global function UICodeCallback_ResourceTitanfallPilotLoadouts_ModInit
global function TF2PilotLoadouts_Open
global function TF2PilotLoadouts_DevRows

struct
{
 bool entryInstalled = false
 bool menusCreated = false
} file

void function UICodeCallback_ResourceTitanfallPilotLoadouts_ModInit()
{
 AddUICallback_OnInitMenus(TF2PilotLoadouts_RegisterMenu)
 if (!("resourceDevMenu" in getroottable()))
  getroottable().resourceDevMenu <- {}
 getroottable().resourceDevMenu["ResourceTitanfallPilotLoadouts"] <- "TF2PilotLoadouts_DevRows"
}

array function TF2PilotLoadouts_DevRows()
{
 // An action, not a page: the game also runs every page while it builds its command aliases.
 return [ { section = "Abilities and equipment", label = "Titanfall 2 Pilot loadouts", action = "TF2PilotLoadouts_Open", cheats = false } ]
}

void function TF2PilotLoadouts_RegisterMenu()
{
 // Mod preload packages arrive after the initial frontend UI setup.
 // Install only the stock-menu entry here; create asset-backed menus in game.
 thread TF2PilotLoadouts_InstallPauseEntry()
}

void function TF2PilotLoadouts_InstallPauseEntry()
{
 while (!("InGameMPMenu" in uiGlobal.menus))
  WaitFrame()
 if (file.entryInstalled)
  return
 AddMenuFooterOption(GetMenu("InGameMPMenu"), LEFT, BUTTON_X, true,
  "%[X_BUTTON|]% Pilot Loadouts", "Pilot Loadouts", TF2PilotLoadouts_OpenFromFooter, TF2PilotLoadouts_IsAvailable)
 file.entryInstalled = true
}

bool function TF2PilotLoadouts_IsAvailable()
{
 return IsFullyConnected()
}

void function TF2PilotLoadouts_OpenFromFooter(var button)
{
 TF2PilotLoadouts_Open()
}

void function TF2PilotLoadouts_Open()
{
 if (!TF2PilotLoadouts_IsAvailable())
  return
 if (!file.menusCreated)
 {
  var selection = AddMenu("TF2LoadoutSelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/abilityselect.menu", InitTF2LoadoutSelectionMenu)
  var overview = AddMenu("TF2PilotLoadoutsOverview", $"scripts/resource/ui/menus/resource_tf2_loadout/pilotloadouts.menu", InitTF2PilotLoadoutsOverview)
  var loadouts = AddMenu("TF2PilotLoadoutsMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/editpilotloadout.menu", InitTF2PilotLoadoutsMenu)
  var wideSelection = AddMenu("TF2WideSelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/weaponselect.menu", InitTF2WideSelectionMenu)
  var categorySelection = AddMenu("TF2CategorySelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/categoryselect.menu", InitTF2CategorySelectionMenu)
  var camoSelection = AddMenu("TF2CamoSelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/camoselect.menu", InitTF2CamoSelectionMenu)
  var modSelection = AddMenu("TF2ModSelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/modselect.menu", InitTF2ModSelectionMenu)
  var pilotSelection = AddMenu("TF2PilotSelectionMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/pilotselect.menu", InitTF2PilotSelectionMenu)
  var boostSelection = AddMenu("TF2BoostMenu", $"scripts/resource/ui/menus/resource_tf2_loadout/burn_cards.menu", InitTF2BoostMenu)
  InitTF2LoadoutSelectionMenu(selection)
  InitTF2CategorySelectionMenu(categorySelection)
  InitTF2CamoSelectionMenu(camoSelection)
  InitTF2ModSelectionMenu(modSelection)
  InitTF2PilotSelectionMenu(pilotSelection)
  InitTF2WideSelectionMenu(wideSelection)
  InitTF2BoostMenu(boostSelection)
  InitTF2PilotLoadoutsMenu(loadouts)
  InitTF2PilotLoadoutsOverview(overview)
  TF2PilotLoadouts_InitLateMenu(selection)
  TF2PilotLoadouts_InitLateMenu(categorySelection)
  TF2PilotLoadouts_InitLateMenu(camoSelection)
  TF2PilotLoadouts_InitLateMenu(modSelection)
  TF2PilotLoadouts_InitLateMenu(pilotSelection)
  TF2PilotLoadouts_InitLateMenu(wideSelection)
  TF2PilotLoadouts_InitLateMenu(boostSelection)
  TF2PilotLoadouts_InitLateMenu(loadouts)
  TF2PilotLoadouts_InitLateMenu(overview)
  // Native resource defaults must not leave the unopened sibling over input.
  CloseMenu(selection)
  CloseMenu(categorySelection)
  CloseMenu(camoSelection)
  CloseMenu(modSelection)
  CloseMenu(pilotSelection)
  CloseMenu(wideSelection)
  CloseMenu(boostSelection)
  CloseMenu(loadouts)
  CloseMenu(overview)
  file.menusCreated = true
 }
 // The answer of the server opens the menu.
 TF2Loadout_AskAvailable()
}

// Mirror the stock initialization needed by menus created after InitMenus.
void function TF2PilotLoadouts_InitLateMenu(var menu)
{
 foreach (var button in GetElementsByClassname(menu, "DefaultFocus"))
  uiGlobal.panelData[Hud_GetParent(button)].defaultFocus = button
 foreach (var elem in GetElementsByClassname(menu, "EnableKeyBindingIcons"))
  Hud_EnableKeyBindingIcons(elem)
 foreach (var elem in GetElementsByClassname(menu, "LeftFooterSizerClass"))
  Hud_EnableKeyBindingIcons(elem)
 foreach (var elem in GetElementsByClassname(menu, "LeftRuiFooterButtonClass"))
  Hud_AddEventHandler(elem, UIE_CLICK, TF2PilotLoadouts_FooterClicked)
 foreach (var elem in GetElementsByClassname(menu, "RightRuiFooterButtonClass"))
  Hud_AddEventHandler(elem, UIE_CLICK, TF2PilotLoadouts_FooterClicked)
}

void function TF2PilotLoadouts_FooterClicked(var button)
{
 if (!("input" in button.s))
  return
 int input = expect int( button.s.input )
 var menu = GetParentMenu(button)
 if (input in uiGlobal.menuData[menu].registeredInput)
 {
  void functionref( var ) activateFunc = uiGlobal.menuData[menu].registeredInput[input]
  if (activateFunc != null)
   activateFunc(button)
 }
}
