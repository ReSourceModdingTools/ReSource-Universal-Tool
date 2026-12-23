"""Generate S3 weapon behavior adapters from explicit, asset-independent inputs.

Generated hooks compose with the original weapon callbacks. This module never
executes source VScript or infers arbitrary gameplay behavior from asset names.
"""

import copy
import json
import math
from pathlib import Path
import re

SCHEMA = "resource-weapon-runtime-v1"
HERE = Path(__file__).resolve().parent
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*\Z")


def identifier(value, label):
    if not isinstance(value, str) or not IDENTIFIER.fullmatch(value):
        raise ValueError(f"{label} must be a script identifier")
    return value


def text(value, label):
    if not isinstance(value, str) or not value or any(c in value for c in '\0\r\n'):
        raise ValueError(f"{label} must be nonempty text without NUL or line breaks")
    return json.dumps(value, ensure_ascii=True)


def number(value, label, minimum=0.0, maximum=None):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        raise ValueError(f"{label} must be finite numeric data")
    if value < minimum or maximum is not None and value > maximum:
        raise ValueError(f"{label} is outside its supported range")
    return repr(float(value))


def integer(value, label, minimum=0, maximum=None):
    if type(value) is not int or value < minimum or maximum is not None and value > maximum:
        raise ValueError(f"{label} must be an integer in its supported range")
    return str(value)


def setting(value):
    return "eWeaponVar." + identifier(value, "Weapon setting")


def fill(source, values):
    for token, value in values.items():
        source = source.replace("@" + token + "@", value)
    return source


def template(name, values):
    path = HERE / ("weapon_runtime_" + name + ".gnut")
    if not path.is_file():
        raise ValueError(f"Supply your own runtime script template at {path} or disable this adapter.")
    return fill(path.read_text(encoding="utf-8"), values)


def source_expression(source, features):
    kind = source.get("type")
    if kind == "material":
        features.add("material_runtime_plugin")
        return (
            "ResourceMaterial_GetEngineFloat(weapon, "
            + text(source["material"], "Material")
            + ", "
            + text(source["parameter"], "Material parameter")
            + ")"
        )
    if kind == "clip_fraction":
        return "@P@_ReadClipHeat(weapon)"
    if kind == "charge_fraction":
        return "weapon.GetWeaponChargeFraction()"
    raise ValueError("Heat source must be material, clip_fraction or charge_fraction")


def combo_runtime(combo):
    if not combo:
        return "", {}
    conditions = []
    for key, operator in (("require_all", " && "), ("require_any", " || ")):
        buttons = combo.get(key, [])
        if not isinstance(buttons, list):
            raise ValueError(f"{key} must be an array of input constants")
        checks = ["owner.IsInputCommandHeld(" + identifier(v, "Input button") + ")" for v in buttons]
        if checks:
            conditions.append("(" + operator.join(checks) + ")")
    forbidden = combo.get("forbid", [])
    if not isinstance(forbidden, list):
        raise ValueError("forbid must be an array of input constants")
    conditions.extend("!owner.IsInputCommandHeld(" + identifier(v, "Input button") + ")" for v in forbidden)
    if not conditions:
        raise ValueError("A milestone combo requires at least one held-input condition")
    if not isinstance(combo.get("sounds", []), list):
        raise ValueError("Combo sounds must be an array of sound events")
    values = {
        "MILESTONE": integer(combo["milestone"], "Combo milestone"),
        "MOD": text(combo["mod"], "Combo mod"),
        "CONDITION": " && ".join(conditions),
        "DRYFIRE": " weapon.ForceDryfireEvent()" if combo.get("force_dryfire", False) else "",
        "COMBO_SOUNDS": "\n".join(
            " EmitSoundOnEntity(owner, " + text(v, "Combo sound") + ")" for v in combo.get("sounds", [])
        ),
    }
    updates = combo.get("mod_settings", {})
    if not isinstance(updates, dict) or any(
        not isinstance(k, str) or not isinstance(v, (str, int, float)) for k, v in updates.items()
    ):
        raise ValueError("Combo mod_settings must contain scalar weapon config values")
    return template("combo", values), {combo["mod"]: copy.deepcopy(updates)}


