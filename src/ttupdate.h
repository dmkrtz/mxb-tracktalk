// MXB TrackTalk's own updates - for players WITHOUT MXB-UI (with MXB-UI, MXB-UI updates TrackTalk: its update package carries it).
// The same channel as MXB-UI (GitHub, release "updates" of dmkrtz/mxb-ui): tracktalk-update.json (Stable) or
// tracktalk-update-preview.json (Preview, settings.ini update_channel=1), each signed (.sig, ECDSA P-256 - the key MXB-UI checks
// with, src/updsig.h), naming tracktalk-update-<version>.zip (its SHA-256 and the core's SHA-256 inside the description).
// A newer version: downloaded, checked, unpacked (Windows' tar.exe) into %LOCALAPPDATA%\MXBTrackTalk\update\, the data folder's
// files copied over plugins\mxb_tracktalk_data\ (a file in use moves aside to .old). The loader sees the new core file and swaps
// it by itself - never during an event. A new loader (mxb_tracktalk.dlo) is used at the next game start.
// Checked 1 min after the start and then every 6 hours; settings.ini auto_update=0 switches it off.
// Included by tracktalk.cpp (Log, U2W, g_* paths, IniInt, PV_VERSION).
#pragma once
#include <winhttp.h>
#include <vector>
#include <string>
#include "updsig.h"   // (src/: SHA-256, the signature, the version numbers)

