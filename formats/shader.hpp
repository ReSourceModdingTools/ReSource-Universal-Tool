#pragma once
#include "foundation/core.hpp"
#include <functional>
namespace rsr
{
std::string shader_blocker(std::span<const Package> loaded, const Package &, const Asset &);
// shader_blocker() for many shaders of 1 package: its assets are looked up in an index made once. The package must
// outlive the check and keep its assets in place.
std::function<std::string(const Asset &)> shader_checker(const Package &);
ExportResult export_shader(std::span<const Package> loaded, const Package &, const Asset &);
std::string shader_preview_json(std::span<const Package> loaded, const Package &, const Asset &);
// Call after a loaded package set changes. Uses the same eligibility route as
// contextual export; it does not make empty permutations executable.
void refresh_shader_eligibility(std::span<Package> loaded);
// The same for packages whose contents were released: facts[i] was read from loaded[i] before that. Moving a Package
// keeps its facts valid, copying it does not.
struct ShaderFacts;
std::shared_ptr<const ShaderFacts> shader_facts(const Package &package);
void refresh_shader_eligibility(std::span<Package> loaded, std::span<const std::shared_ptr<const ShaderFacts>> facts);
void test_shader_context();
void test_shader_native_framing();
}
