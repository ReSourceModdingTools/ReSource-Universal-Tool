// Authored TF2 sprp13 + ENTITIES01 codec fixtures. No game assets or code.
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include <bit>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void check(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void put(Bytes &b, std::size_t p, std::uint32_t n, unsigned count = 4)
{
    check(p <= b.size() && count <= b.size() - p, "Source fixture bounds");
    for (unsigned k = 0; k < count; ++k)
        b[p + k] = std::uint8_t(n >> (k * 8));
}
void real(Bytes &b, std::size_t p, float n)
{
    put(b, p, std::bit_cast<std::uint32_t>(n));
}
Bytes bytes(std::string_view s)
{
    return {s.begin(), s.end()};
}
Bytes fixture(bool parents = false)
{
    Bytes payload(4 + 128 + 12 + 64 + 4 + (parents ? 64 : 0));
    put(payload, 0, 1);
    const std::string model = "models/authored/source_prop.mdl";
    std::copy(model.begin(), model.end(), payload.begin() + 4);
    put(payload, 132, 1);
    put(payload, 136, 1);
    put(payload, 140, 1);
    const auto row = 144;
    real(payload, row, 12.5f);
    real(payload, row + 4, -64);
    real(payload, row + 8, 128);
    real(payload, row + 12, 15);
    real(payload, row + 16, 90);
    real(payload, row + 20, -35);
    real(payload, row + 24, .5f);
    payload[row + 30] = 6;
    payload[row + 31] = 20;
    put(payload, row + 32, 7, 2);
    put(payload, row + 34, 65535, 2);
    real(payload, row + 36, -1);
    put(payload, row + 40, 0x1234);
    put(payload, row + 56, 0xffab0123);
    put(payload, row + 60, 0x00400020);
    put(payload, row + 64, parents ? 1 : 0);
    Bytes game(20);
    put(game, 0, 1);
    put(game, 4, 0x73707270);
    put(game, 10, 13, 2);
    put(game, 12, 2064 + 20);
    put(game, 16, std::uint32_t(payload.size()));
    game.insert(game.end(), payload.begin(), payload.end());
    Bytes out(2064);
    put(out, 0, 0x50534272);
    put(out, 4, 37);
    put(out, 8, 17);
    put(out, 12, 127);
    put(out, 16 + 35 * 16, 2064);
    put(out, 16 + 35 * 16 + 4, std::uint32_t(game.size()));
    out.insert(out.end(), game.begin(), game.end());
    const std::string partitions = "01* env spawn";
    put(out, 16 + 24 * 16, std::uint32_t(out.size()));
    put(out, 16 + 24 * 16 + 4, std::uint32_t(partitions.size() + 1));
    out.insert(out.end(), partitions.begin(), partitions.end());
    out.push_back(0);
    return out;
}
std::vector<BspImportEntityPartition> sidecars()
{
    auto env = bytes(
        "ENTITIES01\n{\n\"classname\" \"prop_dynamic\"\n\"model\" \"models/authored/dynamic.mdl\"\n\"origin\" \"1 2 3\"\n\"targetname\" \"preserve\"\n}\n");
    env.push_back(0);
    auto spawn = bytes("ENTITIES01\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 64\"\n}\n");
    spawn.push_back(0);
    return {{"spawn", spawn}, {"env", env}};
}
}
void test_map_bsp_import_props()
{
    auto source = fixture();
    const auto unchanged = source;
    auto provided = sidecars();
    const auto original = provided;
    std::string error;
    std::vector<std::string> paths;
    check(discover_titanfall2_entity_partitions(source, "mp_authored_fixture", paths, error) &&
              paths ==
                  std::vector<std::string>({"maps/mp_authored_fixture_env.ent", "maps/mp_authored_fixture_spawn.ent"}),
          "Partition discovery guessed names or ignored source order");
    std::vector<std::string> models;
    check(inspect_titanfall2_static_prop_models(source, models, error) &&
              models == std::vector<std::string>{"models/authored/source_prop.mdl"},
          "Static model inventory lost exact declared dictionary path");
    auto bad_models = source;
    put(bad_models, 2228 + 28, 1, 2);
    models = {"preserve"};
    check(!inspect_titanfall2_static_prop_models(bad_models, models, error) &&
              models == std::vector<std::string>{"preserve"},
          "Invalid inventory index accepted or changed output");
    BspPropEntityRecovery result;
    check(recover_titanfall2_bsp_props_and_sidecars(source, provided, 100, result, error), error.c_str());
    check(result.static_props == 1 && result.colliding_props == 1 && result.sidecar_entities == 2 &&
              result.next_id == 103 && result.entities.size() == 3 && result.provenance.size() == 3,
          "Source recovery counts/identities differ");
    check(result.model_usage.size() == 2 && result.model_usage[0].model == "models/authored/source_prop.mdl" &&
              result.model_usage[0].classname == "prop_static" && result.model_usage[0].partition == "sprp13" &&
              result.model_usage[0].solid == "6" && result.model_usage[0].entities == 1 &&
              result.model_usage[0].source_ordinal_samples == std::vector<std::uint32_t>{0},
          "Source prop model usage changed class/solid/provenance");
    check(result.model_usage[1].classname == "prop_dynamic" && result.model_usage[1].partition == "env" &&
              result.model_usage[1].entities == 1,
          "Source sidecar model usage was guessed or omitted");
    const auto &prop = result.entities[0];
    check(prop.id == 100 && prop.property("model") == "models/authored/source_prop.mdl" &&
              prop.property("origin") == "12.5 -64 128" && prop.property("angles") == "15 90 -35" &&
              prop.property("modelscale") == "0.5" && prop.property("skin") == "7" && prop.property("solid") == "6" &&
              prop.property("staticpropflags") == "20",
          "Static prop source values were altered or converted");
    check(prop.property("_resource_source_sprp13_row").size() == 128 &&
              prop.property("_resource_source_sprp13_file_offset") == "2228" &&
              prop.property("_resource_import_sha256") == result.source_sha256 && result.sprp_payload.size() == 212,
          "Exact static prop provenance bytes were lost");
    check(result.entities[1].property("targetname") == "preserve" &&
              result.entities[1].property("model") == "models/authored/dynamic.mdl" &&
              result.entities[1].properties[0].first == "classname" && result.provenance[1].partition == "env" &&
              result.provenance[2].partition == "spawn",
          "Sidecar property order or source descriptor order was lost");
    check(result.required_model_paths ==
              std::vector<std::string>({"models/authored/dynamic.mdl", "models/authored/source_prop.mdl"}),
          "Source model prerequisites were silently remapped or omitted");
    check(source == unchanged && provided[0].bytes == original[0].bytes && provided[1].bytes == original[1].bytes &&
              result.partitions[0].bytes == provided[1].bytes,
          "Source recovery modified inputs or failed raw partition retention");
    auto reject = [&](Bytes bad, std::vector<BspImportEntityPartition> parts, ObjectId first = 100) {
        BspPropEntityRecovery untouched;
        untouched.next_id = 987;
        untouched.source_sha256 = "unchanged";
        check(!recover_titanfall2_bsp_props_and_sidecars(bad, parts, first, untouched, error) && !error.empty() &&
                  untouched.next_id == 987 && untouched.source_sha256 == "unchanged" && untouched.entities.empty(),
              "Bad source recovery accepted or changed output");
    };
    auto bad = source;
    put(bad, 2064 + 10, 12, 2);
    reject(bad, provided);
    bad = source;
    put(bad, 2064 + 12, 0);
    reject(bad, provided);
    bad = source;
    real(bad, 2228, std::bit_cast<float>(0x7fc00000u));
    reject(bad, provided);
    bad = source;
    put(bad, 2228 + 28, 1, 2);
    reject(bad, provided);
    bad = source;
    real(bad, 2228 + 24, 0);
    reject(bad, provided);
    bad = source;
    put(bad, 2064 + 20 + 132, 65536);
    reject(bad, provided);
    bad = source;
    put(bad, 2228 + 64, 1);
    reject(bad, provided);
    auto parts = provided;
    parts.pop_back();
    reject(source, parts);
    parts = provided;
    parts[0].partition = "env";
    reject(source, parts);
    parts = provided;
    parts[0].bytes[0] = 'X';
    reject(source, parts);
    parts = provided;
    parts[0].bytes.insert(parts[0].bytes.begin() + 12, 0);
    reject(source, parts);
    reject(source, provided, max_object_id);
    auto with_parents = fixture(true);
    check(recover_titanfall2_bsp_props_and_sidecars(with_parents, provided, 100, result, error) &&
              result.parent_records == 1 && result.sprp_payload.size() == 276,
          "Unknown parent-tail bytes were discarded or invented");
    paths = {"preserve"};
    check(!discover_titanfall2_entity_partitions(source, "../unsafe", paths, error) &&
              paths == std::vector<std::string>{"preserve"},
          "Unsafe source map path changed discovery output");
}
}
