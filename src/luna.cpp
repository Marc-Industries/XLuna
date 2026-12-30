#include "luna.h"
#include "luna_api.h"
#include "luna_auth_store.h"
#include "luna_input.h"
#include "platform.h"
#include "net.h"
#include "ui.h"
#include "webrtc.h"
#include "sdp.h"
#include "video.h"
#include "audio.h"
#include "overlay.h"
#include "settings.h"
#include "catalog.h"
#include "metadata.h"
#include "update.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace {

const unsigned int INPUT_POLL_MS = 16;
const DWORD DISPLAY_RETRY_MS = 2000;
const int DISPLAY_RETRY_MAX = 3;
const DWORD PING_INTERVAL_MS = 1000;
const DWORD PAD_IDLE_RESEND_MS = 500;
const DWORD MOUSE_MIN_INTERVAL_MS = 8;
const DWORD STATS_INTERVAL_MS = 5000;
const DWORD DEBUG_STATS_INTERVAL_MS = 250;
const DWORD CONNECT_TIMEOUT_MS = 45000;
const DWORD SILENT_TIMEOUT_MS = 6000;
const DWORD JOB_PENDING_TIMEOUT_MS = 180000;
const DWORD JOB_QUEUED_TIMEOUT_MS = 1800000;
const DWORD ERROR_DISPLAY_MS = 2500;
const size_t METADATA_INITIAL_BATCH = 24;
const DWORD METADATA_INITIAL_BUDGET_MS = 6000;

struct PendingBytes {
	DWORD dueMs;
	LunaBytes data;
};

struct LunaSessionState {
	Media* media;
	LunaInputEncoder inputEnc;
	LunaDisplayRequest displayReq;
	int inputStream;
	int clientStream;
	bool sctpChannelsRequested;
	bool sctpWasEstablished;
	bool inputChannelWasOpen;
	bool clientChannelWasOpen;
	bool sessionClosedByServer;
	bool clientStartupSent;
	bool sawVideo;
	int displayRetriesSent;
	DWORD lastDisplaySentMs;
	DWORD lastPingMs;
	bool inputReadySent;
	bool gamepadConnected;
	bool haveLastPad;
	XINPUT_GAMEPAD lastPad;
	DWORD lastPadSentMs;
	bool pointerCaptured;
	double cursorXPercent;
	double cursorYPercent;
	int pendingMouseDx;
	int pendingMouseDy;
	DWORD lastMouseMoveMs;
	bool mouseMode;
	bool comboLatched;
	DWORD startMs;
	DWORD connectedAtMs;
	DWORD lastStatsMs;
	DWORD lastVideoAtMs;
	unsigned int lastVideoPackets;
	bool streamWentSilent;
	std::vector<PendingBytes> scheduled;
	unsigned int inputSent;
	unsigned int serverClientMsgs;
	unsigned int rumbleEvents;
	unsigned int cursorEvents;
};

std::string AddressText(IN_ADDR address) {
	char text[16];
	_snprintf(text, sizeof(text), "%u.%u.%u.%u", address.S_un.S_un_b.s_b1, address.S_un.S_un_b.s_b2,
		address.S_un.S_un_b.s_b3, address.S_un.S_un_b.s_b4);
	text[sizeof(text) - 1] = 0;
	return text;
}

void SafeFormat(char* buffer, size_t size, const char* text) {
	if (!buffer || size == 0)
		return;
	_snprintf(buffer, size, "%s", text ? text : "");
	buffer[size - 1] = 0;
}

std::string FormatGenres(const std::vector<std::string>& genres) {
	std::string out;
	for (size_t i = 0; i < genres.size(); i++) {
		std::string word;
		for (size_t j = 0; j < genres[i].size(); j++) {
			unsigned char c = (unsigned char)genres[i][j];
			if (c >= 'a' && c <= 'z')
				word += (char)(c - 'a' + 'A');
			else if (c >= 'A' && c <= 'Z')
				word += (char)c;
		}
		if (!word.empty()) {
			out += word;
			out += ' ';
		}
	}
	return out;
}

bool SamePad(const XINPUT_GAMEPAD& a, const XINPUT_GAMEPAD& b) {
	return memcmp(&a, &b, sizeof(XINPUT_GAMEPAD)) == 0;
}

double ClampPercent(double value) {
	if (value < 0.0)
		return 0.0;
	if (value > 100.0)
		return 100.0;
	return value;
}

int ClampRetryMs(int retryAfterMs) {
	if (retryAfterMs < 1000)
		return 1000;
	if (retryAfterMs > 5000)
		return 5000;
	return retryAfterMs;
}

bool SleepInterruptible(DWORD totalMs) {
	DWORD deadline = Ms() + totalMs;
	while ((LONG)(deadline - Ms()) > 0) {
		if (g_quitRequested)
			return false;
		DWORD left = deadline - Ms();
		Sleep(left > 200 ? 200 : left);
	}
	return !g_quitRequested;
}

void WaitForBackRelease() {
	DWORD deadline = Ms() + 2000;
	while ((LONG)(deadline - Ms()) > 0) {
		bool held = false;
		for (DWORD i = 0; i < XUSER_MAX_COUNT; i++) {
			XINPUT_STATE st;
			if (XInputGetState(i, &st) == ERROR_SUCCESS) {
				if ((st.Gamepad.wButtons & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START)) != 0)
					held = true;
			}
		}
		if (!held)
			break;
		Sleep(50);
	}
}

void ZeroVibration() {
	XINPUT_VIBRATION vib;
	vib.wLeftMotorSpeed = 0;
	vib.wRightMotorSpeed = 0;
	for (DWORD i = 0; i < XUSER_MAX_COUNT; i++)
		XInputSetState(i, &vib);
}

LunaDisplayRequest BuildDisplayRequest(const Settings& settings) {
	LunaDisplayRequest req = LunaDefaultDisplayRequest();
	if (settings.resolution >= 0 && settings.resolution < RESOLUTION_COUNT) {
		req.width = RESOLUTION_WIDTH[settings.resolution];
		req.height = RESOLUTION_HEIGHT[settings.resolution];
	} else {
		req.width = 1280;
		req.height = 720;
	}
	if (settings.fps == 30 || settings.fps == 60)
		req.fps = settings.fps;
	if (settings.maxKbps >= 1000 && settings.maxKbps <= 15000) {
		uint32_t maxBps = (uint32_t)settings.maxKbps * 1000u;
		req.maxBitrate = maxBps;
		if (req.minBitrate > maxBps / 2u)
			req.minBitrate = maxBps / 2u;
		if (req.minBitrate < 1000000u)
			req.minBitrate = 1000000u;
		if (req.minBitrate > req.maxBitrate)
			req.minBitrate = req.maxBitrate;
		uint32_t startBps = (uint32_t)((uint64_t)maxBps * 6u / 10u);
		if (startBps < req.minBitrate)
			startBps = req.minBitrate;
		if (startBps > req.maxBitrate)
			startBps = req.maxBitrate;
		req.startBitrate = startBps;
	}
	return req;
}

std::string FindPreferredRegion(const Settings& settings, const std::vector<LunaRegion>& regions) {
	if (settings.serverProvider != "LUNA" || settings.server.empty() || settings.server == "Auto")
		return std::string();
	for (size_t i = 0; i < regions.size(); i++) {
		if (regions[i].region == settings.server)
			return regions[i].region;
	}
	return std::string();
}

