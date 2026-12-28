#include "luna_input.h"
#include <string.h>

namespace {

enum {
	STREAM_INPUT = 1,
	STREAM_CLIENT = 3
};

enum {
	CLIENT_PING_FIELD = 20,
	CLIENT_HELLO_FIELD = 30,
	CLIENT_DISPLAY_FIELD = 40,
	CLIENT_INFO_FIELD = 42
};

enum {
	INPUT_POINTER_MOTION_FIELD = 35,
	INPUT_READY_FIELD = 36,
	INPUT_POINTER_MODE_ACK_FIELD = 36,
	INPUT_CURSOR_REQUEST_FIELD = 40,
	INPUT_MOUSE_DOWN_FIELD = 50,
	INPUT_MOUSE_UP_FIELD = 51,
	INPUT_MOUSE_WHEEL_FIELD = 60,
	INPUT_KEY_DOWN_FIELD = 100,
	INPUT_KEY_UP_FIELD = 101,
	INPUT_GAMEPAD_STATE_FIELD = 104,
	INPUT_GAMEPAD_CONN_FIELD = 105
};

enum {
	SERVER_POINTER_MODE_FIELD = 35,
	SERVER_CURSOR_FIELD = 40,
	SERVER_CURSOR_FORGET_FIELD = 41,
	SERVER_CURSOR_FORGET_ALL_FIELD = 42,
	SERVER_RUMBLE_FIELD = 60
};

enum {
	TIMING_CLASS_POINTER = 1,
	TIMING_CLASS_KEYBOARD = 2,
	TIMING_CLASS_GAMEPAD = 4
};

enum {
	TIMING_EVENT_PRESS = 0,
	TIMING_EVENT_RELEASE = 1,
	TIMING_EVENT_MOTION = 2
};

enum {
	CURSOR_FORMAT_ARGB = 1,
	MAX_CURSOR_SIDE = 256
};

// Minimal proto3 writer; zero scalar values are omitted.
void PutVarint(LunaBytes& out, uint64_t value) {
	while (value >= 0x80) {
		out.push_back((unsigned char)((value & 0x7F) | 0x80));
		value >>= 7;
	}
	out.push_back((unsigned char)value);
}

void PutKey(LunaBytes& out, uint32_t field, uint32_t wireType) {
	PutVarint(out, ((uint64_t)field << 3) | (uint64_t)(wireType & 7));
}

void PutFieldVarint(LunaBytes& out, uint32_t field, uint64_t value) {
	if (value == 0)
		return;
	PutKey(out, field, 0);
	PutVarint(out, value);
}

void PutFieldInt32(LunaBytes& out, uint32_t field, int32_t value) {
	PutFieldVarint(out, field, (uint64_t)(int64_t)value);
}

void PutFieldDouble(LunaBytes& out, uint32_t field, double value) {
	if (value == 0.0)
		return;
	PutKey(out, field, 1);
	uint64_t bits = 0;
	memcpy(&bits, &value, sizeof(bits));
	for (int i = 0; i < 8; i++)
		out.push_back((unsigned char)((bits >> (i * 8)) & 0xFF));
}

void PutFieldBytes(LunaBytes& out, uint32_t field, const unsigned char* data, size_t size) {
	PutKey(out, field, 2);
	PutVarint(out, (uint64_t)size);
	if (size > 0)
		out.insert(out.end(), data, data + size);
}

void PutFieldString(LunaBytes& out, uint32_t field, const char* text) {
	if (!text)
		return;
	size_t len = strlen(text);
	PutFieldBytes(out, field, (const unsigned char*)text, len);
}

void PutFieldMessage(LunaBytes& out, uint32_t field, const LunaBytes& inner) {
	const unsigned char* ptr = inner.empty() ? NULL : &inner[0];
	PutFieldBytes(out, field, ptr, inner.size());
}

LunaBytes WrapMessage(uint32_t field, const LunaBytes& inner) {
	LunaBytes out;
	PutFieldMessage(out, field, inner);
	return out;
}

uint32_t ReadLe32(const unsigned char* data) {
	return (uint32_t)data[0]
		| ((uint32_t)data[1] << 8)
		| ((uint32_t)data[2] << 16)
		| ((uint32_t)data[3] << 24);
}

bool ReadVarint(const unsigned char* data, size_t end, size_t& pos, uint64_t& value) {
	value = 0;
	for (int shift = 0; pos < end && shift < 64; shift += 7) {
		unsigned char b = data[pos++];
		value |= (uint64_t)(b & 0x7F) << shift;
		if ((b & 0x80) == 0)
			return true;
	}
	return false;
}

bool SkipField(const unsigned char* data, size_t end, size_t& pos, uint32_t wireType) {
	uint64_t len = 0;
	switch (wireType) {
	case 0:
		return ReadVarint(data, end, pos, len);
	case 1:
		if (end - pos < 8)
			return false;
		pos += 8;
		return true;
	case 2:
		if (!ReadVarint(data, end, pos, len) || len > (uint64_t)(end - pos))
			return false;
		pos += (size_t)len;
		return true;
	case 5:
		if (end - pos < 4)
			return false;
		pos += 4;
		return true;
	default:
		return false;
	}
}

uint64_t EncoderNowMs(const LunaInputEncoder& encoder) {
	if (encoder.clockMs)
		return encoder.clockMs();
	return LunaWallClockMs();
}

LunaBytes BuildTiming(uint64_t nowMs, uint64_t hardwareClass, bool hasEventType, uint64_t eventType) {
	LunaBytes timing;
	PutFieldVarint(timing, 1, nowMs);
	PutFieldVarint(timing, 3, hardwareClass);
	if (hasEventType)
		PutFieldVarint(timing, 4, eventType);
	PutFieldVarint(timing, 8, nowMs);
	return timing;
}

uint64_t AxisToLuna(int value) {
	int shifted = value + 32767;
	if (shifted < 0)
		return 0;
	if (shifted > 65534)
		return 65534;
	return (uint64_t)shifted;
}

uint64_t TriggerToLuna(unsigned char value) {
	return ((uint64_t)value * 65534ULL) / 255ULL;
}

double ClampPercent(double value) {
	if (value < 0.0)
		return 0.0;
	if (value > 100.0)
		return 100.0;
	return value;
}

int ClampInt(int value, int low, int high) {
	if (value < low)
		return low;
	if (value > high)
		return high;
	return value;
}

void ResetInputEvent(LunaInputEvent& event) {
	event.kind = LUNA_IN_UNKNOWN;
	event.deviceId = 0;
	event.heavy = 0;
	event.light = 0;
	event.pointerCaptured = false;
	event.pointerAckRequested = false;
	event.cursorId = 0;
	event.hasCursorImage = false;
	event.cursorWidth = 0;
	event.cursorHeight = 0;
	event.cursorHotspotX = 0;
	event.cursorHotspotY = 0;
	event.cursorTransparent = true;
	event.cursorRgba.clear();
	event.forgetCursorIds.clear();
}

bool ParseRumbleBody(const unsigned char* data, size_t start, size_t end, LunaInputEvent& event) {
	size_t pos = start;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (wireType != 0) {
			if (!SkipField(data, end, pos, wireType))
				return false;
			continue;
		}
		uint64_t value = 0;
		if (!ReadVarint(data, end, pos, value))
			return false;
		if (field == 1)
			event.deviceId = (uint32_t)value;
		else if (field == 3)
			event.heavy = (unsigned char)(value > 255 ? 255 : value);
		else if (field == 4)
			event.light = (unsigned char)(value > 255 ? 255 : value);
	}
	event.kind = LUNA_IN_RUMBLE;
	return true;
}

