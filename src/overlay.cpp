#include "overlay.h"
#include "settings.h"
#include <math.h>
#include <string.h>

namespace {

// Keyboard: characters in the first four rows (lowercase or unshifted), special keys in the last two rows and at the end
// of the fourth
const char* const CHARACTERS[4] = { "1234567890-=", "qwertyuiop[]", "asdfghjkl;'\\", "zxcvbnm,./`" };
const char* const SHIFTED[4] = { "!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"|", "ZXCVBNM<>?~" };

enum Special { NONE, BACKSPACE, SHIFT, SPACE, ENTER, TAB, ESCAPE, LEFT, UP, DOWN, RIGHT, DEL, HOME, CLOSE, INSERT, END,
	PAGE_UP, PAGE_DOWN, F1, F2, F3, F4, F5, F9, F11, F12, CTRL, ALT };
const Special SPECIAL_ROW[KEYBOARD_COLUMNS] = { SHIFT, CTRL, ALT, SPACE, ENTER, TAB, ESCAPE, LEFT, UP, DOWN, RIGHT, DEL };
const Special EXTRA_ROW[KEYBOARD_COLUMNS] = { HOME, END, INSERT, PAGE_UP, PAGE_DOWN, F1, F2, F3, F4, F5, F11, F12 };
// UTF-8: the arrows are in the UI font. ui.cpp draws Backspace as an icon.
const char* const SPECIAL_LABELS[] = { "", "Backspace", "Shift", "Space", "Enter", "Tab", "Esc", "â", "â",
	"â", "â", "Del", "Home", "Close", "Ins", "End", "PgUp", "PgDn", "F1", "F2", "F3", "F4", "F5", "F9",
	"F11", "F12", "Ctrl", "Alt" };
// Windows virtual key and set 1 scancode of each special key (as OpenNOW-vita sends them)
const KeyStroke SPECIAL_KEYS[] = {
	{ 0, 0, 0 }, { 0x08, 0x0E, 0 }, { 0, 0, 0 }, { 0x20, 0x39, 0 }, { 0x0D, 0x1C, 0 }, { 0x09, 0x0F, 0 },
	{ 0x1B, 0x01, 0 }, { 0x25, 0x4B, 0 }, { 0x26, 0x48, 0 }, { 0x28, 0x50, 0 }, { 0x27, 0x4D, 0 }, { 0x2E, 0x53, 0 },
	{ 0x24, 0x47, 0 }, { 0, 0, 0 }, { 0x2D, 0x52, 0 }, { 0x23, 0x4F, 0 }, { 0x21, 0x49, 0 }, { 0x22, 0x51, 0 },
	{ 0x70, 0x3B, 0 }, { 0x71, 0x3C, 0 }, { 0x72, 0x3D, 0 }, { 0x73, 0x3E, 0 }, { 0x74, 0x3F, 0 }, { 0x78, 0x43, 0 },
	{ 0x7A, 0x57, 0 }, { 0x7B, 0x58, 0 }, { 0x11, 0x1D, 0 }, { 0x12, 0x38, 0 },
};

// Stick handling: below the dead zone is nothing; the cursor speed grows with the square of the deflection
const float DEAD_ZONE = 7849.0f;
const float CURSOR_SPEED = 1400.0f;    // mouse counts a second at full deflection, left stick
const float FINE_SPEED = 300.0f;       // right stick, for small adjustments
const SHORT MENU_STICK = 16000;
const DWORD REPEAT_DELAY_MS = 400, REPEAT_MS = 90;
const DWORD MENU_HOLD_MS = 1500;       // hold Back to open/close the in-game menu
const DWORD BACK_HINT_DELAY_MS = 250;  // avoid flashing progress on quick Back taps

CRITICAL_SECTION lock;
bool lockReady;
OverlayView view;
StreamDebugStats streamDebugStats;
DWORD backHoldStart = 0;
bool backHoldLatched = false;

// Network thread only
int width = 960, height = 544;
WORD last;              // buttons (with the left stick as the d-pad) at the last reading
WORD swallow;           // buttons held when the controller changed hands, kept from the game until released
DWORD pressedAt, repeatedAt, lastMove;
float pendingX, pendingY;
bool mouseDown[4];
WORD arrowsDown;        // d-pad arrows held as keys in cursor mode

Special SpecialAt(int row, int column) {
	if (row == KEYBOARD_SPECIAL_ROW)
		return SPECIAL_ROW[column];
	if (row == KEYBOARD_SPECIAL_ROW + 1)
		return EXTRA_ROW[column];
	if (row == 3 && column == KEYBOARD_COLUMNS - 1)
		return BACKSPACE;
	return NONE;
}

float Axis(SHORT value) {
	float v = (float)value;
	float magnitude = fabsf(v);
	if (magnitude < DEAD_ZONE)
		return 0;
	float scaled = (magnitude - DEAD_ZONE) / (32767.0f - DEAD_ZONE);
	if (scaled > 1)
		scaled = 1;
	return (v < 0 ? -1 : 1) * scaled * scaled;
}

struct GfnSinkContext {
	const InputEncoder* encoder;
	InputSend send;
	void* context;
};

bool GfnMove(void* context, int dx, int dy) {
	GfnSinkContext* g = (GfnSinkContext*)context;
	return g->send(g->context, InputMouseMove(*g->encoder, dx, dy));
}

bool GfnButton(void* context, MouseButton button, bool down) {
	GfnSinkContext* g = (GfnSinkContext*)context;
	return g->send(g->context, InputMouseButton(*g->encoder, button, down));
}

bool GfnKey(void* context, const KeyStroke& key, bool down) {
	GfnSinkContext* g = (GfnSinkContext*)context;
	return g->send(g->context, InputKey(*g->encoder, key, down));
}

OverlayInputSink MakeGfnSink(GfnSinkContext& g) {
	OverlayInputSink sink;
	sink.context = &g;
	sink.move = GfnMove;
	sink.button = GfnButton;
	sink.key = GfnKey;
	return sink;
}

void SendMove(const OverlayInputSink& sink, int dx, int dy) {
	if (!sink.move || !sink.move(sink.context, dx, dy))
		Log("Overlay: an input packet wasn't sent");
}

void SendButton(const OverlayInputSink& sink, MouseButton button, bool down) {
	if (!sink.button || !sink.button(sink.context, button, down))
		Log("Overlay: an input packet wasn't sent");
}

void SendKey(const OverlayInputSink& sink, const KeyStroke& key, bool down) {
	if (!sink.key || !sink.key(sink.context, key, down))
		Log("Overlay: an input packet wasn't sent");
}

void TapKey(const OverlayInputSink& sink, const KeyStroke& key) {
	SendKey(sink, key, true);
	SendKey(sink, key, false);
}

void SetMouse(const OverlayInputSink& sink, MouseButton button, bool down) {
	if (mouseDown[button] == down)
		return;
	mouseDown[button] = down;
	SendButton(sink, button, down);
}

const WORD ARROW_BUTTONS[4] = { XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
	XINPUT_GAMEPAD_DPAD_RIGHT };
const Special ARROW_KEYS[4] = { LEFT, UP, DOWN, RIGHT };

// Lets go of anything the cursor mode holds down, before the controller goes elsewhere
void ReleaseAll(const OverlayInputSink& sink) {
	SetMouse(sink, MOUSE_LEFT, false);
	SetMouse(sink, MOUSE_RIGHT, false);
	SetMouse(sink, MOUSE_MIDDLE, false);
	for (int i = 0; i < 4; i++)
		if (arrowsDown & ARROW_BUTTONS[i]) {
			SendKey(sink, SPECIAL_KEYS[ARROW_KEYS[i]], false);
			arrowsDown &= ~ARROW_BUTTONS[i];
		}
}

void TypeKey(const OverlayInputSink& sink, OverlayView& v) {
	Special special = SpecialAt(v.keyRow, v.keyColumn);
	if (special == SHIFT) {
		v.shift = !v.shift;
		return;
	}
	if (special == CTRL) {
		v.ctrl = !v.ctrl;
		return;
	}
	if (special == ALT) {
		v.alt = !v.alt;
		return;
	}
	if (special == CLOSE) {
		v.keyboard = false;
		return;
	}
	KeyStroke key;
	if (special != NONE) {
		key = SPECIAL_KEYS[special];
	} else {
		char c = (v.shift ? SHIFTED : CHARACTERS)[v.keyRow][v.keyColumn];
		if (!InputKeyForChar(c, key))
			return;
		v.shift = false;    // like a phone keyboard, Shift is for one key
	}
	// Ctrl and Alt are for one key too: held down around it, and in its modifier bits
	key.modifiers |= (v.ctrl ? KEY_CTRL : 0) | (v.alt ? KEY_ALT : 0);
	if (v.ctrl)
		SendKey(sink, SPECIAL_KEYS[CTRL], true);
	if (v.alt)
		SendKey(sink, SPECIAL_KEYS[ALT], true);
	TapKey(sink, key);
	if (v.alt)
		SendKey(sink, SPECIAL_KEYS[ALT], false);
	if (v.ctrl)
		SendKey(sink, SPECIAL_KEYS[CTRL], false);
	v.ctrl = v.alt = false;
}

void MoveCursor(const XINPUT_GAMEPAD& pad, OverlayView& v, float seconds) {
	float dx = Axis(pad.sThumbLX) * CURSOR_SPEED + Axis(pad.sThumbRX) * FINE_SPEED;
	float dy = -(Axis(pad.sThumbLY) * CURSOR_SPEED + Axis(pad.sThumbRY) * FINE_SPEED);
	pendingX += dx * seconds;
	pendingY += dy * seconds;
}

}  // namespace

void OverlayReset(int streamWidth, int streamHeight) {
	if (!lockReady) {
		InitializeCriticalSection(&lock);
		lockReady = true;
	}
	EnterCriticalSection(&lock);
	OverlayDebugFlags savedDebug = view.debug;
	memset(&view, 0, sizeof(view));
	view.debug = savedDebug;
	memset(&streamDebugStats, 0, sizeof(streamDebugStats));
	streamDebugStats.rttMs = -1.0f;
	streamDebugStats.decodeAvgMs = -1.0f;
	streamDebugStats.decodeMaxMs = -1.0f;
	LeaveCriticalSection(&lock);
	width = streamWidth;
	height = streamHeight;
	last = swallow = arrowsDown = 0;
	backHoldStart = 0;
	backHoldLatched = false;
	pendingX = pendingY = 0;
	memset(mouseDown, 0, sizeof(mouseDown));
	lastMove = Ms();
}

void OverlaySetCursorModeWithSink(bool enabled, const OverlayInputSink& sink) {
	if (!lockReady)
		OverlayReset(width, height);
	EnterCriticalSection(&lock);
	OverlayView v = view;
	LeaveCriticalSection(&lock);
	if (v.cursor == enabled && !v.menu && !v.debugMenu && !v.keyboard && !v.confirmExit)
		return;
	ReleaseAll(sink);
	v.menu = false;
	v.debugMenu = false;
	v.debugRow = 0;
	v.keyboard = false;
	v.confirmExit = false;
	v.cursor = enabled;
	v.cursorOnAt = Ms();
	v.backHoldProgress = 0.0f;
	last = 0;
	swallow = 0;
	EnterCriticalSection(&lock);
	view = v;
	LeaveCriticalSection(&lock);
	Log("Overlay: direct cursor mode %s", enabled ? "on" : "off");
}

void OverlaySetCursorMode(bool enabled, const InputEncoder& encoder, InputSend send, void* context) {
	GfnSinkContext g;
	g.encoder = &encoder;
	g.send = send;
	g.context = context;
	OverlaySetCursorModeWithSink(enabled, MakeGfnSink(g));
}

void OverlayHandleWithSink(const XINPUT_GAMEPAD& pad, const OverlayInputSink& sink, XINPUT_GAMEPAD& toGame) {
	if (!lockReady)
		OverlayReset(width, height);
	EnterCriticalSection(&lock);
	OverlayView v = view;
	LeaveCriticalSection(&lock);

	DWORD now = Ms();
	float seconds = (now - lastMove) / 1000.0f;
	if (seconds > 0.1f)
		seconds = 0.1f;
	lastMove = now;

	WORD buttons = pad.wButtons;
	bool menuNavigation = v.menu || v.debugMenu || v.keyboard || v.confirmExit;
	if (menuNavigation) {
		if (pad.sThumbLY > MENU_STICK)
			buttons |= XINPUT_GAMEPAD_DPAD_UP;
		if (pad.sThumbLY < -MENU_STICK)
			buttons |= XINPUT_GAMEPAD_DPAD_DOWN;
		if (pad.sThumbLX > MENU_STICK)
			buttons |= XINPUT_GAMEPAD_DPAD_RIGHT;
		if (pad.sThumbLX < -MENU_STICK)
			buttons |= XINPUT_GAMEPAD_DPAD_LEFT;
	}
	WORD pressed = buttons & ~last;
	if (buttons != last) {
		pressedAt = repeatedAt = now;
	} else if (menuNavigation && now - pressedAt >= REPEAT_DELAY_MS && now - repeatedAt >= REPEAT_MS) {
		pressed = buttons & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT |
			XINPUT_GAMEPAD_DPAD_RIGHT);
		repeatedAt = now;
	}
	last = buttons;
	swallow &= pad.wButtons;
	bool backNow = (pad.wButtons & XINPUT_GAMEPAD_BACK) != 0;
	bool menuTogglePressed = false;
	if (backNow) {
		if (!backHoldStart)
			backHoldStart = now;
		if (!backHoldLatched && now - backHoldStart >= MENU_HOLD_MS) {
			menuTogglePressed = true;
			backHoldLatched = true;
		}
	} else {
		backHoldStart = 0;
		backHoldLatched = false;
	}
	if (backNow && !backHoldLatched && backHoldStart && now - backHoldStart >= BACK_HINT_DELAY_MS) {
		v.backHoldProgress = (float)(now - backHoldStart - BACK_HINT_DELAY_MS) / (float)(MENU_HOLD_MS - BACK_HINT_DELAY_MS);
		if (v.backHoldProgress > 1.0f)
			v.backHoldProgress = 1.0f;
	} else {
		v.backHoldProgress = 0.0f;
	}
	bool wasGamepad = !v.menu && !v.debugMenu && !v.cursor && !v.keyboard && !v.confirmExit;

