#include "luna_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t g_fakeNowMs = 1000;

static uint64_t FakeClockMs() {
	return g_fakeNowMs;
}

static void CheckBytes(const char* name, const LunaBytes& actual, const unsigned char* expected, size_t expectedLen) {
	if (actual.size() != expectedLen || (expectedLen > 0 && memcmp(&actual[0], expected, expectedLen) != 0)) {
		printf("FAIL %s: expected %u bytes, got %u bytes\n", name, (unsigned)expectedLen, (unsigned)actual.size());
		printf("  exp:");
		for (size_t i = 0; i < expectedLen; i++)
			printf(" %02x", expected[i]);
		printf("\n  got:");
		for (size_t i = 0; i < actual.size(); i++)
			printf(" %02x", actual[i]);
		printf("\n");
		fflush(stdout);
		assert(false);
	}
}

static LunaBytes MakeServerPacket(const unsigned char* proto, size_t protoLen,
	const unsigned char* trailing, size_t trailingLen, bool padTo8) {
	LunaBytes packet(LUNA_SERVER_HEADER_SIZE, 0);
	uint32_t pLen = (uint32_t)protoLen;
	uint32_t tLen = (uint32_t)trailingLen;
	for (int i = 0; i < 4; i++) {
		packet[8 + i] = (unsigned char)((pLen >> (8 * i)) & 0xFF);
		packet[12 + i] = (unsigned char)((tLen >> (8 * i)) & 0xFF);
	}
	if (protoLen > 0)
		packet.insert(packet.end(), proto, proto + protoLen);
	if (padTo8) {
		size_t pad = (8 - (protoLen % 8)) % 8;
		for (size_t i = 0; i < pad; i++)
			packet.push_back(0);
	}
	if (trailingLen > 0)
		packet.insert(packet.end(), trailing, trailing + trailingLen);
	return packet;
}

static void TestChannelMetadata() {
	assert(strcmp(LunaInputChannelLabel(), "inputChannel") == 0);
	assert(strcmp(LunaClientChannelLabel(), "clientMessageChannel") == 0);
	assert(LunaInputChannelStream() == 1);
	assert(LunaClientChannelStream() == 3);

	std::vector<std::string> requested = LunaRequestedChannels();
	assert(requested.size() == 4);
	assert(requested[0] == "display");
	assert(requested[1] == "input");
	assert(requested[2] == "audio");
	assert(requested[3] == "control");

	assert(LunaWallClockMs() > 1700000000000ULL);
}