bool ParsePointerModeBody(const unsigned char* data, size_t start, size_t end, LunaInputEvent& event) {
	size_t pos = start;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (wireType != 0) {
			if (!SkipField(data, end, pos, wireType))
				return false;
			continue;
		}
		uint64_t value = 0;
		if (!ReadVarint(data, end, pos, value))
			return false;
		if (field == 1)
			event.pointerCaptured = (value != 0);
		else if (field == 10)
			event.pointerAckRequested = (value != 0);
	}
	event.kind = LUNA_IN_POINTER_MODE;
	return true;
}

bool ParseCursorForgetBody(const unsigned char* data, size_t start, size_t end, LunaInputEvent& event) {
	size_t pos = start;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (field == 1 && wireType == 0) {
			uint64_t id = 0;
			if (!ReadVarint(data, end, pos, id))
				return false;
			event.forgetCursorIds.push_back(id);
		} else if (field == 1 && wireType == 2) {
			uint64_t len = 0;
			if (!ReadVarint(data, end, pos, len) || len > (uint64_t)(end - pos))
				return false;
			size_t packedEnd = pos + (size_t)len;
			while (pos < packedEnd) {
				uint64_t id = 0;
				if (!ReadVarint(data, packedEnd, pos, id))
					return false;
				event.forgetCursorIds.push_back(id);
			}
		} else {
			if (!SkipField(data, end, pos, wireType))
				return false;
		}
	}
	event.kind = LUNA_IN_CURSOR_FORGET;
	return true;
}

