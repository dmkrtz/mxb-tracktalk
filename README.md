# MXB TrackTalk

Proximity voice chat for **MX Bikes**. On a multiplayer server you hear the riders near you – the closer, the louder, and
from the direction they are in. TrackTalk is a game plugin of its own: it runs with or without
[MXB-UI](https://dmkrtz.github.io/mxb-ui/); with MXB-UI its settings appear in the game's menus and its card is drawn
in the player's theme.

Documentation for players and plugin authors: <https://dmkrtz.github.io/mxb-ui/tracktalk.html>

**Install:** from this repository's [latest release](https://github.com/dmkrtz/mxb-tracktalk/releases/latest) - the ZIP (copy its
`plugins` folder into the game folder) or `MXB-TrackTalk-Setup.exe` (finds the game; MXB-UI and MXB Runtime Fixes are options there,
not ticked for a new installation). Updates come through MXB-UI's update window from this repository's own channel.

## Features

- **3D proximity voice** – volume and direction from the riders' positions (HRTF), per-rider volume, mute all.
- **Microphone modes** – push to talk (key or controller button), voice activation, always on, listen only.
- **Voice activation that keeps up with speech** – speech band only, adapts to room noise, ignores clicks, holds through
  pauses between words, no cut-off first syllable.
- **Noise guard** – a microphone that stays loud for 20 s without a pause (fan, stuck key, jamming) is held back; such a rider is muted for you for 60 s.
- **Connection quality** – the settings show round trip and loss; a rider with a poor link shows the connection icon in the voice list.
- **Private by default** – voice goes from rider to rider, end-to-end encrypted, through a relay (Cloudflare Realtime TURN; the voice service's own relay on mxb-mods.com is offered as a second route - both relay operators can see your IP address, neither can hear the voice): the other riders do not see your IP address. Direct peer-to-peer connections (a little less delay; the address of a rider who allows them is then visible to the riders he connects to, in the connection data, never in the game) are a setting.
- **On screen** – a voice list (who you hear, who speaks) and a status card; drawn by the plugin itself, or by MXB-UI.
- **Hot-swappable** – updates of the voice core are taken over while the game runs (in the menus).
- **API** – other plugins can read who is connected, talking, muted, and every rider's range (`TrackTalk_State`), and, since 1.0.30, the game server's address (`server`).

## How it works

| Part | Source | What it does |
|---|---|---|
| Loader | `src/ttloader.cpp` → `mxb_tracktalk.dlo` | What the game loads (plugin interface 9). Runs a private copy of the core, swaps it for a new one while the game runs (only outside an event, or when the player installs an update), keeps the event / race state for the new core. Exports `TrackTalk_State`. |
| Core | `src/tracktalk.cpp` → `mxb_tracktalk_data\tracktalk_core.dll` | Rider positions and entries from the game, the own rider and server, settings, the room token, the overlay (`src/overlay.h`), the sound engine host (hidden WebView2). |
| Sound engine | `web/voice.js` | Microphone, voice activation, WebRTC between the riders, Web Audio (a panner per rider), position hold for hitches in the game's data. |
| Signalling | `server/signal.js` | Node.js, no dependencies. One room per game server; checks the signed room token and relays the WebRTC handshake. Never carries voice. |

Design decisions and why:

- **Positions are never sent.** The game already gives every plugin all riders' positions; each client computes the
  distances itself. Nothing to sync, nothing to cheat with.
- **Rider to rider through a relay, no voice server.** End-to-end encryption (DTLS-SRTP) between the riders; the relay (TURN)
  only forwards the encrypted packets, so the riders do not see each other's IP addresses. Riders who allow direct connections get a
  little less delay and still reach relay-only riders (through their relay).
- **Range = speaking radius.** Each rider decides how far his voice goes; riders share their ranges, and a voice is only
  sent to riders within the speaker's range (less upload on full servers).
- **A WebView2 sound engine.** WebRTC, Opus, echo cancellation, noise suppression and HRTF audio come from the browser
  engine Windows already has (WebView2) – no native media stack in the plugin.
- **Loader + core.** The game loads plugins only at its start; the split lets the voice chat update without a restart.
- **Rooms by server, signed.** A room is the game server the rider is on; TrackTalk asks the server-list API
  for its token itself - with or without MXB-UI. The signalling service accepts only valid tokens.
- **The server's address from the game's own packets.** `src/srvaddr.h` points the `sendto` entry of the game's import
  table to a function that only notes where packets go and passes each one on unchanged (found by name or ordinal 20 and only used if the slot really holds ws2_32's `sendto`, left alone otherwise, put back when TrackTalk is switched off and at the end) - servers of the same name and LAN servers get the right room. Only while TrackTalk is switched on (since 1.0.23).

## Updates

TrackTalk updates through its own channel, independent of MXB-UI and of every other plugin: the release [`updates`](https://github.com/dmkrtz/mxb-tracktalk/releases/tag/updates) of this repository.

- Stable: <https://github.com/dmkrtz/mxb-tracktalk/releases/download/updates/tracktalk-update.json>
- Preview: <https://github.com/dmkrtz/mxb-tracktalk/releases/download/updates/tracktalk-update-preview.json>

Each description is signed (`.sig`) with TrackTalk's own key; the public key and both addresses are compiled into the plugin (`MXBUI_UPDATE_INFO`, `src/tracktalk.cpp`). MXB-UI's update window reads them (channel per plugin: Settings > Interface > Updates) and installs the ZIP after checking signature, SHA-256 and core hash. The current versions are the `version` in the two files (Preview gets a version first; Stable follows once it has been tested).
Update page: [UPDATES.md](UPDATES.md). Publishing: `tools\Publish-Update.ps1 -Channel preview|stable -Zip <update zip>` (signs, checks the signature against the compiled-in key, uploads; deletes nothing, files of the same name are replaced). Installations of 1.0.25 and older still look at MXB-UI's release `updates` (frozen bridge).

## Services

| Service | Purpose |
|---|---|
| `wss://voice.mxb-mods.com/ws` | Signalling (introduces the riders of a room). Setting `server=`. |
| `https://servers.mxb-mods.com/api/voice/join` | The room token (server name, track, rider, GUID → room) - always TrackTalk's own request. Setting `api=`. |
| Cloudflare Realtime TURN (credentials per rider from the voice service), the voice service's own TURN offered as a second route | The relay that carries the encrypted voice by default. |
| `stun.cloudflare.com` | STUN, to find the public address for direct connections (only when you allow them). |

Privacy: local network addresses are removed from everything exchanged; only the public address the connection needs is
used. The services keep rider and room state in memory only (plus anonymous relay usage sums on disk).

## Repository layout

```
src/            loader (ttloader.cpp), core (tracktalk.cpp), overlay, network watch
web/            sound engine (voice.html, voice.js)
server/         signalling service (signal.js) + tests and service scripts
data/           textures, fonts, third-party licenses (shipped in mxb_tracktalk_data\)
docs/           documentation (published on the MXB-UI website)
tools/          asset tools (sprites)
tracktalk_api.h API header for other plugins
```

## Building

TrackTalk builds on its own: `.\build.ps1` (Windows PowerShell; MinGW-w64 g++ from `-Gxx`, `MXBUI_GXX` or PATH; C++20).
Output: `build\plugins\mxb_tracktalk.dlo` and `build\plugins\mxb_tracktalk_data\`. Releases use winlibs GCC 16.2.0 UCRT
posix-seh r3 - the build is reproducible, so the same source gives the release files byte for byte. The workflow
`.github/workflows/build.yml` runs the same script on GitHub's runners (started by hand on a version tag) and signs the build
provenance: `gh attestation verify mxb_tracktalk.dlo --repo dmkrtz/mxb-tracktalk`. MXB-UI's build calls this script, too
(this repository is its `voice\`).

Settings: `Documents\PiBoSo\MX Bikes\tracktalk\settings.ini` (written with all keys on the first start, read again when it
changes). Log: `%LOCALAPPDATA%\MXBTrackTalk\tracktalk.log`.

## Tests

- `node server/test-signal.js` – signalling: rooms, relay, wrong / expired tokens, refresh, leave.
- `node server/test-abuse.js` – the signalling service's abuse protection: connection and room limits, join timeout, the central off switch.
- `node server/test-cf-turn.js` – Cloudflare TURN credentials (a stand-in for its API), our own TURN as a second route, relay usage totals.
- `node server/test-guard.js` – the noise guard's decision (speech with pauses never trips it, 20 s of steady noise does).
- `node server/test-webrtc-live.mjs` – against the real service with two short-lived test tokens (VOICE_TEST_TOKENS): relay ↔ relay, direct ↔ relay.
- `node server/test-webrtc.mjs` – two headless browser pages with a fake microphone: connection, a rider at 20 m heard,
  at 200 m silent.

## Third-party

Inter font, Font Awesome icons, WebView2 – see `data/licenses/THIRD_PARTY.txt`.

## Credits

MXB TrackTalk is made by **dmkrtz**, developed together with **Claude** (Anthropic) as an AI pair programmer.
Third-party parts, their authors and licences: [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).

## Licence

Source-available, not open source: you may read, analyse, review and build this code to verify the releases – see
[`LICENSE`](LICENSE). Copyright (c) 2026 dmkrtz.
