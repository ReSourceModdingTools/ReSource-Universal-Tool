"""Bounded shader input contract for the optic and charge proxy chains."""

from copy import deepcopy
from dataclasses import dataclass
import math
import re
import struct

from port_vmt_proxies import _number, _vector, inspect_proxies

WRITE_ALPHA = 1
WRITE_TRANSLATION = 2
BIND_COOKIE = 0x31545052
RUNTIME_CONTRACT = "sknp-optic-charge-v1"
LSTAR_RUNTIME_CONTRACT = "sknp-lstar-heat-v1"
CHARGE_RUNTIME_CONTRACT = "sknp-charge-v1"
RUNTIME_CONTRACTS = (RUNTIME_CONTRACT, LSTAR_RUNTIME_CONTRACT, CHARGE_RUNTIME_CONTRACT)
PROXY_NAMES = {
    RUNTIME_CONTRACT: frozenset({"holosight", "holosightoffset", "weaponchargefraction"}),
    LSTAR_RUNTIME_CONTRACT: frozenset({"lstarheatfraction"}),
    # Leaves the sights of the same model at their declared values.
    CHARGE_RUNTIME_CONTRACT: frozenset({"weaponchargefraction"}),
}
RUNTIME_NOTE = (
    "Values of this material come from the running game (the sight or the charge of the weapon). "
    "It is drawn only while the game sends them. Not checked in the game."
)


@dataclass(frozen=True)
class Binding:
    alpha: str
    offset_bone: str | None
    offset_scale: tuple[float, float] | None


@dataclass
class MaterialState:
    """Mutable VMT variables, owned by one resolved material on the bind thread."""

    fields: int
    opacity: float
    translation: tuple[float, float]

    @classmethod
    def from_params(cls, params):
        return cls(params["bound_proxy_writes"], params["global_alpha"], tuple(params["layers"][0]["translate"]))

    def resolve(self, changes):
        """Apply an observed bind in native order and snapshot the draw's values."""
        u, v, opacity, writes, generation, _, _, _ = struct.unpack("<3f5I", changes)
        if writes & ~self.fields or not generation or not all(map(math.isfinite, (u, v, opacity))):
            raise ValueError("Invalid observed proxy write")
        if writes & WRITE_ALPHA:
            self.opacity = opacity
        if writes & WRITE_TRANSLATION:
            self.translation = (u, v)
        return struct.pack("<3f5I", *self.translation, self.opacity, self.fields, generation, 0, 0, 0)


def inspect_bound_proxies(parsed, contract=RUNTIME_CONTRACT):
    """Preserve a native late write in the compiled program, rather than freeze it."""
    if contract not in PROXY_NAMES:
        raise ValueError("Unknown runtime proxy contract")
    rewritten = deepcopy(parsed)
    values = rewritten["values"]
    # The retail generic material flag parser sets the bit for any nonzero
    # signed integer (including the shipped "$translucent 8" emitter).
    translucent = values.get("$translucent", "")
    if re.fullmatch(r"[+-]?[0-9]{1,10}", translucent):
        flag = int(translucent)
        if -(2**31) <= flag < 2**31:
            values["$translucent"] = "1" if flag else "0"
    remaining = []
    alpha = None
    offset = None
    base_reads_offset = False
    for proxy in rewritten["proxies"]:
        name = proxy["name"].casefold()
        fields = proxy["values"]
        output = fields.get("resultvar", "").casefold()
        if name in {"holosight", "weaponchargefraction", "lstarheatfraction"}:
            if name not in PROXY_NAMES[contract]:
                raise ValueError("The opacity of this material comes from another value of the running game than its model sends.")
            if alpha is not None or set(fields) != {"resultvar"} or output != "$alpha":
                raise ValueError("More than 1 value of the running game sets the opacity of this material.")
            alpha = name
        elif name == "holosightoffset":
            if (
                offset is not None
                or base_reads_offset
                or alpha != "holosight"
                or set(fields) != {"resultvar", "attachmentname", "horizontalscalar", "verticalscalar"}
                or output != "$holooffset"
                or "$holooffset" not in values
                or not re.fullmatch(r"[a-zA-Z0-9_]+", fields["attachmentname"])
            ):
                raise ValueError("Invalid or out-of-order HoloSightOffset declaration")
            offset = (
                fields["attachmentname"],
                (
                    _number(fields["horizontalscalar"], "HoloSightOffset horizontal scalar"),
                    _number(fields["verticalscalar"], "HoloSightOffset vertical scalar"),
                ),
            )
        else:
            if output == "$alpha" or output.startswith("$alpha["):
                raise ValueError("Unsupported coexistence with another alpha writer")
            if any(value.casefold() == "$holooffset" for value in fields.values()):
                if (
                    name != "texturetransform"
                    or output != "$basetexturetransform"
                    or fields.get("translatevar", "").casefold() != "$holooffset"
                    or base_reads_offset
                ):
                    raise ValueError("Only a base-layer translation can consume HoloSightOffset")
                base_reads_offset = True
            remaining.append(proxy)
    if alpha is None or (offset is not None and not base_reads_offset):
        raise ValueError("Missing bound alpha writer or HoloSightOffset consumer")
    if alpha == "holosight" and "$holooffset" in values and not base_reads_offset:
        _vector(values.pop("$holooffset"), "$holooffset", 2)
    if alpha == "weaponchargefraction" and "$charge" in values:
        if any(
            "$charge" in (value.casefold().split("[", 1)[0] for value in proxy["values"].values())
            for proxy in remaining
        ):
            raise ValueError("An unhandled proxy reads or writes the $charge scratch vector")
        _vector(values.pop("$charge"), "$charge", 3)
    rewritten["proxies"] = remaining
    params = inspect_proxies(rewritten, draw_family="sknp")
    if contract == LSTAR_RUNTIME_CONTRACT:
        if (
            not params.get("skinned_mesh_decal")
            or not params["allow_overbright"]
            or any(
                params.get(key)
                for key in ("godray", "depth_edge", "fresnel", "secondary_fresnel", "screen_blend", "add_layers")
            )
            or len(remaining) != 1
            or remaining[0]["name"].casefold() != "texturescroll"
            or remaining[0]["values"].get("texturescrollvar", "").casefold() != "$texture2transform"
        ):
            raise ValueError("The heat glow of the L-STAR is converted only for an additive layer with its scrolling texture.")
        params["bound_lstar_heat"] = True
    params["bound_proxy_writes"] = WRITE_ALPHA | (WRITE_TRANSLATION if offset else 0)
    return params, Binding(alpha, *(offset or (None, None)))