bool ParseCursorImageMeta(const unsigned char* data, size_t start, size_t end,
	uint64_t& id, int& width, int& height, int& hotX, int& hotY, uint64_t& format) {
	id = 0;
	width = 0;
	height = 0;
	hotX = 0;
	hotY = 0;
	format = CURSOR_FORMAT_ARGB;
	size_t pos = start;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (wireType != 0) {
			if (!SkipField(data, end, pos, wireType))
				return false;
			continue;
		}
		uint64_t value = 0;
		if (!ReadVarint(data, end, pos, value))
			return false;
		int number = (int)(value > (1u << 20) ? (1u << 20) : value);
		if (field == 1)
			id = value;
		else if (field == 10)
			width = number;
		else if (field == 11)
			height = number;
		else if (field == 20)
			hotX = number;
		else if (field == 21)
			hotY = number;
		else if (field == 30)
			format = value;
	}
	return true;
}

bool ParseCursorBody(const unsigned char* data, size_t totalSize, uint32_t protoLen, uint32_t trailingLen,
	size_t start, size_t end, LunaInputEvent& event) {
	bool sawImage = false;
	bool imageIsArgb = false;
	uint64_t imgId = 0;
	int imgWidth = 0;
	int imgHeight = 0;
	int imgHotX = 0;
	int imgHotY = 0;

	size_t pos = start;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (field == 1 && wireType == 0) {
			uint64_t id = 0;
			if (!ReadVarint(data, end, pos, id))
				return false;
			event.cursorId = id;
		} else if (field == 10 && wireType == 2) {
			uint64_t len = 0;
			if (!ReadVarint(data, end, pos, len) || len > (uint64_t)(end - pos))
				return false;
			size_t metaStart = pos;
			size_t metaEnd = pos + (size_t)len;
			pos = metaEnd;
			if (!sawImage) {
				uint64_t id = 0;
				int w = 0, h = 0, hx = 0, hy = 0;
				uint64_t fmt = CURSOR_FORMAT_ARGB;
				if (!ParseCursorImageMeta(data, metaStart, metaEnd, id, w, h, hx, hy, fmt))
					return false;
				sawImage = true;
				if (fmt == CURSOR_FORMAT_ARGB) {
					imageIsArgb = true;
					imgId = id;
					imgWidth = w;
					imgHeight = h;
					imgHotX = hx;
					imgHotY = hy;
				}
			}
		} else {
			if (!SkipField(data, end, pos, wireType))
				return false;
		}
	}

	event.kind = LUNA_IN_CURSOR_IMAGE;

	if (imageIsArgb && trailingLen > 0 && imgWidth > 0 && imgHeight > 0
		&& imgWidth <= MAX_CURSOR_SIDE && imgHeight <= MAX_CURSOR_SIDE) {
		size_t pad = (8 - (protoLen % 8)) % 8;
		size_t offset = LUNA_SERVER_HEADER_SIZE + protoLen + pad;
		size_t bytes = (size_t)imgWidth * (size_t)imgHeight * 4;
		if (trailingLen >= bytes && offset <= totalSize && totalSize - offset >= bytes) {
			event.cursorRgba.resize(bytes);
			bool transparent = true;
			for (size_t i = 0; i < bytes; i += 4) {
				unsigned char a = data[offset + i];
				unsigned char r = data[offset + i + 1];
				unsigned char g = data[offset + i + 2];
				unsigned char b = data[offset + i + 3];
				event.cursorRgba[i] = r;
				event.cursorRgba[i + 1] = g;
				event.cursorRgba[i + 2] = b;
				event.cursorRgba[i + 3] = a;
				if (a != 0)
					transparent = false;
			}
			event.hasCursorImage = true;
			event.cursorWidth = imgWidth;
			event.cursorHeight = imgHeight;
			event.cursorHotspotX = ClampInt(imgHotX, 0, imgWidth - 1);
			event.cursorHotspotY = ClampInt(imgHotY, 0, imgHeight - 1);
			event.cursorTransparent = transparent;
			if (imgId == 0)
				imgId = event.cursorId;
			if (event.cursorId == 0)
				event.cursorId = imgId;
		}
	}
	return true;
}