	if (menuTogglePressed) {
		ReleaseAll(sink);
		v.menu = !v.menu && !v.confirmExit;
		v.menuRow = 0;
		v.debugMenu = false;
		v.debugRow = 0;
		v.confirmExit = false;
		v.backHoldProgress = 0.0f;
		swallow = pad.wButtons;
	} else if (v.confirmExit) {
		// "Exit game?": Keep playing or Exit game
		if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
			v.confirmRow ^= 1;
		if (pressed & XINPUT_GAMEPAD_A) {
			if (v.confirmRow == 1) {
				Log("Overlay: exit game");
				g_quitRequested = true;
			}
			v.confirmExit = false;
			swallow = pad.wButtons;
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			v.confirmExit = false;
			swallow = pad.wButtons;
		}
	} else if (v.debugMenu) {
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			v.debugRow = (v.debugRow + DEBUG_ROWS - 1) % DEBUG_ROWS;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			v.debugRow = (v.debugRow + 1) % DEBUG_ROWS;
		if (pressed & XINPUT_GAMEPAD_A) {
			switch (v.debugRow) {
			case 0: v.debug.fps = !v.debug.fps; break;
			case 1: v.debug.latency = !v.debug.latency; break;
			case 2: v.debug.video = !v.debug.video; break;
			case 3: v.debug.network = !v.debug.network; break;
			case 4: v.debug.audio = !v.debug.audio; break;
			case 5: {
				bool enableAll = !v.debug.All();
				v.debug.fps = enableAll;
				v.debug.latency = enableAll;
				v.debug.video = enableAll;
				v.debug.network = enableAll;
				v.debug.audio = enableAll;
				break;
			}
			default: break;
			}
			Settings s = SettingsLoad();
			s.dbgFps = v.debug.fps;
			s.dbgLatency = v.debug.latency;
			s.dbgVideo = v.debug.video;
			s.dbgNetwork = v.debug.network;
			s.dbgAudio = v.debug.audio;
			SettingsSave(s);
			swallow = pad.wButtons;
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_DPAD_LEFT)) {
			v.debugMenu = false;
			swallow = pad.wButtons;
		}
	} else if (v.menu) {
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			v.menuRow = (v.menuRow + MENU_ROWS - 1) % MENU_ROWS;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			v.menuRow = (v.menuRow + 1) % MENU_ROWS;
		if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && v.menuRow == 3) {
			v.debugMenu = true;
			v.debugRow = 0;
			swallow = pad.wButtons;
		} else if (pressed & XINPUT_GAMEPAD_A) {
			if (v.menuRow == 1) {
				v.cursor = !v.cursor;
				v.cursorOnAt = Ms();
				v.keyboard = false;
				v.menu = false;
				Log("Overlay: gamepad cursor %s", v.cursor ? "on" : "off");
			} else if (v.menuRow == 2) {
				v.keyboard = true;
				v.keyRow = 1;
				v.keyColumn = 0;
				v.menu = false;
			} else if (v.menuRow == 3) {
				v.debugMenu = true;
				v.debugRow = 0;
			} else if (v.menuRow == 4) {
				// Back to the games without ending the session: Continue playing resumes it, here or elsewhere
				Log("Overlay: leave the game running");
				g_leaveRunning = true;
				g_quitRequested = true;
				v.menu = false;
			} else if (v.menuRow == 5) {
				v.confirmExit = true;
				v.confirmRow = 0;
				v.menu = false;
			} else {
				v.menu = false;
			}
			swallow = pad.wButtons;
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			v.menu = false;
			v.debugMenu = false;
			swallow = pad.wButtons;
		}
	} else if (v.keyboard) {
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			v.keyRow = (v.keyRow + KEYBOARD_ROWS - 1) % KEYBOARD_ROWS;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			v.keyRow = (v.keyRow + 1) % KEYBOARD_ROWS;
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			v.keyColumn = (v.keyColumn + KEYBOARD_COLUMNS - 1) % KEYBOARD_COLUMNS;
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			v.keyColumn = (v.keyColumn + 1) % KEYBOARD_COLUMNS;
		if (pressed & XINPUT_GAMEPAD_A)
			TypeKey(sink, v);
		if (pressed & XINPUT_GAMEPAD_X)
			TapKey(sink, SPECIAL_KEYS[BACKSPACE]);
		if (pressed & XINPUT_GAMEPAD_Y)
			TapKey(sink, SPECIAL_KEYS[SPACE]);
		if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
			TapKey(sink, SPECIAL_KEYS[ENTER]);
		if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
			v.shift = !v.shift;
		if (pressed & XINPUT_GAMEPAD_B)
			v.keyboard = false;
		if (!v.keyboard)
			swallow = pad.wButtons;
	} else if (v.cursor) {
		MoveCursor(pad, v, seconds);
		int dx = (int)pendingX, dy = (int)pendingY;
		if (dx || dy) {
			pendingX -= dx;
			pendingY -= dy;
			SendMove(sink, dx, dy);
		}
		WORD held = pad.wButtons & ~swallow;
		SetMouse(sink, MOUSE_LEFT, (held & XINPUT_GAMEPAD_A) != 0);
		SetMouse(sink, MOUSE_RIGHT, (held & XINPUT_GAMEPAD_B) != 0);
		SetMouse(sink, MOUSE_MIDDLE, (held & XINPUT_GAMEPAD_X) != 0);
		for (int i = 0; i < 4; i++) {
			bool down = (held & ARROW_BUTTONS[i]) != 0;
			if (down != ((arrowsDown & ARROW_BUTTONS[i]) != 0)) {
				SendKey(sink, SPECIAL_KEYS[ARROW_KEYS[i]], down);
				arrowsDown ^= ARROW_BUTTONS[i];
			}
		}
		if (pressed & XINPUT_GAMEPAD_Y & ~swallow) {
			ReleaseAll(sink);
			v.keyboard = true;
			v.keyRow = 1;
			v.keyColumn = 0;
			swallow = pad.wButtons;
		}
	}

	// The game's gamepad only gets the controller when nothing else has it, and not the buttons still held from a
	// menu choice
	memset(&toGame, 0, sizeof(toGame));
	if (!v.menu && !v.debugMenu && !v.cursor && !v.keyboard && !v.confirmExit && wasGamepad) {
		toGame = pad;
		toGame.wButtons &= ~(swallow & ~XINPUT_GAMEPAD_START);
	}

	EnterCriticalSection(&lock);
	view = v;
	LeaveCriticalSection(&lock);
}

