# XLuna

XLuna is a native Amazon Luna cloud-gaming client for modded Xbox 360 consoles, built as a standalone retail-encrypted `.xex` executable.

> **Hardware status:** XLuna has been exercised on a modded Xbox 360 with a live Amazon Luna account, including catalog browsing and game streaming. See [Current Status & Known Limitations](#current-status--known-limitations).

---

## Key Features

- **Amazon device-code sign-in:** Authenticates using the device-code flow (`amazon.it/code` by default, with 14 supported Amazon marketplaces defined in `src/luna_api.cpp`: `it`, `fr`, `de`, `co.uk`, `es`, `pl`, `nl`, `se`, `com.be`, `at`, `pt`, `lu`, `com`, `ca`).
- **Encrypted login persistence:** Session cookies and the refresh token are encrypted with AES-256-GCM (mbedTLS) using a random key wrapped to the console via `XeKeysObfuscate` and stored in `game:\luna_auth.bin`. Plaintext credentials are never written to disk; signing out deletes the file.
- **Catalog and session lifecycle:** Fetches catalog shelves and lazy-loaded widgets, groups games into browsable categories, supports a persistent My Library, looks up game details, measures region latency, and manages session jobs (`createGameSessionJob`, queued/pending polling, cancellation, and termination).
- **Custom lightweight WebRTC stack:** No external WebRTC library. Implements:
  - ICE controlling agent with multi-candidate STUN connectivity checks
  - DTLS 1.2 with `use_srtp` via mbedTLS 2.28.10 LTS (supporting both DTLS client and **server** roles when the remote peer answers `a=setup:active`)
  - SRTP decryption, NACK/RTX retransmission requests, and TWCC feedback
  - SCTP/DCEP data channels: `inputChannel` (stream 1, unordered, partial-reliable with 0 retransmits) and `clientMessageChannel` (stream 3, reliable, ordered)
- **Protobuf data-channel protocol:** Encodes and parses session hello, display request, client info, ping, input-ready, gamepad connection and state reports with loss-tolerant repeats, relative/absolute mouse motion, mouse wheel and buttons, DOM keyboard events, pointer-mode acknowledgements, cursor image metadata, controller rumble (`XInputSetState`), and 16-byte server message header framing.
- **Video and audio playback:** Software H.264 decoding via FFmpeg 1.2 with hand-written Xbox 360 VMX128 acceleration (`vmx/*.c`) and multi-threaded slice decoding, plus stereo Opus 1.5.2 audio playback through XAudio2.
- **Netflix-style interface:** A featured Home hero, horizontal game rows, genre-filterable All Games, dedicated game detail pages, and an account-aware My Library.
- **Trailer previews:** Optional HLS/MP4 previews on Home and game pages use a separate decoder path from game streaming. Automatic previews can be disabled in Settings; manually selected trailers remain available.
- **Native Direct3D 9 interface & overlay:** Custom UI with embedded Outfit and Space Grotesk fonts, selectable English, Portuguese, Spanish, Polish, Italian, and German text, persistent settings (`game:\settings.txt`), in-game mouse cursor mode and on-screen keyboard, detailed telemetry logging (`game:\XLuna.log` plus UDP broadcast on port `47555`), and optional GitHub Releases update checks.

---

## How It Works (Architecture)

```text
Xbox 360 (XLuna.xex)
  |
  |-- [1] HTTPS / TLS (mbedTLS 2.28.10)
  |     Device-code auth -> encrypted session store (AES-256-GCM)
  |     Catalog shelves, game details, region latency probes
  |     createGameSessionJob -> poll until ready -> SDP offer/answer
  |
  |-- [2] Custom WebRTC Transport (src/webrtc.cpp, src/sdp.cpp, src/sctp.cpp)
  |     ICE/STUN (controlling) -> DTLS 1.2 (client or server role) + use_srtp
  |       |-- SRTP media  --> H.264 (FFmpeg + VMX128) --> Direct3D 9
  |       |               --> Opus 1.5.2            --> XAudio2
  |       '-- SCTP / DCEP --> clientMessageChannel (stream 3, reliable ordered)
  |                       --> inputChannel         (stream 1, unordered rexmit=0)
  |
  |-- [3] Optional trailer previews (src/trailer.cpp)
  |     HLS/MP4 -> separate FFmpeg decoder -> Direct3D 9
  |
  '-- [4] Data-Channel Messaging (src/luna_input.cpp)
        Startup: session hello -> display request -> client info -> 1 s ping
        Input:   input-ready -> gamepad / mouse / keyboard (loss-tolerant repeats)
        Server:  16-byte header framing -> rumble, pointer mode, cursor metadata
```

The active backend is selected in `src/backend.cpp` (`ACTIVE_BACKEND = BACKEND_LUNA`).

### Source Module Map

| File(s) | Responsibility |
| --- | --- |
| `src/main.cpp` | Entry point, window/render loop, launch and relaunch handling |
| `src/backend.h`, `src/backend.cpp` | Backend selector (`BACKEND_LUNA` active) |
| `src/luna.h`, `src/luna.cpp` | Luna main flow: auth, catalog, session job lifecycle, streaming loop, input polling, overlay integration |
| `src/luna_api.h`, `src/luna_api.cpp` | Amazon device-code auth, 14-market config, cookie jar, catalog/widget/detail API, region probes, session job and signalling API |
| `src/luna_auth_store.h`, `src/luna_auth_store.cpp` | Encrypted login persistence (`game:\luna_auth.bin`, AES-256-GCM + console-bound `XeKeysObfuscate` key wrapping) |
| `src/luna_input.h`, `src/luna_input.cpp` | Pure protobuf encoders/decoders for `clientMessageChannel` and `inputChannel`, repeat timing rules, 16-byte server header parsing |
| `src/webrtc.h`, `src/webrtc.cpp` | ICE/STUN agent, DTLS 1.2 (client and server roles), SRTP decryption, RTP/RTCP, NACK/RTX, TWCC |
| `src/sdp.h`, `src/sdp.cpp` | SDP offer/answer generation and parsing (ICE candidates, `a=setup`, fingerprints, payloads) |
| `src/sctp.h`, `src/sctp.cpp` | SCTP association over DTLS and DCEP data-channel negotiation |
| `src/video.h`, `src/video.cpp` | H.264 stream assembly and multi-threaded FFmpeg + VMX128 decoding |
| `src/trailer.h`, `src/trailer.cpp` | Optional HLS/MP4 trailer playback, isolated from the game RTP decoder |
| `src/audio.h`, `src/audio.cpp` | Opus 1.5.2 decoding and XAudio2 stereo playback |
| `src/input.h`, `src/input.cpp` | Key definitions, char-to-virtual-key/scancode mapping, mouse button definitions |
| `src/overlay.h`, `src/overlay.cpp` | In-game overlay state machine: mouse cursor mode, on-screen keyboard, menu definitions |
| `src/ui.h`, `src/ui.cpp`, `src/draw.h`, `src/draw.cpp`, `src/images.h`, `src/images.cpp`, `src/qr.h`, `src/qr.cpp` | Direct3D 9 UI, rendering helpers, cover art decoding, QR code rendering, embedded font data (`src/ui_fonts.h`) |
| `src/catalog.h`, `src/catalog.cpp` | Shared catalog, game, region, and session types |
| `src/http.h`, `src/http.cpp`, `src/net.h`, `src/net.cpp`, `src/ws.h`, `src/ws.cpp` | Raw socket networking, HTTP/1.1 client, TLS wrapper, WebSocket client |
| `src/json.h`, `src/json.cpp` | Lightweight JSON parser |
| `src/settings.h`, `src/settings.cpp` | Settings load/save (`game:\settings.txt`) and stream configuration |
| `src/update.h`, `src/update.cpp` | Optional GitHub Releases update check and SHA-256 verified updater |
| `src/platform.h`, `src/platform.cpp` | Xbox 360 logging (`game:\XLuna.log` + UDP `47555`), XNet initialization, timing, RNG, file I/O |
| `src/mbedtls_user_config.h`, `src/ca_roots.h` | mbedTLS 2.28.10 configuration and embedded root CA bundle (generated from `certs/` via `tools/gen_roots.py`) |
| `src/gfn.h`, `src/gfn.cpp` | Inactive legacy backend module (not called when `ACTIVE_BACKEND = BACKEND_LUNA`) |

---

## Installation & Usage on Xbox 360

1. Download `XLuna.xex` from the [Releases](../../releases) page.
2. Copy `XLuna.xex` into a folder on your modded Xbox 360 (for example, `Hdd1:\Apps\XLuna\XLuna.xex`).
3. Launch it directly or through your dashboard (DashLaunch, Aurora, etc.).
   - The built-in updater replaces the XEX currently running (including `XLuna.xex`) and keeps the previous file beside it with an `.old` suffix.
4. Follow the on-screen sign-in instructions by visiting the displayed Amazon code URL (default: `https://www.amazon.it/code`) and entering the short code.
5. Wait for the catalog to load, select a game, and start streaming.

### Aurora Artwork

Aurora does not load `GC*.asset` or `IC*.asset` files from beside `XLuna.xex`. Its stored title assets live under `Aurora\Data\GameData\<TitleID>_<ContentID>`; Aurora assigns the content ID after scanning the title. Aurora's user-import workflow instead uses image files under `Aurora\User\Import\<TitleID>\` and imports them from Aurora's Assets settings. XLuna's title ID is `584C4E31`.

### Diagnostics & Logging

XLuna writes runtime logs in three places:

- On-screen status console (during startup and errors)
- File on the console: `game:\XLuna.log`
- UDP broadcast on port `47555`

To capture live logs from a PC on the same LAN:

```bat
python tools\loglisten.py
```

By default this prints incoming lines and appends them to `build\console.log`. You can pass a custom output file path as the first argument.

---

## Controls

| Context | Input | Action |
| --- | --- | --- |
| **Menus** | D-Pad / Left Stick | Navigate |
| | `A` | Select / confirm |
| | `B` | Back / cancel |
| **In-Game (Gamepad Mode)** | Controller | Forwarded to the remote game |
| | `Back + Start` | Toggle Mouse Cursor Mode on / off |
| | `L3 + R3` | Start raw H.264 recording to `game:\record.avc` (developer builds, `GFN_DEVELOPER_OPTIONS = 1`) |
| **Mouse Cursor Mode** | Left Stick | Move cursor (fast) |
| | Right Stick | Move cursor (fine adjustment) |
| | `A` / `B` / `X` | Left / Right / Middle mouse click |
| | D-Pad | Arrow keys |
| | `Y` | Open the on-screen keyboard |
| | `Back + Start` | Return to Gamepad Mode |
| **On-Screen Keyboard** | D-Pad | Move key selection |
| | `A` | Press selected key |
| | `X` / `Y` | Backspace / Space |
| | `RB` / `LB` | Enter / one-shot Shift toggle |
| | `B` | Close keyboard |

---

## Building from Source

### Prerequisites

- **Xbox 360 XDK** (21256.3) with the **Jul12 TechPreview compiler** (`%XDK%\TechPreview\Jul12Compiler`).
  - Set the `XDK` environment variable to your SDK root if it is not installed at the default path in `build.cmd`.
- **Python 3**
- **PowerShell** (used for dependency checksum verification)
- **curl**, **tar**, and **git**

### Steps

1. Fetch and patch third-party dependencies (mbedTLS 2.28.10 LTS, FFmpeg 1.2 from XBMC-360 with Xbox 360 VMX128/threading patches, libopus 1.5.2, and UI font sources):

   ```bat
   tools\fetch_deps.cmd
   ```

2. Build FFmpeg (with `vmx\*.c` VMX128 routines) and libopus:

   ```bat
   python -I tools\build_ffmpeg.py
   python -I tools\build_opus.py
   ```

3. Build `build\XLuna.xex`:

   ```bat
   build.cmd
   ```

   `build.cmd` compiles mbedTLS (cached in `build\mbedtls-2.28.10.lib`), compiles `src\*.cpp`, links `build\XLuna.exe`, and packages `build\XLuna.xex` with `xex.xml`. Developer-only options are disabled by default; set `XLUNA_DEVELOPER_OPTIONS=1` before building to enable them. The XDK output is devkit-encrypted unless a local retail conversion tool is available; no retail-key conversion utility is bundled in this repository.

### Single-File Compile Check

To syntax- and compile-check one or more source files without modifying `build\obj`:

```bat
tools\check.cmd src\luna.cpp src\webrtc.cpp
```

---

---

## Current Status & Known Limitations

- **Hardware validation:** Live sign-in, catalog browsing, and game streaming have been exercised on Xbox 360 hardware. Trailer preview decoding has also been tested on console; previews remain optional in Settings.
- **No TURN relay:** Only direct/STUN ICE checks are implemented. Sessions that provide only `relay` candidates cannot connect directly.
- **Remote cursor bitmaps not rendered:** Server-sent cursor image messages are parsed and logged safely, but cursor bitmaps are not yet drawn on screen.
- **Encrypted login caveats:** On real Xbox 360 hardware, `game:\luna_auth.bin` is bound to the console's key vault via `XeKeysObfuscate` and cannot be decrypted on another console. In emulators where that kernel call is unavailable or stubbed, XLuna fails closed (logs a warning, writes nothing to disk, and continues normally). If startup sign-in fails with a saved session (including on a transient network error), the saved file is deleted and device-code sign-in is shown.
- **Store linking unavailable:** The `MENU_CONNECT` store-linking flow is not applicable to the Amazon Luna backend.
- **Display request defaults:** The Luna backend defaults to `1280x720 @ 60 fps` (4 Mbps floor, 6 Mbps start, 10 Mbps ceiling, dynamic downsampling off) in `src/luna_input.cpp`. Actual decode frame rate on Xbox 360 hardware depends on scene complexity and thread count.
