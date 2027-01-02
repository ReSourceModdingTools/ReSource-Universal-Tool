// Self-test family "efct-edit": one focused round trip (schema field write/read, pack JSON,
// standalone RPak8 write -> open_rpak -> inspect_efct equality, compile_efct).
#include "formats/efct_edit.hpp"
#include "modules/ReIgnite/efct_rpak_patch.hpp"
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>

namespace rsr::efct_edit
{
namespace
{
void check(bool value, const std::string &what)
{
    if (!value)
        throw Error("efct-edit: " + what);
}
const FieldSchema &field(const std::vector<FieldSchema> &fields, std::string_view name)
{
    for (const auto &f : fields)
        if (f.name == name)
            return f;
    throw Error("efct-edit: schema field missing: " + std::string(name));
}
// Header bytes the writer owns (pointers, string blocks, counts) are excluded from equality.
Bytes canonical_header(Bytes h)
{
    h.resize(0x140);
    for (auto [at, n] : {std::pair{0x00, 8}, {0x18, 0x20}, {0x40, 0x20}, {0x80, 0x20}})
        std::fill_n(h.begin() + at, n, std::uint8_t(0));
    return h;
}
void same(const EfctDefinition &a, const EfctDefinition &b, bool exact_header, const std::string &stage)
{
    check(a.name == b.name && a.guid == b.guid && a.elements.size() == b.elements.size(),
          stage + ": effect identity/element count");
    for (std::size_t i = 0; i < a.elements.size(); ++i)
    {
        const auto &x = a.elements[i];
        const auto &y = b.elements[i];
        check(x.name == y.name && x.material == y.material && x.maximum_particles == y.maximum_particles &&
                  x.initial_particles == y.initial_particles,
              stage + ": element " + x.name);
        check(exact_header ? x.header == y.header : canonical_header(x.header) == canonical_header(y.header),
              stage + ": header bytes of " + x.name);
        check(x.children.size() == y.children.size(), stage + ": child count");
        for (std::size_t c = 0; c < x.children.size(); ++c)
            check(x.children[c].time == y.children[c].time && x.children[c].flags == y.children[c].flags &&
                      x.children[c].index == y.children[c].index,
                  stage + ": child link");
        for (int g = 0; g < 6; ++g)
        {
            check(x.groups[g].size() == y.groups[g].size(), stage + ": operator count");
            for (std::size_t j = 0; j < x.groups[g].size(); ++j)
            {
                const auto &p = x.groups[g][j];
                const auto &q = y.groups[g][j];
                check(p.name == q.name && p.prefix == q.prefix && p.payload == q.payload &&
                          p.payload_strings == q.payload_strings,
                      stage + ": operator " + p.name);
            }
        }
    }
}
// The game needs each child registered before its parent; an order that already loads is kept.
void registration_order(const EfctDefinition &parent_first)
{
    const auto &child = parent_first.elements[1];
    std::set<std::string> none, resident{child.name};
    auto alone = parent_first, after_child = parent_first;
    check(order_for_registration(alone, none) && alone.elements[0].name == child.name &&
              alone.elements[1].name == parent_first.elements[0].name && alone.elements[1].children[0].index == 0 &&
              alone.elements[1].children[0].time == parent_first.elements[0].children[0].time,
          "a child that is not registered yet moves before its parent");
    check(none.size() == 2, "registered names are collected");
    check(!order_for_registration(alone, resident) && alone.elements[0].name == child.name, "an order that loads stays");
    resident = {child.name};
    check(!order_for_registration(after_child, resident) && after_child.elements[1].name == child.name,
          "the shipped order stays when the child is an earlier effect");
}
// A file that cannot be read says which element and which value is wrong.
void refused_json(const EfctDefinition &source)
{
    const auto good = to_pack_json(std::span(&source, 1));
    const auto refused = [&](const std::string &from, const std::string &to, const std::string &reason) {
        auto bad = good;
        const auto at = bad.find(from);
        check(at != std::string::npos, "refused JSON test value");
        bad.replace(at, from.size(), to);
        std::string error;
        try
        {
            from_pack_json(bad);
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
        check(error.find(reason) != std::string::npos, "JSON error does not say '" + reason + "': " + error);
    };
    const auto max = "\"maximumParticles\":" + std::to_string(source.elements[0].maximum_particles);
    refused(max, "\"maximumParticles\":\"many\"", source.elements[0].name + ": Invalid maximumParticles");
    refused("\"headerHex\":\"", "\"headerHex\":\"0", source.elements[0].name + ": EFCT hex field has an odd number of digits");
    refused("\"guid\":\"0x", "\"guid\":\"0xzz", "Invalid EFCT guid");
    refused("\"unsupportedFeatures\":[]", "\"unsupportedFeatures\":[\"screen shake\"]", "does not support: screen shake");
}
void damaged_operator(EfctDefinition source)
{
    for (auto &e : source.elements)
        for (auto &group : e.groups)
            for (auto &op : group)
            {
                if (op.payload.empty())
                    continue;
                op.payload.resize(op.payload.size() / 2);
                std::string error;
                try
                {
                    write_rpak(std::span(&source, 1));
                }
                catch (const std::exception &x)
                {
                    error = x.what();
                }
                check(error.find(op.name + ": the operator is damaged and cannot be saved") != std::string::npos,
                      "an operator that lost data is written: " + error);
                return;
            }
}
void round_trip(const EfctDefinition &source)
{
    damaged_operator(source);
    refused_json(source);
    const auto back = from_pack_json(to_pack_json(std::span(&source, 1)));
    check(back.size() == 1, "pack JSON effect count");
    same(source, back[0], true, "pack JSON");
    const auto before = package_time_now();
    const auto bytes = write_rpak(std::span(&source, 1));
    check(package_time(bytes) >= before, "written RPak has no build time");
    check(package_time(patch_rpak_image(bytes, std::span(&source, 1))) > package_time(bytes),
          "patched RPak is not newer than its source");
    const auto file = std::filesystem::temp_directory_path() /
                      ("rut_efct_edit_selftest_" + std::to_string(GetCurrentProcessId()) + ".rpak");
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        check(bool(out), "temp RPak write");
    }
    std::optional<EfctDefinition> inspected;
    std::string error;
    try
    {
        const auto package = open_rpak(file);
        check(package.assets.size() == 1 && package.assets[0].type == "efct", "written RPak asset table");
        inspected = inspect_efct(package, package.assets[0]);
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    check(error.empty(), "written RPak did not load: " + error);
    auto expected = source;
    std::set<std::string> registered;
    order_for_registration(expected, registered);
    normalize_for_pack(expected);
    same(expected, *inspected, false, "RPak round trip");
    const auto compiled = compile_efct(*inspected);
    check(bool(compiled.program), "compile_efct rejected the round-tripped effect: " + compiled.blocker);
}
std::optional<EfctDefinition> corpus_effect()
{
    std::filesystem::path path;
    auto env = [](const wchar_t *name) -> std::wstring {
        wchar_t buffer[32768];
        const auto n = GetEnvironmentVariableW(name, buffer, 32768);
        return n && n < 32768 ? std::wstring(buffer, n) : std::wstring();
    };
    if (auto corpus = env(L"RUT_EFCT_CORPUS"); !corpus.empty())
        path = corpus;
    else if (auto local = env(L"LOCALAPPDATA"); !local.empty())
        path = std::filesystem::path(local) / "Programs/R5VLibrary/DEVSDKBUILD/paks/Win64/effects.rpak";
    std::error_code e;
    if (path.empty() || !std::filesystem::is_regular_file(path, e))
        return std::nullopt;
    const auto package = open_rpak(path);
    std::size_t tried = 0;
    for (const auto &a : package.assets)
    {
        if (a.type != "efct")
            continue;
        if (++tried > 400)
            break;
        try
        {
            auto d = inspect_efct(package, a);
            bool decal = false;
            for (const auto &el : d.elements)
                for (const auto &g : el.groups)
                    for (const auto &op : g)
                        decal |= !op.payload_strings.empty();
            if (d.elements.size() > 1 && !decal && compile_efct(d).program)
                return d;
        }
        catch (const std::exception &)
        {
        }
    }
    return std::nullopt;
}
}

void test_history(const EfctDefinition &d)
{
    const auto capacity = [](const History &h, std::size_t i) { return h.effects().at(i).def.elements[0].maximum_particles; };
    const auto edit = [&](History &h, std::size_t i, std::uint32_t particles, const char *label) {
        auto e = h.effects().at(i);
        e.def.elements[0].maximum_particles = particles;
        h.edit(i, e, label);
    };
    History h;
    check(!h.unsaved() && !h.can_undo() && !h.undo() && !h.redo(), "nothing open, nothing to undo");
    const OpenEffect opened{d, "a.rpak"};
    h.reset(std::span(&opened, 1), true);
    check(!h.unsaved(), "an opened effect is saved");
    edit(h, 0, 32, "capacity");
    check(h.unsaved() && h.undo_label() == "capacity" && h.undo() && capacity(h, 0) == 16 && h.redo() && capacity(h, 0) == 32,
          "undo/redo");
    // The saved mark belongs to what was written.
    check(h.undo() && !h.unsaved() && h.redo() && h.unsaved(), "undo back to the saved state shows saved");
    const auto written = h.snapshot();
    edit(h, 0, 64, "while the save runs");
    h.mark_saved(written);
    check(h.unsaved(), "an edit made while a save runs is not saved by it");
    check(h.undo() && !h.unsaved() && h.undo() && h.unsaved(), "the written state is the saved one, the one before is not");
    check(h.redo() && !h.unsaved(), "redo to the saved state shows saved");
    // Effects come and go as steps.
    const OpenEffect second{make_definition("rut_selftest/second"), "b.rpak"};
    h.add(std::span(&second, 1), "Add effect");
    check(h.effects().size() == 2 && h.changed() == 1 && h.unsaved(), "add an effect");
    edit(h, 1, 7, "second");
    h.remove(0, "Remove effect");
    check(h.effects().size() == 1 && capacity(h, 0) == 7, "remove an effect");
    check(h.undo() && h.effects().size() == 2 && h.changed() == 0 && capacity(h, 0) == 32 && h.effects()[0].source == "a.rpak",
          "undo brings a removed effect back");
    check(h.undo() && h.undo_label() == "Add effect", "the edits before the removal are still there");
    // A save that leaves an effect out marks only the others.
    auto part = h.snapshot();
    part.effects.pop_back();
    part.whole = false;
    h.mark_saved(part);
    check(h.unsaved() && !h.unsaved(0) && h.unsaved(1), "an effect the save left out stays unsaved");
    h.mark_saved(h.snapshot());
    check(!h.unsaved(), "all written");
    // Remove 1 of 2 and save the other into its package.
    h.remove(1, "Remove effect");
    check(h.unsaved(), "a removal is a change");
    part = h.snapshot();
    part.whole = false;
    h.mark_saved(part);
    check(!h.unsaved(), "the effect that is left is written");
    // A save that ends after another document was opened says nothing about it.
    const auto old = h.snapshot();
    h.reset(std::span(&second, 1), false);
    check(h.unsaved(), "a new effect is unsaved");
    h.mark_saved(old);
    check(h.unsaved(), "a late save leaves the new document alone");
}
void test_child_target()
{
    auto d = make_definition("rut_selftest/links");
    const auto link = [&](std::size_t from, std::uint32_t to) {
        EfctChild c;
        c.index = to;
        d.elements[from].children.push_back(c);
    };
    check(!child_target(d, 0), "a single element has nothing to link to");
    d.elements.push_back(make_element("b"));
    d.elements.push_back(make_element("c"));
    check(child_target(d, 0) == 1u && child_target(d, 2) == 0u, "a new link points at another element");
    link(0, 1);
    check(child_target(d, 0) == 2u, "at one it has no link to");
    check(child_target(d, 1) == 2u, "and at none that leads back");
    link(1, 2);
    check(!child_target(d, 2), "no target when every element leads back");
    link(0, 2);
    check(child_target(d, 0) == 1u, "a 2nd link to the same element when all have 1");
}
void test_duplicate()
{
    std::vector<EfctDefinition> open{make_definition("rut_selftest/spark")};
    open[0].elements.push_back(make_element("rut_selftest/spark/glow"));
    open[0].elements.push_back(make_element("shared/smoke"));
    for (int i = 0; i < 2; ++i)
        open.push_back(duplicate_effect(open[0], open));
    std::set<std::string> names, elements;
    std::set<std::uint64_t> guids, ids;
    for (const auto &d : open)
    {
        names.insert(d.name);
        guids.insert(d.guid);
        check(d.guid == string_to_guid("effect/" + d.name + ".rpak"), "the asset ID of " + d.name + " comes from its name");
        for (const auto &e : d.elements)
        {
            elements.insert(e.name);
            std::uint64_t id = 0;
            std::memcpy(&id, e.header.data() + 8, 8);
            ids.insert(id);
            check(id == string_to_guid("efct-element/" + e.name), "the ID of element " + e.name + " comes from its name");
        }
    }
    check(names.size() == 3 && guids.size() == 3 && !guids.contains(0), "every copy has a name and an asset ID of its own");
    check(elements.size() == 9 && ids.size() == 9, "and so have its elements");
    check(open[1].name == "rut_selftest/spark_copy" && open[1].elements[1].name == "rut_selftest/spark_copy/glow" &&
              open[2].name == "rut_selftest/spark_copy2",
          "names of the copies");
    check(!write_rpak(open).empty(), "an effect and its copies pack together");
    auto twice = open;
    twice[1].guid = twice[0].guid;
    std::string error;
    try
    {
        write_rpak(twice);
    }
    catch (const std::exception &x)
    {
        error = x.what();
    }
    check(error.starts_with(open[0].name + " and " + open[1].name + " have the same asset ID"),
          "2 effects with 1 asset ID: " + error);
    auto &e = open[0].elements;
    e.push_back(duplicate_element(e[1], open));
    e.push_back(duplicate_element(e[1], open));
    check(e[3].name == "rut_selftest/spark/glow_copy" && e[4].name == "rut_selftest/spark/glow_copy2", "element copies");
    e.erase(e.begin() + 1);
    e.push_back(new_element(open[0], open));
    e.erase(e.begin() + 1);
    e.push_back(new_element(open[0], open));
    check(e[3].name != e[4].name && e.back().name.starts_with("rut_selftest/spark/element_"), "a new element has a name of its own");
}
// The IDs of operators come from what they are: equal in every run, and never 2 times in 1 element.
void test_operator_ids()
{
    const auto id = [](const EfctOperator &op) { return Bytes(op.prefix.begin() + 16, op.prefix.begin() + 32); };
    const auto made = [&](const char *element) {
        auto e = make_element(element);
        for (const auto &[name, group] : {std::pair{"Lifetime Random", 0}, {"Radius Random", 0}, {"Lifetime Random", 0},
                                          {"Lifespan Decay", 1}})
        {
            e.groups[group].push_back(make_operator(*Schema::get().find(name, group)));
            identify_operator(e, e.groups[group].back());
        }
        return e;
    };
    const auto ids = [&](const EfctElement &e) {
        std::vector<Bytes> out;
        for (const auto &g : e.groups)
            for (const auto &op : g)
                out.push_back(id(op));
        return out;
    };
    const auto first = ids(made("rut_selftest/ids")), again = ids(made("rut_selftest/ids"));
    const auto other = ids(made("rut_selftest/other"));
    check(first == again, "an operator gets another ID when it is made again");
    std::set<Bytes> all(first.begin(), first.end());
    all.insert(other.begin(), other.end());
    check(all.size() == first.size() + other.size() && !all.contains(Bytes(16)), "operators share an ID");
    auto renamed = made("rut_selftest/ids");
    rename_element(renamed, "rut_selftest/other");
    check(ids(renamed) == other, "a renamed element has other IDs than one made under that name");
}
void test_efct_edit()
{
    const auto &schema = Schema::get();
    check(schema.operators.size() >= 150 && schema.header_fields().size() >= 70 && !schema.prefix_fields().empty(),
          "schema profiles loaded");
    check(schema.loads_in_engine("Lifetime Random", 0) && !schema.loads_in_engine("Lifetime Random", 2),
          "native class registry gate");

    auto d = make_definition("rut_selftest/efct_edit");
    auto add = [&](EfctElement &e, const char *name, int g) -> EfctOperator & {
        const auto *s = schema.find(name, g);
        check(s != nullptr, std::string("profile operator ") + name);
        e.groups[g].push_back(make_operator(*s));
        return e.groups[g].back();
    };
    auto &root = d.elements[0];
    root.material = "effects/white";
    root.maximum_particles = 16;
    add(root, "emit_instantaneously", 3);
    add(root, "Lifetime Random", 0);
    auto &radius = add(root, "Radius Random", 0);
    add(root, "Lifespan Decay", 1);
    add(root, "render_animated_sprites", 2);
    auto child = make_element("rut_selftest/efct_edit/child");
    child.material = "effects/white";
    child.maximum_particles = 8;
    child.initial_particles = 3;
    add(child, "emit_instantaneously", 3);
    add(child, "Lifetime Random", 0);
    add(child, "Lifespan Decay", 1);
    add(child, "render_animated_sprites", 2);
    d.elements.push_back(std::move(child));
    d.elements[0].children.push_back({.25f, 0, 1}); // not through `root`: the element list has grown
    for (auto &e : d.elements)
        sync_header(e);
    // Typed field write/read: payload, prefix and header.
    const auto *radiusSchema = schema.find("Radius Random", 0);
    Value v;
    v.kind = FieldKind::Float;
    v.f[0] = 7.5;
    write_field(field(radiusSchema->fields, "radius_max"), radius, v);
    check(read_field(field(radiusSchema->fields, "radius_max"), radius).f[0] == 7.5, "payload field write/read");
    const auto &endcap = field(schema.prefix_fields(), "operator end cap state");
    check(read_field(endcap, radius).f[0] == -1, "prefix default end-cap state");
    v.kind = FieldKind::Int;
    v.f[0] = 0;
    write_field(endcap, radius, v);
    check(read_field(endcap, radius).f[0] == 0, "prefix field write/read");
    const auto &tint = field(schema.header_fields(), "color");
    Value c;
    c.kind = FieldKind::Rgba8;
    c.f[0] = 255;
    c.f[1] = 128;
    c.f[2] = 0;
    c.f[3] = 200;
    write_header(tint, d.elements[0], c);
    const auto tr = read_header(tint, d.elements[0]);
    check(tr.f[1] == 128 && tr.f[3] == 200, "header field write/read");
    check(read_header(field(schema.header_fields(), "max_particles"), d.elements[0]).f[0] == 16,
          "max particles header view");
    check(read_header(field(schema.header_fields(), "initial_particles"), d.elements[1]).f[0] == 3,
          "initial particles header view");
    for (const auto &issue : validate(d))
        check(issue.severity < 2, "validate: " + issue.text);
    // Stock effects hold 0 and fewer, and the game reads them as 1: a warning, and the value stays when saved.
    for (const auto &[count, severity] : {std::pair{0u, 1}, {0xffffffffu, 1}, {5001u, 1}, {5000u, 0}})
    {
        auto counted = d;
        counted.elements[0].maximum_particles = count;
        int most = 0;
        for (const auto &issue : validate(counted))
            if (issue.element == 0 && issue.text.find("particles") != std::string::npos && issue.severity > most)
                most = issue.severity;
        check(most == severity, "issue for the max particles " + std::to_string(count));
        sync_header(counted.elements[0]);
        round_trip(counted);
    }
    test_history(d);
    test_child_target();
    test_duplicate();
    test_operator_ids();
    registration_order(d);
    round_trip(d);
    if (auto corpus = corpus_effect())
        round_trip(*corpus);
    test_efct_rpak_patch(); // save-into-existing-RPak (modules/ReIgnite/efct_rpak_patch.cpp)
}
}
