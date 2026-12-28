#include "luna_api.h"
#include "json.h"
#include "platform.h"
#include "http.h"
#include "ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>
#include <string>
#include <vector>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

volatile bool g_quitRequested = false;

namespace {

DWORD g_fakeMs = 1000;
uint64_t g_fakeUnix = 1700000000ULL;
unsigned char g_rngByte = 0x11;
std::vector<std::string> g_logs;
std::string g_shownUrl;
std::string g_shownCode;
int g_hideCount = 0;

struct RecordedRequest {
	std::string method;
	std::string url;
	std::vector<std::string> headers;
	std::string body;
	bool hasContentTypeArg;
};

struct MockReply {
	bool ok;
	int status;
	std::string body;
	std::string error;

	MockReply(bool okIn, int statusIn, const std::string& bodyIn, const std::string& errorIn = "")
		: ok(okIn), status(statusIn), body(bodyIn), error(errorIn) {}
};

typedef bool (*MockHandler)(const RecordedRequest& req, HttpResponse& resp, std::string& err);

std::vector<RecordedRequest> g_requests;
std::deque<MockReply> g_replies;
MockHandler g_handler = nullptr;
bool g_sleepAdvancesMs = true;

void ResetMocks() {
	g_quitRequested = false;
	g_fakeMs = 1000;
	g_logs.clear();
	g_shownUrl.clear();
	g_shownCode.clear();
	g_hideCount = 0;
	g_requests.clear();
	g_replies.clear();
	g_handler = nullptr;
	g_sleepAdvancesMs = true;
}

bool HasHeader(const std::vector<std::string>& headers, const std::string& exact) {
	for (size_t i = 0; i < headers.size(); i++) {
		if (headers[i] == exact)
			return true;
	}
	return false;
}

bool HasHeaderPrefix(const std::vector<std::string>& headers, const std::string& prefix) {
	for (size_t i = 0; i < headers.size(); i++) {
		if (headers[i].compare(0, prefix.size(), prefix) == 0)
			return true;
	}
	return false;
}

int CountHeaderPrefix(const std::vector<std::string>& headers, const std::string& prefix) {
	int count = 0;
	for (size_t i = 0; i < headers.size(); i++) {
		if (headers[i].compare(0, prefix.size(), prefix) == 0)
			count++;
	}
	return count;
}

}  // namespace

void Log(const char* format, ...) {
	char buffer[1024];
	va_list args;
	va_start(args, format);
	_vsnprintf(buffer, sizeof(buffer) - 1, format, args);
	va_end(args);
	buffer[sizeof(buffer) - 1] = 0;
	std::string line(buffer);
	// Guard against accidental credential leaks in logs.
	CHECK(line.find("test-private") == std::string::npos);
	CHECK(line.find("test-refresh") == std::string::npos);
	CHECK(line.find("test-cookie") == std::string::npos);
	CHECK(line.find("test-access-token") == std::string::npos);
	CHECK(line.find("test-profile-token") == std::string::npos);
	CHECK(line.find("test-play-token") == std::string::npos);
	g_logs.push_back(line);
}

DWORD Ms() { return g_fakeMs; }
uint64_t UnixTime() { return g_fakeUnix; }

void RandomBytes(void* buffer, size_t length) {
	unsigned char* out = (unsigned char*)buffer;
	for (size_t i = 0; i < length; i++)
		out[i] = (unsigned char)(g_rngByte + i);
	g_rngByte = (unsigned char)(g_rngByte + 37);
}

void Sleep(DWORD ms) {
	if (g_sleepAdvancesMs)
		g_fakeMs += ms;
}

void UiSetStatus(const char*) {}

void UiShowCode(const char* url, const char* code) {
	g_shownUrl = url ? url : "";
	g_shownCode = code ? code : "";
}

void UiHideCode() {
	g_hideCount++;
}

