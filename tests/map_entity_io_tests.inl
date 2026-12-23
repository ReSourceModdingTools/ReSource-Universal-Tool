// Included in the existing audio partition test target.
static void test_entity_io_partitions()
{
    auto require = [](bool ok, const std::string &why) {
        if (!ok)
            throw std::runtime_error(why);
    };
    Editor editor;
    std::string value, error;
    const auto relay = editor.add_point_entity("logic_relay", {});
    const auto first = editor.document().entities.back().properties.size();
    entity_io::Connection action{"OnUser1", "receiver", "Enable", "", "0.25", "1"};
    require(entity_io::encode(action, value, error) && value == "receiver,Enable,,0.25,1", "Comma output");
    const auto original = value;
    require(editor.edit_output(relay, std::string::npos, action.output, value), "First output");
    action.parameter = "a,b";
    require(entity_io::encode(action, value, error), error);
    require(value == "receiver\x1b"
                     "Enable\x1b"
                     "a,b\x1b"
                     "0.25\x1b"
                     "1",
            "ESC output");
    entity_io::Connection decoded;
    require(entity_io::decode(action.output, value, decoded) && decoded.parameter == "a,b", "Parameter split");
    require(editor.edit_output(relay, std::string::npos, action.output, value), "Second output");
    require(editor.edit_output(relay, first + 1, action.output, original), "Update occurrence");
    require(editor.undo() && editor.edit_output(relay, first, {}, {}), "Remove occurrence");
    require(editor.document().entities.back().property(action.output) == value, "Wrong occurrence removed");
    require(editor.undo(), "Restore occurrence");
    require(!editor.edit_output(relay, first, action.output, "receiver,callSCRIPTfunction,,0,1"),
            "Unsupported S3 input");
    require(!editor.edit_output(relay, 0, {}, {}), "Removed classname");
    for (const auto name : {"script_mover", "point_template", "filter_test", "ambient_generic", "info_player_start",
                            "info_particle_system"})
        require(editor.add_point_entity(name, {}) != 0, "Partition fixture");
    Document roundtrip;
    std::string text;
    require(serialize(editor.document(), text, error) && parse(text, roundtrip, error), error);
    require(roundtrip.entities[1].properties == editor.document().entities[1].properties, "Output order changed");
    bsp::Container image;
    std::vector<bsp::EntitySidecar> files;
    require(bsp::emit_entities(roundtrip, image, files, error), error);
    // The loader checks 0x3130, the embedded-lump marker and the
    // ENTITIES%d num_models=%d header. It opens %s_%s.ent.
    // Installed platform/maps/mp_rr_bigballs_script.ent uses version 02.
    const auto &names = image.lumps[0x18].bytes;
    require(std::string(names.begin(), names.end()) == std::string("01* fx script snd spawn") + '\0', "Partition lump");
    require(files.size() == 4, "Expected 4 entity partitions");
    for (const auto &file : files)
    {
        const std::string body(file.bytes.begin(), file.bytes.end());
        require(body.starts_with("ENTITIES02 num_models=1\n") && body.back() == '\0', "S3 framing");
        if (file.suffix == "_script.ent")
        {
            for (const auto name : {"logic_relay", "script_mover", "point_template", "filter_test"})
                require(body.find(name) != body.npos, "Script partition class missing");
            require(body.find("\"OnUser1\" \"" + original + "\"\n\"OnUser1\" \"" + value + "\"\n") != body.npos,
                    "Repeated outputs changed during emission");
        }
        else if (file.suffix == "_fx.ent")
            require(body.find("info_particle_system") != body.npos, "FX routing");
        else if (file.suffix == "_snd.ent")
            require(body.find("ambient_generic") != body.npos, "Sound routing");
        else
            require(file.suffix == "_spawn.ent" && body.find("info_player_start") != body.npos, "Spawn routing");
    }
    Editor routed;
    const auto spawn = routed.add_point_entity("info_player_start", {});
    require(routed.set_entity_property(spawn, "_resource_import_partition", "spawn"), "Import origin");
    require(routed.set_entity_property(spawn, "_resource_entity_partition", "script"), "Script override");
    const auto ui = routed.add_point_entity("game_ui", {});
    for (int i = 0; i < 2; ++i)
        require(routed.edit_output(ui, std::string::npos, "PlayerOn", original), "Non-prefix output");
    require(serialize(routed.document(), text, error) && parse(text, roundtrip, error), error);
    require(roundtrip.entities.back().properties == routed.document().entities.back().properties, "PlayerOn order");
    require(bsp::emit_entities(roundtrip, image, files, error), error);
    require(files.size() == 1 && files.front().suffix == "_script.ent", "Explicit script sidecar");
    const std::string script(files.front().bytes.begin(), files.front().bytes.end());
    require(script.find("info_player_start") != script.npos && script.find("_resource_") == script.npos,
            "Incorrect script body");
    require(routed.set_entity_property(spawn, "_resource_entity_partition", ""), "Clear override");
    require(bsp::emit_entities(routed.document(), image, files, error), error);
    require(files.size() == 1 && files.front().suffix == "_spawn.ent", "Restore imported partition");
    require(routed.set_entity_property(spawn, "_resource_entity_partition", "invalid"), "Bad choice fixture");
    require(!bsp::emit_entities(routed.document(), image, files, error), "Undeclared route accepted");
    roundtrip.entities.front().set_property("_resource_entity_partition_order", "01* spawn script");
    roundtrip.entities.back().set_property("_resource_entity_partition", "spawn");
    require(bsp::emit_entities(roundtrip, image, files, error), error);
    require(files.size() == 2 && files[0].suffix == "_spawn.ent" && files[1].suffix == "_script.ent",
            "Imported descriptor order");
    const auto &order = image.lumps[0x18].bytes;
    require(std::string(order.begin(), order.end()) == std::string("01* spawn script") + '\0',
            "Declared order differs from sidecar order");
    // 1 reader for a whole .ent file and 1 writer for the header line of a new one, shared by every stage that edits
    // a file. The reader takes every header the game reads, with or without a model count.
    for (const auto &file : files)
    {
        const auto whole = bsp::read_entity_partition_file(file.bytes);
        require(whole && whole->line == bsp::entity_partition_header_line(1) && whole->header.num_models == 1 &&
                    whole->line.size() + whole->body.size() + 1 == file.bytes.size(),
                "Emitted entity file is not read back by the shared reader");
    }
    using namespace std::string_view_literals;
    const auto ent_file = [](std::string_view bytes) {
        return bsp::read_entity_partition_file(
            std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
    };
    const auto version_1 = ent_file("ENTITIES01\r\n{\n}\n\0"sv);
    require(version_1 && !version_1->header.num_models && version_1->line == "ENTITIES01\r\n" &&
                version_1->body == "{\n}\n" && ent_file("ENTITIES03 num_models=0\n\0"sv) &&
                !ent_file("ENTITIES02 num_models=1\n{\n}\n"sv) && !ent_file("ENTITIES02 num_models=1\n"sv) &&
                !ent_file("ENTITIES02\n\0"sv),
            "Entity file reader differs from the game's header and NUL rule");
    // More entity text blocks than the game holds: readers and writers name it in the same words.
    const auto held = entity_io::engine_text_blocks;
    require(!entity_io::text_block_problem(held - 1, true) && !entity_io::text_block_problem(held, false) &&
                entity_io::text_block_problem(held, true) && entity_io::text_block_problem(held + 1, false),
            "Entity text block count rule");
    std::string many = "01*";
    for (std::size_t i = 0; i < held; ++i)
        many += " p" + std::to_string(i);
    std::vector<std::string> problems;
    require(entity_io::descriptor_names(many, true, &problems).size() == held && problems.size() == 1 &&
                problems.front() == *entity_io::text_block_problem(held, true) &&
                *entity_io::text_block_warning(held, true) == "Entity partition list: " + problems.front() + ".",
            "Reader and writer report too many entity text blocks differently");
}
