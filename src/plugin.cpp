#include "plugin_api.h"
#include "MinHook.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Titanfall 2 v2.0.11.0 engine.dll.
//
// The engine loads settings.cfg (FCVAR_ARCHIVE) and profile.cfg
// (FCVAR_ARCHIVE_PLAYERPROFILE) with one function, FUN_180154430:
//
//   - path is built by FUN_180152520(path, 0x400, kind) (0=settings.cfg,
//     1=profile.cfg, 2=videoconfig.txt, ...)
//   - the file size must be < 0x3fff and the text is read into a 0x4000-byte
//     stack buffer
//   - FUN_180121080(text, 1) executes the config commands
//
// A config file of 16383 bytes or more is silently ignored, so every archived
// convar keeps its default and is written back as default on the next save.
// We replace the load function with one that reads the file into a heap buffer
// (default cap 128 MiB, configurable by paws_playerprofile_max_mb) and passes it
// to the engine's own config executor. The save path already uses a growing
// CUtlBuffer and is not limited.
//
// Additionally, for Ion/Northstar profiles we hook FUN_180152520 (kind 1 path
// builder) so both load and save of ARCHIVE_PLAYERPROFILE use
// profile.<profile-name>.cfg (lowercase) in the same profile directory instead
// of profile.cfg. The profile name comes from -profile= on the command line
// (default R2Northstar). profile.cfg is neither read nor written, so each
// profile bootstraps its own config independently.
namespace {

constexpr std::uintptr_t kLoadConfigRva = 0x154430;
constexpr std::uintptr_t kPathRva = 0x152520;
constexpr std::uintptr_t kExecConfigRva = 0x121080;

constexpr unsigned char kLoadConfigSignature[]{
    0xB8, 0x38, 0x44, 0x00, 0x00, 0xE8, 0xA6, 0x54,
    0x3C, 0x00, 0x48, 0x2B, 0xE0, 0x44, 0x8B, 0xC1,
};
constexpr unsigned char kPathSignature[]{
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
    0x24, 0x10, 0x57, 0x48, 0x81, 0xEC, 0x30, 0x02,
};
constexpr unsigned char kExecConfigSignature[]{
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
};

constexpr int kDefaultMegabytes = 128;
constexpr int kMaxMegabytesLimit = 4096;

using LoadConfigFn = void(__fastcall*)(int kind);
using PathFn = bool(__fastcall*)(char* out, int outSize, int kind);
using ExecConfigFn = void(__fastcall*)(const char* text, char run);
using FindVarFn = void*(__fastcall*)(void* registry, const char* name);

struct CommandBase {
    void* vtable;
    void* next;
    bool registered;
    char padding[7];
    const char* name;
    const char* help;
    int flags;
    int padding2;
    void* bases;
    void* accessor;
};
static_assert(sizeof(CommandBase) == 0x40);
struct NumericConVar {
    CommandBase base;
    const char* defaultValue;
    const char* stringValue;
    std::int64_t stringLength;
    float number;
    int integer;
};
static_assert(offsetof(NumericConVar, integer) == 0x5c);

std::atomic_bool installed{false};
std::atomic_bool attempted{false};
LoadConfigFn originalLoad = nullptr;
PathFn originalPath = nullptr;
ExecConfigFn execFn = nullptr;
void* registry = nullptr;
FindVarFn findVar = nullptr;
void* launcherLog = nullptr;
std::string profileName;
std::string profileConfigFilename;

void WriteLogLine(const char* line)
{
    static FILE* file = std::fopen("paws_playerprofile.log", "a");
    if (file) {
        std::fputs(line, file);
        std::fputc('\n', file);
        std::fflush(file);
    }
}

void Log(const char* fmt, ...)
{
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char line[1100];
    std::snprintf(line, sizeof(line), "paws.playerprofile: %s", text);
    WriteLogLine(line);
    if (launcherLog) {
        using LauncherLog = void (*)(void*, std::int64_t, int, char*);
        auto** table = *static_cast<void***>(launcherLog);
        reinterpret_cast<LauncherLog>(table[0])(launcherLog, 0, 0, line);
    }
}

void* GetInterface(HMODULE module, const char* name)
{
    using Factory = void* (*)(const char*, int*);
    auto proc = module ? GetProcAddress(module, "CreateInterface") : nullptr;
    return proc ? reinterpret_cast<Factory>(reinterpret_cast<void*>(proc))(name, nullptr) : nullptr;
}

void ResolveRegistry()
{
    if (registry && findVar)
        return;
    HMODULE vstdlib = GetModuleHandleW(L"vstdlib.dll");
    if (!vstdlib)
        return;
    void* candidate = GetInterface(vstdlib, "VEngineCvar007");
    if (!candidate)
        return;
    auto** table = *static_cast<void***>(candidate);
    if (!table)
        return;
    registry = candidate;
    findVar = reinterpret_cast<FindVarFn>(table[16]);
}

int GetIntConvar(const char* name, int fallback)
{
    if (!findVar)
        ResolveRegistry();
    if (!findVar)
        return fallback;
    auto* var = static_cast<NumericConVar*>(findVar(registry, name));
    return var ? var->integer : fallback;
}

bool LoggingEnabled()
{
    return GetIntConvar("paws_playerprofile_log", 1) != 0;
}

std::size_t MaxBytes()
{
    int megabytes = GetIntConvar("paws_playerprofile_max_mb", kDefaultMegabytes);
    if (megabytes < 1)
        megabytes = kDefaultMegabytes;
    if (megabytes > kMaxMegabytesLimit)
        megabytes = kMaxMegabytesLimit;
    return static_cast<std::size_t>(megabytes) * 1024ull * 1024ull;
}

std::string GetProfileName()
{
    const char* cmd = GetCommandLineA();
    if (cmd) {
        const char* arg = std::strstr(cmd, "-profile=");
        if (arg) {
            const char* value = arg + 9;
            std::string raw;
            if (*value == '"') {
                ++value;
                const char* end = std::strchr(value, '"');
                raw.assign(value, end ? static_cast<std::size_t>(end - value) : std::strlen(value));
            } else {
                const char* end = value;
                while (*end && !std::isspace(static_cast<unsigned char>(*end)))
                    ++end;
                raw.assign(value, static_cast<std::size_t>(end - value));
            }
            if (!raw.empty())
                return raw;
        }
    }
    return "R2Northstar";
}

std::string MakeProfileConfigFilename(const std::string& rawProfile)
{
    std::string name = rawProfile;
    // Northstar allows an absolute profile directory; use its final component.
    while (!name.empty() && (name.back() == '/' || name.back() == '\\'))
        name.pop_back();
    const std::size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    if (name.empty())
        name = "R2Northstar";

    // Northstar profiles are case-insensitive (they live on a case-insensitive
    // filesystem on Windows/Wine), so normalize the config filename to lowercase.
    for (char& c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '<' || c == '>' || c == ':' || c == '"'
            || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
            c = '_';
        else
            c = static_cast<char>(std::tolower(u));
    }
    // Windows filenames cannot end in a dot or space.
    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
    if (name.empty())
        name = "R2Northstar";
    // "profile." + name + ".cfg" must fit a Windows filename component.
    constexpr std::size_t kMaxName = 243;
    if (name.size() > kMaxName)
        name.resize(kMaxName);
    return "profile." + name + ".cfg";
}

void ResolveProfileName()
{
    profileName = GetProfileName();
    profileConfigFilename = MakeProfileConfigFilename(profileName);
}

void RewriteProfilePath(char* path, int outSize)
{
    if (profileConfigFilename.empty() || outSize <= 1)
        return;
    char* filename = path;
    for (char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\')
            filename = p + 1;
    }
    if (std::strcmp(filename, "profile.cfg") != 0)
        return;
    const std::size_t dirLen = static_cast<std::size_t>(filename - path);
    if (dirLen + profileConfigFilename.size() + 1 > static_cast<std::size_t>(outSize))
        return;
    std::memcpy(filename, profileConfigFilename.c_str(), profileConfigFilename.size() + 1);
}

bool __fastcall DetourPath(char* out, int outSize, int kind)
{
    if (!originalPath)
        return false;
    const bool ok = originalPath(out, outSize, kind);
    if (ok && kind == 1)
        RewriteProfilePath(out, outSize);
    return ok;
}

bool ReadWholeFile(const char* path, std::vector<char>& text, std::size_t cap, bool& truncated)
{
    truncated = false;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        CloseHandle(file);
        return false;
    }
    std::uint64_t fileSize = static_cast<std::uint64_t>(size.QuadPart);
    std::uint64_t wanted = fileSize;
    if (wanted > cap) {
        wanted = cap;
        truncated = true;
    }