bool MapVkToKeyName(unsigned int vk, unsigned int scancode, char* outBuf, size_t outSize, int& location) {
	location = LUNA_KEY_STANDARD;
	if (!outBuf || outSize < 2)
		return false;

	if (vk >= 'A' && vk <= 'Z') {
		outBuf[0] = (char)('a' + (vk - 'A'));
		outBuf[1] = '\0';
		return true;
	}
	if (vk >= '0' && vk <= '9') {
		outBuf[0] = (char)vk;
		outBuf[1] = '\0';
		return true;
	}
	if (vk >= 0x60 && vk <= 0x69) {
		outBuf[0] = (char)('0' + (vk - 0x60));
		outBuf[1] = '\0';
		location = LUNA_KEY_NUMPAD;
		return true;
	}
	if (vk >= 0x70 && vk <= 0x7B && outSize >= 4) {
		int num = (int)(vk - 0x70) + 1;
		outBuf[0] = 'F';
		if (num < 10) {
			outBuf[1] = (char)('0' + num);
			outBuf[2] = '\0';
		} else {
			outBuf[1] = '1';
			outBuf[2] = (char)('0' + (num - 10));
			outBuf[3] = '\0';
		}
		return true;
	}

	const char* name = NULL;
	switch (vk) {
	case 0x08: name = "Backspace"; break;
	case 0x09: name = "Tab"; break;
	case 0x0D: name = "Enter"; break;
	case 0x10:
		name = "Shift";
		location = (scancode == 0x36) ? LUNA_KEY_RIGHT : LUNA_KEY_LEFT;
		break;
	case 0xA0: name = "Shift"; location = LUNA_KEY_LEFT; break;
	case 0xA1: name = "Shift"; location = LUNA_KEY_RIGHT; break;
	case 0x11:
		name = "Control";
		location = ((scancode & 0xFF00) == 0xE000) ? LUNA_KEY_RIGHT : LUNA_KEY_LEFT;
		break;
	case 0xA2: name = "Control"; location = LUNA_KEY_LEFT; break;
	case 0xA3: name = "Control"; location = LUNA_KEY_RIGHT; break;
	case 0x12:
		name = "Alt";
		location = ((scancode & 0xFF00) == 0xE000) ? LUNA_KEY_RIGHT : LUNA_KEY_LEFT;
		break;
	case 0xA4: name = "Alt"; location = LUNA_KEY_LEFT; break;
	case 0xA5: name = "Alt"; location = LUNA_KEY_RIGHT; break;
	case 0x13: name = "Pause"; break;
	case 0x14: name = "CapsLock"; break;
	case 0x1B: name = "Escape"; break;
	case 0x20: name = " "; break;
	case 0x21: name = "PageUp"; break;
	case 0x22: name = "PageDown"; break;
	case 0x23: name = "End"; break;
	case 0x24: name = "Home"; break;
	case 0x25: name = "ArrowLeft"; break;
	case 0x26: name = "ArrowUp"; break;
	case 0x27: name = "ArrowRight"; break;
	case 0x28: name = "ArrowDown"; break;
	case 0x2D: name = "Insert"; break;
	case 0x2E: name = "Delete"; break;
	case 0x5B: name = "Meta"; location = LUNA_KEY_LEFT; break;
	case 0x5C: name = "Meta"; location = LUNA_KEY_RIGHT; break;
	case 0x6A: name = "*"; location = LUNA_KEY_NUMPAD; break;
	case 0x6B: name = "+"; location = LUNA_KEY_NUMPAD; break;
	case 0x6D: name = "-"; location = LUNA_KEY_NUMPAD; break;
	case 0x6E: name = "."; location = LUNA_KEY_NUMPAD; break;
	case 0x6F: name = "/"; location = LUNA_KEY_NUMPAD; break;
	case 0x90: name = "NumLock"; break;
	case 0x91: name = "ScrollLock"; break;
	case 0xBA: name = ";"; break;
	case 0xBB: name = "="; break;
	case 0xBC: name = ","; break;
	case 0xBD: name = "-"; break;
	case 0xBE: name = "."; break;
	case 0xBF: name = "/"; break;
	case 0xC0: name = "`"; break;
	case 0xDB: name = "["; break;
	case 0xDC: name = "\\"; break;
	case 0xDD: name = "]"; break;
	case 0xDE: name = "'"; break;
	default: return false;
	}

	size_t len = strlen(name);
	if (len + 1 > outSize)
		return false;
	memcpy(outBuf, name, len + 1);
	return true;
}

}  // namespace

