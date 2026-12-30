// Sees every player who connects to the server.
#include "plugin.hpp"

class CServer;
class CClient;
struct user_creds_s;

namespace
{
// Return false to disconnect the player.
bool on_connect_client(CServer* /*server*/, CClient* /*client*/, user_creds_s* /*credentials*/)
{
    plugin::log("A player connects");
    return true;
}
} // namespace

bool connect_load()
{
    plugin::add_callback(plugin::Callback::connect_client, "@NAME@_OnConnectClient", &on_connect_client);
    return true;
}