    text.assign(static_cast<std::size_t>(wanted) + 1, '\0');
    std::size_t total = 0;
    while (total < wanted) {
        DWORD chunk = static_cast<DWORD>(std::min<std::uint64_t>(wanted - total, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(file, text.data() + total, chunk, &got, nullptr) || got == 0)
            break;
        total += got;
    }
    CloseHandle(file);

    if (total != wanted) {
        Log("read short: %s (%zu of %llu bytes)", path, total, static_cast<unsigned long long>(wanted));
        return false;
    }

    if (truncated && total > 0) {
        // Do not leave half a command line at the cap.
        std::size_t cut = total;
        while (cut > 0 && text[cut - 1] != '\n' && text[cut - 1] != '\r')
            --cut;
        if (cut > 0)
            total = cut;
    }

    text.resize(total + 1);
    text[total] = '\0';
    return true;
}

void __fastcall DetourLoadConfig(int kind)
{
    try {
        if (kind != 0 && kind != 1) {
            if (originalLoad)
                originalLoad(kind);
            return;
        }
        if (!originalPath || !execFn) {
            if (originalLoad)
                originalLoad(kind);
            return;
        }

        char path[0x400];
        if (!originalPath(path, static_cast<int>(sizeof(path)), kind))
            return;
        if (kind == 1)
            RewriteProfilePath(path, static_cast<int>(sizeof(path)));

        const std::size_t cap = MaxBytes();
        std::vector<char> text;
        bool truncated = false;
        if (!ReadWholeFile(path, text, cap, truncated)) {
            if (LoggingEnabled())
                Log("kind=%d %s: missing or unreadable", kind, path);
            return;
        }

        const std::size_t bytes = text.size() > 0 ? text.size() - 1 : 0;
        if (LoggingEnabled()) {
            Log("kind=%d %s: loaded %zu bytes%s", kind, path, bytes,
                truncated ? " (truncated at cap)" : "");
        }
        execFn(text.data(), 1);
    } catch (...) {
        // Never unwind C++ exceptions into the engine.
        Log("exception while loading config kind=%d", kind);
        if (kind != 0 && kind != 1 && originalLoad)
            originalLoad(kind);
    }
}

bool CheckSignature(const char* base, std::uintptr_t rva, const unsigned char* signature, std::size_t size)
{
    return std::memcmp(base + rva, signature, size) == 0;
}

bool InstallHook(HMODULE engine)
{
    if (installed.load())
        return true;
    if (!engine)
        return false;
    if (attempted.exchange(true))
        return installed.load();

    const char* base = reinterpret_cast<const char*>(engine);
    if (!CheckSignature(base, kLoadConfigRva, kLoadConfigSignature, sizeof(kLoadConfigSignature))
        || !CheckSignature(base, kPathRva, kPathSignature, sizeof(kPathSignature))
        || !CheckSignature(base, kExecConfigRva, kExecConfigSignature, sizeof(kExecConfigSignature))) {
        Log("unsupported engine.dll build; archived config size limit not patched");
        return false;
    }

    execFn = reinterpret_cast<ExecConfigFn>(const_cast<char*>(base) + kExecConfigRva);
    ResolveRegistry();
    ResolveProfileName();

    if (MH_Initialize() != MH_OK) {
        Log("MinHook initialization failed");
        return false;
    }
    void* pathTarget = const_cast<char*>(base) + kPathRva;
    void* loadTarget = const_cast<char*>(base) + kLoadConfigRva;
    if (MH_CreateHook(pathTarget, reinterpret_cast<void*>(&DetourPath),
                      reinterpret_cast<void**>(&originalPath)) != MH_OK) {
        Log("MinHook CreateHook(path) failed");
        return false;
    }
    if (MH_CreateHook(loadTarget, reinterpret_cast<void*>(&DetourLoadConfig),
                      reinterpret_cast<void**>(&originalLoad)) != MH_OK) {
        MH_RemoveHook(pathTarget);
        Log("MinHook CreateHook(load) failed");
        return false;
    }
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_DisableHook(MH_ALL_HOOKS);
        MH_RemoveHook(pathTarget);
        MH_RemoveHook(loadTarget);
        Log("MinHook EnableHook failed");
        return false;
    }
    installed.store(true);
    Log("archived config loader hooked (engine.dll+0x%llx), profile '%s' -> %s",
        static_cast<unsigned long long>(kLoadConfigRva),
        profileName.c_str(), profileConfigFilename.c_str());
    return true;
}

