// Original trigger designer checks: typed drafts never claim native emission.
#include "formats/rb_triggers_io.hpp"
#include "formats/map_trigger_designer.hpp"
#include <limits>
#include <stdexcept>
#include <chrono>
#include <fstream>
#include <set>

namespace rsr::map
{
namespace
{
void require_trigger(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool same_draft(const TriggerDraft &a, const TriggerDraft &b)
{
    return a.label == b.label && a.classname == b.classname && a.properties == b.properties && a.outputs == b.outputs &&
           a.minimum.x == b.minimum.x && a.minimum.y == b.minimum.y && a.minimum.z == b.minimum.z &&
           a.maximum.x == b.maximum.x && a.maximum.y == b.maximum.y && a.maximum.z == b.maximum.z;
}
}
void test_map_trigger_designer()
{
    std::string error;
    require_trigger(trigger_catalog().size() == 38, "Curated trigger catalog changed unexpectedly");
    std::set<std::string> template_ids, template_classes;
    for (const auto &item : trigger_templates())
    {
        require_trigger(template_ids.insert(std::string(item.id)).second, "Duplicate trigger template ID");
        template_classes.insert(std::string(item.classname));
        TriggerDraft generated;
        require_trigger(make_trigger_template(item.id, generated, error) && generated.classname == item.classname &&
                            validate_trigger_draft(generated, error) &&
                            trigger_native_export_readiness(generated, error),
                        "Trigger template factory made a trigger that does not compile");
        if (rb_triggers::base_trigger(item.classname) && !generated.properties.contains("slipSpeed") &&
            !item.classname.starts_with("trigger_no_"))
            require_trigger(generated.properties.at("triggerFilterUseNew") == "1" &&
                                (generated.properties.at("triggerFilterPlayer") == "all" ||
                                 generated.properties.at("triggerFilterNpc") == "all"),
                            "Trigger template lets nothing in");
        require_trigger((item.readiness == TriggerTemplateReadiness::ServerScript) ==
                                rb_triggers::draft_only(item.classname) &&
                            !item.requirements.empty(),
                        "Trigger template lacked explicit runtime-pending requirements");
    }
    for (const auto &item : trigger_catalog())
        require_trigger(template_classes.contains(std::string(item.classname)),
                        "Supported trigger class has no template factory");
    TriggerDraft damage_template;
    require_trigger(make_trigger_template("damage-area", damage_template, error) &&
                        damage_template.properties.at("damageSourceName") == "burn",
                    "Damage template selected fall force-kill semantics by default");
    damage_template.properties["damageSourceName"] = "fall";
    require_trigger(validate_trigger_draft(damage_template, error),
                    "Explicit warned stock fall source should remain authorable");
    for (const auto *id : {"flag-set", "flag-clear", "flag-set-once"})
    {
        TriggerDraft flag;
        require_trigger(make_trigger_template(id, flag, error), error.c_str());
        require_trigger(flag.properties.contains(std::string(id) == "flag-clear" ? "scr_flagClear" : "scr_flagSet"),
                        "Flag behavior template has no actual typed action");
        if (std::string(id) == "flag-set-once")
            require_trigger(flag.classname == "trigger_once" && flag.properties.at("trigger_once") == "1",
                            "Once flag template lost native/script one-shot intent");
    }
    MapTriggerDesignerState template_state;
    template_state.draft.label = "Preserve dirty draft";
    template_state.draft_path = "preserve.rtrigger";
    template_state.dirty = true;
    const auto dirty_before = template_state.draft;
    require_trigger(request_trigger_template(template_state, "damage-area", false, error) ==
                            TriggerTemplateApplyResult::NeedsConfirmation &&
                        same_draft(template_state.draft, dirty_before) &&
                        template_state.draft_path == "preserve.rtrigger" &&
                        template_state.pending_template == "damage-area",
                    "Template silently overwrote dirty draft");
    require_trigger(request_trigger_template(template_state, "damage-area", true, error) ==
                            TriggerTemplateApplyResult::Applied &&
                        template_state.draft.classname == "trigger_hurt" && template_state.draft_path.empty() &&
                        template_state.dirty && template_state.pending_template.empty(),
                    "Approved template replacement failed");
    const auto approved_before = template_state.draft;
    require_trigger(request_trigger_template(template_state, "unknown-template", true, error) ==
                            TriggerTemplateApplyResult::Failed &&
                        same_draft(template_state.draft, approved_before),
                    "Unknown template changed draft");
    for (const auto &spec : trigger_catalog())
    {
        TriggerDraft draft;
        draft.classname = spec.classname;
        require_trigger(validate_trigger_draft(draft, error), error.c_str());
        for (const auto &field : spec.fields)
            if (field.key != "scr_flagTrueAny" && field.key != "scr_flagFalseAny")
                draft.properties.emplace(field.key, field.suggested_value);
        require_trigger(validate_trigger_draft(draft, error), error.c_str());
        std::string json;
        require_trigger(serialize_trigger_draft(draft, json, error), error.c_str());
        TriggerDraft loaded;
        require_trigger(parse_trigger_draft(json, loaded, error) && same_draft(draft, loaded),
                        "Typed trigger draft did not round-trip");
        require_trigger(trigger_native_export_readiness(loaded, error), error.c_str());
    }
    {
        TriggerDraft t, copy;
        t.properties = {
            {"triggerFilterPlayer", "pilot"}, {"triggerFilterNpc", "soldier"}, {"triggerFilterLifeState", "alive"}};
        t.outputs = {{"OnTrigger", "first,Enable,,0,-1"}, {"OnTrigger", "second,Disable,,0.5,1"}};
        std::string json;
        require_trigger(serialize_trigger_draft(t, json, error) && parse_trigger_draft(json, copy, error) &&
                            same_draft(t, copy) && trigger_native_export_readiness(copy, error),
                        "Repeated outputs failed round trip");
        t.outputs.back().second = "second,Disable,,nan,1";
        require_trigger(!validate_trigger_draft(t, error), "Invalid connection delay accepted");
        require_trigger(set_trigger_draft_class(copy, "trigger_slip", error) && copy.outputs.empty(),
                        "Incompatible output survived class change");
        copy.properties["slipSpeed"] = "200";
        copy.properties["slipAcceleration"] = "30";
        require_trigger(trigger_native_export_readiness(copy, error), "Slip fields rejected");
    }
    {
        for (const auto &cls : rb_entity_schema_s3())
        {
            if (!cls.classname.starts_with("trigger_"))
                continue;
            const auto *spec = find_trigger_class(cls.classname);
            require_trigger(spec != nullptr, "Missing server trigger class");
            for (const auto &field : cls.fields)
            {
                if (field.is_output())
                {
                    require_trigger(rb_triggers::output(cls.classname, field.name), "Missing inherited output");
                    continue;
                }
                if (!field.is_key() || field.name == "classname" || field.name == "model" || field.name == "modelindex")
                    continue;
                auto key =
                    cls.classname == "trigger_wind" && field.name == "speed" ? std::string_view("Speed") : field.name;
                require_trigger(
                    std::any_of(spec->fields.begin(), spec->fields.end(), [&](const auto &f) { return f.key == key; }),
                    "Missing native trigger key");
            }
        }
        TriggerDraft t;
        std::string script;
        t.classname = "trigger_cylinder_heavy";
        t.properties["Cylinder origin Z"] = "32";
        require_trigger(rb_triggers::server_script(t, script) && script.find("SetAboveHeight( 96.") != script.npos &&
                            script.find("SetBelowHeight( 32.") != script.npos,
                        "Cylinder geometry mismatch");
        t.maximum.x += 1;
        require_trigger(!rb_triggers::server_script(t, script), "Noncircular cylinder silently resized");
        t.maximum.x -= 1;
        t.classname = "trigger_point_gravity";
        t.properties.clear();
        require_trigger(!rb_triggers::server_script(t, script), "Missing gravity parameters guessed");
        for (auto key : rb_triggers::gravity_args)
            t.properties.emplace(key, "1");
        require_trigger(rb_triggers::server_script(t, script) &&
                            script.find("SetParams( 1.00000000, 64.") != script.npos,
                        "Gravity outer radius mismatch");
        t.properties.clear();
        t.classname = "trigger_multiple_clientside";
        t.properties["script_flag"] = std::string(63, 'a');
        require_trigger(trigger_native_export_readiness(t, error), "Client model rejected");
        t.properties["script_flag"] += "b";
        require_trigger(!validate_trigger_draft(t, error), "Truncated client script flag admitted");
        t.classname = "trigger_impact";
        t.properties = {{"link_to_guid_1", "ff"}};
        t.outputs = {{"ImpactForce", "a,Enable,,0,-1"}, {"ImpactForce", "b,Enable,,0,-1"}};
        require_trigger(trigger_native_export_readiness(t, error), "Repeated ImpactForce rejected");
    }
    TriggerDraft valid, output;
    output.label = "Preserve on failure";
    const auto before = output;
    auto switching = valid;
    switching.properties["wait"] = "2";
    switching.properties["StartDisabled"] = "1";
    const auto same_selection = switching;
    require_trigger(!set_trigger_draft_class(switching, "trigger_multiple", error) && error.empty() &&
                        same_draft(switching, same_selection),
                    "Reselecting current trigger class erased properties");
    require_trigger(set_trigger_draft_class(switching, "trigger_hurt", error) && switching.properties.at("triggerFilterPlayer") == "all" &&
                        switching.properties.at("wait") == "2" && switching.properties.at("StartDisabled") == "1",
                    "Trigger class switch lost shared fields or retained unsupported fields");
    TriggerDraft fresh;
    require_trigger(set_trigger_draft_class(fresh, "trigger_multiple", error) &&
                        fresh.properties.at("triggerFilterUseNew") == "1" &&
                        set_trigger_draft_class(fresh, "trigger_look", error) &&
                        fresh.properties.at("FieldOfView") == "0.9" && fresh.properties.at("spawnflags") == "1" &&
                        set_trigger_draft_class(fresh, "trigger_slip", error) &&
                        !fresh.properties.contains("FieldOfView") && !fresh.properties.contains("triggerFilterUseNew") &&
                        fresh.properties.at("spawnflags") == "4097",
                    "Start values did not follow the trigger class");
    const auto before_unknown = switching;
    require_trigger(!set_trigger_draft_class(switching, "trigger_invalid", error) && !error.empty() &&
                        same_draft(switching, before_unknown),
                    "Invalid class switch changed trigger draft");
    auto rejects = [&](TriggerDraft bad, const char *why) {
        std::string untouched = "preserved";
        require_trigger(!validate_trigger_draft(bad, error), why);
        require_trigger(!serialize_trigger_draft(bad, untouched, error) && untouched == "preserved",
                        "Invalid trigger draft changed encoded output");
    };
    auto bad = valid;
    bad.properties = {{"scr_flagTrueAll", "a"}, {"scr_flagTrueAny", "b"}};
    rejects(bad, "Contradictory flag condition modes admitted");
    bad.properties = {{"scr_flagFalseAll", "a"}, {"scr_flagFalseAny", "b"}};
    rejects(bad, "Contradictory false flag condition modes admitted");
    bad = valid;
    bad.classname = "trigger_made_up";
    rejects(bad, "Unknown trigger class admitted");
    bad = valid;
    bad.minimum.z = bad.maximum.z;
    rejects(bad, "Zero-thickness trigger accepted");
    bad = valid;
    bad.minimum.x = std::numeric_limits<double>::quiet_NaN();
    rejects(bad, "Nonfinite trigger corner accepted");
    bad = valid;
    bad.minimum.x = 999999;
    bad.maximum.x = 999999.02;
    rejects(bad, "Float-collapsed trigger bounds accepted");
    for (const auto *key : {"model", "modelindex", "*coll0", "classname", "origin", "_resource_tag"})
    {
        bad = valid;
        bad.properties[key] = "1";
        rejects(bad, "Generated trigger property admitted");
    }
    bad = valid;
    bad.properties["editorclass"] = "1";
    require_trigger(validate_trigger_draft(bad, error), "Unknown authored trigger property was not passed through");
    bad = valid;
    bad.properties["spawnflags"] = "-1";
    require_trigger(validate_trigger_draft(bad, error), "Signed int32 spawn flags were refused");
    bad = valid;
    bad.properties["spawnflags"] = "2147483648";
    rejects(bad, "Overflowed raw spawn flags admitted");
    bad = valid;
    bad.properties["StartDisabled"] = "true";
    rejects(bad, "Noncanonical trigger boolean admitted");
    bad = valid;
    bad.properties["triggerFilterPlayer"] = "guessed-player-filter";
    require_trigger(validate_trigger_draft(bad, error), "Authored player filter value was refused");
    bad.properties["triggerFilterPlayer"] = "a\"b";
    rejects(bad, "Quoted player filter value admitted");
    bad = valid;
    bad.classname = "trigger_hurt";
    bad.properties["damageSourceName"] = "arbitrary_script_name";
    require_trigger(validate_trigger_draft(bad, error), "Authored damage-source value was refused");
    bad = valid;
    bad.properties["wait"] = "nan";
    rejects(bad, "Nonfinite trigger numeric field admitted");
    bad = valid;
    bad.properties["wait"] = "3 trailing";
    rejects(bad, "Trailing numeric text admitted");
    bad = valid;
    bad.properties["scr_flagSet"] = "first,,second";
    rejects(bad, "Empty script flag token admitted");
    bad = valid;
    bad.properties["targetname"] = "x\"\n\"model\" \"*1";
    rejects(bad, "Trigger text injection admitted");
    bad = valid;
    bad.label = std::string("invalid-") + char(0xc3) + char(0x28);
    std::string preserved = "preserved";
    require_trigger(!serialize_trigger_draft(bad, preserved, error) && preserved == "preserved",
                    "Invalid UTF-8 draft emitted or changed output");
    std::string encoded;
    require_trigger(serialize_trigger_draft(valid, encoded, error), error.c_str());
    auto rejects_json = [&](const std::string &text, const char *why) {
        require_trigger(!parse_trigger_draft(text, output, error) && same_draft(output, before), why);
    };
    rejects_json(encoded + " garbage", "Trailing trigger JSON accepted or output changed");
    auto duplicate = encoded;
    duplicate.insert(1, "\"target\":\"apex-s3\",");
    rejects_json(duplicate, "Duplicate trigger JSON field accepted");
    auto unknown = encoded;
    unknown.insert(1, "\"future_data\":1,");
    rejects_json(unknown, "Unknown trigger JSON field silently discarded");
    auto wrong_target = encoded;
    wrong_target.replace(wrong_target.find("apex-s3"), 7, "other-v");
    rejects_json(wrong_target, "Unsupported trigger target accepted");
    auto duplicate_property = encoded;
    auto property = duplicate_property.find("\"properties\":{");
    require_trigger(property != std::string::npos, "Draft JSON properties field missing");
    duplicate_property.insert(property + 14, "\"wait\":\"1\",\"wait\":\"2\"");
    rejects_json(duplicate_property, "Duplicate property accepted");
    rejects_json(std::string(65537, ' '), "Excessive trigger draft accepted");
    std::string nested = "{\"x\":" + std::string(10, '[') + "0" + std::string(10, ']') + "}";
    rejects_json(nested, "Excessive trigger JSON nesting accepted");
    // File I/O is bounded and commits by replacement; invalid edits cannot
    // truncate a previously saved draft. Cleanup removes only our known files.
    auto folder =
        std::filesystem::temp_directory_path() /
        ("resource-trigger-draft-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require_trigger(std::filesystem::create_directory(folder), "Cannot reserve trigger draft test directory");
    auto file = folder / "draft.rtrigger", oversized = folder / "oversized.rtrigger";
    auto owner = folder / "owned.txt";
    struct Cleanup
    {
        std::filesystem::path file, oversized, owner, folder;
        ~Cleanup()
        {
            std::error_code ec;
            std::filesystem::remove(file, ec);
            std::filesystem::remove(oversized, ec);
            std::filesystem::remove(owner, ec);
            std::filesystem::remove(folder, ec);
        }
    } cleanup{file, oversized, owner, folder};
    require_trigger(write_trigger_draft_file(file, valid, error), error.c_str());
    TriggerDraft disk;
    require_trigger(read_trigger_draft_file(file, disk, error) && same_draft(disk, valid),
                    "Saved trigger draft did not read back");
    bad = valid;
    bad.properties["model"] = "*1";
    require_trigger(!write_trigger_draft_file(file, bad, error), "Invalid draft overwrite admitted");
    require_trigger(read_trigger_draft_file(file, disk, error) && same_draft(disk, valid),
                    "Rejected save damaged existing draft");
    auto changed = valid;
    changed.label = "Replacement draft";
    require_trigger(write_trigger_draft_file(file, changed, error) && read_trigger_draft_file(file, disk, error) &&
                        same_draft(disk, changed),
                    "Atomic draft replacement did not preserve data");
    require_trigger(!write_trigger_draft_file(folder / "map.rmap", valid, error) &&
                        !std::filesystem::exists(folder / "map.rmap"),
                    "Trigger save touched map project destination");
    {
        std::ofstream stream(oversized, std::ios::binary);
        auto payload = std::string(65537, ' ');
        stream.write(payload.data(), std::streamsize(payload.size()));
        require_trigger(bool(stream), "Cannot prepare oversized draft fixture");
    }
    disk = before;
    require_trigger(!read_trigger_draft_file(oversized, disk, error) && same_draft(disk, before),
                    "Oversized file read changed draft");
#ifdef _WIN32
    {
        std::ofstream stream(owner, std::ios::binary);
        stream << "owned fixture preserved";
        require_trigger(bool(stream), "Cannot prepare draft path safety fixture");
    }
    const std::filesystem::path invalid_paths[] = {folder / L"owned.txt:payload.rtrigger",
                                                   folder / L"owned.txt:parent" / L"draft.rtrigger",
                                                   folder / L"CON.rtrigger",
                                                   folder / L"con .rtrigger",
                                                   folder / L"PRN.rtrigger",
                                                   folder / L"AUX.rtrigger",
                                                   folder / L"NUL.rtrigger",
                                                   folder / L"CONIN$.rtrigger",
                                                   folder / L"CONOUT$.rtrigger",
                                                   folder / L"COM1.rtrigger",
                                                   folder / L"LPT9.rtrigger",
                                                   folder / L"COM\u00b9.rtrigger",
                                                   folder / L"LPT\u00b2.rtrigger",
                                                   folder / L"COM\u00b3.rtrigger",
                                                   folder / L"trailing.rtrigger ",
                                                   folder / L"trailing.rtrigger.",
                                                   folder / L"parent " / L"draft.rtrigger",
                                                   folder / L"bad?.rtrigger",
                                                   std::filesystem::path(L"\\\\?\\" + file.wstring()),
                                                   std::filesystem::path(L"\\\\.\\" + file.wstring()),
                                                   std::filesystem::path(L"C:drive-relative.rtrigger")};
    for (const auto &rejected : invalid_paths)
    {
        require_trigger(!write_trigger_draft_file(rejected, valid, error) && error.find("Windows") != error.npos,
                        "Windows device/ADS path was not refused before save");
        disk = before;
        require_trigger(!read_trigger_draft_file(rejected, disk, error) && same_draft(disk, before) &&
                            error.find("Windows") != error.npos,
                        "Windows device/ADS path was not refused before load");
    }
    {
        std::ifstream stream(owner, std::ios::binary);
        std::string value{std::istreambuf_iterator<char>(stream), {}};
        require_trigger(value == "owned fixture preserved", "Rejected draft path modified the owned fixture");
    }
    {
        std::ifstream stream(folder / L"owned.txt:payload.rtrigger", std::ios::binary);
        require_trigger(!stream, "Rejected draft save created an NTFS alternate stream");
    }
    require_trigger(std::filesystem::remove(owner), "Cannot remove owned path safety fixture");
#endif
    std::size_t files = 0;
    for (const auto &item : std::filesystem::directory_iterator(folder))
    {
        (void)item;
        ++files;
    }
    require_trigger(files == 2, "Trigger save leaked a staging file");
}
}
