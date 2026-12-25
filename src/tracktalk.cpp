// MXB TrackTalk (proximity voice; formerly "MXB-ProxChat") - the core: plugins\mxb_tracktalk_data\tracktalk_core.dll, run by the loader
// plugins\mxb_tracktalk.dlo (voice/src/ttloader.cpp - MX Bikes plugin interface 9), which can replace it while the game runs
// (hot-swappable). Its Shutdown must undo everything it started.
// Talk to the riders near you on the same multiplayer server: the closer, the louder, from the direction they are in.
//   - Positions: the game gives every plugin the positions of all riders (RaceTrackPosition) - nothing is sent for that.
//   - Room: the server you ride on, as a signed room token. TrackTalk leads the voice chat on its own, with or without
//     MXB-UI: it asks servers.mxb-mods.com itself (POST /api/voice/join) with what the game gives
//     every plugin: server name, track, rider name, GUID (EventInit) and the own race number (RaceAddEntry + positions).
//     The API finds the server's address by its name in its server list; to tell servers of the same name apart (and LAN
//     servers) srvaddr.h watches where the game sends its UDP packets: the sendto entry of the game's import table points to a
//     function that only counts destinations and passes every packet on unchanged (put back at the end).
//   - Sound: a hidden WebView2 (own browser data folder) runs voice.html: microphone, WebRTC from rider to rider (end-to-end
//     encrypted; through a relay (TURN) unless the rider allows direct connections), 3D sound with Web Audio. The signalling service only
//     introduces the players to each other.
//   - Settings: Documents\PiBoSo\MX Bikes\tracktalk\settings.ini (written with all keys on the first start, read again
//     when it changes); with MXB-UI also in its settings window (F8, mxbui_plugin_api.h).
#include <windows.h>
#include <psapi.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstdarg>
#include <algorithm>
#include <map>
#include <cmath>
#include <ctime>
#include <winhttp.h>
#include "WebView2.h"
#include "mxbui_plugin_api.h"

#define PV_VERSION "1.0.31"
// updates through MXB-UI (mxbui_plugin_api.h "Updates"): MXB-UI offers TrackTalk's update in its update window and replaces
// its files. Updates come ONLY through MXB-UI - without MXB-UI TrackTalk never downloads or installs anything by itself (the
// player updates it from GitHub / mxb-mods.com). Its own channel (release "updates" of this repository) and its own key ("key").
MXBUI_UPDATE_INFO("{\"id\":\"tracktalk\",\"name\":\"MXB TrackTalk\",\"version\":\"" PV_VERSION "\",\"stable\":\"https://github.com/dmkrtz/mxb-tracktalk/releases/download/updates/tracktalk-update.json\",\"preview\":\"https://github.com/dmkrtz/mxb-tracktalk/releases/download/updates/tracktalk-update-preview.json\",\"key\":\"5d917617c7c8cbdba31b9722734fa703da5c4a549c87a08cb65209080dd77a96a694af76bdefefa0014478483ab4f7d1f86ac2fec7e676f8cda75d08b7588193\",\"files\":[\"mxb_tracktalk.dlo\",\"mxb_tracktalk_data\"]}");
#define PV_VERSION_W L"" PV_VERSION

// ---------------------------------------------------------------- paths, log
static HMODULE g_self = nullptr;
static std::wstring g_loaderDir;   // the plugins folder, from the loader (TTCore_Init - this core runs as a private copy elsewhere)
static std::string g_dataName = "mxb_tracktalk_data";   // the data folder's name (Startup: the old "tracktalk_data" until it is moved)
static std::wstring g_pluginDir, g_dataFolder, g_webDir, g_localDir;   // plugins folder, plugins\mxb_tracktalk_data, its web folder, %LOCALAPPDATA%\MXBTrackTalk
static std::string g_ini;                                               // <save path>\tracktalk\settings.ini
static std::mutex g_logMx;
static void Log(const char* fmt, ...) {
    char b[1024]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    std::lock_guard<std::mutex> g(g_logMx);
    static int n = 0;   // the log stays small: above 1 MB it is moved aside (one older file is kept)
    if ((n++ % 200) == 0) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW((g_localDir + L"tracktalk.log").c_str(), GetFileExInfoStandard, &a) && a.nFileSizeHigh == 0 && a.nFileSizeLow > 1024 * 1024)
            MoveFileExW((g_localDir + L"tracktalk.log").c_str(), (g_localDir + L"tracktalk.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    FILE* f = _wfopen((g_localDir + L"tracktalk.log").c_str(), L"a");
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, b);
    fclose(f);
}
static std::wstring U2W(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); return w; }
static std::string W2U(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string s(n, 0); if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr); return s; }
static std::string Esc(const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c < 0x20) continue; o += c; } return o; }

