#include "formats/map_particle_precache.hpp"
#include "formats/map_authoring_tools.hpp"
#include <stdexcept>
#include <chrono>
#include <fstream>
namespace rsr::map
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
void put(Bytes &b, std::size_t p, std::uint64_t value, unsigned n = 8)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(p + i) = std::uint8_t(value >> (i * 8));
}
void ptr(Bytes &b, std::size_t field, std::uint32_t offset)
{
    put(b, field, 1, 4);
    put(b, field + 4, offset, 4);
}
void text(Bytes &b, std::size_t p, std::string_view s)
{
    std::copy(s.begin(), s.end(), b.begin() + static_cast<std::ptrdiff_t>(p));
    b.at(p + s.size()) = 0;
}
Package effect_package()
{
    Package p;
    p.path = "authored-particle-provider.rpak";
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, 0);
    p.segments = {{0, 16}, {16, 1008}};
    Asset a;
    a.index = 0;
    a.guid = 0xabc;
    a.name = "authored_effect";
    a.type = "efct";
    a.version = 2;
    a.header = {0, 16};
    p.assets.push_back(a);
    auto &b = rsr::fixture_bytes(p.storage);
    ptr(b, 0, 0);
    put(b, 8, 1);
    ptr(b, 16, 512);
    ptr(b, 24, 64);
    put(b, 32, 1);
    ptr(b, 80, 512);
    ptr(b, 80 + 64, 600);
    put(b, 80 + 56, 1);
    text(b, 528, "authored_effect");
    return p;
}
Package material_capacity_package(unsigned slots)
{
    auto p = effect_package();
    rsr::fixture_bytes(p.storage).resize(4096);
    p.segments[1].size = 4080;
    auto &b = rsr::fixture_bytes(p.storage);
    text(b, 616, "author/test_material.rson");
    Asset material;
    material.index = 1;
    material.guid = 0x1111;
    material.name = "material/author/test_material_ptcu.rpak";
    material.type = "matl";
    material.version = 15;
    material.header = {1024, 256};
    material.data = {1800, 0};
    p.assets.push_back(material);
    put(b, 1040, material.guid);
    ptr(b, 1048, 1500 - 16);
    text(b, 1500, material.name);
    put(b, 1112, 0x2222);
    ptr(b, 1120, 1680 - 16);
    ptr(b, 1128, 1680 + slots * 8 - 16);
    put(b, 1138, 64, 2);
    put(b, 1140, 64, 2);
    put(b, 1142, 1, 2);
    put(b, 1266, 8, 1);
    ptr(b, 1800, 1900 - 16);
    put(b, 1808, 16, 4);
    Asset set;
    set.index = 2;
    set.guid = 0x2222;
    set.name = "shaderset/authored";
    set.type = "shds";
    set.version = 11;
    set.header = {2048, 64};
    p.assets.push_back(set);
    put(b, 2072, 2, 2);
    put(b, 2074, 3, 2);
    put(b, 2076, 1, 2);
    put(b, 2096, 0x3333);
    put(b, 2104, 0x4444);
    for (unsigned n = 0; n < 2; ++n)
    {
        Asset shader;
        shader.index = 3 + n;
        shader.guid = n ? 0x4444 : 0x3333;
        shader.type = "shdr";
        shader.version = 12;
        shader.header = {2200 + n * 40, 32};
        shader.name = n ? "authored_pixel" : "authored_vertex";
        p.assets.push_back(shader);
        put(b, shader.header.offset + 8, n ? 0 : 1, 1);
    }
    return p;
}
std::string contents(const OutputFile &f)
{
    return {f.bytes.begin(), f.bytes.end()};
}
}
void test_map_particle_precache()
{
    Editor editor;
    ObjectId a, b;
    std::string error;
    ParticlePlacementOptions options;
    options.effect_name = "authored_effect";
    need(place_particle(editor, {1, 2, 3}, options, a, error), error);
    options.start_active = false;
    need(place_particle(editor, {4, 5, 6}, options, b, error), error);
    auto original = editor.document();
    auto package = effect_package();
    ParticlePrecachePlan plan;
    need(plan_particle_precache(original, "mp_authored_particles", "ReSource.ParticleTest", {&package, 1}, plan, error),
         error);
    need(plan.effects.size() == 1 && plan.effects[0].effect_name == "authored_effect" &&
             plan.effects[0].entities == std::vector<ObjectId>{a, b},
         "Particle exact names/entity dedup changed");
    need(plan.providers_ready && plan.precache_scripts_ready && !plan.runtime_residency_verified &&
             !plan.engine_ready && plan.providers.size() == 1 && plan.providers[0].guid == 0xabc &&
             plan.files.size() == 2,
         "Particle provider/script readiness differs");
    need(plan.callback_name == "CodeCallback_ReSource_ParticleTest_ModInit", "SDK normalized callback name differs");
    auto script = contents(plan.files[0]), list = contents(plan.files[1]);
    need(plan.files[0].path == "scripts/vscripts/" + particle_precache_script_filename("ReSource.ParticleTest",
                                                                                       "mp_authored_particles") &&
             plan.files[0].path.size() < 80,
         "Particle filename is not a bounded shared hash");
    need(particle_precache_script_filename("a", "mp_bc") != particle_precache_script_filename("amp_", "bc"),
         "Particle filename identity concatenation collision");
    need(script.find("PrecacheParticleSystem( $\"authored_effect\" )") != std::string::npos &&
             script.find("GetMapName() != \"mp_authored_particles\"") != std::string::npos &&
             script.find("ClientCodeCallback_ReSource_ParticleTest_ModInit") != std::string::npos &&
             script.find("UICodeCallback_ReSource_ParticleTest_ModInit") != std::string::npos,
         "Supported SDK initialization output missing guards/callbacks");
    need(script.find("RequestPak") == std::string::npos && script.find("UnloadPak") == std::string::npos &&
             script.find("CreateEntity") == std::string::npos &&
             list.find("SERVER || CLIENT || UI") != std::string::npos,
         "Particle script emitted unsupported runtime package/spawn actions");
    auto manifest = particle_precache_manifest(plan);
    need(manifest.find("\"engine_ready\":false") != std::string::npos &&
             manifest.find("authored-particle-provider.rpak") != std::string::npos,
         "Particle manifest omits provider/runtime limits");
    auto native_client_document = original;
    for (auto &entity : native_client_document.entities)
        if (entity.property("classname") == "info_particle_system")
            entity.set_property("ClientSide", "1");
    ParticlePrecachePlan native_client_plan;
    need(plan_particle_precache(native_client_document, "mp_authored_particles", "ReSource.ParticleTest", {&package, 1},
                                native_client_plan, error) &&
             native_client_plan.effects[0].client && native_client_plan.effects[0].server,
         "Native ClientSide KV did not request both precache realms");
    auto client_document = original;
    for (auto &entity : client_document.entities)
        if (entity.property("classname") == "info_particle_system")
            entity.set_property("classname", "info_particle_system_clientside");
    ParticlePrecachePlan client_plan;
    need(plan_particle_precache(client_document, "mp_authored_particles", "ReSource.ParticleTest", {&package, 1},
                                client_plan, error) &&
             client_plan.effects[0].client && !client_plan.effects[0].server && client_plan.precache_scripts_ready,
         error);
    auto client_script = contents(client_plan.files[0]);
    auto client_begin = client_script.find("#if CLIENT"), ui_begin = client_script.find("#if UI");
    need(client_script.substr(0, client_begin).find("PrecacheParticleSystem") == std::string::npos &&
             client_script.substr(client_begin, ui_begin - client_begin)
                     .find("PrecacheParticleSystem( $\"authored_effect\" )") != std::string::npos,
         "Clientside emitter was omitted or assumed covered by server precache");
    client_document.entities[1].set_property("classname", "info_particle_system");
    ParticlePrecachePlan shared;
    need(plan_particle_precache(client_document, "mp_authored_particles", "ReSource.ParticleTest", {&package, 1},
                                shared, error) &&
             shared.effects[0].client && shared.effects[0].server,
         error);
    auto blocked = [&](std::span<const Package> providers) {
        ParticlePrecachePlan out;
        need(
            plan_particle_precache(original, "mp_authored_particles", "ReSource.ParticleTest", providers, out, error) &&
                !out.providers_ready && out.precache_scripts_ready && !out.blockers.empty() && !out.alerts.empty() &&
                std::none_of(out.effects.begin(), out.effects.end(), [](const auto &e) { return e.precached; }) &&
                std::none_of(out.files.begin(), out.files.end(),
                             [](const auto &f) {
                                 return std::string(f.bytes.begin(), f.bytes.end()).find("PrecacheParticleSystem") !=
                                        std::string::npos;
                             }),
            "Incomplete/ambiguous particle provider set precached an unresolved effect or failed the plan");
        return out;
    };
    blocked({});
    // One GUID in two loaded packages is one asset (its canonical copy), not an ambiguity.
    std::array<Package, 2> duplicate{package, package};
    {
        ParticlePrecachePlan copies;
        need(plan_particle_precache(original, "mp_authored_particles", "ReSource.ParticleTest", duplicate, copies,
                                    error) &&
                 copies.providers_ready && copies.blockers.empty() &&
                 std::all_of(copies.effects.begin(), copies.effects.end(), [](const auto &e) { return e.precached; }),
             "Shared exact GUID copies of one EFCT were treated as ambiguous");
    }
    // Two different GUIDs under one effect name stay ambiguous: that effect is withheld.
    duplicate[1].assets[0].guid = 0xabd;
    blocked(duplicate);
    auto missing = effect_package();
    missing.assets[0].dependencies = {0xdead};
    auto missing_plan = blocked({&missing, 1});
    need(missing_plan.blockers[0].find("000000000000dead") != std::string::npos,
         "Missing dependency GUID not reported");
    auto malformed = effect_package();
    put(rsr::fixture_bytes(malformed.storage), 8, 2);
    blocked({&malformed, 1});
    auto renamed = effect_package();
    text(rsr::fixture_bytes(renamed.storage), 528, "different_effect");
    blocked({&renamed, 1});
    auto unknown = effect_package();
    Asset dep;
    dep.index = 1;
    dep.guid = 0xdef;
    dep.type = "unverified";
    unknown.assets.push_back(dep);
    unknown.assets[0].dependencies = {dep.guid};
    blocked({&unknown, 1});
    auto enough_handles = material_capacity_package(3);
    ParticlePrecachePlan capacity;
    need(plan_particle_precache(original, "mp_authored_particles", "ReSource.ParticleTest", {&enough_handles, 1},
                                capacity, error) &&
             capacity.providers_ready,
         error);
    auto insufficient_handles = material_capacity_package(2);
    auto underallocated = blocked({&insufficient_handles, 1});
    need(std::any_of(underallocated.blockers.begin(), underallocated.blockers.end(),
                     [](const auto &text) { return text.find("texture-handle capacity") != std::string::npos; }),
         "Combined pixel+vertex texture requirement was not checked against real parsed MATL handles");
    auto truncated_states = material_capacity_package(3);
    truncated_states.segments[1].size = 1152;
    blocked({&truncated_states, 1});
    auto unknown_counts = material_capacity_package(3);
    unknown_counts.assets[2].version = 15;
    unknown_counts.assets[2].header.size = 80;
    put(rsr::fixture_bytes(unknown_counts.storage), 2048 + 64, 0x3333);
    put(rsr::fixture_bytes(unknown_counts.storage), 2048 + 72, 0x4444);
    auto unverifiable = blocked({&unknown_counts, 1});
    need(std::any_of(unverifiable.blockers.begin(), unverifiable.blockers.end(),
                     [](const auto &text) { return text.find("texture counts are unverified") != std::string::npos; }),
         "Unknown shader count profile falsely passed material capacity gate");
    // Unknown CPU preview operators are not a provider rejection criterion. This
    // authored EFCT intentionally has no CPU-simulation renderer/operators at all.
    need(plan.providers_ready, "Provider planning was incorrectly tied to CPU preview compilation");
    auto reject = [&](Document d, std::string map, std::string mod) {
        ParticlePrecachePlan out;
        out.callback_name = "unchanged";
        out.providers_ready = true;
        need(!plan_particle_precache(d, map, mod, {&package, 1}, out, error) && !error.empty() &&
                 out.callback_name == "unchanged" && out.providers_ready,
             "Malformed particle request changed prior plan");
    };
    reject(original, "../mp_bad", "ReSource.Test");
    reject(original, "mp_ok", "bad;injection");
    // An unusable effect name keeps its entity and only withholds that effect's precache call, with an alert.
    auto withheld = [&](Document d, const std::string &name) {
        ParticlePrecachePlan out;
        need(plan_particle_precache(d, "mp_ok", "ReSource.Test", {&package, 1}, out, error) && !out.alerts.empty() &&
                 std::any_of(out.effects.begin(), out.effects.end(),
                             [&](const auto &e) { return e.effect_name == name && !e.precached; }),
             "Unusable particle effect name failed the plan or was precached");
    };
    auto bad = original;
    bad.entities.back().set_property("effect_name", "bad\\nname");
    withheld(bad, "bad\\nname");
    bad = original;
    bad.entities.back().set_property("effect_name", "");
    withheld(bad, "");
    Package unrelated;
    unrelated.format = "vpk";
    std::array<Package, 2> mixed_sources{package, unrelated};
    ParticlePrecachePlan mixed_plan;
    need(plan_particle_precache(original, "mp_authored_particles", "ReSource.ParticleTest", mixed_sources, mixed_plan,
                                error) &&
             mixed_plan.providers_ready,
         "Unrelated VPK source incorrectly blocked RPAK particle provider lookup");
    Editor candidate_editor;
    need(candidate_editor.add_box({-32, -32, -8}, {32, 32, 0}, "author/ground") != 0,
         "Particle candidate geometry fixture");
    ObjectId emitter;
    need(place_particle(candidate_editor, {0, 0, 8}, options, emitter, error), error);
    auto candidate_document = candidate_editor.document();
    auto root = std::filesystem::absolute(
        std::filesystem::path("build") /
        ("particle-candidate-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    need(std::filesystem::create_directory(root), "Cannot reserve owned particle candidate test directory");
    bsp::CandidateJobResult candidate;
    // Without a provider service the emitter is kept and the map publishes; the effect is reported as not
    // precached on its own object and no precache script is generated.
    need(bsp::compile_candidate(candidate_document, root / "missing", "mp_particle_candidate", candidate, error) &&
             candidate.published && !candidate.particle_precache_ready &&
             !std::filesystem::exists(candidate.output_dir / "mod/particle-precache.json") &&
             std::any_of(candidate.diagnostics.begin(), candidate.diagnostics.end(),
                         [&](const auto &d) {
                             return d.object == emitter && d.message.find("was not precached") != std::string::npos;
                         }),
         "Particle build without provider callback failed or did not report the unprecached emitter: " + error);
    auto owned_packages = std::make_shared<const std::vector<Package>>(std::vector<Package>{package});
    std::weak_ptr<const std::vector<Package>> weak = owned_packages;
    bsp::CandidateJobOptions job;
    job.particle_precache = make_candidate_particle_precache_callback(owned_packages);
    owned_packages.reset();
    need(!weak.expired(), "Particle callback failed to retain immutable provider ownership");
    need(bsp::compile_candidate(candidate_document, root / "success", "mp_particle_candidate", candidate, error, job),
         error);
    need(candidate.published && candidate.particle_effects == 1 && candidate.particle_providers_ready &&
             candidate.particle_precache_ready &&
             std::filesystem::exists(candidate.output_dir / "mod/particle-precache.json") &&
             std::filesystem::exists(candidate.output_dir / "mod/scripts/vscripts/scripts.rson"),
         "Particle candidate omitted bounded precache artifacts/statistics");
    need(candidate.receipt_json.find("\"particle_precache_ready\":true") != std::string::npos &&
             candidate.receipt_json.find("mod/particle-precache.json") != std::string::npos,
         "Particle candidate receipt omitted precache state/artifacts");
    auto reject_callback = [&](auto mutate, const char *folder) {
        bsp::CandidateJobOptions invalid;
        auto valid = job.particle_precache;
        invalid.particle_precache = [valid, mutate](const Document &d, std::string_view name,
                                                    bsp::CandidatePrecacheOutput &output, std::string &diagnostic) {
            if (!valid(d, name, output, diagnostic))
                return false;
            mutate(output);
            return true;
        };
        bsp::CandidateJobResult rejected;
        need(!bsp::compile_candidate(candidate_document, root / folder, "mp_particle_candidate", rejected, error,
                                     invalid) &&
                 rejected.stage == "ParticlePrecache" && !rejected.published && !rejected.particle_precache_ready &&
                 !std::filesystem::exists(root / folder),
             "Unsafe or mismatched particle generated output was published");
    };
    reject_callback([](auto &output) { output.mod_id = "Other.Mod"; }, "wrong-mod");
    reject_callback([](auto &output) { output.map_name = "mp_other"; }, "wrong-map");
    reject_callback([](auto &output) { output.files[0].path = "../escape.gnut"; }, "unsafe-path");
    auto no_particles = candidate_document;
    std::erase_if(no_particles.entities,
                  [](const Entity &e) { return e.property("classname") == "info_particle_system"; });
    bsp::CandidateJobResult clean;
    need(bsp::compile_candidate(no_particles, root / "no-particles", "mp_no_particles", clean, error) &&
             clean.published && clean.particle_effects == 0 && !clean.particle_precache_ready,
         "A map with no particles was incorrectly gated by provider service");
    Editor empty;
    ParticlePrecachePlan noop;
    need(plan_particle_precache(empty.document(), "mp_empty", "ReSource.Empty", {}, noop, error) &&
             noop.providers_ready && !noop.precache_scripts_ready && noop.files.empty(),
         "No-particle plan should require no scripts");
}
}