void TryInstall()
{
    HMODULE engine = GetModuleHandleW(L"engine.dll");
    if (engine)
        InstallHook(engine);
}

class Identity final : public IPluginId {
    const char* GetString(PluginString property) override
    {
        if (property == PluginString::DependencyName)
            return "PAWS_PLAYERPROFILE";
        return "paws.playerprofile";
    }

    std::int64_t GetField(PluginField property) override
    {
        return property == PluginField::Context ? 2 : 0; // CLIENT
    }
};

class Callbacks final : public IPluginCallbacks {
    void Init(HMODULE launcher, const PluginNorthstarData*, bool) override
    {
        launcherLog = GetInterface(launcher, "NSSys001");
        TryInstall();
    }

    void Finalize() override { TryInstall(); }

    bool Unload() override { return true; }

    void OnSqvmCreated(CSquirrelVM*) override {}
    void OnSqvmDestroying(CSquirrelVM*) override {}

    void OnLibraryLoaded(HMODULE module, const char* name) override
    {
        if (module && name && _stricmp(name, "engine.dll") == 0)
            InstallHook(module);
    }

    void RunFrame() override { TryInstall(); }
};
} // namespace

extern "C" __declspec(dllexport) void* CreateInterface(const char* name, int* status)
{
    static Identity identity;
    static Callbacks callbacks;
    void* result = nullptr;
    if (name && std::strcmp(name, "PluginId001") == 0)
        result = &identity;
    if (name && std::strcmp(name, "PluginCallbacks001") == 0)
        result = &callbacks;
    if (status)
        *status = result ? 0 : 1;
    return result;
}