struct LunaPingContext {
	CRITICAL_SECTION lock;
	bool ready;
	std::string origin;
	std::vector<LunaRegion> regions;
};

int PingRegionCallback(void* context, const std::string& regionName) {
	LunaPingContext* ctx = (LunaPingContext*)context;
	if (!ctx || !ctx->ready)
		return -1;
	std::string origin;
	LunaRegion target;
	bool found = false;
	EnterCriticalSection(&ctx->lock);
	origin = ctx->origin;
	if (regionName.empty() || regionName == "Auto") {
		if (!ctx->regions.empty()) {
			// Regions are sorted by latency; ping the fastest measured (or first) region.
			target = ctx->regions[0];
			found = true;
		}
	} else {
		for (size_t i = 0; i < ctx->regions.size(); i++) {
			if (ctx->regions[i].region == regionName) {
				target = ctx->regions[i];
				found = true;
				break;
			}
		}
	}
	LeaveCriticalSection(&ctx->lock);
	if (!found)
		return -1;
	int ms = LunaPingRegion(origin, target);
	if (ms >= 0) {
		EnterCriticalSection(&ctx->lock);
		for (size_t i = 0; i < ctx->regions.size(); i++) {
			if (ctx->regions[i].region == target.region) {
				ctx->regions[i].latencyMs = ms;
				break;
			}
		}
		LeaveCriticalSection(&ctx->lock);
	}
	return ms;
}

