<p align="center">
  <img src="docs/images/icon-64.png" alt="XLuna logo" width="88">
</p>

<h1 align="center">XLuna</h1>

<p align="center">
  <strong>Amazon Luna cloud gaming on Xbox 360</strong><br>
  Browse your library, discover games and stream from a native Xbox 360 app.
</p>

<p align="center">
  <a href="https://github.com/Marc-Industries/XLuna/releases/latest">Latest release</a>
  &nbsp;·&nbsp;
  <a href="#getting-started">Getting started</a>
  &nbsp;·&nbsp;
  <a href="#screenshots">Screenshots</a>
  &nbsp;·&nbsp;
  <a href="#building-from-source">Build from source</a>
</p>

<p align="center">
  <img src="docs/Screenshot/e5d1ee7b-46d2-437a-88e9-5605826c0818.png" alt="XLuna Home with featured game and My Library">
</p>

XLuna is a standalone, retail-encrypted `.xex` for modded Xbox 360 consoles. It signs in to Amazon Luna, presents your games in a controller-friendly interface, and streams gameplay using a custom WebRTC client.

> **Hardware status:** Sign-in, library browsing, game launch and streaming have been exercised on an Xbox 360. Trailer previews use a separate decoder path and can be disabled in Settings.

## What you can do

| Discover | Play | Tune |
| --- | --- | --- |
| Browse a featured Home page, My Library and an alphabetized All Games list with genre filters. | Open game pages with metadata, screenshots, similar titles and available play options. | Adjust stream quality, decoder settings, language and server region; view live ping. |
| Search your games and keep titles in your local library. | Use optional HLS/MP4 trailer previews without changing the gameplay video path. | Open the in-game XLuna menu for mouse, keyboard and debug overlays. |

## Screenshots

Follow the flow from discovery to gameplay:

### 1. Home — featured games and your library

The hero banner highlights a recommended title; your saved games and other shelves are just below it.

![Home screen with featured title and My Library](docs/Screenshot/e5d1ee7b-46d2-437a-88e9-5605826c0818.png)

### 2. Focus a title for quick actions

Selecting a tile expands its details and exposes the play and information actions without leaving Home.

![Home screen with an expanded game tile](docs/Screenshot/50671922-fe37-4ce2-a59d-c10b66eaf838.png)

### 3. Browse All Games by category

The left sidebar filters the list by genre; search and the A–Z rail make larger libraries easier to navigate.

![All Games screen with genre sidebar, search and alphabet rail](docs/Screenshot/6837d2db-a7d8-48ca-bbaa-1353d1eb8c91.png)

### 4. Review a game before launching

Game pages bring together the play and library actions, compatibility and release details, metadata, media tabs and similar games.

![Game detail page with metadata and related titles](docs/Screenshot/a91ae07b-77c8-4dc4-b5bc-51e203a99be2.png)

### 5. Open the in-game XLuna menu

Return to the game, enable mouse or keyboard controls, inspect debug options, leave a session running or exit it.

![XLuna in-game menu](docs/Screenshot/9857a834-c0d7-4e5f-9792-330f0a594d0f.png)

### 6. Check the in-game controls

The controls hint explains the shortcuts for opening the XLuna menu and switching to mouse mode.

![In-game controls hint](docs/Screenshot/7dda6ef6-1caa-4f1a-9d0d-8443e7385fe2.png)

### 7. Keep an eye on performance

The compact FPS indicator can be shown without covering much of the game.

![Compact FPS indicator](docs/Screenshot/8c27e422-2995-44d6-8c96-068aeaa35e75.png)

### 8. Inspect detailed stream telemetry

The expanded debug view reports frame rate, RTT, decoder timing, network and audio counters.

![Detailed in-game stream telemetry](docs/Screenshot/cc635ca0-0125-4b28-afa6-4fac7c3afe58.png)

*Game names, logos and game imagery visible in these interface screenshots belong to their respective publishers. Screenshots are included to illustrate XLuna's interface.*

## Getting started

