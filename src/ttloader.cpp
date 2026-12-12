// MXB TrackTalk loader: plugins\mxb_tracktalk.dlo - what the game loads (MX Bikes plugin interface 9). Small and stable on purpose,
// like MXB-UI's loader ("make TrackTalk hot-swappable" - the game loads plugins only when it starts):
//  * the voice chat itself is the core, plugins\mxb_tracktalk_data\tracktalk_core.dll (voice/src/tracktalk.cpp). The loader runs a
//    private copy of it (%LOCALAPPDATA%\MXBTrackTalk\core\), so an update can replace the file while the game runs.
//  * WHEN: never during an event / race - only in the menus (no event loaded), or at once when the player
//    installed the update himself (MXB-UI's update button calls TrackTalk_Reload). A new core that arrives during a race waits.
//  * a new core file (an MXB-UI update, a development build) is picked up while the game runs: the old core stops completely
//    (sound engine, window, network watch, MXB-UI registration) but stays loaded - nothing can jump into freed code - and the new
//    one starts with what it must know at once: the event, the race and its riders (kept here).
//  * the game never waits for a swap: while it runs, the game's calls skip the core (Draw draws nothing for that moment).
//  * a new core that does not start: the old one runs again.
// The game's sprites / fonts are named once (DrawInit) - a core with other textures still needs a game restart.
#include <windows.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstdarg>

#define TTL_VERSION 2   // the loader's own version (a change of it needs a game restart; the core does not)

static HMODULE g_self = nullptr;
static std::wstring g_pluginDir, g_coreFile, g_copyDir, g_localDir;
static std::string g_savePath;
static std::mutex g_logMx;
static void LogL(const char* fmt, ...) {
    char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    std::lock_guard<std::mutex> g(g_logMx);
    if (g_localDir.empty()) return;
    FILE* f = _wfopen((g_localDir + L"tracktalk.log").c_str(), L"a"); if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d loader: %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, b);
    fclose(f);
}

// ---------------------------------------------------------------- the core's functions
typedef int  (*FnStartup)(char*);
typedef void (*FnVoid)();
typedef void (*FnData)(void*, int);
typedef void (*FnTelemetry)(void*, int, float, float);
typedef int  (*FnDrawInit)(int*, char**, int*, char**);
typedef void (*FnDraw)(int, int*, void**, int*, void**);
typedef void (*FnTrackPos)(int, void*, int);
typedef int  (*FnState)(char*, int);
typedef void (*FnInit)(const wchar_t*);
struct Core {
    HMODULE mod = nullptr;
    FnInit init = nullptr; FnStartup startup = nullptr; FnVoid shutdown = nullptr;
    FnData eventInit = nullptr; FnVoid eventDeinit = nullptr; FnTelemetry telemetry = nullptr; FnVoid runStop = nullptr;
    FnDrawInit drawInit = nullptr; FnDraw draw = nullptr;
    FnData raceEvent = nullptr; FnVoid raceDeinit = nullptr; FnData addEntry = nullptr; FnData removeEntry = nullptr; FnTrackPos trackPos = nullptr;
    FnState state = nullptr;
};
static Core g_core;                        // the running core (g_coreLk)
static SRWLOCK g_coreLk = SRWLOCK_INIT;    // shared: a call into the core; exclusive: a swap
static std::atomic<bool> g_started{false}, g_quit{false};
static std::atomic<bool> g_force{false};      // the player installed an update (TrackTalk_Reload): swap even in an event
static std::atomic<bool> g_eventNow{false};   // an event is loaded (EventInit .. EventDeinit): no automatic swap
static HANDLE g_watch = nullptr;

// what a newly started core must know at once (g_stateMx)
static std::mutex g_stateMx;
static std::vector<char> g_event; static bool g_haveEvent = false;
static std::vector<char> g_race; static bool g_inRace = false;
static std::map<int, std::vector<char>> g_entries;

