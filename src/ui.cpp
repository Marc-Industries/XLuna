#include "ui.h"
#include "platform.h"
#include "video.h"
#include "trailer.h"
#include "settings.h"
#include "overlay.h"
#include "draw.h"
#include "images.h"
#include "qr.h"
#include "update.h"
#include "net.h"
#include "xluna_logo.h"
#include "ui_text.h"
#include <algorithm>
#include <xgraphics.h>
#include <d3dx9.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// XLuna screens, drawn on the GPU (draw.cpp) in the 1920x1080 layout: Home, Library, All games, Settings,
// game details, sign-in/status screens and the in-stream hold-Back menu and keyboard.

namespace {

using namespace Draw;

enum TrailerPreviewKind { PREVIEW_NONE, PREVIEW_HOME_HERO, PREVIEW_HOME_CARD, PREVIEW_DETAIL };
void DrawYuvRect(float x, float y, float w, float h, D3DTexture* textures[3], bool fullRange, bool bt601);
void ResetTrailerUpload();
bool TrailerPreviewIs(TrailerPreviewKind kind, const Game& game);

// XLuna visual system: dark obsidian surfaces with XLuna lime-green and subtle purple accents.
const DWORD BG = 0xFF0E1014, SURFACE = 0xFF171A21, SURFACE2 = 0xFF21252F, LINE = 0xFF2E3442;
const DWORD TEXT = 0xFFF5F7FA, MUTED = 0xFFA4ADBD, DIM = 0xFF6B7487;
const DWORD ACCENT = 0xFFC047FF, TEAL = 0xFF9147FF, PURPLE = 0xFFC047FF, DANGER = 0xFFFF4D6D, WARN = 0xFFFFB847;
const DWORD PING_GOOD = 0xFF4ADE3B, PING_GOOD_BG = 0xFF112918, PING_WARN_BG = 0xFF332610;
const DWORD PING_ACTIVE = 0xFF7CE83E, PING_ACTIVE_BG = 0xFF193014;
const DWORD AUTO_BADGE = 0xFF1CC89A, AUTO_BADGE_BG = 0xFF102A24;
const DWORD ON_ACCENT = 0xFFF5F7FB, DANGER_BG = 0xFF3B1A2A, ACCENT_BG = 0xFF3D1A3D;
const DWORD PLAY_BG = 0xFFF5F7FA, PLAY_FG = 0xFF0E1014;
const DWORD BRAND_GREEN = 0xFF7ED957, BRAND_TEAL = 0xFF1CC89A;
const DWORD BUTTON_A = 0xFF4ADE3B, BUTTON_B = 0xFFE5534B, BUTTON_X = 0xFF4A8FE7, BUTTON_Y = 0xFFF5C518;

DWORD Alpha(DWORD color, float alpha) {
	return ((DWORD)(alpha * 255 + 0.5f) << 24) | (color & 0x00FFFFFF);
}

struct Vertex { float x, y, u, v; };

D3DDevice* device;
int backWidth = 1280, backHeight = 720;
D3DVertexDeclaration* declaration;
D3DVertexShader* vertexShader;
D3DPixelShader* yuvShader;
D3DTexture* videoTextures[2][3];    // two sets of Y, U, V planes, drawn alternately
D3DTexture* trailerTextures[2][3];
D3DTexture* logoTexture;
int videoWidth, videoHeight, videoSet = -1;
unsigned int videoNumber;
int trailerWidth, trailerHeight, trailerSet = -1;
unsigned int trailerNumber;
bool trailerFullRange, trailerBt601;
bool trailerUploadLogged;
TrailerPreviewKind trailerPreviewKind = PREVIEW_NONE;
std::string trailerPreviewGame, trailerPreviewUrl;
std::string trailerPreviewFallback;
DWORD trailerPreviewAt;
bool trailerPreviewStarted;
float dt = 1 / 60.0f;               // seconds since the last frame, for the animations

CRITICAL_SECTION stateLock;
char status[320] = "Starting";    // a second line after a newline shows below in smaller text
char codeUrl[200];
std::vector<std::string> providerNames;    // the sign-in screen's logins, under stateLock
bool pickingProvider;                       // the login list shows, under stateLock
volatile bool providerPicked, codeBack;
std::string syncNote;                       // what the last library sync did, under stateLock
std::string serversOf;                      // whose server regions these are (Amazon Luna, ABYA...), under stateLock
std::vector<std::string> servers;           // the regions Server steps through after Auto, under stateLock
std::vector<ServerRegionInfo> serverRegions; // regions with cached latencyMs (-1 unknown/unreachable), under stateLock
ServerPingCallback serverPingFn;            // live HTTP ping callback ("" = Auto), under stateLock
void* serverPingContext;                    // context passed to serverPingFn, under stateLock
enum ServerPingState { PING_IDLE, PING_MEASURING, PING_OK, PING_FAILED };
ServerPingState serverPingState = PING_IDLE;
int serverPingMs = -1;
std::string serverPingTarget;               // "" for Auto, or selected region name
unsigned int serverPingGen;                 // incremented on each request to discard stale replies
int providerChoice, providerRecommended;
std::vector<ProfileChoice> profileList;
std::string activeProfileId;
bool pickingProfile;
volatile bool profilePicked;
int profileChoiceIdx;
char code[32];
char playingTitle[128];
DWORD playingSince;

// ---- Menu state (render thread) ----
// The worker waits in UiChooseGame while the render thread runs the menus. The lists are only read while menuActive is
// set, and the worker leaves them alone until menuDone.
volatile bool menuActive;
HANDLE menuDone;
MenuResult menuResult;
const std::vector<Game>* lists[2];  // the library, all games
bool allLoaded;

enum Tab { TAB_HOME, TAB_RECENT, TAB_ALL, TAB_SETTINGS, TABS };
const int NAVBAR_TABS = 3;  // Home, My Library, All games (Settings is accessed from top-right gear)
const char* const TAB_NAMES[NAVBAR_TABS] = { "Home", "La mia libreria", "Tutti i giochi" };
enum Focus { FOCUS_TABS, FOCUS_TOP_GEAR, FOCUS_TOP_PROFILE, FOCUS_HERO, FOCUS_CONTENT,
	FOCUS_SEARCH, FOCUS_KEYBOARD, FOCUS_DETAIL, FOCUS_DETAIL_SIMILAR, FOCUS_TRAILER, FOCUS_QUIT, FOCUS_CATEGORIES,
	FOCUS_ROWS, FOCUS_UPDATE, FOCUS_ALL_FILTERS };
int tab = TAB_HOME;
int lastBrowseTab = TAB_HOME;
Focus focus = FOCUS_CONTENT;
Focus quitFrom;                     // where the quit question came from
int quitRow;                        // 0 stay, 1 quit
int updateRow;                      // the update question: 0 not now, 1 update
int heroBtn;                        // 0 Gioca, 1 Altre info on Home hero
Game detailGame;                    // the game whose page is open
bool detailExpanded;                // its whole description is showing
int detailBtn;                      // 0 Gioca, 1 La mia lista, 2 Valuta
int detailTab;                      // 0 Panoramica, 1 Screenshot & Video, 2 Titoli Simili
int detailSimilarCol;               // focused similar game index
std::vector<std::string> myListIds; // persisted local library
std::vector<Game> myListGames;
bool myListLoaded;
std::vector<std::string> ratedIds;  // local "Valuta" likes
// The store choice next to PLAY, for a game on several stores (detailGame.stores, owned ones first)
size_t detailStore;                 // the chosen one
bool detailOnStore;                 // right of PLAY: the dropdown has the focus
bool detailListOpen;                // its list is open
size_t detailListRow;               // the focused store in the list

// The game left running in the cloud (UiSetRunning): first on Home, RESUME on its page
std::string runningAppId;
Game runningGame;                   // from the lists, its running store first; set in UiChooseGame
bool haveRunningGame;
bool detailConfirmEnd;              // "End <running game>?" after PLAY on another game
int detailConfirmRow;               // 0 cancel, 1 end it and play

// Library and All games: a grid of the games matching the search
const int COLUMNS = 5;
const int TILE_PICTURE = 330;        // the tile pictures' width: about the tile's at 1080p
const float TILE_W = 324, TILE_H = 182, TILE_GAP = 27, GRID_X = 96, GRID_Y = 236, GRID_ROW = TILE_H + 40;
std::string query[TABS];
std::vector<int> matches[TABS];        // indexes into lists[i] that match query[i]
const std::vector<Game>* matchedList[TABS];
size_t matchedSize[TABS];
std::string matchedQuery[TABS];
int matchedGenre[TABS];
bool matchedOnce[TABS];
int selected[TABS];

// Home: rows of games (Continue, Popular, Free to Play, Action, RPG, Shooter, Horror, Adventure, Racing, Sports, Strategy, Simulation)
const int HOME_GENRE_COUNT = 10, HOME_ROWS = 2 + HOME_GENRE_COUNT + 1, HOME_MAX = 20;
int homeRow, homeColumn[HOME_ROWS];
const int CATALOG_GENRE_COUNT = 12, CATALOG_ROWS_MAX = CATALOG_GENRE_COUNT + 1;
int catalogRow, catalogColumn[CATALOG_ROWS_MAX];
std::vector<int> allAlphaOrder;
const std::vector<Game>* allSortedList = nullptr;
size_t allSortedSize = 0;
bool allSidebarOpen = true;
int allGenreFilter, allGenreFocus;

struct AllGamesGenre {
	const char* title;
	const char* key1;
	const char* key2;
	const char* key3;
};
const AllGamesGenre ALL_GAMES_GENRES[] = {
	{ "Tutti i giochi (A-Z)", nullptr, nullptr, nullptr },
	{ "Azione", "ACTION ", "ACTIONADVENTURE ", "BEATEMUP " },
	{ "Avventura", "ADVENTURE ", "POINTANDCLICK ", "VISUALNOVEL " },
	{ "Sparatutto", "FIRSTPERSONSHOOTER ", "SHOOTER ", "TWINSTICKSHOOTER " },
	{ "Corse & Guida", "RACING ", "DRIVING ", "VEHICLES " },
	{ "Sports", "SPORTS ", "SPORT ", nullptr },
	{ "Platform & Arcade", "PLATFORMER ", "ARCADE ", "RUNANDGUN " },
	{ "Strategia & Puzzle", "STRATEGY ", "TACTICAL ", "PUZZLE " },
	{ "GDR / RPG", "ROLEPLAYING ", "RPG ", "MMORPG " },
	{ "Famiglia & Casual", "FAMILY ", "CASUAL ", "PARTY " },
	{ "Indie & Retro", "INDIE ", "RETRO ", nullptr },
	{ "Horror & Survival", "HORROR ", "SURVIVALHORROR ", "SURVIVAL " },
};
const int ALL_GAMES_GENRE_COUNT = sizeof(ALL_GAMES_GENRES) / sizeof(ALL_GAMES_GENRES[0]);

// The search keyboard
const char* const SEARCH_KEYS[4] = { "1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-:." };
int keyRow = 1, keyColumn;

// Settings: categories, then the rows of the open one. The developer rows go away with GFN_DEVELOPER_OPTIONS 0.
enum SettingsRowId { ROW_RESOLUTION, ROW_FPS, ROW_BITRATE, ROW_DEBLOCKING, ROW_THREADS, ROW_RECORD, ROW_BENCHMARK,
	ROW_SCREENSHOTS, ROW_SIGN_OUT, ROW_UPDATE, ROW_UPDATE_CHECK, ROW_LOGGING, ROW_PROXY, ROW_SYNC,
	ROW_SERVER, ROW_PING, ROW_LANGUAGE, ROW_TRAILER_PREVIEWS };
const SettingsRowId SETTINGS_ROW_IDS[] = { ROW_RESOLUTION, ROW_FPS, ROW_BITRATE, ROW_SERVER, ROW_PING, ROW_DEBLOCKING, ROW_THREADS,
#if GFN_DEVELOPER_OPTIONS
	ROW_RECORD, ROW_BENCHMARK, ROW_SCREENSHOTS,
#endif
	ROW_LANGUAGE, ROW_SYNC, ROW_SIGN_OUT, ROW_UPDATE, ROW_UPDATE_CHECK, ROW_LOGGING, ROW_PROXY, ROW_TRAILER_PREVIEWS };
const int SETTINGS_ROWS = sizeof(SETTINGS_ROW_IDS) / sizeof(SETTINGS_ROW_IDS[0]);
const int SETTINGS_CATEGORIES = 4;
const char* const CATEGORIES[SETTINGS_CATEGORIES] = { "Stream", "Decoder", "Account", "System" };
int settingsCategory, settingsRow;
Settings settings;


int TabToList(int tab) {
	return (tab == TAB_ALL) ? 1 : 0;
}

const std::vector<Game>* MatchList(int tab) {
	return tab == TAB_RECENT ? &myListGames : lists[TabToList(tab)];
}

int CategoryOf(SettingsRowId row) {
	if (row <= ROW_BITRATE || row == ROW_SERVER || row == ROW_PING)
		return 0;
	if (row == ROW_LANGUAGE || row == ROW_SYNC || row == ROW_SIGN_OUT)
		return 2;
	if (row == ROW_UPDATE || row == ROW_UPDATE_CHECK || row == ROW_LOGGING || row == ROW_PROXY ||
		row == ROW_TRAILER_PREVIEWS)
		return 3;
	return 1;
}

bool DeveloperRow(SettingsRowId row) {
	return row == ROW_RECORD || row == ROW_BENCHMARK || row == ROW_SCREENSHOTS;
}

// Animated values: they move toward their targets each frame
struct Anim {
	float value;
	bool set;
	void To(float target, float speed = 16) {
		if (!set) {
			value = target;
			set = true;
		} else {
			value += (target - value) * (1 - expf(-speed * dt));
		}
	}
	void Jump(float v) { value = v; set = true; }
};
Anim sharpFade, tabX, tabW, gridScroll, ringX, ringY, ringW, ringH, ringAlpha, homeScroll[HOME_ROWS], homeY, contentFade, detailFade, detailScroll,
	quitFade, updateFade, keyboardSlide, categoryY, keyX, keyY, endFade;
Anim catalogScroll[CATALOG_ROWS_MAX];

// Held buttons repeat after REPEAT_DELAY_MS, every REPEAT_MS. The triggers page through the game list.
const DWORD REPEAT_DELAY_MS = 400, REPEAT_MS = 70;
const WORD PAGE_UP = 0x0400, PAGE_DOWN = 0x0800;    // bits XInput leaves unused
WORD lastButtons;
DWORD pressedAt, repeatedAt;

const char vsSource[] =
	"struct V { float4 pos : POSITION; float2 uv : TEXCOORD0; };\n"
	"V main(V v) { return v; }\n";

// YUV to RGB with the stream's levels and matrix: c0 = (Y offset, Y scale), c1-c3 = the U and V weights of R, G, B
const char yuvSource[] =
	"sampler y : register(s0);\n"
	"sampler u : register(s1);\n"
	"sampler v : register(s2);\n"
	"float4 levels : register(c0);\n"
	"float4 red : register(c1);\n"
	"float4 green : register(c2);\n"
	"float4 blue : register(c3);\n"
	"float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
	"  float Y = (tex2D(y, uv).r - levels.x) * levels.y;\n"
	"  float2 C = float2(tex2D(u, uv).r - 0.5, tex2D(v, uv).r - 0.5);\n"
	"  return float4(saturate(Y + dot(red.xy, C)), saturate(Y + dot(green.xy, C)), saturate(Y + dot(blue.xy, C)), 1);\n"
	"}\n";

// Shader constants for SetYuvConstants
bool videoFullRange, videoBt601;

void SetYuvConstants() {
	// Video levels put black at 16 and white at 235 (240 for colour)
	float yOffset = videoFullRange ? 0.0f : 16.0f / 255, yScale = videoFullRange ? 1.0f : 255.0f / 219;
	float c = videoFullRange ? 1.0f : 255.0f / 224;
	// R = Y + rv V, G = Y + gu U + gv V, B = Y + bu U
	float rv = videoBt601 ? 1.402f : 1.5748f, gu = videoBt601 ? -0.344136f : -0.187324f;
	float gv = videoBt601 ? -0.714136f : -0.468124f, bu = videoBt601 ? 1.772f : 1.8556f;
	float constants[16] = {
		yOffset, yScale, 0, 0,
		0, rv * c, 0, 0,
		gu * c, gv * c, 0, 0,
		bu * c, 0, 0, 0,
	};
	device->SetPixelShaderConstantF(0, constants, 4);
}

ID3DXBuffer* Compile(const char* source, const char* profile) {
	ID3DXBuffer* code = nullptr;
	ID3DXBuffer* errors = nullptr;
	HRESULT hr = D3DXCompileShader(source, (UINT)strlen(source), nullptr, nullptr, "main", profile, 0, &code, &errors, nullptr);
	if (errors) {
		Log("Shader: %s", (const char*)errors->GetBufferPointer());
		errors->Release();
	}
	return SUCCEEDED(hr) ? code : nullptr;
}

// ---- Pieces shared by the screens ----

// The logo mark from docs/images/icon-512-new.png (embedded RGBA texture), with geometric fallback.
void Mark(float x, float y, float size, DWORD light = TEXT) {
	if (logoTexture) {
		Image(logoTexture, x, y, size, size, 0);
		return;
	}
	float k = size / 128;
	Ring(x + 64 * k, y + 64 * k, 46 * k, 5 * k, BRAND_GREEN);
	Line(x + 36 * k, y + 88 * k, x + 64 * k, y + 36 * k, 14 * k, PURPLE, PURPLE);
	Line(x + 64 * k, y + 36 * k, x + 92 * k, y + 88 * k, 14 * k, PURPLE, BRAND_GREEN);
	Line(x + 36 * k, y + 88 * k, x + 92 * k, y + 88 * k, 14 * k, PURPLE, BRAND_GREEN);
	(void)light;
}

// The mark with XLuna beside it, height 52 (the top bar) or 96 (sign-in)
void Logo(float x, float y, bool large) {
	float h = large ? 96.0f : 52.0f;
	Font bold = large ? LOGO_BOLD_LARGE : LOGO_BOLD, light = large ? LOGO_LIGHT_LARGE : LOGO_LIGHT;
	Mark(x, y, h);
	float tx = x + h * 1.20f, ty = y + (h - FontSize(bold) * 1.2f) * 0.5f;
	float end = Text(tx, ty, bold, "X", TEXT, 0.5f);
	Text(end + FontSize(bold) * 0.04f, ty, light, "Luna", TEXT, 0.5f);
}

float LogoWidth(bool large) {
	float h = large ? 96.0f : 52.0f;
	Font bold = large ? LOGO_BOLD_LARGE : LOGO_BOLD, light = large ? LOGO_LIGHT_LARGE : LOGO_LIGHT;
	return h * 1.20f + TextWidth(bold, "X", 0.5f) + FontSize(bold) * 0.04f + TextWidth(light, "Luna", 0.5f);
}

// The dark obsidian background with subtle XLuna purple/green ambient glow
void Background(float glowX, float glowY) {
	Rect(0, 0, 1920, 1080, BG);
	Shape(Box(glowX, glowY, 1050, 1050, Alpha(BRAND_GREEN, 0.08f), 525).Soft(420));
	Shape(Box(glowX - 420, glowY + 260, 900, 900, Alpha(PURPLE, 0.10f), 450).Soft(400));
}

// A controller button: colored circle for A/B/X/Y, a pill for the rest. Returns the x after its label.
float Hint(float x, float y, const char* button, const char* label) {
	DWORD color = 0;
	if (!strcmp(button, "A")) color = BUTTON_A;
	if (!strcmp(button, "B")) color = BUTTON_B;
	if (!strcmp(button, "X")) color = BUTTON_X;
	if (!strcmp(button, "Y")) color = BUTTON_Y;
	float w;
	if (color) {
		Circle(x + 17, y + 17, 17, color);
		TextMiddle(x, y + 17, 34, LABEL_BOLD, button, 0xFFFFFFFF);
		w = 34;
	} else {
		Font font = (unsigned char)button[0] >= 0x80 ? LABEL_BOLD : KEY;
		w = TextWidth(font, button) + 26;
		if (w < 48)
			w = 48;
		Shape(Box(x, y + 2, w, 30, SURFACE2, 15).Outline(2, LINE));
		TextMiddle(x, y + 17, w, font, button, TEXT);
	}
	return Text(x + w + 10, y + 5, BODY, label, MUTED);
}

// A row of hints along the bottom over a dark band: pairs of button and label
void HintBar(const char* const* items, int count, const char* right = nullptr, float opacity = 0.94f) {
	Rect(0, 1004, 1920, 76, Alpha(BG, opacity));
	float x = 96;
	for (int i = 0; i < count * 2; i += 2)
		x = Hint(x, 1024, items[i], items[i + 1]) + 40;
	if (right)
		TextRight(1824, 1030, BODY, right, DIM);
}

void DrawGearIcon(float cx, float cy, float r, DWORD color) {
	Ring(cx, cy, r * 0.52f, 2.4f, color);
	Circle(cx, cy, r * 0.18f, color);
	for (int i = 0; i < 8; i++) {
		float a = i * (6.2831853f / 8.0f);
		float ca = cosf(a), sa = sinf(a);
		Line(cx + ca * r * 0.62f, cy + sa * r * 0.62f, cx + ca * r * 0.96f, cy + sa * r * 0.96f, 2.6f, color, color);
	}
}

void DrawProfileAvatar(float x, float y, float size, const ProfileChoice& p, bool focused, int urgency = 1) {
	static const DWORD AVATAR_COLORS[] = { 0xFF5B3CE6, 0xFF2FA84F, 0xFF2E7FE8, 0xFFE07A2E, 0xFFB83CE6 };
	D3DTexture* tex = !p.avatarUrl.empty() ? ImagesGet(p.avatarUrl, urgency) : nullptr;
	if (tex) {
		float u0, v0, u1, v1;
		Cover(tex, size, size, u0, v0, u1, v1);
		Image(tex, x, y, size, size, 10, u0, v0, u1, v1);
	} else {
		unsigned int h = 0;
		for (size_t i = 0; i < p.name.size(); i++)
			h = h * 33u + (unsigned char)p.name[i];
		DWORD c = AVATAR_COLORS[h % (sizeof(AVATAR_COLORS) / sizeof(AVATAR_COLORS[0]))];
		DWORD cDark = ((c & 0xFEFEFE) >> 1) | 0xFF000000;
		Shape(Box(x, y, size, size, c, 10).Diagonal(c, cDark));
		char initial[2] = { p.name.empty() ? 'P' : (char)toupper((unsigned char)p.name[0]), 0 };
		TextMiddle(x, y + size * 0.5f, size, size >= 80 ? HERO : LABEL_BOLD, initial, TEXT);
	}
	Shape(Box(x, y, size, size, 0x00000000, 10)
		.Outline(focused ? 3.0f : 1.5f, focused ? ACCENT : Alpha(LINE, 0.9f)));
}

ProfileChoice ActiveProfileSnapshot() {
	ProfileChoice active;
	active.name = "XLuna";
	EnterCriticalSection(&stateLock);
	if (!profileList.empty()) {
		active = profileList[0];
		for (size_t i = 0; i < profileList.size(); i++) {
			if (profileList[i].id == activeProfileId) {
				active = profileList[i];
				break;
			}
		}
	}
	LeaveCriticalSection(&stateLock);
	return active;
}

// The top bar matching docs/images/library-new.png:
// Left: XLuna logo. Center-left: Home, My Library, Catalog, All games.
// Right: Search bar, Settings gear icon, Profile avatar + switcher.
void TopBar() {
	Rect(0, 0, 1920, 108, Alpha(BG, 0.88f));
	Logo(96, 30, false);

	float x = 440, activeX = 0, activeW = 0;
	for (int i = 0; i < NAVBAR_TABS; i++) {
		bool on = i == tab;
		Font font = on ? LABEL_BOLD : LABEL;
		float w = TextWidth(font, TAB_NAMES[i]);
		if (on && focus == FOCUS_TABS)
			Shape(Box(x - 18, 26, w + 36, 56, Alpha(SURFACE2, 0.92f), 28).Outline(2, ACCENT));
		Text(x, 38, font, UiText(TAB_NAMES[i], settings.language.c_str()), on ? TEXT : MUTED);
		if (on) {
			activeX = x;
			activeW = w;
		}
		x += w + 42;
	}
	if (tab < NAVBAR_TABS && activeW > 0) {
		tabX.To(activeX, 20);
		tabW.To(activeW, 20);
		Rect(tabX.value, 76, tabW.value, 4, ACCENT, 2);
	}

	// Right cluster: Settings gear + Active profile avatar
	ProfileChoice prof = ActiveProfileSnapshot();
	std::string profName = Fit(SMALL, prof.name.empty() ? std::string("Account") : prof.name, 130);
	float profPillW = 46 + 10 + TextWidth(SMALL, profName.c_str()) + 18;
	float profX = 1824 - profPillW;
	float gearX = profX - 58;

	bool gearOn = (focus == FOCUS_TOP_GEAR || tab == TAB_SETTINGS);
	Shape(Box(gearX, 28, 48, 48, gearOn ? ACCENT_BG : Alpha(SURFACE, 0.92f), 24)
		.Outline(focus == FOCUS_TOP_GEAR ? 2.2f : 1.2f, gearOn ? ACCENT : LINE));
	DrawGearIcon(gearX + 24, 52, 12.5f, gearOn ? ACCENT : MUTED);

	bool profOn = (focus == FOCUS_TOP_PROFILE);
	Shape(Box(profX, 28, profPillW, 48, Alpha(SURFACE, 0.92f), 24)
		.Outline(profOn ? 2.2f : 1.2f, profOn ? ACCENT : LINE));
	DrawProfileAvatar(profX + 5, 33, 38, prof, profOn);
	Text(profX + 52, 42, SMALL, profName.c_str(), profOn ? TEXT : MUTED);

	// Update indicator pill
	std::string update = settings.checkUpdates ? UpdateAvailable() : std::string();
	if (!update.empty()) {
		std::string label = "v" + update;
		float uw = TextWidth(CHIP, label.c_str()) + 34, ux = gearX - 14 - uw;
		Shape(Box(ux, 38, uw, 28, ACCENT_BG, 14).Outline(1.2f, Alpha(ACCENT, 0.6f)));
		Circle(ux + 13, 52, 4.0f, ACCENT);
		TextMiddle(ux + 20, 52, uw - 24, CHIP, label.c_str(), ACCENT);
	}
}

// Two colors for a game without a picture yet, the same for the same title
void ArtColors(const std::string& title, DWORD& a, DWORD& b) {
	static const DWORD pairs[][2] = {
		{ 0xFF2E5C9A, 0xFF7A3FC2 }, { 0xFF5A4A2A, 0xFF1E2A20 }, { 0xFF6A1E1E, 0xFF1A1A1A }, { 0xFFC9B43A, 0xFF2A1E3A },
		{ 0xFF1E5AA8, 0xFFC25A1E }, { 0xFF3A1E4A, 0xFFC23A3A }, { 0xFF1EA88A, 0xFF2A3A6A }, { 0xFF3A6A2A, 0xFF1A2A3A },
		{ 0xFF6A3A1E, 0xFF2A1A3A }, { 0xFF1E3A6A, 0xFF0E1A2A }, { 0xFF5A1E5A, 0xFF1A0E2A }, { 0xFF2A6A6A, 0xFF1A2A2A },
	};
	unsigned int hash = 2166136261u;
	for (size_t i = 0; i < title.size(); i++)
		hash = (hash ^ (unsigned char)title[i]) * 16777619u;
	const DWORD* pair = pairs[hash % (sizeof(pairs) / sizeof(pairs[0]))];
	a = pair[0];
	b = pair[1];
}

DWORD Darker(DWORD c, float f) {
	DWORD r = (DWORD)(((c >> 16) & 255) * f), g = (DWORD)(((c >> 8) & 255) * f), b = (DWORD)((c & 255) * f);
	return 0xFF000000 | (r << 16) | (g << 8) | b;
}

// The store's name as people know it
std::string StoreName(const std::string& store) {
	static const char* const names[][2] = {
		{ "STEAM", "Steam" }, { "EPIC", "Epic Games Store" }, { "EGS", "Epic Games Store" }, { "UBISOFT", "Ubisoft" },
		{ "UPLAY", "Ubisoft" }, { "EA_APP", "EA app" }, { "ORIGIN", "EA app" }, { "XBOX", "Xbox" }, { "GOG", "GOG" },
		{ "BATTLENET", "Battle.net" }, { "MICROSOFT", "Microsoft Store" }, { "UNKNOWN", "" }, { "NONE", "" },
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (store == names[i][0])
			return names[i][1];
	std::string out = store;
	for (size_t i = 1; i < out.size(); i++)
		out[i] = (char)tolower((unsigned char)out[i]);
	return out;
}

std::string StoreChip(const std::string& store) {
	std::string name = StoreName(store);
	return name == "Epic Games Store" ? "Epic" : name;
}

// A spinner: a short arc going round
void Spinner(float cx, float cy, float r) {
	Ring(cx, cy, r, 4, LINE);
	float a = (Ms() % 1000) / 1000.0f * 6.2831853f;
	for (int i = 0; i < 6; i++) {
		float a0 = a + i * 0.25f, a1 = a0 + 0.25f;
		Line(cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1), 4, ACCENT, ACCENT);
	}
}

void Toggle(float x, float y, bool on) {
	float r = 15.0f;
	Rect(x, y, 62, 30, on ? ACCENT : Alpha(SURFACE2, 0.95f), r);
	Shape(Box(x, y, 62, 30, 0x00000000, r).Outline(1.5f, on ? Alpha(ACCENT, 0.9f) : LINE));
	Circle(x + (on ? 47.0f : 15.0f), y + 15.0f, 11.0f, on ? ON_ACCENT : MUTED);
}

float DrawMetacriticBadge(float x, float y, int score, float height = 26.0f) {
	if (score < 0)
		return 0.0f;
	char scoreBuf[24];
	_snprintf(scoreBuf, sizeof(scoreBuf), "MC %d", score);
	scoreBuf[sizeof(scoreBuf) - 1] = 0;
	DWORD scColor = score >= 75 ? PING_GOOD : score >= 50 ? WARN : DANGER;
	DWORD scBg = score >= 75 ? PING_GOOD_BG : score >= 50 ? PING_WARN_BG : DANGER_BG;
	float sw = TextWidth(CHIP, scoreBuf) + 22.0f;
	Shape(Box(x, y, sw, height, scBg, 6).Outline(1.5f, Alpha(scColor, 0.85f)));
	TextMiddle(x, y + height * 0.5f, sw, CHIP, scoreBuf, scColor);
	return sw;
}

// Text broken into lines that fit width
std::vector<std::string> WrapLines(Font font, const std::string& text, float width) {
	std::vector<std::string> lines;
	std::string line;
	size_t at = 0;
	while (at < text.size()) {
		size_t end = text.find(' ', at);
		if (end == std::string::npos)
			end = text.size();
		std::string word = text.substr(at, end - at);
		std::string candidate = line.empty() ? word : line + " " + word;
		if (!line.empty() && TextWidth(font, candidate.c_str()) > width) {
			lines.push_back(line);
			line = word;
		} else {
			line = candidate;
		}
		at = end + 1;
	}
	if (!line.empty())
		lines.push_back(line);
	return lines;
}

// A question in the middle of the screen with two buttons; selected is 0 (the safe one) or 1
void Dialog(const char* title, const char* body, const char* stay, const char* leave, int selected, float fade,
	bool warning, bool positive = false) {
	SetOpacity(fade);
	Rect(0, 0, 1920, 1080, 0xA6000000);
	const float w = 720, h = 330, x = 600, y = 375 + (1 - fade) * 30;
	Shape(Box(x, y + 20, w, h, 0x8C000000, 20).Soft(60));
	Shape(Box(x, y, w, h, SURFACE, 20).Outline(2, LINE));
	if (warning) {
		Circle(x + 76, y + 76, 28, DANGER_BG);
		TextMiddle(x + 48, y + 76, 56, TITLE, "!", DANGER);
	} else {
		Mark(x + 48, y + 48, 56);
	}
	Text(x + 124, y + 52, TITLE, title, TEXT);
	TextWrapped(x + 124, y + 108, w - 172, LABEL, body, MUTED, 30);
	float by = y + h - 104;
	Shape(Box(x + 124, by, 260, 60, SURFACE2, 10).Outline(selected == 0 ? 3.0f : 0.0f, ACCENT));
	TextMiddle(x + 124, by + 30, 260, LABEL_BOLD, stay, TEXT);
	Shape(Box(x + 400, by, 260, 60, positive ? ACCENT_BG : DANGER_BG, 10).Outline(selected == 1 ? 3.0f : 0.0f,
		positive ? ACCENT : DANGER));
	TextMiddle(x + 400, by + 30, 260, LABEL_BOLD, leave, positive ? ACCENT : DANGER);
	SetOpacity(1);
}

// ---- Game tiles ----

// The tile's picture when it has loaded, its colors until then
void TileArt(const Game& game, float x, float y, float w, float h, float radius) {
	D3DTexture* picture = ImagesGet(CatalogImageUrl(game.art, TILE_PICTURE));
	if (picture) {
		float u0, v0, u1, v1;
		Cover(picture, w, h, u0, v0, u1, v1);
		Image(picture, x, y, w, h, radius, u0, v0, u1, v1);
	} else {
		DWORD a, b;
		ArtColors(game.title, a, b);
		Shape(Box(x, y, w, h, a, radius).Diagonal(a, b));
	}
}

// Whether the game is the one left running in the cloud, on any of its stores
bool IsRunning(const Game& game) {
	if (runningAppId.empty())
		return false;
	if (game.appId == runningAppId)
		return true;
	for (size_t s = 0; s < game.stores.size(); s++)
		if (game.stores[s].appId == runningAppId)
			return true;
	return false;
}


void TileEx(const Game& game, float x, float y, float w, float h) {
	if (y > 1080 || y + h < 0 || x > 1920 || x + w < 0) {
		if (y < 1080 + 2 * GRID_ROW && y + h > -GRID_ROW && x < 1920 + 4 * w)
			ImagesGet(CatalogImageUrl(game.art, TILE_PICTURE));
		return;
	}
	float sx = w / TILE_W, sy = h / TILE_H;
	TileArt(game, x, y, w, h, 10);
	Shape(Box(x, y + h - 86 * sy, w, 86 * sy, 0, 10).Vertical(0x00000000, 0xDC000000));
	Shape(Box(x, y, w, h, 0x00000000, 10).Outline(1.0f, Alpha(0xFFFFFFFF, 0.08f)));
	Text(x + 16 * sx, y + h - 38 * sy, TILE, Fit(TILE, game.title, w - 32 * sx).c_str(), TEXT);
	if (IsRunning(game)) {
		float cw = TextWidth(CHIP, "RUNNING") + 24;
		Rect(x + 14, y + 14, cw, 26, ACCENT, 13);
		TextMiddle(x + 14, y + 27, cw, CHIP, "RUNNING", ON_ACCENT);
	}
}

void DrawPlayTriangle(float cx, float cy, float size, DWORD color) {
	Line(cx - size * 0.4f, cy - size * 0.55f, cx - size * 0.4f, cy + size * 0.55f, 2.8f, color, color);
	Line(cx - size * 0.4f, cy - size * 0.55f, cx + size * 0.55f, cy, 2.8f, color, color);
	Line(cx - size * 0.4f, cy + size * 0.55f, cx + size * 0.55f, cy, 2.8f, color, color);
}

std::string FormatGenresClean(const std::string& raw, int maxItems = 3) {
	std::string out;
	int count = 0;
	size_t at = 0;
	while (at < raw.size() && count < maxItems) {
		while (at < raw.size() && raw[at] == ' ')
			at++;
		if (at >= raw.size())
			break;
		size_t end = raw.find(' ', at);
		if (end == std::string::npos)
			end = raw.size();
		std::string w = raw.substr(at, end - at);
		if (!w.empty() && w != "RTXENABLED" && w != "FREETOPLAY") {
			std::string nice;
			nice += (char)toupper((unsigned char)w[0]);
			for (size_t k = 1; k < w.size(); k++)
				nice += (char)tolower((unsigned char)w[k]);
			if (!out.empty())
				out += " \xC2\xB7 ";
			out += nice;
			count++;
		}
		at = end + 1;
	}
	return out;
}

// Netflix-style expanded card matching docs/images/library-new.png
void DrawExpandedCard(const Game& game, float x, float y, float w, bool trailerPreview = false) {
	const float artH = 178.0f;
	const float bodyH = 154.0f;
	const float h = artH + bodyH;
	if (x < 96) x = 96;
	if (x + w > 1824) x = 1824 - w;

	Shape(Box(x - 4, y + 10, w + 8, h + 4, Alpha(0xFF000000, 0.72f), 14).Soft(32));
	Shape(Box(x - 4, y - 4, w + 8, h + 8, Alpha(ACCENT, 0.34f), 16).Soft(28));
	Rect(x, y, w, h, SURFACE, 12);

	// Top 16:9 artwork
	if (trailerPreview)
		DrawYuvRect(x, y, w, artH, trailerTextures[trailerSet], trailerFullRange, trailerBt601);
	else
		TileArt(game, x, y, w, artH, 12);
	Shape(Box(x, y + artH - 54, w, 54, 0, 0).Vertical(0x00000000, SURFACE));
	if (IsRunning(game)) {
		float cw = TextWidth(CHIP, "RUNNING") + 22;
		Rect(x + 14, y + 14, cw, 24, ACCENT, 12);
		TextMiddle(x + 14, y + 26, cw, CHIP, "RUNNING", ON_ACCENT);
	}

	// Action strip: white Play pill + (+) + (i)
	float bx = x + 16, by = y + artH + 4;
	Rect(bx, by, 108, 34, PLAY_BG, 17);
	DrawPlayTriangle(bx + 22, by + 17, 10.0f, PLAY_FG);
	Text(bx + 36, by + 7, CHIP, UiText(IsRunning(game) ? "Resume" : "Play", settings.language.c_str()), PLAY_FG);

	Shape(Box(bx + 118, by, 34, 34, SURFACE2, 17).Outline(1.2f, LINE));
	TextMiddle(bx + 118, by + 17, 34, LABEL_BOLD, "+", TEXT);
	Shape(Box(bx + 160, by, 34, 34, SURFACE2, 17).Outline(1.2f, LINE));
	TextMiddle(bx + 160, by + 17, 34, SMALL, "i", MUTED);

	// Meta line: Match / Metacritic + year + age rating + HD
	float my = by + 44;
	float mx = bx;
	if (game.metacritic >= 0) {
		char mb[24];
		_snprintf(mb, sizeof(mb), "%d%% Match", game.metacritic);
		mb[sizeof(mb) - 1] = 0;
		mx = Text(mx, my, CHIP, mb, ACCENT) + 12;
	} else {
		mx = Text(mx, my, CHIP, "Ready", ACCENT) + 12;
	}
	if (game.releaseYear > 0) {
		char yb[12];
		_snprintf(yb, sizeof(yb), "%d", game.releaseYear);
		yb[sizeof(yb) - 1] = 0;
		mx = Text(mx, my, CHIP, yb, MUTED) + 10;
	}
	if (!game.ageRating.empty()) {
		float aw = TextWidth(CHIP, game.ageRating.c_str()) + 14;
		Shape(Box(mx, my - 2, aw, 20, SURFACE2, 4).Outline(1.0f, LINE));
		TextMiddle(mx, my + 8, aw, CHIP, game.ageRating.c_str(), MUTED);
		mx += aw + 8;
	}
	float hw = TextWidth(CHIP, "HD") + 14;
	Shape(Box(mx, my - 2, hw, 20, SURFACE2, 4).Outline(1.0f, LINE));
	TextMiddle(mx, my + 8, hw, CHIP, "HD", MUTED);

	// Short description (2 lines)
	float dy = my + 24;
	std::string desc = game.description.empty() ? game.title : game.description;
	std::vector<std::string> dlines = WrapLines(SMALL, desc, w - 32);
	if (!dlines.empty())
		Text(bx, dy, SMALL, Fit(SMALL, dlines[0], w - 32).c_str(), MUTED);
	if (dlines.size() > 1)
		Text(bx, dy + 20, SMALL, Fit(SMALL, dlines[1], w - 32).c_str(), MUTED);

	// Genre tags at bottom
	std::string gline = FormatGenresClean(game.genres, 3);
	if (!gline.empty())
		Text(bx, y + h - 26, CHIP, Fit(CHIP, gline, w - 32).c_str(), DIM);

	// Crisp lime-green border around the entire expanded card
	Shape(Box(x, y, w, h, 0x00000000, 12).Outline(3.0f, ACCENT));
}

void Tile(const Game& game, float x, float y) {
	TileEx(game, x, y, TILE_W, TILE_H);
}

// The focus ring around the selected tile, sliding between tiles and fading when the focus is elsewhere. The glow goes
// behind the tiles (FocusGlow, which also moves the ring), the outline over them (FocusRing).
// The selected game's big picture is fetched once it has stayed selected a moment, so its page opens sharp
const Game* hovered;
DWORD hoveredSince;

// The game page's picture: only the sharp one is shown, fading in once it's here
const int SHARP_PICTURE = 1920, SHARP_URGENCY = 1;

void Prefetch(const Game* game) {
	if (game != hovered) {
		hovered = game;
		hoveredSince = Ms();
	}
	if (game && Ms() - hoveredSince > 200)
		ImagesGet(CatalogImageUrl(game->hero, SHARP_PICTURE), SHARP_URGENCY);
}

void FocusGlow(float x, float y, bool shown, float w = TILE_W, float h = TILE_H) {
	ringX.To(x, 22);
	ringY.To(y, 22);
	ringW.To(w, 22);
	ringH.To(h, 22);
	ringAlpha.To(shown ? 1.0f : 0.0f, 14);
	if (ringAlpha.value < 0.02f)
		return;
	SetOpacity(ringAlpha.value);
	Shape(Box(ringX.value - 4, ringY.value - 4, ringW.value + 8, ringH.value + 8, Alpha(ACCENT, 0.5f), 14).Soft(30));
	SetOpacity(1);
}

void FocusRing() {
	if (ringAlpha.value < 0.02f)
		return;
	SetOpacity(ringAlpha.value);
	Shape(Box(ringX.value - 4, ringY.value - 4, ringW.value + 8, ringH.value + 8, 0x00000000, 14).Outline(4, ACCENT));
	SetOpacity(1);
}

// ---- Search ----

std::string Lower(const std::string& s) {
	std::string out = s;
	for (size_t i = 0; i < out.size(); i++)
		out[i] = (char)tolower((unsigned char)out[i]);
	return out;
}

const std::vector<Game>* g_sortSource = nullptr;
bool HasIdIn(const std::vector<std::string>& ids, const std::string& id);
bool HasGenre(const Game& game, const char* name);
void LoadMyLibrary();
void RefreshMyLibraryGames() {
	LoadMyLibrary();
	myListGames.clear();
	for (size_t i = 0; i < myListIds.size(); i++) {
		const Game* found = nullptr;
		for (int l = 0; l < 2 && !found; l++)
			for (size_t g = 0; lists[l] && g < lists[l]->size(); g++)
				if ((*lists[l])[g].appId == myListIds[i]) {
					found = &(*lists[l])[g];
					break;
				}
		if (found)
			myListGames.push_back(*found);
	}
}
bool CompareGameTitleIdx(int a, int b) {
	return _stricmp((*g_sortSource)[a].title.c_str(), (*g_sortSource)[b].title.c_str()) < 0;
}

// The games of list i that match its search, refreshed when the list or the search changes.
// TAB_RECENT shows only games played; TAB_ALL sorts alphabetically A-Z.
const std::vector<int>& Matches(int tabIdx) {
	const std::vector<Game>* list = lists[TabToList(tabIdx)];
	if (tabIdx == TAB_RECENT) {
		RefreshMyLibraryGames();
		list = &myListGames;
		matchedOnce[tabIdx] = false;
	}
	size_t size = list ? list->size() : 0;
	std::string needle = tabIdx == TAB_RECENT ? std::string() : Lower(query[tabIdx]);
	int genre = tabIdx == TAB_ALL ? allGenreFilter : 0;
	if (!matchedOnce[tabIdx] || matchedList[tabIdx] != list || matchedSize[tabIdx] != size ||
		matchedQuery[tabIdx] != needle || matchedGenre[tabIdx] != genre) {
		matchedOnce[tabIdx] = true;
		matchedList[tabIdx] = list;
		matchedSize[tabIdx] = size;
		matchedQuery[tabIdx] = needle;
		matchedGenre[tabIdx] = genre;
		matches[tabIdx].clear();
		for (size_t g = 0; g < size; g++) {
			const Game& game = (*list)[g];
			bool match = needle.empty() || Lower(game.title).find(needle) != std::string::npos;
			if (match && genre > 0) {
				const AllGamesGenre& filter = ALL_GAMES_GENRES[genre];
				match = HasGenre(game, filter.key1) || HasGenre(game, filter.key2) || HasGenre(game, filter.key3);
			}
			if (match)
				matches[tabIdx].push_back((int)g);
		}
		if (tabIdx == TAB_ALL && list && !matches[tabIdx].empty()) {
			g_sortSource = list;
			std::sort(matches[tabIdx].begin(), matches[tabIdx].end(), CompareGameTitleIdx);
		}
		if (selected[tabIdx] >= (int)matches[tabIdx].size())
			selected[tabIdx] = matches[tabIdx].empty() ? 0 : (int)matches[tabIdx].size() - 1;
	}
	return matches[tabIdx];
}

void SearchField(int i, float x, float y, float w) {
	bool on = focus == FOCUS_SEARCH || focus == FOCUS_KEYBOARD;
	Shape(Box(x, y, w, 56, SURFACE2, 28).Outline(2, on ? ACCENT : LINE));
	DWORD icon = on ? TEXT : MUTED;
	Ring(x + 32, y + 25, 10, 3, icon);
	Line(x + 39, y + 32, x + 46, y + 39, 3, icon, icon);
	if (query[i].empty() && focus != FOCUS_KEYBOARD) {
		Text(x + 62, y + 14, LABEL, UiText(i == 0 ? "Cerca nella libreria" : "Cerca tutti i giochi",
			settings.language.c_str()), DIM);
	} else {
		std::string shown = Fit(LABEL, query[i], w - 220);
		float end = Text(x + 62, y + 14, LABEL, shown.c_str(), TEXT);
		if (focus == FOCUS_KEYBOARD && (Ms() / 500) % 2 == 0)
			Rect(end + 3, y + 14, 2, 28, ACCENT);
	}
	if (!query[i].empty()) {
		char text[32];
		size_t n = Matches(i).size();
		_snprintf(text, sizeof(text), "%u result%s", (unsigned)n, n == 1 ? "" : "s");
		text[sizeof(text) - 1] = 0;
		TextRight(x + w - 24, y + 17, BODY, text, MUTED);
	}
}

void SearchKeyboard() {
	keyboardSlide.To(focus == FOCUS_KEYBOARD ? 0.0f : 1.0f, 18);
	if (keyboardSlide.value > 0.99f)
		return;
	const float kx = 360, kw = 1200, cell = 104, gap = 8;
	float ky = 700 + keyboardSlide.value * 400;
	SetOpacity(1 - keyboardSlide.value);
	Shape(Box(kx, ky - 12, kw, 300, 0x80000000, 20).Soft(40));
	Shape(Box(kx, ky, kw, 300, Alpha(SURFACE, 0.97f), 20).Outline(2, LINE));
	float x0 = kx + 32, y0 = ky + 24;
	static const char* const bottom[3] = { "Space", "Delete", "Done" };
	static const int starts[3] = { 0, 4, 7 }, spans[3] = { 4, 3, 3 };
	// The key highlight slides
	float hx, hw;
	if (keyRow < 4) {
		hx = x0 + keyColumn * (cell + gap);
		hw = cell;
	} else {
		int part = keyColumn < 4 ? 0 : keyColumn < 7 ? 1 : 2;
		hx = x0 + starts[part] * (cell + gap);
		hw = spans[part] * cell + (spans[part] - 1) * gap;
	}
	keyX.To(hx, 26);
	keyY.To(keyRow * 52.0f, 26);
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 10; c++)
			Rect(x0 + c * (cell + gap), y0 + r * 52, cell, 44, SURFACE2, 8);
	for (int i = 0; i < 3; i++) {
		float x = x0 + starts[i] * (cell + gap), w = spans[i] * cell + (spans[i] - 1) * gap;
		Shape(Box(x, y0 + 4 * 52, w, 44, i == 2 ? ACCENT_BG : SURFACE2, 8).Outline(i == 2 ? 2.0f : 0.0f, ACCENT));
	}
	Rect(keyX.value, y0 + keyY.value, hw, 44, ACCENT, 8);
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 10; c++) {
			char label[2] = { (char)toupper((unsigned char)SEARCH_KEYS[r][c]), 0 };
			bool on = r == keyRow && c == keyColumn;
			TextMiddle(x0 + c * (cell + gap), y0 + r * 52 + 22, cell, LABEL_BOLD, label, on ? ON_ACCENT : TEXT);
		}
	for (int i = 0; i < 3; i++) {
		float x = x0 + starts[i] * (cell + gap), w = spans[i] * cell + (spans[i] - 1) * gap;
		bool on = keyRow == 4 && keyColumn >= starts[i] && keyColumn < starts[i] + spans[i];
		TextMiddle(x, y0 + 4 * 52 + 22, w, LABEL_BOLD, bottom[i], on ? ON_ACCENT : i == 2 ? ACCENT : TEXT);
	}
	SetOpacity(1);
}

