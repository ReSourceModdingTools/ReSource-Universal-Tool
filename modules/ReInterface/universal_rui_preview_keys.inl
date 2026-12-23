// Key-binding text, `%name%`. The engine builds this table from the player's bindings: a row per
// command on a key, without its leading `+`, and a row per key name. The shown text of each key comes from the
// game's scripts/keys_keyboard.rson, indexed by button code.
struct KeyBindings
{
    struct Row
    {
        std::string text;
        bool hold = false;
    };
    std::map<std::string, Row> rows; // by lower-case command or key name

    // Button codes 0 to the last mouse button. TF|2 has no CREDITSIGN, so its later codes are 1 lower.
    static std::vector<std::string> names(std::size_t count)
    {
        std::vector<std::string> result{""};
        for (char c = '0'; c <= '9'; ++c)
            result.emplace_back(1, c);
        for (char c = 'a'; c <= 'z'; ++c)
            result.emplace_back(1, c);
        for (const char *name :
             {"KP_INS",     "KP_END",      "KP_DOWNARROW", "KP_PGDN",        "KP_LEFTARROW",  "KP_5",
              "KP_RIGHTARROW", "KP_HOME",  "KP_UPARROW",   "KP_PGUP",        "KP_SLASH",      "KP_MULTIPLY",
              "KP_MINUS",   "KP_PLUS",     "KP_ENTER",     "KP_DEL",         "[",             "]",
              "SEMICOLON",  "'",           "`",            ",",              ".",             "/",
              "\\",         "-",           "=",            "ENTER",          "SPACE",         "BACKSPACE",
              "TAB",        "CAPSLOCK",    "NUMLOCK",      "ESCAPE",         "SCROLLLOCK",    "INS",
              "DEL",        "HOME",        "END",          "PGUP",           "PGDN",          "PAUSE",
              "LSHIFT",     "RSHIFT",      "LALT",         "RALT",           "LCTRL",         "RCTRL",
              "LWIN",       "RWIN",        "APP",          "UPARROW",        "LEFTARROW",     "DOWNARROW",
              "RIGHTARROW", "F1",          "F2",           "F3",             "F4",            "F5",
              "F6",         "F7",          "F8",           "F9",             "F10",           "F11",
              "F12",        "CAPSLOCKTOGGLE", "NUMLOCKTOGGLE", "SCROLLLOCKTOGGLE", "CREDITSIGN", "MOUSE1",
              "MOUSE2",     "MOUSE3",      "MOUSE4",       "MOUSE5",         "MWHEELUP",      "MWHEELDOWN"})
            result.emplace_back(name);
        if (count + 1 == result.size())
            result.erase(std::find(result.begin(), result.end(), "CREDITSIGN"));
        return result.size() == count ? result : std::vector<std::string>{};
    }

    // An icon stays as it is. Everything else is the key's name inside the game's key border.
    static std::string shown(const std::string &text, const std::string &name)
    {
        if (text.find("%$") != std::string::npos)
            return text;
        // S3 names a small key widget its scripts create while the game runs; the border holds the key's name.
        const bool widget = text.find("%@") != std::string::npos;
        auto label = widget ? name : text;
        if (widget)
            std::transform(label.begin(), label.end(), label.begin(),
                           [](unsigned char c) { return char(std::toupper(c)); });
        return "%<%%$rui/borders/key_border%" + label + "%>%";
    }

    // Where each game saves the player's bindings.
    static fs::path settings(bool titanfall)
    {
        PWSTR folder = nullptr;
        const auto found = SHGetKnownFolderPath(titanfall ? FOLDERID_Documents : FOLDERID_SavedGames, 0, nullptr, &folder);
        const fs::path root = SUCCEEDED(found) ? fs::path(folder) : fs::path{};
        CoTaskMemFree(folder);
        return root.empty() ? root
                            : root / "Respawn" / (titanfall ? "Titanfall2" : "Apex") / "local" / "settings.cfg";
    }

    static KeyBindings load(bool titanfall, const std::vector<std::string> &texts)
    {
        KeyBindings result;
        const auto keys = names(texts.size());
        std::map<std::string, unsigned> codes;
        for (unsigned code = 1; code < keys.size(); ++code)
        {
            codes.emplace(lower(keys[code]), code);
            result.rows.emplace(lower(keys[code]), Row{shown(texts[code], keys[code])});
        }
        // Rows come in button order, a key's press command before its hold command.
        std::map<std::pair<unsigned, bool>, std::string> commands;
        auto file = settings(titanfall);
        std::error_code error;
        if (!titanfall && !fs::is_regular_file(file, error))
            file = rsr::map::environment_game_folder() / "cfg" / "config_default_pc.cfg"; // the game's own defaults
        std::ifstream input(file);
        for (std::string line; std::getline(input, line);)
        {
            std::istringstream words(line);
            std::string verb, key, command;
            if (!(words >> verb >> std::quoted(key) >> std::quoted(command)) || !lower(verb).starts_with("bind"))
                continue;
            if (const auto code = codes.find(lower(key)); code != codes.end())
                commands[{code->second, lower(verb).starts_with("bind_held")}] = command;
        }
        for (const auto &[button, command] : commands)
            for (std::size_t at = 0; at < command.size();)
            {
                while (at < command.size() && (command[at] == ';' || (unsigned char)command[at] <= ' '))
                    ++at;
                if (at < command.size() && command[at] == '+')
                    ++at;
                const auto end = std::min(command.find(';', at), command.size());
                if (end > at)
                    result.rows.emplace(lower(command.substr(at, end - at)),
                                        Row{shown(texts[button.first], keys[button.first]), button.second});
                at = end;
            }
        return result;
    }
};