const char* LunaInputChannelLabel() {
	return "inputChannel";
}

const char* LunaClientChannelLabel() {
	return "clientMessageChannel";
}

int LunaInputChannelStream() {
	return STREAM_INPUT;
}

int LunaClientChannelStream() {
	return STREAM_CLIENT;
}

std::vector<std::string> LunaRequestedChannels() {
	std::vector<std::string> channels;
	channels.push_back("display");
	channels.push_back("input");
	channels.push_back("audio");
	channels.push_back("control");
	return channels;
}

uint64_t LunaWallClockMs() {
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime;
	const uint64_t epochDiff = 116444736000000000ULL;
	if (ticks < epochDiff)
		return 0;
	return (ticks - epochDiff) / 10000ULL;
}

LunaDisplayRequest LunaDefaultDisplayRequest() {
	LunaDisplayRequest request;
	request.width = 1280;
	request.height = 720;
	request.fps = 60;
	request.minBitrate = 4000000;
	request.maxBitrate = 10000000;
	request.startBitrate = 6000000;
	request.dynamicDownsampling = false;
	return request;
}

LunaBytes LunaEncodeSessionHello() {
	LunaBytes hello;
	PutFieldString(hello, 1, "server-reconfigure");
	PutFieldString(hello, 1, "client-display-config-flag");
	return WrapMessage(CLIENT_HELLO_FIELD, hello);
}

LunaBytes LunaEncodeDisplayRequest(const LunaDisplayRequest& request) {
	LunaBytes resolution;
	PutFieldVarint(resolution, 1, request.width > 0 ? (uint64_t)request.width : 0);
	PutFieldVarint(resolution, 2, request.height > 0 ? (uint64_t)request.height : 0);

	LunaBytes mode;
	PutFieldMessage(mode, 1, resolution);
	PutFieldVarint(mode, 2, request.fps > 0 ? (uint64_t)request.fps : 0);
	LunaBytes empty;
	PutFieldMessage(mode, 3, empty);

	LunaBytes tuning;
	PutFieldVarint(tuning, 2, 100);
	PutFieldVarint(tuning, 3, 52);
	PutFieldVarint(tuning, 5, 4);

	LunaBytes display;
	PutFieldVarint(display, 1, 1);
	PutFieldMessage(display, 3, mode);
	PutFieldMessage(display, 4, tuning);
	if (request.dynamicDownsampling)
		PutFieldString(display, 5, "dynamic-downsampling");
	PutFieldVarint(display, 6, request.minBitrate);
	PutFieldVarint(display, 7, request.maxBitrate);
	PutFieldVarint(display, 8, request.startBitrate);
	PutFieldVarint(display, 9, 1);

	return WrapMessage(CLIENT_DISPLAY_FIELD, display);
}

LunaBytes LunaEncodeClientInfo() {
	LunaBytes info;
	PutFieldString(info, 1, "Chrome");
	PutFieldString(info, 2, "141.0.0.0");
	PutFieldString(info, 3, "Windows");
	PutFieldString(info, 4, "Windows");
	PutFieldString(info, 5, "Windows");
	PutFieldString(info, 6, "10");

	LunaBytes client;
	PutFieldMessage(client, 1, info);
	return WrapMessage(CLIENT_INFO_FIELD, client);
}

std::vector<LunaBytes> LunaStartupMessages() {
	return LunaStartupMessagesFor(LunaDefaultDisplayRequest());
}

std::vector<LunaBytes> LunaStartupMessagesFor(const LunaDisplayRequest& request) {
	std::vector<LunaBytes> messages;
	messages.push_back(LunaEncodeSessionHello());
	messages.push_back(LunaEncodeDisplayRequest(request));
	messages.push_back(LunaEncodeClientInfo());
	return messages;
}

LunaBytes LunaEncodePing(uint64_t nowMs) {
	LunaBytes ping;
	PutFieldVarint(ping, 1, nowMs);
	return WrapMessage(CLIENT_PING_FIELD, ping);
}