// ---- Library and All games ----

const char* const EMPTY_LIBRARY_HINT = "Your library is empty: link Steam and your other stores at play.amazonluna.com";
const char* const EMPTY_LIBRARY_HELP =
	"Your Amazon Luna library is empty. Link Steam, Epic or Xbox at play.amazonluna.com, sync, then restart XLuna.";

void DrawAlphabetRail(const std::string& activeTitle, int selIdx, int total) {
	const char* const letters = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	char activeCh = '#';
	if (!activeTitle.empty()) {
		unsigned char c = (unsigned char)toupper((unsigned char)activeTitle[0]);
		if (c >= 'A' && c <= 'Z')
			activeCh = (char)c;
	}
	const float rx = 1852, ry = 224, rw = 44, rh = 748;
	Shape(Box(rx, ry, rw, rh, Alpha(SURFACE, 0.85f), 22).Outline(1.0f, LINE));
	float step = (rh - 24.0f) / 27.0f;
	for (int i = 0; i < 27; i++) {
		char lbl[2] = { letters[i], 0 };
		bool isOn = (letters[i] == activeCh && total > 0);
		float ly = ry + 12.0f + i * step;
		if (isOn)
			Circle(rx + rw * 0.5f, ly + step * 0.5f, 12.0f, ACCENT);
		TextMiddle(rx, ly + step * 0.5f, rw, CHIP, lbl, isOn ? ON_ACCENT : DIM);
	}
	if (total > 1) {
		float thumbY = ry + 12.0f + ((float)selIdx / (float)(total - 1)) * (rh - 40.0f);
		Rect(rx - 7, thumbY, 4, 16, ACCENT, 2);
	}
}

void DrawAllGamesSidebar() {
	if (!allSidebarOpen) {
		Shape(Box(36, 410, 54, 118, Alpha(SURFACE, 0.94f), 14).Outline(1.5f, ACCENT));
		TextMiddle(36, 442, 54, LABEL_BOLD, "\xE2\x80\xBA", ACCENT);
		TextMiddle(36, 490, 54, CHIP, "X", MUTED);
		return;
	}

	const float x = 40, y = 220, w = 344, h = 740;
	Shape(Box(x, y + 10, w, h, 0x66000000, 18).Soft(32));
	Shape(Box(x, y, w, h, 0, 18).Vertical(SURFACE, Alpha(SURFACE2, 0.88f)).Outline(1.4f, LINE));
	Text(x + 24, y + 20, CAPS, "CATEGORIES", MUTED, 2);
	TextRight(x + w - 24, y + 22, CHIP, "X  HIDE", DIM);
	for (int i = 0; i < ALL_GAMES_GENRE_COUNT; i++) {
		float rowY = y + 56 + i * 54.0f;
		bool selectedFilter = i == allGenreFilter;
		bool focused = i == allGenreFocus && focus == FOCUS_ALL_FILTERS;
		if (selectedFilter || focused) {
			Shape(Box(x + 12, rowY, w - 24, 46, selectedFilter ? Alpha(ACCENT, 0.16f) : Alpha(SURFACE2, 0.75f), 11)
				.Outline(focused ? 2.0f : 1.2f, selectedFilter ? ACCENT : LINE));
			if (selectedFilter)
				Rect(x + 16, rowY + 10, 4, 26, ACCENT, 2);
		}
		Text(x + 30, rowY + 10, focused || selectedFilter ? LABEL_BOLD : LABEL,
			UiText(ALL_GAMES_GENRES[i].title, settings.language.c_str()),
			focused || selectedFilter ? TEXT : MUTED);
	}
}

void DrawGrid(int tabIdx) {
	const std::vector<int>& found = Matches(tabIdx);
	const std::vector<Game>& list = *MatchList(tabIdx);
	int count = (int)found.size();
	int sel = selected[tabIdx];
	bool allGames = tabIdx == TAB_ALL;
	float gridX = allGames && allSidebarOpen ? 430.0f : GRID_X;

	const float tileW = allGames ? (allSidebarOpen ? 270.0f : 314.0f) : TILE_W;
	const float tileGap = allGames ? (allSidebarOpen ? 14.0f : 24.0f) : TILE_GAP;
	const float rowStep = TILE_H + 36.0f;

	int selRow = sel / COLUMNS, rows = (count + COLUMNS - 1) / COLUMNS;
	int topRow = selRow - 1 < 0 ? 0 : selRow - 1;
	if (topRow > rows - 3)
		topRow = rows - 3 < 0 ? 0 : rows - 3;
	gridScroll.To(topRow * rowStep, 14);
	float scroll = gridScroll.value;
	int firstRow = (int)(scroll / rowStep);
	if (count)
		FocusGlow(gridX + (sel % COLUMNS) * (tileW + tileGap), GRID_Y + selRow * rowStep - scroll,
			focus == FOCUS_CONTENT, tileW, TILE_H);
	for (int row = firstRow; row < firstRow + 7 && row < rows; row++)
		for (int column = 0; column < COLUMNS; column++) {
			int index = row * COLUMNS + column;
			if (index >= count)
				break;
			TileEx(list[found[index]], gridX + column * (tileW + tileGap), GRID_Y + row * rowStep - scroll,
				tileW, TILE_H);
		}
	if (count && focus == FOCUS_CONTENT)
		Prefetch(&list[found[sel]]);
	if (count)
		FocusRing();
	else {
		const char* emptyTitle = !query[tabIdx].empty() ? UiText("Nessun risultato", settings.language.c_str())
			: UiText("Libreria vuota", settings.language.c_str());
		const char* emptyBody = !query[tabIdx].empty() ? UiText("Prova con un altro titolo nella ricerca.",
			settings.language.c_str())
			: (tabIdx == TAB_RECENT ? UiText("Aggiungi giochi dalla pagina del gioco con il pulsante La mia libreria.",
				settings.language.c_str())
				: EMPTY_LIBRARY_HELP);
		Shape(Box(96, GRID_Y + 16, 860, 144, SURFACE, 16).Outline(1.5f, LINE));
		Text(128, GRID_Y + 46, H2, emptyTitle, TEXT);
		Text(128, GRID_Y + 96, LABEL, emptyBody, MUTED);
	}

	// Header band over scrolling content
	Rect(0, 0, 1920, 196, BG);
	Shape(Box(0, 196, 1920, 36, BG).Vertical(BG, Alpha(BG, 0)));

	char countText[48];
	_snprintf(countText, sizeof(countText), "%d gioch%s", count, count == 1 ? "o" : "i");
	countText[sizeof(countText) - 1] = 0;
	float headerX = allGames && allSidebarOpen ? 430.0f : 96.0f;
	float end = Text(headerX, 134, H2, UiText(tabIdx == TAB_RECENT ? "La mia libreria" : "Tutti i giochi (A-Z)",
		settings.language.c_str()), TEXT);
	Text(end + 22, 144, BODY, countText, DIM);
	if (tabIdx == TAB_ALL)
		SearchField(tabIdx, 1224, 126, 600);

	if (allGames) {
		DrawAllGamesSidebar();
		DrawAlphabetRail(count ? list[found[sel]].title : std::string(), sel, count);
	}
}

// ---- Home ----

struct HomeGenre {
	const char* title;
	const char* key1;
	const char* key2;
	const char* without;
};
const HomeGenre HOME_GENRES[HOME_GENRE_COUNT] = {
	{ "Horror & Survival", "HORROR ", "SURVIVALHORROR ", nullptr },
	{ "Azione", "ACTION ", "ACTIONADVENTURE ", nullptr },
	{ "GDR / RPG", "ROLEPLAYING ", "RPG ", nullptr },
	{ "Sparatutto", "FIRSTPERSONSHOOTER ", "SHOOTER ", nullptr },
	{ "Avventura", "ADVENTURE ", nullptr, nullptr },
	{ "Corse & Guida", "RACING ", "DRIVING ", nullptr },
	{ "Sport", "SPORTS ", nullptr, "RACING " },
	{ "Strategia", "STRATEGY ", nullptr, nullptr },
	{ "Simulazione", "SIMULATION ", nullptr, nullptr },
	{ "Free to Play & Indie", "FREETOPLAY ", "INDIE ", nullptr },
};

struct CatalogGenre {
	const char* title;
	const char* key1;
	const char* key2;
	const char* key3;
};
const CatalogGenre CATALOG_GENRES[CATALOG_GENRE_COUNT] = {
	{ "Horror & Survival", "HORROR ", "SURVIVALHORROR ", nullptr },
	{ "Action", "ACTION ", "ACTIONADVENTURE ", "BEATEMUP " },
	{ "RPG", "ROLEPLAYING ", "RPG ", "MMORPG " },
	{ "Shooter", "FIRSTPERSONSHOOTER ", "SHOOTER ", "TWINSTICKSHOOTER " },
	{ "Adventure", "ADVENTURE ", "POINTANDCLICK ", "VISUALNOVEL " },
	{ "Racing & Driving", "RACING ", "DRIVING ", "VEHICLES " },
	{ "Sports", "SPORTS ", "SPORT ", nullptr },
	{ "Strategy", "STRATEGY ", "TACTICAL ", "TOWERDEFENSE " },
	{ "Simulation", "SIMULATION ", "SIM ", nullptr },
	{ "Puzzle", "PUZZLE ", "TRIVIA ", nullptr },
	{ "Fighting", "FIGHTING ", "WRESTLING ", "BRAWLER " },
	{ "Indie & Casual", "INDIE ", "CASUAL ", "PLATFORMER " },
};
std::vector<std::vector<const Game*> > catalogShelves;
std::vector<const char*> catalogShelfTitles;
const std::vector<Game>* catalogShelfSource;
size_t catalogShelfSize;
bool catalogShelvesReady;

bool FreeHit(const Game& game) {
	return false;
}

bool HasGenre(const Game& game, const char* name) {
	return name && (" " + game.genres).find(std::string(" ") + name) != std::string::npos;
}

bool InGenre(const Game& game, const HomeGenre& genre) {
	bool match = HasGenre(game, genre.key1) || HasGenre(game, genre.key2);
	if (!match || (genre.without && HasGenre(game, genre.without)))
		return false;
	return true;
}

bool InCatalogGenre(const Game& game, const CatalogGenre& genre) {
	return HasGenre(game, genre.key1) || HasGenre(game, genre.key2) || HasGenre(game, genre.key3);
}

void RefreshCatalogShelves() {
	if (catalogShelvesReady && catalogShelfSource == lists[1] &&
		catalogShelfSize == (lists[1] ? lists[1]->size() : 0))
		return;
	catalogShelvesReady = true;
	catalogShelfSource = lists[1];
	catalogShelfSize = lists[1] ? lists[1]->size() : 0;
	catalogShelves.clear();
	catalogShelfTitles.clear();
	if (!lists[1])
		return;

	for (int genre = 0; genre < CATALOG_GENRE_COUNT; genre++) {
		std::vector<const Game*> shelf;
		for (size_t g = 0; g < lists[1]->size(); g++)
			if (InCatalogGenre((*lists[1])[g], CATALOG_GENRES[genre]))
				shelf.push_back(&(*lists[1])[g]);
		if (!shelf.empty()) {
			catalogShelves.push_back(shelf);
			catalogShelfTitles.push_back(CATALOG_GENRES[genre].title);
		}
	}

	std::vector<const Game*> other;
	for (size_t g = 0; g < lists[1]->size(); g++) {
		bool categorized = false;
		for (int genre = 0; genre < CATALOG_GENRE_COUNT; genre++)
			if (InCatalogGenre((*lists[1])[g], CATALOG_GENRES[genre])) {
				categorized = true;
				break;
			}
		if (!categorized)
			other.push_back(&(*lists[1])[g]);
	}
	if (!other.empty()) {
		catalogShelves.push_back(other);
		catalogShelfTitles.push_back("Altri titoli");
	}
}

