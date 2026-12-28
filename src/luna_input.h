#pragma once
#include "platform.h"
#include <string>
#include <vector>

// Wire format for the two WebRTC data channels used during an Amazon Luna stream.
// All messages are pure byte encoders/decoders with no networking side effects.
//
// Channel layout and session timing:
//   - clientMessageChannel (SCTP stream 3, reliable, ordered):
//       Send session hello, display request, and client info right after the channel opens, in that order.
//       The server does not start video until it receives the display request; retry the display request
//       every 2 s (up to 3 times) if no video frame has arrived yet.
//       Send a ping with wall-clock milliseconds every 1 s once the startup sequence is sent.
//   - inputChannel (SCTP stream 1, unordered, partial reliable with 0 retransmits):
//       Send input-ready once when the channel opens, before any gamepad/keyboard/mouse reports.
//       Because this channel is unordered and lossy:
//         - Repeat gamepad connection/disconnection events twice (first after 20 ms, second after 40 ms).
//           Before detaching a slot, send one neutral gamepad report for that slot.
//         - Send changed gamepad states immediately and repeat them twice (after 12 ms, then 20 ms);
//           while idle, resend the current gamepad state every 500 ms.
//         - Repeat key-up and mouse-button-up releases once after 16 ms.
//         - Rate-limit pointer motion messages to at most one every 8 ms.
//   - Server -> client messages on both channels begin with a 16-byte header:
//       bytes 8..11  little-endian uint32 protobuf payload length
//       bytes 12..15 little-endian uint32 trailing binary payload length (e.g. ARGB cursor pixels)
//     Trailing binary data starts after the protobuf padded up to an 8-byte boundary.

typedef std::vector<unsigned char> LunaBytes;

enum {
	LUNA_MAX_GAMEPADS = 4,
	LUNA_SERVER_HEADER_SIZE = 16,
	LUNA_WHEEL_NOTCH = 120
};

enum LunaKeyLocation {
	LUNA_KEY_STANDARD = 0,
	LUNA_KEY_LEFT = 1,
	LUNA_KEY_RIGHT = 2,
	LUNA_KEY_NUMPAD = 3
};

// Mouse button numbers expected by the server (matches input.h MouseButton for 1..3).
enum LunaMouseButton {
	LUNA_MOUSE_LEFT = 1,
	LUNA_MOUSE_MIDDLE = 2,
	LUNA_MOUSE_RIGHT = 3,
	LUNA_MOUSE_BACK = 4,
	LUNA_MOUSE_FORWARD = 5
};

const char* LunaInputChannelLabel();
const char* LunaClientChannelLabel();
int LunaInputChannelStream();
int LunaClientChannelStream();
std::vector<std::string> LunaRequestedChannels();

// Wall-clock Unix epoch time in milliseconds (used for ping and input latency timestamps).
uint64_t LunaWallClockMs();

// clientMessageChannel (stream 3, reliable, ordered)
struct LunaDisplayRequest {
	int width;
	int height;
	int fps;
	uint32_t minBitrate;
	uint32_t maxBitrate;
	uint32_t startBitrate;
	bool dynamicDownsampling;
};

// 720p60 default suited to the Xbox 360 software H.264 decoder:
//   1280x720 @ 60 fps, 4 Mbps floor, 6 Mbps start, 10 Mbps ceiling, dynamic downsampling off.
// The 4 Mbps floor prevents sender-side queueing on uneven links; the 10 Mbps ceiling leaves headroom
// for 720p60 without overloading the decoder; keeping dynamic downsampling off avoids mid-stream resizes.
LunaDisplayRequest LunaDefaultDisplayRequest();
LunaBytes LunaEncodeSessionHello();
LunaBytes LunaEncodeDisplayRequest(const LunaDisplayRequest& request);
LunaBytes LunaEncodeClientInfo();
// Hello, default display request, and client info, in the order they must be sent on open.
std::vector<LunaBytes> LunaStartupMessages();
std::vector<LunaBytes> LunaStartupMessagesFor(const LunaDisplayRequest& request);
LunaBytes LunaEncodePing(uint64_t nowMs);
// Returns the first top-level protobuf field number after the 16-byte server header, or 0 if invalid.
uint32_t LunaServerMessageField(const unsigned char* data, size_t length);

// inputChannel (stream 1, unordered, partial reliable rexmit 0)
struct LunaInputEncoder {
	uint32_t sequences[LUNA_MAX_GAMEPADS];
	uint64_t startMs;
	uint64_t (*clockMs)();  // optional override for deterministic tests; NULL uses LunaWallClockMs
};

void LunaInputInit(LunaInputEncoder& encoder);
LunaBytes LunaEncodeInputReady(LunaInputEncoder& encoder);
LunaBytes LunaEncodeGamepad(LunaInputEncoder& encoder, int slot, const XINPUT_GAMEPAD& pad);
LunaBytes LunaEncodeGamepadConnection(LunaInputEncoder& encoder, int slot, bool connected);
// Relative pointer motion (omits absolute percentage position).
LunaBytes LunaEncodeMouseMove(LunaInputEncoder& encoder, int dx, int dy);
// Relative pointer motion with absolute position in percent of the frame [0, 100].
LunaBytes LunaEncodeMouseMoveAt(LunaInputEncoder& encoder, int dx, int dy, double xPercent, double yPercent);
LunaBytes LunaEncodeMouseButton(LunaInputEncoder& encoder, int button, bool down);
// Scroll wheel: axis 0 = horizontal, 1 = vertical; value in units of LUNA_WHEEL_NOTCH (120) per notch.
LunaBytes LunaEncodeMouseWheel(LunaInputEncoder& encoder, int axis, int value);
// Maps a Windows virtual key and set 1 scancode to a DOM KeyboardEvent.key name and location.
// Letters map to lowercase; pass uppercase names or shifted symbols via LunaEncodeKeyName when Shift is active.
LunaBytes LunaEncodeKey(LunaInputEncoder& encoder, unsigned int windowsVirtualKey, unsigned int scancode, bool down);
LunaBytes LunaEncodeKeyName(LunaInputEncoder& encoder, const char* key, int location, bool down);
LunaBytes LunaEncodePointerModeAck();
LunaBytes LunaEncodeCursorImageRequest(uint64_t cursorId);

// Server -> client messages on inputChannel
enum LunaInputEventKind {
	LUNA_IN_UNKNOWN = 0,
	LUNA_IN_RUMBLE,
	LUNA_IN_POINTER_MODE,
	LUNA_IN_CURSOR_IMAGE,
	LUNA_IN_CURSOR_FORGET,
	LUNA_IN_CURSOR_FORGET_ALL
};

struct LunaInputEvent {
	LunaInputEventKind kind;
	// LUNA_IN_RUMBLE
	uint32_t deviceId;
	unsigned char heavy;
	unsigned char light;
	// LUNA_IN_POINTER_MODE
	bool pointerCaptured;
	bool pointerAckRequested;
	// LUNA_IN_CURSOR_IMAGE
	uint64_t cursorId;
	bool hasCursorImage;
	int cursorWidth;
	int cursorHeight;
	int cursorHotspotX;
	int cursorHotspotY;
	bool cursorTransparent;
	LunaBytes cursorRgba;
	// LUNA_IN_CURSOR_FORGET
	std::vector<uint64_t> forgetCursorIds;
};

bool LunaParseInputEvent(const unsigned char* data, size_t length, LunaInputEvent& event);
