#include "tier0/dbg.h"
#include "game/client/icliententitylist.h"
#include "pluginsystem/ipluginsystem.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"

#include "vscript/vscript.h"
#include "vscript/languages/squirrel_re/vsquirrel.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "material_catalog.h"
#include "script_material_sdk.h"
#include "script_material_values.h"
#include "foundation/plugin_output.hpp"

namespace resource::materials::sdk
{
namespace
{
Host callbacks{};
IPluginSystem *installedIn{};
IClientEntityList *clientEntities{};
ISquirrelVMBridge *squirrel{};
constexpr char Registration[] = "ResourceMaterial_RegisterClientFunctions";
constexpr std::size_t EntityObjectPointer = 0x50;
constexpr std::size_t ClientReferenceHandle = 0x08;

struct ScriptTarget
{
    ScriptValues *values;
    std::uint64_t session;
    MaterialKey key;
    PropertyInfo property;
    IClientEntity *entity;
    std::string_view route;
};

// Longest catalog property name: a script name longer than this can never match, whatever the catalog holds.
constexpr std::size_t PropertyNameLength = [] {
    std::size_t longest = 0;
    for (const auto &info : PropertyCatalog)
        longest = (std::max)(longest, info.name.size());
    return longest;
}();

std::optional<PropertyInfo> ParseProperty(std::string_view name)
{
    for (const auto &info : PropertyCatalog)
        if (name == info.name)
            return info;
    return std::nullopt;
}

bool IsClientVM(HSQUIRRELVM vm)
{
    return installedIn && vm && vm->_sharedstate && vm->_sharedstate->GetScriptVM() &&
           vm->_sharedstate->GetScriptVM()->GetContext() == SQCONTEXT::CLIENT;
}

std::optional<std::string_view> ReadString(HSQUIRRELVM vm, int index, std::size_t maxLength)
{
    const SQChar *text = nullptr;
    if (SQ_FAILED(squirrel->StackGetString(vm, index, &text)) || !text)
        return std::nullopt;
    std::size_t length = 0;
    while (length <= maxLength && text[length])
        ++length;
    if (length == 0 || length > maxLength)
        return std::nullopt;
    return std::string_view(text, length);
}

// The entity of the first argument and its handle, or nullptr when it is gone.
IClientEntity *ReadEntity(HSQUIRRELVM vm, std::uint32_t &rawHandle)
{
    if (!IsClientVM(vm))
        return nullptr;
    HSQOBJECT object{};
    if (SQ_FAILED(squirrel->StackGetObject(vm, 2, &object)) || object._type != OT_ENTITY || !object._unVal.pInstance)
        return nullptr;
    // Stock sq_getentity reads this object payload for a method receiver.
    // Use the typed stack object to preserve full client-only entry indices.
    IClientEntity *entity = nullptr;
    std::memcpy(&entity, reinterpret_cast<const char *>(object._unVal.pInstance) + EntityObjectPointer, sizeof(entity));
    if (!entity)
        return nullptr;
    std::memcpy(&rawHandle, reinterpret_cast<const char *>(entity) + ClientReferenceHandle, sizeof(rawHandle));
    const CBaseHandle nativeHandle(static_cast<unsigned long>(rawHandle));
    return nativeHandle.IsValid() && clientEntities->GetClientEntityFromHandle(nativeHandle) == entity ? entity : nullptr;
}

std::optional<ScriptTarget> Resolve(HSQUIRRELVM vm, bool engineRead = false)
{
    std::uint32_t rawHandle = UINT32_MAX;
    IClientEntity *const entity = ReadEntity(vm, rawHandle);
    if (!entity)
        return std::nullopt;
    const auto route = ReadString(vm, 3, 240);
    const auto name = ReadString(vm, 4, PropertyNameLength);
    const auto property = name ? ParseProperty(*name) : std::nullopt;
    if (!route || !property)
        return std::nullopt;

    std::uint64_t session = 0;
    auto *values = callbacks.activeValues(session);
    if (!values || !session)
        return std::nullopt;
    std::uint64_t material = 0;
    const bool approved = callbacks.resolveMaterial(*route, material) && material != 0;
    if (!approved && (!engineRead || !callbacks.readCatalogEngine))
        return std::nullopt;
    // This SDK revision's GetEntryIndex() returns the packed value unchanged.
    const std::uint32_t index = rawHandle & ENT_ENTRY_MASK;
    const std::uint32_t serial = rawHandle >> NUM_SERIAL_NUM_SHIFT_BITS;
    return ScriptTarget{values, session, {approved ? material : 0, index, serial}, *property, entity, *route};
}

bool CanReturn(HSQUIRRELVM vm)
{
    if (!squirrel || !vm || !vm->_sharedstate)
        return false;
    if (vm->_sharedstate->_internal_error)
    {
        squirrel->ThrowError(vm->_sharedstate->GetScriptVM(), vm);
        return false;
    }
    return true;
}

SQRESULT PushResult(HSQUIRRELVM vm, bool result)
{
    if (!CanReturn(vm))
        return SQ_ERROR;
    squirrel->StackPushBool(vm, result);
    return SQ_OK;
}

SQRESULT FinishWrite(HSQUIRRELVM vm, const ScriptTarget &target, bool success)
{
    if (success && callbacks.onWrite)
        callbacks.onWrite(target.session, target.key, *target.entity);
    return PushResult(vm, success);
}

// The part of the game's own skin setter after its refusal of every entity this client does not predict. nullptr on another game build.
using SetSkin = void (*)(void *animating, int skin);
SetSkin FindSetSkin()
{
    constexpr std::uintptr_t SetSkinRva = 0x5f9e20;
    constexpr unsigned char Code[] = {0x39, 0x91, 0x48, 0x0e, 0, 0, 0x74, 0x0b, 0x89, 0x91, 0x48, 0x0e, 0, 0, 0xe9};
    const auto at = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)) + SetSkinRva;
    return std::memcmp(reinterpret_cast<const void *>(at), Code, sizeof(Code)) == 0 ? reinterpret_cast<SetSkin>(at) : nullptr;
}