// Home rows are compacted in order, so empty history, library and genre groups never interrupt D-pad navigation.
int HomeRow(int row, const Game** out, const char** titleOut = nullptr, bool* isLibraryOut = nullptr) {
	if (titleOut)
		*titleOut = nullptr;
	if (isLibraryOut)
		*isLibraryOut = false;
	if (row < 0)
		return 0;
	int shelf = 0, n = 0;
	if (lists[0]) {
		if (haveRunningGame)
			n = 1;
		for (size_t g = 0; g < lists[0]->size() && n < HOME_MAX; g++)
			if (!(*lists[0])[g].lastPlayed.empty() && !IsRunning((*lists[0])[g]))
				n++;
		if (n) {
			if (shelf++ == row) {
				int at = 0;
				if (haveRunningGame)
					out[at++] = &runningGame;
				for (size_t g = 0; g < lists[0]->size() && at < HOME_MAX; g++)
					if (!(*lists[0])[g].lastPlayed.empty() && !IsRunning((*lists[0])[g]))
						out[at++] = &(*lists[0])[g];
				if (titleOut)
					*titleOut = UiText("Continua a giocare", settings.language.c_str());
				return at;
			}
		}
	}

	RefreshMyLibraryGames();
	n = (int)myListGames.size();
	if (n) {
		if (shelf++ == row) {
			n = n < HOME_MAX ? n : HOME_MAX;
			for (int g = 0; g < n; g++)
				out[g] = &myListGames[g];
			if (titleOut)
				*titleOut = UiText("La mia libreria", settings.language.c_str());
			if (isLibraryOut)
				*isLibraryOut = true;
			return n;
		}
	}

	if (lists[0]) {
		for (int genre = 0; genre < HOME_GENRE_COUNT; genre++) {
			n = 0;
			for (size_t g = 0; g < lists[0]->size() && n < HOME_MAX; g++)
				if (InGenre((*lists[0])[g], HOME_GENRES[genre]))
					n++;
			if (!n)
				continue;
			if (shelf++ == row) {
				int at = 0;
				for (size_t g = 0; g < lists[0]->size() && at < HOME_MAX; g++)
					if (InGenre((*lists[0])[g], HOME_GENRES[genre]))
						out[at++] = &(*lists[0])[g];
				if (titleOut)
					*titleOut = UiText(HOME_GENRES[genre].title, settings.language.c_str());
				return at;
			}
		}
	}

	if (lists[0]) {
		n = 0;
		for (size_t g = 0; g < lists[0]->size() && n < HOME_MAX; g++) {
			bool categorized = false;
			for (int genre = 0; genre < HOME_GENRE_COUNT; genre++)
				if (InGenre((*lists[0])[g], HOME_GENRES[genre])) {
					categorized = true;
					break;
				}
			if (!categorized)
				n++;
		}
		if (n) {
			if (shelf++ == row) {
				int at = 0;
				for (size_t g = 0; g < lists[0]->size() && at < HOME_MAX; g++) {
					bool categorized = false;
					for (int genre = 0; genre < HOME_GENRE_COUNT; genre++)
						if (InGenre((*lists[0])[g], HOME_GENRES[genre])) {
							categorized = true;
							break;
						}
					if (!categorized)
						out[at++] = &(*lists[0])[g];
				}
				if (titleOut)
					*titleOut = UiText("Altri titoli", settings.language.c_str());
				return at;
			}
		}
	}
	return 0;
}

// Catalog sections use every title from the full catalog, and omit genres that have no games.
int CatalogRow(int row, std::vector<const Game*>& out, const char*& titleOut) {
	RefreshCatalogShelves();
	out.clear();
	titleOut = nullptr;
	if (row < 0 || row >= (int)catalogShelves.size())
		return 0;
	out = catalogShelves[row];
	titleOut = UiText(catalogShelfTitles[row], settings.language.c_str());
	return (int)out.size();
}

void DrawHome() {
	// Netflix-style Dashboard matching docs/images/library-new.png
	const float HERO_TOP = 112, HERO_H = 380;
	const float HOME_Y = HERO_TOP + HERO_H + 16;
	const float ROW_H = 388;
	const float FOCUSED_ROW_Y = 388;
	const float EXP_W = 368;

	int shown = 0;
	const Game* games[HOME_MAX];
	for (int row = 0; row < HOME_ROWS && HomeRow(row, games); row++)
		shown++;
	if (homeRow >= shown)
		homeRow = shown ? shown - 1 : 0;
	float targetScroll = focus == FOCUS_CONTENT ? homeRow * ROW_H + HOME_Y - FOCUSED_ROW_Y : 0.0f;
	homeY.To(targetScroll, 14);

	const Game* heroGame = nullptr;
	RefreshMyLibraryGames();
	if (!myListGames.empty())
		heroGame = &myListGames[0];
	else if (lists[0] && !lists[0]->empty())
		heroGame = &(*lists[0])[0];

	if (heroGame) {
		float hy = HERO_TOP - homeY.value;
		if (hy + HERO_H > 0 && hy < 1080) {
			D3DTexture* heroPic = ImagesGet(CatalogImageUrl(heroGame->hero, SHARP_PICTURE), SHARP_URGENCY);
			bool heroTrailer = trailerSet >= 0 && TrailerPreviewIs(PREVIEW_HOME_HERO, *heroGame);
			if (heroTrailer) {
				DrawYuvRect(600, hy - 30, 1320, 560, trailerTextures[trailerSet], trailerFullRange, trailerBt601);
			} else if (heroPic) {
				float u0, v0, u1, v1;
				Cover(heroPic, 1320, 560, u0, v0, u1, v1);
				Image(heroPic, 600, hy - 30, 1320, 560, 0, u0, v0, u1, v1);
			} else {
				DWORD a, b;
				ArtColors(heroGame->title, a, b);
				Shape(Box(600, hy - 30, 1320, 560, a, 0).Diagonal(a, b));
			}
			// Smooth left-to-right and top/bottom fades into obsidian BG
			Shape(Box(0, hy - 30, 1400, 560, 0).Horizontal(BG, 0x000E1014));
			Shape(Box(0, hy + 260, 1920, 270, 0).Vertical(0x000E1014, BG));

			bool heroRunning = IsRunning(*heroGame);
			std::string eyebrow = heroRunning ? "\xE2\x80\xA2  " +
				std::string(UiText("IN ESECUZIONE", settings.language.c_str())) + "  \xE2\x80\xA2"
				: "\xE2\x80\xA2  " + std::string(UiText("In primo piano", settings.language.c_str())) +
					"  \xE2\x80\xA2  " + UiText("Consigliato", settings.language.c_str());
			Text(96, hy + 22, CAPS, eyebrow.c_str(), ACCENT, 2.5f);
			Font big = TextWidth(HERO, heroGame->title.c_str()) <= 860 ? HERO : H1;
			float titleY = hy + 52;
			Text(96, titleY, big, Fit(big, heroGame->title, 860).c_str(), TEXT);

			// Metadata strip: Gioco · Genres · Year · PEGI · HD
			float metaY = titleY + FontSize(big) * 1.2f + 10;
			float mx = 96;
			std::string gClean = FormatGenresClean(heroGame->genres, 2);
			std::string metaStr = UiText("Gioco", settings.language.c_str());
			if (!gClean.empty()) metaStr += " \xC2\xB7 " + gClean;
			if (heroGame->releaseYear > 0) {
				char yb[16];
				_snprintf(yb, sizeof(yb), " \xC2\xB7 %d", heroGame->releaseYear);
				yb[sizeof(yb) - 1] = 0;
				metaStr += yb;
			}
			mx = Text(mx, metaY, BODY, Fit(BODY, metaStr, 620).c_str(), MUTED) + 14;
			if (!heroGame->ageRating.empty()) {
				float aw = TextWidth(CHIP, heroGame->ageRating.c_str()) + 16;
				Shape(Box(mx, metaY + 1, aw, 22, SURFACE2, 4).Outline(1.0f, LINE));
				TextMiddle(mx, metaY + 12, aw, CHIP, heroGame->ageRating.c_str(), MUTED);
				mx += aw + 8;
			}
			float hw = TextWidth(CHIP, "HD") + 16;
			Shape(Box(mx, metaY + 1, hw, 22, SURFACE2, 4).Outline(1.0f, LINE));
			TextMiddle(mx, metaY + 12, hw, CHIP, "HD", MUTED);

			float descY = metaY + 36;
			std::vector<std::string> descLines = WrapLines(BODY, heroGame->description, 740);
			if (!descLines.empty())
				Text(96, descY, BODY, Fit(BODY, descLines[0], 740).c_str(), TEXT);
			if (descLines.size() > 1)
				Text(96, descY + 26, BODY, Fit(BODY, descLines[1], 740).c_str(), MUTED);

			// White Play pill + Dark More info pill
			float btnY = hy + HERO_H - 72;
			bool playOn = (focus == FOCUS_HERO && heroBtn == 0);
			bool infoOn = (focus == FOCUS_HERO && heroBtn == 1);
			if (playOn)
				Shape(Box(92, btnY - 4, 172, 56, Alpha(PLAY_BG, 0.35f), 28).Soft(18));
			Shape(Box(96, btnY, 164, 48, PLAY_BG, 24).Outline(playOn ? 3.0f : 0.0f, ACCENT));
			DrawPlayTriangle(132, btnY + 24, 12.0f, PLAY_FG);
			Text(152, btnY + 12, LABEL_BOLD,
				UiText(heroRunning ? "Riprendi" : "Gioca", settings.language.c_str()), PLAY_FG);

			Shape(Box(276, btnY, 176, 48, Alpha(SURFACE2, 0.90f), 24)
				.Outline(infoOn ? 3.0f : 1.2f, infoOn ? ACCENT : LINE));
			TextMiddle(276, btnY + 24, 176, LABEL_BOLD, UiText("Altre info", settings.language.c_str()), TEXT);
		}
	}

	float y = HOME_Y - homeY.value;
	for (int row = 0; row < HOME_ROWS; row++) {
		const char* title = nullptr;
		bool isLibrary = false;
		int n = HomeRow(row, games, &title, &isLibrary);
		if (!n)
			break;
		int column = homeColumn[row] < n ? homeColumn[row] : n - 1;
		int first = column - 2 < 0 ? 0 : column - 2;
		homeScroll[row].To(first * (TILE_W + TILE_GAP), 14);
		float scrollX = homeScroll[row].value;
		bool isFocusedRow = (row == homeRow && focus == FOCUS_CONTENT);

		if (isFocusedRow)
			Prefetch(games[column]);

		float rowHeight = isFocusedRow ? 368.0f : 234.0f;
		float rowFade = 1.0f;
		if (y < 136.0f) {
			float topFade = (y - 56.0f) / 80.0f;
			if (topFade < 0) topFade = 0;
			if (topFade < rowFade) rowFade = topFade;
		}
		float bottomStart = 1080.0f - rowHeight;
		if (y > bottomStart) {
			float bottomFade = (bottomStart + 80.0f - y) / 80.0f;
			if (bottomFade < 0) bottomFade = 0;
			if (bottomFade < rowFade) rowFade = bottomFade;
		}
		if (rowFade > 0.0f) {
			SetOpacity(contentFade.value * rowFade);
			float endT = Text(96, y, H2, title, isFocusedRow ? TEXT : Alpha(TEXT, 0.88f));
			if (isLibrary) {
				char cnt[32];
				_snprintf(cnt, sizeof(cnt), "\xC2\xB7  %d %s", n,
					UiText("giochi", settings.language.c_str()));
				cnt[sizeof(cnt) - 1] = 0;
				Text(endT + 16, y + 6, BODY, cnt, MUTED);
			}
			for (int c = 0; c < n; c++) {
				if (isFocusedRow && c == column)
					continue;
				float tileX = GRID_X + c * (TILE_W + TILE_GAP) - scrollX;
				TileEx(*games[c], tileX, y + 52, TILE_W, TILE_H);
			}
			if (isFocusedRow) {
				float fx = GRID_X + column * (TILE_W + TILE_GAP) - scrollX - (EXP_W - TILE_W) * 0.5f;
				bool cardTrailer = trailerSet >= 0 &&
					TrailerPreviewIs(PREVIEW_HOME_CARD, *games[column]);
				DrawExpandedCard(*games[column], fx, y + 36, EXP_W, cardTrailer);
			}
			SetOpacity(contentFade.value);
		}
		y += ROW_H;
	}
	if (!shown)
		Text(96, 480, LABEL, UiText("Libreria vuota", settings.language.c_str()), MUTED);
	SetOpacity(contentFade.value);
	Rect(0, 0, 1920, 108, BG);
}

void DrawCatalog() {
	const float ROW_H = 380;
	const float EXP_W = 368;
	RefreshCatalogShelves();
	const int CAT_ROWS = (int)catalogShelves.size();
	int shown = 0, selectedAt = 0;
	std::vector<const Game*> games;
	const char* title = nullptr;
	for (int row = 0; row < CAT_ROWS; row++)
		if (CatalogRow(row, games, title)) {
			if (row == catalogRow)
				selectedAt = shown;
			shown++;
		}
	int top = selectedAt;
	if (top > shown - 2)
		top = shown - 2 < 0 ? 0 : shown - 2;
	homeY.To(top * ROW_H, 14);

	float y = 148 - homeY.value;
	for (int row = 0; row < CAT_ROWS; row++) {
		int n = CatalogRow(row, games, title);
		if (!n)
			continue;
		int column = catalogColumn[row] < n ? catalogColumn[row] : n - 1;
		int first = column - 2 < 0 ? 0 : column - 2;
		catalogScroll[row].To(first * (TILE_W + TILE_GAP), 14);
		float scrollX = catalogScroll[row].value;
		bool isFocusedRow = (row == catalogRow && focus == FOCUS_CONTENT);

		if (isFocusedRow)
			Prefetch(games[column]);

		if (y >= 126 && y + ROW_H <= 1080) {
			float endT = Text(96, y, H2, title, isFocusedRow ? TEXT : Alpha(TEXT, 0.88f));
			char cnt[32];
			_snprintf(cnt, sizeof(cnt), "\xC2\xB7  %d", n);
			cnt[sizeof(cnt) - 1] = 0;
			Text(endT + 16, y + 6, BODY, cnt, DIM);

			for (int c = 0; c < n; c++) {
				if (isFocusedRow && c == column)
					continue;
				float tileX = GRID_X + c * (TILE_W + TILE_GAP) - scrollX;
				TileEx(*games[c], tileX, y + 50, TILE_W, TILE_H);
			}
			if (isFocusedRow) {
				float fx = GRID_X + column * (TILE_W + TILE_GAP) - scrollX - (EXP_W - TILE_W) * 0.5f;
				DrawExpandedCard(*games[column], fx, y + 34, EXP_W);
			}
		}
		y += ROW_H;
	}
	if (!shown)
		Text(96, 280, LABEL, "Nessuna categoria disponibile nel catalogo.", MUTED);
	Rect(0, 0, 1920, 126, BG);
	Shape(Box(0, 126, 1920, 24, BG).Vertical(BG, Alpha(BG, 0)));
}

// ---- A game's page ----

// Fills the screen with a wide picture; a square or tall one is shown whole on the right instead of zoomed in
void HeroPicture(D3DTexture* picture) {
	D3DSURFACE_DESC desc;
	if (SUCCEEDED(picture->GetLevelDesc(0, &desc)) && desc.Width < desc.Height * 1.4f) {
		float w = 1080 * desc.Width / (float)desc.Height;
		Image(picture, 1920 - w, 0, w, 1080, 0);
	} else {
		float u0, v0, u1, v1;
		Cover(picture, 1920, 1080, u0, v0, u1, v1);
		Image(picture, 0, 0, 1920, 1080, 0, u0, v0, u1, v1);
	}
}

// "Played 2 days ago" from an ISO 8601 date, by the console's clock; empty if there's no date
std::string PlayedAgo(const std::string& iso) {
	int year, month, day;
	if (iso.size() < 10 || sscanf(iso.c_str(), "%d-%d-%d", &year, &month, &day) != 3)
		return std::string();
	SYSTEMTIME now;
	GetSystemTime(&now);
	// Days from a fixed point, months as 30.6 days: close enough for days, weeks or months
	long then = year * 365L + (month * 306 + 5) / 10 + day;
	long today = now.wYear * 365L + (now.wMonth * 306 + 5) / 10 + now.wDay;
	long days = today - then;
	if (days < 0 || now.wYear < 2024)    // the console's clock isn't set
		return "Played before";
	if (days == 0)
		return "Played today";
	if (days == 1)
		return "Played yesterday";
	char text[48];
	if (days < 14)
		_snprintf(text, sizeof(text), "Played %ld days ago", days);
	else if (days < 60)
		_snprintf(text, sizeof(text), "Played %ld weeks ago", days / 7);
	else if (days < 730)
		_snprintf(text, sizeof(text), "Played %ld months ago", days / 30);
	else
		_snprintf(text, sizeof(text), "Played %ld years ago", days / 365);
	text[sizeof(text) - 1] = 0;
	return text;
}

// The store dropdown right of PLAY (by is the button's top), and its list below while it's open
void DrawStoreChoice(const Game& game, float by) {
	const float x = 336, w = 330, h = 64;
	Rect(x, by, w, h, SURFACE2, 8);
	Shape(Box(x, by, w, h, 0, 8).Outline(2, detailOnStore && !detailListOpen ? ACCENT : LINE));
	Text(x + 24, by + 9, CAPS, "STORE", MUTED, 2);
	std::string name = Fit(LABEL_BOLD, StoreName(game.stores[detailStore].store), w - 90);
	Text(x + 24, by + 27, LABEL_BOLD, name.c_str(), TEXT);
	float cx = x + w - 36, cy = by + h / 2;
	float d = detailListOpen ? -1.0f : 1.0f;    // the chevron points up while the list is open
	Line(cx - 7, cy - 3.5f * d, cx, cy + 3.5f * d, 3.5f, TEXT, TEXT);
	Line(cx, cy + 3.5f * d, cx + 7, cy - 3.5f * d, 3.5f, TEXT, TEXT);
	if (!detailListOpen)
		return;
	const float ly = by + h + 10, rowH = 68;
	float lh = 16 + rowH * game.stores.size();
	Shape(Box(x, ly + 18, w, lh, Alpha(0xFF000000, 0.55f), 12).Soft(40));
	Rect(x, ly, w, lh, SURFACE, 12);
	Shape(Box(x, ly, w, lh, 0, 12).Outline(2, LINE));
	for (size_t s = 0; s < game.stores.size(); s++) {
		float ry = ly + 8 + s * rowH;
		bool focused = s == detailListRow, current = s == detailStore;
		if (focused) {
			Rect(x + 8, ry, w - 16, rowH, ACCENT_BG, 8);
			Shape(Box(x + 8, ry, w - 16, rowH, 0, 8).Outline(2, ACCENT));
		}
		std::string label = Fit(LABEL_BOLD, StoreName(game.stores[s].store), w - 110);
		Text(x + 28, ry + 10, LABEL_BOLD, label.c_str(), focused || current ? TEXT : MUTED);
		std::string played = PlayedAgo(game.stores[s].lastPlayed);
		const char* note = !game.stores[s].owned ? "Not in your library" : played.empty() ? "In your library" :
			played.c_str();
		Text(x + 28, ry + 41, SMALL, note, focused ? ACCENT : MUTED);
		if (current) {
			float kx = x + w - 52, ky = ry + rowH / 2;
			Line(kx, ky, kx + 6, ky + 6, 3.5f, ACCENT, ACCENT);
			Line(kx + 6, ky + 6, kx + 18, ky - 7, 3.5f, ACCENT, ACCENT);
		}
	}
}

bool HasIdIn(const std::vector<std::string>& ids, const std::string& id) {
	return std::find(ids.begin(), ids.end(), id) != ids.end();
}

void LoadMyLibrary() {
	if (myListLoaded)
		return;
	myListLoaded = true;
	std::string text;
	if (!ReadFileString("game:\\my_library.txt", text))
		return;
	size_t at = 0;
	while (at < text.size()) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		std::string id = text.substr(at, end - at);
		while (!id.empty() && (id[id.size() - 1] == '\r' || id[id.size() - 1] == ' '))
			id.erase(id.size() - 1);
		if (!id.empty() && !HasIdIn(myListIds, id))
			myListIds.push_back(id);
		at = end + 1;
	}
}

void SaveMyLibrary() {
	std::string text;
	for (size_t i = 0; i < myListIds.size(); i++)
		text += myListIds[i] + "\r\n";
	if (!WriteFileString("game:\\my_library.txt", text))
		Log("My Library: saving failed");
}

void ToggleIdIn(std::vector<std::string>& ids, const std::string& id) {
	std::vector<std::string>::iterator it = std::find(ids.begin(), ids.end(), id);
	if (it != ids.end())
		ids.erase(it);
	else
		ids.push_back(id);
	if (&ids == &myListIds)
		SaveMyLibrary();
}

int CollectSimilarGames(const Game& target, const Game** out, int maxOut) {
	if (!lists[0])
		return 0;
	int n = 0;
	// First pass: games sharing a genre
	for (size_t g = 0; g < lists[0]->size() && n < maxOut; g++) {
		const Game& cand = (*lists[0])[g];
		if (cand.appId == target.appId)
			continue;
		bool share = false;
		size_t at = 0;
		while (at < target.genres.size() && !share) {
			size_t end = target.genres.find(' ', at);
			if (end == std::string::npos) end = target.genres.size();
			std::string tok = target.genres.substr(at, end - at);
			if (tok.size() >= 3 && tok != "RTXENABLED" && tok != "FREETOPLAY" &&
				(" " + cand.genres).find(" " + tok + " ") != std::string::npos)
				share = true;
			at = end + 1;
		}
		if (share)
			out[n++] = &cand;
	}
	// Second pass: fill remaining slots with other library titles
	for (size_t g = 0; g < lists[0]->size() && n < maxOut; g++) {
		const Game& cand = (*lists[0])[g];
		if (cand.appId == target.appId)
			continue;
		bool already = false;
		for (int i = 0; i < n; i++)
			if (out[i]->appId == cand.appId) { already = true; break; }
		if (!already)
			out[n++] = &cand;
	}
	return n;
}

// Game Page matching docs/images/game-page-new.png
void DrawDetail() {
	const Game& game = detailGame;
	detailFade.To(1, 10);
	float fade = detailFade.value;
	Rect(0, 0, 1920, 1080, BG);
	SetOpacity(fade);

	D3DTexture* sharp = ImagesGet(CatalogImageUrl(game.hero, SHARP_PICTURE), SHARP_URGENCY);
	sharpFade.To(sharp ? 1.0f : 0.0f, 8);
	Shape(Box(1000, -240, 1050, 1050, Alpha(BRAND_GREEN, 0.09f), 525).Soft(420));
	bool detailTrailer = trailerSet >= 0 && TrailerPreviewIs(PREVIEW_DETAIL, game);
	if (detailTrailer) {
		DrawYuvRect(0, 0, 1920, 1080, trailerTextures[trailerSet], trailerFullRange, trailerBt601);
	} else if (sharp) {
		SetOpacity(fade * sharpFade.value);
		HeroPicture(sharp);
		SetOpacity(fade);
	}
	// Left & bottom smooth fades into obsidian BG
	Shape(Box(0, 0, 1440, 1080, 0).Horizontal(Alpha(BG, 0.98f), 0x000E1014));
	Shape(Box(0, 520, 1920, 560, 0).Vertical(0x000E1014, BG));
	Shape(Box(0, 0, 1920, 118, 0).Vertical(Alpha(BG, 0.85f), 0x000E1014));

	// Top header: Logo + <- Indietro a Libreria | <Title> + Clock + Profile avatar
	Logo(96, 30, false);
	float navX = 96 + LogoWidth(false) + 34;
	std::string crumb = std::string("\xE2\x86\x90  ") + UiText("Indietro a Libreria", settings.language.c_str());
	navX = Text(navX, 42, BODY, crumb.c_str(), MUTED) + 16;
	navX = Text(navX, 42, BODY, "|", DIM) + 16;
	Text(navX, 42, LABEL_BOLD, Fit(LABEL_BOLD, game.title, 620).c_str(), TEXT);

	SYSTEMTIME st;
	GetLocalTime(&st);
	char timeBuf[16];
	_snprintf(timeBuf, sizeof(timeBuf), "%02u:%02u", (unsigned)st.wHour, (unsigned)st.wMinute);
	timeBuf[sizeof(timeBuf) - 1] = 0;
	ProfileChoice prof = ActiveProfileSnapshot();
	std::string pname = Fit(SMALL, prof.name.empty() ? std::string("XLuna") : prof.name, 130);
	float pWidth = 46 + 10 + TextWidth(SMALL, pname.c_str()) + 16;
	float px = 1824 - pWidth;
	Shape(Box(px, 28, pWidth, 48, Alpha(SURFACE, 0.90f), 24).Outline(1.2f, LINE));
	DrawProfileAvatar(px + 5, 33, 38, prof, false);
	Text(px + 52, 42, SMALL, pname.c_str(), TEXT);
	TextRight(px - 22, 42, LABEL_BOLD, timeBuf, MUTED);

	bool resumes = !runningAppId.empty() && game.appId == runningAppId;
	float y = 138 + (1 - fade) * 28;
	const char* eyebrow = resumes ? "IN ESECUZIONE IN CLOUD"
		: game.metacritic >= 85 ? "ACCLAMATO DALLA CRITICA"
		: "DISPONIBILE SU XLUNA";
	Text(96, y, CAPS, UiText(eyebrow, settings.language.c_str()), WARN, 2.5f);

	Font big = TextWidth(HERO, game.title.c_str()) <= 1060 ? HERO : H1;
	float titleY = y + 28;
	Text(96, titleY, big, Fit(big, game.title, 1060).c_str(), TEXT);

	// Green compatibility/Metacritic + Year + PEGI + HD + genres + developer
	float metaY = titleY + FontSize(big) * 1.2f + 10;
	float mx = 96;
	if (game.metacritic >= 0) {
		char cb[32];
		_snprintf(cb, sizeof(cb), "%d%% %s", game.metacritic,
			UiText("Compatibilita", settings.language.c_str()));
		cb[sizeof(cb) - 1] = 0;
		mx = Text(mx, metaY, LABEL_BOLD, cb, ACCENT) + 14;
	} else {
		mx = Text(mx, metaY, LABEL_BOLD, UiText("Pronto per il gioco", settings.language.c_str()), ACCENT) + 14;
	}
	if (game.releaseYear > 0) {
		char yb[16];
		_snprintf(yb, sizeof(yb), "\xC2\xB7  %d", game.releaseYear);
		yb[sizeof(yb) - 1] = 0;
		mx = Text(mx, metaY + 2, BODY, yb, MUTED) + 14;
	}
	if (!game.ageRating.empty()) {
		float aw = TextWidth(CHIP, game.ageRating.c_str()) + 16;
		Shape(Box(mx, metaY + 2, aw, 24, SURFACE2, 4).Outline(1.0f, LINE));
		TextMiddle(mx, metaY + 14, aw, CHIP, game.ageRating.c_str(), MUTED);
		mx += aw + 10;
	}
	float hw = TextWidth(CHIP, "HD") + 16;
	Shape(Box(mx, metaY + 2, hw, 24, SURFACE2, 4).Outline(1.0f, LINE));
	TextMiddle(mx, metaY + 14, hw, CHIP, "HD", MUTED);

	float subMetaY = metaY + 34;
	std::string gClean = FormatGenresClean(game.genres, 4);
	std::string credit = !game.developer.empty() ? game.developer : game.publisher;
	std::string line2 = gClean;
	if (!credit.empty()) {
		if (!line2.empty()) line2 += "  |  ";
		line2 += std::string(UiText("Sviluppatore", settings.language.c_str())) + ": " + credit;
	}
	if (!line2.empty())
		Text(96, subMetaY, BODY, Fit(BODY, line2, 1060).c_str(), MUTED);

	// Action buttons: GIOCA / RIPRENDI, + La mia lista, Valuta
	float by = subMetaY + 42;
	bool inFocus = (focus == FOCUS_DETAIL);
	bool onPlay = inFocus && detailBtn == 0;
	bool onList = inFocus && detailBtn == 1;
	bool onRate = inFocus && detailBtn == 2;
	bool inMyList = HasIdIn(myListIds, game.appId);
	bool rated = HasIdIn(ratedIds, game.appId);

	if (onPlay)
		Shape(Box(92, by - 4, 248, 64, Alpha(PLAY_BG, 0.35f), 32).Soft(20));
	Shape(Box(96, by, 240, 56, PLAY_BG, 28).Outline(onPlay ? 3.0f : 0.0f, ACCENT));
	DrawPlayTriangle(136, by + 28, 13.0f, PLAY_FG);
	Text(158, by + 15, LABEL_BOLD, UiText(resumes ? "RIPRENDI" : "GIOCA / PLAY", settings.language.c_str()), PLAY_FG);

	float lx = 354;
	Shape(Box(lx, by, 210, 56, inMyList ? ACCENT_BG : Alpha(SURFACE2, 0.90f), 28)
		.Outline(onList ? 3.0f : 1.2f, onList ? ACCENT : inMyList ? Alpha(ACCENT, 0.7f) : LINE));
	TextMiddle(lx, by + 28, 210, LABEL_BOLD,
		UiText(inMyList ? "In lista" : "+ La mia lista", settings.language.c_str()), inMyList ? ACCENT : TEXT);

	float rx = lx + 226;
	Shape(Box(rx, by, 148, 56, rated ? ACCENT_BG : Alpha(SURFACE2, 0.90f), 28)
		.Outline(onRate ? 3.0f : 1.2f, onRate ? ACCENT : rated ? Alpha(ACCENT, 0.7f) : LINE));
	TextMiddle(rx, by + 28, 148, LABEL_BOLD,
		UiText(rated ? "Piaciuto" : "Valuta", settings.language.c_str()), rated ? ACCENT : TEXT);

	// Description (up to 3 crisp lines)
	float descY = by + 76;
	std::string descText = game.description.empty() ? UiText("Nessuna descrizione disponibile per questo titolo.",
		settings.language.c_str()) : game.description;
	std::vector<std::string> lines = WrapLines(BODY, descText, 920);
	size_t maxDesc = lines.size() < 3 ? lines.size() : 3;
	for (size_t i = 0; i < maxDesc; i++) {
		std::string l = lines[i];
		if (i == maxDesc - 1 && lines.size() > maxDesc)
			l = Fit(BODY, l + " \xE2\x80\xA6", 920);
		Text(96, descY + i * 28.0f, BODY, l.c_str(), MUTED);
	}

	// Compact 4-column info strip
	float statsY = descY + 98;
	std::string playedStr = PlayedAgo(game.lastPlayed);
	if (playedStr.empty()) playedStr = UiText(resumes ? "In esecuzione" : "Mai avviato", settings.language.c_str());
	char scoreStr[24];
	if (game.metacritic >= 0) {
		_snprintf(scoreStr, sizeof(scoreStr), "%d / 100", game.metacritic);
		scoreStr[sizeof(scoreStr) - 1] = 0;
	} else {
		strcpy(scoreStr, "--");
	}
	std::string devStr = game.developer.empty() ? "--" : game.developer;
	std::string pubStr = game.publisher.empty() ? "--" : game.publisher;

	const char* statLabels[4] = { UiText("Ultimo avvio", settings.language.c_str()), "Metacritic",
		UiText("Sviluppatore", settings.language.c_str()), UiText("Editore", settings.language.c_str()) };
	std::string statVals[4] = { playedStr, scoreStr, devStr, pubStr };
	float colX = 96;
	for (int c = 0; c < 4; c++) {
		if (c > 0)
			Rect(colX - 20, statsY + 4, 1.5f, 44, Alpha(LINE, 0.85f));
		Text(colX, statsY, SMALL, statLabels[c], DIM);
		Text(colX, statsY + 24, LABEL_BOLD, Fit(LABEL_BOLD, statVals[c], 200).c_str(), TEXT);
		colX += 230;
	}

	// Lower tabs: Panoramica | Screenshot & Video | Titoli Simili
	float tabBarY = statsY + 72;
	const char* dTabs[3] = { UiText("Panoramica", settings.language.c_str()),
		UiText("Screenshot & Video", settings.language.c_str()), UiText("Titoli Simili", settings.language.c_str()) };
	float tx = 96;
	for (int t = 0; t < 3; t++) {
		bool on = (t == detailTab);
		float tw = TextWidth(on ? LABEL_BOLD : LABEL, dTabs[t]);
		Text(tx, tabBarY, on ? LABEL_BOLD : LABEL, dTabs[t], on ? TEXT : MUTED);
		if (on)
			Rect(tx, tabBarY + 34, tw, 3, ACCENT, 1.5f);
		tx += tw + 40;
	}
	Rect(96, tabBarY + 38, 1728, 1.0f, Alpha(LINE, 0.6f));

	float contentY = tabBarY + 52;
	if (detailTab == 1) {
		// Screenshots & Trailer tab
		bool hasTrailer = !game.trailerUrl.empty() || !game.trailerHlsUrl.empty();
		if (hasTrailer) {
			bool trailerFocus = focus == FOCUS_TRAILER;
			Shape(Box(96, contentY, 560, 48, Alpha(SURFACE, 0.9f), 12)
				.Outline(trailerFocus ? 3.0f : 1.2f, trailerFocus ? ACCENT : Alpha(ACCENT, 0.6f)));
			Text(116, contentY + 13, SMALL,
				UiText(trailerFocus ? "Premi A per avviare il trailer" : "Trailer disponibile - premi giu' per selezionarlo",
					settings.language.c_str()), trailerFocus ? TEXT : ACCENT);
		}
		float sx = 96, sy = hasTrailer ? contentY + 60 : contentY;
		if (game.screenshots.empty()) {
			Text(96, sy + 12, BODY, UiText("Nessuno screenshot aggiuntivo disponibile per questo gioco.",
				settings.language.c_str()), MUTED);
		} else {
			for (size_t i = 0; i < game.screenshots.size() && i < 4; i++) {
				D3DTexture* stex = ImagesGet(game.screenshots[i], 1);
				if (stex) {
					float u0, v0, u1, v1;
					Cover(stex, 408, 186, u0, v0, u1, v1);
					Image(stex, sx, sy, 408, 186, 10, u0, v0, u1, v1);
				} else {
					Shape(Box(sx, sy, 408, 186, SURFACE2, 10).Outline(1.0f, LINE));
					TextMiddle(sx, sy + 93, 408, SMALL, "Caricamento screenshot...", DIM);
				}
				Shape(Box(sx, sy, 408, 186, 0x00000000, 10).Outline(1.2f, LINE));
				sx += 432;
			}
		}
	} else {
		// Panoramica & Titoli Simili: show similar games row cleanly at bottom
		const Game* sim[8];
		int simCount = CollectSimilarGames(game, sim, 8);
		Text(96, contentY, CAPS, "TITOLI CORRELATI / SIMILI", DIM, 2);
		if (!simCount) {
			Text(96, contentY + 34, BODY, UiText("Nessun titolo correlato trovato nella libreria.",
				settings.language.c_str()), MUTED);
		} else {
			const float sw = 276, sh = 154, sgap = 20;
			int first = detailSimilarCol - 4 < 0 ? 0 : detailSimilarCol - 4;
			float sx = 96;
			for (int i = first; i < simCount && sx + sw <= 1860; i++) {
				bool simFocus = (focus == FOCUS_DETAIL_SIMILAR && i == detailSimilarCol);
				TileEx(*sim[i], sx, contentY + 30, sw, sh);
				if (simFocus)
					Shape(Box(sx - 3, contentY + 27, sw + 6, sh + 6, 0x00000000, 12).Outline(3.5f, ACCENT));
				sx += sw + sgap;
			}
		}
	}

	if (!resumes && haveRunningGame) {
		std::string note = Fit(SMALL, "Avviando questo chiuderai " + runningGame.title + " in esecuzione.", 700);
		Text(96, 972, SMALL, note.c_str(), WARN);
	}

	SetOpacity(1);

	endFade.To(detailConfirmEnd ? 1.0f : 0.0f, 16);
	if (endFade.value > 0.01f && haveRunningGame) {
		std::string title = "Chiudere " + Fit(TITLE, runningGame.title, 440) + "?";
		std::string body = "Un gioco e gia attivo in cloud. Avviando " + Fit(LABEL, game.title, 300) +
			" la sessione precedente verra terminata.";
		Dialog(title.c_str(), body.c_str(), "Annulla", "Chiudi e avvia", detailConfirmRow, endFade.value, true);
	}
}

