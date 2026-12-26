# Changelog - MXB TrackTalk

All notable changes, newest first. MXB-UI's update window shows the points of the version it offers.

## 1.0.31 - 2026-12-25
- **Translations**: texts that were still missing in German, French, Spanish, Italian, Portuguese, Russian and Finnish are translated - the on-screen card and list texts (You, Muted, Mic off, riders in range, the hold-key hint) and the messages of the voice service (for example "voice service: disabled", "number in use", "full"); nothing else changes (same protocol as 1.0.30).

## 1.0.30 - 2026-12-18
- **For other plugins**: the state TrackTalk hands to plugins (`TrackTalk_State`) now includes the game server's address (`server`: address, `lan_port`).
- **Voice service** (server side, needs no update): limits on connections and rooms, a connection without a room token is dropped after 15 s, relay credentials are valid 4 hours instead of 12, and the operator can switch voice off centrally (you see "voice service: disabled").

## 1.0.29 - 2026-12-16
- **Troubleshooting**: when the connection to the voice service closes or the service reports an error, TrackTalk writes the reason into its log (code, reason, clean or not), so a problem report shows what happened. Nothing changes in how it connects.

## 1.0.28 - 2026-12-16
- **Private by default**: voice goes only through a relay (Cloudflare Realtime TURN, the voice service's own relay as a second route) - the other riders no longer see your IP address. The relay cannot hear the voice; it stays encrypted from rider to rider.
- **Direct connections (peer to peer)** (General > Connection): an encrypted connection straight to the riders you talk to - a little less delay; as with any direct connection, your IP address can then be visible to the riders you connect to in the connection data (never in the game); a rider who stays on the relay stays hidden. Riders with either setting hear each other. Changing it connects again at once.
- The General page shows how many of your connections go through the relay, and the connection quality (round trip, loss).
- **A poor connection is seen**: a rider whose link loses a lot or lags shows the connection icon in the voice list.
- **Noise guard**: a microphone that stays loud without any pause for 20 s (a fan, a stuck key, music, someone jamming) is held back
  until it was quiet for 2 s - you see "Microphone held back"; a rider who sends such noise is muted for you for 60 s.
- The voice service adds up how much goes through the relays per month (numbers only) - for the operator's relay allowance.

## 1.0.27 - 2026-12-15
- **Own translations**: TrackTalk brings its texts in German, French, Spanish, Italian, Portuguese, Russian and Finnish itself (language files in its data folder) - MXB-UI 1.1.0 and newer shows its settings pages, status line and "About" text in the interface language.

## 1.0.26 - 2026-12-14
- **Own update channel**: TrackTalk's updates come from its own releases, signed with its own key.
- **Setup once more** if your settings are from an older version - your settings stay.
- **Run the setup again**: a new button on the General page.
- Author shown as insane / dmkrtz.

## 1.0.25 - 2026-12-14
- No TrackTalk card for changes made in the settings window (it came up bottom right as soon as the window was closed - the window shows them already).

### Highlights of 1.0 (the state shipped with MXB-UI 1.1.0)
- **Range is the speaker's** (5 - 50 m, default 30 m): it says how far your voice goes, and your voice is sent only to riders in that range.
- **Mute key** Ctrl+M (changeable, also controller buttons), shown as MIC OFF on the card and "Muted" in the voice list.
- **Hear yourself** test, noise filter Off / Normal / Strong, echo cancellation and automatic gain.
- **Off on new installations**, with a setup window in MXB-UI at the first start; without MXB-UI, hold I on the track to switch it on or off.
- **Voice only while riding and with the game in front**: the microphone is closed in the pit, replays and when spectating (the room stays joined), and push to talk, keys and sending work only while the game window is in front (option "Talk while the game is in the background").
- **Works fully on its own**: it finds its voice room itself, also on servers in your own network, connects sooner after joining, frees your race number at once when you leave, and updates only through MXB-UI's update window (without MXB-UI nothing is downloaded by itself).
- **Privacy**: the documentation states what is sent and kept; the voice service's operator sees race number, name and Steam ID only in memory while you are connected, for abuse reports; keys pressed in other programs are not logged, the log is limited, and settings are in `settings.ini`.

## 1.0.24 - 2026-12-14
- The card key (I) and the mute key (Ctrl+M) are read only while the game is in front (they were read first and thrown away); the game's `sendto` is swapped only after the slot was checked to hold `ws2_32`'s real `sendto` - else it is left alone.

## 1.0.23 - 2026-12-14
- The game's `sendto` is watched only while TrackTalk is switched on (before: always); the log is moved aside above 1 MB; the program name in its requests shows the real version. Documentation made complete: what is sent (install id, Steam ID, name, the status line every 10 s, your public IP to the riders in the room and the STUN server), what is kept on disk, that the microphone device stays open (muted) while you are not riding.

## 1.0.22 - 2026-12-14
- The voice chat works only while riding - in the pit menus, a replay or when spectating (also a server's live replay) the microphone is closed and nobody is heard; the room stays joined, so the voice is there at once on the track. The microphone test on the settings page works everywhere.

## 1.0.21 - 2026-12-14
- Replay: no MXB TrackTalk badges / card over it any more - the replay counted as "on the track" (MXB TrackTalk 1.0.21: draws its badges and card only while riding - not in a replay and not when spectating, which is what the live replay on a server is; also without MXB-UI. MXB-UI hides its voice list there too).

## 1.0.20 - 2026-12-13
- Voice range 5-50 m (was 10-100 m), default 30 m; the TAB view, the card and the settings use the same limits.

## 1.0.19 - 2026-12-13
- On a server in your own network (LAN) TrackTalk sends its port; the voice service finds the server by your public address (or gives a LAN room) - before, LAN servers with a common name never got a room ("ambiguous"). A failed room request is retried after 30 s instead of 60 s.

## 1.0.18 - 2026-12-12
- Leaving a server, switching TrackTalk off or closing the game frees your race number in the voice service at once (before: after up to 10 minutes).

## 1.0.17 - 2026-12-12
- Off on a new installation. At its first start MXB-UI opens its setup window in the main menu (after the welcome dialog): what TrackTalk is, switch it on, microphone, how to talk, push-to-talk key, live level, Done. Players who already use it see nothing new. Without MXB-UI: hold the card key (I) on the track for a second to switch it on or off.

## 1.0.16 - 2026-12-12
- Updates only through MXB-UI's update window. Without MXB-UI it no longer downloads or installs anything by itself (its settings keep working: the TrackTalk card with I on the track); a new version then comes from GitHub or mxb-mods.com.

## 1.0.15 - 2026-12-12
- And MXB Runtime Fixes 1.0.4 announce themselves to the update window.

## 1.0.14 - 2026-12-11
- Clear roles: MXB TrackTalk runs the voice chat on its own - MXB TrackTalk 1.0.14 always gets its voice room itself, also with MXB-UI (connected about 10 s after joining, as before). MXB-UI no longer hands out voice tokens (the export MXBUI_VoiceInfo is gone); its Online Services are only for the live server browser, live values and avatars. MXB-UI still shows TrackTalk in its views (riders in voice, talking, range - read from TrackTalk) and the TrackTalk riders per server in the server browser.

## 1.0.13 - 2026-12-11
- A key pressed in another program is no longer written to the log; all settings in a new settings.ini; a missing Stable release is logged as such; the import-table watch on sendto is documented; licence texts of Inter and the MinGW-w64 runtime.

## 1.0.12 - 2026-12-11
- The voice service shows its operator your race number, name and Steam ID again (memory only, while you are connected), so abuse can be reported - besides the settings and connection quality since 1.0.11. The About text and the docs say so.

## 1.0.11 - 2026-12-11
- Your microphone sends only while the game window is in front - in push to talk, voice activation and always on (new option "Talk while the game is in the background", off by default). The voice service gets an anonymous status only: no name, no Steam ID, no race numbers - plugin version, settings, how many links work and their round trip / loss.

## 1.0.10 - 2026-12-11
- Push to talk only while the game window is in front - a key held in another program no longer opens the microphone. The status sent to the voice service no longer lists the riders in your range (it was only shown to its operator; proximity is decided on your PC). The About text and the docs say what the voice service keeps (a short status per rider, in memory).

## 1.0.9 - 2026-12-11
- On a server in your own network it is connected before you reach the pits (about 11 s after Join instead of 33 s) - it waits at most 10 s for a public address, then finds the room by the server name. "No microphone" is logged once instead of ten times a second.

## 1.0.8 - 2026-12-11
- Without MXB-UI it no longer waits 10 s for MXB-UI's voice room - it finds the room itself at once (TrackTalk works on its own; with MXB-UI the settings, the card in your theme and the updates are just more convenient).

## 1.0.7 - 2026-12-11
- On a server in your own network (no public address) it no longer waits 30 s for an address that cannot come - the room is found by the server name at once.

## 1.0.6 - 2026-12-11
- Updates itself when it runs WITHOUT MXB-UI (Stable / Preview: settings.ini update_channel; auto_update=0 switches it off). With MXB-UI, MXB-UI keeps updating it.

## 1.0.5 - 2026-12-11
- After an update installed while the game runs, MXB TrackTalk is part of MXB-UI again at once: its card in your theme (mouse works), the voice range in the TAB view, the room from Online Services. Before, the old MXB-UI (stopped, still loaded) answered TrackTalk until the game was restarted. MXB TrackTalk 1.0.5 finds the running MXB-UI.

## 1.0.4 - 2026-12-11
- Ctrl+M mutes / unmutes your microphone at once - everywhere in the game (pause menu, pits, quick chat). The card shows MIC OFF, the others see your microphone as off. The key can be changed (also Ctrl / Shift / Alt combinations or a controller button): F8 > MXB TrackTalk > Talking.

## 1.0.3 - 2026-12-11
- The range is now the SPEAKER's - it says how far your voice goes. Set 10 m and only riders within 10 m hear you, whatever their own range; you hear another rider while you are within his range. Your voice is only sent to riders within your range.

## 1.0.2 - 2026-12-11
- Your own race number also comes from the voice service - the voice range on the TAB map (ring, Voice range -/+) was missing when your bike was not found by its position (e.g. a rider with a broken position on the server).

## 1.0.1 - 2026-12-11
- Diagnosis in tracktalk.log - every change of what decides whether you are heard (room, connection, microphone, own position, per rider: link, heard, sending) and every 10 s how often the voice activation opened. Race numbers only, no names, no sound.

## 1.0.0 - 2026-12-11
- MXB-UI 1.0.0 and MXB TrackTalk 1.0.0 - the first release with the source code on GitHub: https://github.com/dmkrtz/mxb-ui (MXB TrackTalk: https://github.com/dmkrtz/mxb-tracktalk), source-available licence.