SQRESULT ClientScript_ResourceMaterial_SetSkin(HSQUIRRELVM vm)
{
    static const SetSkin setSkin = FindSetSkin();
    constexpr std::size_t GetBaseAnimating = 0x110 / sizeof(void *);
    std::uint32_t handle = UINT32_MAX;
    IClientEntity *const entity = ReadEntity(vm, handle);
    SQInteger skin = 0;
    if (!setSkin || !entity || SQ_FAILED(squirrel->StackGetInteger(vm, 3, &skin)) || skin < 0)
        return PushResult(vm, false);
    void *const base = entity->GetBaseEntity();
    void *const animating = base ? (*static_cast<void *(***)(void *)>(base))[GetBaseAnimating](base) : nullptr;
    if (animating)
        setSkin(animating, static_cast<int>(skin));
    return PushResult(vm, animating != nullptr);
}

SQRESULT ClientScript_ResourceMaterial_SetFloat(HSQUIRRELVM vm)
{
    const auto target = Resolve(vm);
    SQFloat value = 0;
    if (!target || target->property.width != 1 || SQ_FAILED(squirrel->StackGetFloat(vm, 5, &value)))
        return PushResult(vm, false);
    return FinishWrite(vm, *target,
                       target->values->Set(target->session, target->key, target->property.property, {value, 0, 0}, 1));
}

SQRESULT ClientScript_ResourceMaterial_SetFloatForModel(HSQUIRRELVM vm)
{
    const auto target = Resolve(vm);
    const auto model = ReadString(vm, 6, 240);
    SQFloat value = 0;
    if (!target || !model || target->property.width != 1 || !callbacks.selectModel ||
        SQ_FAILED(squirrel->StackGetFloat(vm, 5, &value)) ||
        !callbacks.selectModel(target->session, target->key, *model))
        return PushResult(vm, false);
    return FinishWrite(vm, *target,
                       target->values->Set(target->session, target->key, target->property.property, {value, 0, 0}, 1));
}

SQRESULT ClientScript_ResourceMaterial_SetVector(HSQUIRRELVM vm)
{
    const auto target = Resolve(vm);
    const SQVector3D *value = nullptr;
    if (!target || target->property.width == 1 || SQ_FAILED(squirrel->StackGetVector(vm, 5, &value)) || !value)
        return PushResult(vm, false);
    if (target->property.width == 2 && value->z != 0)
        return PushResult(vm, false);
    return FinishWrite(vm, *target,
                       target->values->Set(target->session, target->key, target->property.property,
                                           {value->x, value->y, value->z}, target->property.width));
}

enum class ReadSource
{
    Override,
    Default,
    Engine
};