// ---- Settings ----

// The chosen server region, if this login's provider still lists it; empty for Auto
std::string ServerChoice() {
	EnterCriticalSection(&stateLock);
	bool listed = !settings.server.empty() && settings.serverProvider == serversOf &&
		std::find(servers.begin(), servers.end(), settings.server) != servers.end();
	LeaveCriticalSection(&stateLock);
	return listed ? settings.server : std::string();
}

struct ServerPingSnapshot {
	ServerPingState state;
	int ms;
	std::string target;
	bool hasCallback;
	std::vector<ServerRegionInfo> regions;
};

struct ServerPingRequest {
	ServerPingCallback fn;
	void* context;
	std::string region;
	unsigned int gen;
};

int CachedRegionLatencyLocked(const std::string& regionName) {
	if (regionName.empty()) {
		int best = -1;
		for (size_t i = 0; i < serverRegions.size(); i++) {
			if (serverRegions[i].latencyMs >= 0 && (best < 0 || serverRegions[i].latencyMs < best))
				best = serverRegions[i].latencyMs;
		}
		return best;
	}
	for (size_t i = 0; i < serverRegions.size(); i++) {
		if (serverRegions[i].name == regionName)
			return serverRegions[i].latencyMs;
	}
	return -1;
}

ServerPingSnapshot GetServerPingSnapshot() {
	ServerPingSnapshot snap;
	EnterCriticalSection(&stateLock);
	snap.state = serverPingState;
	snap.ms = serverPingMs;
	snap.target = serverPingTarget;
	snap.hasCallback = serverPingFn != nullptr;
	snap.regions = serverRegions;
	LeaveCriticalSection(&stateLock);
	return snap;
}

void SyncServerPingCache(const std::string& regionName) {
	EnterCriticalSection(&stateLock);
	if (serverPingState == PING_MEASURING && serverPingTarget == regionName) {
		LeaveCriticalSection(&stateLock);
		return;
	}
	if (serverPingTarget != regionName || serverPingState == PING_IDLE) {
		serverPingTarget = regionName;
		int cached = CachedRegionLatencyLocked(regionName);
		if (cached >= 0) {
			serverPingMs = cached;
			serverPingState = PING_OK;
		} else {
			serverPingMs = -1;
			serverPingState = PING_IDLE;
		}
	}
	LeaveCriticalSection(&stateLock);
}

DWORD WINAPI ServerPingThread(LPVOID param) {
	ServerPingRequest* req = (ServerPingRequest*)param;
	int ms = req->fn ? req->fn(req->context, req->region) : -1;
	EnterCriticalSection(&stateLock);
	if (!req->region.empty()) {
		for (size_t i = 0; i < serverRegions.size(); i++) {
			if (serverRegions[i].name == req->region) {
				serverRegions[i].latencyMs = ms;
				break;
			}
		}
	}
	if (req->gen == serverPingGen) {
		serverPingMs = ms;
		serverPingState = (ms >= 0) ? PING_OK : PING_FAILED;
	}
	LeaveCriticalSection(&stateLock);
	delete req;
	return 0;
}

void RequestServerPing(const std::string& regionName) {
	ServerPingRequest* req = nullptr;
	EnterCriticalSection(&stateLock);
	if (!serverPingFn) {
		serverPingGen++;
		serverPingTarget = regionName;
		int cached = CachedRegionLatencyLocked(regionName);
		if (cached >= 0) {
			serverPingMs = cached;
			serverPingState = PING_OK;
		} else {
			serverPingMs = -1;
			serverPingState = PING_IDLE;
		}
		LeaveCriticalSection(&stateLock);
		return;
	}
	serverPingGen++;
	serverPingTarget = regionName;
	serverPingState = PING_MEASURING;
	req = new ServerPingRequest();
	req->fn = serverPingFn;
	req->context = serverPingContext;
	req->region = regionName;
	req->gen = serverPingGen;
	LeaveCriticalSection(&stateLock);

	HANDLE thread = CreateThread(nullptr, 128 * 1024, ServerPingThread, req, CREATE_SUSPENDED, nullptr);
	if (thread) {
		XSetThreadProcessor(thread, 2);
		ResumeThread(thread);
		CloseHandle(thread);
	} else {
		EnterCriticalSection(&stateLock);
		if (req->gen == serverPingGen) {
			serverPingMs = -1;
			serverPingState = PING_FAILED;
		}
		LeaveCriticalSection(&stateLock);
		delete req;
	}
}

void MaybeTriggerInitialServerPing() {
	std::string choice = ServerChoice();
	bool trigger = false;
	EnterCriticalSection(&stateLock);
	if (serverPingFn && (serverPingState == PING_IDLE || serverPingTarget != choice))
		trigger = true;
	LeaveCriticalSection(&stateLock);
	if (trigger)
		RequestServerPing(choice);
}

DWORD PingColor(int ms) {
	if (ms < 0) return DANGER;
	if (ms < 40) return PING_GOOD;
	if (ms <= 85) return WARN;
	return DANGER;
}

DWORD PingBgColor(int ms) {
	if (ms < 0) return DANGER_BG;
	if (ms < 40) return PING_GOOD_BG;
	if (ms <= 85) return PING_WARN_BG;
	return DANGER_BG;
}

const char* PingQualityLabel(ServerPingState state, int ms) {
	if (state == PING_MEASURING) return "Measuring...";
	if (state == PING_FAILED) return "Unreachable";
	if (state == PING_IDLE || ms < 0) return "Not tested";
	if (ms < 40) return "Excellent";
	if (ms <= 85) return "Good";
	return "High latency";
}

float PingBarFraction(int ms) {
	if (ms < 0) return 0.0f;
	float f = ms / 150.0f;
	if (f < 0.06f) f = 0.06f;
	if (f > 1.0f) f = 1.0f;
	return f;
}

std::string FormatPingValue(const ServerPingSnapshot& snap) {
	if (snap.state == PING_MEASURING) return "Pinging...";
	if (snap.state == PING_FAILED) return "Unreachable";
	if (snap.state == PING_OK && snap.ms >= 0) {
		char buf[32];
		_snprintf(buf, sizeof(buf), "%d ms", snap.ms);
		buf[sizeof(buf) - 1] = 0;
		return buf;
	}
	return "-- ms";
}

bool CompareRegionLatency(const ServerRegionInfo& a, const ServerRegionInfo& b) {
	bool aOk = a.latencyMs >= 0;
	bool bOk = b.latencyMs >= 0;
	if (aOk != bOk) return aOk;
	if (aOk && a.latencyMs != b.latencyMs) return a.latencyMs < b.latencyMs;
	return a.name < b.name;
}

void DrawModeBadge(float x, float y, bool isAuto) {
	const char* label = isAuto ? "AUTO" : "MANUAL";
	DWORD color = isAuto ? AUTO_BADGE : PING_ACTIVE;
	DWORD bg = isAuto ? AUTO_BADGE_BG : PING_ACTIVE_BG;
	float bw = TextWidth(CHIP, label, 1.0f) + 22.0f;
	Rect(x, y, bw, 26, bg, 13);
	Shape(Box(x, y, bw, 26, 0x00000000, 13).Outline(1.5f, Alpha(color, 0.75f)));
	TextMiddle(x, y + 13, bw, CHIP, label, color, 1.0f);
}

void DrawLatencyBar(float x, float y, float w, float h, ServerPingState state, int ms, DWORD trackColor) {
	float r = h * 0.5f;
	Rect(x, y, w, h, trackColor, r);
	Shape(Box(x, y, w, h, 0x00000000, r).Outline(1.0f, LINE));
	if (state == PING_MEASURING) {
		float segW = w * 0.34f;
		float phase = (Ms() % 1400) / 1400.0f;
		float t = 0.5f + 0.5f * sinf(phase * 6.2831853f);
		Rect(x + t * (w - segW), y, segW, h, Alpha(PING_ACTIVE, 0.85f), r);
	} else if (state == PING_OK && ms >= 0) {
		float fillW = w * PingBarFraction(ms);
		Rect(x, y, fillW, h, PingColor(ms), r);
	} else if (state == PING_FAILED) {
		Rect(x, y, w, h, Alpha(DANGER, 0.22f), r);
	}
}

const char* RowName(SettingsRowId row) {
	static const char* const names[] = { "Resolution", "Frame rate", "Max bitrate", "Deblocking", "Decoder threads",
		"Record next game", "Decoder benchmark", "Screenshot button", "Sign out", "Update XLuna", "Check for updates", "Detailed logging",
		"API proxy", "Sync library", "Server", "Ping", "Language", "Anteprime trailer automatiche" };
	// One name per SettingsRowId, in its order
	static_assert(sizeof(names) / sizeof(names[0]) == ROW_TRAILER_PREVIEWS + 1, "a settings row has no name");
	return names[row];
}

std::string RowValue(SettingsRowId row) {
	char text[48] = "";
	switch (row) {
	case ROW_RESOLUTION:
		return settings.resolution == RES_1080 ? "1920 \xC3\x97 1080" : settings.resolution == RES_720 ? "1280 \xC3\x97 720"
			: "960 \xC3\x97 544";
	case ROW_FPS: _snprintf(text, sizeof(text), "%d fps", settings.fps); break;
	case ROW_BITRATE: _snprintf(text, sizeof(text), "%d Mbps", settings.maxKbps / 1000); break;
	case ROW_THREADS: _snprintf(text, sizeof(text), "%d", settings.decodeThreads); break;
	case ROW_DEBLOCKING:
		return settings.deblocking == DEBLOCK_AUTO ? "Auto" : settings.deblocking == DEBLOCK_ON ? "On" : "Off";
	case ROW_RECORD: return settings.record ? "On" : "Off";
	case ROW_SCREENSHOTS: return settings.screenshots ? "On" : "Off";
	case ROW_BENCHMARK: return "Run";
	case ROW_SIGN_OUT: return "Sign out";
	case ROW_UPDATE_CHECK: return settings.checkUpdates ? "On" : "Off";
	case ROW_LOGGING: return settings.detailedLog ? "On" : "Off";
	case ROW_PROXY: return settings.useProxy ? "On" : "Off";
	case ROW_TRAILER_PREVIEWS: return settings.trailerPreviews ? "On" : "Off";
	case ROW_SYNC: return "Sync";
	case ROW_SERVER: return ServerChoice().empty() ? "Auto" : ServerChoice();
	case ROW_PING: return FormatPingValue(GetServerPingSnapshot());
	case ROW_LANGUAGE:
		return settings.language == "pt" ? UiText("Portuguese", settings.language.c_str())
			: settings.language == "es" ? UiText("Spanish", settings.language.c_str())
			: settings.language == "pl" ? UiText("Polish", settings.language.c_str())
			: settings.language == "it" ? UiText("Italian", settings.language.c_str())
			: settings.language == "de" ? UiText("German", settings.language.c_str())
			: UiText("English", settings.language.c_str());
	case ROW_UPDATE: {
		if (!settings.checkUpdates)
			return "Checks are off";
		std::string version = UpdateAvailable();
		if (!version.empty())
			return "v" + version + " available";
		UpdateState state = UpdateGetState();
		return state == UPDATE_CURRENT ? "Up to date" : state == UPDATE_FAILED ? "Couldn't check" : "Checking";
	}
	}
	text[sizeof(text) - 1] = 0;
	return text;
}

const char* RowNote(SettingsRowId row) {
	static const char* const threadNotes[6] = {
		"One thread decodes each picture: too slow for most games.",
		"Two threads share each picture, on the third core.",
		"Three threads share each picture, on the third core and half the second.",
		"Four threads share each picture, on the second and third cores. The first is left to drawing "
			"and sound.",
		"A fifth thread shares the first core with sound. Usually no faster than 4.",
		"All six hardware threads. Usually slower than 4: the first core also draws the screen.",
	};
	switch (row) {
	case ROW_RESOLUTION:
		return settings.resolution == RES_1080 ? "2.25 times the pixels of 1280 \xC3\x97 720. The console "
				"can't decode it in time yet: expect stutter and input lag."
			: settings.resolution == RES_720 ? "Sharper picture, but the console takes longer to decode each frame. Busy "
				"scenes can stutter."
			: "Smoother: 43% fewer pixels for the console to decode, scaled up by the GPU.";
	case ROW_FPS:
		return settings.fps == 60 ? "The console can't decode 60 frames a second fast enough yet."
			: "Steady on Xbox 360: the console decodes 30 frames a second in time.";
	case ROW_BITRATE:
		return "Higher looks sharper. Lower helps on Wi-Fi or a busy connection: a blurrier picture, but smoother.";
	case ROW_SERVER: {
		EnterCriticalSection(&stateLock);
		bool none = servers.empty();
		LeaveCriticalSection(&stateLock);
		if (!ServerChoice().empty())
			return "Pinned to this region for future sessions and pinged live. Choose Auto to reset.";
		if (none)
			return "Auto leaves Luna's default region active. No additional regions were listed.";
		return "Auto leaves Luna's default region active. Pick a region to pin sessions and ping it live.";
	}
	case ROW_PING:
		if (!ServerChoice().empty())
			return "Measures live round-trip time to the selected region so you can compare before playing.";
		return "Measures live round-trip time to the fastest region. Auto leaves Luna's default active.";
	case ROW_DEBLOCKING:
		return settings.deblocking == DEBLOCK_AUTO ? "Smooths the edges between blocks, and skips it while "
				"the console falls behind, so busy scenes stutter less."
			: settings.deblocking == DEBLOCK_ON ? "Always smooths the edges between blocks. Busy scenes can stutter."
			: "Fastest decoding, but a blockier picture.";
	case ROW_THREADS: return threadNotes[settings.decodeThreads - 1];
	case ROW_RECORD: return "In a game, click both sticks to save 20 seconds of video for the decoder benchmark. Turns off once saved.";
	case ROW_SCREENSHOTS: return "Clicking both sticks saves a screenshot in the screenshots folder. Saving one stalls the "
		"picture for a few seconds.";
	case ROW_BENCHMARK: return "Times the decoder on the recorded clip. Takes about a minute.";
	case ROW_SIGN_OUT: return "Forget this console's Amazon Luna login. You'll sign in again with a code.";
	case ROW_LANGUAGE: return "Choose the language used by XLuna menus. The setting is saved on this console.";
	case ROW_TRAILER_PREVIEWS:
		return "Automatically play short trailer previews on Home and game pages. Manual trailer playback stays available.";
	case ROW_UPDATE_CHECK:
		return "Looks for a new version on GitHub when XLuna starts. Nothing installs unless you choose Update.";
	case ROW_LOGGING:
		return "Adds network and video details to XLuna.log while you play. Turn it on when asked for help, play "
			"until the problem happens, then send XLuna.log and XLuna.previous.log.";
	case ROW_PROXY: {
		// The address without a login in it, which may be someone's password
		static std::string note;
		Proxy proxy;
		std::string error;
		if (settings.proxy.empty())
			return "For countries Amazon Luna doesn't serve: game lists and starting games go through a proxy in a "
				"country it does. Add a line proxy=host:port to settings.txt in the XLuna folder, then turn this on.";
		if (!ProxyParse(settings.proxy, proxy, error))
			note = "proxy= in settings.txt can't be used: " + error + ".";
		else if (!settings.useProxy)
			note = "Off: Amazon Luna is reached directly. Turn on to go through " + proxy.host + " for game lists and "
				"starting games.";
		else
			note = "Game lists and starting games go through " + std::string(proxy.type == PROXY_SOCKS5 ? "the SOCKS5 "
				"proxy " : "the proxy ") + proxy.host + ". Sign-in and the stream itself connect directly.";
		return note.c_str();
	}
	case ROW_SYNC: {
		static std::string note;
		EnterCriticalSection(&stateLock);
		note = syncNote;
		LeaveCriticalSection(&stateLock);
		if (note.empty())
			return "Games you bought on Steam, Xbox, Ubisoft or another store you linked to Amazon Luna missing? Press A "
				"to have Amazon Luna read those stores again. Link stores at play.amazonluna.com, Settings, Connections.";
		return note.c_str();
	}
	case ROW_UPDATE:
		if (!settings.checkUpdates)
			return "Turn on Check for updates to look for new versions.";
		if (UpdateInstallable())
			return "Press A to download the new version from GitHub and restart. Your login and settings stay, and "
				"this version is kept beside the executable as an .old backup.";
		if (!UpdateAvailable().empty())
			return "This release can't be installed from here: scan the code on the left to download it.";
		if (UpdateGetState() == UPDATE_FAILED)
			return "GitHub didn't answer. XLuna checks again the next time it starts.";
		return "You have the latest version, v" XLUNA_VERSION ".";
	}
	return "";
}

const char* RowTip(SettingsRowId row) {
	if (row == ROW_RESOLUTION)
		return "Tip: 960 \xC3\x97 544 plays smoothest on Xbox 360";
	if (row == ROW_THREADS)
		return "Tip: 4 threads decode fastest";
	if (row == ROW_SERVER || row == ROW_PING)
		return "Press A to re-ping now";
	return nullptr;
}

const char* CategoryNote(int category) {
	static const char* const notes[SETTINGS_CATEGORIES] = {
		"Picture size, frame rate, bandwidth and the region used for new sessions.",
		"How the Xbox 360 decodes video: choose between speed and picture quality.",
		"Your profile language, linked-store library sync and sign-in.",
		"Update checks, diagnostic logging and the API proxy.",
	};
	return notes[category];
}

int CategoryRowCount(int category) {
	int count = 0;
	for (int i = 0; i < SETTINGS_ROWS; i++)
		if (CategoryOf(SETTINGS_ROW_IDS[i]) == category)
			count++;
	return count;
}

void DrawSettingsTip(float px, float pw, float y, const char* text, DWORD color = ACCENT, DWORD bg = ACCENT_BG) {
	float tw = pw - 72.0f;
	Shape(Box(px + 36, y, tw, 52, bg, 10).Outline(1.2f, Alpha(color, 0.45f)));
	Rect(px + 44, y + 14, 3.5f, 24, color, 2);
	Text(px + 60, y + 14, BODY, Fit(BODY, text, tw - 36).c_str(), color);
}

void SettingsRow(SettingsRowId row, float y, bool on) {
	const float x = 96, w = 1168, h = 68;
	bool isDanger = (row == ROW_SIGN_OUT);
	DWORD accentColor = isDanger ? DANGER : ACCENT;
	if (on) {
		Shape(Box(x, y + 6, w, h, Alpha(isDanger ? DANGER : 0xFF000000, isDanger ? 0.20f : 0.48f), 12).Soft(20));
		Shape(Box(x, y, w, h, 0, 12)
			.Horizontal(isDanger ? Alpha(DANGER_BG, 0.96f) : 0xFF1F2820, isDanger ? 0xFF261220 : SURFACE2)
			.Outline(2.0f, accentColor));
		Shape(Box(x + 8, y + 18, 4, h - 36, 0, 2).Vertical(accentColor, isDanger ? Alpha(DANGER, 0.55f) : TEAL));
	} else {
		Shape(Box(x, y, w, h, 0, 12).Vertical(0xFF1C2029, SURFACE).Outline(1.2f, Alpha(LINE, 0.82f)));
	}

	Text(x + (on ? 28.0f : 24.0f), y + 20, on ? LABEL_BOLD : LABEL,
		UiText(RowName(row), settings.language.c_str()), isDanger ? DANGER : (on ? TEXT : Alpha(TEXT, 0.92f)));
	std::string value = RowValue(row);

	if (row == ROW_RECORD || row == ROW_SCREENSHOTS || row == ROW_UPDATE_CHECK || row == ROW_LOGGING ||
		row == ROW_PROXY || row == ROW_TRAILER_PREVIEWS) {
		Toggle(x + w - 84, y + 19, row == ROW_RECORD ? settings.record : row == ROW_SCREENSHOTS ? settings.screenshots :
			row == ROW_LOGGING ? settings.detailedLog : row == ROW_PROXY ? settings.useProxy :
			row == ROW_TRAILER_PREVIEWS ? settings.trailerPreviews : settings.checkUpdates);
	} else if (row == ROW_UPDATE) {
		bool ready = settings.checkUpdates && UpdateInstallable();
		float pw = TextWidth(ready ? LABEL_BOLD : BODY, value.c_str()) + 34.0f;
		if (pw < 130.0f) pw = 130.0f;
		float px = x + w - 20 - pw;
		Shape(Box(px, y + 15, pw, 38, ready ? ACCENT_BG : Alpha(SURFACE2, 0.7f), 10)
			.Outline(ready ? 1.8f : 1.0f, ready ? ACCENT : Alpha(LINE, 0.75f)));
		TextMiddle(px, y + 34, pw, ready ? LABEL_BOLD : BODY, value.c_str(), ready ? ACCENT : MUTED);
	} else if (row == ROW_BENCHMARK || row == ROW_SYNC) {
		const char* btn = row == ROW_SYNC ? "Sync" : "Run";
		Shape(Box(x + w - 128, y + 15, 108, 38, on ? ACCENT_BG : Alpha(SURFACE2, 0.75f), 10)
			.Outline(on ? 2.0f : 1.5f, on ? ACCENT : Alpha(ACCENT, 0.65f)));
		TextMiddle(x + w - 128, y + 34, 108, LABEL_BOLD, btn, on ? TEXT : ACCENT);
	} else if (row == ROW_SIGN_OUT) {
		Shape(Box(x + w - 144, y + 15, 124, 38, on ? Alpha(DANGER, 0.24f) : DANGER_BG, 10)
			.Outline(on ? 2.0f : 1.2f, on ? DANGER : Alpha(DANGER, 0.55f)));
		TextMiddle(x + w - 144, y + 34, 124, LABEL_BOLD, on ? "Press A" : "Sign out", DANGER);
	} else if (row == ROW_SERVER) {
		std::string choice = ServerChoice();
		bool isAuto = choice.empty();
		float labelEnd = x + (on ? 28.0f : 24.0f) + TextWidth(on ? LABEL_BOLD : LABEL, RowName(row));
		DrawModeBadge(labelEnd + 14, y + 21, isAuto);
		std::string display = Fit(LABEL_BOLD, isAuto ? std::string("Auto") : choice, 260);
		float pw = TextWidth(LABEL_BOLD, display.c_str()) + 76.0f;
		if (pw < 176.0f) pw = 176.0f;
		float px = x + w - 20 - pw;
		Shape(Box(px, y + 14, pw, 40, on ? Alpha(ACCENT, 0.16f) : SURFACE2, 10)
			.Outline(on ? 2.0f : 1.2f, on ? ACCENT : LINE));
		TextMiddle(px + 6, y + 34, 22, LABEL_BOLD, "\xE2\x80\xB9", on ? ACCENT : DIM);
		TextMiddle(px + pw - 28, y + 34, 22, LABEL_BOLD, "\xE2\x80\xBA", on ? ACCENT : DIM);
		TextMiddle(px + 28, y + 34, pw - 56, LABEL_BOLD, display.c_str(), on ? TEXT : MUTED);
	} else if (row == ROW_PING) {
		ServerPingSnapshot snap = GetServerPingSnapshot();
		std::string readout = FormatPingValue(snap);
		DWORD statusColor = snap.state == PING_MEASURING ? PING_ACTIVE
			: snap.state == PING_OK ? PingColor(snap.ms)
			: snap.state == PING_FAILED ? DANGER
			: DIM;
		float barW = 220.0f, barH = 10.0f;
		float barX = x + w - 184.0f - barW;
		float barY = y + 29.0f;
		float dotCx = barX - 24.0f;
		float dotCy = y + 34.0f;
		if (snap.state == PING_MEASURING) {
			float pulse = 0.5f + 0.5f * sinf((Ms() % 1000) / 1000.0f * 6.2831853f);
			Circle(dotCx, dotCy, 6.0f + 4.5f * pulse, Alpha(PING_ACTIVE, 0.12f + 0.30f * (1.0f - pulse)));
			Circle(dotCx, dotCy, 5.5f, PING_ACTIVE);
		} else if (snap.state == PING_OK) {
			Circle(dotCx, dotCy, 9.0f, Alpha(statusColor, 0.20f));
			Circle(dotCx, dotCy, 5.5f, statusColor);
		} else {
			Circle(dotCx, dotCy, 5.5f, statusColor);
		}
		DrawLatencyBar(barX, barY, barW, barH, snap.state, snap.ms, SURFACE2);
		TextRight(x + w - 24, y + 20, LABEL_BOLD, readout.c_str(), statusColor);
	} else {
		float pw = TextWidth(LABEL_BOLD, value.c_str()) + (on ? 72.0f : 36.0f);
		if (pw < 138.0f) pw = 138.0f;
		float px = x + w - 20 - pw;
		Shape(Box(px, y + 14, pw, 40, on ? Alpha(ACCENT, 0.16f) : Alpha(SURFACE2, 0.85f), 10)
			.Outline(on ? 2.0f : 1.2f, on ? ACCENT : Alpha(LINE, 0.85f)));
		if (on) {
			TextMiddle(px + 6, y + 34, 22, LABEL_BOLD, "\xE2\x80\xB9", ACCENT);
			TextMiddle(px + pw - 28, y + 34, 22, LABEL_BOLD, "\xE2\x80\xBA", ACCENT);
			TextMiddle(px + 28, y + 34, pw - 56, LABEL_BOLD, value.c_str(), TEXT);
		} else {
			TextMiddle(px, y + 34, pw, LABEL_BOLD, value.c_str(), MUTED);
		}
	}
}