void OverlayHandle(const XINPUT_GAMEPAD& pad, const InputEncoder& encoder, InputSend send, void* context,
	XINPUT_GAMEPAD& toGame) {
	GfnSinkContext g;
	g.encoder = &encoder;
	g.send = send;
	g.context = context;
	OverlayHandleWithSink(pad, MakeGfnSink(g), toGame);
}

OverlayView OverlayGetView() {
	OverlayView copy;
	memset(&copy, 0, sizeof(copy));
	if (!lockReady)
		return copy;
	EnterCriticalSection(&lock);
	copy = view;
	LeaveCriticalSection(&lock);
	return copy;
}

OverlayDebugFlags OverlayGetDebugFlags() {
	OverlayDebugFlags copy;
	memset(&copy, 0, sizeof(copy));
	if (!lockReady)
		return copy;
	EnterCriticalSection(&lock);
	copy = view.debug;
	LeaveCriticalSection(&lock);
	return copy;
}

void OverlaySetDebugFlags(const OverlayDebugFlags& flags) {
	if (!lockReady) {
		InitializeCriticalSection(&lock);
		lockReady = true;
	}
	EnterCriticalSection(&lock);
	view.debug = flags;
	LeaveCriticalSection(&lock);
}

void OverlaySetDebugStats(const StreamDebugStats& stats) {
	if (!lockReady) {
		InitializeCriticalSection(&lock);
		lockReady = true;
	}
	EnterCriticalSection(&lock);
	streamDebugStats = stats;
	LeaveCriticalSection(&lock);
}

