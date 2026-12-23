#pragma once
class IPluginSystem;
class ISquirrelVMBridge;
namespace resource::net::sdk {
bool Install(IPluginSystem&, ISquirrelVMBridge&);
void Remove();
bool Publish(int gameplayVM, const char* name, int integer, float scalar);
}