static void TestClientMessages() {
	// Session hello: field 30 { 1: "server-reconfigure", 1: "client-display-config-flag" }
	const unsigned char expectedHello[] = {
		0xF2, 0x01, 0x30,
		0x0A, 0x12,
		's','e','r','v','e','r','-','r','e','c','o','n','f','i','g','u','r','e',
		0x0A, 0x1A,
		'c','l','i','e','n','t','-','d','i','s','p','l','a','y','-','c','o','n','f','i','g','-','f','l','a','g'
	};
	CheckBytes("session_hello", LunaEncodeSessionHello(), expectedHello, sizeof(expectedHello));

	// Default display request: 1280x720@60, min 4M, max 10M, start 6M, dynamicDownsampling=false
	LunaDisplayRequest def = LunaDefaultDisplayRequest();
	assert(def.width == 1280 && def.height == 720 && def.fps == 60);
	assert(def.minBitrate == 4000000 && def.maxBitrate == 10000000 && def.startBitrate == 6000000);
	assert(!def.dynamicDownsampling);

	// 1280 = 0x500 -> 80 0a; 720 = 0x2d0 -> d0 05; 60 = 3c
	// 4000000 = 0x3d0900 -> 80 92 f4 01
	// 10000000 = 0x989680 -> 80 ad e2 04
	// 6000000 = 0x5b8d80 -> 80 9b ee 02
	// resolution: 08 80 0a 10 d0 05 (6)
	// mode: 0a 06 [res] 10 3c 1a 00 (12 = 0x0c)
	// tuning: 10 64 18 34 28 04 (6)
	// display: 08 01 (2) + 1a 0c [mode] (14) + 22 06 [tuning] (8) + 30 80 92 f4 01 (5) +
	//          38 80 ad e2 04 (5) + 40 80 9b ee 02 (5) + 48 01 (2) = 41 (0x29)
	const unsigned char expectedDisplay720[] = {
		0xC2, 0x02, 0x29,
		0x08, 0x01,
		0x1A, 0x0C, 0x0A, 0x06, 0x08, 0x80, 0x0A, 0x10, 0xD0, 0x05, 0x10, 0x3C, 0x1A, 0x00,
		0x22, 0x06, 0x10, 0x64, 0x18, 0x34, 0x28, 0x04,
		0x30, 0x80, 0x92, 0xF4, 0x01,
		0x38, 0x80, 0xAD, 0xE2, 0x04,
		0x40, 0x80, 0x9B, 0xEE, 0x02,
		0x48, 0x01
	};
	CheckBytes("display_720p60", LunaEncodeDisplayRequest(def), expectedDisplay720, sizeof(expectedDisplay720));

	// Display request with dynamic-downsampling enabled (1920x1080@60, 6M/30M/15M)
	LunaDisplayRequest dyn;
	dyn.width = 1920;
	dyn.height = 1080;
	dyn.fps = 60;
	dyn.minBitrate = 6000000;
	dyn.maxBitrate = 30000000;
	dyn.startBitrate = 15000000;
	dyn.dynamicDownsampling = true;
	// 1920 = 0x780 -> 80 0f; 1080 = 0x438 -> b8 08
	// 30000000 = 0x1c9c380 -> 80 87 a7 0e
	// 15000000 = 0xe4e1c0 -> c0 c3 93 07
	// "dynamic-downsampling" len 20 (0x14), field 5 -> 2a 14 ... (22 bytes)
	// display len = 41 + 22 = 63 (0x3f)
	const unsigned char expectedDisplayDyn[] = {
		0xC2, 0x02, 0x3F,
		0x08, 0x01,
		0x1A, 0x0C, 0x0A, 0x06, 0x08, 0x80, 0x0F, 0x10, 0xB8, 0x08, 0x10, 0x3C, 0x1A, 0x00,
		0x22, 0x06, 0x10, 0x64, 0x18, 0x34, 0x28, 0x04,
		0x2A, 0x14,
		'd','y','n','a','m','i','c','-','d','o','w','n','s','a','m','p','l','i','n','g',
		0x30, 0x80, 0x9B, 0xEE, 0x02,
		0x38, 0x80, 0x87, 0xA7, 0x0E,
		0x40, 0xC0, 0xC3, 0x93, 0x07,
		0x48, 0x01
	};
	CheckBytes("display_1080p60_dyn", LunaEncodeDisplayRequest(dyn), expectedDisplayDyn, sizeof(expectedDisplayDyn));

	// Client info: field 42 { 1: { 1:"Chrome", 2:"141.0.0.0", 3:"Windows", 4:"Windows", 5:"Windows", 6:"10" } }
	const unsigned char expectedClientInfo[] = {
		0xD2, 0x02, 0x34,
		0x0A, 0x32,
		0x0A, 0x06, 'C','h','r','o','m','e',
		0x12, 0x09, '1','4','1','.','0','.','0','.','0',
		0x1A, 0x07, 'W','i','n','d','o','w','s',
		0x22, 0x07, 'W','i','n','d','o','w','s',
		0x2A, 0x07, 'W','i','n','d','o','w','s',
		0x32, 0x02, '1','0'
	};
	CheckBytes("client_info", LunaEncodeClientInfo(), expectedClientInfo, sizeof(expectedClientInfo));

	// Startup message ordering
	std::vector<LunaBytes> startup = LunaStartupMessages();
	assert(startup.size() == 3);
	CheckBytes("startup[0]", startup[0], expectedHello, sizeof(expectedHello));
	CheckBytes("startup[1]", startup[1], expectedDisplay720, sizeof(expectedDisplay720));
	CheckBytes("startup[2]", startup[2], expectedClientInfo, sizeof(expectedClientInfo));

	// Ping: field 20 { 1: nowMs }
	const unsigned char expectedPing1000[] = { 0xA2, 0x01, 0x03, 0x08, 0xE8, 0x07 };
	CheckBytes("ping_1000", LunaEncodePing(1000), expectedPing1000, sizeof(expectedPing1000));

	const unsigned char expectedPingZero[] = { 0xA2, 0x01, 0x00 };
	CheckBytes("ping_0", LunaEncodePing(0), expectedPingZero, sizeof(expectedPingZero));

	// Ping with realistic Unix epoch ms: 1700000000123 = 0x18bcfe5687b
	// varint: fb d0 95 ff bc 31
	const unsigned char expectedPingEpoch[] = {
		0xA2, 0x01, 0x07, 0x08, 0xFB, 0xD0, 0x95, 0xFF, 0xBC, 0x31
	};
	CheckBytes("ping_epoch", LunaEncodePing(1700000000123ULL), expectedPingEpoch, sizeof(expectedPingEpoch));
}