uint32_t LunaServerMessageField(const unsigned char* data, size_t length) {
	if (!data || length <= LUNA_SERVER_HEADER_SIZE)
		return 0;
	uint32_t protoLen = ReadLe32(data + 8);
	if (protoLen == 0 || protoLen > length - LUNA_SERVER_HEADER_SIZE)
		return 0;
	size_t end = LUNA_SERVER_HEADER_SIZE + protoLen;
	size_t pos = LUNA_SERVER_HEADER_SIZE;
	uint64_t key = 0;
	if (!ReadVarint(data, end, pos, key))
		return 0;
	return (uint32_t)(key >> 3);
}

void LunaInputInit(LunaInputEncoder& encoder) {
	for (int i = 0; i < LUNA_MAX_GAMEPADS; i++)
		encoder.sequences[i] = 0;
	encoder.clockMs = NULL;
	encoder.startMs = LunaWallClockMs();
}

LunaBytes LunaEncodeInputReady(LunaInputEncoder&) {
	LunaBytes empty;
	return WrapMessage(INPUT_READY_FIELD, empty);
}

LunaBytes LunaEncodeGamepad(LunaInputEncoder& encoder, int slot, const XINPUT_GAMEPAD& pad) {
	if (slot < 0 || slot >= LUNA_MAX_GAMEPADS)
		return LunaBytes();
	uint64_t nowMs = EncoderNowMs(encoder);
	LunaBytes timing = BuildTiming(nowMs, TIMING_CLASS_GAMEPAD, false, 0);

	LunaBytes body;
	PutFieldVarint(body, 1, (uint64_t)slot);
	PutFieldVarint(body, 2, ++encoder.sequences[slot]);
	PutFieldVarint(body, 3, pad.wButtons);
	PutFieldVarint(body, 4, TriggerToLuna(pad.bLeftTrigger));
	PutFieldVarint(body, 5, TriggerToLuna(pad.bRightTrigger));
	PutFieldVarint(body, 6, AxisToLuna(pad.sThumbLX));
	PutFieldVarint(body, 7, AxisToLuna(pad.sThumbLY));
	PutFieldVarint(body, 8, AxisToLuna(pad.sThumbRX));
	PutFieldVarint(body, 9, AxisToLuna(pad.sThumbRY));
	PutFieldMessage(body, 12, timing);

	return WrapMessage(INPUT_GAMEPAD_STATE_FIELD, body);
}

LunaBytes LunaEncodeGamepadConnection(LunaInputEncoder&, int slot, bool connected) {
	if (slot < 0 || slot >= LUNA_MAX_GAMEPADS)
		return LunaBytes();
	LunaBytes event;
	PutFieldVarint(event, 1, (uint64_t)slot);
	PutFieldVarint(event, 2, connected ? 0 : 1);
	return WrapMessage(INPUT_GAMEPAD_CONN_FIELD, event);
}

LunaBytes LunaEncodeMouseMove(LunaInputEncoder& encoder, int dx, int dy) {
	return LunaEncodeMouseMoveAt(encoder, dx, dy, 0.0, 0.0);
}

LunaBytes LunaEncodeMouseMoveAt(LunaInputEncoder& encoder, int dx, int dy, double xPercent, double yPercent) {
	uint64_t nowMs = EncoderNowMs(encoder);
	LunaBytes event;
	PutFieldInt32(event, 3, dx);
	PutFieldInt32(event, 4, dy);
	PutFieldDouble(event, 5, ClampPercent(xPercent));
	PutFieldDouble(event, 6, ClampPercent(yPercent));
	PutFieldMessage(event, 8, BuildTiming(nowMs, TIMING_CLASS_POINTER, true, TIMING_EVENT_MOTION));
	return WrapMessage(INPUT_POINTER_MOTION_FIELD, event);
}

LunaBytes LunaEncodeMouseButton(LunaInputEncoder& encoder, int button, bool down) {
	uint64_t nowMs = EncoderNowMs(encoder);
	LunaBytes event;
	PutFieldVarint(event, 1, button > 0 ? (uint64_t)button : 0);
	PutFieldMessage(event, 8, BuildTiming(nowMs, TIMING_CLASS_POINTER, true,
		down ? TIMING_EVENT_PRESS : TIMING_EVENT_RELEASE));
	return WrapMessage(down ? INPUT_MOUSE_DOWN_FIELD : INPUT_MOUSE_UP_FIELD, event);
}

