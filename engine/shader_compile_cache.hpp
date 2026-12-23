#pragma once
// Drop-in replacement for D3DCompile that keeps compiled bytecode on disk
// (<RUT root>/cache/shaders, or RSR_SHADER_CACHE_DIR). The key covers everything that affects
// the output: source, macros, entry, target, flags and the loaded d3dcompiler build.
// Entries are written atomically, validated on load (corrupt ones are deleted), capped at
// RSR_SHADER_CACHE_MB (default 512, least recently used evicted) and indexed into memory on a
// background thread. Identical concurrent requests compile once and share the result.
// Calls with an include handler bypass the cache (their inputs are unknown).
// RSR_SHADER_CACHE=0 disables it.
#include <d3dcommon.h>
#include <cstddef>
#include <string>

namespace rsr
{
HRESULT compile_shader_cached(const void *source, std::size_t size, const char *name, const D3D_SHADER_MACRO *defines,
                              ID3DInclude *include, const char *entry, const char *target, unsigned flags1,
                              unsigned flags2, ID3DBlob **code, ID3DBlob **errors);
// Starts the background index of the disk cache (idempotent; the first compile also starts it).
void shader_cache_prewarm();
// One-line hit/miss/time summary for load traces.
std::string shader_cache_stats();
}