static void TestServerMessageFraming() {
	assert(LunaServerMessageField(NULL, 0) == 0);
	assert(LunaServerMessageField(NULL, 32) == 0);

	unsigned char tooShort[16];
	memset(tooShort, 0, sizeof(tooShort));
	assert(LunaServerMessageField(tooShort, 16) == 0);

	// Valid field 40 message
	const unsigned char f40[] = { 0xC2, 0x02, 0x02, 0x08, 0x05 };
	LunaBytes pkt = MakeServerPacket(f40, sizeof(f40), NULL, 0, false);
	assert(LunaServerMessageField(&pkt[0], pkt.size()) == 40);

	// Valid field 60 message with trailing bytes
	const unsigned char f60[] = { 0xE2, 0x03, 0x02, 0x18, 0x7F };
	const unsigned char trail[] = { 0xAA, 0xBB };
	pkt = MakeServerPacket(f60, sizeof(f60), trail, sizeof(trail), false);
	assert(LunaServerMessageField(&pkt[0], pkt.size()) == 60);

	// Truncated declared protobuf length
	LunaBytes bad(LUNA_SERVER_HEADER_SIZE + 2, 0);
	bad[8] = 10;
	bad[16] = 0xC2;
	bad[17] = 0x02;
	assert(LunaServerMessageField(&bad[0], bad.size()) == 0);

	// Zero declared protobuf length
	LunaBytes zeroLen(LUNA_SERVER_HEADER_SIZE + 4, 0);
	zeroLen[16] = 0xC2;
	zeroLen[17] = 0x02;
	assert(LunaServerMessageField(&zeroLen[0], zeroLen.size()) == 0);
}