StreamDebugStats OverlayGetDebugStats() {
	StreamDebugStats copy;
	memset(&copy, 0, sizeof(copy));
	copy.rttMs = -1.0f;
	copy.decodeAvgMs = -1.0f;
	copy.decodeMaxMs = -1.0f;
	if (!lockReady)
		return copy;
	EnterCriticalSection(&lock);
	copy = streamDebugStats;
	LeaveCriticalSection(&lock);
	return copy;
}

const char* OverlayKeyLabel(int row, int column, bool shift) {
	static char text[2];
	Special special = SpecialAt(row, column);
	if (special != NONE)
		return SPECIAL_LABELS[special];
	text[0] = (shift ? SHIFTED : CHARACTERS)[row][column];
	text[1] = 0;
	return text;
}

const char* OverlayMenuLabel(int row, const OverlayView& v) {
	switch (row) {
	case 1: return "Mouse cursor";
	case 2: return "Keyboard";
	case 3: return "Debug";
	case 4: return "Leave game running";
	case 5: return "Exit game";
	default: return "Back to game";
	}
}

const char* OverlayDebugLabel(int row) {
	switch (row) {
	case 0: return "FPS viewer";
	case 1: return "Latency / RTT";
	case 2: return "Video & decode";
	case 3: return "Network stats";
	case 4: return "Audio stats";
	case 5: return "All debug info";
	default: return "";
	}
}
