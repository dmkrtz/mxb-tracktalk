// MXB TrackTalk's "TrackTalk" card (included by tracktalk.cpp after the settings, the race data and the page bridge).
//   - One description (JSON, src/pluginhud.h format) built 10 times a second on the engine thread from settings + voice state.
//   - With MXB-UI (its core exports MXBUI_PluginHud): MXB-UI draws it in the active theme; the export returns 1 -> we draw nothing.
//   - Without MXB-UI (or htmlui.ini plugin_huds=0): drawn here with the game's plugin drawing (DrawInit / Draw): a rounded dark
//     panel, Inter font and Font Awesome icons from plugins\mxb_tracktalk_data\ (licenses there).
//   - When it shows (setting "Card"): Auto = a few seconds after a change, while you talk or someone near speaks;
//     Always; Off. The card key (default I) pins it open / closes it; while pinned, + and - change the range.
//   - The voice list ( mockup, always TrackTalk's own drawing - never MXB-UI): "You - #243" with the microphone
//     (green = sending, red struck through = not sending / listen only) and the riders you hear, closest first; a green ring
//     = speaking. Setting: on / off, corner, size.
#pragma once

struct Heard { int num; bool speaking; int status; int q = 0; };   // status 1 in voice, 2 in voice with the microphone off, 0 no TrackTalk; q: link 0 good, 1 fair, 2 poor
// the status a row shows: a poor link (q 2) shows like "no link" - the connection icon, amber - so a bad connection is seen
static int ShownStatus(const Heard& r) { return r.status == 1 && r.q >= 2 ? 3 : r.status; }
struct HudState { int conn = 0; bool talking = false; int nearby = 0; std::vector<int> speaking; std::vector<Heard> heard; };
static std::mutex g_hudMx; static HudState g_hud;

// what is drawn (engine thread writes, game thread draws)
struct Card {
    bool visible = false; std::string badge; int tone = 0;   // tone: 0 off, 1 warn, 2 on
    int range = 30, rmin = kRangeMin, rmax = kRangeMax; std::string key, keyText; bool keyActive = false; bool keyIsMic = false;
    std::vector<std::string> rows; std::string hint, hint2, hint3;
};
static std::mutex g_cardMx; static Card g_card; static std::atomic<bool> g_uiDraws{false};
static std::atomic<bool> g_uiList{false};   // MXB-UI draws the voice list in HTML (HTML with MXB-UI, own drawing without)
static std::atomic<bool> g_pinned{false};

static std::string JE(const std::string& s) { std::string o = "\""; for (unsigned char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += (char)c; } else if (c < 0x20) continue; else o += (char)c; } return o + "\""; }

typedef int (*FnPluginHud)(const char*, const char*);
static FnPluginHud FindPluginHud() {
    static FnPluginHud fn = nullptr; static ULONGLONG next = 0;
    if (GetTickCount64() >= next) {
        next = GetTickCount64() + 5000; fn = nullptr;
        fn = (FnPluginHud)MxbuiExport("MXBUI_PluginHud");
    }
    return fn;
}
static bool GameInFront() {
    DWORD pid = 0; HWND f = GetForegroundWindow(); if (f) GetWindowThreadProcessId(f, &pid);
    return pid == GetCurrentProcessId();
}
static std::string ShortKey(int vk) { std::string k = KeyName(vk); return k.size() > 10 ? k.substr(0, 10) : k; }