static void TestGamepadAndReady() {
	LunaInputEncoder enc;
	LunaInputInit(enc);
	enc.clockMs = FakeClockMs;
	g_fakeNowMs = 1000;

	const unsigned char expectedReady[] = { 0xA2, 0x02, 0x00 };
	CheckBytes("input_ready", LunaEncodeInputReady(enc), expectedReady, sizeof(expectedReady));

	// Neutral slot 0, seq=1
	XINPUT_GAMEPAD neutral;
	memset(&neutral, 0, sizeof(neutral));
	const unsigned char expectedNeutral[] = {
		0xC2, 0x06, 0x1C,
		0x10, 0x01,                   // f2 seq = 1
		0x30, 0xFF, 0xFF, 0x01,       // f6 lx = 32767
		0x38, 0xFF, 0xFF, 0x01,       // f7 ly = 32767
		0x40, 0xFF, 0xFF, 0x01,       // f8 rx = 32767
		0x48, 0xFF, 0xFF, 0x01,       // f9 ry = 32767
		0x62, 0x08,                   // f12 timing
		0x08, 0xE8, 0x07,             //   f1 = 1000
		0x18, 0x04,                   //   f3 = 4 (gamepad)
		0x40, 0xE8, 0x07              //   f8 = 1000
	};
	CheckBytes("gamepad_neutral_slot0", LunaEncodeGamepad(enc, 0, neutral), expectedNeutral, sizeof(expectedNeutral));

	// Slot 1: buttons = A|B|DPAD_UP (0x3001 -> 81 60), lt = 255 (65534 -> fe ff 03), rt = 128 (32895 -> ff 80 02),
	// lx = -32768 (0 omitted), ly = 32767 (65534 -> fe ff 03), rx = -32767 (0 omitted), ry = 0 (32767 -> ff ff 01)
	XINPUT_GAMEPAD active;
	active.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_DPAD_UP;
	active.bLeftTrigger = 255;
	active.bRightTrigger = 128;
	active.sThumbLX = -32768;
	active.sThumbLY = 32767;
	active.sThumbRX = -32767;
	active.sThumbRY = 0;
	const unsigned char expectedActiveSlot1[] = {
		0xC2, 0x06, 0x21,
		0x08, 0x01,                   // f1 slot = 1
		0x10, 0x01,                   // f2 seq = 1 (independent per slot)
		0x18, 0x81, 0x60,             // f3 buttons = 0x3001
		0x20, 0xFE, 0xFF, 0x03,       // f4 lt = 65534
		0x28, 0xFF, 0x80, 0x02,       // f5 rt = 32895
		0x38, 0xFE, 0xFF, 0x03,       // f7 ly = 65534
		0x48, 0xFF, 0xFF, 0x01,       // f9 ry = 32767
		0x62, 0x08,                   // f12 timing
		0x08, 0xE8, 0x07,
		0x18, 0x04,
		0x40, 0xE8, 0x07
	};
	CheckBytes("gamepad_active_slot1", LunaEncodeGamepad(enc, 1, active), expectedActiveSlot1, sizeof(expectedActiveSlot1));

	// Slot 0 second report increments only slot 0's sequence to 2
	LunaBytes slot0Second = LunaEncodeGamepad(enc, 0, neutral);
	assert(slot0Second[3] == 0x10 && slot0Second[4] == 0x02);

	// Invalid slots
	assert(LunaEncodeGamepad(enc, -1, neutral).empty());
	assert(LunaEncodeGamepad(enc, 4, neutral).empty());

	// Connection events (field 105)
	const unsigned char conn0[] = { 0xCA, 0x06, 0x00 };
	const unsigned char disc0[] = { 0xCA, 0x06, 0x02, 0x10, 0x01 };
	const unsigned char conn1[] = { 0xCA, 0x06, 0x02, 0x08, 0x01 };
	const unsigned char disc1[] = { 0xCA, 0x06, 0x04, 0x08, 0x01, 0x10, 0x01 };
	CheckBytes("conn_0_on", LunaEncodeGamepadConnection(enc, 0, true), conn0, sizeof(conn0));
	CheckBytes("conn_0_off", LunaEncodeGamepadConnection(enc, 0, false), disc0, sizeof(disc0));
	CheckBytes("conn_1_on", LunaEncodeGamepadConnection(enc, 1, true), conn1, sizeof(conn1));
	CheckBytes("conn_1_off", LunaEncodeGamepadConnection(enc, 1, false), disc1, sizeof(disc1));
	assert(LunaEncodeGamepadConnection(enc, -1, true).empty());
	assert(LunaEncodeGamepadConnection(enc, 4, false).empty());
}

