#pragma once
#include <string_view>
#include <string>
#include <cstdint>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
struct ID3D11ShaderResourceView;
namespace rsr::map
{
// Explicit opt-in supported-effect preview; one offscreen same-device canvas.
// Decoding/material preparation stays on the asset worker. UI-thread only.
void draw_map_particle_preview(ID3D11Device *, std::string_view exact_name);
void clear_map_particle_preview();
// Effect-grid tile through the same EFCT scene renderer. Tiles drawn this frame or the
// previous one stay alive; all others are released, so the pool always matches the visible grid.
// playing animates; otherwise the tile holds one still frame from the middle of the effect window.
struct MapParticleTile
{
    ID3D11ShaderResourceView *image{};
    bool pending{};
    std::string blocker;
};
MapParticleTile map_particle_tile(ID3D11Device *, std::string_view exact_name, unsigned width, unsigned height,
                                  bool playing);
void clear_map_particle_tiles();
struct MapParticleEfficiency
{
    bool enabled = true, sleep_hidden = true;
    float throttled_hz = 4;
};
struct MapParticleEfficiencyStatus
{
    // Only live inspector playback; the viewport paces placed effects itself (map_particle_viewport.hpp).
    unsigned live_previews = 0, sleeping = 0, throttled = 0;
    std::uint64_t evaluations = 0, skipped_frames = 0, clock_clamps = 0;
};
void set_map_particle_efficiency(const MapParticleEfficiency &);
MapParticleEfficiency map_particle_efficiency();
MapParticleEfficiencyStatus map_particle_efficiency_status();
}