void VersionInfo();

void DrawSettings() {
	bool inRows = focus == FOCUS_ROWS;
	bool categoriesFocused = focus == FOCUS_CATEGORIES;

	Text(96, 132, H1, UiText("Settings", settings.language.c_str()), TEXT);
	Text(98, 204, LABEL, UiText("Choose a category to change its settings", settings.language.c_str()), MUTED);

	const float navX = 96, navY = 232, navW = 1728, navH = 42;
	Shape(Box(navX, navY, navW, navH, 0, 13).Vertical(SURFACE2, SURFACE).Outline(1.2f, LINE));
	float catW = (navW - 16.0f) / SETTINGS_CATEGORIES;
	for (int i = 0; i < SETTINGS_CATEGORIES; i++) {
		float cx = navX + 4 + i * catW, cw = catW - 4;
		bool on = i == settingsCategory;
		bool selectedTab = on && categoriesFocused;
		if (selectedTab)
			Shape(Box(cx, navY + 3, cw, navH - 6, 0, 10).Horizontal(ACCENT, ACCENT));
		else if (on)
			Shape(Box(cx, navY + 3, cw, navH - 6, 0, 10).Horizontal(Alpha(ACCENT, 0.23f), Alpha(ACCENT, 0.12f))
				.Outline(1.0f, Alpha(ACCENT, 0.6f)));
		else
			Shape(Box(cx, navY + 3, cw, navH - 6, 0, 10).Vertical(SURFACE2, Alpha(SURFACE, 0.7f)));
		Text(cx + 18, navY + 12, selectedTab ? LABEL_BOLD : LABEL,
			UiText(CATEGORIES[i], settings.language.c_str()), on ? TEXT : MUTED);
		char count[16];
		_snprintf(count, sizeof(count), "%d", CategoryRowCount(i));
		count[sizeof(count) - 1] = 0;
		float badgeW = TextWidth(CHIP, count) + 18;
		float badgeX = cx + cw - badgeW - 14;
		Shape(Box(badgeX, navY + 10, badgeW, 22, on ? Alpha(ACCENT, 0.24f) : Alpha(SURFACE2, 0.8f), 11)
			.Outline(1.0f, on ? Alpha(ACCENT, 0.55f) : Alpha(LINE, 0.65f)));
		TextMiddle(badgeX, navY + 21, badgeW, CHIP, count, on ? TEXT : DIM);
	}

	Shape(Box(96, 282, 1168, 678, 0, 18).Vertical(SURFACE2, SURFACE).Outline(1.5f, Alpha(LINE, 0.9f)));
	Text(128, 312, H2, UiText(CATEGORIES[settingsCategory], settings.language.c_str()), ACCENT);
	char optCount[32];
	int catTotal = CategoryRowCount(settingsCategory);
	_snprintf(optCount, sizeof(optCount), "%d setting%s", catTotal, catTotal == 1 ? "" : "s");
	optCount[sizeof(optCount) - 1] = 0;
	TextRight(1232, 318, SMALL, optCount, DIM);
	Rect(128, 352, 1104, 1.0f, Alpha(LINE, 0.55f));

	float y = 374;
	bool developerStarted = false;
	for (int i = 0; i < SETTINGS_ROWS; i++) {
		SettingsRowId row = SETTINGS_ROW_IDS[i];
		if (CategoryOf(row) != settingsCategory)
			continue;
		if (DeveloperRow(row) && !developerStarted) {
			developerStarted = true;
			y += 14;
			int developerRows = 0;
			for (int j = 0; j < SETTINGS_ROWS; j++)
				developerRows += DeveloperRow(SETTINGS_ROW_IDS[j]) ? 1 : 0;
			float devH = developerRows * 80.0f + 58.0f;
			Shape(Box(96, y, 1168, devH, Alpha(0xFF1A1408, 0.55f), 16).Outline(1.8f, Alpha(WARN, 0.65f)));
			Shape(Box(96, y + 1, 1168, 44, 0, 14).Vertical(Alpha(WARN, 0.14f), 0x00000000));
			Text(120, y + 15, CAPS, "DEVELOPER", WARN, 3);
			float bw = TextWidth(CHIP, "Debug builds only") + 24;
			Shape(Box(258, y + 11, bw, 24, PING_WARN_BG, 12).Outline(1.0f, Alpha(WARN, 0.65f)));
			TextMiddle(258, y + 23, bw, CHIP, "Debug builds only", WARN);
			y += 48;
		}
		SettingsRow(row, y, inRows && i == settingsRow);
		y += 80;
	}
	SetOpacity(1);

	// Right-hand detail card: vertical gradient, top accent bar, crisp typography
	const float px = 1296, py = 282, pw = 528, ph = 678;
	DWORD cardAccent = ACCENT;
	DWORD cardAccentEnd = TEAL;
	if (tab == TAB_SETTINGS) {
		SettingsRowId current = inRows ? SETTINGS_ROW_IDS[settingsRow] : ROW_PING;
		if (current != ROW_SERVER && current != ROW_PING)
			current = ROW_SERVER;
		if (current == ROW_SIGN_OUT) {
			cardAccent = DANGER;
			cardAccentEnd = Alpha(DANGER, 0.45f);
		} else if (DeveloperRow(current)) {
			cardAccent = WARN;
			cardAccentEnd = Alpha(WARN, 0.45f);
		} else if (current == ROW_SERVER || current == ROW_PING) {
			cardAccent = PING_ACTIVE;
			cardAccentEnd = BRAND_TEAL;
			if (ServerChoice().empty()) {
				cardAccent = AUTO_BADGE;
				cardAccentEnd = BRAND_TEAL;
			}
		}
	}
	Shape(Box(px, py + 12, pw, ph, 0x80000000, 18).Soft(36));
	Shape(Box(px, py, pw, ph, 0, 18).Vertical(SURFACE2, SURFACE).Outline(1.5f, Alpha(LINE, 0.9f)));
	Shape(Box(px + 2, py + 2, pw - 4, 150, 0, 16).Vertical(Alpha(cardAccent, 0.12f), 0x00000000));
	Shape(Box(px + 24, py + 1, pw - 48, 4, 0, 2).Horizontal(cardAccent, cardAccentEnd));

	if (tab == TAB_SETTINGS) {
		SettingsRowId current = inRows ? SETTINGS_ROW_IDS[settingsRow] : ROW_PING;
		if (current != ROW_SERVER && current != ROW_PING)
			current = ROW_SERVER;
		if (current == ROW_SERVER || current == ROW_PING) {
			ServerPingSnapshot snap = GetServerPingSnapshot();
			std::string choice = ServerChoice();
			bool isAuto = choice.empty();
			const char* eyebrow = current == ROW_SERVER ? "SERVER REGION" : "LIVE LATENCY";
			Text(px + 36, 318, CAPS, eyebrow, isAuto ? AUTO_BADGE : PING_ACTIVE, 3);
			const char* modeText = isAuto ? "AUTO" : "MANUAL";
			float modeW = TextWidth(CHIP, modeText, 1.0f) + 22.0f;
			DrawModeBadge(px + pw - 36 - modeW, 311, isAuto);

			DWORD bigColor = snap.state == PING_MEASURING ? PING_ACTIVE
				: snap.state == PING_OK ? PingColor(snap.ms)
				: snap.state == PING_FAILED ? DANGER
				: DIM;
			std::string bigValue = snap.state == PING_MEASURING ? std::string("Measuring...")
				: FormatPingValue(snap);
			Text(px + 36, 352, TITLE, bigValue.c_str(), bigColor);

			std::string targetLabel = Fit(LABEL_BOLD, isAuto ? std::string("Auto (fastest)") : choice, 270);
			Text(px + 36, 414, LABEL_BOLD, targetLabel.c_str(), TEXT);
			const char* qual = PingQualityLabel(snap.state, snap.ms);
			DWORD qualColor = snap.state == PING_MEASURING ? PING_ACTIVE
				: snap.state == PING_OK ? PingColor(snap.ms)
				: snap.state == PING_FAILED ? DANGER
				: MUTED;
			DWORD qualBg = snap.state == PING_MEASURING ? PING_ACTIVE_BG
				: snap.state == PING_OK ? PingBgColor(snap.ms)
				: snap.state == PING_FAILED ? DANGER_BG
				: SURFACE2;
			float qw = TextWidth(CHIP, qual) + 24.0f;
			float qx = px + pw - 36 - qw;
			Rect(qx, 414, qw, 28, qualBg, 14);
			Shape(Box(qx, 414, qw, 28, 0x00000000, 14).Outline(1.5f, Alpha(qualColor, 0.65f)));
			TextMiddle(qx, 428, qw, CHIP, qual, qualColor);

			float meterW = pw - 72.0f;
			DrawLatencyBar(px + 36, 458, meterW, 12, snap.state, snap.ms, SURFACE2);
			Text(px + 36, 478, SMALL, "0 ms", DIM);
			TextCentered(px + 36, 478, meterW, SMALL, "75 ms", DIM);
			TextRight(px + 36 + meterW, 478, SMALL, "150+ ms", DIM);

			TextWrapped(px + 36, 512, meterW, BODY, RowNote(current), MUTED, 25);

			Rect(px + 36, 602, meterW, 1.0f, Alpha(LINE, 0.65f));
			Text(px + 36, 618, CAPS, "MEASURED REGIONS", DIM, 2);
			if (snap.regions.empty()) {
				Text(px + 36, 656, BODY, "No regions reported by provider yet.", DIM);
			} else {
				std::vector<ServerRegionInfo> sorted = snap.regions;
				std::sort(sorted.begin(), sorted.end(), CompareRegionLatency);
				const size_t maxShown = 5;
				std::vector<ServerRegionInfo> shown;
				bool foundSelected = isAuto;
				for (size_t i = 0; i < sorted.size() && shown.size() < maxShown; i++) {
					shown.push_back(sorted[i]);
					if (!isAuto && sorted[i].name == choice)
						foundSelected = true;
				}
				if (!foundSelected) {
					for (size_t i = maxShown; i < sorted.size(); i++) {
						if (sorted[i].name == choice) {
							shown[maxShown - 1] = sorted[i];
							break;
						}
					}
				}
				char regCount[32];
				_snprintf(regCount, sizeof(regCount), "%u of %u", (unsigned)shown.size(), (unsigned)sorted.size());
				regCount[sizeof(regCount) - 1] = 0;
				TextRight(px + pw - 36, 617, SMALL, regCount, DIM);

				for (size_t i = 0; i < shown.size(); i++) {
					const ServerRegionInfo& reg = shown[i];
					float rx = px + 30, ry = 648 + i * 42.0f, rw = pw - 60, rh = 36.0f;
					bool isSel = !isAuto && reg.name == choice;
					bool isAutoBest = isAuto && i == 0 && reg.latencyMs >= 0;
					if (isSel) {
						Rect(rx, ry, rw, rh, Alpha(ACCENT, 0.16f), 9);
						Shape(Box(rx, ry, rw, rh, 0x00000000, 9).Outline(1.5f, ACCENT));
						Rect(rx + 6, ry + 9, 3, rh - 18, ACCENT, 1.5f);
					} else if (isAutoBest) {
						Rect(rx, ry, rw, rh, Alpha(AUTO_BADGE, 0.12f), 9);
						Shape(Box(rx, ry, rw, rh, 0x00000000, 9).Outline(1.2f, Alpha(AUTO_BADGE, 0.6f)));
						Rect(rx + 6, ry + 9, 3, rh - 18, AUTO_BADGE, 1.5f);
					} else {
						Rect(rx, ry, rw, rh, Alpha(SURFACE2, 0.42f), 9);
					}
					std::string rname = Fit(SMALL, reg.name, 206);
					Text(rx + 16, ry + 8, SMALL, rname.c_str(), isSel || isAutoBest ? TEXT : MUTED);
					float miniX = rx + 236, miniW = 136.0f, miniY = ry + 14;
					Rect(miniX, miniY, miniW, 8, BG, 4);
					if (reg.latencyMs >= 0) {
						float mf = miniW * PingBarFraction(reg.latencyMs);
						Rect(miniX, miniY, mf, 8, PingColor(reg.latencyMs), 4);
						char mbuf[24];
						_snprintf(mbuf, sizeof(mbuf), "%d ms", reg.latencyMs);
						mbuf[sizeof(mbuf) - 1] = 0;
						TextRight(rx + rw - 14, ry + 8, SMALL, mbuf, PingColor(reg.latencyMs));
					} else {
						TextRight(rx + rw - 14, ry + 8, SMALL, "--", DIM);
					}
				}
			}

			const char* tip = RowTip(current);
			if (tip)
				DrawSettingsTip(px, pw, 876, tip, isAuto ? AUTO_BADGE : PING_ACTIVE,
					isAuto ? AUTO_BADGE_BG : PING_ACTIVE_BG);
		} else {
			std::string eyebrow = RowName(current);
			for (size_t i = 0; i < eyebrow.size(); i++)
				eyebrow[i] = (char)toupper((unsigned char)eyebrow[i]);
			Text(px + 36, 318, CAPS, eyebrow.c_str(), cardAccent, 3);
			Text(px + 36, 352, TITLE, Fit(TITLE, RowValue(current), pw - 72).c_str(), current == ROW_SIGN_OUT ? DANGER : TEXT);

			float noteY = 442;
			bool experimental = (current == ROW_RESOLUTION && settings.resolution == RES_1080) ||
				(current == ROW_FPS && settings.fps == 60);
			bool recommended = (current == ROW_FPS && settings.fps == 30) ||
				(current == ROW_THREADS && settings.decodeThreads == 4) ||
				(current == ROW_DEBLOCKING && settings.deblocking == DEBLOCK_AUTO);
			bool debugOnly = DeveloperRow(current);
			if (experimental || recommended || debugOnly) {
				const char* label = experimental ? "EXPERIMENTAL" : recommended ? "RECOMMENDED" : "DEBUG ONLY";
				DWORD color = experimental ? DANGER : recommended ? PING_GOOD : WARN;
				DWORD bg = experimental ? DANGER_BG : recommended ? PING_GOOD_BG : PING_WARN_BG;
				float bw = TextWidth(CAPS, label, 2) + 40;
				Rect(px + 36, 424, bw, 34, bg, 17);
				Shape(Box(px + 36, 424, bw, 34, 0x00000000, 17).Outline(1.5f, Alpha(color, 0.8f)));
				TextMiddle(px + 36, 441, bw, CAPS, label, color, 2);
				noteY = 492;
			}
			Rect(px + 36, noteY - 18, pw - 72, 1.0f, Alpha(LINE, 0.65f));
			TextWrapped(px + 36, noteY, pw - 72, LABEL, RowNote(current), MUTED, 32);

			const char* tip = RowTip(current);
			if (tip)
				DrawSettingsTip(px, pw, 876, tip, ACCENT, ACCENT_BG);
		}
	} else {
		Text(px + 36, 318, CAPS, "CATEGORY", ACCENT, 3);
		Text(px + 36, 352, TITLE, CATEGORIES[settingsCategory], TEXT);
		char badge[32];
		int total = CategoryRowCount(settingsCategory);
		_snprintf(badge, sizeof(badge), "%d OPTIONS", total);
		badge[sizeof(badge) - 1] = 0;
		float bw = TextWidth(CAPS, badge, 1.5f) + 36;
		Shape(Box(px + 36, 422, bw, 30, ACCENT_BG, 15).Outline(1.2f, Alpha(ACCENT, 0.6f)));
		TextMiddle(px + 36, 437, bw, CAPS, badge, ACCENT, 1.5f);

		Rect(px + 36, 474, pw - 72, 1.0f, Alpha(LINE, 0.65f));
		TextWrapped(px + 36, 492, pw - 72, BODY, CategoryNote(settingsCategory), MUTED, 28);

		// Quick summary preview of options inside the focused category
		Text(px + 36, 566, CAPS, "CURRENT VALUES", DIM, 2);
		float ry = 594;
		for (int i = 0; i < SETTINGS_ROWS && ry + 38 <= 864; i++) {
			SettingsRowId row = SETTINGS_ROW_IDS[i];
			if (CategoryOf(row) != settingsCategory)
				continue;
			Rect(px + 30, ry, pw - 60, 38, Alpha(SURFACE2, 0.48f), 9);
			Text(px + 46, ry + 9, SMALL, RowName(row), row == ROW_SIGN_OUT ? DANGER : MUTED);
			std::string rv = Fit(SMALL, RowValue(row), 190);
			DWORD vc = row == ROW_SIGN_OUT ? DANGER : (row == ROW_PING ? PingColor(GetServerPingSnapshot().ms) : TEXT);
			if (row == ROW_PING && GetServerPingSnapshot().state != PING_OK)
				vc = MUTED;
			TextRight(px + pw - 46, ry + 9, SMALL, rv.c_str(), vc);
			ry += 44;
		}

		DrawSettingsTip(px, pw, 876, "Press A to open this category", ACCENT, ACCENT_BG);
	}
	Circle(1667, 1018, 5, BRAND_GREEN);
	TextRight(1824, 1010, SMALL, "XLuna v" XLUNA_VERSION, MUTED);
}

void QrTile(const char* url, float x, float y, float side);

// Under the categories: this build's version, and where to get a newer one
void VersionInfo() {
	const float vx = 96, vy = 626, vw = 320;
	std::string update = settings.checkUpdates ? UpdateAvailable() : std::string();
	if (update.empty()) {
		Shape(Box(vx, vy, vw, 66, 0, 14).Vertical(SURFACE2, SURFACE).Outline(1.2f, Alpha(LINE, 0.82f)));
		Circle(vx + 28, vy + 33, 5.0f, BRAND_GREEN);
		Text(vx + 46, vy + 21, SMALL, "XLuna v" XLUNA_VERSION, MUTED);
		return;
	}
	Shape(Box(vx, vy, vw, 334, 0, 16).Vertical(SURFACE2, SURFACE).Outline(1.5f, Alpha(ACCENT, 0.65f)));
	Text(vx + 24, vy + 18, SMALL, "XLuna v" XLUNA_VERSION, DIM);
	std::string title = "v" + update + " is out";
	Text(vx + 24, vy + 46, LABEL_BOLD, title.c_str(), ACCENT);
	TextWrapped(vx + 24, vy + 82, vw - 48, SMALL, UpdateInstallable() ? "Install it from Account, or scan to download it."
		: "Scan to download, then copy over this version.", MUTED, 22);
	QrTile("https://" XLUNA_RELEASES "/latest", vx + (vw - 156) * 0.5f, vy + 154, 156);
}

// ---- The browsing screen ----

void DrawBrowse() {
	Background(tab == TAB_SETTINGS ? -300.0f : 1100.0f, -500);
	contentFade.To(1, 12);
	SetOpacity(contentFade.value);
	if (tab == TAB_HOME)
		DrawHome();
	else if (tab == TAB_SETTINGS)
		DrawSettings();
	else if (lists[TabToList(tab)])
		DrawGrid(tab);
	SetOpacity(1);
	TopBar();
	if (tab == TAB_ALL)
		SearchKeyboard();
	updateFade.To(focus == FOCUS_UPDATE ? 1.0f : 0.0f, 16);
	if (updateFade.value > 0.01f) {
		std::string title = "Update to v" + UpdateAvailable() + "?";
		Dialog(title.c_str(), "XLuna downloads it from GitHub and restarts. Your login and settings stay.",
			"Not now", "Update", updateRow, updateFade.value, false, true);
	}
	quitFade.To(focus == FOCUS_QUIT ? 1.0f : 0.0f, 16);
	if (quitFade.value > 0.01f)
		Dialog("Quit XLuna?", "You'll go back to the Xbox dashboard. You stay signed in for next time.", "Stay",
			"Quit", quitRow, quitFade.value, false);
}

// ---- Sign-in and status ----

// The sign-in link as a QR code on a white tile, made once per link
void QrTile(const char* url, float x, float y, float side) {
	static std::string encoded;
	static std::vector<bool> dark;
	static int size;
	if (encoded != url) {
		encoded = url;
		if (!QrEncode(url, dark, size))
			size = 0;
	}
	if (!size)
		return;
	Rect(x, y, side, side, 0xFFF2F4F2, 16);
	// A quiet zone of three modules around the code
	float module = floorf(side / (size + 6));
	float left = x + (side - module * size) / 2, top = y + (side - module * size) / 2;
	for (int row = 0; row < size; row++)
		for (int column = 0; column < size; column++)
			if (dark[row * size + column])
				Rect(left + column * module - 0.5f, top + row * module - 0.5f, module + 1, module + 1, 0xFF0E0F10);
}

void DrawSignIn(const char* url, const char* userCode, const char* line, const std::vector<std::string>& logins,
	int choice, int recommended) {
	Rect(0, 0, 1920, 1080, BG);
	// Dual obsidian glow (lime green + purple accent matching the new logo)
	Shape(Box(-180, -240, 960, 820, Alpha(ACCENT, 0.08f), 410));
	Shape(Box(1180, 480, 900, 780, Alpha(PURPLE, 0.09f), 390));

	// Centered brand header using the new XLuna logo mark
	const float logoW = LogoWidth(false);
	Logo((1920 - logoW) * 0.5f, 96, false);
	TextCentered(0, 166, 1920, SMALL, "CLOUD GAMING FOR XBOX 360", MUTED);

	const float cx = 270, cw = 1380, cy = 228, ch = 640;
	Shape(Box(cx + 8, cy + 16, cw, ch, 0x80000000, 24));
	Shape(Box(cx, cy, cw, ch, 0, 24).Vertical(Alpha(SURFACE, 0.98f), Alpha(BG, 0.98f)).Outline(1.5f, Alpha(LINE, 0.95f)));
	Shape(Box(cx + 2, cy + 2, cw - 4, 4, 0, 2).Horizontal(ACCENT, PURPLE));

	// Right column: QR card
	const float qrPanelW = 390, qrX = cx + cw - qrPanelW - 56, qrY = cy + 68;
	Shape(Box(qrX, qrY, qrPanelW, ch - 136, Alpha(SURFACE2, 0.55f), 20).Outline(1.2f, Alpha(LINE, 0.85f)));
	QrTile(url, qrX + (qrPanelW - 310) * 0.5f, qrY + 34, 310);
	TextCentered(qrX, qrY + 368, qrPanelW, LABEL_BOLD, "Scansiona con il telefono", TEXT);
	TextCentered(qrX, qrY + 402, qrPanelW, SMALL, "Inquadra il codice QR per accedere subito", MUTED);

	// Left column: steps
	const float lx = cx + 68;
	const float maxW = qrX - lx - 48;
	Text(lx, cy + 64, CAPS, "ACCESSO ACCOUNT", ACCENT, 1.4f);
	Text(lx, cy + 96, TITLE, "Collega il tuo account Amazon Luna", TEXT);

	// Step 1
	Shape(Box(lx, cy + 174, 34, 34, ACCENT_BG, 17).Outline(1.2f, Alpha(ACCENT, 0.65f)));
	TextMiddle(lx, cy + 191, 34, LABEL_BOLD, "1", ACCENT);
	Text(lx + 48, cy + 178, LABEL, "Vai a questo indirizzo:", MUTED);
	std::string link = strncmp(url, "https://", 8) ? url : url + 8;
	if (link.find('?') != std::string::npos)
		link.erase(link.find('?'));
	Text(lx + 48, cy + 214, LABEL_BOLD, Fit(LABEL_BOLD, link, maxW - 48).c_str(), TEXT);

	// Step 2
	Shape(Box(lx, cy + 274, 34, 34, ACCENT_BG, 17).Outline(1.2f, Alpha(ACCENT, 0.65f)));
	TextMiddle(lx, cy + 291, 34, LABEL_BOLD, "2", ACCENT);
	Text(lx + 48, cy + 278, LABEL, "Inserisci il codice di attivazione:", MUTED);
	float x = lx + 48;
	for (const char* p = userCode; *p; p++) {
		if (*p == '-' || *p == ' ') {
			Rect(x + 14, cy + 368, 20, 5, DIM, 2.5f);
			x += 52;
			continue;
		}
		char chStr[2] = { *p, 0 };
		Shape(Box(x, cy + 324, 62, 88, SURFACE2, 12).Outline(1.8f, Alpha(ACCENT, 0.45f)));
		TextMiddle(x, cy + 368, 62, CODE, chStr, ACCENT);
		x += 72;
	}

	// Step 3
	std::string account = logins.empty() || choice < 0 || choice >= (int)logins.size() ? "Amazon Luna" : logins[choice];
	if (account.find(" (") != std::string::npos)
		account.erase(account.find(" ("));
	Shape(Box(lx, cy + 444, 34, 34, ACCENT_BG, 17).Outline(1.2f, Alpha(ACCENT, 0.65f)));
	TextMiddle(lx, cy + 461, 34, LABEL_BOLD, "3", ACCENT);
	std::string step = "Conferma l'accesso con " + account;
	Text(lx + 48, cy + 448, LABEL, Fit(LABEL, step, maxW - 48).c_str(), MUTED);
	(void)recommended;

	// Live status pill
	Shape(Box(lx, cy + 522, maxW, 54, Alpha(SURFACE2, 0.72f), 14).Outline(1.0f, Alpha(LINE, 0.8f)));
	Spinner(lx + 28, cy + 549, 12);
	Text(lx + 54, cy + 538, BODY, Fit(BODY, line && line[0] ? line : "In attesa di conferma...", maxW - 72).c_str(), TEXT);

}

// Before the code: which login to sign in with. Amazon, or a partner where one runs the service in the
// player's country (ABYA in Brazil...), each with its own accounts.
void DrawProviderPicker(const std::vector<std::string>& logins, int choice, int recommended) {
	Rect(0, 0, 1920, 1080, BG);
	Shape(Box(-160, -200, 900, 760, Alpha(ACCENT, 0.08f), 380));
	Shape(Box(1200, 500, 860, 760, Alpha(PURPLE, 0.09f), 380));
	Logo((1920 - LogoWidth(false)) * 0.5f, 96, false);

	const float pw = 920, px = (1920 - pw) / 2;
	TextCentered(0, 190, 1920, TITLE, "Scegli come accedere ad Amazon Luna", TEXT);
	TextCentered(0, 244, 1920, BODY, "Seleziona Amazon Luna per gli account principali, oppure il partner del tuo paese.",
		MUTED);

	const int visible = 7;
	const float rowH = 74, gap = 12, top = 316;
	int count = (int)logins.size();
	int first = choice - visible / 2;
	if (first > count - visible)
		first = count - visible;
	if (first < 0)
		first = 0;
	for (int i = first; i < count && i < first + visible; i++) {
		float y = top + (i - first) * (rowH + gap);
		bool on = i == choice;
		Shape(Box(px, y, pw, rowH, on ? SURFACE2 : SURFACE, 14).Outline(on ? 2.5f : 1.2f, on ? ACCENT : Alpha(LINE, 0.9f)));
		if (on)
			Rect(px + 2, y + 16, 4, rowH - 32, ACCENT, 2);
		const char* tag = i == recommended && i != 0 ? "Consigliato per la tua regione" : nullptr;
		float tagW = tag ? TextWidth(CHIP, tag) + 34 : 0;
		Text(px + 28, y + 23, LABEL_BOLD, Fit(LABEL_BOLD, logins[i], pw - 64 - tagW).c_str(), on ? TEXT : Alpha(TEXT, 0.85f));
		if (tag) {
			float bx = px + pw - 24 - tagW;
			Shape(Box(bx, y + 22, tagW, 30, ACCENT_BG, 15).Outline(1.0f, Alpha(ACCENT, 0.55f)));
			TextMiddle(bx, y + 37, tagW, CHIP, tag, ACCENT);
		}
	}
}

void DrawStatus(const char* status) {
	// Full-bleed purple-to-teal brand gradients: keep the color visible at every edge,
	// without a centered panel or vignette behind the mark.
	Shape(Box(0, 0, 1920, 1080, 0).Diagonal(0xFF351348, 0xFF142A3D));
	Shape(Box(0, 0, 1920, 1080, 0).Horizontal(Alpha(0xFFB32C9B, 0.22f), Alpha(0xFF168B79, 0.16f)));
	Shape(Box(0, 0, 1920, 1080, 0).Vertical(Alpha(0xFF6D2389, 0.15f), Alpha(0xFF173B55, 0.10f)));
	float pulse = 0.5f + 0.5f * sinf(Ms() / 520.0f);
	// Large centered XLuna mark with pulsing outer halo ring
	const float markSize = 160.0f;
	const float mx = (1920 - markSize) / 2, my = 266;
	Ring(960, my + markSize / 2, 106 + 10 * pulse, 3, Alpha(ACCENT, 0.22f + 0.20f * pulse));
	Mark(mx, my, markSize);

	// Wordmark beneath the mark
	float wBold = TextWidth(LOGO_BOLD_LARGE, "X", 2);
	float wLight = TextWidth(LOGO_LIGHT_LARGE, "Luna", 2);
	float wx = (1920 - (wBold + 8 + wLight)) / 2;
	float endX = Text(wx, 460, LOGO_BOLD_LARGE, "X", TEXT, 2);
	Text(endX + 8, 460, LOGO_LIGHT_LARGE, "Luna", TEXT, 2);

	std::string first = status, detail;
	size_t newline = first.find('\n');
	if (newline != std::string::npos) {
		detail = first.substr(newline + 1);
		first.erase(newline);
	}
	const char* line = first.c_str();
	std::string text = Fit(H2, line, 1400);
	bool waiting = !g_relaunch && !strstr(line, "Press");
	TextCentered(0, 554, 1920, H2, text.c_str(), TEXT);
	if (!detail.empty())
		TextCentered(0, 606, 1920, BODY, Fit(BODY, detail, 1400).c_str(), MUTED);

	// Sleek animated progress track
	if (waiting) {
		const float bw = 440, bh = 6, bx = (1920 - bw) / 2, by = detail.empty() ? 624.0f : 654.0f;
		Rect(bx, by, bw, bh, Alpha(SURFACE2, 0.95f), 3);
		float phase = (float)(Ms() % 1500) / 1500.0f;
		float segW = 148.0f;
		float sx = bx + (bw - segW) * (0.5f - 0.5f * cosf(phase * 6.2831853f));
		Shape(Box(sx, by, segW, bh, 0, 3).Horizontal(ACCENT, PURPLE));
	}
#if GFN_DEVELOPER_OPTIONS
	char lines[LOG_LINES][LOG_LINE_LENGTH];
	int count = LogCopyLines(lines, 10 < LOG_LINES ? 10 : LOG_LINES);
	for (int i = 0; i < count; i++)
		Text(96, 700 + i * 26.0f, SMALL, Fit(SMALL, lines[i], 1728).c_str(), DIM);
#endif
	bool gameLoading = strstr(line, "Starting ") || strstr(line, "Resuming ") ||
		strstr(line, "Connecting to the cloud PC") || strstr(line, "Setting up the stream") ||
		strstr(line, "Connecting the stream") || strstr(line, "Receiving the stream") ||
		strstr(line, "Starting the network") || strstr(line, "Avvio sessione Amazon Luna") ||
		strstr(line, "Inizializzazione WebRTC") || strstr(line, "Connessione allo streaming Luna") ||
		strstr(line, "Preparazione server Amazon Luna");
	if (gameLoading) {
		static const char* const hints[] = { "BACK", "Esci" };
		HintBar(hints, 1, nullptr, 0.16f);
	}
}

