# MXB TrackTalk – Proximity Voice & API

**MXB TrackTalk** is proximity voice chat for MX Bikes: on a multiplayer server you hear the riders near you – the closer,
the louder, and from the direction they are in. It is a game plugin of its own (`plugins\mxb_tracktalk.dlo`); it runs
without MXB-UI, and with MXB-UI its settings appear under **Settings > Plugins** and in the floating plugin window.
TrackTalk has its own download (a ZIP and `MXB-TrackTalk-Setup.exe`); MXB-UI's setup offers it as an option.

**Versions:** this page describes TrackTalk **1.0.31** (1.0.28 and newer behave the same for the voice itself: 1.0.29 only adds log lines, 1.0.30 adds `server` to `TrackTalk_State`, 1.0.31 completes the translations). TrackTalk 1.0.27 and older have no
relay-only mode, no noise guard and no connection quality - they connect the riders directly (peer to peer; a relay is only a fallback when a direct link fails and the voice service offers one), so the riders you talk to can see your IP address. Everything marked
"since 1.0.28" below does not exist there. Updates come through MXB-UI's update window; the channel (Stable or Preview) can be chosen for TrackTalk alone under MXB-UI's Settings > Interface > Updates > **Plugin Updates**.

This page explains how it works and how other plugins can read its state (for example to draw each rider's hearing
radius on a track map).

## How it works

### Positions: from the game, never sent

TrackTalk does **not** send any positions. The game already gives every plugin the positions of all riders on the server
(`RaceTrackPosition`, about ten times a second) through its own netcode. Each TrackTalk client works out every distance
itself from these positions.

### Rooms: one per game server

Everyone with TrackTalk on the same game server is in the same voice room. The room is identified by the server you are
on; TrackTalk gets a signed room token from `servers.mxb-mods.com` itself - with or without MXB-UI. A small
signalling service (`voice.mxb-mods.com`) introduces the riders of a room to each other and keeps a status per rider in memory
while they are connected: race number, name and Steam ID (shown to its operator, so abuse can be reported), plugin
version, microphone mode and settings, how many links work, their round trip and loss. Rider status is kept in memory only (only anonymous relay usage sums - bytes and link seconds per month and day, no rider, room or address - are written to a file on the service); it never
hears any voice.

To know which server you are on (servers can share a name; LAN servers are in no list), TrackTalk watches where the
game sends its UDP packets: it points the `sendto` entry of `mxbikes.exe`'s import table (the entry of `ws2_32.dll`, found by its
name or ordinal) to a function that only notes the destination address and passes every packet on unchanged
(`src/srvaddr.h`; the game is left alone if the entry is not there, and the original is put back when the game closes or when
you switch TrackTalk off). **This happens only while TrackTalk is switched on** (before 1.0.23 it also ran while it was off).
Nothing the game sends is changed or read beyond the address.

### Voice: from rider to rider, encrypted - through a relay by default

Voice goes from rider to rider (WebRTC, Opus, end-to-end encrypted with DTLS-SRTP between the two riders). Since 1.0.28 it goes
**only through a relay (TURN)** unless you allow direct connections: Cloudflare Realtime TURN (the nearest Cloudflare location), or
the voice service's own relay on mxb-mods.com, which is offered as a second route (your PC registers with both relays, so both operators see your IP address - neither can hear the voice). The relay only forwards the encrypted packets - it
cannot hear the voice. **The other riders then see only the relay's address, never your IP address.** The relay's operator
(Cloudflare or mxb-mods.com) sees your IP address, as any server you connect to does.

