// Sees every chat message on the server before the players do.
#include "plugin.hpp"

class CPlayer;

namespace
{
// Return false to block the message.
bool on_chat_message(CPlayer* /*player*/, const char* text, bool team_only)
{
    plugin::log("Chat%s: %s", team_only ? " (team)" : "", text);
    return true;
}
} // namespace

bool chat_load()
{
    plugin::add_callback(plugin::Callback::chat_message, "@NAME@_OnChatMessage", &on_chat_message);
    return true;
}