void DrawProfilePicker(const std::vector<ProfileChoice>& profiles, int choice) {
	Rect(0, 0, 1920, 1080, BG);
	Shape(Box(-160, -180, 920, 760, Alpha(ACCENT, 0.08f), 380));
	Shape(Box(1180, 480, 880, 780, Alpha(PURPLE, 0.09f), 390));
	Logo((1920 - LogoWidth(false)) * 0.5f, 96, false);

	TextCentered(0, 190, 1920, H1, Fit(H1, UiText("Chi sta giocando?", settings.language.c_str()), 1500).c_str(), TEXT);
	TextCentered(0, 266, 1920, BODY, Fit(BODY,
		UiText("Seleziona il tuo profilo Amazon Luna per salvare progressi e preferiti.", settings.language.c_str()),
		1450).c_str(), MUTED);

	int count = (int)profiles.size();
	if (count <= 0)
		return;
	int visible = count > 5 ? 5 : count;
	int first = choice - visible / 2;
	if (first > count - visible)
		first = count - visible;
	if (first < 0)
		first = 0;
	const float cardW = 220, gap = 48;
	const float totalW = visible * cardW + (visible - 1) * gap;
	float x = (1920 - totalW) * 0.5f;
	const float cardY = 360;
	for (int i = first; i < first + visible; i++) {
		bool on = i == choice;
		float size = on ? 196.0f : 176.0f;
		float ax = x + (cardW - size) * 0.5f;
		float ay = cardY + (196.0f - size) * 0.5f;
		if (on)
			Shape(Box(ax - 8, ay - 8, size + 16, size + 16, Alpha(ACCENT, 0.16f), 26));
		DrawProfileAvatar(ax, ay, size, profiles[i], on, 3);
		std::string name = profiles[i].name;
		while (!name.empty() && (name[0] == ' ' || name[0] == '\t'))
			name.erase(0, 1);
		while (!name.empty() && (name[name.size() - 1] == ' ' || name[name.size() - 1] == '\t'))
			name.erase(name.size() - 1);
		if (name.empty())
			name = UiText("Giocatore", settings.language.c_str());
		TextCentered(x - 10, cardY + 216, cardW + 20, on ? LABEL_BOLD : LABEL,
			Fit(LABEL_BOLD, name, cardW + 20).c_str(), on ? TEXT : MUTED);
		x += cardW + gap;
	}

}

// ---- Over the stream ----

// Cursor mode's controls show for a few seconds after it's turned on
bool CursorHint(const OverlayView& view) {
	return view.cursor && !view.keyboard && !view.menu && Ms() - view.cursorOnAt < 5000;
}

DWORD videoSince;    // when this stream's first picture was shown, for the start tip
const DWORD TIP_MS = 8000;
Anim menuSlide, menuRowY, exitFade, overlayKeyX, overlayKeyY;

bool StartTip(const OverlayView& view) {
	return videoSince && Ms() - videoSince < TIP_MS && !view.menu && !view.keyboard && !view.confirmExit &&
		!view.debug.Any();
}

// Keycap pill for controller shortcuts inside the in-game overlay; returns the x after the pill
float Keycap(float x, float y, float h, const char* text, DWORD fill, DWORD border, DWORD textColor) {
	float w = TextWidth(KEY, text, 0.5f) + 22;
	if (w < 44)
		w = 44;
	Shape(Box(x, y, w, h, fill, h * 0.5f).Outline(1.5f, border));
	TextMiddle(x, y + h * 0.5f, w, KEY, text, textColor, 0.5f);
	return x + w;
}

float HintWidth(const char* button, const char* label) {
	bool face = !strcmp(button, "A") || !strcmp(button, "B") || !strcmp(button, "X") || !strcmp(button, "Y");
	float w;
	if (face) {
		w = 34;
	} else {
		Font font = (unsigned char)button[0] >= 0x80 ? LABEL_BOLD : KEY;
		w = TextWidth(font, button) + 26;
		if (w < 48)
			w = 48;
	}
	return w + 10 + TextWidth(BODY, label);
}

// Clean geometric vector icons for the 6 in-game overlay menu rows
void DrawMenuIcon(int row, float cx, float cy, DWORD color) {
	switch (row) {
	case 0:  // Back to game: play triangle outline
		Line(cx - 6, cy - 9.5f, cx - 6, cy + 9.5f, 2.8f, color, color);
		Line(cx - 6, cy - 9.5f, cx + 9.5f, cy, 2.8f, color, color);
		Line(cx - 6, cy + 9.5f, cx + 9.5f, cy, 2.8f, color, color);
		break;
	case 1:  // Mouse cursor: precision crosshair
		Ring(cx, cy, 8.0f, 2.2f, color);
		Circle(cx, cy, 2.3f, color);
		Line(cx, cy - 12.5f, cx, cy - 8.5f, 2.2f, color, color);
		Line(cx, cy + 8.5f, cx, cy + 12.5f, 2.2f, color, color);
		Line(cx - 12.5f, cy, cx - 8.5f, cy, 2.2f, color, color);
		Line(cx + 8.5f, cy, cx + 12.5f, cy, 2.2f, color, color);
		break;
	case 2:  // Keyboard: compact key grid
		Shape(Box(cx - 13, cy - 9, 26, 18, 0x00000000, 4).Outline(2.2f, color));
		for (int c = 0; c < 4; c++) {
			Rect(cx - 8.8f + c * 5.0f, cy - 5.2f, 2.6f, 2.4f, color, 0.7f);
			Rect(cx - 8.8f + c * 5.0f, cy - 1.2f, 2.6f, 2.4f, color, 0.7f);
		}
		Rect(cx - 6.5f, cy + 3.1f, 13.0f, 2.2f, color, 1.0f);
		break;
	case 3:  // Debug HUD: telemetry pulse bars inside frame
		Shape(Box(cx - 12, cy - 9, 24, 18, 0x00000000, 4).Outline(2.0f, color));
		Rect(cx - 7.5f, cy + 0.0f, 3.2f, 5.0f, color, 1.0f);
		Rect(cx - 1.6f, cy - 4.5f, 3.2f, 9.5f, color, 1.0f);
		Rect(cx + 4.3f, cy - 2.0f, 3.2f, 7.0f, color, 1.0f);
		break;
	case 4:  // Leave game running: pause bars in subtle ring
		Ring(cx, cy, 11.5f, 2.0f, Alpha(color, 0.55f));
		Rect(cx - 4.8f, cy - 5.2f, 3.4f, 10.4f, color, 1.4f);
		Rect(cx + 1.4f, cy - 5.2f, 3.4f, 10.4f, color, 1.4f);
		break;
	case 5:  // Exit game: power arc and top stem
		{
			const int segs = 12;
			const float r = 9.5f;
			const float startA = -1.02f;
			const float spanA = 5.18f;
			for (int i = 0; i < segs; i++) {
				float a0 = startA + spanA * (i / (float)segs);
				float a1 = startA + spanA * ((i + 1) / (float)segs);
				Line(cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1), 2.4f, color, color);
			}
			Line(cx, cy - 12.0f, cx, cy - 3.0f, 2.4f, color, color);
		}
		break;
	}
}

void DrawDebugSubmenu(const OverlayView& view, float px, float py, float pw) {
	if (!view.debugMenu || !view.menu)
		return;
	const float sx = px + pw + 18, sy = py + 230, sw = 460, sh = 500;
	Shape(Box(sx + 6, sy + 12, sw, sh, 0x90000000, 20));
	Shape(Box(sx, sy, sw, sh, 0, 20).Vertical(Alpha(SURFACE, 0.97f), Alpha(BG, 0.98f))
		.Outline(1.5f, Alpha(ACCENT, 0.55f)));
	Shape(Box(sx + 2, sy + 2, sw - 4, 4, 0, 2).Horizontal(ACCENT, TEAL));

	const float cx = sx + 28, cw = sw - 56;
	Text(cx, sy + 22, CAPS, "DEBUG HUD IN GAME", ACCENT, 1.2f);
	Text(cx, sy + 48, SMALL, "Spunta cosa mostrare in alto a sinistra", MUTED);
	Rect(cx, sy + 78, cw, 1.5f, Alpha(LINE, 0.85f));

	const float listY = sy + 92, rowH = 56, step = 62;
	for (int row = 0; row < DEBUG_ROWS; row++) {
		float ry = listY + row * step;
		bool on = row == view.debugRow;
		bool checked = false;
		switch (row) {
		case 0: checked = view.debug.fps; break;
		case 1: checked = view.debug.latency; break;
		case 2: checked = view.debug.video; break;
		case 3: checked = view.debug.network; break;
		case 4: checked = view.debug.audio; break;
		case 5: checked = view.debug.All(); break;
		}
		if (on) {
			Shape(Box(cx - 6, ry, cw + 12, rowH, Alpha(SURFACE2, 0.96f), 12)
				.Outline(1.6f, Alpha(ACCENT, 0.85f)));
			Rect(cx - 2, ry + 14, 4, rowH - 28, ACCENT, 2);
		}
		Text(cx + 12, ry + 16, on ? LABEL_BOLD : LABEL, OverlayDebugLabel(row), on ? TEXT : Alpha(TEXT, 0.88f));
		// Clean checkbox on the right
		float bx = cx + cw - 34, by = ry + (rowH - 24) * 0.5f;
		Shape(Box(bx, by, 24, 24, checked ? ACCENT : Alpha(SURFACE2, 0.8f), 6)
			.Outline(1.5f, checked ? ACCENT : LINE));
		if (checked) {
			Line(bx + 5, by + 12, bx + 10, by + 17, 2.5f, ON_ACCENT, ON_ACCENT);
			Line(bx + 10, by + 17, bx + 19, by + 7, 2.5f, ON_ACCENT, ON_ACCENT);
		}
	}
	Text(cx, sy + sh - 34, SMALL, "B / Sinistra per chiudere", DIM);
}

void DrawDebugHud(const OverlayView& view) {
	if (!view.debug.Any())
		return;
	const StreamDebugStats& st = OverlayGetDebugStats();

	// Pure compact FPS-only pill when only FPS viewer is checked
	if (view.debug.fps && !view.debug.latency && !view.debug.video && !view.debug.network && !view.debug.audio) {
		char buf[32];
		_snprintf(buf, sizeof(buf), "%.0f FPS", st.fps);
		buf[sizeof(buf) - 1] = 0;
		float pw = TextWidth(SMALL, buf) + 34;
		Shape(Box(24, 20, pw, 30, Alpha(BG, 0.72f), 8).Outline(1.0f, Alpha(ACCENT, 0.55f)));
		Circle(37, 35, 3.5f, ACCENT);
		Text(48, 25, SMALL, buf, TEXT);
		return;
	}

	// Non-intrusive multi-line telemetry panel in top-left corner
	std::vector<std::string> lines;
	char line[128];
	if (view.debug.fps) {
		_snprintf(line, sizeof(line), "FPS: %.1f", st.fps);
		line[sizeof(line) - 1] = 0;
		lines.push_back(line);
	}
	if (view.debug.latency) {
		char rtt[16], decodeAvg[16], decodeMax[16];
		if (st.rttMs >= 0.0f) _snprintf(rtt, sizeof(rtt), "%.0f", st.rttMs);
		else strcpy(rtt, "--");
		if (st.decodeAvgMs >= 0.0f) _snprintf(decodeAvg, sizeof(decodeAvg), "%.1f", st.decodeAvgMs);
		else strcpy(decodeAvg, "--");
		if (st.decodeMaxMs >= 0.0f) _snprintf(decodeMax, sizeof(decodeMax), "%.1f", st.decodeMaxMs);
		else strcpy(decodeMax, "--");
		rtt[sizeof(rtt) - 1] = decodeAvg[sizeof(decodeAvg) - 1] = decodeMax[sizeof(decodeMax) - 1] = 0;
		_snprintf(line, sizeof(line), "RTT: %s ms   Dec: %s / %s ms", rtt, decodeAvg, decodeMax);
		line[sizeof(line) - 1] = 0;
		lines.push_back(line);
	}
	if (view.debug.video) {
		_snprintf(line, sizeof(line), "Video: %dx%d   %u kbps   Drop: %u", st.width, st.height, st.kbps, st.dropped);
		line[sizeof(line) - 1] = 0;
		lines.push_back(line);
	}
	if (view.debug.network) {
		_snprintf(line, sizeof(line), "Net: %u pkt   Lost: %u   FEC: %u   PLI: %u", st.packets, st.lost, st.recovered, st.plis);
		line[sizeof(line) - 1] = 0;
		lines.push_back(line);
	}
	if (view.debug.audio) {
		_snprintf(line, sizeof(line), "Audio: %u dec   Underrun: %u   Drop: %u", st.audioDecoded, st.audioUnderruns, st.audioDrops);
		line[sizeof(line) - 1] = 0;
		lines.push_back(line);
	}
	if (lines.empty())
		return;
	float maxW = 140;
	for (size_t i = 0; i < lines.size(); i++) {
		float w = TextWidth(SMALL, lines[i].c_str());
		if (w > maxW)
			maxW = w;
	}
	float pw = maxW + 28, ph = 20 + lines.size() * 24.0f;
	Shape(Box(24, 20, pw, ph, Alpha(BG, 0.74f), 10).Outline(1.0f, Alpha(LINE, 0.85f)));
	Rect(26, 28, 3, ph - 16, ACCENT, 1.5f);
	for (size_t i = 0; i < lines.size(); i++)
		Text(38, 28 + i * 24.0f, SMALL, lines[i].c_str(), i == 0 && view.debug.fps ? ACCENT : TEXT);
}

void DrawMenu(const OverlayView& view) {
	menuSlide.To(view.menu ? 0.0f : 1.0f, 18);
	if (menuSlide.value > 0.99f)
		return;
	float slide = menuSlide.value;
	SetOpacity(1 - slide);
	// Subtle left-to-right scrim keeps the right side of the game readable
	Shape(Box(0, 0, 1920, 1080, 0).Horizontal(0xC80A0C10, 0x480A0C10));

	const float pw = 544, ph = 1024, py = 28;
	const float dx = -slide * (pw + 56);
	const float px = dx + 28;
	const float cx = px + 36, cw = pw - 72;

	Shape(Box(px + 6, py + 10, pw, ph, 0x90000000, 24));
	Shape(Box(px, py, pw, ph, 0, 24).Vertical(Alpha(SURFACE, 0.97f), Alpha(BG, 0.98f))
		.Outline(1.5f, Alpha(LINE, 0.9f)));
	Shape(Box(px + 2, py + 2, pw - 4, 180, 0, 22).Vertical(Alpha(ACCENT, 0.10f), 0x00000000));
	Shape(Box(px + 1, py + 28, 4, ph - 56, 0, 2).Vertical(ACCENT, PURPLE));

	// Header: logo mark, uppercase label, live IN GAME badge, game title and session chip
	Mark(cx, py + 32, 46);
	Text(cx + 60, py + 36, CAPS, "XLUNA OVERLAY", TEXT, 1.4f);
	Text(cx + 60, py + 57, SMALL, "Controlli rapidi", MUTED);

	const char* badge = "IN GAME";
	float bw = TextWidth(CHIP, badge, 1.0f) + 38;
	float bx = px + pw - 36 - bw, by = py + 40;
	Shape(Box(bx, by, bw, 28, ACCENT_BG, 14).Outline(1.2f, Alpha(ACCENT, 0.6f)));
	Circle(bx + 15, by + 14, 4.0f, ACCENT);
	TextMiddle(bx + 26, by + 14, bw - 34, CHIP, badge, ACCENT, 1.0f);

	char title[128];
	EnterCriticalSection(&stateLock);
	strcpy(title, playingTitle);
	DWORD since = playingSince;
	LeaveCriticalSection(&stateLock);
	Text(cx, py + 102, TITLE, Fit(TITLE, title[0] ? title : "In game", cw).c_str(), TEXT);

	char playing[64];
	_snprintf(playing, sizeof(playing), "In gioco %u min", since ? (Ms() - since) / 60000 : 0);
	playing[sizeof(playing) - 1] = 0;
	float chipW = TextWidth(CHIP, playing) + 36;
	float chipY = py + 158;
	Shape(Box(cx, chipY, chipW, 28, Alpha(SURFACE2, 0.85f), 14).Outline(1.0f, Alpha(LINE, 0.8f)));
	Circle(cx + 14, chipY + 14, 3.5f, TEAL);
	TextMiddle(cx + 22, chipY + 14, chipW - 30, CHIP, playing, MUTED);

	if (view.cursor) {
		const char* mBadge = "MOUSE ON";
		float mw = TextWidth(CHIP, mBadge, 0.6f) + 28;
		float mx = cx + chipW + 10;
		Shape(Box(mx, chipY, mw, 28, ACCENT_BG, 14).Outline(1.0f, Alpha(ACCENT, 0.55f)));
		TextMiddle(mx, chipY + 14, mw, CHIP, mBadge, ACCENT, 0.6f);
	}

	Rect(cx, py + 206, cw, 1.5f, Alpha(LINE, 0.85f));

	// 6 action rows with animated selection card, vector icons, mouse toggle and Debug submenu arrow
	static const char* const notes[MENU_ROWS] = {
		"Chiudi menu e torna in partita",
		"Stick sinistro muove, A/B/X clicca",
		"Scrivi con tastiera su schermo",
		"FPS viewer e telemetria a schermo",
		"Metti in pausa e riprendi dopo",
		"Chiudi sessione e torna alla Home"
	};
	const float listY = py + 228;
	const float rowH = 74, rowStep = 82;
	menuRowY.To(listY + view.menuRow * rowStep, 22);

	bool dangerSel = view.menuRow == 5;
	DWORD selAccent = dangerSel ? DANGER : ACCENT;
	DWORD selFillL = dangerSel ? Alpha(DANGER_BG, 0.96f) : Alpha(ACCENT_BG, 0.96f);
	DWORD selFillR = dangerSel ? Alpha(0xFF2A1424, 0.92f) : Alpha(SURFACE2, 0.94f);
	Shape(Box(cx - 8, menuRowY.value, cw + 16, rowH, 0, 14)
		.Horizontal(selFillL, selFillR).Outline(1.8f, Alpha(selAccent, 0.88f)));
	Rect(cx - 1, menuRowY.value + 16, 4.5f, rowH - 32, selAccent, 2.25f);

	for (int row = 0; row < MENU_ROWS; row++) {
		float ry = listY + row * rowStep;
		bool on = row == view.menuRow;
		bool isDanger = row == 5;
		float midY = ry + rowH * 0.5f;

		DWORD iconBg = on ? Alpha(isDanger ? DANGER : ACCENT, 0.20f) : Alpha(SURFACE2, 0.55f);
		DWORD iconBorder = on ? Alpha(isDanger ? DANGER : ACCENT, 0.45f) : Alpha(LINE, 0.55f);
		DWORD iconFg = isDanger ? DANGER : (on ? TEXT : MUTED);
		Shape(Box(cx + 12, midY - 20, 40, 40, iconBg, 11).Outline(1.2f, iconBorder));
		DrawMenuIcon(row, cx + 32, midY, iconFg);

		DWORD labelColor = isDanger ? DANGER : (on ? TEXT : Alpha(TEXT, 0.88f));
		DWORD noteColor = on ? (isDanger ? Alpha(DANGER, 0.92f) : ACCENT) : MUTED;
		Text(cx + 64, ry + 13, LABEL_BOLD, OverlayMenuLabel(row, view), labelColor);
		Text(cx + 64, ry + 43, SMALL, notes[row], noteColor);
		if (row == 1)
			Toggle(cx + cw - 68, midY - 14, view.cursor);
		else if (row == 3)
			Text(cx + cw - 24, midY - 12, LABEL_BOLD, "\xE2\x80\xBA", on ? ACCENT : MUTED);
	}

	// Compact bottom controls card with accurate shortcuts
	const float cardY = py + 742, cardH = 160;
	Shape(Box(cx - 8, cardY, cw + 16, cardH, Alpha(BG, 0.78f), 16)
		.Outline(1.2f, Alpha(LINE, 0.85f)));
	Text(cx + 12, cardY + 14, CAPS, "SCORCIATOIE", DIM, 1.4f);

	const float sRight = cx + cw - 8;
	float sy = cardY + 46;
	float sx = Keycap(cx + 12, sy, 26, "L3", SURFACE2, Alpha(ACCENT, 0.65f), TEXT);
	sx = Text(sx + 6, sy + 4, SMALL, "+", MUTED) + 6;
	Keycap(sx, sy, 26, "R3", SURFACE2, Alpha(ACCENT, 0.65f), TEXT);
	TextRight(sRight, sy + 4, SMALL, "Modalita mouse", MUTED);

	sy += 36;
	sx = Text(cx + 12, sy + 4, SMALL, "Tieni", MUTED) + 8;
	sx = Keycap(sx, sy, 26, "BACK", SURFACE2, Alpha(ACCENT, 0.65f), TEXT);
	Text(sx + 8, sy + 4, SMALL, "1.5s", DIM);
	TextRight(sRight, sy + 4, SMALL, "Menu XLuna", MUTED);

	sy += 36;
	sx = Text(cx + 12, sy + 4, SMALL, "Tieni", MUTED) + 8;
	sx = Keycap(sx, sy, 26, "L3", SURFACE2, Alpha(DANGER, 0.55f), TEXT);
	sx = Text(sx + 5, sy + 4, SMALL, "+", MUTED) + 5;
	sx = Keycap(sx, sy, 26, "R3", SURFACE2, Alpha(DANGER, 0.55f), TEXT);
	Text(sx + 8, sy + 4, SMALL, "3s", DIM);
	TextRight(sRight, sy + 4, SMALL, "Uscita forzata", Alpha(DANGER, 0.9f));

	// Draw floating Debug submenu panel to the right when opened
	if (view.debugMenu)
		DrawDebugSubmenu(view, px, py, pw);

	// Bottom button legend
	float hx = Hint(cx, py + ph - 66, "A", "Seleziona") + 44;
	Hint(hx, py + ph - 66, "B", "Torna al gioco");
	SetOpacity(1);
}

void DrawExitConfirm(const OverlayView& view) {
	exitFade.To(view.confirmExit ? 1.0f : 0.0f, 16);
	if (exitFade.value < 0.01f)
		return;
	char title[160], name[128];
	EnterCriticalSection(&stateLock);
	strcpy(name, playingTitle);
	LeaveCriticalSection(&stateLock);
	_snprintf(title, sizeof(title), "Uscire da %s?", name[0] ? Fit(TITLE, name, 420).c_str() : "questo gioco");
	title[sizeof(title) - 1] = 0;
	Dialog(title, "Chiude la sessione cloud corrente. Eventuali progressi non salvati andranno persi.",
		"Continua", "Esci", view.confirmRow, exitFade.value, true);
	SetOpacity(exitFade.value);
	float hw = HintWidth("A", "Seleziona") + 40 + HintWidth("B", "Continua");
	float pw = hw + 56, px = (1920 - pw) * 0.5f, py = 978;
	Shape(Box(px, py + 8, pw, 54, 0x80000000, 27));
	Shape(Box(px, py, pw, 54, Alpha(SURFACE, 0.94f), 27).Outline(1.2f, Alpha(LINE, 0.85f)));
	float x = Hint(px + 28, py + 10, "A", "Seleziona") + 40;
	Hint(x, py + 10, "B", "Continua");
	SetOpacity(1);
}

void DrawBackHoldHint(const OverlayView& view) {
	float p = view.backHoldProgress;
	if (p <= 0.01f)
		return;
	if (p > 1.0f)
		p = 1.0f;
	float fade = p < 0.15f ? p / 0.15f : 1.0f;
	SetOpacity(fade);

	const char* label = view.menu ? "Chiusura menu" : "Apertura menu";
	char pct[16];
	_snprintf(pct, sizeof(pct), "%d%%", (int)(p * 100.0f + 0.5f));
	pct[sizeof(pct) - 1] = 0;

	const float w = 336, h = 76;
	const float x = 1920 - w - 48, y = 44;
	Shape(Box(x, y + 8, w, h, 0x90000000, 18));
	Shape(Box(x, y, w, h, 0, 18).Vertical(Alpha(SURFACE, 0.96f), Alpha(BG, 0.97f))
		.Outline(1.5f, Alpha(ACCENT, 0.65f)));

	float kx = Keycap(x + 16, y + 14, 26, "BACK", SURFACE2, Alpha(ACCENT, 0.75f), TEXT);
	Text(kx + 12, y + 17, BODY, label, TEXT);
	TextRight(x + w - 18, y + 20, CHIP, pct, ACCENT);

	const float trackX = x + 16, trackY = y + h - 18, trackW = w - 32, trackH = 7;
	Rect(trackX, trackY, trackW, trackH, Alpha(LINE, 0.95f), 3.5f);
	float fillW = trackW * p;
	if (fillW > 1.0f)
		Shape(Box(trackX, trackY, fillW, trackH, 0, 3.5f).Horizontal(ACCENT, TEAL));
	SetOpacity(1);
}

// A backspace key's icon: an arrow-shaped outline with an x in it
void BackspaceIcon(float cx, float cy, DWORD color) {
	Line(cx - 22, cy, cx - 10, cy - 13, 2.5f, color, color);
	Line(cx - 22, cy, cx - 10, cy + 13, 2.5f, color, color);
	Line(cx - 10, cy - 13, cx + 22, cy - 13, 2.5f, color, color);
	Line(cx - 10, cy + 13, cx + 22, cy + 13, 2.5f, color, color);
	Line(cx + 22, cy - 13, cx + 22, cy + 13, 2.5f, color, color);
	Line(cx, cy - 6, cx + 12, cy + 6, 2.5f, color, color);
	Line(cx + 12, cy - 6, cx, cy + 6, 2.5f, color, color);
}

bool HeldKey(const char* label, const OverlayView& view) {
	return (!strcmp(label, "Shift") && view.shift) || (!strcmp(label, "Ctrl") && view.ctrl) ||
		(!strcmp(label, "Alt") && view.alt);
}

void DrawKeyboard(const OverlayView& view) {
	const float cell = 116, rowHeight = 64, gap = 8, split = 20;
	const float width = KEYBOARD_COLUMNS * cell, left = (1920 - width) / 2;
	const float top = 1080 - 72 - KEYBOARD_ROWS * rowHeight - split - 64;
	Shape(Box(left - 28, top - 18, width + 56, KEYBOARD_ROWS * rowHeight + split + 100, 0x80000000, 22));
	Shape(Box(left - 28, top - 28, width + 56, KEYBOARD_ROWS * rowHeight + split + 100, Alpha(SURFACE, 0.96f), 22)
		.Outline(2, LINE));
	overlayKeyX.To(left + view.keyColumn * cell + gap / 2, 26);
	overlayKeyY.To(top + view.keyRow * rowHeight + (view.keyRow >= KEYBOARD_SPECIAL_ROW ? split : 0), 26);
	for (int row = 0; row < KEYBOARD_ROWS; row++)
		for (int column = 0; column < KEYBOARD_COLUMNS; column++) {
			const char* label = OverlayKeyLabel(row, column, view.shift);
			bool special = row >= KEYBOARD_SPECIAL_ROW || strlen(label) > 1;
			bool held = HeldKey(label, view);
			float x = left + column * cell + gap / 2, y = top + row * rowHeight + (row >= KEYBOARD_SPECIAL_ROW ? split : 0);
			Shape(Box(x, y, cell - gap, rowHeight - gap, held ? ACCENT_BG : special ? 0xFF1A1D20 : SURFACE2, 10)
				.Outline(held ? 2.0f : 0.0f, ACCENT));
		}
	Rect(overlayKeyX.value, overlayKeyY.value, cell - gap, rowHeight - gap, ACCENT, 10);
	for (int row = 0; row < KEYBOARD_ROWS; row++)
		for (int column = 0; column < KEYBOARD_COLUMNS; column++) {
			const char* label = OverlayKeyLabel(row, column, view.shift);
			bool on = row == view.keyRow && column == view.keyColumn;
			bool special = row >= KEYBOARD_SPECIAL_ROW || strlen(label) > 1;
			bool held = HeldKey(label, view);
			float x = left + column * cell + gap / 2, y = top + row * rowHeight + (row >= KEYBOARD_SPECIAL_ROW ? split : 0);
			DWORD color = on ? ON_ACCENT : held ? ACCENT : special ? MUTED : TEXT;
			float middle = y + (rowHeight - gap) / 2;
			bool arrow = (unsigned char)label[0] >= 0x80;
			if (!strcmp(label, "Backspace"))
				BackspaceIcon(x + (cell - gap) / 2, middle, color);
			else
				TextMiddle(x, middle, cell - gap, arrow || !special ? LABEL_BOLD : BODY, label, color);
		}
	float lx = left, ly = top + KEYBOARD_ROWS * rowHeight + split + 6;
	static const char* const legend[] = { "A", "Type", "X", "Backspace", "Y", "Space", "LB", "Shift", "RB", "Enter",
		"B", "Close" };
	for (int i = 0; i < 12; i += 2)
		lx = Hint(lx, ly, legend[i], legend[i + 1]) + 36;
}

void DrawCursorHint() {
	struct Item { const char* key; const char* label; };
	static const Item mouseItems[] = {
		{ "A", "Left" }, { "B", "Right" }, { "X", "Middle" }, { "Y", "Keyboard" },
		{ "L3+R3", "Exit mouse" }, { "Hold BACK", "Menu" }
	};
	static const Item cursorItems[] = {
		{ "A", "Click" }, { "B", "Right" }, { "X", "Middle" }, { "Y", "Keyboard" },
		{ "Hold BACK", "Menu" }
	};
	const Item* items = g_mouseMode ? mouseItems : cursorItems;
	const int count = g_mouseMode ? 6 : 5;
	const char* badge = g_mouseMode ? "MOUSE MODE" : "CURSOR MODE";
	const float gap = 24;

	float totalW = 14 + TextWidth(CAPS, badge, 1.0f) + 22;
	for (int i = 0; i < count; i++) {
		totalW += HintWidth(items[i].key, items[i].label);
		if (i + 1 < count)
			totalW += gap;
	}
	const float pw = totalW + 52, ph = 56;
	const float px = (1920 - pw) * 0.5f, py = 978;
	Shape(Box(px, py + 8, pw, ph, 0x80000000, ph * 0.5f));
	Shape(Box(px, py, pw, ph, 0, ph * 0.5f).Vertical(Alpha(SURFACE, 0.94f), Alpha(BG, 0.96f))
		.Outline(1.5f, Alpha(LINE, 0.9f)));

	float x = px + 26;
	Circle(x + 4, py + ph * 0.5f, 4.0f, ACCENT);
	x = Text(x + 14, py + 19, CAPS, badge, ACCENT, 1.0f);
	Rect(x + 10, py + 16, 1.5f, 24, Alpha(LINE, 0.9f));
	x += 22;
	for (int i = 0; i < count; i++) {
		x = Hint(x, py + 11, items[i].key, items[i].label);
		if (i + 1 < count)
			x += gap;
	}
}