**Direct connections (peer to peer)** (TrackTalk's settings, General > Connection, or `direct=1` in settings.ini): voice may then also
go over an encrypted connection straight from rider to rider - a little less delay. As with any direct connection, **your public IP
address can then be visible to the riders you talk to** in the connection data (never in the game), and to the STUN server
(`stun.cloudflare.com`, which only tells your PC its public address). Riders with either setting hear each other: a rider who allows
direct connections reaches a relay-only rider through that rider's relay. Your local network addresses are never sent. The settings page
shows how many of your connections go through the relay.

Without any relay offered by the voice service a relay-only rider cannot connect (the log says so); with direct connections a few
strict network combinations could not connect without a relay either - they are shown as "no link".


### What TrackTalk sends and keeps

| Where | What | Why |
|---|---|---|
| `servers.mxb-mods.com` (the room token) | a random **install id** (made by TrackTalk, kept in its settings.ini), plugin version, your **Steam ID (the game GUID)**, rider name, race number, server name / address, track | the room is the server you are on; the token proves who is in it; a leave request with the install id when you leave the server or switch TrackTalk off |
| `voice.mxb-mods.com` (signalling) | the token, WebRTC offers and answers, and a status line on every change (at most once a second, else at least every 10 s): version, rider name, microphone on / off and mode, **whether you are transmitting right now**, range, noise filter, number of links, round trip, loss, relay count, whether direct connections are allowed, and the amounts that went through your relay since the last status (bytes, link seconds) | so the riders find each other; the status is shown to the service's operator with the Steam ID so abuse can be reported; kept in memory only. The relay amounts are only added to monthly and daily totals (no rider, room or address) - the operator watches the relay allowance |
| the relay (Cloudflare Realtime TURN, or mxb-mods.com's own TURN offered as a second route) | your IP address and your voice, encrypted end to end - the relay cannot hear it | so the voice reaches the riders without them seeing your IP address |
| the other riders | your voice (only while you talk and a rider is in range); your public IP address in the connection data **only with "Direct connections" on** (never in the game) | the voice itself |
| nowhere | positions, chat, your PC, files | - |

On your PC: `tracktalk/settings.ini` and `tracktalk/rider_volume.txt` in the game's save folder (the volumes you set per rider - **with the riders' names**), the log
`%LOCALAPPDATA%/MXBTrackTalk/tracktalk.log` (above 1 MB it is moved aside; it also names your microphone), the browser profile and a private copy of the voice core in the same folder.
`server=` and `api=` in settings.ini can point TrackTalk to another service; nothing checks that address, and the token and the identifiers above then go there.

**settings.ini reference** (section `[voice]`, written on the first start with all keys except `server`, `api`, `test_no_name` (add them by hand) and `install_id` (created at the first join), read again while the game runs; MXB-UI's settings page writes the same keys):

| Key | Default | Meaning |
|---|---|---|
| `enabled` | 0 | TrackTalk is off until switched on (setup window / F8, or without MXB-UI hold the card key for a second) |
| `setup_done` | 0 | 1 = the first-start setup was shown |
| `mode` | 0 | 0 push to talk, 1 voice activation, 2 always on, 3 off (listen only) |
| `ptt_key` / `ptt_pad` | 80 (P) / 0 | push to talk: Windows key code / XInput button bit instead (4096 A, 8192 B, 16384 X, 32768 Y, 256 LB, 512 RB) |
| `volume` / `mic` | 100 / 100 | output / microphone level, 0-200 % |
| `range` | 30 | hearing range in metres, 5-50 |
| `vad` | 50 | voice activation threshold, 0-100 (higher = speak louder) |
| `mic_device` | empty | microphone by its Windows name (empty = Windows default) |
| `filter` / `echo` / `agc` | 1 / 1 / 1 | noise filter 0 off, 1 normal, 2 strong (voice band only) / echo cancellation / automatic gain |
| `mute_key` / `mute_mods` / `mute_pad` / `mic_muted` | 77 (M) / 1 (Ctrl) / 0 / 0 | mute the microphone at once: key, modifiers (1 Ctrl, 2 Shift, 4 Alt), controller button; current state |
| `mute_all` | 0 | mute all other riders |
| `talk_unfocused` | 0 | 1 = the microphone may send while another program is in front |
| `direct` | 0 | 1 = also peer-to-peer connections (IP addresses may be visible to each other); 0 = relay only |
| `card` / `card_key` | 0 / 73 (I) | the status card: 0 auto, 1 always, 2 off; key that opens / closes it |
| `list` / `list_corner` / `list_size` | 1 / 0 / 100 | voice list on or off; corner 0 top left, 1 top right, 2 bottom left, 3 bottom right; size 50-200 % |
| `server` / `api` | `wss://voice.mxb-mods.com/ws` / `servers.mxb-mods.com` | signalling service / room token host (see above) |
| `install_id` | made by TrackTalk | random id for the leave request; do not copy it to another PC |
| `test_no_name` | 0 | test only: find the own race number by position, not by name |

**The microphone.** While you are not riding (pits, replay, spectating) TrackTalk **mutes** the microphone track and plays nothing - but the microphone device itself stays open while you
are in a server room, so Windows' microphone indicator stays on. It is released when you leave the server, switch TrackTalk off or choose "Off (listen only)".
Push to talk, the card key (I) and the mute key (Ctrl+M) are read only while the game window is in front (since 1.0.24; push to talk can be allowed in the background with "Talk while the game is in the background").
TrackTalk's browser engine (WebView2, the process tree you see next to the game) is started with the game even while TrackTalk is off - no microphone and no connection until you switch it on.

### Range: who hears whom

- Every rider has a **range** (5–50 m, default 30 m, setting "Range": *riders further away do not hear you*). It is the rider's
  **speaking** radius: everybody within your range hears you – you decide how far your voice goes.
- Each listener sets volume and 3D direction from the game's positions (HRTF panning, linear fade from 3 m out to the
  speaker's range, at least 10 m). Beyond the range a rider is silent.
- The riders tell each other their ranges: you hear a rider while you are within **his** range. **Your voice is only sent
  to riders within your range** (with a margin of 10–20 m so it does not flicker at the edge) – less upload on full
  servers. If a rider's position is not known, your voice goes to him anyway.

### Hitches in the game's positions

If a rider briefly drops out of the game's position data (a hitch of the game's netcode), he is **not muted**: his last
position is kept for up to 1.5 s and carried on with his speed and heading (for at most 0.6 s), then he is gone.
Lost voice packets are covered by WebRTC / Opus (packet loss concealment and jitter buffer).

### Talking

Three microphone modes plus listen-only:

| Mode | What it does |
|---|---|
| Push to talk | Sends while the key is held (default **P**, or a controller button). |
| Voice activation | Sends while you speak: it listens every 10 ms to the speech band only, follows the noise of your room, ignores clicks and knocks, keeps sending through short pauses between words (0.7 s) and starts 0.1 s early, so the first syllable is not cut off. Threshold: "Voice activation level". |
| Always on | Sends all the time. |
| Listen only | Microphone off – you still hear the others. |

In every mode your microphone sends only while the game window is in front: in another program nobody hears you
(you still hear the others). **Talk while the game is in the background** (Settings, Talking) switches that off.

### Noise guard

Speech has pauses. A microphone that stays loud **without any pause for 20 seconds** (a fan, a stuck key, music, someone jamming)
is not sent: TrackTalk holds your microphone back until it was quiet for 2 seconds and shows "Microphone held back" in its status. The same
check runs on every rider you hear: one who sends such noise is muted **for you** for 60 seconds (it does not affect anybody else). It
listens to the level only; nothing is recorded or sent for it.

### Connection quality

Every 10 seconds TrackTalk measures the round trip and the loss of each link. The General page shows how many of your links go through the relay and the
average round trip and the worst link's loss - **good** (under 3 % lost and under 250 ms), **fair** (3 % or 250 ms and more) or **poor** (10 % lost or 500 ms and more). A rider whose link is
poor shows the connection icon (amber) in the voice list, so you know the voice breaks up because of the connection and not because he is silent.

### On screen

- **Voice list** (top left by default): you and the riders you hear, closest first, with a green ring while someone speaks.
- **TrackTalk card** (bottom right): state, range, push-to-talk key – shown when you change something or pin it with the
  card key (default **I**; while pinned **+** / **-** change the range). With MXB-UI it is drawn in your theme.
- **Server browser** (with MXB-UI): a voice badge shows how many riders on a server use TrackTalk.

## Files and updates

| File | What |
|---|---|
| `plugins\mxb_tracktalk.dlo` | The **loader** the game loads at its start. Small and rarely changed. |
| `plugins\mxb_tracktalk_data\tracktalk_core.dll` | The voice chat itself (the **core**). |
| `plugins\mxb_tracktalk_data\web\` | The sound engine (runs in a hidden WebView2). |
| `plugins\mxb_tracktalk_data\lang\` | TrackTalk's own translations (`<language>.json`), read by TrackTalk and handed to MXB-UI for its settings pages. Nothing is sent anywhere. |
| `Documents\PiBoSo\MX Bikes\tracktalk\settings.ini` | Settings (also editable without MXB-UI). |
| `%LOCALAPPDATA%\MXBTrackTalk\tracktalk.log` | Log. |

TrackTalk is **hot-swappable** (since 0.4.0): the loader runs a private copy of the core, so an update can replace the core
while the game runs. A new core is taken over **only in the menus, never during a race** – or at once when the player
installs TrackTalk's update in MXB-UI's update window. Only a new loader needs a game restart (MXB-UI then shows "Restart MX Bikes").

**Off until switched on:** on a new installation TrackTalk is off. With MXB-UI its setup window opens once at the first start
(main menu); later: F8 > MXB TrackTalk. Without MXB-UI: hold the card key (I) on the track for a second - on / off.

**Updates:** with MXB-UI, TrackTalk is offered in MXB-UI's update window (its own line with a tick and its changelog
points). Since 1.0.26 the update description comes from this repository's release `updates`
(`https://github.com/dmkrtz/mxb-tracktalk/releases/download/updates/tracktalk-update(-preview).json` - MXB-UI's channel
Stable / Preview), signed with TrackTalk's **own** key: MXB-UI checks the signature against the public key compiled into
TrackTalk (`MXBUI_UPDATE_INFO` in `src/tracktalk.cpp`) and the ZIP's SHA-256 before it installs anything. 1.0.25 and older
still look at MXB-UI's release `updates` (signed with MXB-UI's key) - it offers them the same version, so they move over.
Since MXB-UI 1.1.3 the channel can be chosen for TrackTalk alone: Settings > Interface > Updates > **Plugin Updates** (Standard, Stable or Preview).
Updates come only through MXB-UI: without MXB-UI TrackTalk never downloads or installs anything by itself - get a new
version from GitHub or mxb-mods.com.