// ---------------------------------------------------------------- settings
// voice range in metres: 5 to 50 (2026-12-14: further than 50 m is no "proximity" chat any more); 30 to start
static const int kRangeMin = 5, kRangeMax = 50;
struct Cfg {
    int enabled = 0, volume = 100, mic = 100, range = 30, mode = 0, ptt = 'P', muteAll = 0, vad = 50;   // (P and I: free in the game's default controls - V changes the view, F7 shows telemetry)
    int pttPad = 0;                        // push to talk on a controller button instead (XInput button bit, 0 = none)
    int bgTalk = 0;                        // 1: the microphone may send while another program is in front (default: only with the game in front)
    int micMuted = 0, muteKey = 'M', muteMods = 1, mutePad = 0;
    int direct = 0;                        // 1: also peer-to-peer connections (the IP addresses can be visible to each other in the connection data); 0: only through the relay (TURN)
    int filter = 1, echo = 1, agc = 1;     // microphone filters: noise 0 off / 1 normal / 2 strong (+ voice band only), echo cancellation, automatic gain   // own microphone muted (stays until pressed again); the key: Ctrl+M (mods 1 Ctrl, 2 Shift, 4 Alt) or a pad button
    int overlay = 0, overlayKey = 'I';     // card: 0 auto, 1 always, 2 off (the key still opens it)
    int list = 1, listCorner = 0, listSize = 100;   // voice list (who you hear, who speaks, your microphone): on, corner 0 top left / 1 top right / 2 bottom left / 3 bottom right, size %
    std::string micDevice;                 // microphone by its name ("" = the Windows default) - names stay the same across restarts, ids may not
    std::string server = "wss://voice.mxb-mods.com/ws";   // signalling service (mxb-mods.com)
    std::string api = "servers.mxb-mods.com";              // the room token without MXB-UI (POST /api/voice/join, https)
};
static Cfg g_cfg; static std::mutex g_cfgMx; static std::atomic<int> g_cfgVer{1};
static std::atomic<bool> g_loop{false};   // "Hear yourself" (settings page only - not saved)
static int IniInt(const char* k, int d) { return (int)GetPrivateProfileIntA("voice", k, d, g_ini.c_str()); }
static void IniSet(const char* k, int v) { WritePrivateProfileStringA("voice", k, std::to_string(v).c_str(), g_ini.c_str()); }
static void LoadCfg() {
    std::lock_guard<std::mutex> g(g_cfgMx); Cfg d;
    g_cfg.enabled = IniInt("enabled", d.enabled); g_cfg.volume = IniInt("volume", d.volume); g_cfg.mic = IniInt("mic", d.mic);
    g_cfg.range = std::clamp(IniInt("range", d.range), kRangeMin, kRangeMax); g_cfg.mode = IniInt("mode", d.mode); g_cfg.ptt = IniInt("ptt_key", d.ptt); g_cfg.pttPad = IniInt("ptt_pad", 0); g_cfg.bgTalk = IniInt("talk_unfocused", 0) ? 1 : 0;
    g_cfg.muteAll = IniInt("mute_all", d.muteAll); g_cfg.vad = IniInt("vad", d.vad);
    g_cfg.direct = IniInt("direct", d.direct) ? 1 : 0;
    g_cfg.filter = std::clamp(IniInt("filter", d.filter), 0, 2); g_cfg.echo = IniInt("echo", d.echo) ? 1 : 0; g_cfg.agc = IniInt("agc", d.agc) ? 1 : 0;
    g_cfg.micMuted = IniInt("mic_muted", 0) ? 1 : 0; g_cfg.muteKey = IniInt("mute_key", d.muteKey); g_cfg.muteMods = IniInt("mute_mods", d.muteMods) & 7; g_cfg.mutePad = IniInt("mute_pad", 0);
    g_cfg.overlay = std::clamp(IniInt("card", d.overlay), 0, 2); g_cfg.overlayKey = IniInt("card_key", d.overlayKey);
    g_cfg.list = IniInt("list", d.list) ? 1 : 0; g_cfg.listCorner = std::clamp(IniInt("list_corner", d.listCorner), 0, 3); g_cfg.listSize = std::clamp(IniInt("list_size", d.listSize), 50, 200);
    char b[512] = {}; GetPrivateProfileStringA("voice", "server", d.server.c_str(), b, sizeof b, g_ini.c_str()); g_cfg.server = b;
    GetPrivateProfileStringA("voice", "api", d.api.c_str(), b, sizeof b, g_ini.c_str()); g_cfg.api = b;
    GetPrivateProfileStringA("voice", "mic_device", "", b, sizeof b, g_ini.c_str()); g_cfg.micDevice = b;
}
// first start: every key in the file, so that players without MXB-UI find and change them there
static void WriteDefaults() {
    if (GetFileAttributesA(g_ini.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = fopen(g_ini.c_str(), "w"); if (!f) return;
    fputs("; MXB TrackTalk (proximity voice) - read again while the game runs. With MXB-UI: F8 > MXB TrackTalk.\n"
          "; mode: 0 push to talk, 1 voice activation, 2 always on, 3 off (listen only). ptt_key: Windows key code (80 = P);\n"
          ";   ptt_pad: a controller button instead (XInput: 4096 A, 8192 B, 16384 X, 32768 Y, 256 LB, 512 RB; 0 = the key).\n"
          "; mic_device: the microphone's name as Windows shows it (empty = the Windows default).\n"
          "; volume / mic: 0-200 %, range: 5-50 m, vad: 0-100 (higher = speak louder).\n"
          "; card (the TrackTalk panel while riding): 0 auto (on changes / talking), 1 always, 2 off. card_key: opens / closes it (73 = I),\n"
          ";   while it is open + and - change the range.\n"
          "; list: the voice list (who you hear, who speaks, your microphone) 1 on / 0 off; list_corner: 0 top left, 1 top right,\n"
          ";   2 bottom left, 3 bottom right; list_size: 50-200 %.\n"
          "; mute_key / mute_mods: mutes / unmutes your microphone at once (77 = M, mods 1 = Ctrl, 2 = Shift, 4 = Alt: Ctrl+M);\n"
          ";   mute_pad: a controller button instead (see ptt_pad); mic_muted: 1 = muted now.\n"
          "; filter: noise filter 0 off, 1 normal, 2 strong (also only the voice band); echo / agc: echo cancellation / automatic gain 1 on, 0 off.\n"
          "; talk_unfocused: 1 = your microphone may also send while another program is in front (0: only with the game in front).\n"
          "; direct: 0 = voice through the voice service's relay - the other riders do not see your IP address (default); 1 = also\n"
          ";   encrypted peer-to-peer connections (a little less delay; your IP addresses can then be visible to each other in the\n"
          ";   connection data, never in the game).\n"
          "; updates: through MXB-UI's update window (without MXB-UI: from GitHub / mxb-mods.com).\n"
          "; enabled: TrackTalk is off until you switch it on (with MXB-UI: the setup window at the first start, or F8; without: hold the\n"
          ";   card key - I - on the track for a second). setup_done: 1 = the first-start setup was shown.\n[voice]\n", f);
    Cfg d; fprintf(f, "enabled=%d\nvolume=%d\nmic=%d\nrange=%d\nmode=%d\nptt_key=%d\nmute_all=%d\nvad=%d\ncard=%d\ncard_key=%d\nlist=%d\nlist_corner=%d\nlist_size=%d\n", d.enabled, d.volume, d.mic, d.range, d.mode, d.ptt, d.muteAll, d.vad, d.overlay, d.overlayKey, d.list, d.listCorner, d.listSize);
    fprintf(f, "ptt_pad=%d\nmic_device=\nmute_key=%d\nmute_mods=%d\nmute_pad=%d\nmic_muted=%d\nfilter=%d\necho=%d\nagc=%d\ntalk_unfocused=%d\ndirect=%d\nsetup_done=0\n",
            d.pttPad, d.muteKey, d.muteMods, d.mutePad, d.micMuted, d.filter, d.echo, d.agc, d.bgTalk, d.direct);
    fclose(f);
}
static std::string InstallId() {   // random, only for the API's rate limit - nothing about the PC
    char b[64] = {}; GetPrivateProfileStringA("voice", "install_id", "", b, sizeof b, g_ini.c_str());
    if (strlen(b) == 32) return b;
    GUID g; CoCreateGuid(&g); snprintf(b, sizeof b, "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    WritePrivateProfileStringA("voice", "install_id", b, g_ini.c_str()); return b;
}
static std::mutex g_devMx; static std::vector<std::string> g_devices;   // microphones the sound engine reported (names)
static const struct { int bit; const char* icon; const char* name; } kPad[] = { {0x1000, "a", "A"}, {0x2000, "b", "B"}, {0x4000, "x", "X"}, {0x8000, "y", "Y"},
    {0x100, "lb", "LB"}, {0x200, "rb", "RB"}, {0x1, "up", "D-pad up"}, {0x2, "down", "D-pad down"}, {0x4, "left", "D-pad left"}, {0x8, "right", "D-pad right"},
    {0x20, "view", "View"}, {0x10, "menu", "Menu"} };
static const char* PadIcon(int bit) { for (auto& p : kPad) if (p.bit == bit) return p.icon; return ""; }
static std::string KeyName(int vk) {
    UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC); char n[64] = {};
    LONG lp = (LONG)(sc << 16); if (vk >= VK_PRIOR && vk <= VK_HELP) lp |= 1 << 24;
    if (vk && GetKeyNameTextA(lp, n, sizeof n) > 0) return n;
    return vk ? "Key " + std::to_string(vk) : "-";
}

static std::string MuteName(const Cfg& c) {
    if (c.mutePad) { for (auto& p : kPad) if (p.bit == c.mutePad) return std::string("Pad ") + p.name; return "Pad"; }
    return std::string(c.muteMods & 1 ? "Ctrl+" : "") + (c.muteMods & 2 ? "Shift+" : "") + (c.muteMods & 4 ? "Alt+" : "") + KeyName(c.muteKey);
}
static std::string PttName(const Cfg& c) { if (c.pttPad) { for (auto& p : kPad) if (p.bit == c.pttPad) return std::string("Pad ") + p.name; return "Pad"; } return KeyName(c.ptt); }
// XInput (push to talk on a controller): loaded at the first use; a slot without a pad is asked again only every 2 s
typedef struct { WORD wButtons; BYTE bLT, bRT; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad pad; } XState;
typedef DWORD (WINAPI* FnXGet)(DWORD, XState*);
static bool PadDown(int bit) {
    static FnXGet get = nullptr; static bool tried = false; static ULONGLONG retry[4] = {};
    if (!tried) { tried = true; HMODULE m = LoadLibraryW(L"xinput1_4.dll"); if (!m) m = LoadLibraryW(L"xinput9_1_0.dll"); if (m) get = (FnXGet)(void*)GetProcAddress(m, "XInputGetState"); }
    if (!get || !bit) return false;
    const ULONGLONG now = GetTickCount64();
    for (DWORD i = 0; i < 4; i++) {
        if (now < retry[i]) continue;
        XState st = {}; if (get(i, &st) != 0) { retry[i] = now + 2000; continue; }
        if (st.pad.wButtons & bit) return true;
    }
    return false;
}

// ---------------------------------------------------------------- race data from the game (game thread)
struct Pos { int num; float x, y, z, yaw; int crashed; };
static std::mutex g_posMx; static std::vector<Pos> g_pos; static std::atomic<bool> g_inEvent{false};
// what the game tells every plugin about the event and the own rider (for the room without MXB-UI)
struct Me { std::string guid, rider, server, track, trackId; };
static std::mutex g_meMx; static Me g_me; static std::map<int, std::string> g_names;   // race number -> rider name
static std::atomic<int> g_ownNum{-1};
static float g_telX = 0, g_telZ = 0; static ULONGLONG g_telAt = 0;   // own position (RunTelemetry, game thread)
static std::atomic<ULONGLONG> g_rideAt{0};   // the last frame the game drew in state 0 (riding - not pit, replay or spectating)
// TrackTalk works only while riding: the game draws the track in state 0 and sends the own bike's telemetry. In the pit menus, the
// replay or spectating (a server's live replay) nothing goes out and nothing is heard - the room stays joined, so the voice is there
// at once on the track.
static bool Riding() { const ULONGLONG n = GetTickCount64(), r = g_rideAt, t = g_telAt; return r && n - r < 1000 && t && n - t < 1000; }
static int g_cand = -1, g_candHits = 0;
static std::string Utf8(const char* p, size_t max) {   // game texts: UTF-8, else Windows-1252
    size_t n = 0; while (n < max && p[n]) n++; std::string s(p, n);
    if (s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0) > 0) return s;
    const int k = MultiByteToWideChar(1252, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(k, 0); MultiByteToWideChar(1252, 0, s.data(), (int)s.size(), &w[0], k);
    return W2U(w);
}
static bool g_testNoName = false;
static void NumFromName() {   // the own entry by the rider name (when it is unique) - riders who have not left the pits yet
    std::lock_guard<std::mutex> g(g_meMx); if (g_me.rider.empty() || g_testNoName) return;
    int hit = -1, n = 0; for (auto& kv : g_names) if (!_stricmp(kv.second.c_str(), g_me.rider.c_str())) { hit = kv.first; n++; }
    if (n == 1 && g_ownNum != hit) { g_ownNum = hit; Log("own race number %d (by name)", hit); }
}

// ---------------------------------------------------------------- MXB-UI: settings page and the room token
// volume per rider: saved by rider NAME (race numbers change from server to server) in
// <save path>\tracktalk\rider_volume.txt, one "<percent><TAB><name>" per line; 100 % is not stored. Guarded by g_cfgMx.
static std::map<std::string, int> g_riderVol;
static std::string RiderVolFile() { return g_ini.substr(0, g_ini.find_last_of("\\/") + 1) + "rider_volume.txt"; }
static void LoadRiderVol() {
    std::lock_guard<std::mutex> g(g_cfgMx); g_riderVol.clear();
    FILE* f = fopen(RiderVolFile().c_str(), "rb"); if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f) && g_riderVol.size() < 500) {
        char* tab = strchr(line, '\t'); if (!tab) continue;
        std::string name = tab + 1; while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
        const int v = atoi(line); if (!name.empty() && v >= 0 && v <= 200 && v != 100) g_riderVol[name] = v;
    }
    fclose(f);
}
static void SaveRiderVol() {   // (g_cfgMx held)
    FILE* f = fopen(RiderVolFile().c_str(), "wb"); if (!f) return;
    fputs("# MXB TrackTalk: volume per rider in percent (100 = normal), <percent><TAB><rider name>\n", f);
    for (auto& kv : g_riderVol) fprintf(f, "%d\t%s\n", kv.second, kv.first.c_str());
    fclose(f);
}
// the riders in the voice room right now (from the sound engine; race numbers, without you)
static std::mutex g_roomMx; static std::vector<int> g_room;
// for the API (TrackTalk_State): every rider in the room - number, status 1/2/3, speaking (heard), range (0 = unknown)
struct ApiRider { int num, status, speaking, range; };
static std::vector<ApiRider> g_apiRiders;   // (g_roomMx)
static std::atomic<int> g_apiConn{0}; static std::atomic<bool> g_apiTalking{false};
static const MXBUI_Api* g_ui = nullptr; static int g_uiH = 0;
static std::string g_uiLang, g_uiLangSent;   // MXB-UI's interface language / the one our language file was sent for (Describe)
static std::mutex g_stMx; static std::string g_status = "Starting ..."; static int g_peers = 0, g_relayed = 0, g_rtt = 0, g_loss = 0;
static std::atomic<bool> g_setup{false};   // the first-start setup page is open (settings.ini setup_done=0)
static std::atomic<int> g_meter{-1}; static std::atomic<bool> g_meterOn{false}; static std::string g_meterErr;   // live microphone level (settings preview)
static std::string Describe() {
    Cfg c; { std::lock_guard<std::mutex> g(g_cfgMx); c = g_cfg; }
    std::string st; int peers, relayed, rtt, loss; { std::lock_guard<std::mutex> g(g_stMx); st = g_status; peers = g_peers; relayed = g_relayed; rtt = g_rtt; loss = g_loss; }
    const bool on = c.enabled != 0;
    auto num = [](const char* id, const char* label, int v, int mn, int mx, int step, const std::string& text, bool en, const char* tip) {
        char b[512]; snprintf(b, sizeof b, "{\"type\":\"number\",\"id\":\"%s\",\"label\":\"%s\",\"value\":%d,\"min\":%d,\"max\":%d,\"step\":%d,\"text\":\"%s\",\"slider\":true,\"enabled\":%s,\"tooltip\":\"%s\"}",
                      id, label, v, mn, mx, step, text.c_str(), en ? "true" : "false", tip);
        return std::string(b);
    };
    // three pages: General (on / off, sound, about), Talking (microphone, push to talk), HUD (voice list, card)
    auto page = [](std::string& j, const char* next) { if (!j.empty() && j.back() == ',') j.pop_back(); j += next; };
    std::string j = "{\"pages\":[";
    if (g_setup) {   // first start with MXB-UI: what TrackTalk is, switch it on, choose the microphone and how to talk - then Done
        j += "{\"id\":\"setup\",\"label\":\"Setup\",\"items\":[";
        j += "{\"type\":\"heading\",\"label\":\"Welcome to MXB TrackTalk\"},";
        j += "{\"type\":\"note\",\"text\":\"Talk to the riders near you on the same server - the closer they are, the louder. It is off until you switch it on here.\"},";
        j += std::string("{\"type\":\"toggle\",\"id\":\"enabled\",\"label\":\"TrackTalk (proximity voice)\",\"value\":") + (on ? "true" : "false") + "},";
        j += "{\"type\":\"choice\",\"id\":\"mode\",\"label\":\"Microphone\",\"value\":" + std::to_string(c.mode) + ",\"options\":[\"Push to talk\",\"Voice activation\",\"Always on\",\"Off (listen only)\"],\"enabled\":" + (on ? "true" : "false") + "},";
        j += "{\"type\":\"key\",\"id\":\"ptt_key\",\"label\":\"Push to talk\",\"text\":\"" + Esc(PttName(c)) + "\",\"vk\":" + std::to_string(c.pttPad ? 0 : c.ptt) +
             ",\"pad\":\"" + PadIcon(c.pttPad) + "\",\"enabled\":" + (on && c.mode == 0 ? "true" : "false") + ",\"tooltip\":\"A key or a controller button\"},";
        {
            std::vector<std::string> devs; { std::lock_guard<std::mutex> g(g_devMx); devs = g_devices; }
            int sel = 0; std::string opts = "\"Windows default\"";
            for (size_t i = 0; i < devs.size(); i++) { opts += ",\"" + Esc(devs[i]) + "\""; if (devs[i] == c.micDevice) sel = (int)i + 1; }
            if (!c.micDevice.empty() && !sel) { opts += ",\"" + Esc(c.micDevice) + " (not connected)\""; sel = (int)devs.size() + 1; }
            j += "{\"type\":\"choice\",\"id\":\"mic_device\",\"label\":\"Microphone device\",\"style\":\"dropdown\",\"value\":" + std::to_string(sel) + ",\"options\":[" + opts + "],\"enabled\":" + (on && c.mode != 3 ? "true" : "false") + "},";
        }
        {
            const int lv = g_meter; std::string t;
            { std::lock_guard<std::mutex> g(g_stMx); t = !on ? std::string("Off") : !g_meterErr.empty() ? g_meterErr : lv < 0 ? "starting the microphone ..." : std::to_string(lv) + " %"; }
            j += "{\"type\":\"meter\",\"id\":\"meter\",\"label\":\"Microphone level (live)\",\"value\":" + std::to_string(lv < 0 || !on ? 0 : lv) + ",\"on\":" + (g_meterOn ? "true" : "false") + ",\"text\":\"" + Esc(t) + "\"},";
        }
        j += "{\"type\":\"note\",\"text\":\"The sound goes from rider to rider, encrypted, through a relay - the other riders do not see your IP address. More (volume, range, filters, the voice list): the other pages, any time with F8 > MXB TrackTalk.\"},";
        j += "{\"type\":\"button\",\"id\":\"setup_done\",\"label\":\"Done\"}";
        j += "]},";
    }
    j += "{\"id\":\"voice\",\"label\":\"General\",\"items\":[";
    j += std::string("{\"type\":\"toggle\",\"id\":\"enabled\",\"label\":\"TrackTalk (proximity voice)\",\"value\":") + (on ? "true" : "false") +
         ",\"tooltip\":\"Talk to the riders near you on the same server (experimental)\"},";
    j += "{\"type\":\"note\",\"text\":\"Status: " + Esc(st) + (peers > 0 ? " - " + std::to_string(peers) + " rider(s) connected" : "") + "\"},";
    j += "{\"type\":\"heading\",\"label\":\"Sound\"},";
    j += num("volume", "Volume", c.volume, 0, 200, 5, std::to_string(c.volume) + " %", on, "How loud the other riders are") + ",";
    j += num("range", "Range", c.range, kRangeMin, kRangeMax, 5, std::to_string(c.range) + " m", on, "How far your voice goes - riders further away do not hear you") + ",";
    j += std::string("{\"type\":\"toggle\",\"id\":\"mute_all\",\"label\":\"Mute everyone\",\"value\":") + (c.muteAll ? "true" : "false") + ",\"enabled\":" + (on ? "true" : "false") + "},";
    j += "{\"type\":\"heading\",\"label\":\"Connection\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"direct\",\"label\":\"Direct connections (peer to peer)\",\"value\":") + (c.direct ? "true" : "false") + ",\"enabled\":" + (on ? "true" : "false") +
         ",\"tooltip\":\"Off: your voice goes through the voice service's relay - the other riders do not see your IP address. On: an encrypted peer-to-peer connection straight to the riders you talk to - a little less delay; as with any direct connection, your IP addresses can then be visible to each other in the connection data (never in the game). Riders with either setting hear each other\"},";
    // (the text with the numbers in it - the language files have the template "Connections: {0}, through the relay: {1}")
    j += "{\"type\":\"note\",\"text\":\"" + (peers > 0 ? "Connections: " + std::to_string(peers) + ", through the relay: " + std::to_string(std::min(relayed, peers)) : std::string("Connections: none")) + "\"},";
    // the link quality (the last 10 s): round trip and the worst link's loss; a poor link shows in the voice list with the connection icon
    if (peers > 0 && rtt > 0)
        j += "{\"type\":\"note\",\"text\":\"" + std::string(loss >= 10 || rtt >= 500 ? "Connection quality: poor" : loss >= 3 || rtt >= 250 ? "Connection quality: fair" : "Connection quality: good") +
             " (" + std::to_string(rtt) + " ms, " + std::to_string(loss) + " % lost)\"},";
    j += "{\"type\":\"heading\",\"label\":\"About\"},";
    j += "{\"type\":\"note\",\"text\":\"The room is your server: TrackTalk asks servers.mxb-mods.com for it "
         "(server name, track, your Steam ID and race number). "
         "The sound goes from rider to rider, encrypted - through a relay (Cloudflare or mxb-mods.com, which cannot hear it), unless you allow direct connections. The voice service introduces the riders of a room to each other "
         "and keeps a status per rider in memory while you are connected: your race number, name and Steam ID (so abuse can be reported) and plugin version, settings and connection quality - "
         "never any sound. Experimental.\"},";
    j += "{\"type\":\"button\",\"id\":\"setup_again\",\"label\":\"Run the setup again\",\"tooltip\":\"Opens the first-start setup once more (your settings stay)\"}";
    page(j, "]},{\"id\":\"talking\",\"label\":\"Talking\",\"items\":[");
    j += "{\"type\":\"heading\",\"label\":\"Microphone\"},";
    j += "{\"type\":\"choice\",\"id\":\"mode\",\"label\":\"Microphone\",\"value\":" + std::to_string(c.mode) + ",\"options\":[\"Push to talk\",\"Voice activation\",\"Always on\",\"Off (listen only)\"],\"enabled\":" + (on ? "true" : "false") + "},";
    {   // microphone: Windows default or a device by name (the list comes from the sound engine once it may use the microphone)
        std::vector<std::string> devs; { std::lock_guard<std::mutex> g(g_devMx); devs = g_devices; }
        int sel = 0; std::string opts = "\"Windows default\"";
        for (size_t i = 0; i < devs.size(); i++) { opts += ",\"" + Esc(devs[i]) + "\""; if (devs[i] == c.micDevice) sel = (int)i + 1; }
        if (!c.micDevice.empty() && !sel) { opts += ",\"" + Esc(c.micDevice) + " (not connected)\""; sel = (int)devs.size() + 1; }
        j += "{\"type\":\"choice\",\"id\":\"mic_device\",\"label\":\"Microphone device\",\"style\":\"dropdown\",\"value\":" + std::to_string(sel) + ",\"options\":[" + opts +
             "],\"tooltip\":\"Saved by its name - a missing device falls back to the Windows default\"},";
    }
    j += "{\"type\":\"heading\",\"label\":\"Controls\"},";
    j += "{\"type\":\"key\",\"id\":\"ptt_key\",\"label\":\"Push to talk\",\"text\":\"" + Esc(PttName(c)) + "\",\"vk\":" + std::to_string(c.pttPad ? 0 : c.ptt) +
         ",\"pad\":\"" + PadIcon(c.pttPad) + "\",\"enabled\":" + (on && c.mode == 0 ? "true" : "false") + ",\"tooltip\":\"A key or a controller button\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"mic_muted\",\"label\":\"Microphone muted\",\"value\":") + (c.micMuted ? "true" : "false") + ",\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"Nobody hears you until you switch it on again - also with the key below\"},";
    j += "{\"type\":\"key\",\"id\":\"mute_key\",\"label\":\"Mute / unmute\",\"text\":\"" + Esc(MuteName(c)) + "\",\"vk\":0,\"pad\":\"" + PadIcon(c.mutePad) +
         "\",\"enabled\":" + (on ? "true" : "false") + ",\"tooltip\":\"A key with Ctrl / Shift / Alt (Ctrl+M) or a controller button - works everywhere in the game\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"talk_unfocused\",\"label\":\"Talk while the game is in the background\",\"value\":") + (c.bgTalk ? "true" : "false") + ",\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"Off: your microphone sends only while the game window is in front - in another program nobody hears you (push to talk, voice activation and always on)\"},";
    j += "{\"type\":\"heading\",\"label\":\"Filters\"},";
    j += "{\"type\":\"choice\",\"id\":\"filter\",\"label\":\"Noise filter\",\"value\":" + std::to_string(c.filter) + ",\"options\":[\"Off\",\"Normal\",\"Strong\"],\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"Normal: background noise is suppressed. Strong: also only the voice band goes out (no rumble, wind or hiss). Try it with Hear yourself\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"echo\",\"label\":\"Echo cancellation\",\"value\":") + (c.echo ? "true" : "false") + ",\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"Keeps the others' voices from your speakers out of your microphone. Off only with headphones\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"agc\",\"label\":\"Automatic gain\",\"value\":") + (c.agc ? "true" : "false") + ",\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"Evens out quiet and loud speaking. Off: your microphone volume alone decides\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"loop\",\"label\":\"Hear yourself (test)\",\"value\":") + (g_loop ? "true" : "false") + ",\"enabled\":" + (on && c.mode != 3 ? "true" : "false") +
         ",\"tooltip\":\"You hear what the others would hear - with the filters, the level and the voice activation / push to talk. Use headphones. Switches off when you leave this page\"},";
    j += "{\"type\":\"heading\",\"label\":\"Level\"},";
    j += num("mic", "Microphone volume", c.mic, 0, 200, 5, std::to_string(c.mic) + " %", on && c.mode != 3, "How loud the others hear you") + ",";
    {   // live preview: the microphone level on the same scale as the voice activation level (measured while this page is open)
        const int lv = g_meter; std::string t;
        { std::lock_guard<std::mutex> g(g_stMx); t = !g_meterErr.empty() ? g_meterErr : lv < 0 ? "starting the microphone ..." : std::to_string(lv) + " %" + (c.mode == 1 ? (g_meterOn ? " - talking" : " - silent") : ""); }
        j += "{\"type\":\"meter\",\"id\":\"meter\",\"label\":\"Microphone level (live)\",\"value\":" + std::to_string(lv < 0 ? 0 : lv) +
             (c.mode == 1 ? ",\"mark\":" + std::to_string(c.vad) : std::string()) + ",\"on\":" + (g_meterOn ? "true" : "false") + ",\"text\":\"" + Esc(t) +
             "\",\"tooltip\":\"Speak to see how loud you arrive. Voice activation: it opens above the line (the level below)\"},";   // (a level bar, not a slider)
    }
    j += num("vad", "Voice activation level", c.vad, 0, 100, 5, std::to_string(c.vad) + " %", on && c.mode == 1, "Higher = you have to speak louder. Compare with the live level above") + ",";
    page(j, "]},{\"id\":\"hud\",\"label\":\"HUD\",\"items\":[");
    j += "{\"type\":\"heading\",\"label\":\"Voice list\"},";
    j += std::string("{\"type\":\"toggle\",\"id\":\"list\",\"label\":\"Voice list\",\"value\":") + (c.list ? "true" : "false") + ",\"tooltip\":\"You and the riders you hear; a green ring = speaking, the microphone shows whether you send\"},";
    j += "{\"type\":\"choice\",\"id\":\"list_corner\",\"label\":\"Corner\",\"value\":" + std::to_string(c.listCorner) + ",\"options\":[\"Top left\",\"Top right\",\"Bottom left\",\"Bottom right\"],\"enabled\":" + (c.list ? "true" : "false") + "},";
    j += num("list_size", "Size", c.listSize, 50, 200, 10, std::to_string(c.listSize) + " %", c.list != 0, "Size of the voice list") + ",";
    j += "{\"type\":\"heading\",\"label\":\"Card while riding\"},";
    j += "{\"type\":\"choice\",\"id\":\"card\",\"label\":\"TrackTalk card\",\"value\":" + std::to_string(c.overlay) + ",\"options\":[\"Auto (when settings change)\",\"Always\",\"Off\"],\"tooltip\":\"With MXB-UI it is drawn in your theme\"},";
    j += "{\"type\":\"key\",\"id\":\"card_key\",\"label\":\"Open / close the card\",\"text\":\"" + Esc(KeyName(c.overlayKey)) + "\",\"vk\":" + std::to_string(c.overlayKey) + ",\"tooltip\":\"While it is open, + and - change the range\"},";
    page(j, "]},{\"id\":\"riders\",\"label\":\"Riders\",\"items\":[");
    {   // volume per rider: the riders in your voice room now
        std::vector<int> room; { std::lock_guard<std::mutex> g(g_roomMx); room = g_room; }
        std::map<int, std::string> names; { std::lock_guard<std::mutex> g(g_meMx); names = g_names; }
        std::map<std::string, int> vols; { std::lock_guard<std::mutex> g(g_cfgMx); vols = g_riderVol; }
        j += "{\"type\":\"heading\",\"label\":\"Volume per rider\"},";
        j += "{\"type\":\"note\",\"text\":\"The riders with TrackTalk on your server. Saved by rider name; 100% = normal, 0% = muted.\"},";
        int shown = 0;
        for (int n : room) {
            auto it = names.find(n); const std::string nm = it != names.end() ? it->second : "";
            auto v = vols.find(nm); const int pct = nm.empty() || v == vols.end() ? 100 : v->second;
            const std::string id = "rv_" + std::to_string(n), label = "#" + std::to_string(n) + (nm.empty() ? "" : "  " + nm);
            j += "{\"type\":\"number\",\"id\":\"" + id + "\",\"label\":\"" + Esc(label) + "\",\"value\":" + std::to_string(pct) +
                 ",\"min\":0,\"max\":200,\"step\":10,\"text\":\"" + (pct == 0 ? std::string("muted") : std::to_string(pct) + " %") + "\",\"slider\":true,\"enabled\":" +
                 (nm.empty() ? "false" : "true") + "},";
            if (++shown >= 40) break;
        }
        if (!shown) j += "{\"type\":\"note\",\"text\":\"No other rider with TrackTalk on this server right now.\"},";
    }
    page(j, "]}],\"status\":\"MXB TrackTalk " PV_VERSION "\"");
    // TrackTalk's own translations: MXB-UI told its interface language ({"type":"lang","code":"de"}, OnUiEvent) - the next
    // description carries that language's file once ("lang": { "de": { "English text": "translation" } }, from
    // mxb_tracktalk_data\lang\<code>.json; MXB-UI keeps it). Read here because the core runs from a copy outside the data folder.
    if (!g_uiLang.empty() && g_uiLang != g_uiLangSent) {
        g_uiLangSent = g_uiLang;
        std::string t;
        if (FILE* f = _wfopen((g_dataFolder + L"lang\\" + std::wstring(g_uiLang.begin(), g_uiLang.end()) + L".json").c_str(), L"rb")) {
            char buf[4096]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0 && t.size() < 512 * 1024) t.append(buf, n);
            fclose(f);
        }
        if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF) t.erase(0, 3);
        while (!t.empty() && (unsigned char)t.back() <= 0x20) t.pop_back();
        size_t a = 0; while (a < t.size() && (unsigned char)t[a] <= 0x20) a++;
        if (t.size() - a >= 2 && t[a] == '{' && t.back() == '}') j += ",\"lang\":{\"" + g_uiLang + "\":" + t.substr(a) + "}";
    }
    j += "}";
    return j;
}
static void Publish() { if (g_ui && g_uiH > 0) g_ui->Publish(g_uiH, Describe().c_str()); }
static int JInt(const char* ev, const char* key, int def) {
    std::string k = std::string("\"") + key + "\":"; const char* p = strstr(ev, k.c_str()); if (!p) return def; p += k.size();
    if (!strncmp(p, "true", 4)) return 1; if (!strncmp(p, "false", 5)) return 0; return (int)atof(p);
}
static std::string JStr(const char* ev, const char* key) {
    std::string k = std::string("\"") + key + "\":\""; const char* p = strstr(ev, k.c_str()); if (!p) return ""; p += k.size();
    const char* e = strchr(p, '"'); return e ? std::string(p, e - p) : "";
}
static void SetupDone(const char* why) {
    if (!g_setup) return;
    g_setup = false; IniSet("setup_done", 1);
    Log("first-start setup: %s (TrackTalk %s)", why, g_cfg.enabled ? "on" : "off");
}
static void OnUiEvent(int, const char* ev, void*) {
    const std::string type = JStr(ev, "type"), id = JStr(ev, "id");
    if (type == "lang") {   // MXB-UI's interface language (asked again by a new page): Describe adds our language file
        std::string c = JStr(ev, "code"); bool ok = c.size() >= 2 && c.size() <= 8; for (char ch : c) if (!((ch >= 'a' && ch <= 'z') || ch == '-')) ok = false;
        if (ok) { g_uiLang = c; g_uiLangSent.clear(); Publish(); }
        return;
    }
    if (type == "press" && id == "setup_done") { SetupDone("done"); g_cfgVer++; Publish(); return; }
    if (type == "press" && id == "setup_again") {   // the setup once more: the same window, the settings stay as they are
        if (!g_setup) { g_setup = true; IniSet("setup_done", 0); Log("first-start setup started again from the settings"); }
        g_cfgVer++; Publish();
        if (g_ui && g_uiH > 0 && g_ui->version >= 2 && g_ui->ShowWindow) g_ui->ShowWindow(g_uiH, "setup");
        return;
    }
    if (type == "close" && g_setup) { SetupDone("window closed"); g_cfgVer++; Publish(); return; }
    std::string rvName;   // (volume per rider: the name of the rider with that number - looked up before g_cfgMx)
    if (type == "set" && id.compare(0, 3, "rv_") == 0) { std::lock_guard<std::mutex> g(g_meMx); auto it = g_names.find(atoi(id.c_str() + 3)); if (it != g_names.end()) rvName = it->second; }
    {
        std::lock_guard<std::mutex> g(g_cfgMx);
        auto set = [&](int& f, const char* k, int v) { f = v; IniSet(k, v); };
        if (type == "set") {
            const int v = JInt(ev, "value", 0);
            if (id == "enabled") set(g_cfg.enabled, "enabled", v ? 1 : 0);
            else if (id == "volume") set(g_cfg.volume, "volume", std::clamp(v, 0, 200));
            else if (id == "mic") set(g_cfg.mic, "mic", std::clamp(v, 0, 200));
            else if (id == "range") set(g_cfg.range, "range", std::clamp(v, kRangeMin, kRangeMax));
            else if (id == "vad") set(g_cfg.vad, "vad", std::clamp(v, 0, 100));
            else if (id == "mode") set(g_cfg.mode, "mode", std::clamp(v, 0, 3));
            else if (id == "mute_all") set(g_cfg.muteAll, "mute_all", v ? 1 : 0);
            else if (id == "talk_unfocused") set(g_cfg.bgTalk, "talk_unfocused", v ? 1 : 0);
            else if (id == "direct") set(g_cfg.direct, "direct", v ? 1 : 0);
            else if (id == "filter") set(g_cfg.filter, "filter", std::clamp(v, 0, 2));
            else if (id == "echo") set(g_cfg.echo, "echo", v ? 1 : 0);
            else if (id == "agc") set(g_cfg.agc, "agc", v ? 1 : 0);
            else if (id == "loop") { g_loop = v != 0; Log("hear yourself %s", v ? "on" : "off"); }
            else if (id == "mic_muted") { set(g_cfg.micMuted, "mic_muted", v ? 1 : 0); Log("microphone %s (settings)", v ? "muted" : "on"); }
            else if (id == "card") set(g_cfg.overlay, "card", std::clamp(v, 0, 2));
            else if (id == "mic_device") {   // index 0 = Windows default, then the devices the engine reported
                std::vector<std::string> devs; { std::lock_guard<std::mutex> g(g_devMx); devs = g_devices; }
                if (v <= 0) g_cfg.micDevice.clear(); else if (v - 1 < (int)devs.size()) g_cfg.micDevice = devs[v - 1];   // (the "not connected" entry: unchanged)
                WritePrivateProfileStringA("voice", "mic_device", g_cfg.micDevice.c_str(), g_ini.c_str());
            }
            else if (id == "list") set(g_cfg.list, "list", v ? 1 : 0);
            else if (id == "list_corner") set(g_cfg.listCorner, "list_corner", std::clamp(v, 0, 3));
            else if (id == "list_size") set(g_cfg.listSize, "list_size", std::clamp(v, 50, 200));
            else if (id.compare(0, 3, "rv_") == 0 && !rvName.empty()) {
                const int pct = std::clamp((v + 5) / 10 * 10, 0, 200);
                if (pct == 100) g_riderVol.erase(rvName); else g_riderVol[rvName] = pct;
                SaveRiderVol();
            }
        } else if (type == "bind" && id == "ptt_key") {   // a key, or a controller button (padbit)
            const int vk = JInt(ev, "vk", 0), pb = JInt(ev, "padbit", 0);
            if (pb > 0 && pb < 65536) set(g_cfg.pttPad, "ptt_pad", pb);
            else if (vk > 0 && vk < 256) { set(g_cfg.ptt, "ptt_key", vk); set(g_cfg.pttPad, "ptt_pad", 0); }
        }
        else if (type == "bind" && id == "mute_key") {
            const int vk = JInt(ev, "vk", 0), pb = JInt(ev, "padbit", 0), md = JInt(ev, "mods", 0) & 7;
            if (pb > 0 && pb < 65536) set(g_cfg.mutePad, "mute_pad", pb);
            else if (vk > 0 && vk < 256) { set(g_cfg.muteKey, "mute_key", vk); set(g_cfg.muteMods, "mute_mods", md); set(g_cfg.mutePad, "mute_pad", 0); }
        }
        else if (type == "bind" && id == "card_key") { const int vk = JInt(ev, "vk", 0); if (vk > 0 && vk < 256) set(g_cfg.overlayKey, "card_key", vk); }
    }
    g_cfgVer++;
    Publish();
}
#include "srvaddr.h"   // (the server's address for the own room request: several servers can share a name)
// the core of MXB-UI is replaceable (updates) - looked up again every few seconds
// an export of MXB-UI's core: of the RUNNING core - after an update in the game the old core stays loaded (stopped) and answered
// "nothing" (the card was drawn by TrackTalk, no voice range in the TAB view until a restart). MXB-UI 1.0.9+ marks the running core
// (MXBUI_CoreActive); with older cores the newest one (loaded last) is taken.
static void* MxbuiExport(const char* name) {
    HMODULE mods[512]; DWORD need = 0; void* last = nullptr;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return nullptr;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 512; i++) {
        void* f = (void*)GetProcAddress(mods[i], name); if (!f) continue;
        auto act = (int (*)())(void*)GetProcAddress(mods[i], "MXBUI_CoreActive");
        if (act) { if (act()) return f; continue; }   // (a stopped core of 1.0.9+: never)
        last = f;
    }
    return last;
}

