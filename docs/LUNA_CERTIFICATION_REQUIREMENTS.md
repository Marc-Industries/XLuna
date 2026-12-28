# XLuna: Luna certification requirements

## Scope

This document records requirements from the Amazon document supplied for the XLuna project: **Cloud Gaming Certification Criteria**, last modified 14 December 2026 in the supplied copy.

These are service-quality and Fire TV partner certification criteria. They are **not** a public Amazon Luna client SDK or a streaming-protocol specification. They do not define authentication, launch endpoints, WebSocket messages, SDP signalling, ICE credentials, SCTP channel labels, or controller payloads. Those items must not be inferred from this document.

## Requirements relevant to XLuna

### Media quality

- Adapt bitrate and resolution when bandwidth changes.
- Use hysteresis so quality does not oscillate rapidly.
- Avoid decoder backlog during reconfiguration.
- Prioritize frame rate and input responsiveness over resolution.
- Keep gameplay at or above 30 FPS; avoid fluctuations greater than 10 FPS.
- Avoid persistent macroblocking, blurriness, and encoder stalls.

### Session and recovery

- Preserve single-player session state for a defined reconnection grace period where supported.
- Reconnect without unnecessary loss of progress.
- Synchronize progression after session termination within a measurable bound.
- Keep behavior consistent across supported client types.

### Controller behavior

- Map controller buttons to the title's expected input.
- Support controller-agnostic fallbacks.
- Tune thumbstick deadzones to prevent drift.
- Pause or otherwise fail safe when a controller disconnects.
- Keep on-screen input prompts aligned with the active controller mapping where possible.

### Measurements

The supplied criteria give reference targets rather than guarantees for Xbox 360 hardware:

| Metric | Fast-paced | Slower-paced |
|---|---:|---:|
| Gamepad-to-video latency | < 150 ms | < 240 ms |
| Audio/video action sync | 100-150 ms | 100-150 ms |
| RTT | < 20 ms | < 80 ms |
| Jitter | < 5 ms | < 15 ms |
| Packet loss | < 0.1% | < 0.5% |

The Xbox 360 implementation should expose telemetry for input time, network RTT, decode time, frame arrival gaps, queue depth, displayed-frame latency, audio queue depth, and packet loss. Existing XenonNow media logging already exposes several of these values and can be extended after the Luna transport contract is known.

## XLuna implementation gates

1. **Protocol gate:** obtain an official API/SDK or an authorized capture of the normal Luna client flow. Confirm authentication, session launch, signalling, media, and input contracts.
2. **Offer gate:** confirm that the remote offer contains a decoder-compatible codec and compatible RTP/DTLS/SCTP behavior before changing the media adapter.
3. **Recovery gate:** implement session persistence and clean teardown only from observed/documented Luna semantics.
4. **Input gate:** implement Luna input serialization only after the actual channel and payload contract is known.
5. **Performance gate:** measure the criteria above on Xbox 360 hardware; do not claim Fire TV certification or Amazon partner compliance for XLuna.

## Current XLuna status

- The Xenos/H.264 VMX128, Opus/XAudio2, WebRTC transport, and controller layers remain reusable candidates.
- The active backend is still the proven GeForce NOW adapter.
- The Luna adapter is an explicit unavailable gate and makes no network calls.
- The controller-mouse mode uses the existing overlay cursor/keyboard state machine and has a visible mode hint.