namespace ttupd {

static const wchar_t kBase[] = L"https://github.com/dmkrtz/mxb-ui/releases/download/updates/";
static HANDLE s_thread = nullptr;
static std::atomic<bool> s_quit{false};
static HINTERNET s_session = nullptr;   // (closed at Shutdown: a running download stops at once)
static std::mutex s_sessMx;

static bool Get(const std::wstring& url, std::vector<unsigned char>& out, size_t maxSize, std::string& err) {
    URL_COMPONENTS u = {}; u.dwStructSize = sizeof u; wchar_t host[256] = {}, path[2048] = {};
    u.lpszHostName = host; u.dwHostNameLength = 255; u.lpszUrlPath = path; u.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) { err = "not https"; return false; }
    HINTERNET s;
    { std::lock_guard<std::mutex> g(s_sessMx); if (s_quit) return false;
      if (!s_session) s_session = WinHttpOpen((L"MXB-TrackTalk/" + U2W(PV_VERSION)).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
      s = s_session; }
    if (!s) { err = "network not available"; return false; }
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    BOOL sent = r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (r && !sent && GetLastError() == ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED) {
        WinHttpSetOption(r, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, WINHTTP_NO_CLIENT_CERT_CONTEXT, 0);
        sent = WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    }
    if (sent && WinHttpReceiveResponse(r, nullptr)) {
        DWORD code = 0, len = sizeof code;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
        if (code != 200) err = "server answered " + std::to_string(code);
        else {
            out.clear(); ok = true; char buf[16384]; DWORD got = 0;
            while (!s_quit && WinHttpReadData(r, buf, sizeof buf, &got) && got) { out.insert(out.end(), buf, buf + got); if (out.size() > maxSize) { ok = false; err = "too large"; break; } }
            if (s_quit) { ok = false; err = "stopped"; }
        }
    } else if (err.empty()) err = "no connection (" + std::to_string(GetLastError()) + ")";
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c);
    return ok;
}
static bool RemoveTree(const std::wstring& dir) {   // only below %LOCALAPPDATA%\MXBTrackTalk\update\, no reparse points
    if (g_localDir.empty() || dir.find(g_localDir + L"update\\") != 0) return false;
    const DWORD a = GetFileAttributesW(dir.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return RemoveDirectoryW(dir.substr(0, dir.size() - 1).c_str()) != FALSE;
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName; if (n == L"." || n == L"..") continue;
            const std::wstring p = dir + n;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) RemoveTree(p + L"\\");
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str());
            else { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(p.c_str()); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(dir.substr(0, dir.size() - 1).c_str()) != FALSE;
}
static bool Extract(const std::wstring& zip, const std::wstring& dir, std::string& err) {   // Windows' tar.exe (bsdtar: no absolute paths, no "..")
    wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring exe = std::wstring(sys) + L"\\tar.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) { err = "tar.exe missing"; return false; }
    std::wstring cmd = L"\"" + exe + L"\" -xf \"" + zip + L"\" -C \"" + dir.substr(0, dir.size() - 1) + L"\"";
    STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    if (!CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { err = "could not start tar.exe"; return false; }
    DWORD w = WaitForSingleObject(pi.hProcess, 120000), code = 1;
    if (w == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code); else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (code != 0) { err = "unpacking failed"; return false; }
    return true;
}
static bool CopyReplace(const std::wstring& from, const std::wstring& to) {
    if (CopyFileW(from.c_str(), to.c_str(), FALSE)) return true;
    const std::wstring old = to + L".old";
    SetFileAttributesW(old.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(old.c_str());
    return MoveFileExW(to.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING) && CopyFileW(from.c_str(), to.c_str(), FALSE);   // (in use: moved aside)
}
static bool CopyTree(const std::wstring& from, const std::wstring& to, int depth) {   // without trailing backslashes
    if (depth > 8) return false;
    const DWORD a = GetFileAttributesW(from.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return CopyReplace(from, to);
    const DWORD t = GetFileAttributesW(to.c_str());
    if (t != INVALID_FILE_ATTRIBUTES && (t & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    CreateDirectoryW(to.c_str(), nullptr);
    bool ok = true; WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        std::wstring n = fd.cFileName; if (n == L"." || n == L"..") continue;
        ok = CopyTree(from + L"\\" + n, to + L"\\" + n, depth + 1) && ok;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}
// one check (and install): true = nothing more to do for now
static void CheckOnce() {
    const bool preview = IniInt("update_channel", 0) == 1;
    const std::wstring name = preview ? L"tracktalk-update-preview.json" : L"tracktalk-update.json";
    std::vector<unsigned char> jb, sb; std::string err;
    if (!Get(kBase + name, jb, 65536, err) || !Get(kBase + name + L".sig", sb, 4096, err)) {
        if (s_quit) return;
        if (err.find("404") != std::string::npos) Log("update: no %s release of TrackTalk yet - nothing to install", preview ? "Preview" : "Stable");
        else Log("update: no answer (%s)", err.c_str());
        return;
    }
    const std::string json(jb.begin(), jb.end()), sig(sb.begin(), sb.end());
    if (!upd::VerifySignature(json.data(), json.size(), sig.c_str())) { Log("update: signature invalid - ignored"); return; }
    const std::string v = upd::JsonStr(json, "version"), file = upd::JsonStr(json, "file"), sha = upd::JsonStr(json, "sha256"), coreSha = upd::JsonStr(json, "core_sha256");
    const long long size = upd::JsonNum(json, "size");
    if (upd::VersionKey(v) <= upd::VersionKey(PV_VERSION)) { Log("update: up to date (%s, channel %s)", PV_VERSION, preview ? "Preview" : "Stable"); return; }
    bool safe = !file.empty() && file.size() < 80; for (char ch : file) if (!(isalnum((unsigned char)ch) || ch == '.' || ch == '-' || ch == '_')) safe = false;
    if (!safe || sha.size() != 64 || coreSha.size() != 64 || size <= 0 || size > (64ll << 20)) { Log("update: description incomplete"); return; }
    Log("update: %s available (installed %s) - downloading", v.c_str(), PV_VERSION);
    std::vector<unsigned char> zip;
    if (!Get(kBase + U2W(file), zip, (size_t)size + 1, err)) { if (!s_quit) Log("update: download failed (%s)", err.c_str()); return; }
    unsigned char h[32];
    if ((long long)zip.size() != size || !upd::Sha256(zip.data(), zip.size(), h) || upd::Hex(h, 32) != sha) { Log("update: download damaged (checksum)"); return; }
    const std::wstring tmp = g_localDir + L"update\\", zf = tmp + L"package.zip", x = tmp + L"files\\";
    RemoveTree(tmp); CreateDirectoryW(tmp.c_str(), nullptr); CreateDirectoryW(x.c_str(), nullptr);
    HANDLE f = CreateFileW(zf.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wr = 0; const bool wrote = f != INVALID_HANDLE_VALUE && WriteFile(f, zip.data(), (DWORD)zip.size(), &wr, nullptr) && wr == zip.size();
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!wrote || !Extract(zf, x, err)) { Log("update: %s", wrote ? err.c_str() : "could not write the package"); RemoveTree(tmp); return; }
    std::string got;
    if (!upd::Sha256FileHex(x + L"mxb_tracktalk_data\\tracktalk_core.dll", got) || got != coreSha) { Log("update: the package's core does not match its description - not installed"); RemoveTree(tmp); return; }
    // the data folder (the new core among it - the loader takes it), then the loader (in use: moved aside, used at the next start)
    const bool okData = CopyTree(x + L"mxb_tracktalk_data", g_dataFolder.substr(0, g_dataFolder.size() - 1), 0);
    bool newLoader = false;
    if (GetFileAttributesW((x + L"mxb_tracktalk.dlo").c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::string a, b; const std::wstring dlo = g_pluginDir + L"mxb_tracktalk.dlo";
        if (upd::Sha256FileHex(x + L"mxb_tracktalk.dlo", a) && (!upd::Sha256FileHex(dlo, b) || a != b)) newLoader = CopyReplace(x + L"mxb_tracktalk.dlo", dlo);
    }
    RemoveTree(tmp);
    Log("update: MXB TrackTalk %s installed%s%s", v.c_str(), okData ? "" : " (some files could not be replaced)",
        newLoader ? " - a new loader: used at the next game start" : " - taken over outside of races, without a restart");
}
static DWORD WINAPI Thread(void*) {
    for (int i = 0; i < 600 && !s_quit; i++) Sleep(100);   // (1 min after the start: the game first)
    while (!s_quit) {
        if (IniInt("auto_update", 1)) CheckOnce();
        for (int i = 0; i < 6 * 36000 && !s_quit; i++) Sleep(100);   // (every 6 hours)
    }
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&Thread, &self);
    FreeLibraryAndExitThread(self, 0);   // (the reference taken in Start: the core may be unloaded now - a swap)
    return 0;
}
// only without MXB-UI (MXB-UI updates TrackTalk itself) and only from the installed core of the plugins folder
static void Start() {
    if (s_thread) return;
    s_quit = false;
    HMODULE self = nullptr;   // (a reference for the thread: the loader's swap must not unload this core while it runs)
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&Thread, &self)) return;
    s_thread = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr);
    if (!s_thread) FreeLibrary(self);
}
static void Stop() {
    s_quit = true;
    { std::lock_guard<std::mutex> g(s_sessMx); if (s_session) { WinHttpCloseHandle(s_session); s_session = nullptr; } }
    if (s_thread) { WaitForSingleObject(s_thread, 5000); CloseHandle(s_thread); s_thread = nullptr; }
}

}  // namespace ttupd