std::string TodayIsoDate() {
	SYSTEMTIME st;
	GetLocalTime(&st);
	char buf[16];
	_snprintf(buf, sizeof(buf), "%04u-%02u-%02u", (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay);
	buf[sizeof(buf) - 1] = 0;
	return buf;
}

void BuildCatalogGames(const std::vector<LunaShelf>& shelves, std::vector<Game>& games,
	std::vector<LunaGame>& lunaGames) {
	games.clear();
	lunaGames.clear();
	for (size_t s = 0; s < shelves.size(); s++) {
		const LunaShelf& shelf = shelves[s];
		for (size_t g = 0; g < shelf.games.size(); g++) {
			const LunaGame& src = shelf.games[g];
			std::string appId = !src.asin.empty() ? src.asin : src.gameId;
			if (appId.empty() || src.title.empty())
				continue;
			int existingIdx = -1;
			for (size_t k = 0; k < games.size(); k++) {
				if (games[k].appId == appId) {
					existingIdx = (int)k;
					break;
				}
			}
			if (existingIdx >= 0) {
				if (games[existingIdx].lastPlayed.empty() && !src.lastPlayed.empty()) {
					games[existingIdx].lastPlayed = src.lastPlayed;
					lunaGames[existingIdx].lastPlayed = src.lastPlayed;
					if (!games[existingIdx].stores.empty() &&
						games[existingIdx].stores[0].lastPlayed.empty())
						games[existingIdx].stores[0].lastPlayed = src.lastPlayed;
				}
				continue;
			}

			Game dst;
			dst.appId = appId;
			dst.title = src.title;
			dst.store = "LUNA";
			dst.art = !src.imagePortrait.empty() ? src.imagePortrait : src.imageLandscape;
			dst.hero = !src.imageLandscape.empty() ? src.imageLandscape : src.imagePortrait;
			dst.description = src.description;
			dst.genres = FormatGenres(src.genres);
			dst.developer = src.developer;
			dst.publisher = src.publisher;
			if (!src.ageRating.empty())
				dst.ageRating = src.ageRating;
			dst.lastPlayed = src.lastPlayed;
			dst.metacritic = -1;

			GameStore gs;
			gs.appId = appId;
			gs.store = "LUNA";
			gs.lastPlayed = dst.lastPlayed;
			gs.owned = true;
			gs.selected = true;
			dst.stores.push_back(gs);

			games.push_back(dst);
			lunaGames.push_back(src);
		}
	}
}

bool FindLunaGame(const std::vector<LunaGame>& lunaGames, const std::string& appId, LunaGame& out) {
	for (size_t i = 0; i < lunaGames.size(); i++) {
		std::string key = !lunaGames[i].asin.empty() ? lunaGames[i].asin : lunaGames[i].gameId;
		if (key == appId || lunaGames[i].asin == appId || lunaGames[i].gameId == appId) {
			out = lunaGames[i];
			return true;
		}
	}
	return false;
}

bool GameNeedsMetadata(const Game& g) {
	return g.description.size() < 40 || g.developer.empty() || g.publisher.empty() || g.metacritic < 0;
}

void EnrichCatalogBatch(std::vector<Game>& games, size_t maxNetFetches, DWORD budgetMs) {
	DWORD start = Ms();
	size_t processed = 0;
	size_t netFetches = 0;
	for (size_t i = 0; i < games.size() && !g_quitRequested; i++) {
		if (!GameNeedsMetadata(games[i]))
			continue;
		DWORD before = Ms();
		if (before - start >= budgetMs || netFetches >= maxNetFetches) {
			// Still apply anything already present in disk/memory cache instantaneously?
			// MetadataEnrichGame skips network only if cached; guard by elapsed > 15 ms as proxy for network call.
			if (netFetches >= maxNetFetches || before - start >= budgetMs)
				break;
		}
		MetadataEnrichGame(games[i]);
		processed++;
		if (Ms() - before > 20)
			netFetches++;
	}
	if (processed > 0)
		Log("Metadata: enriched %u catalog games (%u net lookups) in %u ms",
			(unsigned)processed, (unsigned)netFetches, (unsigned)(Ms() - start));
}

void UpdateLibraryMetadata(Game* libGame, const LunaGame& detail, bool started) {
	if (!libGame)
		return;
	if (started)
		libGame->lastPlayed = TodayIsoDate();
	else if (libGame->lastPlayed.empty() && !detail.lastPlayed.empty())
		libGame->lastPlayed = detail.lastPlayed;
	for (size_t i = 0; i < libGame->stores.size(); i++) {
		if (libGame->stores[i].store == "LUNA" || libGame->stores[i].appId == libGame->appId) {
			if (started || libGame->stores[i].lastPlayed.empty())
				libGame->stores[i].lastPlayed = libGame->lastPlayed;
			break;
		}
	}
	if (!detail.description.empty() && libGame->description.size() < detail.description.size())
		libGame->description = detail.description;
	if (!detail.developer.empty() && libGame->developer.empty())
		libGame->developer = detail.developer;
	if (!detail.publisher.empty() && libGame->publisher.empty())
		libGame->publisher = detail.publisher;
	if (!detail.imageLandscape.empty() && libGame->hero.empty())
		libGame->hero = detail.imageLandscape;
	if (libGame->genres.empty() && !detail.genres.empty())
		libGame->genres = FormatGenres(detail.genres);
	if (GameNeedsMetadata(*libGame))
		MetadataEnrichGame(*libGame);
}

Game* FindLibraryGame(std::vector<Game>& library, const std::string& appId) {
	for (size_t i = 0; i < library.size(); i++) {
		if (library[i].appId == appId)
			return &library[i];
	}
	return NULL;
}

std::string SyncShelves(const LunaAccount& account, std::vector<Game>& games, std::vector<LunaGame>& lunaGames) {
	std::vector<LunaShelf> shelves;
	std::string error;
	UiSetStatus("Aggiornamento catalogo Luna");
	if (!LunaFetchShelves(account, shelves, error)) {
		Log("Luna catalog refresh failed: %s", error.c_str());
		return "Aggiornamento fallito";
	}
	BuildCatalogGames(shelves, games, lunaGames);
	std::vector<std::string> currentTitles;
	currentTitles.reserve(games.size());
	for (size_t i = 0; i < games.size(); i++)
		currentTitles.push_back(games[i].title);
	MetadataPruneCache(currentTitles);
	EnrichCatalogBatch(games, METADATA_INITIAL_BATCH, METADATA_INITIAL_BUDGET_MS);
	MetadataSaveCache();
	char note[64];
	_snprintf(note, sizeof(note), "%u giochi", (unsigned)games.size());
	note[sizeof(note) - 1] = 0;
	Log("Luna catalog refreshed: %u shelves, %u games", (unsigned)shelves.size(), (unsigned)games.size());
	return note;
}

std::vector<ProfileChoice> ToProfileChoices(const LunaAccount& account) {
	std::vector<ProfileChoice> choices;
	choices.reserve(account.profiles.size());
	for (size_t i = 0; i < account.profiles.size(); i++) {
		ProfileChoice c;
		c.id = account.profiles[i].id;
		c.name = account.profiles[i].name;
		c.avatarUrl = account.profiles[i].avatarUrl;
		choices.push_back(c);
	}
	return choices;
}

bool SendChannelBytes(LunaSessionState& state, int stream, const LunaBytes& bytes) {
	if (!state.media || stream < 0 || bytes.empty())
		return false;
	if (!MediaChannelOpen(state.media, stream))
		return false;
	return MediaChannelSend(state.media, stream, &bytes[0], bytes.size());
}

void ScheduleBytes(LunaSessionState& state, DWORD delayMs, const LunaBytes& bytes) {
	if (bytes.empty())
		return;
	PendingBytes p;
	p.dueMs = Ms() + delayMs;
	p.data = bytes;
	state.scheduled.push_back(p);
}

void FlushScheduled(LunaSessionState& state) {
	if (state.inputStream < 0 || !MediaChannelOpen(state.media, state.inputStream))
		return;
	DWORD now = Ms();
	size_t i = 0;
	while (i < state.scheduled.size()) {
		if ((LONG)(now - state.scheduled[i].dueMs) >= 0) {
			SendChannelBytes(state, state.inputStream, state.scheduled[i].data);
			state.scheduled.erase(state.scheduled.begin() + (int)i);
		} else {
			i++;
		}
	}
}

void FlushPendingMouse(LunaSessionState& state, bool force) {
	if (state.pendingMouseDx == 0 && state.pendingMouseDy == 0)
		return;
	if (state.inputStream < 0 || !state.inputReadySent || !MediaChannelOpen(state.media, state.inputStream))
		return;
	DWORD now = Ms();
	if (!force && now - state.lastMouseMoveMs < MOUSE_MIN_INTERVAL_MS)
		return;
	int dx = state.pendingMouseDx;
	int dy = state.pendingMouseDy;
	state.pendingMouseDx = 0;
	state.pendingMouseDy = 0;
	state.lastMouseMoveMs = now;
	LunaBytes packet;
	if (state.pointerCaptured)
		packet = LunaEncodeMouseMove(state.inputEnc, dx, dy);
	else
		packet = LunaEncodeMouseMoveAt(state.inputEnc, dx, dy, state.cursorXPercent, state.cursorYPercent);
	if (SendChannelBytes(state, state.inputStream, packet))
		state.inputSent++;
}

const char* ShiftedKeyName(const KeyStroke& key) {
	if (key.keycode >= 'A' && key.keycode <= 'Z') {
		static char letter[2];
		letter[0] = (char)key.keycode;
		letter[1] = 0;
		return letter;
	}
	switch (key.keycode) {
	case '0': return ")";
	case '1': return "!";
	case '2': return "@";
	case '3': return "#";
	case '4': return "$";
	case '5': return "%";
	case '6': return "^";
	case '7': return "&";
	case '8': return "*";
	case '9': return "(";
	case 0xBD: return "_";
	case 0xBB: return "+";
	case 0xDB: return "{";
	case 0xDD: return "}";
	case 0xDC: return "|";
	case 0xBA: return ":";
	case 0xDE: return "\"";
	case 0xC0: return "~";
	case 0xBC: return "<";
	case 0xBE: return ">";
	case 0xBF: return "?";
	default: return NULL;
	}
}

bool LunaOverlayMove(void* context, int dx, int dy) {
	LunaSessionState* state = (LunaSessionState*)context;
	if (!state || !state->inputReadySent || state->inputStream < 0 || !MediaChannelOpen(state->media, state->inputStream))
		return false;
	state->pendingMouseDx += dx;
	state->pendingMouseDy += dy;
	double w = state->displayReq.width > 0 ? (double)state->displayReq.width : 1280.0;
	double h = state->displayReq.height > 0 ? (double)state->displayReq.height : 720.0;
	state->cursorXPercent = ClampPercent(state->cursorXPercent + (double)dx * 100.0 / w);
	state->cursorYPercent = ClampPercent(state->cursorYPercent + (double)dy * 100.0 / h);
	FlushPendingMouse(*state, false);
	return true;
}

bool LunaOverlayButton(void* context, MouseButton button, bool down) {
	LunaSessionState* state = (LunaSessionState*)context;
	if (!state || !state->inputReadySent || state->inputStream < 0 || !MediaChannelOpen(state->media, state->inputStream))
		return false;
	int lunaButton = LUNA_MOUSE_LEFT;
	if (button == MOUSE_MIDDLE)
		lunaButton = LUNA_MOUSE_MIDDLE;
	else if (button == MOUSE_RIGHT)
		lunaButton = LUNA_MOUSE_RIGHT;
	LunaBytes packet = LunaEncodeMouseButton(state->inputEnc, lunaButton, down);
	bool ok = SendChannelBytes(*state, state->inputStream, packet);
	if (ok) {
		state->inputSent++;
		if (!down)
			ScheduleBytes(*state, 16, packet);
	}
	return ok;
}

bool LunaOverlayKey(void* context, const KeyStroke& key, bool down) {
	LunaSessionState* state = (LunaSessionState*)context;
	if (!state || !state->inputReadySent || state->inputStream < 0 || !MediaChannelOpen(state->media, state->inputStream))
		return false;
	LunaBytes packet;
	if ((key.modifiers & KEY_SHIFT) != 0) {
		const char* shifted = ShiftedKeyName(key);
		if (shifted)
			packet = LunaEncodeKeyName(state->inputEnc, shifted, LUNA_KEY_STANDARD, down);
	}
	if (packet.empty())
		packet = LunaEncodeKey(state->inputEnc, key.keycode, key.scancode, down);
	if (packet.empty())
		return true;
	bool ok = SendChannelBytes(*state, state->inputStream, packet);
	if (ok) {
		state->inputSent++;
		if (!down)
			ScheduleBytes(*state, 16, packet);
	}
	return ok;
}

OverlayInputSink MakeLunaOverlaySink(LunaSessionState& state) {
	OverlayInputSink sink;
	sink.context = &state;
	sink.move = LunaOverlayMove;
	sink.button = LunaOverlayButton;
	sink.key = LunaOverlayKey;
	return sink;
}

void OnLunaVideo(void*, const unsigned char* payload, size_t length, uint16_t seq, uint32_t timestamp, bool marker) {
	VideoPacket(payload, length, seq, timestamp, marker);
}

void OnLunaAudio(void*, const unsigned char* payload, size_t length, uint16_t seq) {
	AudioPacket(payload, length, seq);
}

void OnLunaChannel(void* context, int stream, const std::string& label, const unsigned char* data, size_t length) {
	LunaSessionState* state = (LunaSessionState*)context;
	if (!state || !data || length == 0)
		return;
	if (stream == state->inputStream || label == LunaInputChannelLabel()) {
		LunaInputEvent ev;
		if (!LunaParseInputEvent(data, length, ev))
			return;
		if (ev.kind == LUNA_IN_RUMBLE) {
			state->rumbleEvents++;
			if (ev.deviceId < XUSER_MAX_COUNT) {
				XINPUT_VIBRATION vib;
				vib.wLeftMotorSpeed = (WORD)ev.heavy * 257;
				vib.wRightMotorSpeed = (WORD)ev.light * 257;
				XInputSetState(ev.deviceId, &vib);
			}
		} else if (ev.kind == LUNA_IN_POINTER_MODE) {
			state->pointerCaptured = ev.pointerCaptured;
			Log("Luna pointer mode: captured=%d ack=%d", ev.pointerCaptured ? 1 : 0, ev.pointerAckRequested ? 1 : 0);
			if (ev.pointerAckRequested)
				SendChannelBytes(*state, state->inputStream, LunaEncodePointerModeAck());
		} else if (ev.kind == LUNA_IN_CURSOR_IMAGE) {
			state->cursorEvents++;
			Log("Luna cursor image: %dx%d hotspot=%d,%d transparent=%d hasPixels=%d",
				ev.cursorWidth, ev.cursorHeight, ev.cursorHotspotX, ev.cursorHotspotY,
				ev.cursorTransparent ? 1 : 0, ev.hasCursorImage ? 1 : 0);
		} else if (ev.kind == LUNA_IN_CURSOR_FORGET) {
			Log("Luna cursor forget: %u ids", (unsigned)ev.forgetCursorIds.size());
		} else if (ev.kind == LUNA_IN_CURSOR_FORGET_ALL) {
			Log("Luna cursor forget all");
		}
	} else if (stream == state->clientStream || label == LunaClientChannelLabel()) {
		state->serverClientMsgs++;
		uint32_t field = LunaServerMessageField(data, length);
		if (state->serverClientMsgs <= 10 || field != 0)
			Log("Luna clientMessageChannel msg #%u: field %u (%u bytes)",
				state->serverClientMsgs, (unsigned)field, (unsigned)length);
	}
}

void PumpLunaChannels(LunaSessionState& state) {
	if (!state.sctpChannelsRequested && MediaSctpEstablished(state.media)) {
		state.sctpChannelsRequested = true;
		state.inputStream = MediaOpenChannel(state.media, LunaInputChannelLabel(), 1, 0, LunaInputChannelStream());
		state.clientStream = MediaOpenChannel(state.media, LunaClientChannelLabel(), 0, 0, LunaClientChannelStream());
		Log("Luna SCTP established: opening input=%d client=%d", state.inputStream, state.clientStream);
	}

	DWORD now = Ms();
	if (state.clientStream >= 0 && MediaChannelOpen(state.media, state.clientStream)) {
		if (!state.clientStartupSent) {
			std::vector<LunaBytes> startup = LunaStartupMessagesFor(state.displayReq);
			for (size_t i = 0; i < startup.size(); i++)
				SendChannelBytes(state, state.clientStream, startup[i]);
			state.clientStartupSent = true;
			state.lastDisplaySentMs = now;
			state.lastPingMs = now;
			Log("Luna clientMessageChannel startup sent (%u msgs, %dx%d @ %d fps, %u-%u bps)",
				(unsigned)startup.size(), state.displayReq.width, state.displayReq.height, state.displayReq.fps,
				(unsigned)state.displayReq.minBitrate, (unsigned)state.displayReq.maxBitrate);
		} else {
			if (!state.sawVideo && state.displayRetriesSent < DISPLAY_RETRY_MAX &&
				now - state.lastDisplaySentMs >= DISPLAY_RETRY_MS) {
				SendChannelBytes(state, state.clientStream, LunaEncodeDisplayRequest(state.displayReq));
				state.displayRetriesSent++;
				state.lastDisplaySentMs = now;
				Log("Luna retrying display request (%d/%d)", state.displayRetriesSent, DISPLAY_RETRY_MAX);
			}
			if (now - state.lastPingMs >= PING_INTERVAL_MS) {
				SendChannelBytes(state, state.clientStream, LunaEncodePing(LunaWallClockMs()));
				state.lastPingMs = now;
			}
		}
	}

	if (state.inputStream >= 0 && MediaChannelOpen(state.media, state.inputStream)) {
		if (!state.inputReadySent) {
			if (SendChannelBytes(state, state.inputStream, LunaEncodeInputReady(state.inputEnc))) {
				state.inputReadySent = true;
				Log("Luna inputChannel ready sent");
				LunaBytes conn = LunaEncodeGamepadConnection(state.inputEnc, 0, true);
				if (SendChannelBytes(state, state.inputStream, conn)) {
					state.gamepadConnected = true;
					ScheduleBytes(state, 20, conn);
					ScheduleBytes(state, 40, conn);
					Log("Luna gamepad 0 connected");
				}
			}
		}
	}
}

void PumpLunaInput(LunaSessionState& state) {
	if (!state.inputReadySent || state.inputStream < 0 || !MediaChannelOpen(state.media, state.inputStream))
		return;

	FlushScheduled(state);
	FlushPendingMouse(state, false);

	XINPUT_STATE xstate;
	bool found = false;
	for (DWORD i = 0; i < XUSER_MAX_COUNT && !found; i++)
		found = XInputGetState(i, &xstate) == ERROR_SUCCESS;
	if (!found)
		memset(&xstate, 0, sizeof(xstate));

	OverlayInputSink sink = MakeLunaOverlaySink(state);
	// L3 + R3 toggles mouse mode directly; the overlay menu uses hold-Back (1.5 s) so both work without conflicts.
	const WORD toggleButtons = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
	bool toggle = (xstate.Gamepad.wButtons & toggleButtons) == toggleButtons;
	if (toggle && !state.comboLatched) {
		state.mouseMode = !state.mouseMode;
		Log("XLuna mouse mode: %s", state.mouseMode ? "on" : "off");
	}
	state.comboLatched = toggle;
	if (state.mouseMode != g_mouseMode) {
		g_mouseMode = state.mouseMode;
		g_mouseModeGraceUntil = Ms() + 500;
		OverlaySetCursorModeWithSink(state.mouseMode, sink);
	}

	XINPUT_GAMEPAD overlayPad = xstate.Gamepad;
	overlayPad.wButtons &= (WORD)~toggleButtons;

	XINPUT_GAMEPAD game;
	OverlayHandleWithSink(overlayPad, sink, game);

	DWORD now = Ms();
	bool changed = !state.haveLastPad || !SamePad(state.lastPad, game);
	if (changed) {
		LunaBytes packet = LunaEncodeGamepad(state.inputEnc, 0, game);
		if (SendChannelBytes(state, state.inputStream, packet)) {
			state.lastPad = game;
			state.haveLastPad = true;
			state.lastPadSentMs = now;
			state.inputSent++;
			ScheduleBytes(state, 12, packet);
			ScheduleBytes(state, 20, packet);
		}
	} else if (now - state.lastPadSentMs >= PAD_IDLE_RESEND_MS) {
		LunaBytes packet = LunaEncodeGamepad(state.inputEnc, 0, game);
		if (SendChannelBytes(state, state.inputStream, packet)) {
			state.lastPadSentMs = now;
			state.inputSent++;
		}
	}
}

void LogLunaStats(const LunaSessionState& state) {
	const MediaStats& st = MediaGetStats(state.media);
	DWORD seconds = state.connectedAtMs ? (Ms() - state.connectedAtMs) / 1000 : 0;
	Log("Luna media: %u pkts, %u kbit/s, video %u, audio %u, rtcp %u, authErr %u, IDR %u, NACK %u, rec %u, lost %u, PLI %u, RTT %u ms",
		st.packets, seconds ? st.bytes / 125 / seconds : 0, st.videoPackets, st.audioPackets,
		st.rtcp, st.authFailures, st.idr, st.nacks, st.recovered, st.unrecovered, st.plis, st.rttMs);
	VideoStats v = VideoGetStats();
	Log("Luna video: %u in, %u dec (%u key), drop %u, err %u, shown %u, avg %u ms max %u ms",
		v.accessUnits, v.decoded, v.keyframes, v.dropped, v.decodeErrors, v.shown,
		v.decoded ? v.decodeMsTotal / v.decoded : 0, v.decodeMsMax);
	AudioStats a = AudioGetStats();
	Log("Luna audio: %u pkts, %u dec, %u concealed, %u drop, %u err, %u underrun",
		a.packets, a.decoded, a.concealed, a.dropped, a.errors, a.underruns);
	Log("Luna input: %u sent, %u queued repeats, %u client msgs, %u rumbles, %u cursors",
		state.inputSent, (unsigned)state.scheduled.size(), state.serverClientMsgs,
		state.rumbleEvents, state.cursorEvents);
}

void DetachLunaGamepad(LunaSessionState& state) {
	if (!state.media || !state.gamepadConnected || !MediaSctpEstablished(state.media) ||
		state.inputStream < 0 || !MediaChannelOpen(state.media, state.inputStream))
		return;
	XINPUT_GAMEPAD neutral;
	memset(&neutral, 0, sizeof(neutral));
	SendChannelBytes(state, state.inputStream, LunaEncodeGamepad(state.inputEnc, 0, neutral));
	SendChannelBytes(state, state.inputStream, LunaEncodeGamepadConnection(state.inputEnc, 0, false));
	state.gamepadConnected = false;
	MediaPoll(state.media, 10);
}

void LogAnswerSummary(const LunaAnswer& answer) {
	int hostCount = 0;
	int srflxCount = 0;
	int relayCount = 0;
	int otherCount = 0;
	for (size_t i = 0; i < answer.candidates.size(); i++) {
		const std::string& t = answer.candidates[i].type;
		if (t == "host")
			hostCount++;
		else if (t == "srflx")
			srflxCount++;
		else if (t == "relay")
			relayCount++;
		else
			otherCount++;
	}
	Log("Luna answer: setup=%s iceLite=%d videoPt=%d rtxPt=%d audioPt=%d twcc=%d sctpPort=%d candidates=%u (host=%d srflx=%d relay=%d other=%d)",
		answer.setup.c_str(), answer.iceLite ? 1 : 0, answer.videoPt, answer.rtxPt, answer.audioPt,
		answer.twccId, answer.sctpPort, (unsigned)answer.candidates.size(),
		hostCount, srflxCount, relayCount, otherCount);
	if (hostCount == 0 && srflxCount == 0 && otherCount == 0) {
		if (relayCount > 0)
			Log("Luna WARNING: answer contains only relay candidates; TURN is not implemented and ICE may fail");
		else
			Log("Luna WARNING: answer contains no UDP ICE candidates");
	}
}

void ShowTransientStatus(const char* message, DWORD ms) {
	Log("Luna status: %s", message);
	UiSetStatus(message);
	SleepInterruptible(ms);
}

bool RunLunaSession(const LunaAccount& account, LunaGame& chosen, const Settings& settings) {
	std::string error;
	UiSetStatus("Verifica PIN e dettagli gioco");
	bool pinRequired = false;
	if (LunaIsPinChallengeRequired(account, pinRequired, error) && pinRequired) {
		Log("Luna WARNING: account requires a PIN challenge before playing");
		UiSetStatus("Attenzione: account richiede PIN Amazon Luna");
		SleepInterruptible(1500);
	}
	error.clear();
	if (!LunaFetchGameDetail(account, chosen, error)) {
		char msg[240];
		_snprintf(msg, sizeof(msg), "Dettagli gioco non disponibili: %s", error.empty() ? "errore" : error.c_str());
		msg[sizeof(msg) - 1] = 0;
		ShowTransientStatus(msg, ERROR_DISPLAY_MS);
		return false;
	}
	if (chosen.gameId.empty() || chosen.playToken.empty()) {
		ShowTransientStatus("Gioco non avviabile: gameId o playToken mancante", ERROR_DISPLAY_MS);
		return false;
	}

	LunaDisplayRequest disp = BuildDisplayRequest(settings);
	UiSetStatus("Inizializzazione WebRTC");
	Media* media = MediaCreate(error);
	if (!media) {
		Log("Luna MediaCreate failed: %s", error.c_str());
		ShowTransientStatus("Trasporto WebRTC non disponibile", ERROR_DISPLAY_MS);
		return false;
	}

	std::string localIp = AddressText(NetLocalAddress());
	std::string offerSdp = BuildLunaOfferEx(
		MediaUfrag(media), MediaPwd(media), MediaFingerprint(media),
		localIp, MediaLocalPort(media), disp.height, disp.fps, false);
	Log("Luna offer SDP built (%u bytes, local %s:%d, %dx%d@%d)",
		(unsigned)offerSdp.size(), localIp.c_str(), MediaLocalPort(media), disp.width, disp.height, disp.fps);

	std::string preferredRegion = FindPreferredRegion(settings, account.regions);
	std::string jobId;
	UiSetStatus("Avvio sessione Amazon Luna");
	bool created = false;
	if (!preferredRegion.empty()) {
		Log("Luna preferred region: %s", preferredRegion.c_str());
		created = LunaCreateSessionJob(account, chosen, offerSdp, LunaRequestedChannels(),
			account.regions, preferredRegion, "STANDARD", jobId, error);
	} else {
		created = LunaCreateSessionJob(account, chosen, offerSdp, LunaRequestedChannels(),
			account.regions, jobId, error);
	}
	if (!created || jobId.empty()) {
		Log("Luna createSessionJob failed: %s", error.c_str());
		MediaDestroy(media);
		char msg[240];
		_snprintf(msg, sizeof(msg), "Impossibile creare la sessione: %s", error.empty() ? "errore" : error.c_str());
		msg[sizeof(msg) - 1] = 0;
		ShowTransientStatus(msg, ERROR_DISPLAY_MS);
		return false;
	}
	Log("Luna session job created: %s", jobId.c_str());

	LunaJob job;
	DWORD pollStart = Ms();
	bool jobReady = false;
	bool sawQueue = false;
	while (!g_quitRequested) {
		DWORD elapsed = Ms() - pollStart;
		DWORD limit = sawQueue ? JOB_QUEUED_TIMEOUT_MS : JOB_PENDING_TIMEOUT_MS;
		if (elapsed >= limit) {
			job.state = LUNA_JOB_FAILED;
			job.failure = "Timeout attesa sessione Luna";
			break;
		}
		if (!LunaGetSessionJob(account, jobId, job)) {
			Log("Luna getSessionJob failed, retrying");
			if (!SleepInterruptible(2000))
				break;
			continue;
		}
		if (job.state == LUNA_JOB_READY) {
			jobReady = true;
			break;
		}
		if (job.state == LUNA_JOB_FAILED) {
			Log("Luna session job failed: %s", job.failure.c_str());
			break;
		}
		if (job.state == LUNA_JOB_QUEUED) {
			sawQueue = true;
			char line[160];
			if (job.queuePosition >= 0) {
				if (job.expectedWaitSeconds > 0)
					_snprintf(line, sizeof(line), "In coda Luna: posizione %d (~%d min)",
						job.queuePosition, (job.expectedWaitSeconds + 59) / 60);
				else
					_snprintf(line, sizeof(line), "In coda Luna: posizione %d", job.queuePosition);
			} else {
				_snprintf(line, sizeof(line), "In coda Amazon Luna");
			}
			line[sizeof(line) - 1] = 0;
			UiSetStatus(line);
		} else {
			UiSetStatus("Preparazione server Amazon Luna");
		}
		if (!SleepInterruptible((DWORD)ClampRetryMs(job.retryAfterMs)))
			break;
	}

	if (g_quitRequested && !jobReady) {
		Log("Luna job cancelled by user");
		LunaCancelSessionJob(account, jobId);
		MediaDestroy(media);
		return false;
	}
	if (!jobReady || job.answerSdp.empty()) {
		char msg[260];
		_snprintf(msg, sizeof(msg), "Sessione Luna non pronta: %s",
			job.failure.empty() ? "nessuna risposta SDP" : job.failure.c_str());
		msg[sizeof(msg) - 1] = 0;
		MediaDestroy(media);
		ShowTransientStatus(msg, ERROR_DISPLAY_MS);
		return false;
	}

	LunaAnswer answer;
	error.clear();
	if (!ParseLunaAnswer(job.answerSdp, answer, error)) {
		Log("Luna ParseLunaAnswer failed: %s", error.c_str());
		MediaDestroy(media);
		if (!job.sessionId.empty())
			LunaTerminateSession(account, job.sessionId);
		ShowTransientStatus("Risposta SDP Luna non valida", ERROR_DISPLAY_MS);
		return false;
	}
	LogAnswerSummary(answer);
	MediaSetLunaRemoteDescription(media, answer);

	if (!VideoStart(error, settings)) {
		Log("Luna VideoStart failed: %s", error.c_str());
		MediaDestroy(media);
		if (!job.sessionId.empty())
			LunaTerminateSession(account, job.sessionId);
		ShowTransientStatus("Decoder video non avviabile", ERROR_DISPLAY_MS);
		return false;
	}
	MediaSetVideoSink(media, OnLunaVideo, NULL);

	std::string audioError;
	bool audioStarted = AudioStart(audioError);
	if (audioStarted)
		MediaSetAudioSink(media, OnLunaAudio, NULL);
	else
		Log("Luna AudioStart failed (continuing without sound): %s", audioError.c_str());

	LunaSessionState state;
	state.media = media;
	LunaInputInit(state.inputEnc);
	state.displayReq = disp;
	state.inputStream = -1;
	state.clientStream = -1;
	state.sctpChannelsRequested = false;
	state.sctpWasEstablished = false;
	state.inputChannelWasOpen = false;
	state.clientChannelWasOpen = false;
	state.sessionClosedByServer = false;
	state.clientStartupSent = false;
	state.sawVideo = false;
	state.displayRetriesSent = 0;
	state.lastDisplaySentMs = 0;
	state.lastPingMs = 0;
	state.inputReadySent = false;
	state.gamepadConnected = false;
	state.haveLastPad = false;
	memset(&state.lastPad, 0, sizeof(state.lastPad));
	state.lastPadSentMs = 0;
	state.pointerCaptured = true;
	state.cursorXPercent = 50.0;
	state.cursorYPercent = 50.0;
	state.pendingMouseDx = 0;
	state.pendingMouseDy = 0;
	state.lastMouseMoveMs = 0;
	state.mouseMode = false;
	state.comboLatched = false;
	state.startMs = Ms();
	state.connectedAtMs = 0;
	state.lastStatsMs = state.startMs;
	state.lastVideoAtMs = state.startMs;
	state.lastVideoPackets = 0;
	state.streamWentSilent = false;
	state.inputSent = 0;
	state.serverClientMsgs = 0;
	state.rumbleEvents = 0;
	state.cursorEvents = 0;

	MediaSetChannelSink(media, OnLunaChannel, &state);
	OverlayReset(disp.width, disp.height);
	OverlayDebugFlags dbgFlags;
	dbgFlags.fps = settings.dbgFps;
	dbgFlags.latency = settings.dbgLatency;
	dbgFlags.video = settings.dbgVideo;
	dbgFlags.network = settings.dbgNetwork;
	dbgFlags.audio = settings.dbgAudio;
	OverlaySetDebugFlags(dbgFlags);
	UiSetPlaying(chosen.title.c_str());
	UiSetStatus("Connessione allo streaming Luna");

	g_mouseMode = false;
	g_mouseModeGraceUntil = 0;
	g_leaveRunning = false;
	g_streaming = true;

	bool haveDebugBaseline = false;
	DWORD lastDebugStatsMs = state.startMs;
	unsigned int lastShownFrames = 0;
	unsigned int lastMediaBytes = 0;
	unsigned int lastDecodedFrames = 0;
	unsigned int lastDecodeMsTotal = 0;

	while (!g_quitRequested) {
		if (!MediaPoll(media, INPUT_POLL_MS)) {
			Log("Luna MediaPoll failed: %s", MediaFailure(media).c_str());
			break;
		}
		DWORD nowMs = Ms();
		if (!state.connectedAtMs && MediaDtlsConnected(media)) {
			state.connectedAtMs = nowMs;
			state.lastStatsMs = state.connectedAtMs;
			state.lastVideoAtMs = state.connectedAtMs;
			UiSetStatus("Streaming Amazon Luna attivo");
			Log("Luna ICE/DTLS connected in %u ms", (unsigned)(state.connectedAtMs - state.startMs));
		}
		if (VideoWaitingForKeyframe())
			MediaRequestKeyframe(media);

		PumpLunaChannels(state);
		if (MediaSctpEstablished(media))
			state.sctpWasEstablished = true;
		if (state.inputStream >= 0 && MediaChannelOpen(media, state.inputStream))
			state.inputChannelWasOpen = true;
		if (state.clientStream >= 0 && MediaChannelOpen(media, state.clientStream))
			state.clientChannelWasOpen = true;
		if (state.sctpWasEstablished && !MediaSctpEstablished(media)) {
			Log("Luna: SCTP association closed by server, ending stream");
			state.sessionClosedByServer = true;
			break;
		}
		if ((state.inputChannelWasOpen && !MediaChannelOpen(media, state.inputStream)) ||
			(state.clientChannelWasOpen && !MediaChannelOpen(media, state.clientStream))) {
			Log("Luna: data channel closed by server, ending stream");
			state.sessionClosedByServer = true;
			break;
		}
		PumpLunaInput(state);

		unsigned int videoPackets = MediaGetStats(media).videoPackets;
		if (videoPackets != state.lastVideoPackets) {
			state.sawVideo = true;
			state.lastVideoPackets = videoPackets;
			state.lastVideoAtMs = nowMs;
		} else if (state.connectedAtMs && state.sawVideo && nowMs - state.lastVideoAtMs > SILENT_TIMEOUT_MS) {
			Log("Luna: no video packets for %u s, ending stream", (unsigned)(SILENT_TIMEOUT_MS / 1000));
			state.streamWentSilent = true;
			break;
		}

		if (!state.connectedAtMs && nowMs - state.startMs > CONNECT_TIMEOUT_MS) {
			Log("Luna: ICE/DTLS connection timeout after %u s", (unsigned)(CONNECT_TIMEOUT_MS / 1000));
			break;
		}

		if (OverlayGetDebugFlags().Any()) {
			if (!haveDebugBaseline || nowMs - lastDebugStatsMs >= DEBUG_STATS_INTERVAL_MS) {
				DWORD dt = haveDebugBaseline ? (nowMs - lastDebugStatsMs) : 0;
				const MediaStats& mst = MediaGetStats(media);
				VideoStats vst = VideoGetStats();
				AudioStats ast = AudioGetStats();
				unsigned int dShown = (haveDebugBaseline && vst.shown >= lastShownFrames)
					? (vst.shown - lastShownFrames) : 0;
				unsigned int dBytes = (haveDebugBaseline && mst.bytes >= lastMediaBytes)
					? (mst.bytes - lastMediaBytes) : 0;
				unsigned int dDecoded = (haveDebugBaseline && vst.decoded >= lastDecodedFrames)
					? (vst.decoded - lastDecodedFrames) : 0;
				unsigned int dDecodeMs = (haveDebugBaseline && vst.decodeMsTotal >= lastDecodeMsTotal)
					? (vst.decodeMsTotal - lastDecodeMsTotal) : 0;
				lastShownFrames = vst.shown;
				lastMediaBytes = mst.bytes;
				lastDecodedFrames = vst.decoded;
				lastDecodeMsTotal = vst.decodeMsTotal;
				lastDebugStatsMs = nowMs;
				haveDebugBaseline = true;

				StreamDebugStats ds;
				ds.fps = dt ? (float)dShown * 1000.0f / (float)dt : 0.0f;
				ds.rttMs = mst.rttMs ? (float)mst.rttMs : -1.0f;
				ds.decodeAvgMs = dDecoded && dDecodeMs ? (float)dDecodeMs / (float)dDecoded : -1.0f;
				ds.decodeMaxMs = dt && vst.windowDecodeMs ? (float)vst.windowDecodeMs : -1.0f;
				ds.width = vst.width > 0 ? vst.width : disp.width;
				ds.height = vst.height > 0 ? vst.height : disp.height;
				ds.kbps = dt ? (int)((unsigned long long)dBytes * 8ull / dt) : 0;
				ds.dropped = vst.dropped;
				ds.packets = mst.packets;
				ds.lost = mst.unrecovered;
				ds.recovered = mst.recovered;
				ds.plis = mst.plis;
				ds.audioDecoded = ast.decoded;
				ds.audioUnderruns = ast.underruns;
				ds.audioDrops = ast.dropped;
				OverlaySetDebugStats(ds);
			}
		} else {
			haveDebugBaseline = false;
		}

		if (settings.detailedLog && state.connectedAtMs && nowMs - state.lastStatsMs >= STATS_INTERVAL_MS) {
			LogLunaStats(state);
			state.lastStatsMs = nowMs;
		}
	}

	g_streaming = false;
	g_mouseMode = false;
	g_mouseModeGraceUntil = 0;
	DetachLunaGamepad(state);
	ZeroVibration();
	if (state.connectedAtMs)
		LogLunaStats(state);

	if (audioStarted)
		AudioStop();
	VideoStop();
	MediaDestroy(media);

	bool leaveRunning = g_leaveRunning;
	g_leaveRunning = false;
	if (!leaveRunning && !job.sessionId.empty()) {
		Log("Luna terminating session %s", job.sessionId.c_str());
		LunaTerminateSession(account, job.sessionId);
	} else if (leaveRunning && !job.sessionId.empty()) {
		Log("Luna leaving session %s running in the cloud", job.sessionId.c_str());
	}

	if (leaveRunning)
		ShowTransientStatus("Gioco lasciato in esecuzione su Luna", 1500);
	else if (state.sessionClosedByServer)
		ShowTransientStatus("Sessione terminata dal server Luna", 1500);
	else if (state.streamWentSilent)
		ShowTransientStatus("Streaming interrotto: nessun video ricevuto", ERROR_DISPLAY_MS);
	else if (!state.connectedAtMs && !g_quitRequested)
		ShowTransientStatus("Connessione streaming Luna non riuscita", ERROR_DISPLAY_MS);
	return state.connectedAtMs != 0;
}

}  // namespace