1. Download **XLuna.xex** from the [latest release](https://github.com/Marc-Industries/XLuna/releases/latest).
2. Copy it to a folder on your modded Xbox 360, for example `Hdd1:\Apps\XLuna\XLuna.xex`, then launch it from Aurora or another dashboard.
3. Follow the on-screen Amazon device-code sign-in flow and choose the profile you want to use.
4. Browse Home or All Games, open a title and select **Play**. Use **Add to My Library** on its game page to save it to your personal list.

The updater replaces the XEX that is currently running, including `XLuna.xex`, and keeps the previous executable beside it with an `.old` suffix.

### Aurora artwork

The release also provides `GC584C4E31.asset` (cover) and `IC584C4E31.asset` (icon). Aurora does **not** automatically import release downloads or read these files beside the XEX. After Aurora scans XLuna, its title artwork is stored under `Aurora\Data\GameData\<TitleID>_<ContentID>`; the content ID is assigned by Aurora. Import or copy the assets using Aurora's artwork workflow and the folder associated with the scanned title.

## Controls

| Context | Input | Action |
| --- | --- | --- |
| XLuna menus | D-pad / Left Stick | Navigate |
|  | `A` | Select |
|  | `B` | Back |
| In a game | Hold `Back` for 1.5 s | Open or close the XLuna menu |
|  | `L3` + `R3` | Toggle mouse cursor mode |
| Mouse mode | Left Stick / Right Stick | Move cursor (fast / fine) |
|  | `A` / `B` / `X` | Left / right / middle click |
|  | `Y` | Open the on-screen keyboard |
|  | `Back` + `Start` | Return to gamepad mode |

## Settings and diagnostics

Settings are grouped into **Stream**, **Decoder**, **Account** and **System**. The Stream page includes server selection and live region ping. Trailer previews are optional; turning them off affects automatic previews, while manual trailer playback remains available.

For troubleshooting, add `detailed_log=on` to `game:\settings.txt`, restart XLuna, reproduce the issue and inspect `game:\XLuna.log` (and `game:\XLuna.previous.log`). Detailed Logging is currently hidden from the Settings screen. To receive live log lines on a PC on the same network:

```bat
python tools\loglisten.py
```

## How it works

```text
Amazon Luna APIs
  ├─ Device-code authentication and encrypted local session
  ├─ Catalog, game details and region probes
  └─ Session creation and WebRTC signalling
       ├─ ICE / STUN → DTLS 1.2 → SRTP → H.264 → Direct3D 9
       ├─ SCTP / DCEP → controller, mouse and keyboard input
       └─ Opus audio → XAudio2

Optional trailer preview
  └─ HLS / MP4 → separate FFmpeg decoder → Direct3D 9
```

Gameplay and trailer previews have separate decoding paths. The active backend is selected in `src/backend.cpp`; the current build uses Amazon Luna.

<details>
<summary><strong>Source module map</strong></summary>

| Files | Responsibility |
| --- | --- |
| `src/main.cpp`, `src/backend.*` | Application entry point, render loop and backend selection |
| `src/luna.*`, `src/luna_api.*`, `src/luna_auth_store.*` | Luna sign-in, encrypted session storage, catalog and session lifecycle |
| `src/webrtc.*`, `src/sdp.*`, `src/sctp.*`, `src/luna_input.*` | WebRTC transport, signalling, data channels and controller/input messages |
| `src/video.*`, `src/audio.*`, `src/trailer.*` | Gameplay video, audio and optional trailer playback |
| `src/ui.*`, `src/draw.*`, `src/images.*`, `src/overlay.*` | Direct3D UI, artwork, in-game overlay and menus |
| `src/settings.*`, `src/update.*`, `src/platform.*` | Persistent settings, release updater and Xbox platform helpers |
| `src/http.*`, `src/net.*`, `src/ws.*`, `src/json.*` | Networking, TLS, WebSocket and JSON support |

</details>

## Building from source

### Requirements

- Xbox 360 XDK 21256.3 with the Jul12 TechPreview compiler.
- Python 3, PowerShell, `curl`, `tar` and Git.
- The repository's dependency-fetch/build scripts for mbedTLS, FFmpeg and Opus.

Set `XDK` if the SDK is not installed at the default path in `build.cmd`, then prepare dependencies:

```bat
tools\fetch_deps.cmd
python -I tools\build_ffmpeg.py
python -I tools\build_opus.py
```

Build the executable:

```bat
build.cmd
```

The output is `build\XLuna.xex`. Developer options are disabled by default; set `XLUNA_DEVELOPER_OPTIONS=1` to enable them. The XDK creates a devkit-encrypted XEX unless a local retail conversion tool is available; no retail-key conversion utility is included in the repository.

## Current limitations

- XLuna does not implement a TURN relay; sessions that require relay-only ICE candidates cannot connect.
- Remote cursor images are parsed but not rendered.
- Trailer previews are short, buffered clips; they are optional and isolated from gameplay streaming.
- The Luna backend does not use the legacy store-linking flow.

## License

See [`LICENSE`](LICENSE) for XLuna's license. Third-party dependencies retain their respective licenses.