LunaBytes LunaEncodeMouseWheel(LunaInputEncoder& encoder, int axis, int value) {
	uint64_t nowMs = EncoderNowMs(encoder);
	LunaBytes event;
	PutFieldVarint(event, 1, axis == 0 ? 0 : 1);
	PutFieldInt32(event, 2, value);
	PutFieldMessage(event, 8, BuildTiming(nowMs, TIMING_CLASS_POINTER, true, TIMING_EVENT_MOTION));
	return WrapMessage(INPUT_MOUSE_WHEEL_FIELD, event);
}

LunaBytes LunaEncodeKey(LunaInputEncoder& encoder, unsigned int windowsVirtualKey, unsigned int scancode, bool down) {
	char keyName[16];
	int location = LUNA_KEY_STANDARD;
	if (!MapVkToKeyName(windowsVirtualKey, scancode, keyName, sizeof(keyName), location))
		return LunaBytes();
	return LunaEncodeKeyName(encoder, keyName, location, down);
}

LunaBytes LunaEncodeKeyName(LunaInputEncoder& encoder, const char* key, int location, bool down) {
	if (!key || key[0] == '\0')
		return LunaBytes();
	uint64_t nowMs = EncoderNowMs(encoder);
	LunaBytes event;
	PutFieldString(event, 1, key);
	PutFieldVarint(event, 2, location > 0 ? (uint64_t)location : 0);
	PutFieldMessage(event, 8, BuildTiming(nowMs, TIMING_CLASS_KEYBOARD, true,
		down ? TIMING_EVENT_PRESS : TIMING_EVENT_RELEASE));
	return WrapMessage(down ? INPUT_KEY_DOWN_FIELD : INPUT_KEY_UP_FIELD, event);
}

LunaBytes LunaEncodePointerModeAck() {
	LunaBytes empty;
	return WrapMessage(INPUT_POINTER_MODE_ACK_FIELD, empty);
}

LunaBytes LunaEncodeCursorImageRequest(uint64_t cursorId) {
	LunaBytes packed;
	PutVarint(packed, cursorId);
	LunaBytes request;
	PutFieldBytes(request, 1, &packed[0], packed.size());
	PutFieldVarint(request, 10, CURSOR_FORMAT_ARGB);
	return WrapMessage(INPUT_CURSOR_REQUEST_FIELD, request);
}

bool LunaParseInputEvent(const unsigned char* data, size_t length, LunaInputEvent& event) {
	ResetInputEvent(event);
	if (!data || length <= LUNA_SERVER_HEADER_SIZE)
		return false;
	uint32_t protoLen = ReadLe32(data + 8);
	uint32_t trailingLen = ReadLe32(data + 12);
	if (protoLen > length - LUNA_SERVER_HEADER_SIZE)
		return false;

	size_t pos = LUNA_SERVER_HEADER_SIZE;
	size_t end = LUNA_SERVER_HEADER_SIZE + protoLen;
	while (pos < end) {
		uint64_t key = 0;
		if (!ReadVarint(data, end, pos, key))
			return false;
		uint32_t field = (uint32_t)(key >> 3);
		uint32_t wireType = (uint32_t)(key & 7);
		if (wireType == 2) {
			uint64_t len = 0;
			if (!ReadVarint(data, end, pos, len) || len > (uint64_t)(end - pos))
				return false;
			size_t bodyStart = pos;
			size_t bodyEnd = pos + (size_t)len;
			pos = bodyEnd;

			if (field == SERVER_RUMBLE_FIELD)
				return ParseRumbleBody(data, bodyStart, bodyEnd, event);
			if (field == SERVER_POINTER_MODE_FIELD)
				return ParsePointerModeBody(data, bodyStart, bodyEnd, event);
			if (field == SERVER_CURSOR_FIELD)
				return ParseCursorBody(data, length, protoLen, trailingLen, bodyStart, bodyEnd, event);
			if (field == SERVER_CURSOR_FORGET_FIELD)
				return ParseCursorForgetBody(data, bodyStart, bodyEnd, event);
			if (field == SERVER_CURSOR_FORGET_ALL_FIELD) {
				event.kind = LUNA_IN_CURSOR_FORGET_ALL;
				return true;
			}
		} else {
			if (!SkipField(data, end, pos, wireType))
				return false;
		}
	}
	return false;
}