void LunaRun() {
	Log("XLuna: Amazon Luna backend");
	UiSetStatus("Avvio rete e TLS");
	if (!NetInit() || !TlsInit()) {
		UiSetStatus("Rete/TLS non disponibile");
		return;
	}
	MetadataInit();
	MetadataLoadCache();

	Settings settings = SettingsLoad();
	if (settings.checkUpdates)
		UpdateCheckStart();

	LunaAccount account;
	std::string authError;
	bool signedIn = false;
	bool freshDeviceLogin = false;
	bool loaded = LunaLoadAccount(account, authError);
	if (loaded) {
		bool authRejected = false;
		for (int attempt = 0; attempt < 3 && !g_quitRequested; attempt++) {
			UiSetStatus(attempt == 0 ? "Verifica accesso salvato" : "Nuovo tentativo accesso salvato...");
			authError.clear();
			authRejected = false;
			if (LunaSignIn(account, authError, &authRejected)) {
				if (g_quitRequested)
					return;
				signedIn = true;
				std::string saveError;
				if (!LunaSaveAccount(account, saveError))
					Log("Luna auth: warning, could not refresh saved session: %s", saveError.c_str());
				break;
			}
			if (authRejected)
				break;
			Log("Luna auth: transient sign-in failure (%s), attempt %d/3",
				authError.empty() ? "error" : authError.c_str(), attempt + 1);
			if (attempt < 2)
				SleepInterruptible(1500 * (attempt + 1));
		}
		if (!signedIn && !g_quitRequested) {
			if (authRejected) {
				Log("Luna auth: saved session rejected (%s), erasing and starting device login",
					authError.empty() ? "error" : authError.c_str());
				LunaEraseSavedAccount();
			} else {
				Log("Luna auth: keeping saved session after transient error (%s)",
					authError.empty() ? "error" : authError.c_str());
				char msg[260];
				_snprintf(msg, sizeof(msg), "Connessione a Luna fallita (sessione salvata mantenuta): %s",
					authError.empty() ? "rete non disponibile" : authError.c_str());
				msg[sizeof(msg) - 1] = 0;
				UiSetStatus(msg);
				return;
			}
		}
	} else {
		Log("Luna auth: no usable saved session (%s), starting device login",
			authError.empty() ? "missing" : authError.c_str());
	}

	if (!signedIn) {
		LunaAccount fresh;
		fresh.market = LunaDefaultMarket();
		account = fresh;
		UiSetStatus("Accesso ad Amazon Luna");
		if (!LunaDeviceLogin(account)) {
			UiSetStatus(g_quitRequested ? "Accesso annullato" : "Accesso Amazon Luna non completato");
			return;
		}
		if (g_quitRequested)
			return;

		// Persist the registered refresh token/cookies immediately so a transient error below doesn't lose login.
		std::string initialSaveError;
		if (!LunaSaveAccount(account, initialSaveError))
			Log("Luna auth: warning, could not save initial session: %s", initialSaveError.c_str());

		authError.clear();
		UiSetStatus("Inizializzazione sessione Luna");
		if (!LunaSignIn(account, authError)) {
			Log("Luna sign-in failed: %s", authError.c_str());
			char msg[240];
			_snprintf(msg, sizeof(msg), "Accesso Luna fallito: %s", authError.empty() ? "errore" : authError.c_str());
			msg[sizeof(msg) - 1] = 0;
			UiSetStatus(msg);
			return;
		}

		std::string saveError;
		if (!LunaSaveAccount(account, saveError))
			Log("Luna auth: warning, could not save encrypted session: %s", saveError.c_str());
		freshDeviceLogin = true;
	}

	std::vector<ProfileChoice> profileChoices = ToProfileChoices(account);
	UiSetProfiles(profileChoices, account.selectedProfileId);
	if (!profileChoices.empty() && (freshDeviceLogin || (profileChoices.size() > 1 && account.selectedProfileId.empty()))) {
		std::string picked = UiPickProfile(profileChoices, account.selectedProfileId);
		if (g_quitRequested)
			return;
		if (!picked.empty() && picked != account.selectedProfileId) {
			std::string profErr;
			if (LunaSelectProfile(account, picked, profErr)) {
				UiSetProfiles(ToProfileChoices(account), account.selectedProfileId);
				std::string saveErr;
				if (!LunaSaveAccount(account, saveErr))
					Log("Luna auth: warning, could not save selected profile: %s", saveErr.c_str());
			} else {
				Log("Luna profile select failed: %s", profErr.c_str());
			}
		}
	}

	UiSetStatus("Misura latenza regioni Luna");
	std::vector<LunaRegion> regions = LunaMeasureRegions(account);
	account.regions = regions;
	static LunaPingContext pingCtx;
	if (!pingCtx.ready) {
		InitializeCriticalSection(&pingCtx.lock);
		pingCtx.ready = true;
	}
	if (!regions.empty()) {
		EnterCriticalSection(&pingCtx.lock);
		pingCtx.origin = account.market.origin;
		pingCtx.regions = regions;
		LeaveCriticalSection(&pingCtx.lock);
		std::vector<ServerRegionInfo> regionInfos;
		for (size_t i = 0; i < regions.size(); i++) {
			ServerRegionInfo info;
			info.name = regions[i].region;
			info.latencyMs = regions[i].latencyMs;
			regionInfos.push_back(info);
		}
		UiSetServerRegions("LUNA", regionInfos, PingRegionCallback, &pingCtx);
		Log("Luna regions measured: %u", (unsigned)regions.size());
	}

	std::vector<Game> library;
	std::vector<LunaGame> lunaGames;
	SyncShelves(account, library, lunaGames);

	while (!g_quitRequested) {
		UiSetStatus("Scegli un gioco");
		MenuResult choice = UiChooseGame(&library, &library, true);
		if (choice.action == MENU_QUIT) {
			g_quitRequested = true;
			return;
		}
		if (choice.action == MENU_SIGN_OUT) {
			LunaEraseSavedAccount();
			Log("Luna signed out (saved credentials erased)");
			g_relaunch = true;
			g_quitRequested = true;
			return;
		}
		if (choice.action == MENU_UPDATE) {
			g_relaunch = true;
			std::string why;
			if (UpdateInstall(why)) {
				UiSetStatus("Aggiornato, riavvio XLuna");
				g_quitRequested = true;
				return;
			}
			Log("Update failed: %s", why.c_str());
			g_relaunch = false;
			char msg[280];
			_snprintf(msg, sizeof(msg), "Aggiornamento non riuscito: %s", why.c_str());
			msg[sizeof(msg) - 1] = 0;
			ShowTransientStatus(msg, ERROR_DISPLAY_MS);
			continue;
		}
		if (choice.action == MENU_BENCHMARK) {
			UiSetStatus("Benchmark del decoder in corso");
			std::string summary = VideoBenchmark();
			char msg[280];
			SafeFormat(msg, sizeof(msg), (summary + "   A: torna ai giochi").c_str());
			UiSetStatus(msg);
			g_relaunch = true;
			return;
		}
		if (choice.action == MENU_SYNC) {
			UiSetSyncNote(SyncShelves(account, library, lunaGames));
			continue;
		}
		if (choice.action == MENU_SWITCH_PROFILE) {
			std::vector<ProfileChoice> choices = ToProfileChoices(account);
			if (choices.empty())
				continue;
			std::string picked = UiPickProfile(choices, account.selectedProfileId);
			if (g_quitRequested)
				return;
			if (!picked.empty() && picked != account.selectedProfileId) {
				std::string profErr;
				if (LunaSelectProfile(account, picked, profErr)) {
					UiSetProfiles(ToProfileChoices(account), account.selectedProfileId);
					std::string saveErr;
					if (!LunaSaveAccount(account, saveErr))
						Log("Luna auth: warning, could not save selected profile: %s", saveErr.c_str());
					UiSetSyncNote(SyncShelves(account, library, lunaGames));
				} else {
					Log("Luna profile switch failed: %s", profErr.c_str());
					char msg[240];
					_snprintf(msg, sizeof(msg), "Cambio profilo non riuscito: %s",
						profErr.empty() ? "errore" : profErr.c_str());
					msg[sizeof(msg) - 1] = 0;
					ShowTransientStatus(msg, ERROR_DISPLAY_MS);
				}
			}
			continue;
		}
		if (choice.action == MENU_LOAD_ALL) {
			continue;
		}
		if (choice.action != MENU_PLAY) {
			continue;
		}

		LunaGame chosen;
		if (!FindLunaGame(lunaGames, choice.appId, chosen)) {
			ShowTransientStatus("Gioco selezionato non trovato nel catalogo", ERROR_DISPLAY_MS);
			continue;
		}

		settings = SettingsLoad();
		bool started = RunLunaSession(account, chosen, settings);

		if (g_quitRequested) {
			WaitForBackRelease();
			g_quitRequested = false;
			g_leaveRunning = false;
		}
		UpdateLibraryMetadata(FindLibraryGame(library, choice.appId), chosen, started);
		MetadataSaveCache();
	}
}