// engine thread, every tick (100 ms)
static void CardTick(const Cfg& c) {
    const ULONGLONG now = GetTickCount64();
    HudState h; { std::lock_guard<std::mutex> g(g_hudMx); h = g_hud; }
    // keys (only while the game window is in front): the card key pins / unpins, + / - change the range while pinned
    static bool keyWas = false; static ULONGLONG nextStep = 0;
    const bool onTrack = g_telAt && now - g_telAt < 1000;   // (riding: in the pit the card cannot show - a press there toggled it unseen)
    const bool front = GameInFront() && onTrack && !KeysBusy();   // (typing "i" in the chat must not toggle the card)
    const bool down = front && c.overlayKey && (GetAsyncKeyState(c.overlayKey) & 0x8000) != 0;   // (a key is read only while the game window is in front)
    const bool keyNow = front && down;
    {   // (diagnosis: the first press after loading the track seemed to be swallowed)
        static bool downWas = false;
        // (only presses while the game is in front are logged - a key pressed in another program is not written anywhere)
        if (down && !downWas && front) Log("card key: pressed - %s, card %s -> %s", g_inEvent ? "in an event" : "no event",
                                  g_pinned ? "pinned" : "not pinned", keyNow && !keyWas && g_inEvent ? (g_pinned ? "unpinned" : "pinned") : "unchanged");
        downWas = down;
    }
    if (keyNow && !keyWas && g_inEvent) g_pinned = !g_pinned;
    {   // held for a second: TrackTalk on / off - the way to switch it on without MXB-UI (it is off on a new installation)
        static ULONGLONG pressAt = 0; static bool longDone = false;
        if (keyNow && !keyWas) { pressAt = now; longDone = false; }
        if (keyNow && !longDone && g_inEvent && now - pressAt >= 1000) {
            longDone = true; g_pinned = true;
            int on; { std::lock_guard<std::mutex> g(g_cfgMx); g_cfg.enabled = !g_cfg.enabled; on = g_cfg.enabled; IniSet("enabled", on); }
            if (g_setup) SetupDone(on ? "switched on with the card key" : "switched off with the card key");
            Log("TrackTalk %s (card key held)", on ? "switched on" : "switched off");
            g_cfgVer++; Publish();
        }
    }
    {   // mute / unmute (Ctrl+M or a pad button): always while the game is in front - also in the pause menu, the pits, while typing
        // (Ctrl+M types nothing), not only on the track
        static bool muteWas = false;
        bool m = false;
        if (c.mutePad) m = PadDown(c.mutePad);
        else if (c.enabled && c.muteKey && GameInFront() && (GetAsyncKeyState(c.muteKey) & 0x8000)) {   // (only while TrackTalk is on and the game window is in front)
            const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0, sh = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0, alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            m = ctrl == ((c.muteMods & 1) != 0) && sh == ((c.muteMods & 2) != 0) && alt == ((c.muteMods & 4) != 0);
        }
        m = m && GameInFront() && c.enabled && c.mode != 3;
        if (m && !muteWas) {
            int now2; { std::lock_guard<std::mutex> g(g_cfgMx); g_cfg.micMuted = !g_cfg.micMuted; now2 = g_cfg.micMuted; IniSet("mic_muted", now2); }
            Log("microphone %s (%s)", now2 ? "muted" : "on", MuteName(c).c_str());
            g_cfgVer++; Publish();
        }
        muteWas = m;
    }
    keyWas = keyNow;
    if (!g_inEvent) g_pinned = false;
    if (g_pinned && front && now >= nextStep) {
        int d = 0;
        if ((GetAsyncKeyState(VK_OEM_PLUS) & 0x8000) || (GetAsyncKeyState(VK_ADD) & 0x8000)) d = 5;
        if ((GetAsyncKeyState(VK_OEM_MINUS) & 0x8000) || (GetAsyncKeyState(VK_SUBTRACT) & 0x8000)) d = -5;
        if (d) {
            { std::lock_guard<std::mutex> g(g_cfgMx); g_cfg.range = std::clamp(g_cfg.range + d, kRangeMin, kRangeMax); IniSet("range", g_cfg.range); }
            g_cfgVer++; Publish(); nextStep = now + 150;
        }
    }
    // when the card shows
    static ULONGLONG showUntil = 0, winAt = 0; static int cfgVerWas = 0, connWas = -1;
    // (changes made in the settings window - MXB-UI's plugin window (F8) with TrackTalk's page - show there already: no card for them,
    // also not right after the window closed; before, the card came up bottom right as soon as the window was closed)
    const bool win = g_ui && g_uiH > 0 && g_ui->IsShown(g_uiH);
    if (win) { winAt = now; showUntil = 0; }
    if (g_cfgVer != cfgVerWas) { cfgVerWas = g_cfgVer; if (!win && now - winAt > 1500) showUntil = now + 4000; }
    (void)connWas;   // (the card is for settings - not when someone talks or the connection changes; "Auto" = after a change of the settings / range)
    // (the voice list shows who talks)
    // another plugin (a drone view) asked for the plugin HUDs to be hidden (MXBUI_HideHuds): no card, no voice list - also without MXB-UI
    static bool hudsHiddenWas = false;
    const bool hudsHidden = MXBUI_HudsHidden() != 0;
    if (hudsHidden != hudsHiddenWas) { hudsHiddenWas = hudsHidden; Log("%s", hudsHidden ? "HUDs hidden by a plugin" : "HUDs shown again"); }
    const bool vis = !hudsHidden && g_inEvent && (g_pinned || (c.overlay == 1) || (c.overlay == 0 && now < showUntil && c.enabled));
    Card k; k.visible = vis; k.range = c.range;
    if (!c.enabled) { k.badge = "OFF"; k.tone = 0; }
    else if (c.micMuted && c.mode != 3) { k.badge = "MIC OFF"; k.tone = 1; }
    else if (h.conn == 2) { k.badge = c.muteAll ? "MUTED" : "ON"; k.tone = c.muteAll ? 1 : 2; }
    else { k.badge = "WAIT"; k.tone = 1; }
    static const char* kModes[] = {"Hold to talk", "Voice activation", "Mic always on", "Listen only"};
    k.keyIsMic = c.mode != 0; k.key = c.mode == 0 ? (c.pttPad ? PttName(c).substr(4) : ShortKey(c.ptt)) : "";   // (a controller button: "A", "LB" ...)
    k.keyActive = h.talking;
    k.keyText = h.talking ? "Talking" : kModes[std::clamp(c.mode, 0, 3)];
    if (c.micMuted && c.mode != 3) { k.keyText = "Muted - " + MuteName(c); k.keyActive = false; }
    {   // who speaks (heard): "#57  Name"
        std::lock_guard<std::mutex> g(g_meMx);
        for (int n : h.speaking) { if (k.rows.size() >= 4) break; auto it = g_names.find(n); k.rows.push_back("#" + std::to_string(n) + "  " + (it != g_names.end() ? it->second : std::string())); }
    }
    if (h.conn == 2 && k.rows.empty() && h.nearby > 0) k.rows.push_back(std::to_string(h.nearby) + (h.nearby == 1 ? " rider" : " riders") + " in range");
    if (g_pinned) k.hint = KeyName(c.overlayKey) + " close  \xc2\xb7  hold " + KeyName(c.overlayKey) + ": " + (c.enabled ? "off" : "on") + "  \xc2\xb7  + / - range" + (g_ui ? "  \xc2\xb7  F8" : "");
    if (g_pinned && !g_ui) { k.hint2 = "Settings: tracktalk\\settings.ini"; k.hint3 = "or get MXB-UI: settings in the game"; }
    // to MXB-UI (it draws in the theme) - or ourselves
    std::string j = std::string("{\"visible\":") + (vis ? "true" : "false") + ",\"title\":\"TrackTalk\",\"icon\":\"mic\",\"badge\":{\"text\":" + JE(k.badge) +
        ",\"tone\":\"" + (k.tone == 2 ? "on" : k.tone == 1 ? "warn" : "off") + "\"},\"slider\":{\"label\":\"Voice range\",\"value\":" + std::to_string(k.range) +
        ",\"min\":" + std::to_string(kRangeMin) + ",\"max\":" + std::to_string(kRangeMax) + ",\"unit\":\"m\"},\"key\":{\"key\":" + JE(k.key) + ",\"vk\":" + std::to_string(c.mode == 0 && !c.pttPad ? c.ptt : 0) + ",\"pad\":\"" + (c.mode == 0 ? PadIcon(c.pttPad) : "") + "\",\"text\":" + JE(k.keyText) + ",\"active\":" + (k.keyActive ? "true" : "false") +
        ",\"icon\":\"" + (k.keyIsMic ? "mic" : "") + "\"},\"rows\":[";
    for (size_t i = 0; i < k.rows.size(); i++) j += std::string(i ? "," : "") + "{\"icon\":\"speaker\",\"text\":" + JE(k.rows[i]) + "}";
    j += "],\"hint\":" + JE(k.hint);
    if (c.enabled && g_ownNum > 0) {   // (MXB-UI: range ring on its TAB map, its "Mic" column: who is in the voice room, who you muted)
        j += ",\"map\":{\"num\":" + std::to_string((int)g_ownNum) + ",\"range\":" + std::to_string(c.range) + ",\"min\":" + std::to_string(kRangeMin) + ",\"max\":" + std::to_string(kRangeMax) + ",\"voice\":[";
        std::vector<int> room; { std::lock_guard<std::mutex> g(g_roomMx); room = g_room; }
        std::map<int, std::string> names; { std::lock_guard<std::mutex> g(g_meMx); names = g_names; }
        std::map<std::string, int> vols; { std::lock_guard<std::mutex> g(g_cfgMx); vols = g_riderVol; }
        for (size_t i = 0; i < room.size(); i++) j += std::string(i ? "," : "") + std::to_string(room[i]);
        j += "],\"muted\":[";
        bool first = true;
        for (auto& kv : names) { auto v = vols.find(kv.second); if (v != vols.end() && v->second == 0) { j += std::string(first ? "" : ",") + std::to_string(kv.first); first = false; } }
        j += "]}";
    }
    j += "}";
    static std::string sent; static ULONGLONG sentAt = 0; static bool uiAt = false;
    FnPluginHud fn = FindPluginHud();
    if (fn && (j != sent || now - sentAt >= 250)) { uiAt = fn("tracktalk", j.c_str()) != 0; sent = j; sentAt = now; }   // (4 times a second: MXB-UI's answer can change without our card changing - TAB opened)   // (1 MXB-UI draws, 2 covered: both = we draw nothing)
    if (!fn) uiAt = false;
    if (uiAt != g_uiDraws) { g_uiDraws = uiAt; Log("card drawn by %s", uiAt ? "MXB-UI (theme) / hidden under a MXB-UI view" : "TrackTalk"); }
    {   // the voice list for MXB-UI (fixed style like the own drawing, in HTML: Steam avatars of MXB-UI riders, sharp text)
        const bool lv = !hudsHidden && c.list && c.enabled && g_inEvent && h.conn == 2;
        std::string l = std::string("{\"visible\":") + (lv ? "true" : "false") + ",\"kind\":\"voicelist\",\"corner\":" + std::to_string(c.listCorner) +
                        ",\"size\":" + std::to_string(c.listSize) + ",\"rows\":[";
        if (lv) {
            const int own = g_ownNum;
            // (you: muted with Ctrl+M / listen only - said in words, the crossed microphone alone looked like "not talking")
            const char* off = c.micMuted && c.mode != 3 ? " \xc2\xb7 Muted" : c.mode == 3 ? " \xc2\xb7 Mic off" : "";
            l += "{\"num\":" + std::to_string(own) + ",\"name\":" + JE("You" + (own > 0 ? std::string(" \xc2\xb7 #") + std::to_string(own) : std::string()) + off) +
                 ",\"self\":true,\"muted\":" + (*off ? "true" : "false") + ",\"speaking\":" + (h.talking ? "true" : "false") + ",\"status\":1}";
            std::lock_guard<std::mutex> g(g_meMx);
            for (auto& r : h.heard) {
                auto it = g_names.find(r.num);
                l += ",{\"num\":" + std::to_string(r.num) + ",\"name\":" + JE(it != g_names.end() && !it->second.empty() ? it->second : "#" + std::to_string(r.num)) +
                     ",\"speaking\":" + (r.speaking ? "true" : "false") + ",\"status\":" + std::to_string(ShownStatus(r)) + (r.q >= 2 ? ",\"poor\":true" : "") + "}";
            }
        }
        l += "]}";
        static std::string lsent; static ULONGLONG lAt = 0; static bool uiL = false;
        if (fn && (l != lsent || (lv && now - lAt >= 1000) || now - lAt >= 250)) { uiL = fn("tracktalk-list", l.c_str()) != 0; lsent = l; lAt = now; }
        if (!fn) uiL = false;
        if (uiL != g_uiList) { g_uiList = uiL; Log("voice list drawn by %s", uiL ? "MXB-UI (HTML) / hidden under a MXB-UI view" : "TrackTalk"); }
    }
    std::lock_guard<std::mutex> g(g_cardMx); g_card = k;
}