static void TestMouseAndKeys() {
	LunaInputEncoder enc;
	LunaInputInit(enc);
	enc.clockMs = FakeClockMs;
	g_fakeNowMs = 1000;

	// Mouse move with percentages: dx=-5 (10-byte int32 varint), dy=7, x=50.0, y=25.5
	// 50.0 IEEE-754 LE: 00 00 00 00 00 00 49 40
	// 25.5 IEEE-754 LE: 00 00 00 00 00 80 39 40
	// timing class=1, event=2: 08 e8 07 18 01 20 02 40 e8 07 (10 bytes)
	// f3: 18 fb ff ff ff ff ff ff ff ff 01 (11)
	// f4: 20 07 (2)
	// f5: 29 [8 bytes] (9)
	// f6: 31 [8 bytes] (9)
	// f8: 42 0a [10 bytes] (12)
	// inner len = 43 (0x2b)
	const unsigned char expectedMoveAt[] = {
		0x9A, 0x02, 0x2B,
		0x18, 0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01,
		0x20, 0x07,
		0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x49, 0x40,
		0x31, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x39, 0x40,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_move_at", LunaEncodeMouseMoveAt(enc, -5, 7, 50.0, 25.5), expectedMoveAt, sizeof(expectedMoveAt));

	// Clamping: 150.0 -> 100.0 (00 00 00 00 00 00 59 40), -3.0 -> 0.0 (omitted)
	const unsigned char expectedMoveClamp[] = {
		0x9A, 0x02, 0x15,
		0x29, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x59, 0x40,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_move_clamp", LunaEncodeMouseMoveAt(enc, 0, 0, 150.0, -3.0), expectedMoveClamp, sizeof(expectedMoveClamp));

	// Relative-only mouse move: dx=12, dy=-3
	const unsigned char expectedMoveRel[] = {
		0x9A, 0x02, 0x19,
		0x18, 0x0C,
		0x20, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_move_rel", LunaEncodeMouseMove(enc, 12, -3), expectedMoveRel, sizeof(expectedMoveRel));

	// Mouse buttons: right down (field 50 -> 92 03), left up (field 51 -> 9a 03)
	const unsigned char expectedRightDown[] = {
		0x92, 0x03, 0x0C,
		0x08, 0x03,
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_right_down", LunaEncodeMouseButton(enc, LUNA_MOUSE_RIGHT, true), expectedRightDown, sizeof(expectedRightDown));

	const unsigned char expectedLeftUp[] = {
		0x9A, 0x03, 0x0E,
		0x08, 0x01,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x01, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_left_up", LunaEncodeMouseButton(enc, LUNA_MOUSE_LEFT, false), expectedLeftUp, sizeof(expectedLeftUp));

	// Mouse wheel: field 60 -> e2 03
	const unsigned char expectedWheelDown[] = {
		0xE2, 0x03, 0x10,
		0x08, 0x01,
		0x10, 0x78,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_wheel_y_120", LunaEncodeMouseWheel(enc, 1, LUNA_WHEEL_NOTCH), expectedWheelDown, sizeof(expectedWheelDown));

	// Horizontal wheel -120 (0xFFFFFFFFFFFFFF88 -> 88 ff ff ff ff ff ff ff ff 01)
	const unsigned char expectedWheelLeft[] = {
		0xE2, 0x03, 0x17,
		0x10, 0x88, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x01, 0x20, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("mouse_wheel_x_neg120", LunaEncodeMouseWheel(enc, 0, -LUNA_WHEEL_NOTCH), expectedWheelLeft, sizeof(expectedWheelLeft));

	// Key down via VK: 'A' (0x41) -> "a", field 100 -> a2 06
	const unsigned char expectedKeyADown[] = {
		0xA2, 0x06, 0x0D,
		0x0A, 0x01, 'a',
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_vk_a_down", LunaEncodeKey(enc, 'A', 0x1E, true), expectedKeyADown, sizeof(expectedKeyADown));

	// Key up via VK: Shift right (0x10, scancode 0x36) -> "Shift", location=2, field 101 -> aa 06
	const unsigned char expectedShiftRightUp[] = {
		0xAA, 0x06, 0x15,
		0x0A, 0x05, 'S','h','i','f','t',
		0x10, 0x02,
		0x42, 0x0A, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x20, 0x01, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_vk_rshift_up", LunaEncodeKey(enc, 0x10, 0x36, false), expectedShiftRightUp, sizeof(expectedShiftRightUp));

	// Key name helper preserves uppercase
	const unsigned char expectedKeyUpperA[] = {
		0xA2, 0x06, 0x0D,
		0x0A, 0x01, 'A',
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_name_upper_A", LunaEncodeKeyName(enc, "A", LUNA_KEY_STANDARD, true), expectedKeyUpperA, sizeof(expectedKeyUpperA));

	// Extended Control right (0x11, 0xE01D)
	const unsigned char expectedRCtrlDown[] = {
		0xA2, 0x06, 0x15,
		0x0A, 0x07, 'C','o','n','t','r','o','l',
		0x10, 0x02,
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_vk_rctrl_down", LunaEncodeKey(enc, 0x11, 0xE01D, true), expectedRCtrlDown, sizeof(expectedRCtrlDown));

	// Numpad 5 (0x65)
	const unsigned char expectedNumpad5[] = {
		0xA2, 0x06, 0x0F,
		0x0A, 0x01, '5',
		0x10, 0x03,
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_vk_numpad5", LunaEncodeKey(enc, 0x65, 0x4C, true), expectedNumpad5, sizeof(expectedNumpad5));

	// F12 (0x7B)
	const unsigned char expectedF12[] = {
		0xA2, 0x06, 0x0F,
		0x0A, 0x03, 'F','1','2',
		0x42, 0x08, 0x08, 0xE8, 0x07, 0x18, 0x02, 0x40, 0xE8, 0x07
	};
	CheckBytes("key_vk_f12", LunaEncodeKey(enc, 0x7B, 0x58, true), expectedF12, sizeof(expectedF12));

	// Unknown VK returns empty
	assert(LunaEncodeKey(enc, 0xFF, 0, true).empty());
	assert(LunaEncodeKeyName(enc, "", LUNA_KEY_STANDARD, true).empty());
	assert(LunaEncodeKeyName(enc, NULL, LUNA_KEY_STANDARD, true).empty());

	// Pointer mode ack (field 36 empty)
	const unsigned char expectedAck[] = { 0xA2, 0x02, 0x00 };
	CheckBytes("pointer_mode_ack", LunaEncodePointerModeAck(), expectedAck, sizeof(expectedAck));

	// Cursor image request (id = 3, ARGB = 1)
	const unsigned char expectedCursorReq[] = { 0xC2, 0x02, 0x05, 0x0A, 0x01, 0x03, 0x50, 0x01 };
	CheckBytes("cursor_req_3", LunaEncodeCursorImageRequest(3), expectedCursorReq, sizeof(expectedCursorReq));
}

static void TestParseInputEvents() {
	LunaInputEvent ev;

	// Rumble: field 60 { 1: slot 1, 2: seq 9, 3: heavy 200, 4: light 55 }
	const unsigned char rumbleProto[] = {
		0xE2, 0x03, 0x09,
		0x08, 0x01,
		0x10, 0x09,
		0x18, 0xC8, 0x01,
		0x20, 0x37
	};
	LunaBytes pkt = MakeServerPacket(rumbleProto, sizeof(rumbleProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_RUMBLE && ev.deviceId == 1 && ev.heavy == 200 && ev.light == 55);

	// Rumble clamp > 255
	const unsigned char rumbleClampProto[] = { 0xE2, 0x03, 0x03, 0x18, 0xAC, 0x02 };
	pkt = MakeServerPacket(rumbleClampProto, sizeof(rumbleClampProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_RUMBLE && ev.deviceId == 0 && ev.heavy == 255 && ev.light == 0);

	// Empty rumble stops motors
	const unsigned char rumbleStopProto[] = { 0xE2, 0x03, 0x00 };
	pkt = MakeServerPacket(rumbleStopProto, sizeof(rumbleStopProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_RUMBLE && ev.heavy == 0 && ev.light == 0);

	// Pointer mode with preceding marker field 2 (exact fixture)
	const unsigned char ptrModeProto[] = { 0x10, 0x07, 0x9A, 0x02, 0x04, 0x08, 0x01, 0x50, 0x01 };
	pkt = MakeServerPacket(ptrModeProto, sizeof(ptrModeProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_POINTER_MODE && ev.pointerCaptured && ev.pointerAckRequested);

	// Empty pointer mode
	const unsigned char ptrModeEmpty[] = { 0x9A, 0x02, 0x00 };
	pkt = MakeServerPacket(ptrModeEmpty, sizeof(ptrModeEmpty), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_POINTER_MODE && !ev.pointerCaptured && !ev.pointerAckRequested);

	// Cursor image (2x2 ARGB, hotspot clamped to 1,1, 2-byte pad to 8-byte boundary)
	const unsigned char cursorProto[] = {
		0xC2, 0x02, 0x13, 0x08, 0x03, 0x52, 0x0F, 0x08, 0x03, 0x50, 0x02, 0x58,
		0x02, 0xA0, 0x01, 0x01, 0xA8, 0x01, 0x05, 0xF0, 0x01, 0x01
	};
	const unsigned char argb[] = {
		0xFF, 0x10, 0x20, 0x30,
		0x80, 0x40, 0x50, 0x60,
		0x00, 0x01, 0x02, 0x03,
		0x00, 0x00, 0x00, 0x00
	};
	const unsigned char expectedRgba[] = {
		0x10, 0x20, 0x30, 0xFF,
		0x40, 0x50, 0x60, 0x80,
		0x01, 0x02, 0x03, 0x00,
		0x00, 0x00, 0x00, 0x00
	};
	pkt = MakeServerPacket(cursorProto, sizeof(cursorProto), argb, sizeof(argb), true);
	assert(pkt.size() == 16 + 22 + 2 + 16);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_IMAGE && ev.cursorId == 3 && ev.hasCursorImage);
	assert(ev.cursorWidth == 2 && ev.cursorHeight == 2);
	assert(ev.cursorHotspotX == 1 && ev.cursorHotspotY == 1);
	assert(!ev.cursorTransparent);
	CheckBytes("cursor_rgba", ev.cursorRgba, expectedRgba, sizeof(expectedRgba));

	// Transparent cursor image
	unsigned char zeroArgb[16];
	memset(zeroArgb, 0, sizeof(zeroArgb));
	pkt = MakeServerPacket(cursorProto, sizeof(cursorProto), zeroArgb, sizeof(zeroArgb), true);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_IMAGE && ev.hasCursorImage && ev.cursorTransparent);

	// Truncated pixels -> id update only
	pkt = MakeServerPacket(cursorProto, sizeof(cursorProto), argb, 8, true);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_IMAGE && ev.cursorId == 3 && !ev.hasCursorImage);

	// Cursor switch by id only
	const unsigned char cursorIdOnly[] = { 0xC2, 0x02, 0x02, 0x08, 0x05 };
	pkt = MakeServerPacket(cursorIdOnly, sizeof(cursorIdOnly), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_IMAGE && ev.cursorId == 5 && !ev.hasCursorImage);

	// Forget specific cursors (packed field 41)
	const unsigned char forgetProto[] = { 0xCA, 0x02, 0x04, 0x0A, 0x02, 0x03, 0x05 };
	pkt = MakeServerPacket(forgetProto, sizeof(forgetProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_FORGET && ev.forgetCursorIds.size() == 2);
	assert(ev.forgetCursorIds[0] == 3 && ev.forgetCursorIds[1] == 5);

	// Forget all cursors (field 42)
	const unsigned char forgetAllProto[] = { 0xD2, 0x02, 0x00 };
	pkt = MakeServerPacket(forgetAllProto, sizeof(forgetAllProto), NULL, 0, false);
	assert(LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	assert(ev.kind == LUNA_IN_CURSOR_FORGET_ALL);

	// Invalid inputs
	assert(!LunaParseInputEvent(NULL, 0, ev));
	const unsigned char malformed[] = { 0x9A, 0x02, 0x7F };
	pkt = MakeServerPacket(malformed, sizeof(malformed), NULL, 0, false);
	assert(!LunaParseInputEvent(&pkt[0], pkt.size(), ev));
	const unsigned char unknown[] = { 0x10, 0x01 };
	pkt = MakeServerPacket(unknown, sizeof(unknown), NULL, 0, false);
	assert(!LunaParseInputEvent(&pkt[0], pkt.size(), ev));
}

int main() {
	TestChannelMetadata();
	TestClientMessages();
	TestServerMessageFraming();
	TestGamepadAndReady();
	TestMouseAndKeys();
	TestParseInputEvents();
	printf("ALL LUNA_INPUT TESTS PASSED\n");
	return 0;
}
