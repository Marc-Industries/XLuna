#pragma once
#include "platform.h"
#include "input.h"
#include <string>

// What the controller does during a stream: the game's gamepad (the default), a mouse cursor, or an on-screen
// keyboard. Hold Back (1.5 s) opens a menu over the stream to switch between them, leave the game running or exit it.
// L3 + R3 toggles direct mouse cursor mode (handled in luna.cpp).

// Sends one input packet, returns false if it couldn't
typedef bool (*InputSend)(void* context, const std::string& packet);

// Backend-agnostic input sink for overlay mouse and keyboard events.
struct OverlayInputSink {
	void* context;
	bool (*move)(void* context, int dx, int dy);
	bool (*button)(void* context, MouseButton button, bool down);
	bool (*key)(void* context, const KeyStroke& key, bool down);
};

// Network thread, when a stream starts: the stream's size, for keeping the drawn cursor inside it
void OverlayReset(int streamWidth, int streamHeight);
// Network thread, for each controller reading: sends mouse and key packets itself and fills toGame with what the game's
// gamepad should see (neutral while a menu, the cursor or the keyboard has the controller)
void OverlayHandle(const XINPUT_GAMEPAD& pad, const InputEncoder& encoder, InputSend send, void* context,
	XINPUT_GAMEPAD& toGame);
void OverlayHandleWithSink(const XINPUT_GAMEPAD& pad, const OverlayInputSink& sink, XINPUT_GAMEPAD& toGame);
// Direct XLuna shortcut for toggling the existing cursor state without opening the menu.
void OverlaySetCursorMode(bool enabled, const InputEncoder& encoder, InputSend send, void* context);
void OverlaySetCursorModeWithSink(bool enabled, const OverlayInputSink& sink);

// For drawing, render thread
const int KEYBOARD_ROWS = 6, KEYBOARD_COLUMNS = 12;
const int KEYBOARD_SPECIAL_ROW = 4;    // Shift, Space, Enter, arrows...; Insert, End, Page Up/Down and F keys below it
const int MENU_ROWS = 6;    // back to game, mouse, keyboard, debug submenu, leave game running, exit game
const int DEBUG_ROWS = 6;   // FPS, Latency, Video, Network, Audio, All debug info

struct OverlayDebugFlags {
	bool fps;
	bool latency;
	bool video;
	bool network;
	bool audio;
	bool Any() const { return fps || latency || video || network || audio; }
	bool All() const { return fps && latency && video && network && audio; }
};

struct StreamDebugStats {
	float fps;
	// Floats are intentional: ui.cpp formats these values with %f.
	float rttMs;       // milliseconds, -1 until an ICE RTT sample is available
	float decodeAvgMs; // milliseconds per decoded picture in the latest stats interval, -1 when unavailable
	float decodeMaxMs; // milliseconds, max decoder call in the latest VideoGetStats interval, -1 when unavailable
	int width;
	int height;
	int kbps;
	unsigned int dropped;
	unsigned int packets;
	unsigned int lost;
	unsigned int recovered;
	unsigned int plis;
	unsigned int audioDecoded;
	unsigned int audioUnderruns;
	unsigned int audioDrops;
};

struct OverlayView {
	bool menu;              // the hold-Back menu is open
	int menuRow;
	bool debugMenu;         // the right-side Debug submenu is open
	int debugRow;
	bool cursor;            // the controller is a mouse
	DWORD cursorOnAt;       // when cursor mode was turned on, for showing its controls for a moment
	bool keyboard;          // the on-screen keyboard is open
	int keyRow, keyColumn;
	bool shift, ctrl, alt;  // one-shot modifiers for the next key
	bool confirmExit;       // the "Exit game?" question is open
	int confirmRow;         // 0 keep playing, 1 exit
	float backHoldProgress; // 0..1 visual progress while Back is held to open/close the menu
	OverlayDebugFlags debug;
};
OverlayView OverlayGetView();
OverlayDebugFlags OverlayGetDebugFlags();
void OverlaySetDebugFlags(const OverlayDebugFlags& flags);
void OverlaySetDebugStats(const StreamDebugStats& stats);
StreamDebugStats OverlayGetDebugStats();
// The label of a keyboard key as drawn, with Shift applied to letters and symbols
const char* OverlayKeyLabel(int row, int column, bool shift);
const char* OverlayMenuLabel(int row, const OverlayView& view);
const char* OverlayDebugLabel(int row);