// MXB-UI says when the player types in the chat / uses one of its views on the track: our keys are ignored then (0 without MXB-UI)
typedef int (*FnKeysBusy)();
static bool KeysBusy() {
    static FnKeysBusy fn = nullptr; static ULONGLONG next = 0;
    if (GetTickCount64() >= next) {
        next = GetTickCount64() + 5000; fn = nullptr;
        fn = (FnKeysBusy)MxbuiExport("MXBUI_KeysBusy");
    }
    return fn && fn() != 0;
}

// ---------------------------------------------------------------- the room: POST /api/voice/join (always our own - MXB-UI has no part in it)
static std::mutex g_tokMx; static std::string g_tok, g_tokKey; static long long g_tokExp = 0; static std::atomic<int> g_joinBusy{0};
static ULONGLONG g_joinNext = 0;
static std::mutex g_joinedMx; static std::string g_joinedHost;   // the API that gave us a room (empty: in none) - for the leave below
static std::string JsonEsc(const std::string& s) { std::string o = "\""; for (unsigned char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += (char)c; } else if (c < 0x20) { char t[8]; snprintf(t, sizeof t, "\\u%04x", c); o += t; } else o += (char)c; } return o + "\""; }
struct JoinJob { std::string host, body, key; };
static DWORD WINAPI JoinWorker(void* p) {
    JoinJob* j = (JoinJob*)p; int status = 0; std::string answer;
    HINTERNET s = WinHttpOpen(L"MXB-TrackTalk/" PV_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = s ? WinHttpConnect(s, U2W(j->host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", L"/api/voice/join", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r) {
        WinHttpSetTimeouts(r, 5000, 8000, 10000, 10000);
        if (WinHttpSendRequest(r, L"Content-Type: application/json\r\n", (DWORD)-1L, (LPVOID)j->body.data(), (DWORD)j->body.size(), (DWORD)j->body.size(), 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD code = 0, sz = sizeof code;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            status = (int)code; char buf[1024]; DWORD got = 0;
            while (WinHttpReadData(r, buf, sizeof buf, &got) && got && answer.size() < 8192) answer.append(buf, got);
        }
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s);
    const std::string tok = JStr(answer.c_str(), "token"); long long exp = 0;
    { const char* e = strstr(answer.c_str(), "\"expires\":"); if (e) exp = atoll(e + 10); }
    if (status == 200 && !tok.empty() && tok.size() < 2048 && exp > 0) {
        std::lock_guard<std::mutex> g(g_tokMx); g_tok = tok; g_tokExp = exp; g_tokKey = j->key;
        Log("room token from the API (own request), valid for %lld s", exp - (long long)time(nullptr));
        std::lock_guard<std::mutex> g2(g_joinedMx); g_joinedHost = j->host;
    } else {
        Log("voice join: HTTP %d %s", status, JStr(answer.c_str(), "error").c_str());
        g_joinNext = GetTickCount64() + (status == 404 || status == 409 ? 30000 : status == 429 ? 30000 : 20000);
    }
    delete j; g_joinBusy = 0; return 0;
}
// Leaving the room: POST /api/voice/leave {"install_id"} - the API frees our race number and stops counting us at once (else after up
// to 10 min). When the room is no longer needed: the server or track was left, TrackTalk was switched off, the game closes. Best
// effort - a failure does no harm. wait: the game closes, wait for it (at most 3 s).
static DWORD WINAPI LeaveWorker(void* p) {
    std::string* host = (std::string*)p; int status = 0;
    const std::string body = "{\"install_id\":\"" + InstallId() + "\"}";
    HINTERNET s = WinHttpOpen(L"MXB-TrackTalk/" PV_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = s ? WinHttpConnect(s, U2W(*host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", L"/api/voice/leave", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r) {
        WinHttpSetTimeouts(r, 2000, 2500, 2500, 2500);
        if (WinHttpSendRequest(r, L"Content-Type: application/json\r\n", (DWORD)-1L, (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD code = 0, sz = sizeof code;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            status = (int)code;
        }
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s);
    Log("voice leave: %s", status == 200 ? "the race number is free again" : status ? ("HTTP " + std::to_string(status)).c_str() : "no answer (the entry runs out by itself)");
    delete host; return 0;
}
static void LeaveRoom(bool wait) {
    std::string host;
    { std::lock_guard<std::mutex> g(g_joinedMx); host.swap(g_joinedHost); }
    if (host.empty()) return;   // (in no room)
    { std::lock_guard<std::mutex> g(g_tokMx); g_tok.clear(); g_tokKey.clear(); g_tokExp = 0; }   // (a new room needs a new join)
    HANDLE h = CreateThread(nullptr, 0, LeaveWorker, new std::string(host), 0, nullptr);
    if (!h) return;
    if (wait) WaitForSingleObject(h, 3000);
    CloseHandle(h);
}
// the game server's address as found by srvaddr.h, for other plugins (TrackTalk_State "server": FPV Drone takes it
// instead of watching the game's packets itself)
static std::mutex g_srvMx; static std::string g_srvAddr; static int g_srvLanPort = 0;
// the room for the page: our own token from the API (TrackTalk leads the voice chat on its own, with or without MXB-UI)
static std::string RoomInfo(const Cfg& c) {
    static ULONGLONG since = 0; static std::string sinceKey;   // (when this server / number was first seen: the wait for its address)
    const ULONGLONG now = GetTickCount64();
    Me me; { std::lock_guard<std::mutex> g(g_meMx); me = g_me; }
    const std::string addr = srvaddr::Current(g_inEvent);   // (the API picks the server by it - by name alone it can be "ambiguous")
    { std::lock_guard<std::mutex> g(g_srvMx); g_srvAddr = addr; g_srvLanPort = srvaddr::Lan() ? srvaddr::LanPort() : 0; }
    const int num = g_ownNum;
    if (me.server.empty() || me.guid.empty() || num <= 0) return "";
    const std::string base = me.server + "|" + me.track + "|" + std::to_string(num) + "|" + me.guid;
    if (base != sinceKey) { sinceKey = base; since = now; }
    const std::string key = base + "|" + addr;
    std::string tok; long long exp;
    { std::lock_guard<std::mutex> g(g_tokMx); if (g_tokKey == key) { tok = g_tok; exp = g_tokExp; } else { tok.clear(); exp = 0; } }
    const long long left = exp - (long long)time(nullptr);
    // (waits up to 10 s for the address - then by the server name (the next try, 15 s later, takes the address if one came);
    // not at all for a server in the own network: no public address will come)
    const bool lan = srvaddr::Lan();
    if ((tok.empty() || left < 120) && (!addr.empty() || lan || now - since >= 10000) && now >= g_joinNext && !g_joinBusy) {
        int z = 0;
        if (g_joinBusy.compare_exchange_strong(z, 1)) {
            g_joinNext = now + 15000;   // (the API takes 4 a minute)
            JoinJob* j = new JoinJob{c.api, "{\"format\":1,\"install_id\":\"" + InstallId() + "\",\"client\":\"tracktalk/" PV_VERSION "\",\"guid\":" + JsonEsc(me.guid) +
                ",\"name\":" + JsonEsc(me.rider) + ",\"num\":" + std::to_string(num) + ",\"server\":{\"name\":" + JsonEsc(me.server) + ",\"track\":" + JsonEsc(me.track) +
                ",\"track_id\":" + JsonEsc(me.trackId) + ",\"addr\":" + (addr.empty() ? std::string("null") : JsonEsc(addr)) +
                // (a server in the own network: its port - the API completes it with our public address; before, LAN servers with a common
                // name got "ambiguous" and never a room)
                (lan && srvaddr::LanPort() > 0 ? ",\"lan_port\":" + std::to_string(srvaddr::LanPort()) : std::string()) + "}}", key};
            HANDLE h = CreateThread(nullptr, 0, JoinWorker, j, 0, nullptr);
            if (h) CloseHandle(h); else { delete j; g_joinBusy = 0; }
        }
    }
    if (tok.empty() || left <= 0) return "";
    return "{\"token\":\"" + tok + "\",\"exp\":" + std::to_string(exp) + "}";
}

// ---------------------------------------------------------------- the game's drawing structures (mxb_api.h, interface 9)
typedef struct { float m_aafPos[4][2]; int m_iSprite; unsigned long m_ulColor; } SPluginQuad_t;
typedef struct { char m_szString[100]; float m_afPos[2]; int m_iFont; float m_fSize; int m_iJustify; unsigned long m_ulColor; } SPluginString_t;
#include "overlay.h"

// ---------------------------------------------------------------- the hidden WebView2 (own thread with a message loop)
template <class I> struct Handler : I {
    LONG rc = 1; IID iid; explicit Handler(const IID& i) : iid(i) {} virtual ~Handler() {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override { if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, iid)) { *o = this; AddRef(); return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&rc); }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&rc); if (!r) delete this; return r; }
};
static const IID kEnvDone = {0x4e8a3389,0xc9d8,0x4bd2,{0xb6,0xb5,0x12,0x4f,0xee,0x6c,0xc1,0x4d}};
static const IID kCtrlDone = {0x6c4819f3,0xc9b7,0x4260,{0x81,0x27,0xc9,0xf5,0xbd,0xe7,0xf6,0x8c}};
static const IID kPermReq = {0x15e1c6a3,0xc72a,0x4df3,{0x91,0xd7,0xd0,0x97,0xfb,0xec,0x6b,0xfd}};
static const IID kMsgRecv = {0x57213f19,0x00e6,0x49fa,{0x8e,0x07,0x89,0x8e,0xa0,0x1e,0xcb,0xd2}};
static const IID kWV3 = {0xa0d6df20,0x3b92,0x416d,{0xaa,0x0c,0x43,0x7a,0x9c,0x72,0x78,0x57}};

static HWND g_wnd = nullptr; static DWORD g_threadId = 0; static HANDLE g_thread = nullptr;
static ICoreWebView2Controller* g_ctrl = nullptr; static ICoreWebView2* g_wv = nullptr; static bool g_ready = false;
static std::atomic<bool> g_quit{false};
static void SetStatus(const std::string& s, int peers, int relayed = 0, int rtt = 0, int loss = 0) {
    bool ch; { std::lock_guard<std::mutex> g(g_stMx); ch = s != g_status || peers != g_peers || relayed != g_relayed || rtt != g_rtt || loss != g_loss; g_status = s; g_peers = peers; g_relayed = relayed; g_rtt = rtt; g_loss = loss; }
    if (ch) { Log("status: %s (%d)", s.c_str(), peers); Publish(); }
}
struct MsgRecv : Handler<ICoreWebView2WebMessageReceivedEventHandler> {
    MsgRecv() : Handler(kMsgRecv) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) override {
        LPWSTR js = nullptr; if (FAILED(a->get_WebMessageAsJson(&js)) || !js) return S_OK;
        const std::string m = W2U(js); CoTaskMemFree(js);
        if (JStr(m.c_str(), "type") == "status") SetStatus(JStr(m.c_str(), "text"), JInt(m.c_str(), "peers", 0), JInt(m.c_str(), "relay", 0), JInt(m.c_str(), "rtt", 0), JInt(m.c_str(), "loss", 0));
        else if (JStr(m.c_str(), "type") == "devices") {   // {"list":["name",...]} - the microphones (names only)
            std::vector<std::string> d; const char* q = strstr(m.c_str(), "\"list\":[");
            if (q) { q += 8; while (*q && *q != ']' && d.size() < 32) { const char* a = strchr(q, '"'); if (!a) break; std::string v; const char* e = a + 1;
                     while (*e && *e != '"') { if (*e == '\\' && e[1]) { e++; } v += *e++; } if (!*e) break; d.push_back(v.substr(0, 120)); q = e + 1; } }
            bool ch; { std::lock_guard<std::mutex> g(g_devMx); ch = d != g_devices; g_devices = d; }
            if (ch) { Log("microphones: %d", (int)d.size()); Publish(); }
        }
        else if (JStr(m.c_str(), "type") == "meter") {
            const int lv = JInt(m.c_str(), "level", -1); const bool o = JInt(m.c_str(), "on", 0) != 0; const std::string err = JStr(m.c_str(), "err");
            bool ch; { std::lock_guard<std::mutex> g(g_stMx); ch = lv != g_meter || o != g_meterOn || err != g_meterErr; g_meterErr = err; }
            g_meter = lv; g_meterOn = o;
            if (ch && g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH)) Publish();
        }
        else if (JStr(m.c_str(), "type") == "hud") {   // {"conn":0..2,"talking":bool,"near":n,"speaking":[num,...]}
            HudState h; h.conn = JInt(m.c_str(), "conn", 0); h.talking = JInt(m.c_str(), "talking", 0) != 0; h.nearby = JInt(m.c_str(), "near", 0);
            const char* sp = strstr(m.c_str(), "\"speaking\":["); if (sp) { sp += 12; while (*sp && *sp != ']' && h.speaking.size() < 16) { if (isdigit((unsigned char)*sp)) { h.speaking.push_back(atoi(sp)); while (isdigit((unsigned char)*sp)) sp++; } else sp++; } }
            const char* hd = strstr(m.c_str(), "\"heard\":[");   // [[num,speaking],...] closest first
            if (hd) { hd += 9; int a = 0, b = 0, st = 1, q = 0; while (h.heard.size() < 12 && (hd = strchr(hd, '[')) && sscanf(hd, "[%d,%d,%d,%d]", &a, &b, &st, &q) >= 2) { h.heard.push_back({a, b != 0, st, q}); st = 1; q = 0; hd++; } }
            {   // the voice room (for the page "Riders")
                std::vector<int> room; const char* rm = strstr(m.c_str(), "\"room\":[");
                if (rm) { rm += 8; while (*rm && *rm != ']' && room.size() < 64) { if (isdigit((unsigned char)*rm)) { room.push_back(atoi(rm)); while (isdigit((unsigned char)*rm)) rm++; } else rm++; } }
                std::sort(room.begin(), room.end());
                std::vector<ApiRider> ar; const char* rr = strstr(m.c_str(), "\"riders\":[");
                if (rr) { rr += 10; int a = 0, b = 0, c2 = 0, d2 = 0; while (ar.size() < 64 && (rr = strchr(rr, '[')) && sscanf(rr, "[%d,%d,%d,%d]", &a, &b, &c2, &d2) == 4) { ar.push_back({a, b, c2, d2}); rr++; } }
                { std::lock_guard<std::mutex> g(g_roomMx); g_apiRiders.swap(ar); }
                g_apiConn = JInt(m.c_str(), "conn", 0); g_apiTalking = JInt(m.c_str(), "talking", 0) != 0;
                bool ch; { std::lock_guard<std::mutex> g(g_roomMx); ch = room != g_room; g_room = room; }
                if (ch && g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH)) Publish();
            }
            std::lock_guard<std::mutex> g(g_hudMx); g_hud = h;
        }
        else if (JStr(m.c_str(), "type") == "log") Log("page: %s", JStr(m.c_str(), "text").c_str());
        else if (JStr(m.c_str(), "type") == "me") {   // the own race number from the voice service (signed in the room token): when the own
            // bike was not found by its position (a rider with a broken position on the server, ghosting) - the TAB map's ring needs it
            const int n = JInt(m.c_str(), "num", 0);
            if (n > 0 && n < 100000 && g_ownNum != n) { if (g_ownNum <= 0) { g_ownNum = n; Log("own race number %d (from the voice service)", n); } else Log("voice service says race number %d, the position says %d - kept %d", n, (int)g_ownNum, (int)g_ownNum); }
        }
        return S_OK;
    }
};
struct PermReq : Handler<ICoreWebView2PermissionRequestedEventHandler> {
    PermReq() : Handler(kPermReq) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) override {
        COREWEBVIEW2_PERMISSION_KIND k; a->get_PermissionKind(&k);
        const bool mic = k == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE;
        a->put_State(mic ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);   // (only the microphone)
        Log("permission %d: %s", (int)k, mic ? "allowed (microphone)" : "denied");
        return S_OK;
    }
};
struct CtrlDone : Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
    CtrlDone() : Handler(kCtrlDone) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* c) override {
        if (FAILED(hr) || !c) { Log("WebView2 controller failed: 0x%08lx", hr); SetStatus("Sound engine could not start (WebView2)", 0); return S_OK; }
        g_ctrl = c; c->AddRef(); c->get_CoreWebView2(&g_wv);
        RECT r = {0, 0, 1, 1}; c->put_Bounds(r); c->put_IsVisible(TRUE);
        EventRegistrationToken t;
        MsgRecv* m = new MsgRecv(); g_wv->add_WebMessageReceived(m, &t); m->Release();
        PermReq* p = new PermReq(); g_wv->add_PermissionRequested(p, &t); p->Release();
        ICoreWebView2_3* w3 = nullptr;
        if (SUCCEEDED(g_wv->QueryInterface(kWV3, (void**)&w3)) && w3) {   // https://tracktalk.local/ = plugins\mxb_tracktalk_data\web\ (a secure origin: microphone allowed)
            w3->SetVirtualHostNameToFolderMapping(L"tracktalk.local", g_webDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
            w3->Release();
        }
        g_wv->Navigate(L"https://tracktalk.local/voice.html");
        g_ready = true; Log("WebView2 ready");
        return S_OK;
    }
};
struct EnvDone : Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
    EnvDone() : Handler(kEnvDone) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (FAILED(hr) || !env) { Log("WebView2 environment failed: 0x%08lx", hr); SetStatus("Sound engine could not start (WebView2 runtime?)", 0); return S_OK; }
        CtrlDone* d = new CtrlDone(); env->CreateCoreWebView2Controller(g_wnd, d); d->Release();
        return S_OK;
    }
};
static std::string OwnName() {   // (the voice service's admin view: reporting abuse) the own entry's name, else the profile's rider name
    std::lock_guard<std::mutex> g(g_meMx); const int n = g_ownNum;
    auto it = g_names.find(n); return it != g_names.end() ? it->second : g_me.rider;
}
// 10 times a second: settings, room token, push-to-talk and positions to the page
static void Tick() {
    Cfg c; { std::lock_guard<std::mutex> g(g_cfgMx); c = g_cfg; }
    CardTick(c);
    if (c.enabled) srvaddr::Start(); else srvaddr::Stop();   // (the sendto watch - the server's address for the room - only while TrackTalk is on)
    if (!g_ready || !g_wv) return;
    // push to talk only while the game window is in front (a key held in another program never opens the microphone)
    const bool away = !c.bgTalk && !GameInFront();   // another program in front: nothing goes out (all microphone modes)
    const bool ptt = c.mode == 0 && !away && (c.pttPad ? PadDown(c.pttPad) : (c.ptt && (GetAsyncKeyState(c.ptt) & 0x8000) != 0 && !KeysBusy()));   // (key or controller button)
    static ULONGLONG nextIni = 0; static FILETIME iniTime = {};   // settings.ini changed by hand (players without MXB-UI): read again
    if (GetTickCount64() >= nextIni) {
        nextIni = GetTickCount64() + 2000; WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExA(g_ini.c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&a.ftLastWriteTime, &iniTime) != 0) {
            const bool first = !iniTime.dwLowDateTime && !iniTime.dwHighDateTime; iniTime = a.ftLastWriteTime;
            if (!first) { LoadCfg(); g_cfgVer++; Publish(); { std::lock_guard<std::mutex> g(g_cfgMx); c = g_cfg; } }
        }
    }
    std::string info = c.enabled && g_inEvent ? RoomInfo(c) : "";
    if (!(c.enabled && g_inEvent)) LeaveRoom(false);   // (the server was left or TrackTalk switched off: the race number is freed at once)
    {   // diagnosis: riding (the game sends the own bike's telemetry - stops in the pause menu / pits), event, room token
        static int was = -1; const ULONGLONG t = g_telAt;
        const int now3 = (t && GetTickCount64() - t < 1000 ? 1 : 0) | (g_inEvent ? 2 : 0) | (info.empty() ? 0 : 4);
        if (now3 != was) { was = now3; Log("diag: telemetry %s, event %s, room token %s, own race number %d", now3 & 1 ? "running" : "stopped", now3 & 2 ? "yes" : "no", now3 & 4 ? "yes" : "no", (int)g_ownNum); }
    }
    if (g_loop && !(g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH))) { g_loop = false; Log("hear yourself off (the settings page was closed)"); }
    // not riding: microphone closed and nothing heard - except while the settings page is open (the microphone test there)
    const bool preview = g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH), idle = !Riding() && !preview;
    { static int wasIdle = -1; if ((int)idle != wasIdle && g_inEvent) { wasIdle = idle; Log("voice %s", idle ? "paused (not riding)" : "on (riding)"); } }
    std::string vols;   // volume per rider, by race number on this server: {"57":40,...}
    {
        std::map<std::string, int> rv; { std::lock_guard<std::mutex> g(g_cfgMx); rv = g_riderVol; }
        if (!rv.empty()) { std::lock_guard<std::mutex> g(g_meMx); for (auto& kv : g_names) { auto v = rv.find(kv.second); if (v != rv.end()) vols += (vols.empty() ? "\"" : ",\"") + std::to_string(kv.first) + "\":" + std::to_string(v->second); } }
    }
    std::string j = "{\"type\":\"tick\",\"cfg\":{\"enabled\":" + std::to_string(c.enabled) + ",\"volume\":" + std::to_string(c.volume) + ",\"mic\":" + std::to_string(c.mic) +
                    ",\"range\":" + std::to_string(c.range) + ",\"mode\":" + std::to_string(c.mode) + ",\"muteAll\":" + std::to_string(c.muteAll || idle ? 1 : 0) + ",\"muted\":" + std::to_string(c.micMuted || away || idle ? 1 : 0) + ",\"idle\":" + std::to_string(idle ? 1 : 0) + ",\"away\":" + std::to_string(away ? 1 : 0) + ",\"filter\":" + std::to_string(c.filter) + ",\"echo\":" + std::to_string(c.echo) + ",\"agc\":" + std::to_string(c.agc) + ",\"vad\":" + std::to_string(c.vad) +
                    ",\"direct\":" + std::to_string(c.direct) + ",\"server\":\"" + Esc(c.server) + "\",\"micDevice\":\"" + Esc(c.micDevice) + "\",\"vols\":{" + vols + "}},\"me\":{\"ver\":\"" PV_VERSION "\",\"name\":\"" + Esc(OwnName()) + "\"},\"preview\":" + (g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH) ? "true" : "false") + ",\"loop\":" + (g_loop ? "true" : "false") + ",\"ptt\":" + (ptt ? "true" : "false") + ",\"inEvent\":" + (g_inEvent ? "true" : "false") + ",\"room\":" + (info.empty() ? "null" : info) + ",\"pos\":[";
    { std::lock_guard<std::mutex> g(g_posMx); char b[160]; bool f = true;
      for (const Pos& p : g_pos) { snprintf(b, sizeof b, "%s[%d,%.2f,%.2f,%.2f,%.1f]", f ? "" : ",", p.num, p.x, p.y, p.z, p.yaw); j += b; f = false; } }
    j += "]}";
    g_wv->PostWebMessageAsJson(U2W(j).c_str());
}
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) { Tick(); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI EngineThread(void*) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = g_self; wc.lpszClassName = L"MXBTrackTalkHost"; RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"MXB TrackTalk", WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr, g_self, nullptr);
    HMODULE l = LoadLibraryW((g_dataFolder + L"WebView2Loader.dll").c_str());
    if (!l) l = LoadLibraryW((g_pluginDir + L"mxb_htmlui_data\\WebView2Loader.dll").c_str());
    if (!l) l = LoadLibraryW((g_pluginDir + L"mxb-ui_data\\WebView2Loader.dll").c_str());   // (MXB-UI 0.11.3 and before)
    typedef HRESULT (STDAPICALLTYPE* FnCreate)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    FnCreate create = l ? (FnCreate)(void*)GetProcAddress(l, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    if (!create) { Log("WebView2Loader.dll missing"); SetStatus("Sound engine missing (WebView2Loader.dll)", 0); }
    else {
        // own browser arguments (a separate data folder = a separate browser, MXB-UI's is not affected); the variable is put back
        wchar_t old[2048] = L""; const DWORD had = GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", old, 2048);
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"--autoplay-policy=no-user-gesture-required --disable-background-timer-throttling --disable-renderer-backgrounding --disable-backgrounding-occluded-windows");
        EnvDone* e = new EnvDone();
        const HRESULT hr = create(nullptr, (g_localDir + L"WebView2").c_str(), nullptr, e); e->Release();
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", had ? old : nullptr);
        Log("starting WebView2: 0x%08lx", hr);
    }
    SetTimer(g_wnd, 1, 100, nullptr);
    MSG msg;
    while (!g_quit && GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    KillTimer(g_wnd, 1);
    g_ready = false;
    if (g_wv) { g_wv->Release(); g_wv = nullptr; }
    if (g_ctrl) { g_ctrl->Close(); g_ctrl->Release(); g_ctrl = nullptr; }
    DestroyWindow(g_wnd); g_wnd = nullptr;
    CoUninitialize();
    return 0;
}