// ---------------------------------------------------------------- own drawing (game thread)
enum { SP_CORNER = 1, SP_KEYCAP, SP_CIRCLE, SP_MIC, SP_SPEAKER, SP_HELMET, SP_RING, SP_MICOFF, SP_NOCONN };
enum { FN_BOLD = 1, FN_REG };
static std::vector<SPluginQuad_t> g_quads; static std::vector<SPluginString_t> g_strs;
static float g_aspect = 9.f / 16.f;   // screen height / width (x units per y unit)
static unsigned long RGBA(int r, int g, int b, int a = 255) { return ((unsigned long)a << 24) | ((unsigned long)b << 16) | ((unsigned long)g << 8) | (unsigned long)r; }
static void QuadPts(SPluginQuad_t& q, float x0, float y0, float x1, float y1, int rot) {   // rot: texture top-left to screen TL / TR / BR / BL
    const float P[4][2] = {{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}};   // TL, BL, BR, TR (counter-clockwise)
    static const int start[4] = {0, 3, 2, 1};
    for (int i = 0; i < 4; i++) { q.m_aafPos[i][0] = P[(start[rot & 3] + i) % 4][0]; q.m_aafPos[i][1] = P[(start[rot & 3] + i) % 4][1]; }
}
// px: layout in "pixels" of a 1080 high screen; X converts to screen units (aspect)
static float S(float px) { return px / 1080.f; }
static float X(float px) { return px / 1080.f * g_aspect; }
static void Rect(float x, float y, float w, float h, unsigned long col, int sprite = 0, int rot = 0) {
    SPluginQuad_t q = {}; QuadPts(q, x, y, x + w, y + h, rot); q.m_iSprite = sprite; q.m_ulColor = col; g_quads.push_back(q);
}
static void RoundRect(float x, float y, float w, float h, float rpx, unsigned long col) {   // x, y, w, h in screen units; radius in px
    const float rx = X(rpx), ry = S(rpx);
    Rect(x + rx, y, w - 2 * rx, h, col); Rect(x, y + ry, rx, h - 2 * ry, col); Rect(x + w - rx, y + ry, rx, h - 2 * ry, col);
    Rect(x, y, rx, ry, col, SP_CORNER, 0); Rect(x + w - rx, y, rx, ry, col, SP_CORNER, 1);
    Rect(x + w - rx, y + h - ry, rx, ry, col, SP_CORNER, 2); Rect(x, y + h - ry, rx, ry, col, SP_CORNER, 3);
}
static std::string To1252(const std::string& u) {   // the game's fonts: Windows-1252
    std::wstring w = U2W(u); char b[100] = {};
    WideCharToMultiByte(1252, 0, w.c_str(), (int)w.size(), b, 99, "?", nullptr); return b;
}
static float g_adv[3][256];   // [font][code] advance in font sizes (1 = bold, 2 = regular)
static void LoadFontAdvances(int font, const std::wstring& path) {
    for (int c = 0; c < 256; c++) g_adv[font][c] = 0.55f;   // (fallback: an average width)
    FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return;
    std::vector<unsigned char> d(10508); const size_t n = fread(d.data(), 1, d.size(), f); fclose(f);
    if (n < d.size() || memcmp(d.data(), "FNT\0", 4)) return;
    auto i32 = [&](size_t o) { int32_t v; memcpy(&v, &d[o], 4); return v; };
    const int cell = i32(264); if (cell <= 0) return;
    for (int c = 0; c < 256; c++) { const size_t o = 268 + (size_t)c * 40; const long long a = (long long)i32(o + 4) + i32(o + 8) + i32(o + 12);
        if (a > 0 && a < (long long)cell * 4) g_adv[font][c] = (float)a / (float)cell; }
}
static std::string To1252(const std::string& u);
static float TextPx(const std::string& u, float sizePx, int font) {   // width in layout pixels
    const std::string a = To1252(u); float w = 0;
    for (unsigned char c : a) w += g_adv[font][c];
    return w * sizePx;
}
static void Text(const std::string& s, float x, float y, float sizePx, int font, int justify, unsigned long col) {
    SPluginString_t t = {}; std::string a = To1252(s); strncpy(t.m_szString, a.c_str(), 99);
    t.m_afPos[0] = x; t.m_afPos[1] = y; t.m_iFont = font; t.m_fSize = S(sizePx); t.m_iJustify = justify; t.m_ulColor = col; g_strs.push_back(t);
}
static void Aspect() {   // the game window's shape (every 2 s)
    static ULONGLONG next = 0; if (GetTickCount64() < next) return; next = GetTickCount64() + 2000;
    struct F { HWND best = nullptr; LONG area = 0; } f;
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        DWORD pid = 0; GetWindowThreadProcessId(h, &pid); F* f = (F*)p;
        if (pid == GetCurrentProcessId() && IsWindowVisible(h)) { RECT r; GetClientRect(h, &r); LONG a = (r.right - r.left) * (r.bottom - r.top); if (a > f->area) { f->area = a; f->best = h; } }
        return TRUE; }, (LPARAM)&f);
    if (f.best) { RECT r; GetClientRect(f.best, &r); if (r.right > 0 && r.bottom > 0) g_aspect = (float)r.bottom / (float)r.right; }
}
// the voice list: rows of avatar circle + name pill, in the chosen corner
static void BuildList() {
    Cfg c; { std::lock_guard<std::mutex> g(g_cfgMx); c = g_cfg; }
    HudState h; { std::lock_guard<std::mutex> g(g_hudMx); h = g_hud; }
    if (!c.list || !c.enabled || !g_inEvent || h.conn != 2 || g_uiList || MXBUI_HudsHidden()) return;   // (a plugin hides the HUDs: drone view)
    struct Row { std::string text; bool ring, self; int status; bool muted = false; };
    std::vector<Row> rows;
    const int own = g_ownNum;
    const char* off = c.micMuted && c.mode != 3 ? " \xc2\xb7 Muted" : c.mode == 3 ? " \xc2\xb7 Mic off" : "";
    rows.push_back({"You" + (own > 0 ? std::string(" \xc2\xb7 #") + std::to_string(own) : std::string()) + off, h.talking, true, 1, *off != 0});
    { std::lock_guard<std::mutex> g(g_meMx);
      for (auto& r : h.heard) { auto it = g_names.find(r.num); rows.push_back({it != g_names.end() && !it->second.empty() ? it->second : "#" + std::to_string(r.num), r.speaking, false, ShownStatus(r)}); } }
    const float s = c.listSize / 100.f, rowH = 44 * s, av = 36 * s, fs = 20 * s, m = 40, pillH = 30 * s, icoS = 20 * s;
    const bool right = c.listCorner == 1 || c.listCorner == 3, bottom = c.listCorner >= 2;
    const unsigned long PILL = RGBA(18, 19, 21, 175), TXT = RGBA(235, 235, 235), DIMT = RGBA(150, 150, 150), GREEN = RGBA(124, 214, 60), RED = RGBA(230, 70, 60);
    // each row as wide as its name (measured with the font's glyph advances), the status icon right after the name
    auto cut = [](std::string t) { std::wstring w = U2W(t); if (w.size() > 22) { w = w.substr(0, 21); w += L"\u2026"; } return W2U(w); };
    const float total = rowH * rows.size();
    for (size_t i = 0; i < rows.size(); i++) {
        Row& r = rows[i]; r.text = cut(r.text);
        const int font = r.self ? FN_BOLD : FN_REG;
        const bool dim = !r.self && r.status == 0;   // no TrackTalk: greyed out
        int sp = 0; unsigned long ic = TXT;   // status icon: you = sending / not sending; others: mic off / no TrackTalk
        if (r.self) { sp = r.muted ? SP_MICOFF : SP_MIC; ic = r.muted ? RED : r.ring ? GREEN : DIMT; }   // (talking green, ready grey, muted red)
        else if (r.status == 2) { sp = SP_MICOFF; ic = RED; }
        else if (r.status == 0) { sp = SP_NOCONN; ic = DIMT; }
        else if (r.status == 3) { sp = SP_NOCONN; ic = RGBA(232, 162, 58); }   // in voice, but no WebRTC link (amber)
        const float textW = TextPx(r.text, fs, font), iconW = sp ? 8 * s + icoS : 0;
        const float pillW = av / 2 + 12 * s + textW + iconW + 14 * s;
        const float y = bottom ? 1.f - S(m + total) + S(rowH * i) : S(130 + rowH * i);   // (top: below the game's own notices)
        const float ax = right ? 1.f - X(m + av) : X(m), py0 = y + S((av - pillH) / 2);
        const float pillX = right ? ax + X(av / 2) - X(pillW) : ax + X(av / 2);
        RoundRect(pillX, py0, X(pillW), S(pillH), pillH / 2, PILL);
        Rect(ax, y, X(av), S(av), dim ? RGBA(58, 60, 64) : RGBA(74, 76, 82), SP_CIRCLE);   // (opaque: the pill does not show through)
        Rect(ax + X(av * 0.2f), y + S(av * 0.2f), X(av * 0.6f), S(av * 0.6f), dim ? RGBA(120, 120, 120) : RGBA(205, 205, 205), SP_HELMET);
        if (r.ring) Rect(ax - X(3 * s), y - S(3 * s), X(av + 6 * s), S(av + 6 * s), GREEN, SP_RING);
        const float tx = right ? ax - X(12 * s) : ax + X(av + 12 * s), ty = y + S((av - fs) / 2 - 1);
        Text(r.text, tx, ty, fs, font, right ? 2 : 0, dim ? DIMT : TXT);
        if (sp) {
            const float ix = right ? tx - X(textW + 8 * s + icoS) : tx + X(textW + 8 * s);
            Rect(ix, y + S((av - icoS) / 2), X(icoS), S(icoS), ic, sp);
        }
    }
}
static void BuildDraw() {
    g_quads.clear(); g_strs.clear();
    Aspect();
    BuildList();
    Card k; { std::lock_guard<std::mutex> g(g_cardMx); k = g_card; }
    if (!k.visible || g_uiDraws) return;
    const unsigned long BG = RGBA(22, 23, 25, 236), LINE = RGBA(255, 255, 255, 34), TXT = RGBA(240, 240, 240), DIM = RGBA(150, 150, 150),
                        GREEN = RGBA(124, 214, 60), AMBER = RGBA(232, 162, 58), TRACK = RGBA(110, 110, 110);
    const float W = 400, pad = 22;
    const float rowsH = k.rows.empty() ? 0 : 14 + 30 * (float)k.rows.size(), hintH = (k.hint.empty() ? 0 : 30) + (k.hint2.empty() ? 0 : 24) + (k.hint3.empty() ? 0 : 24);
    const float H = 60 + 1 + 118 + 1 + 66 + rowsH + hintH;
    const float x0 = 1.f - X(28 + W), y0 = 1.f - S(120 + H);
    auto px = [&](float v) { return x0 + X(v); }; auto py = [&](float v) { return y0 + S(v); };
    RoundRect(x0, y0, X(W), S(H), 14, BG);
    // head: mic, title, badge
    Rect(px(pad), py(16), X(28), S(28), k.keyActive ? GREEN : TXT, SP_MIC);
    Text("TrackTalk", px(pad + 40), py(17), 25, FN_BOLD, 0, TXT);
    const unsigned long tc = k.tone == 2 ? GREEN : k.tone == 1 ? AMBER : DIM;
    Text(k.badge, px(W - pad), py(17), 25, FN_BOLD, 2, tc);
    const float bw = 14.f * (float)k.badge.size() + 22;
    Rect(px(W - pad - bw), py(26), X(11), S(11), tc, SP_CIRCLE);
    Rect(px(pad), py(60), X(W - 2 * pad), S(1), LINE);
    // range
    Text("Voice range", px(pad), py(74), 22, FN_REG, 0, TXT);
    Text(std::to_string(k.range) + " m", px(W - pad), py(74), 22, FN_REG, 2, TXT);
    const float tx0 = pad + 10, tx1 = W - pad - 10, ty = 126;
    const float f = std::clamp((float)(k.range - k.rmin) / (float)(k.rmax - k.rmin), 0.f, 1.f), kx = tx0 + (tx1 - tx0) * f;
    Rect(px(tx0), py(ty - 2), X(tx1 - tx0), S(4), TRACK);
    Rect(px(tx0 - 7), py(ty - 7), X(14), S(14), TRACK, SP_CIRCLE); Rect(px(tx1 - 7), py(ty - 7), X(14), S(14), TRACK, SP_CIRCLE);
    Rect(px(kx - 13), py(ty - 13), X(26), S(26), GREEN, SP_CIRCLE);
    if (f > 0.3f) Text(std::to_string(k.rmin) + " m", px(tx0 - 8), py(146), 20, FN_REG, 0, TXT);
    if (f < 0.7f) Text(std::to_string(k.rmax) + " m", px(tx1 + 8), py(146), 20, FN_REG, 2, TXT);
    Text(std::to_string(k.range) + " m", px(kx), py(146), 20, FN_BOLD, 1, GREEN);
    Rect(px(pad), py(179), X(W - 2 * pad), S(1), LINE);
    // push to talk / microphone mode
    const unsigned long kc = k.keyActive ? GREEN : TXT;
    if (k.keyIsMic) Rect(px(pad + 4), py(196), X(32), S(32), kc, SP_MIC);
    else {
        const float kw = (std::max)(40.f, 14.f * (float)k.key.size() + 18);
        if (k.keyActive) RoundRect(px(pad), py(192), X(kw), S(40), 8, GREEN);
        Rect(px(pad), py(192), X(kw), S(40), kc, SP_KEYCAP);
        Text(k.key, px(pad + kw / 2), py(200), 22, FN_BOLD, 1, k.keyActive ? RGBA(17, 17, 17) : TXT);
    }
    Text(k.keyText, px(pad + 72), py(200), 24, FN_REG, 0, kc);
    float y = 246;
    if (!k.rows.empty()) {
        Rect(px(pad), py(y), X(W - 2 * pad), S(1), LINE); y += 12;
        for (auto& r : k.rows) { Rect(px(pad + 2), py(y + 3), X(22), S(22), GREEN, SP_SPEAKER); Text(r, px(pad + 34), py(y + 2), 21, FN_REG, 0, TXT); y += 30; }
    }
    if (!k.hint.empty()) Text(k.hint, px(pad), py(y + 4), 18, FN_REG, 0, DIM);
    if (!k.hint2.empty()) Text(k.hint2, px(pad), py(y + 28), 16, FN_REG, 0, DIM);
    if (!k.hint3.empty()) Text(k.hint3, px(pad), py(y + 52), 16, FN_REG, 0, DIM);
}