## API for other plugins

TrackTalk exports one function that any MX Bikes plugin can call to read the voice state: who is connected, who is
talking, who has the microphone off, and every rider's range. **Read-only, no MXB-UI needed, callable from any thread.**
Available since TrackTalk 0.3.1 (MXB-UI 0.11.5).

### Finding the function

The function lives in the loader `mxb_tracktalk.dlo`, so it stays valid while the core is swapped. Look it up with
`GetModuleHandleA` – never `LoadLibrary` it yourself. The game loads plugins in its own order, so if TrackTalk is not
there yet, simply try again later (for example once per second, or at `EventInit`).

```cpp
#include <windows.h>
#include "tracktalk_api.h"

static TrackTalk_State_t TrackTalk() {
    static TrackTalk_State_t fn = nullptr;
    static ULONGLONG nextTry = 0;
    if (!fn && GetTickCount64() >= nextTry) {
        nextTry = GetTickCount64() + 1000;
        if (HMODULE m = GetModuleHandleA("mxb_tracktalk.dlo"))
            fn = (TrackTalk_State_t)GetProcAddress(m, "TrackTalk_State");
    }
    return fn;   // nullptr: TrackTalk not installed / not loaded (yet)
}
```

### Calling it

```cpp
int TrackTalk_State(char* buf, int size);
```