template <ReadSource source, bool vector> SQRESULT ReadValue(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;

    std::optional<PropertyInfo> property;
    std::optional<std::array<float, 3>> value;
    unsigned width = 0;
    if constexpr (source == ReadSource::Default)
    {
        const auto route = ReadString(vm, 2, 240);
        const auto name = ReadString(vm, 3, 96);
        property = name ? ParseProperty(*name) : std::nullopt;
        std::uint64_t session = 0;
        std::uint64_t material = 0;
        const auto *values = callbacks.activeValues(session);
        if (values && route && property && (property->width > 1) == vector && callbacks.readDefault &&
            callbacks.resolveMaterial(*route, material) &&
            (values->SupportedProperties(session, material) & PropertyMask(property->property)))
        {
            value = callbacks.readDefault(material, property->property);
            width = property->width;
        }
        if (!value && route && name)
        {
            if (const auto authored = catalog::ReadNumeric(*route, *name); authored && (authored->width > 1) == vector)
            {
                value = authored->value;
                width = authored->width;
            }
        }
    }
    else
    {
        const auto target = Resolve(vm, source == ReadSource::Engine);
        if (target && (target->property.width > 1) == vector)
        {
            property = target->property;
            width = property->width;
            if constexpr (source == ReadSource::Override)
                value = target->values->Get(target->session, target->key, property->property);
            else
            {
                if (callbacks.readEngine &&
                    (target->values->SupportedProperties(target->session, target->key.material) &
                     PropertyMask(property->property)))
                    value = callbacks.readEngine(target->key, property->property, *target->entity);
                if (!value && callbacks.readCatalogEngine)
                    value = callbacks.readCatalogEngine(target->route, property->property, *target->entity);
            }
        }
    }

    if (!CanReturn(vm))
        return SQ_ERROR;
    if (!value ||
        !std::all_of(value->begin(), value->begin() + width, [](float component) { return std::isfinite(component); }))
    {
        squirrel->StackPushNull(vm);
    }
    else if constexpr (vector)
    {
        const SQVector3D result{(*value)[0], (*value)[1], width == 3 ? (*value)[2] : 0.0f};
        squirrel->StackPushVector(vm, &result);
    }
    else
    {
        squirrel->StackPushFloat(vm, (*value)[0]);
    }
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_GetAuthoredProperties(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;
    const auto id = ReadString(vm, 2, 240);
    if (!CanReturn(vm))
        return SQ_ERROR;
    const auto fields = id ? catalog::ListFields(*id) : std::string{};
    squirrel->StackPushString(vm, fields.c_str(), -1);
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_GetAuthoredField(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;
    const auto id = ReadString(vm, 2, 240);
    const auto field = ReadString(vm, 3, 96);
    if (!CanReturn(vm))
        return SQ_ERROR;
    const auto value = id && field ? catalog::ReadField(*id, *field) : std::nullopt;
    if (value)
        squirrel->StackPushString(vm, value->data(), static_cast<SQInteger>(value->size()));
    else
        squirrel->StackPushNull(vm);
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_Clear(HSQUIRRELVM vm)
{
    const auto target = Resolve(vm);
    if (!target)
        return PushResult(vm, false);
    return FinishWrite(vm, *target, target->values->Clear(target->session, target->key, target->property.property));
}

SQRESULT ClientScript_ResourceMaterial_GetSupportedProperties(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;
    const auto route = ReadString(vm, 2, 240);
    if (!CanReturn(vm))
        return SQ_ERROR;
    std::uint64_t session = 0;
    std::uint64_t material = 0;
    const auto *values = callbacks.activeValues(session);
    std::string names;
    if (values && session && route && callbacks.resolveMaterial(*route, material))
    {
        const auto mask = values->SupportedProperties(session, material);
        for (const auto &info : PropertyCatalog)
        {
            if ((mask & PropertyMask(info.property)) == 0)
                continue;
            if (!names.empty())
                names += ' ';
            names += info.name;
        }
    }
    squirrel->StackPushString(vm, names.c_str(), -1);
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_TestStartObservation(HSQUIRRELVM vm)
{
    return PushResult(vm, installedIn && callbacks.startObservation && callbacks.startObservation());
}

SQRESULT ClientScript_ResourceMaterial_ProjectWorldDecal(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;
    const auto route = ReadString(vm, 2, 240);
    const SQVector3D *position = nullptr;
    const SQVector3D *normal = nullptr;
    SQFloat scale{}, fadeDelay{}, fadeDuration{};
    const char *status = "invalid_arguments";
    if (route && callbacks.projectWorldDecal && SQ_SUCCEEDED(squirrel->StackGetVector(vm, 3, &position)) && position &&
        SQ_SUCCEEDED(squirrel->StackGetVector(vm, 4, &normal)) && normal &&
        SQ_SUCCEEDED(squirrel->StackGetFloat(vm, 5, &scale)) &&
        SQ_SUCCEEDED(squirrel->StackGetFloat(vm, 6, &fadeDelay)) &&
        SQ_SUCCEEDED(squirrel->StackGetFloat(vm, 7, &fadeDuration)))
    {
        status = callbacks.projectWorldDecal(*route, {position->x, position->y, position->z},
                                             {normal->x, normal->y, normal->z}, scale, fadeDelay, fadeDuration);
    }
    // Argument reads can raise a pending VM error; surface it instead of pushing over it.
    if (!CanReturn(vm))
        return SQ_ERROR;
    squirrel->StackPushString(vm, status, -1);
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_TestObservationStatus(HSQUIRRELVM vm)
{
    if (!installedIn || !callbacks.observationStatus || !CanReturn(vm))
        return SQ_ERROR;
    char buffer[1024]{};
    callbacks.observationStatus(buffer, sizeof(buffer));
    squirrel->StackPushString(vm, buffer, -1);
    return SQ_OK;
}

SQRESULT ClientScript_ResourceMaterial_TestEnableBinding(HSQUIRRELVM vm)
{
    return PushResult(vm, installedIn && callbacks.enableBinding && callbacks.enableBinding());
}

SQRESULT ClientScript_ResourceMaterial_TestEnableBindingFor(HSQUIRRELVM vm)
{
    if (!IsClientVM(vm))
        return SQ_ERROR;
    const auto route = ReadString(vm, 2, 240);
    std::uint64_t material = 0;
    return PushResult(vm, route && callbacks.enableBindingFor && callbacks.resolveMaterial(*route, material) &&
                              material && callbacks.enableBindingFor(material));
}

SQRESULT ClientScript_ResourceMaterial_SetCloakLook(HSQUIRRELVM vm)
{
    std::uint32_t handle = UINT32_MAX;
    SQBool on = false;
    return PushResult(vm, IsClientVM(vm) && callbacks.setCloakLook && ReadEntity(vm, handle) &&
                              SQ_SUCCEEDED(squirrel->StackGetBool(vm, 3, &on)) && callbacks.setCloakLook(handle, on));
}

SQRESULT ClientScript_ResourceMaterial_EnableLiveMaterials(HSQUIRRELVM vm)
{
    SQBool on = false;
    const bool valid = IsClientVM(vm) && callbacks.enableLiveMaterials && SQ_SUCCEEDED(squirrel->StackGetBool(vm, 2, &on));
    if (valid)
        callbacks.enableLiveMaterials(on);
    return PushResult(vm, valid);
}

std::size_t registered = 0;

bool Add(CSquirrelVM *vm, ScriptFunctionBinding_t *binding)
{
    if (!SQ_FAILED(squirrel->RegisterFunction(vm, binding, true)))
    {
        ++registered;
        return true;
    }
    const char *const name = binding->m_Descriptor.m_ScriptName;
    plugin_output::line("script_functions", {{"context", "client"}, {"registered", registered}, {"failed_at", name}},
                        "The script function " + std::string(name) + " could not be registered; the ones after it are missing too");
    return false;
}

void Register(CSquirrelVM *const vm)
{
    registered = 0;
    if (!squirrel || !vm || vm->GetContext() != SQCONTEXT::CLIENT)
        return;
    // These SDK records follow the stock macros' parsed-type path and remain
    // alive for the lifetime of any VM that retained the registration.
    static ScriptFunctionBinding_t setFloat, setVector, clear, supported, setFloatModel, setSkin;
    setSkin.Init("ResourceMaterial_SetSkin", "Client_Script_ResourceMaterial_SetSkin",
                 "Shows a skin of the model to this player only, on any entity. The server's next change of the skin replaces it.",
                 "bool", "entity target, int skin", false, ClientScript_ResourceMaterial_SetSkin);
    setFloatModel.Init("ResourceMaterial_SetFloatForModel", "Client_Script_ResourceMaterial_SetFloatForModel",
                       "Sets a scalar on an explicitly configured model and material contract.", "bool",
                       "entity target, string materialRoute, string property, float value, string modelRoute", false,
                       ClientScript_ResourceMaterial_SetFloatForModel);
    setFloat.Init("ResourceMaterial_SetFloat", "Client_Script_ResourceMaterial_SetFloat",
                  "Sets a scalar override on an opted-in ReSource material.", "bool",
                  "entity target, string materialRoute, string property, float value", false,
                  ClientScript_ResourceMaterial_SetFloat);
    setVector.Init("ResourceMaterial_SetVector", "Client_Script_ResourceMaterial_SetVector",
                   "Sets a UV or RGB override on an opted-in ReSource material. UV values require Z = 0.", "bool",
                   "entity target, string materialRoute, string property, vector value", false,
                   ClientScript_ResourceMaterial_SetVector);
    clear.Init("ResourceMaterial_Clear", "Client_Script_ResourceMaterial_Clear",
               "Clears one scripted value on an opted-in ReSource material.", "bool",
               "entity target, string materialRoute, string property", false, ClientScript_ResourceMaterial_Clear);
    supported.Init("ResourceMaterial_GetSupportedProperties", "Client_Script_ResourceMaterial_GetSupportedProperties",
                   "Lists the script properties approved for a material route in the current client session.", "string",
                   "string materialRoute", false, ClientScript_ResourceMaterial_GetSupportedProperties);
    for (auto *binding : {&setFloat, &setVector, &clear, &supported, &setFloatModel, &setSkin})
        if (!Add(vm, binding))
            return;
    static constexpr char EntityProperty[] = "entity target, string materialRoute, string property";
    static constexpr char MaterialProperty[] = "string materialRoute, string property";
    static ScriptFunctionBinding_t getFloat, getVector, defaultFloat, defaultVector, engineFloat, engineVector;
    getFloat.Init("ResourceMaterial_GetFloat", "Client_Script_ResourceMaterial_GetFloat",
                  "Reads a stored scalar override.", "float ornull", EntityProperty, false,
                  ReadValue<ReadSource::Override, false>);
    getVector.Init("ResourceMaterial_GetVector", "Client_Script_ResourceMaterial_GetVector",
                   "Reads a stored UV or RGB override.", "vector ornull", EntityProperty, false,
                   ReadValue<ReadSource::Override, true>);
    defaultFloat.Init("ResourceMaterial_GetDefaultFloat", "Client_Script_ResourceMaterial_GetDefaultFloat",
                      "Reads the authored scalar default.", "float ornull", MaterialProperty, false,
                      ReadValue<ReadSource::Default, false>);
    defaultVector.Init("ResourceMaterial_GetDefaultVector", "Client_Script_ResourceMaterial_GetDefaultVector",
                       "Reads the authored UV or RGB default.", "vector ornull", MaterialProperty, false,
                       ReadValue<ReadSource::Default, true>);
    engineFloat.Init("ResourceMaterial_GetEngineFloat", "Client_Script_ResourceMaterial_GetEngineFloat",
                     "Reads a supported engine-driven scalar.", "float ornull", EntityProperty, false,
                     ReadValue<ReadSource::Engine, false>);
    engineVector.Init("ResourceMaterial_GetEngineVector", "Client_Script_ResourceMaterial_GetEngineVector",
                      "Reads a supported engine-driven UV or RGB value.", "vector ornull", EntityProperty, false,
                      ReadValue<ReadSource::Engine, true>);
    for (auto *binding : {&getFloat, &getVector, &defaultFloat, &defaultVector, &engineFloat, &engineVector})
        if (!Add(vm, binding))
            return;
    static ScriptFunctionBinding_t authoredProperties, authoredField;
    authoredProperties.Init("ResourceMaterial_GetAuthoredProperties",
                            "Client_Script_ResourceMaterial_GetAuthoredProperties",
                            "Lists source VMT fields for an audited material.", "string", "string materialRoute", false,
                            ClientScript_ResourceMaterial_GetAuthoredProperties);
    authoredField.Init("ResourceMaterial_GetAuthoredField", "Client_Script_ResourceMaterial_GetAuthoredField",
                       "Reads a source VMT field, preserving its original spelling and units.", "string ornull",
                       MaterialProperty, false, ClientScript_ResourceMaterial_GetAuthoredField);
    for (auto *binding : {&authoredProperties, &authoredField})
        if (!Add(vm, binding))
            return;
    if (callbacks.startObservation && callbacks.observationStatus)
    {
        static ScriptFunctionBinding_t start, status;
        start.Init("ResourceMaterial_TestStartObservation", "Client_Script_ResourceMaterial_TestStartObservation",
                   "Starts the local ReSource material render observation.", "bool", "", false,
                   ClientScript_ResourceMaterial_TestStartObservation);
        status.Init("ResourceMaterial_TestObservationStatus", "Client_Script_ResourceMaterial_TestObservationStatus",
                    "Returns the local ReSource render observation counts.", "string", "", false,
                    ClientScript_ResourceMaterial_TestObservationStatus);
        if (!Add(vm, &start) ||
            !Add(vm, &status))
            return;
    }
    if (callbacks.setCloakLook)
    {
        static ScriptFunctionBinding_t cloakLook;
        cloakLook.Init("ResourceMaterial_SetCloakLook", "Client_Script_ResourceMaterial_SetCloakLook",
                       "Draws the cloak of an entity with the look that an enabled mod brings, or as the game does.", "bool",
                       "entity target, bool on", false, ClientScript_ResourceMaterial_SetCloakLook);
        if (!Add(vm, &cloakLook))
            return;
    }
    if (callbacks.enableLiveMaterials)
    {
        static ScriptFunctionBinding_t liveMaterials;
        liveMaterials.Init("ResourceMaterial_EnableLiveMaterials", "Client_Script_ResourceMaterial_EnableLiveMaterials",
                           "Lets ported materials follow the running game, or shows them at rest.", "bool", "bool on", false,
                           ClientScript_ResourceMaterial_EnableLiveMaterials);
        if (!Add(vm, &liveMaterials))
            return;
    }
    if (callbacks.projectWorldDecal)
    {
        static ScriptFunctionBinding_t projectDecal;
        projectDecal.Init(
            "ResourceMaterial_ProjectWorldDecal", "Client_Script_ResourceMaterial_ProjectWorldDecal",
            "Queues a compatible loaded RPak decal on the current world model and returns its submission status.",
            "string",
            "string materialRoute, vector position, vector normal, float scale, float fadeDelay, float fadeDuration",
            false, ClientScript_ResourceMaterial_ProjectWorldDecal);
        if (!Add(vm, &projectDecal))
            return;
    }
    if (callbacks.enableBinding)
    {
        static ScriptFunctionBinding_t enable;
        enable.Init("ResourceMaterial_TestEnableBinding", "Client_Script_ResourceMaterial_TestEnableBinding",
                    "Enables binding after an exact local ReSource demo draw was observed.", "bool", "", false,
                    ClientScript_ResourceMaterial_TestEnableBinding);
        if (!Add(vm, &enable))
            return;
    }
    if (callbacks.enableBindingFor)
    {
        static ScriptFunctionBinding_t enableFor;
        enableFor.Init("ResourceMaterial_TestEnableBindingFor", "Client_Script_ResourceMaterial_TestEnableBindingFor",
                       "Enables binding for one approved material after observing its matching draw.", "bool",
                       "string materialRoute", false, ClientScript_ResourceMaterial_TestEnableBindingFor);
        if (!Add(vm, &enableFor))
            return;
    }
    plugin_output::line("script_functions", {{"context", "client"}, {"registered", registered}});
    if (callbacks.onClientVMReady)
        callbacks.onClientVMReady();
}

void UpdateCallback(IPluginSystem &plugins, PluginOperation_s::PluginCommand_e command)
{
    PluginOperation_s operation{};
    operation.commandId = command;
    operation.callbackId = PluginOperation_s::PluginCallback_e::OnRegisterClientScriptFunctions;
    operation.name = Registration;
    operation.function = reinterpret_cast<void *>(&Register);
    plugins.RunOperation(&operation);
    if (command == PluginOperation_s::PluginCommand_e::PLUGIN_INSTALL_CALLBACK)
        plugin_output::hook_set(Registration, operation.function, "callback");
    else
        plugin_output::hook_removed(Registration);
}
} // namespace

bool Install(IPluginSystem &plugins, IClientEntityList &entities, ISquirrelVMBridge &vm, Host host)
{
    if (installedIn || !host.activeValues || !host.resolveMaterial)
        return false;
    callbacks = host;
    clientEntities = &entities;
    squirrel = &vm;
    installedIn = &plugins;
    UpdateCallback(plugins, PluginOperation_s::PluginCommand_e::PLUGIN_INSTALL_CALLBACK);
    return true;
}

void Remove(IPluginSystem &plugins)
{
    if (installedIn != &plugins)
        return;
    UpdateCallback(plugins, PluginOperation_s::PluginCommand_e::PLUGIN_REMOVE_CALLBACK);
    installedIn = nullptr;
    clientEntities = nullptr;
    callbacks = {};
    squirrel = nullptr;
}

} // namespace resource::materials::sdk