def client_runtime(profile, features):
    heat = profile.get("heat", {})
    warning = profile.get("warning")
    if not heat and not warning:
        return ""
    effect = heat.get("world_effect")
    state, inactive, effect_code, effect_update = "", "", "", ""
    if effect:
        cp = integer(effect["control_point"], "Heat control point", minimum=1, maximum=63)
        values = {
            "ATTACHMENT": text(effect["attachment"], "Effect attachment"),
            "ANCHOR": text(effect["anchor_model"], "Anchor model"),
            "EFFECT": text(effect["asset"], "Effect asset"),
            "CP": cp,
            "RISE": number(effect["rise_seconds"], "Rise response", minimum=0.000001),
            "FALL": number(effect["fall_seconds"], "Fall response", minimum=0.000001),
            "EPSILON": number(effect["stop_epsilon"], "Stop epsilon", minimum=0.000000001, maximum=1.0),
        }
        effect_code = template("effect", values)
        state = " @P@_EffectState fx\n OnThreadEnd(void function() : (fx) { @P@_StopEffect(fx) })\n"
        inactive = "   @P@_StopEffect(fx)"
        effect_update = fill(
            '''
   if (fx.model != null && (!visible || fx.model != model))
    @P@_StopEffect(fx)
   float target = visible ? heat : 0.0
   float response = target > fx.strength ? @RISE@ : @FALL@
   fx.strength += (target - fx.strength) * elapsed / (response + elapsed)
   if (visible && heat > 0.0 && !fx.emitting)
    @P@_StartEffect(fx, model)
   if (fx.handle >= 0 && EffectDoesExist(fx.handle))
    EffectSetControlPointVector(fx.handle, @CP@, <fx.strength,0,0>)
   if (fx.emitting && heat <= 0.0 && fx.strength < @EPSILON@)
   {
    if (EffectDoesExist(fx.handle))
     EffectStop(fx.handle, false, false)
    fx.emitting = false
   }
''',
            values,
        )
    warning_update = ""
    if warning:
        state += " float nextWarning = 0.0\n int previousAmmo = equipped.GetWeaponPrimaryClipCount()\n"
        warning_update = fill(
            '''
   int ammo = weapon.GetWeaponPrimaryClipCount()
   if (visible && ammo > 0 && ammo < previousAmmo && now >= nextWarning)
   {
    float ornull warningValue = @WARNING_SOURCE@
    if (warningValue != null && expect float(warningValue) >= @THRESHOLD@)
    {
     EmitSoundOnEntity(owner, @SOUND@)
     nextWarning = now + max(@INTERVAL@, GetSoundDuration(@SOUND@))
    }
   }
   previousAmmo = ammo
''',
            {
                "WARNING_SOURCE": source_expression(warning["source"], features),
                "THRESHOLD": number(warning["threshold"], "Warning threshold", maximum=1.0),
                "SOUND": text(warning["event"], "Warning event"),
                "INTERVAL": number(warning["minimum_interval"], "Warning minimum interval", minimum=0.000001),
            },
        )
    binding_update = ""
    binding = heat.get("material_binding")
    if binding:
        features.add("material_runtime_plugin")
        binding_update = fill(
            "   ResourceMaterial_SetFloatForModel(model, @MATERIAL@, @PARAMETER@, heat, @MODEL@)\n",
            {
                "MATERIAL": text(binding["material"], "Bound material"),
                "PARAMETER": text(binding["parameter"], "Bound parameter"),
                "MODEL": text(binding["model"], "Bound model"),
            },
        )
        if binding.get("enable_native_binding", False):
            state += " bool bindingEnabled = false\n"
            inactive += "\n   bindingEnabled = false"
            binding_update += (
                "   if (!bindingEnabled)\n    bindingEnabled = ResourceMaterial_TestEnableBindingFor("
                + text(binding["material"], "Bound material")
                + ")\n"
            )
    heat_read = ""
    if heat:
        heat_read = (
            "   float ornull heatValue = "
            + source_expression(heat["source"], features)
            + "\n   float heat = heatValue == null ? 0.0 : clamp(expect float(heatValue), 0.0, 1.0)"
        )
    return effect_code + template(
        "client",
        {
            "CLIENT_STATE": state,
            "INACTIVE": inactive,
            "CLIENT_TIMING": " float previousTime = Time()" if effect else "",
            "CLIENT_ELAPSED": "  float elapsed = max(0.0, now - previousTime)\n  previousTime = now" if effect else "",
            "HEAT_READ": heat_read,
            "WARNING_UPDATE": warning_update,
            "EFFECT_UPDATE": effect_update,
            "BINDING_UPDATE": binding_update,
        },
    )