// ---------------------------------------------------------------- the game's plugin interface
extern "C" {
__declspec(dllexport) void TTCore_Init(const wchar_t* pluginDir) { g_loaderDir = pluginDir ? pluginDir : L""; }   // (the loader, before Startup)
__declspec(dllexport) const char* GetModID() { return "mxbikes"; }
__declspec(dllexport) int GetModDataVersion() { return 8; }
__declspec(dllexport) int GetInterfaceVersion() { return 9; }
__declspec(dllexport) int Startup(char* savePath) {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(g_self, p, MAX_PATH);
    g_pluginDir = p; g_pluginDir = g_pluginDir.substr(0, g_pluginDir.find_last_of(L"\\/") + 1);
    if (!g_loaderDir.empty()) g_pluginDir = g_loaderDir;   // (run by the loader)
    // its data folder, named like the plugin (mxb_tracktalk.dlo + mxb_tracktalk_data); the old name until
    // MXB-UI's updater has moved it
    g_dataName = GetFileAttributesW((g_pluginDir + L"mxb_tracktalk_data\\web").c_str()) != INVALID_FILE_ATTRIBUTES || GetFileAttributesW((g_pluginDir + L"tracktalk_data").c_str()) == INVALID_FILE_ATTRIBUTES
               ? "mxb_tracktalk_data" : "tracktalk_data";
    g_dataFolder = g_pluginDir + std::wstring(g_dataName.begin(), g_dataName.end()) + L"\\"; g_webDir = g_dataFolder + L"web";
    PWSTR la = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &la))) { g_localDir = std::wstring(la) + L"\\MXBTrackTalk\\"; CoTaskMemFree(la); }
    CreateDirectoryW(g_localDir.c_str(), nullptr);
    std::string sp = savePath ? savePath : ""; if (!sp.empty() && sp.back() != '\\' && sp.back() != '/') sp += '\\';
    CreateDirectoryA((sp + "tracktalk").c_str(), nullptr);
    g_ini = sp + "tracktalk\\settings.ini";
    WriteDefaults(); LoadCfg(); LoadRiderVol();
    g_setup = IniInt("setup_done", 0) == 0;   // (a settings file without setup_done - a new installation or one from before this key: the setup is shown once, Done sets it)
    g_testNoName = IniInt("test_no_name", 0) != 0;   // (test only: find the own race number by the position, not the name)
    LoadFontAdvances(FN_BOLD, g_dataFolder + L"fonts\\Inter-SemiBold.fnt"); LoadFontAdvances(FN_REG, g_dataFolder + L"fonts\\Inter-Regular.fnt");   // (voice list: exact name widths)
    Log("MXB TrackTalk (proximity voice) %s starting", PV_VERSION);
    if ((g_ui = MXBUI_Load()) != nullptr && (g_uiH = g_ui->Register("tracktalk", "MXB TrackTalk", PV_VERSION, "insane / dmkrtz")) > 0) {
        g_ui->SetCallback(g_uiH, OnUiEvent, nullptr); Publish();
        if (g_setup && g_ui->version >= 2 && g_ui->ShowWindow) { g_ui->ShowWindow(g_uiH, "setup"); Log("first start: the setup window is asked from MXB-UI"); }
    } else { Log("MXB-UI not found - running on its own (settings: %s, room from the API; updates only through MXB-UI)", g_ini.c_str()); }
    // (the game's sendto is watched only while TrackTalk is switched on - see Tick)
    g_quit = false;
    g_thread = CreateThread(nullptr, 0, EngineThread, nullptr, 0, &g_threadId);
    return 0;
}
__declspec(dllexport) void Shutdown() {
    LeaveRoom(true);   // (the game closes: free the race number - at most 3 s)
    g_quit = true;
    if (g_threadId) PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
    if (g_thread) { WaitForSingleObject(g_thread, 3000); CloseHandle(g_thread); g_thread = nullptr; }
    if (g_ui && g_uiH > 0) { g_ui->SetCallback(g_uiH, nullptr, nullptr); g_ui->Unregister(g_uiH); }
    g_ui = nullptr; g_uiH = 0;
    srvaddr::Stop();
    Log("stopped");
}
// SPluginsBikeEvent_t (interface 9): rider name [0], category [344], track ID [444], track name [544], server name [652, 64],
// server type [716], GUID [720] - the own rider and the server, for the room without MXB-UI
__declspec(dllexport) void EventInit(void* data, int size) {
    std::lock_guard<std::mutex> g(g_meMx); g_me = Me();
    if (!data || size < 820) { Log("event: %d bytes (expected 820) - no own room", size); return; }
    const char* d = (const char*)data;
    g_me.rider = Utf8(d, 100); g_me.trackId = Utf8(d + 444, 100); g_me.track = Utf8(d + 544, 100); g_me.server = Utf8(d + 652, 64); g_me.guid = Utf8(d + 720, 100);
    if (g_me.guid.size() != 18 || g_me.guid.compare(0, 2, "FF")) g_me.guid.clear();
    Log("event: %s, %s", g_me.server.empty() ? "offline" : "a multiplayer server", g_me.guid.empty() ? "no GUID" : "GUID known");
}
__declspec(dllexport) void EventDeinit() { std::lock_guard<std::mutex> g(g_meMx); g_me = Me(); }
// SPluginsBikeData_t: world position of the own bike at 24 / 32 (x / z)
__declspec(dllexport) void RunTelemetry(void* data, int size, float, float) {
    if (!data || size < 36) return;
    g_telX = *(const float*)((const char*)data + 24); g_telZ = *(const float*)((const char*)data + 32); g_telAt = GetTickCount64();
}
__declspec(dllexport) void RunStop() { g_telAt = 0; }
// the card without MXB-UI (overlay.h): sprites and fonts from plugins\mxb_tracktalk_data\ (paths are relative to the plugins folder)
__declspec(dllexport) int DrawInit(int* numSprites, char** spriteNames, int* numFonts, char** fontNames) {
    // (relative to the plugins folder - the folder found at the start)
    static const char* kSprites[] = { "corner", "keycap", "circle", "mic", "speaker", "helmet", "ring", "mic-off", "noconn" };
    static const char* kFonts[] = { "Inter-SemiBold", "Inter-Regular" };
    static std::string sp, fn;
    sp.clear(); fn.clear();
    for (const char* n : kSprites) { sp += g_dataName + "\\textures\\" + n + ".tga"; sp += '\0'; }
    for (const char* n : kFonts) { fn += g_dataName + "\\fonts\\" + n + ".fnt"; fn += '\0'; }
    static char sprites[512], fonts[160];
    memcpy(sprites, sp.data(), std::min(sp.size(), sizeof sprites - 1)); memcpy(fonts, fn.data(), std::min(fn.size(), sizeof fonts - 1));
    *numSprites = 9; *spriteNames = sprites; *numFonts = 2; *fontNames = fonts;
    return 0;
}
// _iState (the game): 0 = on the track, 1 = spectating, 2 = replay. In the replay the camera flies over the track - the rider is not
// riding there - also not when spectating (a server's live replay is state 1): badges / card only on the track (they lay over the replay's panels)
__declspec(dllexport) void Draw(int state, int* numQuads, void** quads, int* numStrings, void** strings) {
    static int lastState = -1; if (state != lastState) { lastState = state; Log("draw state %d (%s)", state, state == 0 ? "on the track" : state == 1 ? "spectating" : state == 2 ? "replay" : "?"); }
    if (state != 0) { *numQuads = 0; *quads = nullptr; *numStrings = 0; *strings = nullptr; return; }
    g_rideAt = GetTickCount64();
    BuildDraw();
    *numQuads = (int)g_quads.size(); *quads = g_quads.empty() ? nullptr : g_quads.data();
    *numStrings = (int)g_strs.size(); *strings = g_strs.empty() ? nullptr : g_strs.data();
}
__declspec(dllexport) void RaceEvent(void*, int) { srvaddr::Reset(); g_inEvent = true; g_ownNum = -1; g_cand = -1; g_candHits = 0; { std::lock_guard<std::mutex> g(g_meMx); g_names.clear(); } std::lock_guard<std::mutex> g(g_posMx); g_pos.clear(); }
__declspec(dllexport) void RaceDeinit() { g_inEvent = false; g_ownNum = -1; { std::lock_guard<std::mutex> g(g_meMx); g_names.clear(); } std::lock_guard<std::mutex> g(g_posMx); g_pos.clear(); }
// SPluginsRaceAddEntry_t: race number, name [100] ... / SPluginsRaceRemoveEntry_t: race number
__declspec(dllexport) void RaceAddEntry(void* data, int size) {
    if (!data || size < 104) return;
    { std::lock_guard<std::mutex> g(g_meMx); g_names[*(const int*)data] = Utf8((const char*)data + 4, 100); }
    if (g_ownNum <= 0) NumFromName();
}
__declspec(dllexport) void RaceRemoveEntry(void* data, int size) {
    if (!data || size < 4) return;
    const int n = *(const int*)data; { std::lock_guard<std::mutex> g(g_meMx); g_names.erase(n); }
    if (n == g_ownNum) g_ownNum = -1;
}
// SPluginsRaceTrackPosition_t: race number, x, y, z (meters, y up), yaw (degrees from north), track position, crashed
__declspec(dllexport) void RaceTrackPosition(int n, void* arr, int elem) {
    if (!arr || n <= 0 || elem < 24) return;
    std::lock_guard<std::mutex> g(g_posMx); g_pos.clear();
    for (int i = 0; i < n && i < 128; i++) {
        const char* e = (const char*)arr + (size_t)i * elem; Pos p;
        p.num = *(const int*)e; p.x = *(const float*)(e + 4); p.y = *(const float*)(e + 8); p.z = *(const float*)(e + 12); p.yaw = *(const float*)(e + 16);
        p.crashed = elem >= 28 ? *(const int*)(e + 24) : 0;
        g_pos.push_back(p);
    }
    // the own race number: the rider at the own bike's position (closest < 2 m, the next one > 4 m away), 10 times in a row
    if (g_telAt && GetTickCount64() - g_telAt < 500 && g_pos.size() > 0) {
        int best = -1; float d1 = 1e9f, d2 = 1e9f;
        for (const Pos& q : g_pos) { const float d = std::hypot(q.x - g_telX, q.z - g_telZ); if (d < d1) { d2 = d1; d1 = d; best = q.num; } else if (d < d2) d2 = d; }
        if (best > 0 && d1 < 2.f && d2 > 4.f) {
            if (best == g_cand) g_candHits++; else { g_cand = best; g_candHits = 1; }
            if (g_candHits >= 10 && g_ownNum != best) { g_ownNum = best; Log("own race number %d (by position)", best); }
        }
    }
}
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { g_self = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}