def _finite_vector(values, count, name):
    if len(values) != count or not all(math.isfinite(value) for value in values):
        raise ValueError(f"Invalid {name}")
    return tuple(values)


def sample_payload(
    binding,
    generation,
    *,
    local_player=True,
    renderable=True,
    ads=None,
    weapon=None,
    charge=None,
    camera=None,
    attachment=None,
    heat_phase=None,
):
    """Return one 32-byte row from engine-thread observations.

    attachment is the named world transform as three row-major rows of
    four elements. weapon is 'missing', 'noncharging', or 'charging' for
    charge, and 'missing' or 'resolved' for L-STAR heat.
    Explicitly absent local players or renderables skip the native writes.
    Missing observations (None) are errors, rather than guessed values.
    """
    if type(generation) is not int or not 0 < generation <= 0xFFFFFFFF:
        raise ValueError("Invalid binding generation")
    writes = 0
    alpha = 0.0
    uv = (0.0, 0.0)
    if binding.alpha == "holosight":
        if local_player:
            if ads is None or not math.isfinite(ads) or not 0 <= ads <= 1:
                raise ValueError("Expected the local player's ADS fraction")
            alpha = ads
            writes |= WRITE_ALPHA
    elif binding.alpha == "weaponchargefraction":
        if renderable:
            if weapon == "missing":
                writes |= WRITE_ALPHA
            elif weapon == "charging":
                if charge is None or not math.isfinite(charge) or not 0 <= charge <= 1:
                    raise ValueError("Expected the source weapon's clamped charge fraction")
                alpha = (1.0 - math.cos(math.pi * charge)) * 0.5
                writes |= WRITE_ALPHA
            elif weapon != "noncharging":
                raise ValueError("Expected a resolved weapon state")
    elif binding.alpha == "lstarheatfraction":
        if renderable and weapon != "missing":
            if weapon != "resolved" or heat_phase is None or not math.isfinite(heat_phase):
                raise ValueError("Expected the resolved weapon's native L-STAR phase")
            alpha = heat_phase
        writes |= WRITE_ALPHA
    else:
        raise ValueError("Unknown bound alpha contract")
    if binding.offset_bone is not None and local_player and renderable:
        if attachment is None or camera is None or len(attachment) != 3:
            raise ValueError("Missing named attachment or camera capture")
        matrix = tuple(_finite_vector(row, 4, "attachment matrix row") for row in attachment)
        camera = _finite_vector(camera, 3, "camera origin")
        delta = tuple(row[3] - eye for row, eye in zip(matrix, camera))
        horizontal, vertical = binding.offset_scale
        uv = (
            -sum(distance * row[1] for distance, row in zip(delta, matrix)) * horizontal,
            sum(distance * row[2] for distance, row in zip(delta, matrix)) * vertical,
        )
        writes |= WRITE_TRANSLATION
    return struct.pack("<3f5I", *uv, alpha, writes, generation, 0, 0, 0)


def command_buffer(generation, ordinary_payload=None):
    """Serialize the 48-byte b13 command. Instanced draws use the t127 sidecar."""
    if type(generation) is not int or not 0 < generation <= 0xFFFFFFFF:
        raise ValueError("Invalid binding generation")
    if ordinary_payload is None:
        ordinary_payload = bytes(32)
    if len(ordinary_payload) != 32 or struct.unpack_from("<I", ordinary_payload, 16)[0] not in {0, generation}:
        raise ValueError("Ordinary payload does not belong to the binding generation")
    return struct.pack("<4I", BIND_COOKIE, generation, 0, 0) + ordinary_payload
