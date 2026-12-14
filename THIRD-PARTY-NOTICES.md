# Credits and third-party notices

**MXB TrackTalk** is made by **dmkrtz**. Most of its code and documentation was written together with **Claude**
(Anthropic), used as an AI pair programmer through Claude Code. Copyright (c) 2026 dmkrtz – see [`LICENSE`](LICENSE).

MX Bikes is a game by **PiBoSo**; MXB TrackTalk is an independent plugin, not affiliated with or endorsed by PiBoSo.

## Third-party parts

| Part | Where | Author | Licence |
|---|---|---|---|
| Inter (rasterized to `.fnt` by MXBMRP3) | `data/fonts/` | Rasmus Andersson (rsms.me/inter) | SIL Open Font License 1.1 |
| Microphone, speaker, circle, helmet and no-connection icons (copies of MXBMRP3's icons) | `data/textures/` | Font Awesome Free, Fonticons, Inc. | CC BY 4.0 |
| Font rasterizing and icon set | – | thomas4f – MXBMRP3 (github.com/thomas4f/mxbmrp3) | MIT |
| Layout of the game's plugin interface structures (follow PiBoSo's `mxb_example.c` from the MX Bikes plugin SDK) | `src/tracktalk.cpp` | PiBoSo | the published plugin example of the game |
| WebView2 SDK 1.0.4370.26 (headers, `WebView2Loader.dll`, in `third_party/webview2/` with its licence and source note) | build / `mxb_tracktalk_data\` | Microsoft | BSD 3-Clause |
| MinGW-w64 runtime (libgcc, libstdc++, winpthreads), linked into the plugin files | `tracktalk_core.dll`, `mxb_tracktalk.dlo` | the GCC project, the MinGW-w64 project | GPL 3 with the GCC Runtime Library Exception; MIT (winpthreads) |

The full licence texts: `data/licenses/` - `THIRD_PARTY.txt`, `MXBMRP3-LICENSE.txt` (MIT), `WebView2-LICENSE.txt` and
`WebView2-NOTICE.txt`, `gcc-COPYING.RUNTIME.txt`, `winpthreads-COPYING.txt` (shipped in `mxb_tracktalk_data\licenses\`).