- Writes the state as **UTF-8 JSON, 0-terminated** into `buf` and returns its length.
- If `buf` is too small it returns **minus the number of bytes needed** (including the 0) and writes nothing – grow the
  buffer and call again. 8 KB is plenty for a full server.
- It only copies the current state: cheap enough to call once per frame (the values change about ten times a second).
- While a core swap is in progress (a fraction of a second, only in the menus) it answers with `"conn":"off"` and no riders.
- Since 1.0.30 the state also carries `server` (see the table): the game server's address, found from the game's own packets (`srvaddr.h`). Other plugins can use it instead of watching the packets themselves - the FPV Drone's online room does.

```cpp
std::string ReadTrackTalk() {
    TrackTalk_State_t fn = TrackTalk();
    if (!fn) return "";
    std::string buf(8192, '\0');
    int n = fn(&buf[0], (int)buf.size());
    if (n < 0) { buf.assign(-n, '\0'); n = fn(&buf[0], (int)buf.size()); }
    if (n < 0) return "";
    buf.resize(n);
    return buf;
}
```

### The JSON

```json
{
  "api": 1,
  "version": "1.0.0",
  "enabled": true,
  "conn": "connected",
  "me": { "num": 12, "talking": false, "micOff": false, "muteAll": false, "range": 50 },
  "server": { "watching": true, "addr": "203.0.113.5:54200", "lan_port": 0 },
  "riders": [
    { "num": 7,  "name": "Rider A", "status": "voice",  "talking": true,  "range": 50 },
    { "num": 23, "name": "Rider B", "status": "micOff", "talking": false, "range": 30 },
    { "num": 41, "name": "",        "status": "noLink", "talking": false, "range": 0 }
  ]
}
```