def server_runtime(profile):
    regen = profile.get("regeneration")
    if not regen:
        return ""
    forced = regen.get("forced_reload")
    combo = profile.get("milestone_combo")
    state, declarations, forced_code = "", "", ""
    if forced:
        flags = forced["flags"]
        if not isinstance(flags, list) or not flags:
            raise ValueError("Forced activity flags must be a nonempty array")
        callback = forced.get("start_callback")
        start = "    " + identifier(callback, "Forced reload start callback") + "(weapon, 0)" if callback else ""
        checkpoint = ""
        if combo:
            checkpoint = fill(
                '''
     float reloadTime = weapon.GetWeaponSettingFloat(@DURATION@)
     float checkpointStart = weapon.GetWeaponSettingFloat(@START@)
     float checkpointEnd = weapon.GetWeaponSettingFloat(@END@)
     if (reloadTime > 0.0 && checkpointStart > checkpointEnd && checkpointEnd >= 0.0)
     {
      float remaining = (finished - Time()) * reloadTime / duration
      if (remaining <= checkpointStart && remaining > checkpointEnd)
       @P@_TryCombo(weapon, owner, @MILESTONE@)
     }
''',
                {
                    "DURATION": setting(forced["duration_setting"]),
                    "START": setting(combo["start_remaining_setting"]),
                    "END": setting(combo["end_remaining_setting"]),
                    "MILESTONE": integer(combo["milestone"], "Combo milestone"),
                },
            )
        refill = (
            "     weapon.SetWeaponPrimaryClipCountNoRegenReset(weapon.GetWeaponPrimaryClipCountMax())"
            if forced.get("refill_on_completion", False)
            else "     // The source callback owns ammunition completion."
        )
        state = "struct @P@_RegenState\n{\n bool forced = false\n}\n"
        declarations = ''' @P@_RegenState state
 OnThreadEnd(void function() : (weapon, state) {
  if (state.forced && IsValid(weapon) && weapon.IsInCustomActivity())
   weapon.StopCustomActivity()
 })'''
        forced_code = template(
            "forced",
            {
                "ACTIVITY": text(forced["activity"], "Forced activity"),
                "FLAGS": " | ".join(identifier(v, "Activity flag") for v in flags),
                "FORCED_START": start,
                "CHECKPOINT": checkpoint,
                "REFILL": refill,
            },
        )
    return template(
        "regeneration",
        {
            "REGEN_STATE_TYPE": state,
            "REGEN_STATE": declarations,
            "FORCED_RELOAD": forced_code,
            "DELAY_SETTING": setting(regen["delay_setting"]),
            "RATE_SETTING": setting(regen["rate_setting"]),
        },
    )