// ---------------------------------------------------------------- the API for other plugins (voice/tracktalk_api.h)
// "TrackTalk should have an API: connected / disconnected, talking, muted, range per user" - e.g. MXBMRP3's map
// can draw each rider's talk radius. Read-only, any thread, no MXB-UI needed: GetProcAddress(GetModuleHandleA("mxb_tracktalk.dlo"),
// "TrackTalk_State"). Writes JSON (UTF-8, 0-terminated) into buf; returns its length, or -(bytes needed) when buf is too small.
extern "C" __declspec(dllexport) int TrackTalk_State(char* buf, int size) {
    Cfg c; { std::lock_guard<std::mutex> g(g_cfgMx); c = g_cfg; }
    std::vector<ApiRider> rs; { std::lock_guard<std::mutex> g(g_roomMx); rs = g_apiRiders; }
    std::map<int, std::string> names; { std::lock_guard<std::mutex> g(g_meMx); names = g_names; }
    const int conn = c.enabled && g_inEvent ? (int)g_apiConn : 0;
    static const char* kConn[] = { "off", "connecting", "connected" };
    std::string j = std::string("{\"api\":1,\"version\":\"" PV_VERSION "\",\"enabled\":") + (c.enabled ? "true" : "false") +
        ",\"conn\":\"" + kConn[std::clamp(conn, 0, 2)] + "\",\"me\":{\"num\":" + std::to_string(g_ownNum > 0 ? (int)g_ownNum : 0) +
        ",\"talking\":" + (conn == 2 && g_apiTalking ? "true" : "false") + ",\"micOff\":" + (!c.enabled || c.mode == 3 || c.micMuted ? "true" : "false") +
        ",\"muteAll\":" + (c.muteAll ? "true" : "false") + ",\"range\":" + std::to_string(c.range) + "}";
    {   // the game server's address (only while TrackTalk is on and in an event: srvaddr.h watches only then)
        std::string a; int lp = 0; { std::lock_guard<std::mutex> g(g_srvMx); a = g_srvAddr; lp = g_srvLanPort; }
        const bool on = c.enabled && g_inEvent;
        j += std::string(",\"server\":{\"watching\":") + (on ? "true" : "false") + ",\"addr\":" + (on && !a.empty() ? JsonEsc(a) : std::string("null")) +
             ",\"lan_port\":" + std::to_string(on ? lp : 0) + "}";
    }
    j += ",\"riders\":[";
    static const char* kStatus[] = { "none", "voice", "micOff", "noLink" };
    bool first = true;
    if (conn == 2) for (const ApiRider& r : rs) {
        auto n = names.find(r.num);
        j += std::string(first ? "" : ",") + "{\"num\":" + std::to_string(r.num) + ",\"name\":" + JsonEsc(n != names.end() ? n->second : "") +
             ",\"status\":\"" + kStatus[std::clamp(r.status, 0, 3)] + "\",\"talking\":" + (r.speaking ? "true" : "false") + ",\"range\":" + std::to_string(r.range) + "}";
        first = false;
    }
    j += "]}";
    if (!buf || size <= (int)j.size()) return -(int)j.size() - 1;
    memcpy(buf, j.c_str(), j.size() + 1);
    return (int)j.size();
}