// The start tip: how to open the menu, closing on its own
#if GFN_DEVELOPER_OPTIONS
// Developer option: both sticks clicked together save the next frame as a PNG in game:\screenshots on the USB drive
volatile bool screenshotWanted;
DWORD screenshotAt;
char screenshotName[64];

void SaveScreenshot() {
	CreateDirectoryA("game:\\screenshots", NULL);
	char path[96];
	for (int i = 1; i < 10000; i++) {
		sprintf(path, "game:\\screenshots\\XLuna-%04d.png", i);
		if (GetFileAttributesA(path) == (DWORD)-1)    // no such file yet
			break;
	}
	device->BlockUntilIdle();
	D3DTexture* front = nullptr;
	DWORD start = Ms();
	HRESULT hr = device->GetFrontBuffer(&front);
	if (SUCCEEDED(hr)) {
		// The front buffer is tiled and little-endian, which D3DX saves with its bytes swapped (red and green
		// exchanged, blue lost), so it is copied into a plain linear texture first
		D3DSURFACE_DESC desc;
		front->GetLevelDesc(0, &desc);
		D3DTexture* copy = nullptr;
		hr = device->CreateTexture(desc.Width, desc.Height, 1, 0, D3DFMT_LIN_X8R8G8B8, 0, &copy, nullptr);
		D3DLOCKED_RECT src, dst;
		if (SUCCEEDED(hr) && SUCCEEDED(hr = front->LockRect(0, &src, nullptr, D3DLOCK_READONLY))) {
			copy->LockRect(0, &dst, nullptr, 0);
			bool tiled = XGIsTiledFormat(desc.Format) != 0;
			UINT width = (desc.Width + 31) & ~31;
			const DWORD* from = (const DWORD*)src.pBits;
			for (UINT y = 0; y < desc.Height; y++) {
				DWORD* row = (DWORD*)((BYTE*)dst.pBits + y * dst.Pitch);
				for (UINT x = 0; x < desc.Width; x++) {
					UINT at = tiled ? XGAddress2DTiledOffset(x, y, width, 4) : y * (src.Pitch / 4) + x;
					row[x] = _byteswap_ulong(from[at]) | 0xFF000000;
				}
			}
			copy->UnlockRect(0);
			front->UnlockRect(0);
			hr = D3DXSaveTextureToFileA(path, D3DXIFF_PNG, copy, NULL);
		}
		Log("Screenshot front buffer format 0x%08X%s", (unsigned)desc.Format, XGIsTiledFormat(desc.Format) ? " tiled" : "");
		if (copy)
			copy->Release();
		front->Release();
	}
	Log("Screenshot %s: 0x%08X in %u ms", path, (unsigned)hr, (unsigned)(Ms() - start));
	strcpy(screenshotName, SUCCEEDED(hr) ? strrchr(path, '\\') + 1 : "");
	screenshotAt = Ms();
}

void DrawScreenshotToast() {
	DWORD shown = Ms() - screenshotAt;
	if (!screenshotAt || shown > 2000)
		return;
	float fade = shown > 1600 ? (2000 - shown) / 400.0f : 1;
	SetOpacity(fade);
	const char* text = screenshotName[0] ? screenshotName : "Screenshot failed";
	float w = TextWidth(BODY, text) + 160, x = (1920 - w) / 2, y = 48;
	Shape(Box(x, y, w, 56, Alpha(SURFACE, 0.94f), 28).Outline(2, screenshotName[0] ? ACCENT : LINE));
	TextMiddle(x + 28, y + 28, 90, LABEL, screenshotName[0] ? "SAVED" : "", ACCENT);
	TextMiddle(x + 118, y + 28, w - 146, BODY, text, TEXT);
	SetOpacity(1);
}
#endif

void DrawStartTip() {
	DWORD shown = Ms() - videoSince;
	float fade = shown < 300 ? shown / 300.0f : shown > TIP_MS - 400 ? (TIP_MS - shown) / 400.0f : 1;
	SetOpacity(fade);
	const float w = 640, h = 192;
	const float x = (1920 - w) * 0.5f, y = 1080 - 92 - h + (1 - fade) * 28;

	Shape(Box(x, y + 10, w, h, 0x80000000, 22));
	Shape(Box(x, y, w, h, 0, 22).Vertical(Alpha(SURFACE, 0.96f), Alpha(BG, 0.97f))
		.Outline(1.8f, Alpha(ACCENT, 0.55f)));
	Shape(Box(x + 2, y + 26, 4, h - 52, 0, 2).Vertical(ACCENT, PURPLE));

	Mark(x + 30, y + 26, 42);
	Text(x + 88, y + 28, H2, "Controlli in gioco", TEXT);

	const char* tag = "XLUNA";
	float tw = TextWidth(CHIP, tag, 1.0f) + 28;
	Shape(Box(x + w - 30 - tw, y + 32, tw, 26, ACCENT_BG, 13).Outline(1.2f, Alpha(ACCENT, 0.55f)));
	TextMiddle(x + w - 30 - tw, y + 45, tw, CHIP, tag, ACCENT, 1.0f);

	Rect(x + 88, y + 78, w - 118, 1.5f, Alpha(LINE, 0.85f));

	const float descX = x + 312;
	float ry = y + 94;
	float kx = Text(x + 88, ry + 4, BODY, "Tieni", MUTED) + 8;
	kx = Keycap(kx, ry, 28, "BACK", SURFACE2, Alpha(ACCENT, 0.75f), TEXT);
	Text(kx + 8, ry + 4, BODY, "1.5s", DIM);
	Text(descX, ry + 4, BODY, "Apri menu XLuna", TEXT);

	ry += 40;
	kx = Text(x + 88, ry + 4, BODY, "Premi", MUTED) + 8;
	kx = Keycap(kx, ry, 28, "L3", SURFACE2, Alpha(ACCENT, 0.75f), TEXT);
	kx = Text(kx + 6, ry + 4, BODY, "+", MUTED) + 6;
	Keycap(kx, ry, 28, "R3", SURFACE2, Alpha(ACCENT, 0.75f), TEXT);
	Text(descX, ry + 4, BODY, "Modalita mouse", TEXT);

	float left = 1 - (float)shown / TIP_MS;
	if (left < 0)
		left = 0;
	Rect(x + 24, y + h - 10, w - 48, 3, Alpha(LINE, 0.9f), 2);
	if (left > 0.005f)
		Shape(Box(x + 24, y + h - 10, (w - 48) * left, 3, 0, 2).Horizontal(ACCENT, TEAL));
	SetOpacity(1);
}

// ---- Menu input ----

void FinishMenu(MenuAction action) {
	menuResult.action = action;
	if (action == MENU_PLAY) {
		menuResult.appId = detailGame.appId;
		menuResult.title = detailGame.title;
		menuResult.resume = !runningAppId.empty() && detailGame.appId == runningAppId;
	}
	menuActive = false;
	SetEvent(menuDone);
}

const Game* HeroGame() {
	RefreshMyLibraryGames();
	if (!myListGames.empty())
		return &myListGames[0];
	if (lists[0] && !lists[0]->empty())
		return &(*lists[0])[0];
	return nullptr;
}

Focus detailFrom = FOCUS_CONTENT;

void OpenDetail(const Game& game) {
	detailFrom = (focus == FOCUS_HERO) ? FOCUS_HERO : FOCUS_CONTENT;
	// The running game's page opens on the store it runs from, from any row
	detailGame = haveRunningGame && IsRunning(game) ? runningGame : game;
	focus = FOCUS_DETAIL;
	detailExpanded = false;
	detailBtn = 0;
	detailTab = 0;
	detailSimilarCol = 0;
	detailStore = 0;
	detailOnStore = detailListOpen = false;
	detailListRow = 0;
	detailConfirmEnd = false;
	detailFade.Jump(0);
	detailScroll.Jump(0);
	// Already sharp when the picture came early
	sharpFade.Jump(ImagesGet(CatalogImageUrl(game.hero, SHARP_PICTURE), SHARP_URGENCY) ? 1.0f : 0.0f);
}

// Changes tab; wraps among navbar tabs unless opening TAB_SETTINGS directly
bool SwitchTab(int to) {
	if (to != TAB_SETTINGS)
		to = (to + NAVBAR_TABS) % NAVBAR_TABS;
	if (to == tab)
		return false;
	if (tab < NAVBAR_TABS && to == TAB_SETTINGS)
		lastBrowseTab = tab;
	tab = to;
	contentFade.Jump(0);
	ringAlpha.Jump(0);
	ringW.Jump(TILE_W);
	ringH.Jump(TILE_H);
	if (tab == TAB_SETTINGS) {
		settings = SettingsLoad();
		settingsRow = 0;
		SyncServerPingCache(ServerChoice());
		MaybeTriggerInitialServerPing();
	}
	if (tab == TAB_ALL && !allLoaded) {
		FinishMenu(MENU_LOAD_ALL);
		return true;
	}
	if (tab == TAB_ALL) {
		allGenreFocus = allGenreFilter;
		focus = FOCUS_ALL_FILTERS;
	}
	return false;
}

void EnterContent() {
	if (tab == TAB_SETTINGS) {
		focus = FOCUS_CATEGORIES;
		return;
	}
	if (tab == TAB_RECENT || tab == TAB_ALL) {
		if (tab == TAB_ALL && allSidebarOpen) {
			allGenreFocus = allGenreFilter;
			focus = FOCUS_ALL_FILTERS;
			return;
		}
		focus = MatchList(tab) && !Matches(tab).empty()
			? FOCUS_CONTENT : tab == TAB_ALL ? FOCUS_SEARCH : FOCUS_CONTENT;
		return;
	}
	if (HeroGame()) {
		focus = FOCUS_HERO;
		heroBtn = 0;
		return;
	}
	focus = FOCUS_CONTENT;
	const Game* games[HOME_MAX];
	for (int row = 0; row < HOME_ROWS; row++)
		if (HomeRow(row, games)) {
			homeRow = row;
			return;
		}
}

void SaveSettings() {
	if (!SettingsSave(settings))
		Log("Settings: saving failed");
}

void TabsInput(WORD pressed) {
	if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) {
		if (focus == FOCUS_TOP_PROFILE)
			focus = FOCUS_TOP_GEAR;
		else if (focus == FOCUS_TOP_GEAR) {
			focus = FOCUS_TABS;
			SwitchTab(NAVBAR_TABS - 1);
		} else {
			SwitchTab(tab - 1);
		}
		return;
	}
	if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) {
		if (focus == FOCUS_TABS) {
			if (tab < NAVBAR_TABS - 1)
				SwitchTab(tab + 1);
			else
				focus = FOCUS_TOP_GEAR;
		} else if (focus == FOCUS_TOP_GEAR) {
			focus = FOCUS_TOP_PROFILE;
		}
		return;
	}
	if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) {
		EnterContent();
		return;
	}
	if (pressed & XINPUT_GAMEPAD_A) {
		if (focus == FOCUS_TOP_GEAR) {
			SwitchTab(TAB_SETTINGS);
			focus = FOCUS_CATEGORIES;
		} else if (focus == FOCUS_TOP_PROFILE) {
			FinishMenu(MENU_SWITCH_PROFILE);
		} else {
			EnterContent();
		}
	}
}

void SettingsInput(WORD pressed) {
	if (focus == FOCUS_CATEGORIES) {
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			settingsCategory = (settingsCategory + SETTINGS_CATEGORIES - 1) % SETTINGS_CATEGORIES;
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			settingsCategory = (settingsCategory + 1) % SETTINGS_CATEGORIES;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
			tab = lastBrowseTab < NAVBAR_TABS ? lastBrowseTab : TAB_HOME;
			focus = FOCUS_TOP_GEAR;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			focus = FOCUS_ROWS;
		if (pressed & XINPUT_GAMEPAD_A) {
			focus = FOCUS_ROWS;
			for (int i = 0; i < SETTINGS_ROWS; i++)
				if (CategoryOf(SETTINGS_ROW_IDS[i]) == settingsCategory) {
					settingsRow = i;
					break;
				}
			if (settingsCategory == 0)
				MaybeTriggerInitialServerPing();
		}
		if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && focus == FOCUS_ROWS) {
			for (int i = 0; i < SETTINGS_ROWS; i++)
				if (CategoryOf(SETTINGS_ROW_IDS[i]) == settingsCategory) {
					settingsRow = i;
					break;
				}
		}
		if (pressed & XINPUT_GAMEPAD_B) {
			tab = lastBrowseTab < NAVBAR_TABS ? lastBrowseTab : TAB_HOME;
			focus = FOCUS_TABS;
		}
		return;
	}
	// In a category: up and down stay inside it
	if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN)) {
		int step = (pressed & XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
		int i = settingsRow;
		do {
			i = (i + step + SETTINGS_ROWS) % SETTINGS_ROWS;
		} while (CategoryOf(SETTINGS_ROW_IDS[i]) != settingsCategory);
		settingsRow = i;
		if (SETTINGS_ROW_IDS[settingsRow] == ROW_SERVER || SETTINGS_ROW_IDS[settingsRow] == ROW_PING)
			MaybeTriggerInitialServerPing();
	}
	SettingsRowId row = SETTINGS_ROW_IDS[settingsRow];
	int step = (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) ? 1 : (pressed & XINPUT_GAMEPAD_DPAD_LEFT) ? -1 : 0;
	if ((pressed & XINPUT_GAMEPAD_A) && (row < ROW_BENCHMARK || row == ROW_SCREENSHOTS || row == ROW_LANGUAGE))
		step = 1;
	if (step) {
		switch (row) {
		case ROW_RESOLUTION: settings.resolution = (settings.resolution + step + RESOLUTION_COUNT) % RESOLUTION_COUNT; break;
		case ROW_FPS: settings.fps = settings.fps == 60 ? 30 : 60; break;
		case ROW_BITRATE: {
			int at = 0;
			for (int i = 0; i < BITRATE_CHOICE_COUNT; i++)
				if (BITRATE_CHOICES[i] == settings.maxKbps)
					at = i;
			settings.maxKbps = BITRATE_CHOICES[(at + step + BITRATE_CHOICE_COUNT) % BITRATE_CHOICE_COUNT];
			break;
		}
		case ROW_DEBLOCKING: {
			// Steps Auto, On, Off
			static const int order[3] = { DEBLOCK_AUTO, DEBLOCK_ON, DEBLOCK_OFF };
			int at = 0;
			for (int i = 0; i < 3; i++)
				if (order[i] == settings.deblocking)
					at = i;
			settings.deblocking = order[(at + step + 3) % 3];
			break;
		}
		case ROW_THREADS:
			settings.decodeThreads = (settings.decodeThreads - 1 + step + MAX_DECODE_THREAD_CHOICE) %
				MAX_DECODE_THREAD_CHOICE + 1;
			break;
		case ROW_SERVER: {
			// Steps Auto, then the regions by name
			EnterCriticalSection(&stateLock);
			std::vector<std::string> choices(1, std::string());
			choices.insert(choices.end(), servers.begin(), servers.end());
			std::string provider = serversOf;
			LeaveCriticalSection(&stateLock);
			std::string current = ServerChoice();
			int at = 0;
			for (int i = 0; i < (int)choices.size(); i++)
				if (choices[i] == current)
					at = i;
			int n = (int)choices.size();
			settings.server = choices[(at + step + n) % n];
			settings.serverProvider = settings.server.empty() ? std::string() : provider;
			SaveSettings();
			RequestServerPing(settings.server);
			break;
		}
		case ROW_PING:
			break;
		case ROW_RECORD: settings.record = !settings.record; break;
		case ROW_SCREENSHOTS: settings.screenshots = !settings.screenshots; break;
		case ROW_LANGUAGE: {
			static const char* const languages[] = { "en", "pt", "es", "pl", "it", "de" };
			int at = 0;
			for (int i = 0; i < 6; i++)
				if (settings.language == languages[i])
					at = i;
			settings.language = languages[(at + step + 6) % 6];
			SaveSettings();
			break;
		}
		default: break;
		}
	}
	if ((pressed & XINPUT_GAMEPAD_A) && (row == ROW_SERVER || row == ROW_PING)) {
		RequestServerPing(ServerChoice());
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_A) && row == ROW_BENCHMARK) {
		SaveSettings();
		focus = FOCUS_CATEGORIES;
		FinishMenu(MENU_BENCHMARK);
		return;
	}
	if (row == ROW_LOGGING && (step || (pressed & XINPUT_GAMEPAD_A)))
		settings.detailedLog = !settings.detailedLog;
	if (row == ROW_TRAILER_PREVIEWS && (step || (pressed & XINPUT_GAMEPAD_A)))
		settings.trailerPreviews = !settings.trailerPreviews;
	// Only with an address in settings.txt; the next request already uses the change
	if (row == ROW_PROXY && (step || (pressed & XINPUT_GAMEPAD_A)) && (settings.useProxy || !settings.proxy.empty())) {
		settings.useProxy = !settings.useProxy;
		std::string error;
		SettingsApplyProxy(settings, error);
	}
	if (row == ROW_UPDATE_CHECK && (step || (pressed & XINPUT_GAMEPAD_A))) {
		settings.checkUpdates = !settings.checkUpdates;
		if (settings.checkUpdates)
			UpdateCheckStart();
	}
	// Nothing installs without this question being answered
	if ((pressed & XINPUT_GAMEPAD_A) && row == ROW_UPDATE && settings.checkUpdates && UpdateInstallable()) {
		SaveSettings();
		updateRow = 0;
		focus = FOCUS_UPDATE;
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_A) && row == ROW_SIGN_OUT) {
		focus = FOCUS_CATEGORIES;
		FinishMenu(MENU_SIGN_OUT);
		return;
	}
	// The menu comes back on this row with the result in its note
	if ((pressed & XINPUT_GAMEPAD_A) && row == ROW_SYNC) {
		SaveSettings();
		FinishMenu(MENU_SYNC);
		return;
	}
	if (pressed & XINPUT_GAMEPAD_B) {
		SaveSettings();
		focus = FOCUS_CATEGORIES;
	}
}

void KeyboardInput(int tabIdx, WORD pressed) {
	if (pressed & XINPUT_GAMEPAD_DPAD_UP)
		keyRow = (keyRow + 4) % 5;
	if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
		keyRow = (keyRow + 1) % 5;
	if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) {
		if (keyRow == 4)
			keyColumn = keyColumn < 4 ? 7 : keyColumn < 7 ? 0 : 4;
		else
			keyColumn = (keyColumn + 9) % 10;
	}
	if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) {
		if (keyRow == 4)
			keyColumn = keyColumn < 4 ? 4 : keyColumn < 7 ? 7 : 0;
		else
			keyColumn = (keyColumn + 1) % 10;
	}
	bool done = (pressed & XINPUT_GAMEPAD_B) != 0;
	bool onSpace = keyRow == 4 && keyColumn < 4, onDelete = keyRow == 4 && keyColumn >= 4 && keyColumn < 7;
	if ((pressed & XINPUT_GAMEPAD_X) || ((pressed & XINPUT_GAMEPAD_A) && onDelete)) {
		if (!query[tabIdx].empty())
			query[tabIdx].erase(query[tabIdx].size() - 1);
	} else if ((pressed & XINPUT_GAMEPAD_Y) || ((pressed & XINPUT_GAMEPAD_A) && onSpace)) {
		if (!query[tabIdx].empty() && query[tabIdx].size() < 40)
			query[tabIdx] += ' ';
	} else if (pressed & XINPUT_GAMEPAD_A) {
		if (keyRow == 4)
			done = true;
		else if (query[tabIdx].size() < 40)
			query[tabIdx] += SEARCH_KEYS[keyRow][keyColumn];
	}
	if (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y))
		selected[tabIdx] = 0;
	if (done)
		focus = FOCUS_SEARCH;
}

void GridInput(int tabIdx, WORD pressed) {
	const std::vector<int>& found = Matches(tabIdx);
	int count = (int)found.size();
	int& sel = selected[tabIdx];
	if (tabIdx == TAB_ALL && focus == FOCUS_ALL_FILTERS) {
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			allGenreFocus = (allGenreFocus + ALL_GAMES_GENRE_COUNT - 1) % ALL_GAMES_GENRE_COUNT;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			allGenreFocus = (allGenreFocus + 1) % ALL_GAMES_GENRE_COUNT;
		if (pressed & XINPUT_GAMEPAD_A) {
			allGenreFilter = allGenreFocus;
			selected[tabIdx] = 0;
			if (!Matches(tabIdx).empty())
				focus = FOCUS_CONTENT;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			focus = count ? FOCUS_CONTENT : FOCUS_SEARCH;
		if (pressed & XINPUT_GAMEPAD_B)
			focus = FOCUS_TABS;
		return;
	}
	if (focus == FOCUS_SEARCH) {
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			focus = tabIdx == TAB_ALL && allSidebarOpen ? FOCUS_ALL_FILTERS : FOCUS_TABS;
		if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && count)
			focus = FOCUS_CONTENT;
		if (pressed & XINPUT_GAMEPAD_A)
			focus = FOCUS_KEYBOARD;
		return;
	}
	if (!count) {
		if (tabIdx == TAB_ALL)
			focus = allSidebarOpen ? FOCUS_ALL_FILTERS : FOCUS_SEARCH;
		else if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			focus = FOCUS_TABS;
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && tabIdx == TAB_ALL && allSidebarOpen && sel % COLUMNS == 0)
		focus = FOCUS_ALL_FILTERS;
	else if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
		sel = sel == 0 ? count - 1 : sel - 1;
	if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
		sel = sel == count - 1 ? 0 : sel + 1;
	if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
		if (sel >= COLUMNS)
			sel -= COLUMNS;
		else
			focus = tabIdx == TAB_ALL ? FOCUS_SEARCH : FOCUS_TABS;
	}
	if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) {
		if (sel + COLUMNS < count)
			sel += COLUMNS;
		else if (sel / COLUMNS != (count - 1) / COLUMNS)
			sel = count - 1;    // the last row is shorter
	}
	if (pressed & PAGE_UP)
		sel = sel >= 2 * COLUMNS ? sel - 2 * COLUMNS : sel % COLUMNS;
	if (pressed & PAGE_DOWN)
		sel = sel + 2 * COLUMNS < count ? sel + 2 * COLUMNS : count - 1;
	if (pressed & XINPUT_GAMEPAD_A)
		OpenDetail((*MatchList(tabIdx))[found[sel]]);
}

void HomeInput(WORD pressed) {
	if (focus == FOCUS_HERO) {
		if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
			heroBtn ^= 1;
		else if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			focus = FOCUS_TABS;
		else if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) {
			const Game* games[HOME_MAX];
			for (int row = 0; row < HOME_ROWS; row++) {
				if (HomeRow(row, games)) {
					homeRow = row;
					focus = FOCUS_CONTENT;
					return;
				}
			}
		} else if (pressed & XINPUT_GAMEPAD_A) {
			const Game* hg = HeroGame();
			if (hg) {
				OpenDetail(*hg);
				if (heroBtn == 0) {
					if (haveRunningGame && detailGame.appId != runningAppId) {
						detailConfirmEnd = true;
						detailConfirmRow = 0;
					} else {
						FinishMenu(MENU_PLAY);
					}
				}
			}
		}
		return;
	}
	const Game* games[HOME_MAX];
	int n = HomeRow(homeRow, games);
	if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN)) {
		int step = (pressed & XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
		int row = homeRow;
		const Game* other[HOME_MAX];
		while (true) {
			row += step;
			if (row < 0) {
				if (HeroGame()) {
					focus = FOCUS_HERO;
					heroBtn = 0;
				} else {
					focus = FOCUS_TABS;
				}
				return;
			}
			if (row >= HOME_ROWS)
				return;
			if (HomeRow(row, other))
				break;
		}
		homeRow = row;
		n = HomeRow(homeRow, games);
	}
	int& column = homeColumn[homeRow];
	if (column >= n)
		column = n ? n - 1 : 0;
	if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && column > 0)
		column--;
	if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && column + 1 < n)
		column++;
	if ((pressed & XINPUT_GAMEPAD_A) && n)
		OpenDetail(*games[column]);
}

void CatalogInput(WORD pressed) {
	RefreshCatalogShelves();
	std::vector<const Game*> games;
	const char* titleOut = nullptr;
	int n = CatalogRow(catalogRow, games, titleOut);
	if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN)) {
		int step = (pressed & XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
		int row = catalogRow;
		std::vector<const Game*> other;
		const char* otherTitle = nullptr;
		while (true) {
			row += step;
			if (row < 0) {
				focus = FOCUS_TABS;
				return;
			}
			if (row >= (int)catalogShelves.size())
				return;
			if (CatalogRow(row, other, otherTitle))
				break;
		}
		catalogRow = row;
		n = CatalogRow(catalogRow, games, titleOut);
	}
	int& column = catalogColumn[catalogRow];
	if (column >= n)
		column = n ? n - 1 : 0;
	if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && column > 0)
		column--;
	if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && column + 1 < n)
		column++;
	if ((pressed & XINPUT_GAMEPAD_A) && n)
		OpenDetail(*games[column]);
}

void BrowseInput(WORD pressed) {
	if (focus == FOCUS_TRAILER) {
		if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			TrailerStop();
			focus = FOCUS_DETAIL;
			detailTab = 1;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_A) {
			std::string error;
			TrailerState state = TrailerGetState(error);
			if (state == TRAILER_FINISHED || state == TRAILER_FAILED || state == TRAILER_IDLE)
				TrailerStart(detailGame.trailerUrl.empty() ? detailGame.trailerHlsUrl : detailGame.trailerUrl);
			else if (state == TRAILER_PLAYING || state == TRAILER_PAUSED)
				TrailerTogglePause();
		}
		return;
	}
	if (focus == FOCUS_UPDATE) {
		if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
			updateRow ^= 1;
		if (pressed & XINPUT_GAMEPAD_A) {
			focus = FOCUS_ROWS;
			if (updateRow == 1) {
				focus = FOCUS_CATEGORIES;
				FinishMenu(MENU_UPDATE);
			}
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			focus = FOCUS_ROWS;
		}
		return;
	}
	if (focus == FOCUS_QUIT) {
		if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
			quitRow ^= 1;
		if (pressed & XINPUT_GAMEPAD_A) {
			focus = quitFrom;
			if (quitRow == 1)
				FinishMenu(MENU_QUIT);
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			focus = quitFrom;
		}
		return;
	}
	if (focus == FOCUS_DETAIL_SIMILAR) {
		const Game* sim[8];
		int simCount = CollectSimilarGames(detailGame, sim, 8);
		if (simCount <= 0) {
			focus = FOCUS_DETAIL;
			return;
		}
		if (detailSimilarCol >= simCount)
			detailSimilarCol = simCount - 1;
		if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && detailSimilarCol > 0)
			detailSimilarCol--;
		else if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && detailSimilarCol + 1 < simCount)
			detailSimilarCol++;
		else if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK))
			focus = FOCUS_DETAIL;
		else if (pressed & XINPUT_GAMEPAD_A)
			OpenDetail(*sim[detailSimilarCol]);
		else if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
			detailTab = (detailTab + 2) % 3;
		else if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
			detailTab = (detailTab + 1) % 3;
		return;
	}
	if (focus == FOCUS_DETAIL) {
		if (detailConfirmEnd) {
			if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
				detailConfirmRow ^= 1;
			if (pressed & XINPUT_GAMEPAD_A) {
				detailConfirmEnd = false;
				if (detailConfirmRow == 1)
					FinishMenu(MENU_PLAY);
			} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
				detailConfirmEnd = false;
			}
			return;
		}
		if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) {
			detailTab = (detailTab + 2) % 3;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) {
			detailTab = (detailTab + 1) % 3;
			return;
		}
		if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && detailBtn > 0)
			detailBtn--;
		else if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && detailBtn < 2)
			detailBtn++;
		else if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) {
			if (detailTab == 1 && (!detailGame.trailerUrl.empty() || !detailGame.trailerHlsUrl.empty())) {
				focus = FOCUS_TRAILER;
			} else if (detailTab != 1) {
				const Game* sim[8];
				if (CollectSimilarGames(detailGame, sim, 8) > 0) {
					detailSimilarCol = 0;
					focus = FOCUS_DETAIL_SIMILAR;
				}
			}
		} else if (pressed & XINPUT_GAMEPAD_A) {
			if (detailBtn == 0) {
				if (haveRunningGame && detailGame.appId != runningAppId) {
					detailConfirmEnd = true;
					detailConfirmRow = 0;
				} else {
					FinishMenu(MENU_PLAY);
				}
			} else if (detailBtn == 1) {
				ToggleIdIn(myListIds, detailGame.appId);
			} else if (detailBtn == 2) {
				ToggleIdIn(ratedIds, detailGame.appId);
			}
		} else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			focus = detailFrom;
		}
		return;
	}
	if (focus == FOCUS_KEYBOARD) {
		KeyboardInput(tab, pressed);
		return;
	}
	if (tab == TAB_ALL && (pressed & XINPUT_GAMEPAD_X) && focus != FOCUS_KEYBOARD) {
		allSidebarOpen = !allSidebarOpen;
		if (allSidebarOpen) {
			allGenreFocus = allGenreFilter;
			focus = FOCUS_ALL_FILTERS;
		} else if (Matches(TAB_ALL).empty()) {
			focus = FOCUS_SEARCH;
		} else if (focus == FOCUS_ALL_FILTERS) {
			focus = FOCUS_CONTENT;
		}
		return;
	}
	// LB and RB change navbar tabs from anywhere, START opens Settings, Back asks about quitting
	if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) {
		if (tab == TAB_SETTINGS) {
			if (focus == FOCUS_ROWS)
				SaveSettings();
			int step = (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1;
			settingsCategory = (settingsCategory + step + SETTINGS_CATEGORIES) % SETTINGS_CATEGORIES;
			focus = FOCUS_CATEGORIES;
			return;
		}
		if (focus == FOCUS_ROWS)
			SaveSettings();
		focus = FOCUS_TABS;
		int base = tab < NAVBAR_TABS ? tab : lastBrowseTab;
		SwitchTab(base + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1));
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_Y) && tab == TAB_ALL) {
		if (focus == FOCUS_ROWS)
			SaveSettings();
		focus = FOCUS_KEYBOARD;
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_START) && tab != TAB_SETTINGS) {
		SwitchTab(TAB_SETTINGS);
		focus = FOCUS_CATEGORIES;
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_BACK) && focus != FOCUS_ROWS && focus != FOCUS_CATEGORIES) {
		quitFrom = focus;
		quitRow = 0;
		focus = FOCUS_QUIT;
		return;
	}
	if (focus == FOCUS_TABS || focus == FOCUS_TOP_GEAR || focus == FOCUS_TOP_PROFILE) {
		TabsInput(pressed);
	} else if (focus == FOCUS_CATEGORIES || focus == FOCUS_ROWS) {
		SettingsInput(pressed);
	} else if (focus == FOCUS_ALL_FILTERS) {
		GridInput(TAB_ALL, pressed);
	} else if (tab == TAB_HOME) {
		HomeInput(pressed);
	} else if ((tab == TAB_RECENT || tab == TAB_ALL) && lists[TabToList(tab)]) {
		if ((pressed & XINPUT_GAMEPAD_B) && focus == FOCUS_SEARCH && !query[tab].empty())
			query[tab].clear();
		else
			GridInput(tab, pressed);
	}
}

}  // namespace