def generate_runtime(profile, weapon_settings=None):
    """Return text files, callback hooks, script includes and weapon config updates.

    Call ``init_hook`` once in the mod initialization callback on each VM. Invoke
    hooks alongside the original callbacks. A forced_reload.start_callback must
    identify the source reload handler, which accepts (entity, int).
    """
    if not isinstance(profile, dict) or profile.get("schema") != SCHEMA:
        raise ValueError("Expected resource-weapon-runtime-v1 profile")
    profile = copy.deepcopy(profile)
    prefix = identifier(profile["namespace"], "Runtime namespace")
    text(profile["weapon_class"], "Weapon class")
    if not any(profile.get(key) for key in ("heat", "warning", "regeneration", "milestone_combo")):
        raise ValueError("A runtime profile requires at least one behavior")
    if profile.get("heat") and not (profile["heat"].get("world_effect") or profile["heat"].get("material_binding")):
        raise ValueError("Heat requires a world_effect or material_binding consumer")
    features = set()
    combo_code, mod_updates = combo_runtime(profile.get("milestone_combo"))
    client = client_runtime(profile, features)
    server = server_runtime(profile)
    callbacks = {
        key: prefix + "_" + suffix
        for key, suffix in (
            ("OnWeaponActivate", "Activate"),
            ("OnWeaponDeactivate", "Deactivate"),
            ("OnWeaponPrimaryAttack", "PrimaryAttack"),
            ("OnWeaponReload", "Reload"),
        )
    }
    clip = ""
    if any(profile.get(key, {}).get("source", {}).get("type") == "clip_fraction" for key in ("heat", "warning")):
        clip = '''
float function @P@_ReadClipHeat(entity weapon)
{
 int capacity = weapon.GetWeaponPrimaryClipCountMax()
 if (capacity <= 0)
  return 0.0
 return clamp(1.0 - float(weapon.GetWeaponPrimaryClipCount()) / float(capacity), 0.0, 1.0)
}
'''
    init, activate, deactivate, attack, reload = "", "", "", "", ""
    regen = profile.get("regeneration")
    if regen:
        start = " weapon.Signal(@SERVER_SIGNAL@)\n thread @P@_Regenerate(weapon)\n"
        init += "#if SERVER\n RegisterSignal(@SERVER_SIGNAL@)\n#endif\n"
        activate += "#if SERVER\n" + start + "#endif\n"
        attack += "#if SERVER\n" + start + "#endif\n"
        if not regen.get("continue_holstered", False):
            deactivate += "#if SERVER\n weapon.Signal(@SERVER_SIGNAL@)\n#endif\n"
    if profile.get("milestone_combo"):
        activate += "#if SERVER\n @P@_TryCombo(weapon, weapon.GetOwner(), weapon.GetReloadMilestoneIndex())\n#endif\n"
        reload += "#if SERVER\n @P@_TryCombo(weapon, weapon.GetOwner(), milestone)\n#endif\n"
    if client:
        init += "#if CLIENT\n RegisterSignal(@CLIENT_SIGNAL@)\n#endif\n"
        activate += '''#if CLIENT
 entity owner = weapon.GetOwner()
 if (IsValid(owner) && owner == GetLocalViewPlayer())
 {
  weapon.Signal(@CLIENT_SIGNAL@)
  thread @P@_ClientLoop(owner, weapon)
 }
#endif
'''
        deactivate += "#if CLIENT\n weapon.Signal(@CLIENT_SIGNAL@)\n#endif\n"
    effect = profile.get("heat", {}).get("world_effect")
    if effect:
        init += " PrecacheParticleSystem($" + text(effect["asset"], "Effect asset") + ")\n"
    contents = {
        "OnWeaponActivate": activate,
        "OnWeaponDeactivate": deactivate,
        "OnWeaponPrimaryAttack": attack,
        "OnWeaponReload": reload,
    }
    callbacks = {key: value for key, value in callbacks.items() if contents[key]}
    declarations = "\n".join("global function " + name for name in [prefix + "_Init", *callbacks.values()])
    body = "// Generated profile-driven weapon runtime adapter.\n" + declarations + "\n" + clip
    body += "\n#if SERVER\n" + combo_code + server + "\n#endif\n"
    if client:
        body += "\n#if CLIENT\n" + client + "\n#endif\n"
    for suffix, arguments, content in (
        ("Init", "", init),
        ("Activate", "entity weapon", activate),
        ("Deactivate", "entity weapon", deactivate),
        ("PrimaryAttack", "entity weapon", attack),
        ("Reload", "entity weapon, int milestone", reload),
    ):
        if suffix == "Init" or content:
            body += "\nvoid function @P@_" + suffix + "(" + arguments + ")\n{\n" + content + "}\n"
    body = fill(
        body,
        {
            "P": prefix,
            "CLIENT_SIGNAL": text(prefix + "_ClientHeat", "Client signal"),
            "SERVER_SIGNAL": text(prefix + "_Regeneration", "Server signal"),
        },
    )
    if re.search(r"@[A-Z_]+@", body):
        raise ValueError("Unexpanded runtime template token")
    referenced = sorted(set(re.findall(r"eWeaponVar\.([A-Za-z_][A-Za-z0-9_]*)", body)))
    if weapon_settings is not None:
        missing = [key for key in referenced if key not in weapon_settings]
        if missing:
            raise ValueError("Runtime settings absent from weapon config: " + ", ".join(missing))
    filename = "sh_" + prefix.lower() + "_runtime.gnut"
    return {
        "schema": "resource-weapon-runtime-result-v1",
        "profile": profile,
        "files": {"scripts/vscripts/" + filename: body},
        "init_hook": prefix + "_Init",
        "script_includes": {"SERVER": [filename], "CLIENT": [filename]},
        "callback_hooks": callbacks,
        "callback_signatures": {
            key: (["entity weapon", "int milestone"] if key == "OnWeaponReload" else ["entity weapon"])
            for key in callbacks
        },
        "config_updates": copy.deepcopy(profile.get("config_settings", {})),
        "mod_updates": mod_updates,
        "required_features": sorted(features),
        "referenced_settings": referenced,
    }
