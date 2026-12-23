# ReSource Network Plugin 0.2.0 — native C++ build

Install the DLL and matching ResourceRuntimeNetwork mod on BOTH client and server using the combined ReSource installer. All required VScripts, the compile list and mod manifest are included and installed automatically.

## Native implementation

This replaces the 0.1 prototype. The C++ service stores values, tracks changes, filters ownership, generates initial and late-join snapshots, handles removals, and encodes bounded packets. A custom INetMessage travels over the engine's existing reliable netchannel. It uses ZERO stock script-netvar slots and does not use a VScript value cache or script RPC transport.

The service provides signed int32, float32 and float-valued game times; generated typed VScript getters/setters; server-authoritative writes; global, public entity and owner-only entity scopes; full encoded entity handles; private-value removal on ownership changes; schema fingerprints; server epochs; client session nonces; sequence checks; reconnect and server-reset handshakes; and reliable-buffer backpressure.

The engine supplies reliable packet delivery. These extension values are not new native send-table members and do not automatically gain prediction, interpolation, entity PVS filtering or realm filtering. Public scope is intentionally public to handshaken plugin clients.

## Usage

Edit schema.json and run Build.ps1. The generator produces typed global accessors.

    // SERVER
    SetWeaponHeat( weapon, 0.75 )
    SetRoundCounter( 3 )
    SetCooldownEnd( player, Time() + 2.0 )

    // CLIENT or SERVER
    float heat = GetWeaponHeat( weapon )
    bool ready = ResourceNet_IsReady()
    string backend = ResourceNet_BackendStatus()

ResourceNet_OnChanged(name, callback) supplies (entity target, oldValue, newValue). Server setters dispatch local callbacks; received native changes dispatch client callbacks on the gameplay VM thread. Intermediate changes may coalesce.

Scope "global" uses no target in typed accessors. Scope "player" is the retained name for public entity state; any valid entity is accepted. Scope "owner" sends only to its assigned player connection. Player and held weapon ownership is assigned by the server setter. For other entities, or ownership transfers without a value write, call ResourceNet_SetOwner(target, player). Pass null to clear ownership. Written/owned targets are watched for OnDestroy.

A notification for an entity not yet present on the client is skipped; its native value remains cached and becomes readable when the entity exists. Defaults can be read before the initial snapshot completes; check ResourceNet_IsReady() when initialization must be complete.

Schema is finalized at map initialization. Both VMs need the same ordered names/types/defaults/bounds. Functions are generated/installed locally; source code is not sent over the network. Post-initialization schema mutation is not implemented.

## Bounds and lifecycle

64 fields, 16,384 active entity/field cells, bounded owner mappings, 16 changes per frame, 512-byte maximum native payload, two outgoing frames per peer per pump, 256 queued incoming packets, 64 received packets processed per pump, and a bounded 32,768-entry coalesced callback queue. Under extreme callback overload, notifications can be skipped while cached state still updates.

Clients can send only a schema/session handshake, never authoritative values or owner claims. Peer identity comes from the SDK connection, not message content. Old-session frames are rejected. The engine's reliable buffer handles retransmission; a state frame is marked queued only after a successful write.

The client receiver is installed through a connection-start hook before regular traffic. The server receiver uses the SDK connection callback. Existing message type 127 registrations are never replaced. DLL code remains pinned until process exit because VMs/channels can retain native callbacks. Restart after replacement.

## Build compatibility

The plugin activates on every game build. At startup it finds what it needs by structure rather than by file hash: a unique client-state instruction pattern in the game (or SDK) image, an address inside that image, and a connection-start function that belongs to the game or SDK. If all three are found it hooks connection startup and turns on. If any is missing, it stays inactive and `ResourceNet_BackendStatus()` says which check failed, instead of guessing.

`ResourceNet_BackendStatus()` returns `s3-native-channel-v1` on the R5Valkyrie Season 3 build it was tested on, and `s3-native-channel-v1 (untested build; structure matched)` on any other build where discovery succeeded. The tested build's hashes live in `src/runtime_profiles.h` and are used only for that label.

## Custom callbacks

ResourceHooks_On/Off/Emit provide VScript subscriptions. Built-in sources include weapon_attack (player, weapon, weaponName, ammoUsed, origin, direction), sdk_client_connected (batched count, before later acceptance/ban checks), and net.Name changes.

C++ providers may publish copied scalar events through ResourceRuntime_EmitEvent, declared in include/resource_runtime_api.h. New arbitrary engine triggers need a concrete native hook/provider. Script events are local unless explicitly implemented otherwise. No arbitrary-address detour API is exposed to VScript.

## Build, installation and verification

Build.ps1 compiles the DLL and all offline tests, generates the accessor VScript and integrity receipts, and verifies the retained Valkyrie file fingerprint/client-state anchor. verify_runtime.py reads files only; it does not execute Apex.

The combined installer installs:
- bin/x64_retail/plugin-packages/ResourceRuntime.dll
- mods/ResourceRuntimeNetwork/mod.vdf
- mods/ResourceRuntimeNetwork/scripts/vscripts/scripts.rson
- mods/ResourceRuntimeNetwork/scripts/vscripts/sh_resource_runtime.gnut
- mods/ResourceRuntimeNetwork/scripts/vscripts/sh_resource_runtime_schema.gnut

The developer Install.ps1 uses the earlier direct SDK plugin layout; the distribution EXE handles the Loader Plugin's managed layout and load order.

IMPORTANT: Offline native state, codec, SDK bit-buffer, SDK binding, installer and file-profile checks are automated. Actual connection-hook execution, Squirrel compilation in the game and end-to-end multiplayer replication have NOT yet been tested in a running game. This is a native build ready for that verification, not a confirmed production release. The installer keeps the component optional. No game/server was launched or modified during this work.
