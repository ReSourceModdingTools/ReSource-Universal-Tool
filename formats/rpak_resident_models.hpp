#pragma once
// The room of the vertex data that a model keeps in its RPAK (Season 3, RPAK v8, mdl_ v9 and v10).
// When such a package loads, MDLCache_OnModelAssetLoaded (r5apex 0x1401e3cf0) copies that data with the size of the
// model's stream (mdl_ header +0x48), which is rounded up to 4,096 bytes. The packages of the game store the data
// unrounded, so the copy also reads what lies behind it. That is harmless inside the memory of the package, but for the
// last model of a package it can reach past the memory the loader reserved, and the game then ends (0xc0000005) when
// nothing is mapped there. The loader reserves what the slab headers state and places the pages by their own sizes, so
// a slab that states the missing bytes gives the copy its room and moves nothing.
#include "foundation/core.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <vector>
namespace rsr
{
struct ResidentModelRoom
{
    std::uint64_t field{};           // where the slab's size is in the file
    std::uint64_t size{}, needed{};  // that size now, and the smallest one that gives every copy its room
    std::vector<std::string> models; // the models whose copy reads past the reserved memory
};
// Every slab that is too small; empty when the package is safe. Reads an unpacked RPAK v8; `readable` tells whether the
// package was one (a compressed or older package is not read).
std::vector<ResidentModelRoom> resident_model_room(std::span<const std::uint8_t> package, bool *readable = nullptr);
// Gives every slab its room. Returns the number of changed slabs.
std::size_t give_resident_model_room(Bytes &package);
// Throws with the model and the remedy when a package would read past its memory.
void require_resident_model_room(std::span<const std::uint8_t> package, const std::string &name);
// Args: --pak FILE or --folder DIR (every RPAK below it), [--repair]. Without --repair it only reports.
// A repaired package replaces the old one in 1 step. Returns 0 when nothing is left to repair, 2 otherwise.
int run_model_pak_check(std::span<const std::string> args);
void test_rpak_resident_models();
}