| Field | Meaning |
|---|---|
| `api` | Format version (1). New fields may be added later; existing ones keep their meaning. |
| `version` | TrackTalk's version. |
| `enabled` | Voice chat switched on in TrackTalk's settings. |
| `conn` | `"off"` (disabled or not on a multiplayer server), `"connecting"`, `"connected"` (in the server's voice room). |
| `me.num` | Your race number (0 = not known yet). |
| `me.talking` | You are sending right now (push to talk held / voice activation open / always on). |
| `me.micOff` | Your microphone is off ("Listen only", muted with Ctrl+M, or voice chat disabled). |
| `me.muteAll` | You muted everybody. |
| `me.range` | Your range in metres: how far your voice goes – riders further away do not hear you. |
| `server` | 1.0.30 and newer. `watching`: TrackTalk is on and in an event, so it looks at the game's packets; `addr`: the game server's address (`"ip:port"`, `null` until found); `lan_port`: the port of a server in the own network (0 = none). |
| `riders` | Everybody **else** in the voice room (empty unless `conn` is `"connected"`). Riders without TrackTalk are not listed. |
| `riders[].num` | Race number – match it with the game's rider data (`RaceAddEntry`, `RaceClassification`, `RaceTrackPosition`). |
| `riders[].name` | The name TrackTalk knows (`""` if none). |
| `riders[].status` | `"voice"` (connected, microphone on), `"micOff"` (connected, listening only), `"noLink"` (in the room, no voice link yet - or a poor link, shown as in the voice list). |
| `riders[].talking` | You hear this rider talking right now (you are within his range and he is not muted by you). |
| `riders[].range` | This rider's range in metres – how far **his** voice goes (0 = not known yet, e.g. an older TrackTalk on his side). |

### Drawing ranges on a map

Ranges are **speaking** radii. With the positions you already get from the game (`RaceTrackPosition`):

- A circle around **you** with `me.range`: everybody inside it hears you.
- A circle around a rider with his `range`: everybody inside it hears **him**. So *you hear him* when your distance to
  him is at most his `range`.
- `talking` is a good trigger for highlighting a rider (for example a pulsing ring), `status` for an icon
  (`micOff` = muted microphone, `noLink` = no working link).

Example: whether rider `r` can hear you (x / z from `RaceTrackPosition`, metres; y is up):

```cpp
bool HearsMe(const Pos& me, const Pos& r, int rRange) {
    const float dx = r.x - me.x, dy = r.y - me.y, dz = r.z - me.z;
    return rRange > 0 && dx * dx + dy * dy + dz * dz <= (float)rRange * rRange;
}
```

### The header

`tracktalk_api.h` – copy it into your project:

```cpp
/* MXB TrackTalk - read-only API for other MX Bikes plugins (api 1, TrackTalk 0.3.1+)
 *   TrackTalk_State_t fn = (TrackTalk_State_t)GetProcAddress(GetModuleHandleA("mxb_tracktalk.dlo"), "TrackTalk_State");
 *   int n = fn(buf, size);   // n > 0: 0-terminated UTF-8 JSON in buf; n < 0: too small, -n bytes needed
 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef int (*TrackTalk_State_t)(char* buf, int size);
#ifdef __cplusplus
}
#endif
```

Questions, ideas or more fields you need: write to us on [mxb-mods.com](https://mxb-mods.com/) – the API grows with what
plugin authors use.