std::string UrlEncode(const std::string& text) {
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	for (size_t i = 0; i < text.size(); i++) {
		unsigned char c = (unsigned char)text[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
			strchr("-_.~", c)) {
			out += (char)c;
		} else {
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

bool SplitUrl(const std::string& url, std::string& host, int& port, std::string& path) {
	size_t start = 0;
	if (url.compare(0, 8, "https://") == 0) start = 8;
	else return false;
	size_t slash = url.find('/', start);
	host = url.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
	path = slash == std::string::npos ? "/" : url.substr(slash);
	port = 443;
	return !host.empty();
}

bool HttpRequest(const char* method, const std::string& url, const std::vector<std::string>& headers,
	const std::string& body, const char* contentType, HttpResponse& response, std::string& error,
	HttpProgress) {
	RecordedRequest rec;
	rec.method = method ? method : "";
	rec.url = url;
	rec.headers = headers;
	rec.body = body;
	rec.hasContentTypeArg = (contentType != nullptr);
	g_requests.push_back(rec);

	if (g_handler)
		return g_handler(rec, response, error);
	CHECK(!g_replies.empty());
	MockReply reply = g_replies.front();
	g_replies.pop_front();
	if (!reply.ok) {
		error = reply.error;
		return false;
	}
	response.status = reply.status;
	response.body = reply.body;
	return true;
}

static void TestMarketsAndCookies() {
	LunaMarket it = LunaDefaultMarket();
	CHECK(it.identityUrl == "https://api.amazon.it");
	CHECK(it.codeUrl == "https://www.amazon.it/code");
	CHECK(it.origin == "https://luna.amazon.it");
	CHECK(it.proxy == "https://proxy-prod.eu-west-1.tempo.digital.a2z.com");
	CHECK(it.marketplaceId == "APJ6JRA9NG5V4");
	CHECK(it.locale == "it_IT");
	CHECK(it.country == "IT");
	CHECK(it.timezone == "Europe/Rome");
	CHECK(it.cookieDomain == ".amazon.it");

	LunaMarket nl = LunaFindMarket("nl");
	CHECK(nl.identityUrl == "https://api.amazon.de");
	CHECK(nl.codeUrl == "https://www.amazon.de/code");
	CHECK(nl.origin == "https://luna.amazon.nl");
	CHECK(nl.cookieDomain == ".amazon.nl");
	CHECK(nl.marketplaceId == "A1805IZSGTT6HS");

	LunaMarket us = LunaFindMarket("com");
	CHECK(us.proxy == "https://proxy-prod.tempo.digital.a2z.com");
	CHECK(us.marketplaceId == "ATVPDKIKX0DER");

	LunaMarket fallback = LunaFindMarket("nonexistent");
	CHECK(fallback.marketplaceId == "APJ6JRA9NG5V4");

	std::vector<LunaCookie> cookies;
	LunaCookie c1; c1.name = "session-id"; c1.value = "123"; c1.domain = ".amazon.it"; c1.path = "/";
	LunaCookie c2; c2.name = "other"; c2.value = "456"; c2.domain = ".amazon.de"; c2.path = "/";
	LunaCookie c3; c3.name = "at-acbit"; c3.value = "Atza|abc"; c3.domain = "luna.amazon.it"; c3.path = "/";
	cookies.push_back(c1); cookies.push_back(c2); cookies.push_back(c3);
	CHECK(LunaCookieHeader(cookies, "luna.amazon.it") == "session-id=123; at-acbit=Atza|abc");
	CHECK(LunaCookieHeader(cookies, "luna.amazon.de") == "other=456");

	CHECK(LunaMakeGamePageUri("Goat Simulator 3!", "B0G4SQ18L7") == "game/goat-simulator-3/B0G4SQ18L7");
}

static void TestAuthBuildersAndParsers() {
	std::string cpBody = LunaBuildCodePairBody("0123456789abcdef0123456789abcdef01234567");
	Json* cp = JsonParse(cpBody);
	CHECK(cp != nullptr);
	CHECK(JsonString(JsonGet(cp, "code_data"), "device_type") == "A2CZJZGLK2JJVM");
	CHECK(JsonString(JsonGet(cp, "code_data"), "domain") == "Device");
	CHECK(JsonString(JsonGet(cp, "code_properties"), "code_duration") == "600");
	CHECK(JsonString(JsonGet(cp, "code_properties"), "code_length") == "5");
	JsonFree(cp);

	std::string regBody = LunaBuildRegistrationBody("serial40", ".amazon.it", "ABCDE", "test-private");
	Json* reg = JsonParse(regBody);
	CHECK(reg != nullptr);
	CHECK(JsonString(JsonGet(reg, "cookies"), "domain") == ".amazon.it");
	Json* regData = JsonGet(reg, "registration_data");
	CHECK(JsonString(regData, "device_type") == "A2CZJZGLK2JJVM");
	CHECK(JsonString(regData, "app_name") == "Audible");
	CHECK(JsonString(regData, "app_version") == "4.60");
	CHECK(JsonString(regData, "software_version") == "46000856");
	CHECK(JsonString(regData, "os_version") == "26.2");
	CHECK(JsonString(regData, "device_model") == "iPhone");
	CHECK(JsonString(regData, "device_serial") == "serial40");
	Json* authData = JsonGet(reg, "auth_data");
	CHECK(JsonString(authData, "use_global_authentication") == "true");
	Json* pair = JsonGet(authData, "code_pair");
	CHECK(JsonString(pair, "public_code") == "ABCDE");
	CHECK(JsonString(pair, "private_code") == "test-private");
	CHECK(JsonGet(pair, "use_global_authentication") == nullptr);
	JsonFree(reg);

	std::string pub, priv; int exp = 0, interval = 0;
	CHECK(LunaParseCodePair(
		"{\"public_code\":\"ABCDE\",\"private_code\":\"test-private\",\"expires_in\":600,\"polling_interval_in_seconds\":10}",
		pub, priv, exp, interval));
	CHECK(pub == "ABCDE" && priv == "test-private" && exp == 600 && interval == 10);
	CHECK(!LunaParseCodePair("{\"public_code\":\"A\"}", pub, priv, exp, interval));
	CHECK(!LunaParseCodePair(
		"{\"public_code\":\"A\",\"private_code\":\"B\",\"expires_in\":-1,\"polling_interval_in_seconds\":5}",
		pub, priv, exp, interval));

	CHECK(LunaClassifyDevicePoll(401, "{\"response\":{\"error\":{\"code\":\"Unauthorized\"}}}") == LUNA_POLL_PENDING);
	CHECK(LunaClassifyDevicePoll(401, "{\"response\":{\"error\":{\"code\":\"InvalidCode\"}}}") == LUNA_POLL_REJECTED);
	CHECK(LunaClassifyDevicePoll(401, "{}") == LUNA_POLL_REJECTED);
	CHECK(LunaClassifyDevicePoll(429, "{}") == LUNA_POLL_RETRY);
	CHECK(LunaClassifyDevicePoll(503, "unavailable") == LUNA_POLL_RETRY);
	CHECK(LunaClassifyDevicePoll(403, "{\"response\":{\"error\":{\"code\":\"Unauthorized\"}}}") == LUNA_POLL_REJECTED);
	CHECK(LunaClassifyDevicePoll(200, "{\"response\":{\"success\":{}}}") == LUNA_POLL_SUCCESS);
	CHECK(LunaClassifyDevicePoll(200, "{}") == LUNA_POLL_REJECTED);

	std::vector<LunaCookie> cookies;
	std::string refresh, name;
	CHECK(LunaParseRegistration(
		"{\"response\":{\"success\":{\"tokens\":{\"bearer\":{\"refresh_token\":\"test-refresh\"},"
		"\"website_cookies\":[{\"Name\":\"session-id\",\"Value\":\"test-cookie\",\"Path\":\"/\"},"
		"{\"Name\":\"at-acbit\",\"Value\":\"\\\"Atza|tok\\\"\",\"Domain\":\".amazon.it\"}]},"
		"\"extensions\":{\"customer_info\":{\"given_name\":\"Matteo\"}}}}}",
		".amazon.it", cookies, refresh, name));
	CHECK(refresh == "test-refresh");
	CHECK(name == "Matteo");
	CHECK(cookies.size() == 2);
	CHECK(cookies[0].domain == ".amazon.it");
	CHECK(cookies[1].value == "Atza|tok");

	CHECK(!LunaParseRegistration("{\"response\":{\"success\":{\"tokens\":{}}}}",
		".amazon.it", cookies, refresh, name));

	CHECK(LunaParseExchangeCookies(
		"{\"response\":{\"tokens\":{\"cookies\":{\".amazon.nl\":[{\"Name\":\"session-id\",\"Value\":\"nl-cookie\"}]}}}}",
		".amazon.nl", cookies));
	CHECK(cookies.size() == 1 && cookies[0].value == "nl-cookie" && cookies[0].domain == ".amazon.nl");

	std::string tok, reason;
	CHECK(LunaParseAccessToken("{\"valid\":true,\"token\":\"test-access-token\"}", tok, reason));
	CHECK(tok == "test-access-token");
	CHECK(!LunaParseAccessToken("{\"valid\":false,\"token\":\"x\",\"invalidReason\":\"expired\"}", tok, reason));
	CHECK(reason == "expired");
	CHECK(!LunaParseAccessToken("{\"valid\":\"true\",\"token\":\"x\"}", tok, reason));
}

static void TestAppConfigAndCatalogParsers() {
	LunaAccount acc;
	const char* cfgJson =
		"{\"endpoints\":{\"clientProxy\":\"https://proxy-custom.tempo.digital.a2z.com\","
		"\"horizonte\":\"https://luna.amazon.it\","
		"\"supportedRegions\":["
		"{\"region\":\"eu-west-3\",\"endpoint\":\"dynamodb.eu-west-3.amazonaws.com\",\"endpointUrl\":\"https://ping.eu-west-3.test/ping\"},"
		"{\"region\":\"eu-central-1\",\"endpoint\":\"dynamodb.eu-central-1.amazonaws.com\",\"endpointUrl\":\"https://ping.eu-central-1.test/ping\"}"
		"]},"
		"\"marketplaceId\":\"APJ6JRA9NG5V4\","
		"\"tdi\":\"tdi-from-config\","
		"\"initialPageContext\":{\"pageType\":\"multistate_navigation\",\"pageId\":\"home-id\"},"
		"\"profilePageContext\":{\"pageType\":\"player_selection\",\"pageId\":\"prof-id\"},"
		"\"features\":{"
		"\"BROWSER_FLEX_FEC\":{\"forwardToProtocol\":true,\"value\":\"enabled\"},"
		"\"UI_ONLY_FLAG\":{\"forwardToProtocol\":false,\"value\":\"ignored\"}"
		"}}";
	CHECK(LunaParseAppConfig(cfgJson, acc));
	CHECK(acc.market.proxy == "https://proxy-custom.tempo.digital.a2z.com");
	CHECK(acc.tdi == "tdi-from-config");
	CHECK(acc.initialPageId == "home-id");
	CHECK(acc.profilePageId == "prof-id");
	CHECK(acc.regions.size() == 2 && acc.regions[0].region == "eu-west-3");
	CHECK(acc.protocolFeatures.size() == 1 && acc.protocolFeatures[0].first == "BROWSER_FLEX_FEC");

	std::string pid, ptok;
	CHECK(LunaParseProfileId("{\"presentationData\":\"{\\\"playerProfileId\\\":\\\"prof-123\\\"}\"}", pid));
	CHECK(pid == "prof-123");
	CHECK(LunaParseProfileLogin("{\"token\":\"test-profile-token\"}", ptok));
	CHECK(ptok == "test-profile-token");

	const char* shelfJson =
		"{\"pageMemberGroups\":{\"mainContent\":{\"widgets\":["
		"{\"type\":\"CAROUSEL\",\"presentationData\":\"{\\\"title\\\":\\\"Continue\\\",\\\"subtype\\\":\\\"RECENTLY_PLAYED_TILES\\\"}\","
		"\"widgets\":[{\"type\":\"RECENTLY_PLAYED_TILE\",\"presentationData\":\"{\\\"gameTitle\\\":\\\"Recent One\\\",\\\"gameId\\\":\\\"g1\\\",\\\"asin\\\":\\\"B000000101\\\"}\","
		"\"actions\":[{\"serviceToken\":\"tok-rec\",\"target\":\"GAME_SESSION_ASYNC\",\"payload\":\"{\\\"gameId\\\":\\\"g1\\\",\\\"playToken\\\":\\\"test-play-token\\\"}\"}]}]},"
		"{\"type\":\"CAROUSEL\",\"presentationData\":{\"title\":\"Catalog\"},\"widgets\":["
		"{\"type\":\"GAME_TILE_VERTICAL\",\"presentationData\":{\"title\":\"Game Premium Edition\",\"asin\":\"B000000102\",\"imagePortrait\":\"https://m.media-amazon.com/images/I/port.png\"}},"
		"{\"type\":\"GAME_TILE_VERTICAL\",\"presentationData\":{\"title\":\"Plus Only\",\"asin\":\"B000000103\",\"upTopTag\":\"Included with Luna Premium\",\"imageLandscape\":\"https://m.media-amazon.com/images/I/land.png\"}},"
		"{\"type\":\"GENRE_TILE\",\"presentationData\":{\"title\":\"Action\"}}"
		"]}]}}}";
	std::vector<LunaShelf> shelves;
	CHECK(LunaParseShelves(shelfJson, "Fallback", shelves));
	CHECK(shelves.size() == 2);
	CHECK(shelves[0].recentlyPlayed && shelves[0].games.size() == 1);
	CHECK(shelves[0].games[0].playToken == "test-play-token");
	CHECK(!shelves[1].recentlyPlayed && shelves[1].games.size() == 2);
	// Title "Premium Edition" must NOT trigger premiumOnly.
	CHECK(!shelves[1].games[0].premiumOnly);
	// Offer tag "Included with Luna Premium" MUST trigger premiumOnly.
	CHECK(shelves[1].games[1].premiumOnly);

	LunaGame g;
	g.asin = "B000000105";
	const char* detailJson =
		"{\"widgets\":["
		"{\"type\":\"PRODUCT_DETAIL\",\"presentationData\":{\"title\":\"Launch Test\",\"description\":\"Great game\",\"publishersText\":\"Pub\",\"developersText\":\"Dev\",\"ageRating\":{\"categoryText\":\"PEGI 12\"},\"genreTags\":[\"Action\",\"RPG\"]}},"
		"{\"target\":\"GAME_SESSION_ASYNC\",\"payload\":{\"asin\":\"B000000999\",\"gameId\":\"wrong\",\"playToken\":\"wrong-token\"}},"
		"{\"target\":\"GAME_SESSION_ASYNC\",\"payload\":\"{\\\"asin\\\":\\\"B000000105\\\",\\\"gameId\\\":\\\"launch-test\\\",\\\"playToken\\\":\\\"test-play-token\\\",\\\"productStage\\\":\\\"Release\\\",\\\"supportedInputTypes\\\":[\\\"CONTROLLER\\\",\\\"MOUSE_AND_KEYBOARD\\\"]}\"}"
		"]}";
	CHECK(LunaParseGameDetail(detailJson, g));
	CHECK(g.title == "Launch Test" && g.description == "Great game");
	CHECK(g.publisher == "Pub" && g.developer == "Dev" && g.ageRating == "PEGI 12");
	CHECK(g.genres.size() == 2 && g.genres[0] == "Action");
	CHECK(g.gameId == "launch-test" && g.playToken == "test-play-token");
	CHECK(g.productStage == "Release");
	CHECK(g.inputTypes.size() == 2 && g.inputTypes[1] == "MOUSE_AND_KEYBOARD");
}

static void TestCreateJobAndJobParsing() {
	LunaAccount acc;
	acc.protocolFeatures.push_back(std::make_pair("BROWSER_FLEX_FEC", "enabled"));
	LunaGame game;
	game.gameId = "launch-test";
	game.playToken = "test-play-token";
	game.productStage = "Release";
	std::vector<std::string> channels;
	channels.push_back("input");
	channels.push_back("clientMessageChannel");
	std::vector<LunaRegion> regions;
	LunaRegion r1; r1.region = "eu-west-3"; r1.endpoint = "ep3"; r1.endpointUrl = "https://r3"; r1.latencyMs = 25;
	LunaRegion r2; r2.region = "eu-west-1"; r2.endpoint = "ep1"; r2.endpointUrl = "https://r1"; r2.latencyMs = -1;
	regions.push_back(r1);
	regions.push_back(r2);

	std::string body = LunaBuildCreateJobBody(acc, game, "v=0\r\n", channels, regions, "Auto", "STANDARD");
	Json* root = JsonParse(body);
	CHECK(root != nullptr);
	CHECK((int)JsonNumber(root, "timeout") == 10000);
	CHECK(JsonString(root, "gameId") == "launch-test");
	CHECK(JsonString(root, "playToken") == "test-play-token");
	CHECK(JsonString(root, "productStage") == "Release");
	Json* transfer = JsonGet(root, "transferRequest");
	CHECK(transfer && transfer->type == JSON_BOOL && transfer->number == 0);
	Json* revoke = JsonGet(root, "revokeProfileActivityRequest");
	CHECK(revoke && revoke->type == JSON_BOOL && revoke->number == 0);
	Json* cf = JsonGet(root, "clientFeatures");
	CHECK(cf && cf->type == JSON_OBJECT);
	CHECK(JsonString(cf, "dataUsage") == "STANDARD");
	Json* routing = JsonGet(cf, "routing");
	CHECK(routing && routing->type == JSON_ARRAY && routing->child && routing->child->text == "TURN");
	Json* lat = JsonGet(root, "regionLatencies");
	CHECK(lat && lat->type == JSON_ARRAY && lat->child && !lat->child->next);
	CHECK(JsonString(lat->child, "region") == "eu-west-3");
	Json* prefs = JsonGet(root, "regionPreferences");
	CHECK(prefs && prefs->type == JSON_ARRAY && prefs->child);
	CHECK(JsonString(prefs->child, "region") == "eu-west-3");

	// signalingRequest MUST be a JSON-encoded string whose inner JSON parses cleanly.
	Json* sigStr = JsonGet(root, "signalingRequest");
	CHECK(sigStr && sigStr->type == JSON_STRING);
	Json* sig = JsonParse(sigStr->text);
	CHECK(sig != nullptr);
	CHECK(JsonString(sig, "type") == "offer");
	CHECK(JsonString(sig, "sdp") == "v=0\r\n");
	Json* extras = JsonGet(sig, "extras");
	CHECK(JsonGet(extras, "features") && JsonGet(extras, "features")->child);
	CHECK(JsonString(JsonGet(extras, "features")->child, "name") == "BROWSER_FLEX_FEC");
	CHECK(JsonString(JsonGet(extras, "clientContext"), "browserType") == "Chrome");
	CHECK(JsonGet(extras, "requestedChannels") && JsonGet(extras, "requestedChannels")->child);
	JsonFree(sig);
	JsonFree(root);

	std::string jobId, err; int errCode = 0;
	CHECK(LunaParseCreateJobResponse("{\"gameSessionJobId\":\"job-1\"}", jobId, errCode, err));
	CHECK(jobId == "job-1");
	CHECK(!LunaParseCreateJobResponse("{\"errorCode\":151}", jobId, errCode, err));
	CHECK(errCode == 151 && !err.empty());

	LunaJob job;
	CHECK(LunaParseJob("{\"status\":\"PENDING\",\"retryAfterMs\":1200}", job));
	CHECK(job.state == LUNA_JOB_PENDING && job.retryAfterMs == 1200);

	CHECK(LunaParseJob("{\"status\":\"PENDING\",\"positionInLine\":4,\"expectedWaitTimeSeconds\":30}", job));
	CHECK(job.state == LUNA_JOB_QUEUED && job.queuePosition == 4 && job.expectedWaitSeconds == 30);

	CHECK(LunaParseJob("{\"status\":\"QUEUED\"}", job));
	CHECK(job.state == LUNA_JOB_QUEUED);

	CHECK(LunaParseJob(
		"{\"status\":\"COMPLETED_SUCCEEDED\",\"gameSession\":{\"sessionId\":\"s1\",\"connectionId\":\"c1\","
		"\"region\":\"eu-west-3\",\"routing\":\"TURN\",\"signalingResponse\":{\"type\":\"answer\",\"sdp\":\"v=0\"}}}",
		job));
	CHECK(job.state == LUNA_JOB_READY && job.sessionId == "s1" && job.connectionId == "c1");
	CHECK(job.region == "eu-west-3" && job.routing == "TURN" && job.answerSdp == "v=0");

	CHECK(LunaParseJob(
		"{\"status\":\"COMPLETED_SUCCEEDED\",\"gameSession\":{\"sessionId\":\"s2\","
		"\"signalingResponse\":\"{\\\"type\\\":\\\"answer\\\",\\\"sdp\\\":\\\"v=0-str\\\"}\"}}",
		job));
	CHECK(job.state == LUNA_JOB_READY && job.answerSdp == "v=0-str");

	CHECK(LunaParseJob("{\"status\":\"COMPLETED_FAILED\",\"failureReason\":\"NO_CAPACITY\"}", job));
	CHECK(job.state == LUNA_JOB_FAILED && job.failure == "NO_CAPACITY");

	CHECK(LunaParseJob("{\"status\":\"COMPLETED_CANCELLED\"}", job));
	CHECK(job.state == LUNA_JOB_FAILED && job.failure == "COMPLETED_CANCELLED");

	CHECK(LunaParseJob("{\"status\":\"COMPLETED_SUCCEEDED\",\"gameSession\":{\"sessionId\":\"s3\"}}", job));
	CHECK(job.state == LUNA_JOB_FAILED);

	bool req = true;
	CHECK(LunaParsePinChallenge("{\"challenge\":\"ALLOW\"}", req) && !req);
	CHECK(LunaParsePinChallenge("{\"challenge\":\"PIN_REQUIRED\"}", req) && req);
	CHECK(LunaParsePinChallenge("{\"challenge\":false}", req) && !req);
	CHECK(LunaParsePinChallenge("{\"challenge\":true}", req) && req);
	CHECK(LunaParsePinChallenge("{}", req) && req);
}

static bool SignInMock(const RecordedRequest& req, HttpResponse& resp, std::string&) {
	if (req.url == "https://luna.amazon.it/token") {
		CHECK(req.method == "GET");
		CHECK(HasHeaderPrefix(req.headers, "Cookie: "));
		resp.status = 200;
		resp.body = "{\"valid\":true,\"token\":\"test-access-token\"}";
		return true;
	}
	if (req.url == "https://proxy-prod.eu-west-1.tempo.digital.a2z.com/getAppConfig") {
		// Simulate wrong region proxy forcing fallback to NA proxy.
		CHECK(!req.hasContentTypeArg);
		CHECK(CountHeaderPrefix(req.headers, "Content-Type:") == 1);
		CHECK(!HasHeaderPrefix(req.headers, "Cookie:"));
		CHECK(HasHeader(req.headers, "x-amz-access-token: test-access-token"));
		CHECK(HasHeader(req.headers, "x-amz-client-version: -"));
		CHECK(HasHeader(req.headers, "x-amz-react-version: 1.0.37245.0"));
		CHECK(HasHeaderPrefix(req.headers, "x-amz-tdi: "));
		CHECK(HasHeaderPrefix(req.headers, "x-amzn-requestid: "));
		resp.status = 500;
		resp.body = "{}";
		return true;
	}
	if (req.url == "https://proxy-prod.tempo.digital.a2z.com/getAppConfig") {
		resp.status = 200;
		resp.body = "{\"endpoints\":{\"supportedRegions\":[{\"region\":\"eu-west-3\",\"endpoint\":\"ep\",\"endpointUrl\":\"https://ping.test/p\"}]},"
			"\"initialPageContext\":{\"pageType\":\"multistate_navigation\",\"pageId\":\"nav-1\"},"
			"\"profilePageContext\":{\"pageType\":\"player_selection\",\"pageId\":\"prof-1\"}}";
		return true;
	}
	if (req.url.find("/getPage") != std::string::npos) {
		resp.status = 200;
		if (req.body.find("player_selection") != std::string::npos) {
			resp.body = "{\"profileId\":\"p-1\"}";
		} else if (req.body.find("tok-unrelated") != std::string::npos) {
			resp.body = "{\"actions\":[{\"target\":\"GAME_SESSION_ASYNC\",\"payload\":{\"asin\":\"B000000999\",\"gameId\":\"wrong\",\"playToken\":\"wrong-tok\"}}]}";
		} else if (req.body.find("pageUri") != std::string::npos) {
			resp.body = "{\"actions\":[{\"target\":\"GAME_SESSION_ASYNC\",\"payload\":{\"asin\":\"B000000202\",\"gameId\":\"lib-game\",\"playToken\":\"test-play-token\"}}]}";
		} else if (req.body.find("tok-tab") != std::string::npos) {
			resp.body = "{\"pageContext\":{\"pageType\":\"landing_library\",\"pageId\":\"lib\"},"
				"\"widgets\":[{\"type\":\"CAROUSEL\",\"presentationData\":{\"title\":\"Lib\"},"
				"\"widgets\":[{\"type\":\"GAME_TILE\",\"presentationData\":{\"title\":\"Lib Game\",\"asin\":\"B000000202\"}}]}]}";
		} else if (req.body.find("nav-1") != std::string::npos) {
			resp.body = "{\"pageContext\":{\"pageType\":\"landing_home\",\"pageId\":\"home\"},"
				"\"widgets\":[{\"__type\":\"CollectionProxy:x\",\"id\":\"lazy-1\",\"type\":\"CAROUSEL\","
				"\"serviceToken\":\"tok-lazy\",\"presentationData\":{\"title\":\"Lazy Row\"},\"widgets\":[]},"
				"{\"type\":\"NAV_ITEM\",\"presentationData\":{\"text\":\"Library\"},\"actions\":[{\"serviceToken\":\"tok-tab\"}]}]}";
		} else {
			resp.body = "{\"actions\":[{\"type\":\"PRODUCT_DETAIL_PRIMARY_BUTTON\",\"target\":\"PURCHASE_DETAIL\"}]}";
		}
		return true;
	}
	if (req.url.find("/getWidget") != std::string::npos) {
		CHECK(HasHeader(req.headers, "x-amz-profile-token: test-profile-token"));
		resp.status = 200;
		resp.body = "{\"widget\":{\"type\":\"CAROUSEL\",\"presentationData\":{},\"widgets\":["
			"{\"type\":\"GAME_TILE\",\"presentationData\":{\"title\":\"Lazy Game\",\"asin\":\"B000000201\"}}]}}";
		return true;
	}
	if (req.url.find("/player/playerLogin") != std::string::npos) {
		resp.status = 200;
		resp.body = "{\"token\":\"test-profile-token\"}";
		return true;
	}
	if (req.url.find("/createGameSessionJob") != std::string::npos) {
		resp.status = 200;
		resp.body = "{\"gameSessionJobId\":\"job-42\"}";
		return true;
	}
	if (req.url.find("/getGameSessionJob") != std::string::npos) {
		resp.status = 200;
		resp.body = "{\"status\":\"COMPLETED_SUCCEEDED\",\"gameSession\":{\"sessionId\":\"sess-42\",\"signalingResponse\":{\"type\":\"answer\",\"sdp\":\"v=0\"}}}";
		return true;
	}
	if (req.url.find("/cancelGameSessionJob") != std::string::npos) {
		Json* reqJson = JsonParse(req.body);
		CHECK(reqJson && JsonString(reqJson, "jobId") == "job-42");
		JsonFree(reqJson);
		resp.status = 200;
		resp.body = "{\"errorCode\":0}";
		return true;
	}
	if (req.url.find("/terminateGameSession") != std::string::npos) {
		Json* reqJson = JsonParse(req.body);
		CHECK(reqJson && JsonString(reqJson, "terminationReason") == "OVERLAY_EXIT");
		CHECK(JsonGet(reqJson, "sessionIds") && JsonGet(reqJson, "sessionIds")->child->text == "sess-42");
		JsonFree(reqJson);
		resp.status = 200;
		resp.body = "{\"failedIds\":[],\"errorCode\":0}";
		return true;
	}
	if (req.url.find("/isPinChallengeRequired") != std::string::npos) {
		Json* reqJson = JsonParse(req.body);
		CHECK(reqJson && JsonGet(reqJson, "actions") && JsonGet(reqJson, "actions")->child->text == "LAUNCH_GAME_10PLUS");
		JsonFree(reqJson);
		resp.status = 200;
		resp.body = "{\"challenge\":\"ALLOW\"}";
		return true;
	}
	if (req.url.find("ping-fast.test") != std::string::npos) {
		g_fakeMs += 15;
		resp.status = 200;
		resp.body = "";
		return true;
	}
	if (req.url.find("ping-slow.test") != std::string::npos) {
		g_fakeMs += 80;
		resp.status = 200;
		resp.body = "";
		return true;
	}
	if (req.url.find("ping-fail.test") != std::string::npos) {
		return false;
	}
	return false;
}

static bool CancelOnRegisterMock(const RecordedRequest& req, HttpResponse& resp, std::string&) {
	if (req.url == "https://api.amazon.it/auth/create/codepair") {
		resp.status = 200;
		resp.body = "{\"public_code\":\"ABCDE\",\"private_code\":\"test-private\",\"expires_in\":60,\"polling_interval_in_seconds\":1}";
		return true;
	}
	if (req.url == "https://api.amazon.it/auth/register") {
		g_quitRequested = true;
		resp.status = 200;
		resp.body = "{\"response\":{\"success\":{\"tokens\":{\"bearer\":{\"refresh_token\":\"test-refresh\"},"
			"\"website_cookies\":[{\"Name\":\"session-id\",\"Value\":\"test-cookie\"}]}}}}";
		return true;
	}
	if (req.url == "https://api.amazon.it/auth/token") {
		resp.status = 200;
		resp.body = "{\"access_token\":\"test-access-token\"}";
		return true;
	}
	if (req.url == "https://api.amazon.it/auth/deregister") {
		CHECK(HasHeader(req.headers, "Authorization: Bearer test-access-token"));
		resp.status = 200;
		resp.body = "{}";
		return true;
	}
	return false;
}

static void TestEndToEndFlows() {
	// 1. Device login with NL market (identity=de, store=nl) and cookie-exchange fallback.
	ResetMocks();
	LunaAccount nlAcc;
	nlAcc.market = LunaFindMarket("nl");
	g_replies.push_back(MockReply(true, 200,
		"{\"public_code\":\"ZXCVB\",\"private_code\":\"test-private\",\"expires_in\":60,\"polling_interval_in_seconds\":2}"));
	g_replies.push_back(MockReply(true, 401,
		"{\"response\":{\"error\":{\"code\":\"Unauthorized\"}}}"));
	g_replies.push_back(MockReply(true, 503, "busy"));
	g_replies.push_back(MockReply(true, 200,
		"{\"response\":{\"success\":{\"tokens\":{\"bearer\":{\"refresh_token\":\"test-refresh\"},\"website_cookies\":[]}}}}"));
	g_replies.push_back(MockReply(true, 200,
		"{\"response\":{\"tokens\":{\"cookies\":{\".amazon.nl\":[{\"Name\":\"session-id\",\"Value\":\"test-cookie\"}]}}}}"));
	CHECK(LunaDeviceLogin(nlAcc));
	CHECK(g_shownCode == "ZXCVB");
	CHECK(g_shownUrl == "https://www.amazon.de/code");
	CHECK(g_hideCount == 1);
	CHECK(nlAcc.cookies.size() == 1 && nlAcc.cookies[0].domain == ".amazon.nl");
	CHECK(g_requests.size() == 5);
	CHECK(g_requests[0].url == "https://api.amazon.de/auth/create/codepair");
	CHECK(g_requests[1].url == "https://api.amazon.de/auth/register");
	CHECK(g_requests[4].url == "https://www.amazon.nl/ap/exchangetoken/cookies");
	CHECK(!g_requests[0].hasContentTypeArg && CountHeaderPrefix(g_requests[0].headers, "Content-Type:") == 1);

	// 2. SignIn (with proxy fallback) + FetchShelves (lazy widget + tab) + FetchGameDetail + Session lifecycle.
	ResetMocks();
	g_handler = SignInMock;
	LunaAccount acc;
	LunaCookie sc; sc.name = "session-id"; sc.value = "test-cookie"; sc.domain = ".amazon.it"; sc.path = "/";
	acc.cookies.push_back(sc);
	std::string err;
	CHECK(LunaSignIn(acc, err));
	CHECK(acc.accessToken == "test-access-token");
	CHECK(acc.profileToken == "test-profile-token");
	CHECK(acc.market.proxy == "https://proxy-prod.tempo.digital.a2z.com");
	CHECK(acc.regions.size() == 1);

	std::vector<LunaShelf> shelves;
	CHECK(LunaFetchShelves(acc, shelves, err));
	CHECK(shelves.size() == 2);
	CHECK(shelves[0].title == "Lazy Row" && shelves[0].games[0].title == "Lazy Game");
	CHECK(shelves[1].title == "Lib" && shelves[1].games[0].title == "Lib Game");

	LunaGame lookup = shelves[1].games[0];
	lookup.detailServiceToken = "tok-unrelated";
	CHECK(LunaFetchGameDetail(acc, lookup, err));
	CHECK(lookup.gameId == "lib-game" && lookup.playToken == "test-play-token");

	std::vector<std::string> channels;
	channels.push_back("input");
	std::string jobId;
	CHECK(LunaCreateSessionJob(acc, lookup, "v=0", channels, acc.regions, jobId, err));
	CHECK(jobId == "job-42");

	LunaJob job;
	CHECK(LunaGetSessionJob(acc, jobId, job));
	CHECK(job.state == LUNA_JOB_READY && job.sessionId == "sess-42");

	LunaCancelSessionJob(acc, jobId);
	CHECK(LunaTerminateSession(acc, job.sessionId));

	bool pinReq = true;
	CHECK(LunaIsPinChallengeRequired(acc, pinReq, err) && !pinReq);

	LunaGame paid;
	paid.title = "Paid Game";
	paid.detailServiceToken = "tok-paid";
	CHECK(!LunaFetchGameDetail(acc, paid, err));
	CHECK(err.find("offer") != std::string::npos);

	// 3. MeasureRegions sorts ascending and puts failures last.
	acc.regions.clear();
	LunaRegion rs; rs.region = "slow"; rs.endpointUrl = "https://ping-slow.test/p";
	LunaRegion rf; rf.region = "fail"; rf.endpointUrl = "https://ping-fail.test/p";
	LunaRegion rq; rq.region = "fast"; rq.endpointUrl = "https://ping-fast.test/p";
	acc.regions.push_back(rs);
	acc.regions.push_back(rf);
	acc.regions.push_back(rq);
	std::vector<LunaRegion> measured = LunaMeasureRegions(acc);
	CHECK(measured.size() == 3);
	CHECK(measured[0].region == "fast" && measured[0].latencyMs == 15);
	CHECK(measured[1].region == "slow" && measured[1].latencyMs == 80);
	CHECK(measured[2].region == "fail" && measured[2].latencyMs == -1);

	// 4. Cancel during registration deregisters the device and returns false.
	ResetMocks();
	g_handler = CancelOnRegisterMock;
	LunaAccount cancelAcc;
	CHECK(!LunaDeviceLogin(cancelAcc));
	CHECK(g_requests.size() == 4);
	CHECK(g_requests[2].url == "https://api.amazon.it/auth/token");
	CHECK(g_requests[3].url == "https://api.amazon.it/auth/deregister");
	CHECK(cancelAcc.cookies.empty() && cancelAcc.refreshToken.empty());
	CHECK(g_hideCount == 1);
}

int main() {
	TestMarketsAndCookies();
	TestAuthBuildersAndParsers();
	TestAppConfigAndCatalogParsers();
	TestCreateJobAndJobParsing();
	TestEndToEndFlows();
	printf("luna_api tests: all passed\n");
	return 0;
}
