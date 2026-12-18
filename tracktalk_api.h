/* MXB TrackTalk - read-only API for other MX Bikes plugins (api 1, TrackTalk 0.3.1+)
 *
 * What it is for: show the voice chat in your own plugin - e.g. a track map that draws each rider's speaking radius (everybody within a rider's range hears him), marks who is
 * talking, who has the microphone off, who is not connected yet. TrackTalk needs no MXB-UI for this.
 *
 * Usage (any thread, as often as you like - it only copies the current state; once per frame is fine):
 *
 *   #include "tracktalk_api.h"
 *   static TrackTalk_State_t s_tt = nullptr;
 *   if (!s_tt) { HMODULE m = GetModuleHandleA("mxb_tracktalk.dlo"); if (m) s_tt = (TrackTalk_State_t)GetProcAddress(m, "TrackTalk_State"); }
 *   char buf[8192];
 *   int n = s_tt ? s_tt(buf, sizeof buf) : 0;   // n > 0: buf holds 0-terminated UTF-8 JSON; n < 0: too small, -n bytes needed
 *
 * (Look the module up again later if it is not loaded yet - the game loads plugins in its own order.)
 *
 * The JSON:
 *   {
 *     "api": 1,                       // this format; new fields may be added, existing ones keep their meaning
 *     "version": "1.0.0",             // TrackTalk's version
 *     "enabled": true,                // voice chat switched on in TrackTalk's settings
 *     "conn": "connected",            // "off" (disabled / not on a server) | "connecting" | "connected" (in the server's voice room)
 *     "me": {
 *       "num": 12,                    // your race number (0 = unknown yet)
 *       "talking": false,             // you are sending right now (push to talk held / voice activation open / always on)
 *       "micOff": false,              // your microphone is off ("Listen only", muted with Ctrl+M, or voice chat disabled)
 *       "muteAll": false,             // you muted everybody
 *       "range": 50                   // your range in metres: how far your voice goes - riders further away do not hear you
 *     },
 *     "server": {                     // the game server (since 1.0.30; missing in older versions)
 *       "watching": true,             // TrackTalk is on and in an event: it watches the game's packets for the address
 *       "addr": "1.2.3.4:54210",      // the server's public address (null = not known (yet), e.g. the first ~5 s)
 *       "lan_port": 0 },              // > 0: a server in the own network on this port (no public address will come)
 *     "riders": [                     // everybody else in the voice room of this server (empty unless conn is "connected")
 *       { "num": 7,                   // race number - match it with the game's rider data (RaceAddEntry / RaceClassification)
 *         "name": "Rider",            // the name TrackTalk knows ("" if none)
 *         "status": "voice",          // "voice" (connected, microphone on) | "micOff" | "noLink" (in the room, no connection yet)
 *         "talking": true,            // you hear this rider right now (in range and not muted by you)
 *         "range": 50 }               // this rider's range in metres: how far HIS voice goes (0 = not known yet - older TrackTalk on his side)
 *     ]
 *   }
 * Riders without TrackTalk are simply not in the list.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*TrackTalk_State_t)(char* buf, int size);

#ifdef __cplusplus
}
#endif
