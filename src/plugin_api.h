#pragma once

#include <windows.h>
#include <cstdint>

// PluginId001 / PluginCallbacks001, matching the supplied Northstar/Ion plugin ABI.
enum class PluginString : int { Name, LogName, DependencyName };
enum class PluginField : int { Context, Color };

struct PluginNorthstarData {
    HMODULE pluginHandle;
    std::uint64_t size;
};

struct CSquirrelVM;

// These interfaces have no virtual destructor in the launcher ABI.
class IPluginId {
public:
    virtual const char* GetString(PluginString property) = 0;
    virtual std::int64_t GetField(PluginField property) = 0;
};

class IPluginCallbacks {
public:
    virtual void Init(HMODULE launcher, const PluginNorthstarData* data, bool reloaded) = 0;
    virtual void Finalize() = 0;
    virtual bool Unload() = 0;
    virtual void OnSqvmCreated(CSquirrelVM* vm) = 0;
    virtual void OnSqvmDestroying(CSquirrelVM* vm) = 0;
    virtual void OnLibraryLoaded(HMODULE module, const char* name) = 0;
    virtual void RunFrame() = 0;
};