template <class F> static bool Resolve(HMODULE m, const char* n, F& f) { f = (F)(void*)GetProcAddress(m, n); return f != nullptr; }
static bool Load(const std::wstring& file, Core& c) {
    // a private copy: the file in the plugins folder stays free for the next update
    static int n = 0;
    wchar_t name[64]; swprintf(name, 64, L"tracktalk_core-%lu-%d.dll", GetCurrentProcessId(), ++n);
    const std::wstring copy = g_copyDir + name;
    if (!CopyFileW(file.c_str(), copy.c_str(), FALSE)) { LogL("core: could not copy %ls (%lu)", file.c_str(), GetLastError()); return false; }
    HMODULE m = LoadLibraryW(copy.c_str());
    if (!m) { LogL("core: could not load (%lu)", GetLastError()); DeleteFileW(copy.c_str()); return false; }
    Core k; k.mod = m;
    bool ok = Resolve(m, "TTCore_Init", k.init) && Resolve(m, "Startup", k.startup) && Resolve(m, "Shutdown", k.shutdown) &&
              Resolve(m, "EventInit", k.eventInit) && Resolve(m, "EventDeinit", k.eventDeinit) && Resolve(m, "RunTelemetry", k.telemetry) &&
              Resolve(m, "RunStop", k.runStop) && Resolve(m, "DrawInit", k.drawInit) && Resolve(m, "Draw", k.draw) &&
              Resolve(m, "RaceEvent", k.raceEvent) && Resolve(m, "RaceDeinit", k.raceDeinit) && Resolve(m, "RaceAddEntry", k.addEntry) &&
              Resolve(m, "RaceRemoveEntry", k.removeEntry) && Resolve(m, "RaceTrackPosition", k.trackPos) && Resolve(m, "TrackTalk_State", k.state);
    if (!ok) { LogL("core: not a TrackTalk core (functions missing)"); FreeLibrary(m); DeleteFileW(copy.c_str()); return false; }
    c = k;
    return true;
}
static void Start(Core& c) {   // (exclusive): start a core and tell it what it must know
    c.init(g_pluginDir.c_str());
    std::vector<char> sp(g_savePath.begin(), g_savePath.end()); sp.push_back(0);
    c.startup(sp.data());
    std::lock_guard<std::mutex> g(g_stateMx);
    if (g_haveEvent) c.eventInit(g_event.data(), (int)g_event.size());
    if (g_inRace) {
        c.raceEvent(g_race.empty() ? nullptr : g_race.data(), (int)g_race.size());
        for (auto& e : g_entries) c.addEntry(e.second.data(), (int)e.second.size());
    }
}
// the core file's identity (size + time): a new one is taken when it has stayed the same for one more look (fully written)
static bool FileId(ULONGLONG& id) {
    WIN32_FILE_ATTRIBUTE_DATA a; if (!GetFileAttributesExW(g_coreFile.c_str(), GetFileExInfoStandard, &a)) return false;
    id = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) ^ ((ULONGLONG)a.nFileSizeHigh << 32 | a.nFileSizeLow) * 0x9E3779B97F4A7C15ull;
    return true;
}
static ULONGLONG g_runningId = 0;
static void Swap() {
    Core next;
    if (!Load(g_coreFile, next)) return;
    AcquireSRWLockExclusive(&g_coreLk);
    Core old = g_core;
    if (old.mod) old.shutdown();   // (it stays loaded: late callbacks of its threads / WebView never jump into freed code)
    g_core = next; Start(g_core);
    ReleaseSRWLockExclusive(&g_coreLk);
    LogL("core replaced while the game runs");
}
static DWORD WINAPI Watch(void*) {
    ULONGLONG seen = 0; int same = 0;
    while (!g_quit) {
        for (int i = 0; i < 20 && !g_quit; i++) Sleep(100);   // (every 2 s)
        ULONGLONG id = 0; if (!FileId(id)) { same = 0; continue; }
        if (id == g_runningId) { same = 0; continue; }
        if (id != seen) { seen = id; same = 0; continue; }
        if (++same < 1) continue;
        if (g_eventNow && !g_force) { if (same == 1) LogL("a new core file - waits until the event is left"); continue; }
        const bool forced = g_force.exchange(false);
        g_runningId = id;
        LogL("a new core file - swapping%s", forced ? " (update installed by the player)" : "");
        Swap();
    }
    return 0;
}
static void CleanCopies() {   // the copies of earlier game runs (the running ones cannot be deleted - they are skipped)
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((g_copyDir + L"tracktalk_core-*.dll").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return;
    do { DeleteFileW((g_copyDir + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// a call into the core from the game: never waits for a swap (it is skipped meanwhile)
struct Use {
    bool ok;
    Use() : ok(TryAcquireSRWLockShared(&g_coreLk) != 0) { if (ok && !g_core.mod) { ReleaseSRWLockShared(&g_coreLk); ok = false; } }
    ~Use() { if (ok) ReleaseSRWLockShared(&g_coreLk); }
};

// ---------------------------------------------------------------- the game's plugin interface
extern "C" {
__declspec(dllexport) const char* GetModID() { return "mxbikes"; }
__declspec(dllexport) int GetModDataVersion() { return 8; }
__declspec(dllexport) int GetInterfaceVersion() { return 9; }
__declspec(dllexport) int Startup(char* savePath) {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(g_self, p, MAX_PATH);
    g_pluginDir = p; g_pluginDir = g_pluginDir.substr(0, g_pluginDir.find_last_of(L"\\/") + 1);
    PWSTR la = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &la))) { g_localDir = std::wstring(la) + L"\\MXBTrackTalk\\"; CoTaskMemFree(la); }
    CreateDirectoryW(g_localDir.c_str(), nullptr);
    g_copyDir = g_localDir + L"core\\"; CreateDirectoryW(g_copyDir.c_str(), nullptr); CleanCopies();
    g_savePath = savePath ? savePath : "";
    g_coreFile = g_pluginDir + L"mxb_tracktalk_data\\tracktalk_core.dll";
    LogL("version %d, core %ls", TTL_VERSION, g_coreFile.c_str());
    FileId(g_runningId);
    Core c;
    if (Load(g_coreFile, c)) { AcquireSRWLockExclusive(&g_coreLk); g_core = c; Start(g_core); ReleaseSRWLockExclusive(&g_coreLk); }
    else LogL("no core - TrackTalk is off until one is installed");
    g_quit = false; g_started = true;
    g_watch = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr);
    return 0;
}
__declspec(dllexport) void Shutdown() {
    g_quit = true;
    if (g_watch) { WaitForSingleObject(g_watch, 5000); CloseHandle(g_watch); g_watch = nullptr; }
    AcquireSRWLockExclusive(&g_coreLk);
    if (g_core.mod) g_core.shutdown();
    ReleaseSRWLockExclusive(&g_coreLk);
    LogL("stopped");
}
__declspec(dllexport) void EventInit(void* data, int size) {
    { std::lock_guard<std::mutex> g(g_stateMx); g_haveEvent = data && size > 0; g_event.assign((const char*)data, (const char*)data + (g_haveEvent ? size : 0)); }
    g_eventNow = true;
    Use u; if (u.ok) g_core.eventInit(data, size);
}
__declspec(dllexport) void EventDeinit() {
    { std::lock_guard<std::mutex> g(g_stateMx); g_haveEvent = false; g_event.clear(); }
    g_eventNow = false;
    Use u; if (u.ok) g_core.eventDeinit();
}
__declspec(dllexport) void RunTelemetry(void* data, int size, float a, float b) { Use u; if (u.ok) g_core.telemetry(data, size, a, b); }
__declspec(dllexport) void RunStop() { Use u; if (u.ok) g_core.runStop(); }
__declspec(dllexport) int DrawInit(int* numSprites, char** spriteNames, int* numFonts, char** fontNames) {
    Use u; if (u.ok) return g_core.drawInit(numSprites, spriteNames, numFonts, fontNames);
    *numSprites = 0; *numFonts = 0; return 0;
}
__declspec(dllexport) void Draw(int state, int* numQuads, void** quads, int* numStrings, void** strings) {
    Use u; if (u.ok) { g_core.draw(state, numQuads, quads, numStrings, strings); return; }
    *numQuads = 0; *quads = nullptr; *numStrings = 0; *strings = nullptr;
}
__declspec(dllexport) void RaceEvent(void* data, int size) {
    { std::lock_guard<std::mutex> g(g_stateMx); g_inRace = true; g_race.assign((const char*)data, (const char*)data + (data && size > 0 ? size : 0)); g_entries.clear(); }
    Use u; if (u.ok) g_core.raceEvent(data, size);
}
__declspec(dllexport) void RaceDeinit() {
    { std::lock_guard<std::mutex> g(g_stateMx); g_inRace = false; g_race.clear(); g_entries.clear(); }
    Use u; if (u.ok) g_core.raceDeinit();
}
__declspec(dllexport) void RaceAddEntry(void* data, int size) {
    if (data && size >= 4) { std::lock_guard<std::mutex> g(g_stateMx); g_entries[*(const int*)data].assign((const char*)data, (const char*)data + size); }
    Use u; if (u.ok) g_core.addEntry(data, size);
}
__declspec(dllexport) void RaceRemoveEntry(void* data, int size) {
    if (data && size >= 4) { std::lock_guard<std::mutex> g(g_stateMx); g_entries.erase(*(const int*)data); }
    Use u; if (u.ok) g_core.removeEntry(data, size);
}
__declspec(dllexport) void RaceTrackPosition(int n, void* arr, int elem) { Use u; if (u.ok) g_core.trackPos(n, arr, elem); }
// the API for other plugins (tracktalk_api.h): GetProcAddress(GetModuleHandleA("mxb_tracktalk.dlo"), "TrackTalk_State")
__declspec(dllexport) int TrackTalk_State(char* buf, int size) {
    Use u; if (u.ok) return g_core.state(buf, size);
    static const char kOff[] = "{\"api\":1,\"version\":\"\",\"enabled\":false,\"conn\":\"off\",\"me\":{\"num\":0,\"talking\":false,\"micOff\":true,\"muteAll\":false,\"range\":0},\"riders\":[]}";
    if (!buf || size <= (int)sizeof kOff - 1) return -(int)sizeof kOff;
    memcpy(buf, kOff, sizeof kOff); return (int)sizeof kOff - 1;
}
__declspec(dllexport) int TrackTalk_LoaderVersion() { return TTL_VERSION; }
// MXB-UI's updater after the player installed an update: a new core is taken at once, also in an event (else only in the menus)
__declspec(dllexport) void TrackTalk_Reload() { g_force = true; LogL("reload requested (update installed)"); }
// MXB-UI replaced TrackTalk's files (its update window - mxbui_plugin_api.h "Updates"): the new core at once
// returns 0: TrackTalk takes it over while the game runs (hotload) - a new loader itself is a new .dlo: MXB-UI asks for the restart
__declspec(dllexport) int MXBUI_UpdateApplied(const char*) { TrackTalk_Reload(); return 0; }
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { g_self = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
