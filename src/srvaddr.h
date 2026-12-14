// The address of the server the game is on - for the room without MXB-UI ("ambiguous must be prevented
// without MXB-UI"; the plugin interface gives only the server's name, and several servers can share a name).
// Like MXB-UI's Online Services (src/online.h) it is the public destination the game's own UDP packets go to most - but taken
// from mxbikes.exe's import table (sendto = WS2_32 ordinal 20), not an inline hook: MXB-UI hooks ws2_32!sendto itself, and
// two inline hooks on one function could break each other when one is removed. The import slot is ours alone: the original
// pointer (or MXB-UI's hook behind it) is called as before; Shutdown puts it back if it is still ours.
// Included by tracktalk.cpp. Nothing is sent from here; the address goes only into the own /api/voice/join request.
#pragma once

namespace srvaddr {

typedef int (__stdcall* FnSendTo)(UINT_PTR, const char*, int, int, const void*, int);
static FnSendTo s_orig = nullptr;
static FnSendTo* s_slot = nullptr;
struct Dest { volatile uint32_t ip; volatile uint16_t port; volatile LONG n; };   // ip: as in memory (network order)
static Dest s_dest[32];
static volatile LONG s_nDest = 0;

static void Count(uint32_t ip, uint16_t port) {
    const LONG n = s_nDest < 32 ? s_nDest : 32;
    for (int i = 0; i < n; i++) if (s_dest[i].ip == ip && s_dest[i].port == port) { InterlockedIncrement(&s_dest[i].n); return; }
    if (n < 32) { const LONG k = InterlockedIncrement(&s_nDest) - 1; if (k < 32) { s_dest[k].port = port; s_dest[k].n = 1; s_dest[k].ip = ip; } }
}
static int __stdcall MySendTo(UINT_PTR s, const char* buf, int len, int flags, const void* to, int tolen) {
    if (to && tolen >= 16) {
        const unsigned char* a = (const unsigned char*)to;
        const unsigned short fam = *(const unsigned short*)a;
        const uint16_t port = (uint16_t)((a[2] << 8) | a[3]);
        uint32_t ip = 0;
        if (fam == 2) memcpy(&ip, a + 4, 4);   // AF_INET
        else if (fam == 23 && tolen >= 28) {     // AF_INET6: the game's sockets are dual-stack, IPv4 servers come as ::ffff:a.b.c.d
            const unsigned char* b = a + 8; bool mapped = b[10] == 0xff && b[11] == 0xff;
            for (int k = 0; k < 10; k++) if (b[k]) mapped = false;
            if (mapped) memcpy(&ip, b + 12, 4);
        }
        if (ip) Count(ip, port);
    }
    return s_orig(s, buf, len, flags, to, tolen);
}
// the import slot of WS2_32 ordinal 20 (sendto) in mxbikes.exe
static FnSendTo* FindSlot() {
    unsigned char* base = (unsigned char*)GetModuleHandleW(nullptr); if (!base) return nullptr;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base; if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + dos->e_lfanew); if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (const IMAGE_IMPORT_DESCRIPTOR* d = (const IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char*)(base + d->Name), "ws2_32.dll") != 0 || !d->OriginalFirstThunk) continue;
        const IMAGE_THUNK_DATA* ilt = (const IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA* iat = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (int i = 0; ilt[i].u1.AddressOfData && i < 512; i++) {
            const bool byOrd = IMAGE_SNAP_BY_ORDINAL(ilt[i].u1.Ordinal);
            if ((byOrd && IMAGE_ORDINAL(ilt[i].u1.Ordinal) == 20) ||
                (!byOrd && strcmp((const char*)((const IMAGE_IMPORT_BY_NAME*)(base + ilt[i].u1.AddressOfData))->Name, "sendto") == 0))
            {   // the slot must really hold ws2_32's sendto (checked against the module's own export) - anything else: left alone
                HMODULE ws = GetModuleHandleW(L"ws2_32.dll");
                const void* real = ws ? (const void*)GetProcAddress(ws, "sendto") : nullptr;
                if (real && (const void*)iat[i].u1.Function == real) return (FnSendTo*)&iat[i].u1.Function;
                return nullptr;
            }
        }
    }
    return nullptr;
}
static bool WriteSlot(FnSendTo* slot, FnSendTo v) {
    DWORD old = 0; if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = v; VirtualProtect(slot, sizeof(void*), old, &old); return true;
}
static bool s_failed = false;   // the import was not found: not looked for again until Stop()
static void Start() {
    if (s_slot || s_failed) return;
    FnSendTo* slot = FindSlot();
    if (!slot || !*slot) { s_failed = true; Log("server address: the game's sendto import was not found - the room only by the server name"); return; }
    s_orig = *slot;
    if (WriteSlot(slot, &MySendTo)) { s_slot = slot; Log("server address: watching the game's UDP destinations (import table)"); }
}
static void Stop() {
    if (s_slot && *s_slot == &MySendTo) WriteSlot(s_slot, s_orig);   // (someone else replaced it after us: leave it, our function stays loaded until exit)
    s_slot = nullptr; s_failed = false;
}
static volatile LONG s_reset = 0;
static void Reset() { s_nDest = 0; InterlockedExchange(&s_reset, 1); }   // a new event (game thread): the server browser's pings filled the table
static bool PublicIp(uint32_t nip, uint16_t port) {
    const unsigned char* b = (const unsigned char*)&nip; const unsigned a0 = b[0], a1 = b[1];
    if ((!a0 && !a1 && !b[2] && !b[3]) || a0 == 10 || a0 == 127 || a0 == 0 || a0 >= 224 || (a0 == 172 && a1 >= 16 && a1 < 32) || (a0 == 192 && a1 == 168) ||
        (a0 == 169 && a1 == 254) || (a0 == 100 && a1 >= 64 && a1 < 128)) return false;
    return port != 53 && port != 54200;   // (DNS, the master server)
}
// a server in the own network (no public address will come: the room is found by the server name at once)
static volatile bool s_lan = false;
static volatile uint16_t s_lanPort = 0;   // its UDP port: from outside the server is "the player's own public address : this port"
static bool Lan() { return s_lan; }
static int LanPort() { return s_lan ? (int)s_lanPort : 0; }
// every 5 s while in an event: the public destination with the most packets (at least 5 in 5 s) = the server; "" = not known (yet)
static std::string Current(bool inEvent) {
    static LONG prev[32] = {}; static ULONGLONG next = 0; static std::string srv; static bool had = false;
    const ULONGLONG now = GetTickCount64();
    if (InterlockedExchange(&s_reset, 0) || inEvent != had) { had = inEvent; memset(prev, 0, sizeof prev); next = now + 5000; srv.clear(); s_lan = false; return srv; }
    if (!inEvent || now < next) return srv;
    next = now + 5000;
    const LONG n = s_nDest < 32 ? s_nDest : 32; LONG best = 0; int bi = -1;
    LONG bestLan = 0; uint16_t lanPort = 0;
    for (int i = 0; i < n; i++) {
        const LONG c = s_dest[i].n, d = c - prev[i]; prev[i] = c;
        if (PublicIp(s_dest[i].ip, s_dest[i].port)) { if (d > best) { best = d; bi = i; } }
        else if (s_dest[i].port != 53 && s_dest[i].port != 54200 && d > bestLan) { bestLan = d; lanPort = s_dest[i].port; }
    }
    // (a server in the own network: 2 packets in 5 s are enough - in the pits the game sends only about one a second)
    if (bi < 0 && bestLan >= 2 && !s_lan) { s_lan = true; s_lanPort = lanPort; Log("server address: a server in the own network (port %u) - the API finds it by the own public address", (unsigned)lanPort); }
    if (bi >= 0 && best >= 5) {
        const unsigned char* b = (const unsigned char*)&s_dest[bi].ip; char t[32];
        snprintf(t, sizeof t, "%u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], (unsigned)s_dest[bi].port);
        if (srv != t) { srv = t; Log("server address: found (busiest public UDP destination of the game)"); }
    }
    return srv;
}

}   // namespace srvaddr