bool UiInit() {
	settings = SettingsLoad();
	InitializeCriticalSection(&stateLock);
	menuDone = CreateEvent(NULL, FALSE, FALSE, NULL);
	Direct3D* d3d = Direct3DCreate9(D3D_SDK_VERSION);
	if (!d3d)
		return false;
	// A 1080p back buffer when the console outputs 1080, else 720p; the UI scales from its 1920x1080 layout
	XVIDEO_MODE mode;
	XGetVideoMode(&mode);
	if (mode.fIsHiDef && mode.dwDisplayHeight >= 1080) {
		backWidth = 1920;
		backHeight = 1080;
	}
	D3DPRESENT_PARAMETERS pp;
	ZeroMemory(&pp, sizeof(pp));
	pp.BackBufferWidth = backWidth;
	pp.BackBufferHeight = backHeight;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.BackBufferCount = 1;
	pp.MultiSampleType = D3DMULTISAMPLE_NONE;
	pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
	if (FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device)))
		return false;
	Log("Display: %ux%u output, %dx%d back buffer", mode.dwDisplayWidth, mode.dwDisplayHeight, backWidth, backHeight);

	static const D3DVERTEXELEMENT9 elements[] = {
		{ 0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		D3DDECL_END()
	};
	if (FAILED(device->CreateVertexDeclaration(elements, &declaration)))
		return false;
	ID3DXBuffer* code = Compile(vsSource, "vs_3_0");
	if (!code || FAILED(device->CreateVertexShader((const DWORD*)code->GetBufferPointer(), &vertexShader)))
		return false;
	code->Release();
	code = Compile(yuvSource, "ps_3_0");
	if (!code || FAILED(device->CreatePixelShader((const DWORD*)code->GetBufferPointer(), &yuvShader)))
		return false;
	code->Release();
	if (!Draw::Init(device))
		return false;
	ImagesInit(device);

	// Upload embedded XLuna brand icon (from docs/images/icon-512-new.png)
	if (SUCCEEDED(device->CreateTexture(XLUNA_LOGO_SIZE, XLUNA_LOGO_SIZE, 1, 0, D3DFMT_LIN_A8R8G8B8, 0,
		&logoTexture, nullptr))) {
		D3DLOCKED_RECT locked;
		if (SUCCEEDED(logoTexture->LockRect(0, &locked, nullptr, 0))) {
			for (int y = 0; y < XLUNA_LOGO_SIZE; y++) {
				DWORD* row = (DWORD*)((BYTE*)locked.pBits + y * locked.Pitch);
				for (int x = 0; x < XLUNA_LOGO_SIZE; x++) {
					int idx = (y * XLUNA_LOGO_SIZE + x) * 4;
					DWORD r = XLUNA_LOGO_RGBA[idx];
					DWORD g = XLUNA_LOGO_RGBA[idx + 1];
					DWORD b = XLUNA_LOGO_RGBA[idx + 2];
					DWORD a = XLUNA_LOGO_RGBA[idx + 3];
					row[x] = (a << 24) | (r << 16) | (g << 8) | b;
				}
			}
			logoTexture->UnlockRect(0);
		}
	}

	device->SetRenderState(D3DRS_HALFPIXELOFFSET, TRUE);
	device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	device->SetRenderState(D3DRS_ZENABLE, FALSE);
	device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	return true;
}

namespace {

void CopyPlane(D3DTexture* texture, const unsigned char* source, int pitch, int width, int height) {
	D3DLOCKED_RECT locked;
	if (FAILED(texture->LockRect(0, &locked, nullptr, 0)))
		return;
	for (int y = 0; y < height; y++)
		memcpy((BYTE*)locked.pBits + y * locked.Pitch, source + y * pitch, width);
	texture->UnlockRect(0);
}

// Uploads the newest decoded picture when there is one, returns false while there's no video yet
bool UploadVideo() {
	VideoFrame frame;
	if (!VideoLockFrame(frame, videoNumber))
		return videoSet >= 0;
	if (frame.width != videoWidth || frame.height != videoHeight) {
		for (int set = 0; set < 2; set++)
			for (int plane = 0; plane < 3; plane++) {
				if (videoTextures[set][plane])
					videoTextures[set][plane]->Release();
				int divisor = plane ? 2 : 1;
				device->CreateTexture(frame.width / divisor, frame.height / divisor, 1, 0, D3DFMT_LIN_L8, 0,
					&videoTextures[set][plane], nullptr);
			}
		videoWidth = frame.width;
		videoHeight = frame.height;
		videoSet = -1;
		videoNumber = 0;
	}
	if (frame.number != videoNumber) {
		int set = videoSet < 0 ? 0 : videoSet ^ 1;
		for (int plane = 0; plane < 3; plane++) {
			int divisor = plane ? 2 : 1;
			if (videoTextures[set][plane])
				CopyPlane(videoTextures[set][plane], frame.planes[plane], frame.pitches[plane], frame.width / divisor,
					frame.height / divisor);
		}
		videoSet = set;
		videoNumber = frame.number;
		videoFullRange = frame.fullRange;
		videoBt601 = frame.bt601;
	}
	VideoUnlockFrame();
	return videoSet >= 0;
}

bool UploadTrailer() {
	TrailerFrame frame;
	if (!TrailerLockFrame(frame))
		return trailerSet >= 0;
	if (frame.width != trailerWidth || frame.height != trailerHeight) {
		Log("Trailer UI: allocating YUV textures (%dx%d)", frame.width, frame.height);
		LogFlush();
		for (int set = 0; set < 2; set++)
			for (int plane = 0; plane < 3; plane++) {
				if (trailerTextures[set][plane])
					trailerTextures[set][plane]->Release();
				int divisor = plane ? 2 : 1;
				if (FAILED(device->CreateTexture(frame.width / divisor, frame.height / divisor, 1, 0,
					D3DFMT_LIN_L8, 0, &trailerTextures[set][plane], nullptr))) {
					trailerTextures[set][plane] = nullptr;
					TrailerUnlockFrame();
					trailerSet = -1;
					return false;
				}
			}
		trailerWidth = frame.width;
		trailerHeight = frame.height;
		trailerSet = -1;
		trailerNumber = 0;
		Log("Trailer UI: YUV textures allocated");
		LogFlush();
	}
	if (frame.number != trailerNumber) {
		int set = trailerSet < 0 ? 0 : trailerSet ^ 1;
		for (int plane = 0; plane < 3; plane++) {
			int divisor = plane ? 2 : 1;
			CopyPlane(trailerTextures[set][plane], frame.planes[plane], frame.pitches[plane],
				frame.width / divisor, frame.height / divisor);
		}
		trailerSet = set;
		trailerNumber = frame.number;
		trailerFullRange = frame.fullRange;
		trailerBt601 = frame.bt601;
		if (!trailerUploadLogged) {
			Log("Trailer UI: first decoded frame uploaded");
			LogFlush();
			trailerUploadLogged = true;
		}
	}
	TrailerUnlockFrame();
	return trailerSet >= 0;
}

void SetSampling(int sampler, D3DTEXTUREFILTERTYPE filter) {
	device->SetSamplerState(sampler, D3DSAMP_MINFILTER, filter);
	device->SetSamplerState(sampler, D3DSAMP_MAGFILTER, filter);
	device->SetSamplerState(sampler, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
	device->SetSamplerState(sampler, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
	device->SetSamplerState(sampler, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}

void ResetTrailerUpload() {
	trailerSet = -1;
	trailerNumber = 0;
	trailerUploadLogged = false;
}

bool TrailerPreviewIs(TrailerPreviewKind kind, const Game& game) {
	return trailerPreviewStarted && trailerPreviewKind == kind && trailerPreviewGame == game.appId;
}

void DrawYuvRect(float x, float y, float w, float h, D3DTexture* textures[3], bool fullRange, bool bt601) {
	if (!textures || !textures[0] || !textures[1] || !textures[2] || w <= 0 || h <= 0)
		return;
	Draw::FlushNow();
	float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
	if (trailerWidth > 0 && trailerHeight > 0) {
		float sourceAspect = (float)trailerWidth / trailerHeight;
		float targetAspect = w / h;
		if (sourceAspect > targetAspect) {
			float visible = targetAspect / sourceAspect;
			u0 = (1 - visible) * 0.5f;
			u1 = 1 - u0;
		} else {
			float visible = sourceAspect / targetAspect;
			v0 = (1 - visible) * 0.5f;
			v1 = 1 - v0;
		}
	}
	float left = x / 1920.0f * 2 - 1;
	float right = (x + w) / 1920.0f * 2 - 1;
	float top = 1 - y / 1080.0f * 2;
	float bottom = 1 - (y + h) / 1080.0f * 2;
	Vertex quad[4] = {
		{ left, top, u0, v0 }, { right, top, u1, v0 }, { left, bottom, u0, v1 }, { right, bottom, u1, v1 },
	};
	videoFullRange = fullRange;
	videoBt601 = bt601;
	device->SetVertexDeclaration(declaration);
	device->SetVertexShader(vertexShader);
	device->SetPixelShader(yuvShader);
	SetYuvConstants();
	for (int plane = 0; plane < 3; plane++) {
		SetSampling(plane, D3DTEXF_LINEAR);
		device->SetTexture(plane, textures[plane]);
	}
	device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
	for (int plane = 0; plane < 3; plane++)
		device->SetTexture(plane, nullptr);
}

void DrawYuv(D3DTexture* textures[3], bool fullRange, bool bt601) {
	Vertex quad[4] = {
		{ -1, 1, 0, 0 }, { 1, 1, 1, 0 }, { -1, -1, 0, 1 }, { 1, -1, 1, 1 },
	};
	videoFullRange = fullRange;
	videoBt601 = bt601;
	device->SetVertexDeclaration(declaration);
	device->SetVertexShader(vertexShader);
	device->SetPixelShader(yuvShader);
	SetYuvConstants();
	for (int plane = 0; plane < 3; plane++) {
		SetSampling(plane, D3DTEXF_LINEAR);
		device->SetTexture(plane, textures[plane]);
	}
	device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
	for (int plane = 1; plane < 3; plane++)
		device->SetTexture(plane, nullptr);
}

void DrawTrailerScreen() {
	std::string error;
	TrailerState state = TrailerGetState(error);
	Shape(Box(0, 824, 1920, 256, 0).Vertical(0x00000000, Alpha(BG, 0.96f)));
	Text(96, 874, CAPS, UiText("TRAILER", settings.language.c_str()), ACCENT, 2.5f);
	Text(96, 914, H2, Fit(H2, detailGame.title, 1100).c_str(), TEXT);
	const char* statusText = "Caricamento trailer...";
	if (state == TRAILER_PLAYING) statusText = "Riproduzione in corso";
	else if (state == TRAILER_PAUSED) statusText = "In pausa";
	else if (state == TRAILER_FINISHED) statusText = "Trailer terminato - premi A per riprodurlo di nuovo";
	else if (state == TRAILER_FAILED) statusText = error.empty() ? "Impossibile riprodurre il trailer" : error.c_str();
	Text(96, 968, BODY, Fit(BODY, statusText, 1200).c_str(), state == TRAILER_FAILED ? DANGER : MUTED);
	TextRight(1824, 1024, SMALL, "A  Pausa / riprendi     B  Chiudi", TEXT);
}

void UpdateTrailerPreview() {
	TrailerPreviewKind wantedKind = PREVIEW_NONE;
	const Game* wantedGame = nullptr;
	if (menuActive && focus == FOCUS_DETAIL) {
		wantedKind = PREVIEW_DETAIL;
		wantedGame = &detailGame;
	} else if (menuActive && tab == TAB_HOME && focus == FOCUS_CONTENT) {
		const Game* row[HOME_MAX];
		int count = HomeRow(homeRow, row);
		if (count > 0) {
			int column = homeColumn[homeRow] < count ? homeColumn[homeRow] : count - 1;
			wantedKind = PREVIEW_HOME_CARD;
			wantedGame = row[column];
		}
	} else if (menuActive && tab == TAB_HOME &&
		(focus == FOCUS_HERO || focus == FOCUS_TABS || focus == FOCUS_TOP_GEAR || focus == FOCUS_TOP_PROFILE)) {
		wantedKind = PREVIEW_HOME_HERO;
		wantedGame = HeroGame();
	}
	if (!settings.trailerPreviews && focus != FOCUS_TRAILER)
		wantedGame = nullptr;
	if (wantedGame && wantedGame->trailerUrl.empty() && wantedGame->trailerHlsUrl.empty())
		wantedGame = nullptr;

	if (focus == FOCUS_TRAILER) {
		if (trailerPreviewKind != PREVIEW_NONE) {
			TrailerStop();
			ResetTrailerUpload();
			trailerPreviewKind = PREVIEW_NONE;
			trailerPreviewGame.clear();
			trailerPreviewUrl.clear();
			trailerPreviewFallback.clear();
			trailerPreviewStarted = false;
		}
		return;
	}
	if (!wantedGame) {
		if (trailerPreviewKind != PREVIEW_NONE)
			TrailerStop();
		ResetTrailerUpload();
		trailerPreviewKind = PREVIEW_NONE;
		trailerPreviewGame.clear();
		trailerPreviewUrl.clear();
		trailerPreviewFallback.clear();
		trailerPreviewStarted = false;
		return;
	}
	if (wantedKind != trailerPreviewKind || wantedGame->appId != trailerPreviewGame) {
		if (trailerPreviewKind != PREVIEW_NONE)
			TrailerStop();
		ResetTrailerUpload();
		trailerPreviewKind = wantedKind;
		trailerPreviewGame = wantedGame->appId;
		trailerPreviewUrl = wantedGame->trailerHlsUrl.empty() ? wantedGame->trailerUrl : wantedGame->trailerHlsUrl;
		trailerPreviewFallback = wantedGame->trailerHlsUrl.empty() ? "" : wantedGame->trailerUrl;
		trailerPreviewAt = Ms() + 700;
		trailerPreviewStarted = false;
	}
	if (!trailerPreviewStarted && (LONG)(Ms() - trailerPreviewAt) >= 0) {
		TrailerStart(trailerPreviewUrl, true);
		ResetTrailerUpload();
		trailerPreviewStarted = true;
	} else if (trailerPreviewStarted && !trailerPreviewFallback.empty()) {
		std::string error;
		if (TrailerGetState(error) == TRAILER_FAILED) {
			TrailerStop();
			ResetTrailerUpload();
			trailerPreviewUrl = trailerPreviewFallback;
			trailerPreviewFallback.clear();
			TrailerStart(trailerPreviewUrl, true);
			ResetTrailerUpload();
		}
	}
}

}  // namespace

void UiFrame() {
	static DWORD lastFrame;
	DWORD now = Ms();
	if (lastFrame && videoSet >= 0)
		VideoNoteRender(now - lastFrame);
	dt = lastFrame ? (now - lastFrame) / 1000.0f : 1 / 60.0f;
	if (dt > 0.1f)
		dt = 0.1f;
	lastFrame = now;
	// Textures written now were last drawn two frames ago, wait until the GPU is done with them
	device->BlockUntilIdle();
	UpdateTrailerPreview();
	ImagesFrame();
	bool video = false;
	bool trailerMode = focus == FOCUS_TRAILER;
	bool previewMode = trailerPreviewKind != PREVIEW_NONE && trailerPreviewStarted;
	bool trailerVideo = (trailerMode || previewMode) && UploadTrailer();
	if (g_streaming) {
		video = UploadVideo();
		if (video && !videoSince)
			videoSince = now ? now : 1;
	} else {
		videoSince = 0;
		videoSet = -1;
		videoNumber = 0;
	}

	device->Clear(0, nullptr, D3DCLEAR_TARGET, (video || trailerVideo) ? 0xFF000000 : BG, 1.0f, 0);
	if (video) {
		DrawYuv(videoTextures[videoSet], videoFullRange, videoBt601);
	} else if (trailerVideo) {
		DrawYuv(trailerTextures[trailerSet], trailerFullRange, trailerBt601);
	}

	if (trailerMode) {
		Draw::Begin(backWidth, backHeight);
		DrawTrailerScreen();
		Draw::End();
	} else if (video) {
		OverlayView view = OverlayGetView();
		bool toastActive = false;
#if GFN_DEVELOPER_OPTIONS
		toastActive = screenshotAt && (Ms() - screenshotAt <= 2000);
#endif
		bool anyOverlay = view.menu || view.debugMenu || view.keyboard || view.confirmExit ||
			view.backHoldProgress > 0.01f || CursorHint(view) || StartTip(view) ||
			view.debug.Any() || menuSlide.value <= 0.99f || exitFade.value >= 0.01f;
		if (anyOverlay || toastActive) {
			Draw::Begin(backWidth, backHeight);
			DrawDebugHud(view);
			DrawMenu(view);
			if (view.keyboard)
				DrawKeyboard(view);
			DrawExitConfirm(view);
			DrawBackHoldHint(view);
			if (CursorHint(view))
				DrawCursorHint();
			if (StartTip(view))
				DrawStartTip();
#if GFN_DEVELOPER_OPTIONS
			DrawScreenshotToast();
#endif
			Draw::End();
		}
	} else {
		Draw::Begin(backWidth, backHeight);
		if (menuActive) {
			if (focus == FOCUS_DETAIL || focus == FOCUS_DETAIL_SIMILAR)
				DrawDetail();
			else
				DrawBrowse();
		} else {
			char statusCopy[320], urlCopy[200], codeCopy[32];
			std::vector<std::string> loginsCopy;
			std::vector<ProfileChoice> profilesCopy;
			int choiceCopy, recommendedCopy, profIdxCopy;
			bool picking, pickingProf;
			EnterCriticalSection(&stateLock);
			strcpy(statusCopy, status);
			strcpy(urlCopy, codeUrl);
			strcpy(codeCopy, code);
			loginsCopy = providerNames;
			choiceCopy = providerChoice;
			recommendedCopy = providerRecommended;
			picking = pickingProvider;
			profilesCopy = profileList;
			profIdxCopy = profileChoiceIdx;
			pickingProf = pickingProfile;
			LeaveCriticalSection(&stateLock);
			if (pickingProf)
				DrawProfilePicker(profilesCopy, profIdxCopy);
			else if (picking)
				DrawProviderPicker(loginsCopy, choiceCopy, recommendedCopy);
			else if (codeCopy[0])
				DrawSignIn(urlCopy, codeCopy, statusCopy, loginsCopy, choiceCopy, recommendedCopy);
			else
				DrawStatus(statusCopy);
		}
#if GFN_DEVELOPER_OPTIONS
		DrawScreenshotToast();
#endif
		Draw::End();
	}
	device->Present(nullptr, nullptr, nullptr, nullptr);
#if GFN_DEVELOPER_OPTIONS
	if (screenshotWanted) {
		screenshotWanted = false;
		SaveScreenshot();
	}
#endif
}

void UiScreenshot() {
#if GFN_DEVELOPER_OPTIONS
	// Read when it's pressed: the setting can change in Settings, and a click is rare
	if (SettingsLoad().screenshots)
		screenshotWanted = true;
#endif
}

void UiSetStatus(const char* text) {
	EnterCriticalSection(&stateLock);
	strncpy(status, text, sizeof(status) - 1);
	status[sizeof(status) - 1] = 0;
	LeaveCriticalSection(&stateLock);
}

void UiSetRunning(const std::string& appId) {
	runningAppId = appId;    // read by the render thread only while the menu runs, after this
}

void UiSetPlaying(const char* title) {
	EnterCriticalSection(&stateLock);
	strncpy(playingTitle, title, sizeof(playingTitle) - 1);
	playingTitle[sizeof(playingTitle) - 1] = 0;
	playingSince = Ms();
	LeaveCriticalSection(&stateLock);
}

void UiShowCode(const char* url, const char* text) {
	EnterCriticalSection(&stateLock);
	strncpy(codeUrl, url, sizeof(codeUrl) - 1);
	codeUrl[sizeof(codeUrl) - 1] = 0;
	strncpy(code, text, sizeof(code) - 1);
	code[sizeof(code) - 1] = 0;
	LeaveCriticalSection(&stateLock);
}

std::string UiStoreName(const std::string& store) {
	return StoreName(store);
}

void UiSetServers(const std::string& provider, const std::vector<std::string>& names) {
	EnterCriticalSection(&stateLock);
	serversOf = provider;
	servers = names;
	serverRegions.clear();
	for (size_t i = 0; i < names.size(); i++) {
		ServerRegionInfo info;
		info.name = names[i];
		info.latencyMs = -1;
		serverRegions.push_back(info);
	}
	serverPingFn = nullptr;
	serverPingContext = nullptr;
	serverPingGen++;
	serverPingMs = -1;
	serverPingState = PING_IDLE;
	serverPingTarget.clear();
	LeaveCriticalSection(&stateLock);
}

void UiSetServerRegions(const std::string& provider, const std::vector<ServerRegionInfo>& regions,
	ServerPingCallback pingFn, void* pingContext) {
	EnterCriticalSection(&stateLock);
	serversOf = provider;
	serverRegions = regions;
	servers.clear();
	for (size_t i = 0; i < regions.size(); i++)
		servers.push_back(regions[i].name);
	serverPingFn = pingFn;
	serverPingContext = pingContext;
	serverPingGen++;
	serverPingTarget.clear();
	int best = CachedRegionLatencyLocked(std::string());
	if (best >= 0) {
		serverPingMs = best;
		serverPingState = PING_OK;
	} else {
		serverPingMs = -1;
		serverPingState = PING_IDLE;
	}
	LeaveCriticalSection(&stateLock);
}

void UiSetSyncNote(const std::string& note) {
	EnterCriticalSection(&stateLock);
	syncNote = note;
	LeaveCriticalSection(&stateLock);
}

void UiSetProviders(const std::vector<std::string>& names, int selected, int recommended) {
	EnterCriticalSection(&stateLock);
	providerNames = names;
	providerChoice = selected;
	providerRecommended = recommended;
	LeaveCriticalSection(&stateLock);
}

void UiSetProfiles(const std::vector<ProfileChoice>& profiles, const std::string& selectedId) {
	EnterCriticalSection(&stateLock);
	profileList = profiles;
	activeProfileId = selectedId;
	if (activeProfileId.empty() && !profiles.empty())
		activeProfileId = profiles[0].id;
	LeaveCriticalSection(&stateLock);
}

std::string UiPickProfile(const std::vector<ProfileChoice>& profiles, const std::string& selectedId) {
	if (profiles.empty())
		return std::string();
	EnterCriticalSection(&stateLock);
	profileList = profiles;
	profileChoiceIdx = 0;
	for (size_t i = 0; i < profiles.size(); i++) {
		if (profiles[i].id == selectedId) {
			profileChoiceIdx = (int)i;
			break;
		}
	}
	profilePicked = false;
	pickingProfile = true;
	LeaveCriticalSection(&stateLock);
	while (!profilePicked && !g_quitRequested)
		Sleep(50);
	EnterCriticalSection(&stateLock);
	pickingProfile = false;
	std::string chosen;
	if (profilePicked && profileChoiceIdx >= 0 && profileChoiceIdx < (int)profileList.size()) {
		activeProfileId = profileList[profileChoiceIdx].id;
		chosen = activeProfileId;
	}
	LeaveCriticalSection(&stateLock);
	return chosen;
}

std::string UiCurrentProfileId() {
	EnterCriticalSection(&stateLock);
	std::string id = activeProfileId;
	LeaveCriticalSection(&stateLock);
	return id;
}

int UiPickProvider(const std::vector<std::string>& names, int selected, int recommended) {
	EnterCriticalSection(&stateLock);
	providerNames = names;
	providerChoice = selected;
	providerRecommended = recommended;
	providerPicked = false;
	codeBack = false;
	pickingProvider = true;
	LeaveCriticalSection(&stateLock);
	while (!providerPicked && !g_quitRequested)
		Sleep(50);
	EnterCriticalSection(&stateLock);
	pickingProvider = false;
	int choice = providerPicked ? providerChoice : -1;
	LeaveCriticalSection(&stateLock);
	return choice;
}

bool UiCodeBack() {
	if (!codeBack)
		return false;
	codeBack = false;
	return true;
}

int UiProviderChoice() {
	EnterCriticalSection(&stateLock);
	int choice = providerChoice;
	LeaveCriticalSection(&stateLock);
	return choice;
}

void UiHideCode() {
	EnterCriticalSection(&stateLock);
	code[0] = 0;
	codeUrl[0] = 0;
	LeaveCriticalSection(&stateLock);
}

MenuResult UiChooseGame(const std::vector<Game>* library, const std::vector<Game>* all, bool loaded) {
	settings = SettingsLoad();
	LoadMyLibrary();
	lists[0] = library;
	lists[1] = all;
	catalogShelvesReady = false;
	catalogRow = 0;
	allLoaded = loaded;
	MenuResult result;
	result.resume = false;
	// The running game from the lists, its running store first, so PLAY resumes that one
	haveRunningGame = false;
	for (int l = 0; l < 2 && !haveRunningGame && !runningAppId.empty(); l++)
		for (size_t g = 0; lists[l] && g < lists[l]->size() && !haveRunningGame; g++)
			if (IsRunning((*lists[l])[g])) {
				runningGame = (*lists[l])[g];
				haveRunningGame = true;
			}
	if (!runningAppId.empty() && !haveRunningGame) {
		// Not in the lists (a light catalog, or a game the catalog left out): a plain tile still resumes it
		runningGame = Game();
		runningGame.title = "Your game";
		haveRunningGame = true;
	}
	if (haveRunningGame) {
		runningGame.appId = runningAppId;
		for (size_t s = 0; s < runningGame.stores.size(); s++)
			if (runningGame.stores[s].appId == runningAppId) {
				GameStore store = runningGame.stores[s];
				runningGame.stores.erase(runningGame.stores.begin() + s);
				runningGame.stores.insert(runningGame.stores.begin(), store);
				break;
			}
		if (!runningGame.stores.empty())
			runningGame.store = runningGame.stores[0].store;
	}
	// Home opens on the running game row if one is suspended, otherwise on the Hero banner
	static bool openedOnRunning;
	static bool openedOnHome;
	if (haveRunningGame && !openedOnRunning) {
		openedOnRunning = true;
		openedOnHome = true;
		tab = TAB_HOME;
		focus = FOCUS_CONTENT;
		homeRow = 0;
		homeColumn[0] = 0;
	} else if (!openedOnHome) {
		openedOnHome = true;
		tab = TAB_HOME;
		if (HeroGame()) {
			focus = FOCUS_HERO;
			heroBtn = 0;
		} else {
			focus = FOCUS_CONTENT;
		}
	}
	if (tab == TAB_ALL && !loaded) {
		result.action = MENU_LOAD_ALL;
		return result;
	}
	menuResult = MenuResult();
	ResetEvent(menuDone);
	menuActive = true;
	WaitForSingleObject(menuDone, INFINITE);
	// The image loader may be mid-download; the network is the worker's again after it
	ImagesWaitIdle();
	return menuResult;
}

bool UiMenuActive() {
	return menuActive;
}

void UiInput(const XINPUT_GAMEPAD& pad) {
	// The left stick acts as the d-pad, the triggers page
	WORD buttons = pad.wButtons;
	const SHORT dead = 16000;
	if (pad.sThumbLY > dead)
		buttons |= XINPUT_GAMEPAD_DPAD_UP;
	if (pad.sThumbLY < -dead)
		buttons |= XINPUT_GAMEPAD_DPAD_DOWN;
	if (pad.sThumbLX > dead)
		buttons |= XINPUT_GAMEPAD_DPAD_RIGHT;
	if (pad.sThumbLX < -dead)
		buttons |= XINPUT_GAMEPAD_DPAD_LEFT;
	if (pad.bLeftTrigger > 128)
		buttons |= PAGE_UP;
	if (pad.bRightTrigger > 128)
		buttons |= PAGE_DOWN;
	DWORD now = Ms();
	WORD pressed = buttons & ~lastButtons;
	if (buttons != lastButtons) {
		pressedAt = repeatedAt = now;
	} else if (buttons && now - pressedAt >= REPEAT_DELAY_MS && now - repeatedAt >= REPEAT_MS) {
		// Only movement repeats
		pressed = buttons & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT |
			XINPUT_GAMEPAD_DPAD_RIGHT | PAGE_UP | PAGE_DOWN);
		repeatedAt = now;
	}
	lastButtons = buttons;
	// Login/profile pickers before menu opens: D-pad/stick picks, A confirms, B goes back on QR screen.
	if (!menuActive && pressed) {
		EnterCriticalSection(&stateLock);
		int profCount = (int)profileList.size();
		int count = (int)providerNames.size();
		if (pickingProfile && profCount) {
			if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_UP))
				profileChoiceIdx = (profileChoiceIdx + profCount - 1) % profCount;
			if (pressed & (XINPUT_GAMEPAD_DPAD_RIGHT | XINPUT_GAMEPAD_DPAD_DOWN))
				profileChoiceIdx = (profileChoiceIdx + 1) % profCount;
			if (pressed & XINPUT_GAMEPAD_A) {
				if (profileChoiceIdx >= 0 && profileChoiceIdx < profCount)
					activeProfileId = profileList[profileChoiceIdx].id;
				pickingProfile = false;
				profilePicked = true;
			}
		} else if (pickingProvider && count) {
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				providerChoice = (providerChoice + count - 1) % count;
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				providerChoice = (providerChoice + 1) % count;
			if (pressed & XINPUT_GAMEPAD_A) {
				pickingProvider = false;
				providerPicked = true;
			}
		} else if (code[0] && count > 1 && (pressed & XINPUT_GAMEPAD_B)) {
			codeBack = true;
		}
		LeaveCriticalSection(&stateLock);
	}
	if (!menuActive || !pressed)
		return;
	BrowseInput(pressed);
}


