#include "luna_api.h"
#include "platform.h"
#include "http.h"
#include "json.h"
#include "ui.h"
#include <ctype.h>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const char* DEVICE_TYPE = "A2CZJZGLK2JJVM";
const char* APP_NAME = "Audible";
const char* APP_VERSION_CODEPAIR = "4.60";
const char* SOFTWARE_VERSION_CODEPAIR = "46000856";
const char* OS_VERSION_CODEPAIR = "26.2";
const char* APP_VERSION_EXCHANGE = "3.56.2";
const char* DEVICE_MODEL = "iPhone";
const char* DEVICE_NAME = "%FIRST_NAME%%FIRST_NAME_POSSESSIVE_STRING%%DUPE_STRATEGY_1ST%XLuna";

const char* MOBILE_UA =
	"Mozilla/5.0 (iPhone; CPU iPhone OS 15_0 like Mac OS X) AppleWebKit/605.1.15 "
	"(KHTML, like Gecko) Mobile/15E148";
const char* BROWSER_UA =
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
	"(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36";

const char* PROXY_EUROPE = "https://proxy-prod.eu-west-1.tempo.digital.a2z.com";
const char* PROXY_NA = "https://proxy-prod.tempo.digital.a2z.com";
const char* REACT_VERSION = "1.0.37245.0";

struct MarketEntry {
	const char* code;
	const char* storeDomain;
	const char* identityDomain;
	const char* marketplaceId;
	const char* locale;
	const char* country;
	const char* timezone;
	const char* cookieSuffix;
};

const MarketEntry MARKET_TABLE[] = {
	{"it", "it", "it", "APJ6JRA9NG5V4", "it_IT", "IT", "Europe/Rome", "acbit"},
	{"fr", "fr", "fr", "A13V1IB3VIYZZH", "fr_FR", "FR", "Europe/Paris", "acbfr"},
	{"de", "de", "de", "A1PA6795UKMFR9", "de_DE", "DE", "Europe/Berlin", "acbde"},
	{"co.uk", "co.uk", "co.uk", "A1F83G8C2ARO7P", "en_GB", "GB", "Europe/London", "acbuk"},
	{"es", "es", "es", "A1RKKUPIHCS9HS", "es_ES", "ES", "Europe/Madrid", "acbes"},
	{"pl", "pl", "de", "A1C3SOZRARQ6R3", "pl_PL", "PL", "Europe/Warsaw", "acbpl"},
	{"nl", "nl", "de", "A1805IZSGTT6HS", "nl_NL", "NL", "Europe/Amsterdam", "acbnl"},
	{"se", "se", "de", "A2NODRKZP88ZB9", "sv_SE", "SE", "Europe/Stockholm", "acbse"},
	{"com.be", "com.be", "de", "AMEN7PMS3EDWL", "nl_NL", "BE", "Europe/Brussels", "acbbe"},
	{"at", "de", "de", "A1PA6795UKMFR9", "de_DE", "AT", "Europe/Vienna", "acbde"},
	{"pt", "es", "es", "A1RKKUPIHCS9HS", "pt_PT", "PT", "Europe/Lisbon", "acbes"},
	{"lu", "de", "de", "A1PA6795UKMFR9", "fr_FR", "LU", "Europe/Luxembourg", "acbde"},
	{"com", "com", "com", "ATVPDKIKX0DER", "en_US", "US", "America/New_York", "main"},
	{"ca", "ca", "ca", "A2EUQ1WTGCTBG2", "en_CA", "CA", "America/Toronto", "acbca"}
};

const size_t MARKET_COUNT = sizeof(MARKET_TABLE) / sizeof(MARKET_TABLE[0]);

LunaMarket MarketFromEntry(const MarketEntry& e) {
	LunaMarket m;
	m.identityUrl = std::string("https://api.amazon.") + e.identityDomain;
	m.codeUrl = std::string("https://www.amazon.") + e.identityDomain + "/code";
	m.origin = std::string("https://luna.amazon.") + e.storeDomain;
	bool isNorthAmerica = (strcmp(e.country, "US") == 0 || strcmp(e.country, "CA") == 0);
	m.proxy = isNorthAmerica ? PROXY_NA : PROXY_EUROPE;
	m.marketplaceId = e.marketplaceId;
	m.locale = e.locale;
	m.country = e.country;
	m.timezone = e.timezone;
	m.cookieDomain = std::string(".amazon.") + e.storeDomain;
	return m;
}

std::string FormatInt(int value) {
	char buffer[32];
	_snprintf(buffer, sizeof(buffer), "%d", value);
	buffer[sizeof(buffer) - 1] = 0;
	return buffer;
}

std::string FormatUint64(uint64_t value) {
	char buffer[32];
	_snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)value);
	buffer[sizeof(buffer) - 1] = 0;
	return buffer;
}

std::string Hex(const unsigned char* data, size_t length) {
	static const char digits[] = "0123456789abcdef";
	std::string out;
	out.reserve(length * 2);
	for (size_t i = 0; i < length; i++) {
		out += digits[data[i] >> 4];
		out += digits[data[i] & 15];
	}
	return out;
}

std::string NewSerial() {
	unsigned char bytes[20];
	RandomBytes(bytes, sizeof(bytes));
	return Hex(bytes, sizeof(bytes));
}

std::string RandomUuid() {
	unsigned char bytes[16];
	RandomBytes(bytes, sizeof(bytes));
	std::string hex = Hex(bytes, sizeof(bytes));
	return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-4" + hex.substr(13, 3) + "-a" +
		hex.substr(17, 3) + "-" + hex.substr(20, 12);
}

std::string RandomAmazonId() {
	unsigned char bytes[17];
	RandomBytes(bytes, sizeof(bytes));
	std::string out;
	for (int i = 0; i < 17; i++) {
		if (i == 3 || i == 10)
			out += '-';
		out += (char)('0' + (bytes[i] % 10));
	}
	return out;
}

std::string HostOf(const std::string& url) {
	size_t scheme = url.find("://");
	size_t start = (scheme == std::string::npos) ? 0 : scheme + 3;
	size_t end = url.find_first_of("/:?", start);
	return url.substr(start, (end == std::string::npos) ? std::string::npos : end - start);
}

std::string StoreHostFromCookieDomain(const std::string& cookieDomain) {
	std::string domain = cookieDomain;
	if (!domain.empty() && domain[0] == '.')
		domain.erase(0, 1);
	if (domain.empty())
		return "www.amazon.it";
	return "www." + domain;
}

std::string LowerAscii(const std::string& text) {
	std::string out = text;
	for (size_t i = 0; i < out.size(); i++)
		out[i] = (char)tolower((unsigned char)out[i]);
	return out;
}

bool EndsWith(const std::string& value, const std::string& suffix) {
	return value.size() >= suffix.size() &&
		value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWith(const std::string& value, const char* prefix) {
	size_t len = strlen(prefix);
	return value.size() >= len && value.compare(0, len, prefix) == 0;
}

bool DomainMatches(const std::string& cookieDomain, const std::string& host) {
	std::string d = LowerAscii(cookieDomain);
	std::string h = LowerAscii(host);
	if (!d.empty() && d[0] == '.')
		d.erase(0, 1);
	if (d.empty())
		return false;
	return h == d || EndsWith(h, "." + d);
}

std::string CookieValue(const std::vector<LunaCookie>& cookies, const std::string& name) {
	for (size_t i = 0; i < cookies.size(); i++) {
		if (cookies[i].name == name)
			return cookies[i].value;
	}
	return std::string();
}

std::string JsonExactString(const Json* object, const char* key) {
	Json* m = JsonGet(object, key);
	if (m && m->type == JSON_STRING)
		return m->text;
	return std::string();
}

std::string FirstString(const Json* object, const char* const* keys, size_t count) {
	if (!object)
		return std::string();
	for (size_t i = 0; i < count; i++) {
		std::string value = JsonExactString(object, keys[i]);
		if (!value.empty())
			return value;
	}
	return std::string();
}

void DecodeEmbeddedJson(Json* node) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		for (Json* m = node->child; m; m = m->next) {
			if ((m->key == "presentationData" || m->key == "payload") && m->type == JSON_STRING) {
				if (!m->text.empty() && (m->text[0] == '{' || m->text[0] == '[')) {
					Json* parsed = JsonParse(m->text);
					if (parsed) {
						m->type = parsed->type;
						m->number = parsed->number;
						m->text.clear();
						m->child = parsed->child;
						parsed->child = nullptr;
						JsonFree(parsed);
					}
				}
			}
			DecodeEmbeddedJson(m);
		}
	} else if (node->type == JSON_ARRAY) {
		for (Json* item = node->child; item; item = item->next)
			DecodeEmbeddedJson(item);
	}
}

Json* CloneJson(const Json* node) {
	if (!node)
		return nullptr;
	Json* copy = new Json;
	copy->type = node->type;
	copy->key = node->key;
	copy->text = node->text;
	copy->number = node->number;
	copy->child = nullptr;
	copy->next = nullptr;
	Json** tail = &copy->child;
	for (Json* c = node->child; c; c = c->next) {
		Json* cc = CloneJson(c);
		*tail = cc;
		tail = &cc->next;
	}
	return copy;
}

std::string JsonSerialize(const Json* node) {
	if (!node)
		return "null";
	if (node->type == JSON_NULL)
		return "null";
	if (node->type == JSON_BOOL)
		return node->number != 0 ? "true" : "false";
	if (node->type == JSON_NUMBER) {
		char buffer[64];
		if (node->number == (double)(long long)node->number)
			_snprintf(buffer, sizeof(buffer), "%lld", (long long)node->number);
		else
			_snprintf(buffer, sizeof(buffer), "%.15g", node->number);
		buffer[sizeof(buffer) - 1] = 0;
		return buffer;
	}
	if (node->type == JSON_STRING)
		return JsonQuote(node->text);
	if (node->type == JSON_ARRAY) {
		std::string out = "[";
		bool first = true;
		for (Json* c = node->child; c; c = c->next) {
			if (!first)
				out += ",";
			first = false;
			out += JsonSerialize(c);
		}
		out += "]";
		return out;
	}
	if (node->type == JSON_OBJECT) {
		std::string out = "{";
		bool first = true;
		for (Json* c = node->child; c; c = c->next) {
			if (!first)
				out += ",";
			first = false;
			out += JsonQuote(c->key) + ":" + JsonSerialize(c);
		}
		out += "}";
		return out;
	}
	return "null";
}

void MergeJsonObject(Json* dst, Json* src, bool overwrite) {
	if (!dst || !src || dst->type != JSON_OBJECT || src->type != JSON_OBJECT)
		return;
	Json* next = nullptr;
	for (Json* s = src->child; s; s = next) {
		next = s->next;
		s->next = nullptr;
		Json* prev = nullptr;
		Json* cur = dst->child;
		while (cur && cur->key != s->key) {
			prev = cur;
			cur = cur->next;
		}
		if (cur) {
			if (overwrite) {
				s->next = cur->next;
				cur->next = nullptr;
				JsonFree(cur);
				if (prev)
					prev->next = s;
				else
					dst->child = s;
			} else {
				JsonFree(s);
			}
		} else {
			if (prev)
				prev->next = s;
			else
				dst->child = s;
		}
	}
	src->child = nullptr;
}

size_t JsonArraySize(const Json* arr) {
	if (!arr || arr->type != JSON_ARRAY)
		return 0;
	size_t count = 0;
	for (Json* c = arr->child; c; c = c->next)
		count++;
	return count;
}

std::string BrowserMetadataJson() {
	return "{\"browserClientRole\":\"browser\","
		"\"browserType\":\"Chrome\","
		"\"browserVersion\":\"141.0.0.0\","
		"\"deviceModel\":\"Windows\","
		"\"deviceType\":\"Windows\","
		"\"osName\":\"Windows\","
		"\"osVersion\":\"10\"}";
}

std::string ClientContextJson() {
	return "{\"browserMetadata\":" + BrowserMetadataJson() +
		",\"refMarker\":null,\"referrer\":null}";
}

std::vector<std::string> AmazonHeaders(const LunaMarket& market) {
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(MOBILE_UA));
	headers.push_back("Content-Type: application/json");
	headers.push_back("Accept: application/json");
	headers.push_back("x-amzn-identity-auth-domain: " + HostOf(market.identityUrl));
	return headers;
}

std::vector<std::string> ProxyHeaders(const LunaAccount& account) {
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(BROWSER_UA));
	headers.push_back("Content-Type: text/plain;charset=UTF-8");
	headers.push_back("Accept: */*");
	headers.push_back("Origin: " + account.market.origin);
	headers.push_back("Referer: " + account.market.origin + "/");
	headers.push_back("x-amz-client-version: -");
	headers.push_back("x-amz-country-of-residence: " + account.market.country);
	headers.push_back("x-amz-device-serial-number: " + account.deviceSerial);
	headers.push_back("x-amz-device-type: browser");
	headers.push_back("x-amz-locale: " + account.market.locale);
	headers.push_back("x-amz-marketplace-id: " + account.market.marketplaceId);
	headers.push_back("x-amz-platform: web");
	headers.push_back("x-amz-react-version: " + std::string(REACT_VERSION));
	headers.push_back("x-amz-session-id: " + account.sessionId);
	headers.push_back("x-amz-tdi: " + account.tdi);
	headers.push_back("x-amz-timezone: " + account.market.timezone);
	headers.push_back("x-amzn-requestid: " + RandomUuid());
	if (!account.accessToken.empty())
		headers.push_back("x-amz-access-token: " + account.accessToken);
	if (!account.profileToken.empty())
		headers.push_back("x-amz-profile-token: " + account.profileToken);
	return headers;
}

bool ProxyCall(const LunaAccount& account, const char* operation, const std::string& body,
	HttpResponse& response, std::string& error) {
	std::string url = account.market.proxy + "/" + operation;
	std::string httpError;
	if (!HttpRequest("POST", url, ProxyHeaders(account), body, nullptr, response, httpError)) {
		error = std::string(operation) + " failed: " + httpError;
		Log("Luna proxy %s transport error: %s", operation, httpError.c_str());
		return false;
	}
	Log("Luna proxy %s HTTP %d", operation, response.status);
	if (response.status == 401 || response.status == 403) {
		error = std::string(operation) + " unauthorized (HTTP " + FormatInt(response.status) + ")";
		return false;
	}
	if (response.status < 200 || response.status >= 300) {
		error = std::string(operation) + " HTTP " + FormatInt(response.status);
		return false;
	}
	return true;
}

void ParseCookieArray(const Json* arr, const std::string& fallbackDomain, std::vector<LunaCookie>& cookies) {
	if (!arr || arr->type != JSON_ARRAY)
		return;
	for (Json* item = arr->child; item; item = item->next) {
		LunaCookie cookie;
		cookie.name = JsonExactString(item, "Name");
		cookie.value = JsonExactString(item, "Value");
		cookie.domain = JsonExactString(item, "Domain");
		cookie.path = JsonExactString(item, "Path");
		if (cookie.domain.empty())
			cookie.domain = fallbackDomain;
		if (cookie.path.empty())
			cookie.path = "/";
		// Strip surrounding quotes on pipe-delimited tokens (matches reference behavior).
		if (cookie.value.size() >= 2 && cookie.value[0] == '"' &&
			cookie.value[cookie.value.size() - 1] == '"' &&
			cookie.value.find('|') != std::string::npos) {
			cookie.value = cookie.value.substr(1, cookie.value.size() - 2);
		}
		if (!cookie.name.empty())
			cookies.push_back(cookie);
	}
}

bool RefreshCookies(const LunaAccount& account, std::vector<LunaCookie>& outCookies, std::string& error,
	int* outHttpStatus = nullptr) {
	if (outHttpStatus)
		*outHttpStatus = 0;
	if (account.refreshToken.empty()) {
		error = "missing refresh token";
		return false;
	}
	std::string url = "https://" + StoreHostFromCookieDomain(account.market.cookieDomain) +
		"/ap/exchangetoken/cookies";
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(MOBILE_UA));
	headers.push_back("Content-Type: application/x-www-form-urlencoded");
	headers.push_back("x-amzn-identity-auth-domain: " + HostOf(account.market.identityUrl));
	std::string body =
		"app_name=" + std::string(APP_NAME) +
		"&app_version=" + std::string(APP_VERSION_EXCHANGE) +
		"&source_token=" + UrlEncode(account.refreshToken) +
		"&requested_token_type=auth_cookies"
		"&source_token_type=refresh_token"
		"&domain=" + UrlEncode(account.market.cookieDomain);
	HttpResponse response;
	std::string httpError;
	if (!HttpRequest("POST", url, headers, body, nullptr, response, httpError)) {
		error = "cookie exchange failed: " + httpError;
		return false;
	}
	if (outHttpStatus)
		*outHttpStatus = response.status;
	if (response.status != 200) {
		error = "cookie exchange HTTP " + FormatInt(response.status);
		return false;
	}
	if (!LunaParseExchangeCookies(response.body, account.market.cookieDomain, outCookies)) {
		error = "no cookies returned by exchange";
		return false;
	}
	return true;
}

void DeregisterDevice(const LunaAccount& account) {
	if (account.refreshToken.empty())
		return;
	std::vector<std::string> tokenHeaders;
	tokenHeaders.push_back("User-Agent: " + std::string(MOBILE_UA));
	tokenHeaders.push_back("Content-Type: application/x-www-form-urlencoded");
	std::string tokenBody =
		"app_name=" + std::string(APP_NAME) +
		"&app_version=" + std::string(APP_VERSION_EXCHANGE) +
		"&source_token=" + UrlEncode(account.refreshToken) +
		"&requested_token_type=access_token"
		"&source_token_type=refresh_token";
	HttpResponse response;
	std::string httpError;
	if (!HttpRequest("POST", account.market.identityUrl + "/auth/token", tokenHeaders,
		tokenBody, nullptr, response, httpError) || response.status != 200) {
		return;
	}
	Json* root = JsonParse(response.body);
	if (!root)
		return;
	std::string accessToken = JsonExactString(root, "access_token");
	JsonFree(root);
	if (accessToken.empty())
		return;
	std::vector<std::string> deregHeaders;
	deregHeaders.push_back("User-Agent: " + std::string(MOBILE_UA));
	deregHeaders.push_back("Content-Type: application/json");
	deregHeaders.push_back("Authorization: Bearer " + accessToken);
	HttpRequest("POST", account.market.identityUrl + "/auth/deregister", deregHeaders,
		"{\"deregister_all_existing_accounts\":false}", nullptr, response, httpError);
}

std::string AmazonErrorMessage(const HttpResponse& response) {
	Json* root = JsonParse(response.body);
	if (root) {
		Json* err = JsonGet(JsonGet(root, "response"), "error");
		std::string msg = JsonExactString(err, "message");
		std::string code = JsonExactString(err, "code");
		JsonFree(root);
		if (!msg.empty())
			return code.empty() ? msg : (msg + " (" + code + ")");
		if (!code.empty())
			return code;
	}
	return "HTTP " + FormatInt(response.status);
}

bool IsPremiumMarker(const std::string& text) {
	if (text.empty())
		return false;
	std::string lower = LowerAscii(text);
	static const char* const markers[] = {
		"premium", "luna+", "luna +", "luna plus", "lunaplus",
		"luna_plus", "luna-plus", "luna_premium", "lunapremium"
	};
	for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
		if (lower.find(markers[i]) != std::string::npos)
			return true;
	}
	return false;
}

bool IsIgnoredWidgetType(const std::string& type) {
	static const char* const prefixes[] = {
		"NAV_", "DIALOG", "BASIC_DIALOG", "SEO_", "FOOTER", "SURVEY",
		"NOTIFY", "TRANSLATION", "INSTALL_PWA", "GLOBAL_OVERLAY", "LOADING"
	};
	for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
		if (StartsWith(type, prefixes[i]))
			return true;
	}
	return type.find("PLAYER") != std::string::npos;
}

bool LooksLikeAsin(const std::string& value) {
	if (value.size() != 10 || value[0] != 'B')
		return false;
	for (size_t i = 0; i < value.size(); i++) {
		unsigned char c = (unsigned char)value[i];
		if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')))
			return false;
	}
	return true;
}

bool IsGameArt(const std::string& value) {
	return value.find("media-amazon.com/images/I/") != std::string::npos &&
		value.find(".mp4") == std::string::npos;
}

std::string QueryParam(const std::string& url, const std::string& name) {
	std::string needle = name + "=";
	size_t pos = url.find("?" + needle);
	if (pos == std::string::npos)
		pos = url.find("&" + needle);
	if (pos == std::string::npos)
		return std::string();
	pos += needle.size() + 1;
	size_t end = url.find('&', pos);
	return url.substr(pos, (end == std::string::npos) ? std::string::npos : end - pos);
}

std::string PageUriFromProductUrl(const std::string& url) {
	size_t pos = url.find("/game/");
	if (pos == std::string::npos)
		return std::string();
	std::string uri = url.substr(pos + 1);
	size_t query = uri.find_first_of("?#");
	if (query != std::string::npos)
		uri.erase(query);
	return uri;
}

std::string AsinFromPageUri(const std::string& pageUri) {
	size_t slash = pageUri.find_last_of('/');
	return (slash == std::string::npos) ? std::string() : pageUri.substr(slash + 1);
}

std::string FirstActionToken(const Json* widget) {
	Json* actions = JsonGet(widget, "actions");
	if (!actions || actions->type != JSON_ARRAY)
		return std::string();
	for (Json* action = actions->child; action; action = action->next) {
		std::string token = JsonExactString(action, "serviceToken");
		if (!token.empty())
			return token;
	}
	return std::string();
}

void WalkGameStrings(const Json* node, const char* key, LunaGame& game, std::string& anyArt) {
	if (!node)
		return;
	if (node->type == JSON_STRING) {
		std::string k = key ? key : "";
		const std::string& value = node->text;
		if (game.pageUri.empty() && value.find("/game/") != std::string::npos &&
			value.find("amazon.") != std::string::npos)
			game.pageUri = PageUriFromProductUrl(value);
		if (game.asin.empty() && value.find("asin=") != std::string::npos)
			game.asin = QueryParam(value, "asin");
		if (game.asin.empty() && (k == "asin" || k == "productAsin") && LooksLikeAsin(value))
			game.asin = value;
		if (game.gameId.empty() && (k == "gameId" || k == "productId"))
			game.gameId = value;
		if (game.playServiceToken.empty() && k.find("ServiceToken") != std::string::npos)
			game.playServiceToken = value;
		if (anyArt.empty() && IsGameArt(value))
			anyArt = value;
		if (game.title.empty() && (k == "title" || k == "productTitle" || k == "gameTitle"))
			game.title = value;
		std::string lowerKey = LowerAscii(k);
		if (!game.premiumOnly && lowerKey.find("title") == std::string::npos &&
			lowerKey.find("description") == std::string::npos &&
			(lowerKey.find("tag") != std::string::npos || lowerKey.find("badge") != std::string::npos ||
			 lowerKey.find("entitle") != std::string::npos || lowerKey.find("subscri") != std::string::npos ||
			 lowerKey.find("offer") != std::string::npos || lowerKey.find("channel") != std::string::npos) &&
			IsPremiumMarker(value)) {
			game.premiumOnly = true;
		}
	} else if (node->type == JSON_OBJECT) {
		for (Json* c = node->child; c; c = c->next)
			WalkGameStrings(c, c->key.c_str(), game, anyArt);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			WalkGameStrings(c, key, game, anyArt);
	}
}

std::string GameLastPlayed(const Json* node);

LunaGame ExtractGame(const Json* widget) {
	Json* data = JsonGet(widget, "presentationData");
	Json* hover = JsonGet(data, "hoverDetails");
	LunaGame game;

	static const char* const titleKeys[] = {"title", "productTitle", "gameTitle", "name"};
	static const char* const hoverTitleKeys[] = {"title", "productTitle"};
	static const char* const idKeys[] = {"gameId", "productId"};
	static const char* const landKeys[] = {
		"imageLandscape", "tileImageLandscape", "focusedImageLandscape",
		"focusedImage", "backgroundImageLandscape", "imageUrlLandscape"
	};
	static const char* const landFallbackKeys[] = {"imageUrl", "image", "backgroundImage"};
	static const char* const portKeys[] = {
		"imagePortrait", "tileImagePortrait", "focusedImagePortrait", "productBackgroundPortrait"
	};
	static const char* const hoverPortKeys[] = {
		"imagePortrait", "tileImagePortrait", "productBackgroundPortrait"
	};
	static const char* const offerTagKeys[] = {
		"upTopTag", "badgeText", "tagText", "entitlementText",
		"subscriptionText", "offerText", "channelText"
	};
	static const char* const hoverOfferTagKeys[] = {"upTopTag", "badgeText", "entitlementText"};
	static const char* const offerIconKeys[] = {
		"upTopTagIcon", "badgeIcon", "badgeImageUrl", "entitlementIcon", "channelLogo"
	};
	static const char* const hoverOfferIconKeys[] = {"upTopTagIcon", "badgeIcon"};

	game.title = FirstString(data, titleKeys, 4);
	if (game.title.empty())
		game.title = FirstString(hover, hoverTitleKeys, 2);
	game.gameId = FirstString(data, idKeys, 2);
	game.asin = JsonExactString(data, "asin");
	game.lastPlayed = GameLastPlayed(data);
	if (game.lastPlayed.empty())
		game.lastPlayed = GameLastPlayed(hover);
	game.imageLandscape = FirstString(data, landKeys, 6);
	game.imagePortrait = FirstString(data, portKeys, 4);
	if (game.imagePortrait.empty())
		game.imagePortrait = FirstString(hover, hoverPortKeys, 3);
	if (game.imageLandscape.empty())
		game.imageLandscape = FirstString(data, landFallbackKeys, 3);
	game.publisher = JsonExactString(hover, "publishersText");
	if (game.publisher.empty())
		game.publisher = JsonExactString(data, "publishersText");
	game.offerTag = FirstString(data, offerTagKeys, 7);
	if (game.offerTag.empty())
		game.offerTag = FirstString(hover, hoverOfferTagKeys, 3);
	game.offerIcon = FirstString(data, offerIconKeys, 5);
	if (game.offerIcon.empty())
		game.offerIcon = FirstString(hover, hoverOfferIconKeys, 2);
	game.detailServiceToken = FirstActionToken(widget);
	game.playServiceToken = JsonExactString(hover, "primaryButtonServiceToken");

	std::string anyArt;
	WalkGameStrings(widget, "", game, anyArt);
	if (IsPremiumMarker(game.offerTag) || IsPremiumMarker(game.offerIcon))
		game.premiumOnly = true;
	if (game.imageLandscape.empty() && game.imagePortrait.empty())
		game.imageLandscape = anyArt;
	if (game.asin.empty())
		game.asin = AsinFromPageUri(game.pageUri);
	if (game.asin.empty() && LooksLikeAsin(game.gameId))
		game.asin = game.gameId;
	if (game.pageUri.empty() && !game.asin.empty() && !game.title.empty())
		game.pageUri = LunaMakeGamePageUri(game.title, game.asin);

	Json* genres = JsonGet(data, "genreTags");
	if (genres && genres->type == JSON_ARRAY) {
		for (Json* g = genres->child; g; g = g->next) {
			if (g->type == JSON_STRING)
				game.genres.push_back(g->text);
		}
	}
	return game;
}

bool LooksLikeGameTile(const std::string& type, const LunaGame& game) {
	return type == "RECENTLY_PLAYED_TILE" || type.find("GAME") != std::string::npos ||
		type.find("PRODUCT") != std::string::npos || !game.asin.empty() ||
		StartsWith(game.pageUri, "game/");
}

bool CanOpenGame(const LunaGame& game) {
	return !game.title.empty() &&
		(!game.pageUri.empty() || !game.detailServiceToken.empty() ||
		 !game.playServiceToken.empty() || (!game.playToken.empty() && !game.gameId.empty()));
}

bool IsRecentWidget(const Json* widget) {
	std::string type = JsonExactString(widget, "type");
	Json* data = JsonGet(widget, "presentationData");
	std::string subtype = JsonExactString(data, "subtype");
	std::string icon = JsonExactString(data, "image");
	return StartsWith(type, "RECENTLY_PLAYED") || StartsWith(type, "CONTINUE_PLAYING") ||
		StartsWith(subtype, "RECENTLY_PLAYED") || StartsWith(subtype, "CONTINUE_PLAYING") ||
		icon.find("icon_continue_playing_carousel") != std::string::npos;
}

std::string RowTitle(const Json* row, const std::string& fallback) {
	Json* data = JsonGet(row, "presentationData");
	static const char* const keys[] = {
		"title", "headerText", "header", "heading", "rowTitle",
		"displayTitle", "text", "primaryText", "label"
	};
	std::string title = FirstString(data, keys, 9);
	if (!title.empty())
		return title;
	std::string type = JsonExactString(row, "type");
	if (type == "FEATURED_ROTATOR_V3")
		return "Featured";
	if (type == "RANKINGS_ROW")
		return "Top Games";
	if (type.find("UPSELL") != std::string::npos)
		return "Partner Subscriptions";
	return fallback;
}

std::string GameLastPlayed(const Json* node) {
	static const char* const keys[] = {"lastPlayedDate", "lastPlayedAt", "lastPlayed"};
	return FirstString(node, keys, 3);
}

void ParseGameDetailNode(const Json* node, LunaGame& game) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		if (game.lastPlayed.empty())
			game.lastPlayed = GameLastPlayed(node);
		std::string type = JsonExactString(node, "type");
		Json* data = JsonGet(node, "presentationData");
		if (type == "PRODUCT_DETAIL" && data && data->type == JSON_OBJECT) {
			if (game.title.empty())
				game.title = JsonExactString(data, "title");
			game.description = JsonExactString(data, "description");
			game.publisher = JsonExactString(data, "publishersText");
			game.developer = JsonExactString(data, "developersText");
			game.ageRating = JsonExactString(JsonGet(data, "ageRating"), "categoryText");
			if (game.offerTag.empty())
				game.offerTag = JsonExactString(data, "upTopTag");
			if (game.offerIcon.empty())
				game.offerIcon = JsonExactString(data, "upTopTagIcon");
			if (IsPremiumMarker(game.offerTag) || IsPremiumMarker(game.offerIcon))
				game.premiumOnly = true;
			if (game.genres.empty()) {
				Json* genres = JsonGet(data, "genreTags");
				if (genres && genres->type == JSON_ARRAY) {
					for (Json* g = genres->child; g; g = g->next) {
						if (g->type == JSON_STRING)
							game.genres.push_back(g->text);
					}
				}
			}
			if (game.imageLandscape.empty()) {
				static const char* const landKeys[] = {"tileImageLandscape", "backgroundImageLandscape"};
				game.imageLandscape = FirstString(data, landKeys, 2);
			}
			if (game.imagePortrait.empty()) {
				static const char* const portKeys[] = {"tileImagePortrait", "productIcon"};
				game.imagePortrait = FirstString(data, portKeys, 2);
			}
			if (game.asin.empty())
				game.asin = JsonExactString(data, "asin");
		}
		if (JsonExactString(node, "target") == "GAME_SESSION_ASYNC" && game.playToken.empty()) {
			Json* payload = JsonGet(node, "payload");
			std::string token = JsonExactString(payload, "playToken");
			std::string gameId = JsonExactString(payload, "gameId");
			std::string asin = JsonExactString(payload, "asin");
			bool valid = !token.empty() && (!gameId.empty() || !game.gameId.empty()) &&
				(game.asin.empty() || asin.empty() || game.asin == asin);
			if (valid) {
				game.playToken = token;
				if (!gameId.empty())
					game.gameId = gameId;
				std::string stage = JsonExactString(payload, "productStage");
				if (!stage.empty())
					game.productStage = stage;
				if (!asin.empty())
					game.asin = asin;
				if (game.title.empty())
					game.title = JsonExactString(payload, "title");
				if (game.imagePortrait.empty())
					game.imagePortrait = JsonExactString(payload, "productIcon");
				Json* inputs = JsonGet(payload, "supportedInputTypes");
				if (inputs && inputs->type == JSON_ARRAY) {
					game.inputTypes.clear();
					for (Json* inp = inputs->child; inp; inp = inp->next) {
						if (inp->type == JSON_STRING)
							game.inputTypes.push_back(inp->text);
					}
				}
			}
		}
		for (Json* c = node->child; c; c = c->next)
			ParseGameDetailNode(c, game);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			ParseGameDetailNode(c, game);
	}
}

void ParseShelvesNode(const Json* node, const std::string& fallbackTitle, std::vector<LunaShelf>& shelves) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		Json* children = JsonGet(node, "widgets");
		std::string type = JsonExactString(node, "type");
		if (children && children->type == JSON_ARRAY && !IsIgnoredWidgetType(type)) {
			LunaShelf recent;
			recent.title = RowTitle(node, fallbackTitle);
			recent.rowType = type;
			recent.recentlyPlayed = true;
			LunaShelf other;
			other.title = recent.title;
			other.rowType = type;
			other.recentlyPlayed = false;
			bool recentRow = IsRecentWidget(node);
			for (Json* child = children->child; child; child = child->next) {
				std::string childType = JsonExactString(child, "type");
				if (IsIgnoredWidgetType(childType) ||
					childType.find("GENRE") != std::string::npos ||
					childType.find("BANNER") != std::string::npos ||
					childType.find("EMPTY") != std::string::npos ||
					childType.find("BUTTON") != std::string::npos ||
					JsonArraySize(JsonGet(child, "widgets")) > 0) {
					continue;
				}
				LunaGame game = ExtractGame(child);
				if (!LooksLikeGameTile(childType, game))
					continue;
				if (childType == "RECENTLY_PLAYED_TILE")
					ParseGameDetailNode(child, game);
				if (!CanOpenGame(game) && game.detailServiceToken.empty() && game.playServiceToken.empty())
					continue;
				if (recentRow || IsRecentWidget(child))
					recent.games.push_back(game);
				else
					other.games.push_back(game);
			}
			if (!recent.games.empty())
				shelves.push_back(recent);
			if (!other.games.empty())
				shelves.push_back(other);
		}
		for (Json* c = node->child; c; c = c->next)
			ParseShelvesNode(c, fallbackTitle, shelves);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			ParseShelvesNode(c, fallbackTitle, shelves);
	}
}

void FindFirstProfileId(const Json* node, std::string& profileId) {
	if (!node || !profileId.empty())
		return;
	if (node->type == JSON_OBJECT) {
		static const char* const keys[] = {"profileId", "playerProfileId"};
		std::string found = FirstString(node, keys, 2);
		if (!found.empty()) {
			profileId = found;
			return;
		}
		for (Json* c = node->child; c; c = c->next) {
			FindFirstProfileId(c, profileId);
			if (!profileId.empty())
				return;
		}
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next) {
			FindFirstProfileId(c, profileId);
			if (!profileId.empty())
				return;
		}
	}
}

std::string FirstAvatarUrl(const Json* obj) {
	if (!obj || obj->type != JSON_OBJECT)
		return std::string();
	static const char* const keys[] = {"avatarUrl", "imageUrl", "iconUrl", "avatar"};
	for (size_t i = 0; i < 4; i++) {
		Json* v = JsonGet(obj, keys[i]);
		if (!v)
			continue;
		if (v->type == JSON_STRING && !v->text.empty())
			return v->text;
		if (v->type == JSON_OBJECT) {
			std::string nested = JsonExactString(v, "url");
			if (!nested.empty())
				return nested;
		}
	}
	return std::string();
}

void CollectProfiles(const Json* node, std::vector<LunaProfile>& profiles) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		static const char* const idKeys[] = {"profileId", "playerProfileId"};
		static const char* const nameKeys[] = {"name", "displayName", "profileName", "gamerTag"};
		std::string id = FirstString(node, idKeys, 2);
		if (!id.empty()) {
			std::string name = FirstString(node, nameKeys, 4);
			std::string avatarUrl = FirstAvatarUrl(node);
			Json* defNode = JsonGet(node, "isDefault");
			if (!defNode)
				defNode = JsonGet(node, "default");
			bool isDefault = (defNode && defNode->type == JSON_BOOL && defNode->number != 0);

			size_t existing = profiles.size();
			for (size_t i = 0; i < profiles.size(); i++) {
				if (profiles[i].id == id) {
					existing = i;
					break;
				}
			}
			if (existing == profiles.size()) {
				LunaProfile profile;
				profile.id = id;
				profile.name = name;
				profile.avatarUrl = avatarUrl;
				profile.isDefault = isDefault;
				profiles.push_back(profile);
			} else {
				if (profiles[existing].name.empty() && !name.empty())
					profiles[existing].name = name;
				if (profiles[existing].avatarUrl.empty() && !avatarUrl.empty())
					profiles[existing].avatarUrl = avatarUrl;
				if (isDefault)
					profiles[existing].isDefault = true;
			}
		}
		for (Json* c = node->child; c; c = c->next)
			CollectProfiles(c, profiles);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			CollectProfiles(c, profiles);
	}
}

void FindPurchaseRequired(const Json* node, bool& purchaseRequired) {
	if (!node || purchaseRequired)
		return;
	if (node->type == JSON_OBJECT) {
		if (JsonExactString(node, "type") == "PRODUCT_DETAIL_PRIMARY_BUTTON") {
			std::string target = JsonExactString(node, "target");
			if (target == "PURCHASE_DETAIL") {
				purchaseRequired = true;
				return;
			}
			Json* actions = JsonGet(node, "actions");
			if (actions && actions->type == JSON_ARRAY) {
				for (Json* a = actions->child; a; a = a->next) {
					if (JsonExactString(a, "target") == "PURCHASE_DETAIL") {
						purchaseRequired = true;
						return;
					}
				}
			}
		}
		for (Json* c = node->child; c; c = c->next)
			FindPurchaseRequired(c, purchaseRequired);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			FindPurchaseRequired(c, purchaseRequired);
	}
}

void CollectLazyNodes(Json* node, std::vector<Json*>& out) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		std::string type = JsonExactString(node, "type");
		std::string metaType = JsonExactString(node, "__type");
		bool collection = StartsWith(metaType, "CollectionProxy") ||
			type == "CAROUSEL" || IsRecentWidget(node);
		if (collection && !IsIgnoredWidgetType(type) && type != "RECENTLY_PLAYED_TILE" &&
			JsonArraySize(JsonGet(node, "widgets")) == 0 &&
			(!JsonExactString(node, "serviceToken").empty() || !JsonExactString(node, "id").empty())) {
			out.push_back(node);
		}
		for (Json* c = node->child; c; c = c->next)
			CollectLazyNodes(c, out);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			CollectLazyNodes(c, out);
	}
}

void CollectNavTabs(const Json* node, std::set<std::string>& seen,
	std::vector<std::pair<std::string, std::string> >& tabs) {
	if (!node)
		return;
	if (node->type == JSON_OBJECT) {
		std::string type = JsonExactString(node, "type");
		if (type == "NAV_ITEM" || type == "NAV_SECONDARY_ITEM") {
			static const char* const labelKeys[] = {"text", "title", "ariaLabel"};
			std::string label = FirstString(JsonGet(node, "presentationData"), labelKeys, 3);
			std::string token = FirstActionToken(node);
			if (!token.empty() && seen.insert(token).second)
				tabs.push_back(std::make_pair(label, token));
		}
		for (Json* c = node->child; c; c = c->next)
			CollectNavTabs(c, seen, tabs);
	} else if (node->type == JSON_ARRAY) {
		for (Json* c = node->child; c; c = c->next)
			CollectNavTabs(c, seen, tabs);
	}
}

std::string TabTitle(const std::string& pageType, const std::string& label) {
	if (!label.empty())
		return label;
	if (pageType == "landing_home")
		return "Home";
	if (pageType == "landing_game_night")
		return "Game Night";
	if (pageType == "landing_library")
		return "Library";
	if (pageType == "landing_about")
		return "About Luna";
	return "Luna";
}

bool GetPage(const LunaAccount& account, const std::string& pageContextJson,
	const std::string& serviceToken, std::string& bodyOut, std::string& error) {
	std::string body = "{\"timeout\":10000,\"featureScheme\":\"WEB_V1\",\"clientContext\":" +
		ClientContextJson() + ",\"inputContext\":{\"gamepadTypes\":[]},\"dynamicFeatures\":[]";
	if (!pageContextJson.empty())
		body += ",\"pageContext\":" + pageContextJson;
	if (!serviceToken.empty())
		body += ",\"serviceToken\":" + JsonQuote(serviceToken);
	body += "}";
	HttpResponse response;
	if (!ProxyCall(account, "getPage", body, response, error))
		return false;
	bodyOut = response.body;
	return true;
}

void ResolveLazyCollections(const LunaAccount& account, Json* page, size_t maxWidgets) {
	DecodeEmbeddedJson(page);
	std::set<std::string> requested;
	for (int depth = 0; depth < 4 && requested.size() < maxWidgets && !g_quitRequested; depth++) {
		std::vector<Json*> pending;
		CollectLazyNodes(page, pending);
		bool resolved = false;
		for (size_t i = 0; i < pending.size() && requested.size() < maxWidgets && !g_quitRequested; i++) {
			Json* node = pending[i];
			std::string token = JsonExactString(node, "serviceToken");
			std::string id = JsonExactString(node, "id");
			std::string key = token.empty() ? id : token;
			if (key.empty() || !requested.insert(key).second)
				continue;
			std::string body = "{\"timeout\":10000,\"featureScheme\":\"WEB_V1\",\"clientContext\":" +
				ClientContextJson() + ",\"dynamicFeatures\":[]";
			if (!token.empty()) {
				body += ",\"serviceToken\":" + JsonQuote(token);
			} else {
				Json* ctx = JsonGet(page, "pageContext");
				if (!ctx || ctx->type != JSON_OBJECT)
					continue;
				body += ",\"pageContext\":" + JsonSerialize(ctx) +
					",\"widgetId\":" + JsonQuote(id);
			}
			body += "}";
			HttpResponse response;
			std::string error;
			if (!ProxyCall(account, "getWidget", body, response, error))
				continue;
			Json* wroot = JsonParse(response.body);
			if (!wroot)
				continue;
			DecodeEmbeddedJson(wroot);
			Json* widget = JsonGet(wroot, "widget");
			if (widget && widget->type == JSON_OBJECT) {
				Json* oldData = JsonGet(node, "presentationData");
				Json* newData = JsonGet(widget, "presentationData");
				if (oldData && oldData->type == JSON_OBJECT && newData && newData->type == JSON_OBJECT) {
					Json* oldCopy = CloneJson(oldData);
					MergeJsonObject(newData, oldCopy, false);
					JsonFree(oldCopy);
				}
				MergeJsonObject(node, widget, true);
				resolved = true;
			}
			JsonFree(wroot);
		}
		if (!resolved)
			break;
	}
}

void InitSessionIdentifiers(LunaAccount& account) {
	if (account.deviceSerial.empty()) {
		for (size_t i = 0; i < MARKET_COUNT; i++) {
			std::string ubid = CookieValue(account.cookies,
				std::string("ubid-") + MARKET_TABLE[i].cookieSuffix);
			if (!ubid.empty()) {
				account.deviceSerial = ubid;
				break;
			}
		}
		if (account.deviceSerial.empty())
			account.deviceSerial = RandomAmazonId();
	}
	if (account.sessionId.empty()) {
		std::string sid = CookieValue(account.cookies, "session-id");
		account.sessionId = sid.empty() ? RandomAmazonId() : sid;
	}
	if (account.tdi.empty())
		account.tdi = RandomUuid();
}

void SortRegions(std::vector<LunaRegion>& regions) {
	for (size_t i = 1; i < regions.size(); i++) {
		LunaRegion current = regions[i];
		size_t j = i;
		while (j > 0) {
			bool prevNeg = (regions[j - 1].latencyMs < 0);
			bool curNeg = (current.latencyMs < 0);
			bool shouldSwap = false;
			if (prevNeg != curNeg)
				shouldSwap = prevNeg;
			else
				shouldSwap = (regions[j - 1].latencyMs > current.latencyMs);
			if (!shouldSwap)
				break;
			regions[j] = regions[j - 1];
			j--;
		}
		regions[j] = current;
	}
}

bool ParsePositiveIntClamped(const Json* obj, const char* key, int maximum, int& out) {
	Json* val = JsonGet(obj, key);
	if (!val)
		return false;
	double n = 0.0;
	if (val->type == JSON_NUMBER)
		n = val->number;
	else if (val->type == JSON_STRING)
		n = strtod(val->text.c_str(), nullptr);
	else
		return false;
	// Guard against NaN/Inf without depending on C++11 std::isfinite.
	if (!(n == n) || n < 1.0 || n > (double)maximum)
		return false;
	int rounded = (int)n;
	if ((double)rounded < n)
		rounded++;
	out = rounded;
	return true;
}

void EnsureMarketDefaults(LunaMarket& market) {
	LunaMarket def = LunaDefaultMarket();
	if (market.identityUrl.empty()) market.identityUrl = def.identityUrl;
	if (market.codeUrl.empty()) market.codeUrl = def.codeUrl;
	if (market.origin.empty()) market.origin = def.origin;
	if (market.proxy.empty()) market.proxy = def.proxy;
	if (market.marketplaceId.empty()) market.marketplaceId = def.marketplaceId;
	if (market.locale.empty()) market.locale = def.locale;
	if (market.country.empty()) market.country = def.country;
	if (market.timezone.empty()) market.timezone = def.timezone;
	if (market.cookieDomain.empty()) market.cookieDomain = def.cookieDomain;
}

}  // namespace

LunaMarket LunaDefaultMarket() {
	return MarketFromEntry(MARKET_TABLE[0]);
}

LunaMarket LunaFindMarket(const std::string& code) {
	for (size_t i = 0; i < MARKET_COUNT; i++) {
		if (_stricmp(code.c_str(), MARKET_TABLE[i].code) == 0 ||
			_stricmp(code.c_str(), MARKET_TABLE[i].country) == 0)
			return MarketFromEntry(MARKET_TABLE[i]);
	}
	return LunaDefaultMarket();
}

std::string LunaCookieHeader(const std::vector<LunaCookie>& cookies, const std::string& host) {
	std::string out;
	for (size_t i = 0; i < cookies.size(); i++) {
		if (cookies[i].name.empty())
			continue;
		if (!host.empty() && !DomainMatches(cookies[i].domain, host))
			continue;
		if (!out.empty())
			out += "; ";
		out += cookies[i].name + "=" + cookies[i].value;
	}
	return out;
}

std::string LunaMakeGamePageUri(const std::string& title, const std::string& asin) {
	std::string slug;
	for (size_t i = 0; i < title.size(); i++) {
		unsigned char c = (unsigned char)title[i];
		if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
			slug += (char)tolower(c);
		else if (!slug.empty() && slug[slug.size() - 1] != '-')
			slug += '-';
	}
	while (!slug.empty() && slug[slug.size() - 1] == '-')
		slug.erase(slug.size() - 1);
	return "game/" + (slug.empty() ? std::string("game") : slug) + "/" + asin;
}

LunaDevicePollOutcome LunaClassifyDevicePoll(int httpStatus, const std::string& body) {
	Json* root = JsonParse(body);
	Json* envelope = root ? JsonGet(root, "response") : nullptr;
	bool hasSuccess = false;
	std::string code;
	if (envelope) {
		Json* success = JsonGet(envelope, "success");
		hasSuccess = (success && success->type == JSON_OBJECT);
		Json* failure = JsonGet(envelope, "error");
		if (!failure && root)
			failure = JsonGet(root, "error");
		if (failure) {
			if (failure->type == JSON_STRING)
				code = failure->text;
			else if (failure->type == JSON_OBJECT)
				code = JsonExactString(failure, "code");
		}
	} else if (root) {
		Json* failure = JsonGet(root, "error");
		if (failure) {
			if (failure->type == JSON_STRING)
				code = failure->text;
			else if (failure->type == JSON_OBJECT)
				code = JsonExactString(failure, "code");
		}
	}
	JsonFree(root);
	if (httpStatus == 200 && hasSuccess)
		return LUNA_POLL_SUCCESS;
	if (httpStatus == 401 && (code == "Unauthorized" || code == "unauthorized"))
		return LUNA_POLL_PENDING;
	if (httpStatus == 429 || (httpStatus >= 500 && httpStatus <= 599))
		return LUNA_POLL_RETRY;
	return LUNA_POLL_REJECTED;
}

std::string LunaBuildCodePairBody(const std::string& serial) {
	return "{\"code_data\":{\"device_serial\":" + JsonQuote(serial) +
		",\"device_type\":" + JsonQuote(DEVICE_TYPE) +
		",\"domain\":\"Device\"},"
		"\"code_properties\":{\"code_duration\":\"600\",\"code_length\":\"5\"}}";
}

std::string LunaBuildRegistrationBody(const std::string& serial, const std::string& cookieDomain,
	const std::string& publicCode, const std::string& privateCode) {
	return "{\"requested_token_type\":[\"bearer\",\"mac_dms\",\"website_cookies\"],"
		"\"cookies\":{\"website_cookies\":[],\"domain\":" + JsonQuote(cookieDomain) + "},"
		"\"registration_data\":{"
		"\"domain\":\"Device\","
		"\"app_version\":" + JsonQuote(APP_VERSION_CODEPAIR) + ","
		"\"device_serial\":" + JsonQuote(serial) + ","
		"\"device_type\":" + JsonQuote(DEVICE_TYPE) + ","
		"\"device_name\":" + JsonQuote(DEVICE_NAME) + ","
		"\"os_version\":" + JsonQuote(OS_VERSION_CODEPAIR) + ","
		"\"software_version\":" + JsonQuote(SOFTWARE_VERSION_CODEPAIR) + ","
		"\"device_model\":" + JsonQuote(DEVICE_MODEL) + ","
		"\"app_name\":" + JsonQuote(APP_NAME) + "},"
		"\"auth_data\":{"
		"\"code_pair\":{\"public_code\":" + JsonQuote(publicCode) +
		",\"private_code\":" + JsonQuote(privateCode) + "},"
		"\"use_global_authentication\":\"true\"},"
		"\"requested_extensions\":[\"device_info\",\"customer_info\"]}";
}

bool LunaParseCodePair(const std::string& body, std::string& publicCode, std::string& privateCode,
	int& expiresIn, int& intervalSeconds) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	publicCode = JsonExactString(root, "public_code");
	privateCode = JsonExactString(root, "private_code");
	bool ok = !publicCode.empty() && !privateCode.empty() &&
		ParsePositiveIntClamped(root, "expires_in", 3600, expiresIn) &&
		ParsePositiveIntClamped(root, "polling_interval_in_seconds", 60, intervalSeconds);
	JsonFree(root);
	return ok;
}

bool LunaParseRegistration(const std::string& body, const std::string& fallbackDomain,
	std::vector<LunaCookie>& cookies, std::string& refreshToken, std::string& customerName) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* success = JsonGet(JsonGet(root, "response"), "success");
	Json* tokens = JsonGet(success, "tokens");
	refreshToken = JsonExactString(JsonGet(tokens, "bearer"), "refresh_token");
	Json* customer = JsonGet(JsonGet(success, "extensions"), "customer_info");
	customerName = JsonExactString(customer, "given_name");
	if (customerName.empty())
		customerName = JsonExactString(customer, "name");
	cookies.clear();
	ParseCookieArray(JsonGet(tokens, "website_cookies"), fallbackDomain, cookies);
	JsonFree(root);
	return !refreshToken.empty();
}

bool LunaParseExchangeCookies(const std::string& body, const std::string& domain,
	std::vector<LunaCookie>& cookies) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* cookieMap = JsonGet(JsonGet(JsonGet(root, "response"), "tokens"), "cookies");
	Json* byDomain = JsonGet(cookieMap, domain.c_str());
	cookies.clear();
	ParseCookieArray(byDomain, domain, cookies);
	JsonFree(root);
	return !cookies.empty();
}

bool LunaParseAccessToken(const std::string& body, std::string& token, std::string& invalidReason) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	token = JsonExactString(root, "token");
	invalidReason = JsonExactString(root, "invalidReason");
	Json* validNode = JsonGet(root, "valid");
	bool valid = (validNode && validNode->type == JSON_BOOL && validNode->number != 0);
	JsonFree(root);
	return valid && !token.empty();
}

bool LunaParseAppConfig(const std::string& body, LunaAccount& account) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* endpoints = JsonGet(root, "endpoints");
	std::string proxy = JsonExactString(endpoints, "clientProxy");
	if (!proxy.empty())
		account.market.proxy = proxy;
	std::string origin = JsonExactString(endpoints, "horizonte");
	if (!origin.empty())
		account.market.origin = origin;

	account.regions.clear();
	Json* supported = JsonGet(endpoints, "supportedRegions");
	if (supported && supported->type == JSON_ARRAY) {
		for (Json* item = supported->child; item; item = item->next) {
			LunaRegion region;
			region.region = JsonExactString(item, "region");
			region.endpoint = JsonExactString(item, "endpoint");
			region.endpointUrl = JsonExactString(item, "endpointUrl");
			if (!region.region.empty() && !region.endpointUrl.empty())
				account.regions.push_back(region);
		}
	}

	std::string marketplace = JsonExactString(root, "marketplaceId");
	if (!marketplace.empty())
		account.market.marketplaceId = marketplace;
	std::string tdi = JsonExactString(root, "tdi");
	if (!tdi.empty())
		account.tdi = tdi;

	Json* initial = JsonGet(root, "initialPageContext");
	account.initialPageId = JsonExactString(initial, "pageId");
	std::string initType = JsonExactString(initial, "pageType");
	if (!initType.empty())
		account.initialPageType = initType;

	Json* profile = JsonGet(root, "profilePageContext");
	account.profilePageId = JsonExactString(profile, "pageId");
	std::string profType = JsonExactString(profile, "pageType");
	if (!profType.empty())
		account.profilePageType = profType;

	account.protocolFeatures.clear();
	Json* features = JsonGet(root, "features");
	if (features && features->type == JSON_OBJECT) {
		for (Json* f = features->child; f; f = f->next) {
			Json* forward = JsonGet(f, "forwardToProtocol");
			Json* value = JsonGet(f, "value");
			if (forward && forward->type == JSON_BOOL && forward->number != 0 &&
				value && value->type == JSON_STRING) {
				account.protocolFeatures.push_back(std::make_pair(f->key, value->text));
			}
		}
	}
	JsonFree(root);
	return true;
}

bool LunaParseProfileId(const std::string& body, std::string& profileId) {
	Json* root = JsonParse(body);
	if (!root)
		return false;
	DecodeEmbeddedJson(root);
	profileId.clear();
	FindFirstProfileId(root, profileId);
	JsonFree(root);
	return !profileId.empty();
}

bool LunaParseProfiles(const std::string& body, std::vector<LunaProfile>& profiles) {
	profiles.clear();
	Json* root = JsonParse(body);
	if (!root)
		return false;
	DecodeEmbeddedJson(root);
	CollectProfiles(root, profiles);
	JsonFree(root);
	return !profiles.empty();
}

bool LunaSelectProfile(LunaAccount& account, const std::string& profileId, std::string& error) {
	if (profileId.empty()) {
		error = "empty profileId";
		return false;
	}
	HttpResponse loginResponse;
	std::string loginBody = "{\"profileId\":" + JsonQuote(profileId) + "}";
	if (!ProxyCall(account, "player/playerLogin", loginBody, loginResponse, error))
		return false;
	std::string token;
	if (!LunaParseProfileLogin(loginResponse.body, token)) {
		error = "invalid player/playerLogin response";
		return false;
	}
	account.profileId = profileId;
	account.selectedProfileId = profileId;
	account.profileToken = token;
	Log("Luna profile selected: %s", profileId.c_str());
	return true;
}

bool LunaParseProfileLogin(const std::string& body, std::string& profileToken) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	profileToken = JsonExactString(root, "token");
	JsonFree(root);
	return !profileToken.empty();
}

bool LunaParseShelves(const std::string& body, const std::string& fallbackTitle,
	std::vector<LunaShelf>& shelves) {
	Json* root = JsonParse(body);
	if (!root)
		return false;
	DecodeEmbeddedJson(root);
	ParseShelvesNode(root, fallbackTitle, shelves);
	JsonFree(root);
	return true;
}

bool LunaParseGameDetail(const std::string& body, LunaGame& game) {
	Json* root = JsonParse(body);
	if (!root)
		return false;
	DecodeEmbeddedJson(root);
	ParseGameDetailNode(root, game);
	JsonFree(root);
	return true;
}

bool LunaParseJob(const std::string& body, LunaJob& job) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	job = LunaJob();
	job.rawStatus = JsonExactString(root, "status");
	Json* retry = JsonGet(root, "retryAfterMs");
	if (retry && retry->type == JSON_NUMBER)
		job.retryAfterMs = (int)retry->number;
	Json* position = JsonGet(root, "positionInLine");
	if (position && position->type == JSON_NUMBER)
		job.queuePosition = (int)position->number;
	Json* expectedWait = JsonGet(root, "expectedWaitTimeSeconds");
	if (expectedWait && expectedWait->type == JSON_NUMBER)
		job.expectedWaitSeconds = (int)expectedWait->number;

	Json* session = JsonGet(root, "gameSession");
	if (session && session->type == JSON_OBJECT) {
		job.sessionId = JsonExactString(session, "sessionId");
		job.connectionId = JsonExactString(session, "connectionId");
		job.region = JsonExactString(session, "region");
		job.routing = JsonExactString(session, "routing");
		Json* answer = JsonGet(session, "signalingResponse");
		Json* parsedAnswer = nullptr;
		if (answer && answer->type == JSON_STRING) {
			parsedAnswer = JsonParse(answer->text);
			answer = parsedAnswer;
		}
		if (answer && answer->type == JSON_OBJECT)
			job.answerSdp = JsonExactString(answer, "sdp");
		JsonFree(parsedAnswer);
	}

	if (job.rawStatus == "COMPLETED_SUCCEEDED" && !job.answerSdp.empty()) {
		job.state = LUNA_JOB_READY;
	} else if (job.rawStatus.find("FAIL") != std::string::npos ||
		job.rawStatus.find("CANCEL") != std::string::npos ||
		job.rawStatus == "COMPLETED_SUCCEEDED") {
		job.state = LUNA_JOB_FAILED;
		job.failure = JsonString(root, "failureReason");
		if (job.failure.empty())
			job.failure = JsonString(root, "errorCode");
		if (job.failure.empty())
			job.failure = JsonString(root, "message");
		if (job.failure.empty())
			job.failure = job.rawStatus;
	} else if (job.queuePosition > 0 || job.rawStatus.find("QUEUE") != std::string::npos) {
		job.state = LUNA_JOB_QUEUED;
	} else {
		job.state = LUNA_JOB_PENDING;
	}
	JsonFree(root);
	return true;
}

bool LunaParseCreateJobResponse(const std::string& body, std::string& jobId, int& errorCode,
	std::string& errorMessage) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		errorCode = 0;
		errorMessage = "invalid JSON response";
		return false;
	}
	jobId = JsonExactString(root, "gameSessionJobId");
	errorCode = (int)JsonNumber(root, "errorCode", 0);
	JsonFree(root);
	if (!jobId.empty()) {
		errorMessage.clear();
		return true;
	}
	if (errorCode == 151)
		errorMessage = "a Luna game session is already active on this profile";
	else if (errorCode == 150 || errorCode == 152 || errorCode == 154)
		errorMessage = "concurrent game session limit reached";
	else if (errorCode == 153)
		errorMessage = "save slot selection required before launching this game";
	else if (errorCode != 0)
		errorMessage = "createGameSessionJob failed (code " + FormatInt(errorCode) + ")";
	else
		errorMessage = "createGameSessionJob returned no job id";
	return false;
}

bool LunaParsePinChallenge(const std::string& body, bool& required) {
	Json* root = JsonParse(body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* challenge = JsonGet(root, "challenge");
	if (challenge && challenge->type == JSON_BOOL) {
		required = (challenge->number != 0);
	} else if (challenge && challenge->type == JSON_STRING) {
		const std::string& v = challenge->text;
		required = (v != "ALLOW" && v != "NONE" && v != "false" && v != "FALSE");
	} else {
		required = true;
	}
	JsonFree(root);
	return true;
}

std::string LunaBuildCreateJobBody(const LunaAccount& account, const LunaGame& game,
	const std::string& offerSdp, const std::vector<std::string>& requestedChannels,
	const std::vector<LunaRegion>& regions, const std::string& preferredRegion,
	const std::string& dataUsage) {
	std::string featuresJson = "[";
	for (size_t i = 0; i < account.protocolFeatures.size(); i++) {
		if (i > 0)
			featuresJson += ",";
		featuresJson += "{\"name\":" + JsonQuote(account.protocolFeatures[i].first) +
			",\"value\":" + JsonQuote(account.protocolFeatures[i].second) + "}";
	}
	featuresJson += "]";

	std::string channelsJson = "[";
	for (size_t i = 0; i < requestedChannels.size(); i++) {
		if (i > 0)
			channelsJson += ",";
		channelsJson += JsonQuote(requestedChannels[i]);
	}
	channelsJson += "]";

	std::string signaling =
		"{\"type\":\"offer\",\"sdp\":" + JsonQuote(offerSdp) +
		",\"extras\":{\"features\":" + featuresJson +
		",\"clientContext\":" + BrowserMetadataJson() +
		",\"requestedChannels\":" + channelsJson + "}}";

	std::string latenciesJson = "[";
	bool firstLatency = true;
	for (size_t i = 0; i < regions.size(); i++) {
		if (regions[i].latencyMs < 0)
			continue;
		if (!firstLatency)
			latenciesJson += ",";
		firstLatency = false;
		latenciesJson += "{\"endpoint\":" + JsonQuote(regions[i].endpoint) +
			",\"endpointUrl\":" + JsonQuote(regions[i].endpointUrl) +
			",\"region\":" + JsonQuote(regions[i].region) +
			",\"latencyMs\":" + FormatInt(regions[i].latencyMs) + "}";
	}
	latenciesJson += "]";

	std::string chosen = preferredRegion;
	if ((chosen.empty() || chosen == "Auto") && !regions.empty() && regions[0].latencyMs >= 0)
		chosen = regions[0].region;
	std::string preferencesJson = "[]";
	if (!chosen.empty() && chosen != "Auto")
		preferencesJson = "[{\"region\":" + JsonQuote(chosen) + "}]";

	std::string stage = game.productStage.empty() ? std::string("Release") : game.productStage;
	std::string quality = dataUsage.empty() ? std::string("STANDARD") : dataUsage;

	return "{\"timeout\":10000"
		",\"gameId\":" + JsonQuote(game.gameId) +
		",\"playToken\":" + JsonQuote(game.playToken) +
		",\"productStage\":" + JsonQuote(stage) +
		",\"signalingRequest\":" + JsonQuote(signaling) +
		",\"regionLatencies\":" + latenciesJson +
		",\"regionPreferences\":" + preferencesJson +
		",\"transferRequest\":false"
		",\"revokeProfileActivityRequest\":false"
		",\"clientFeatures\":{\"dataUsage\":" + JsonQuote(quality) + ",\"routing\":[\"TURN\"]}"
		",\"clientContext\":" + ClientContextJson() + "}";
}

bool LunaDeviceLogin(LunaAccount& account) {
	if (g_quitRequested)
		return false;
	EnsureMarketDefaults(account.market);
	account.serial = NewSerial();
	account.cookies.clear();
	account.refreshToken.clear();
	account.customerName.clear();

	std::vector<std::string> headers = AmazonHeaders(account.market);
	std::string createBody = LunaBuildCodePairBody(account.serial);
	HttpResponse response;
	std::string error;
	if (!HttpRequest("POST", account.market.identityUrl + "/auth/create/codepair",
		headers, createBody, nullptr, response, error) || response.status != 200) {
		Log("Luna auth: codepair failed HTTP %d %s", response.status, error.c_str());
		return false;
	}

	std::string publicCode, privateCode;
	int expiresIn = 0, intervalSeconds = 0;
	if (!LunaParseCodePair(response.body, publicCode, privateCode, expiresIn, intervalSeconds)) {
		Log("Luna auth: incomplete codepair response");
		return false;
	}

	DWORD deadline = Ms() + (DWORD)expiresIn * 1000;
	UiShowCode(account.market.codeUrl.c_str(), publicCode.c_str());
	UiSetStatus("Sign in at Amazon with the displayed code");

	std::string regBody = LunaBuildRegistrationBody(account.serial, account.market.cookieDomain,
		publicCode, privateCode);
	int pollDelay = (intervalSeconds < 4) ? intervalSeconds : 4;
	if (pollDelay < 1)
		pollDelay = 1;
	int delay = pollDelay;

	while ((LONG)(deadline - Ms()) > 0 && !g_quitRequested) {
		DWORD sleepEnd = Ms() + (DWORD)delay * 1000;
		if ((LONG)(sleepEnd - deadline) > 0)
			sleepEnd = deadline;
		while ((LONG)(sleepEnd - Ms()) > 0 && !g_quitRequested)
			Sleep(100);
		if (g_quitRequested || (LONG)(deadline - Ms()) <= 0)
			break;

		HttpResponse poll;
		if (!HttpRequest("POST", account.market.identityUrl + "/auth/register",
			headers, regBody, nullptr, poll, error)) {
			delay = (delay * 2 < 60) ? (delay * 2) : 60;
			continue;
		}
		LunaDevicePollOutcome outcome = LunaClassifyDevicePoll(poll.status, poll.body);
		if (outcome == LUNA_POLL_SUCCESS) {
			if (!LunaParseRegistration(poll.body, account.market.cookieDomain,
				account.cookies, account.refreshToken, account.customerName)) {
				Log("Luna auth: registration missing refresh token");
				UiHideCode();
				return false;
			}
			if (account.cookies.empty()) {
				std::string exchangeError;
				if (!RefreshCookies(account, account.cookies, exchangeError)) {
					Log("Luna auth: %s", exchangeError.c_str());
					UiHideCode();
					return false;
				}
			}
			if (g_quitRequested) {
				DeregisterDevice(account);
				account.cookies.clear();
				account.refreshToken.clear();
				UiHideCode();
				return false;
			}
			UiHideCode();
			Log("Luna auth: registered (%u cookies)", (unsigned)account.cookies.size());
			return true;
		}
		if (outcome == LUNA_POLL_PENDING) {
			delay = pollDelay;
			continue;
		}
		if (outcome == LUNA_POLL_RETRY) {
			delay = (delay * 2 < 60) ? (delay * 2) : 60;
			continue;
		}
		Log("Luna auth: registration rejected: %s", AmazonErrorMessage(poll).c_str());
		UiHideCode();
		return false;
	}

	UiHideCode();
	return false;
}

bool LunaSignIn(LunaAccount& account, std::string& error) {
	return LunaSignIn(account, error, nullptr);
}

bool LunaSignIn(LunaAccount& account, std::string& error, bool* authRejected) {
	if (authRejected)
		*authRejected = false;
	EnsureMarketDefaults(account.market);
	if (account.cookies.empty()) {
		int exchangeStatus = 0;
		if (!RefreshCookies(account, account.cookies, error, &exchangeStatus)) {
			if (authRejected && (account.refreshToken.empty() ||
				exchangeStatus == 400 || exchangeStatus == 401 || exchangeStatus == 403))
				*authRejected = true;
			if (error.empty())
				error = "no Amazon cookies available";
			return false;
		}
	}
	InitSessionIdentifiers(account);

	std::string tokenUrl = account.market.origin + "/token";
	std::string tokenHost = HostOf(tokenUrl);
	bool gotToken = false;
	bool tokenAuthRejected = false;
	for (int attempt = 0; attempt < 2; attempt++) {
		std::string cookieHeader = LunaCookieHeader(account.cookies, tokenHost);
		if (cookieHeader.empty()) {
			error = "no Amazon cookies for " + tokenHost;
			tokenAuthRejected = true;
		} else {
			std::vector<std::string> headers;
			headers.push_back("User-Agent: " + std::string(BROWSER_UA));
			headers.push_back("Cookie: " + cookieHeader);
			headers.push_back("Accept: application/json");
			headers.push_back("Content-Type: application/json");
			headers.push_back("Referer: " + account.market.origin + "/");
			HttpResponse response;
			std::string httpError;
			if (!HttpRequest("GET", tokenUrl, headers, "", nullptr, response, httpError)) {
				error = "/token failed: " + httpError;
				return false;
			}
			if (response.status == 200) {
				std::string invalidReason;
				if (LunaParseAccessToken(response.body, account.accessToken, invalidReason)) {
					gotToken = true;
					break;
				}
				error = invalidReason.empty() ? "session token invalid" : ("session token invalid: " + invalidReason);
				tokenAuthRejected = true;
				Log("Luna auth: /token returned invalid session (%s), attempt %d", error.c_str(), attempt + 1);
			} else if (response.status == 401 || response.status == 403) {
				error = "Amazon session rejected (HTTP " + FormatInt(response.status) + ")";
				tokenAuthRejected = true;
				Log("Luna auth: /token HTTP %d, attempt %d", response.status, attempt + 1);
			} else {
				error = "/token HTTP " + FormatInt(response.status);
				return false;
			}
		}
		if (attempt == 0 && !account.refreshToken.empty()) {
			std::string exchangeError;
			int exchangeStatus = 0;
			if (RefreshCookies(account, account.cookies, exchangeError, &exchangeStatus)) {
				Log("Luna auth: refreshed cookies via refresh_token (%u cookies)", (unsigned)account.cookies.size());
				tokenAuthRejected = false;
				continue;
			}
			Log("Luna auth: cookie refresh failed (%s, HTTP %d)", exchangeError.c_str(), exchangeStatus);
			error = exchangeError;
			if (exchangeStatus != 400 && exchangeStatus != 401 && exchangeStatus != 403)
				tokenAuthRejected = false;
		}
		break;
	}
	if (!gotToken) {
		if (authRejected && tokenAuthRejected)
			*authRejected = true;
		return false;
	}

	// getAppConfig with NA/EU proxy fallback.
	std::string primaryProxy = account.market.proxy;
	HttpResponse configResponse;
	std::string firstError;
	bool gotConfig = ProxyCall(account, "getAppConfig", "{\"stageOverride\":\"Prod\"}",
		configResponse, firstError);
	if (!gotConfig) {
		account.market.proxy = (primaryProxy == PROXY_NA) ? PROXY_EUROPE : PROXY_NA;
		std::string secondError;
		gotConfig = ProxyCall(account, "getAppConfig", "{\"stageOverride\":\"Prod\"}",
			configResponse, secondError);
		if (!gotConfig) {
			account.market.proxy = primaryProxy;
			error = firstError;
			return false;
		}
	}
	if (!LunaParseAppConfig(configResponse.body, account)) {
		error = "invalid getAppConfig response";
		return false;
	}

	// Profile selection (best effort: catalog still works without a profile token).
	account.profiles.clear();
	if (!account.profilePageId.empty()) {
		std::string pageCtx = "{\"pageId\":" + JsonQuote(account.profilePageId) +
			",\"pageType\":" + JsonQuote(account.profilePageType) + "}";
		std::string pageBody, pageError;
		if (GetPage(account, pageCtx, "", pageBody, pageError)) {
			LunaParseProfiles(pageBody, account.profiles);
			if (account.profiles.empty())
				LunaParseProfileId(pageBody, account.profileId);
		} else {
			Log("Luna profile page failed: %s", pageError.c_str());
		}
	}
	if (account.profiles.empty()) {
		LunaProfile fallback;
		fallback.id = account.profileId;
		fallback.name = account.customerName.empty() ? "Player 1" : account.customerName;
		fallback.isDefault = true;
		account.profiles.push_back(fallback);
	}
	std::string targetProfileId;
	if (!account.selectedProfileId.empty()) {
		for (size_t i = 0; i < account.profiles.size(); i++) {
			if (account.profiles[i].id == account.selectedProfileId) {
				targetProfileId = account.profiles[i].id;
				break;
			}
		}
	}
	if (targetProfileId.empty()) {
		for (size_t i = 0; i < account.profiles.size(); i++) {
			if (account.profiles[i].isDefault && !account.profiles[i].id.empty()) {
				targetProfileId = account.profiles[i].id;
				break;
			}
		}
	}
	if (targetProfileId.empty()) {
		for (size_t i = 0; i < account.profiles.size(); i++) {
			if (!account.profiles[i].id.empty()) {
				targetProfileId = account.profiles[i].id;
				break;
			}
		}
	}
	if (!targetProfileId.empty()) {
		std::string loginError;
		if (!LunaSelectProfile(account, targetProfileId, loginError))
			Log("Luna profile login failed: %s", loginError.c_str());
	}

	Log("Luna signed in: regions=%u features=%u profiles=%u profile=%s",
		(unsigned)account.regions.size(),
		(unsigned)account.protocolFeatures.size(),
		(unsigned)account.profiles.size(),
		account.profileToken.empty() ? "none" : "ok");
	return true;
}

bool LunaFetchShelves(const LunaAccount& account, std::vector<LunaShelf>& shelves, std::string& error) {
	shelves.clear();
	std::string navCtx;
	if (account.initialPageId.empty())
		navCtx = "{\"pageType\":" + JsonQuote(account.initialPageType) + "}";
	else
		navCtx = "{\"pageId\":" + JsonQuote(account.initialPageId) +
			",\"pageType\":" + JsonQuote(account.initialPageType) + "}";

	std::string navBody;
	if (!GetPage(account, navCtx, "", navBody, error))
		return false;
	Json* navRoot = JsonParse(navBody);
	if (!navRoot) {
		error = "invalid navigation page JSON";
		return false;
	}
	DecodeEmbeddedJson(navRoot);
	ResolveLazyCollections(account, navRoot, 16);

	std::set<std::string> seenGames;
	std::vector<std::pair<size_t, size_t> > pendingDetails;

	std::vector<LunaShelf> pageShelves;
	ParseShelvesNode(navRoot, "Home", pageShelves);
	for (size_t s = 0; s < pageShelves.size(); s++) {
		LunaShelf filtered;
		filtered.title = pageShelves[s].title;
		filtered.rowType = pageShelves[s].rowType;
		filtered.recentlyPlayed = pageShelves[s].recentlyPlayed;
		for (size_t g = 0; g < pageShelves[s].games.size(); g++) {
			const LunaGame& game = pageShelves[s].games[g];
			std::string key = !game.detailServiceToken.empty() ? game.detailServiceToken
				: (!game.asin.empty() ? game.asin : game.title);
			if (key.empty() || !seenGames.insert(filtered.title + "|" + key).second)
				continue;
			if (game.title.empty())
				pendingDetails.push_back(std::make_pair(shelves.size(), filtered.games.size()));
			filtered.games.push_back(game);
		}
		if (!filtered.games.empty())
			shelves.push_back(filtered);
	}

	std::set<std::string> tabTokens;
	std::vector<std::pair<std::string, std::string> > tabs;
	CollectNavTabs(navRoot, tabTokens, tabs);
	JsonFree(navRoot);

	size_t maxTabs = (tabs.size() < 6) ? tabs.size() : 6;
	for (size_t i = 0; i < maxTabs && !g_quitRequested; i++) {
		std::string tabBody, tabError;
		if (!GetPage(account, "", tabs[i].second, tabBody, tabError)) {
			Log("Luna tab fetch failed: %s", tabError.c_str());
			continue;
		}
		Json* tabRoot = JsonParse(tabBody);
		if (!tabRoot)
			continue;
		std::string pageType = JsonExactString(JsonGet(tabRoot, "pageContext"), "pageType");
		if (pageType == "landing_search" || pageType == "landing_remote_play" ||
			pageType == "landing_about") {
			JsonFree(tabRoot);
			continue;
		}
		DecodeEmbeddedJson(tabRoot);
		ResolveLazyCollections(account, tabRoot, 16);
		std::vector<LunaShelf> tabShelves;
		ParseShelvesNode(tabRoot, TabTitle(pageType, tabs[i].first), tabShelves);
		JsonFree(tabRoot);

		for (size_t s = 0; s < tabShelves.size(); s++) {
			LunaShelf filtered;
			filtered.title = tabShelves[s].title;
			filtered.rowType = tabShelves[s].rowType;
			filtered.recentlyPlayed = tabShelves[s].recentlyPlayed;
			for (size_t g = 0; g < tabShelves[s].games.size(); g++) {
				const LunaGame& game = tabShelves[s].games[g];
				std::string key = !game.detailServiceToken.empty() ? game.detailServiceToken
					: (!game.asin.empty() ? game.asin : game.title);
				if (key.empty() || !seenGames.insert(filtered.title + "|" + key).second)
					continue;
				if (game.title.empty())
					pendingDetails.push_back(std::make_pair(shelves.size(), filtered.games.size()));
				filtered.games.push_back(game);
			}
			if (!filtered.games.empty())
				shelves.push_back(filtered);
		}
	}

	size_t maxDetails = (pendingDetails.size() < 40) ? pendingDetails.size() : 40;
	for (size_t i = 0; i < maxDetails && !g_quitRequested; i++) {
		LunaGame& game = shelves[pendingDetails[i].first].games[pendingDetails[i].second];
		if (!game.title.empty())
			continue;
		std::string token = !game.detailServiceToken.empty() ? game.detailServiceToken : game.playServiceToken;
		if (token.empty())
			continue;
		std::string detailBody, detailError;
		if (GetPage(account, "", token, detailBody, detailError))
			LunaParseGameDetail(detailBody, game);
	}

	std::vector<LunaShelf> finalShelves;
	for (size_t s = 0; s < shelves.size(); s++) {
		LunaShelf out;
		out.title = shelves[s].title;
		out.rowType = shelves[s].rowType;
		out.recentlyPlayed = shelves[s].recentlyPlayed;
		for (size_t g = 0; g < shelves[s].games.size(); g++) {
			if (CanOpenGame(shelves[s].games[g]))
				out.games.push_back(shelves[s].games[g]);
		}
		if (!out.games.empty())
			finalShelves.push_back(out);
	}
	shelves.swap(finalShelves);
	return true;
}

bool LunaFetchGameDetail(const LunaAccount& account, LunaGame& game, std::string& error) {
	if (!game.playToken.empty() && !game.gameId.empty())
		return true;
	game.playToken.clear();
	bool opened = false;
	bool purchaseRequired = false;

	for (int step = 0; step < 3; step++) {
		std::string pageCtx, token;
		if (step == 0) {
			if (game.detailServiceToken.empty())
				continue;
			token = game.detailServiceToken;
		} else if (step == 1) {
			if (game.pageUri.empty())
				continue;
			if (account.initialPageId.empty())
				pageCtx = "{\"pageUri\":" + JsonQuote(game.pageUri) + "}";
			else
				pageCtx = "{\"pageUri\":" + JsonQuote(game.pageUri) +
					",\"pageId\":" + JsonQuote(account.initialPageId) + "}";
		} else {
			if (game.playServiceToken.empty() || game.playServiceToken == game.detailServiceToken)
				continue;
			token = game.playServiceToken;
		}

		std::string body, stepError;
		if (!GetPage(account, pageCtx, token, body, stepError)) {
			Log("Luna game detail step %d failed: %s", step, stepError.c_str());
			continue;
		}
		opened = true;
		Json* root = JsonParse(body);
		if (root) {
			DecodeEmbeddedJson(root);
			ParseGameDetailNode(root, game);
			if (game.playToken.empty() || game.gameId.empty())
				FindPurchaseRequired(root, purchaseRequired);
			JsonFree(root);
		}
		if (!game.playToken.empty() && !game.gameId.empty())
			return true;
	}

	if (!opened)
		error = "could not open game detail page";
	else if (purchaseRequired)
		error = "game requires verifying subscription offer on Amazon Luna";
	else
		error = "no launch command (playToken/gameId) returned for this game";
	return false;
}

int LunaPingRegion(const std::string& origin, const LunaRegion& region) {
	if (region.endpointUrl.empty())
		return -1;
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(BROWSER_UA));
	if (!origin.empty())
		headers.push_back("Origin: " + origin);
	uint64_t nowMs = UnixTime() * 1000ULL;
	std::string url = region.endpointUrl + "?timestamp=" + FormatUint64(nowMs);
	DWORD started = Ms();
	HttpResponse response;
	std::string httpError;
	if (!HttpRequest("GET", url, headers, "", nullptr, response, httpError))
		return -1;
	int elapsed = (int)(Ms() - started);
	return response.status == 200 ? elapsed : -1;
}

std::vector<LunaRegion> LunaMeasureRegions(const LunaAccount& account) {
	std::vector<LunaRegion> regions = account.regions;

	for (size_t i = 0; i < regions.size() && !g_quitRequested; i++) {
		int best = -1;
		for (int attempt = 0; attempt < 2 && !g_quitRequested; attempt++) {
			int elapsed = LunaPingRegion(account.market.origin, regions[i]);
			if (elapsed < 0)
				break;
			if (best < 0 || elapsed < best)
				best = elapsed;
		}
		regions[i].latencyMs = best;
	}
	SortRegions(regions);
	return regions;
}

bool LunaIsPinChallengeRequired(const LunaAccount& account, bool& required, std::string& error) {
	HttpResponse response;
	if (!ProxyCall(account, "isPinChallengeRequired",
		"{\"actions\":[\"LAUNCH_GAME_10PLUS\"]}", response, error))
		return false;
	if (!LunaParsePinChallenge(response.body, required)) {
		error = "invalid isPinChallengeRequired response";
		return false;
	}
	return true;
}

bool LunaCreateSessionJob(const LunaAccount& account, const LunaGame& game, const std::string& offerSdp,
	const std::vector<std::string>& requestedChannels, const std::vector<LunaRegion>& regions,
	std::string& jobId, std::string& error) {
	return LunaCreateSessionJob(account, game, offerSdp, requestedChannels, regions,
		"", "STANDARD", jobId, error);
}

bool LunaCreateSessionJob(const LunaAccount& account, const LunaGame& game, const std::string& offerSdp,
	const std::vector<std::string>& requestedChannels, const std::vector<LunaRegion>& regions,
	const std::string& preferredRegion, const std::string& dataUsage,
	std::string& jobId, std::string& error) {
	jobId.clear();
	if (game.gameId.empty() || game.playToken.empty()) {
		error = "missing gameId or playToken";
		return false;
	}
	std::string body = LunaBuildCreateJobBody(account, game, offerSdp, requestedChannels,
		regions, preferredRegion, dataUsage);
	HttpResponse response;
	if (!ProxyCall(account, "createGameSessionJob", body, response, error))
		return false;
	int errorCode = 0;
	return LunaParseCreateJobResponse(response.body, jobId, errorCode, error);
}

bool LunaGetSessionJob(const LunaAccount& account, const std::string& jobId, LunaJob& job) {
	std::string body = "{\"gameSessionJobId\":" + JsonQuote(jobId) + "}";
	HttpResponse response;
	std::string error;
	if (!ProxyCall(account, "getGameSessionJob", body, response, error))
		return false;
	return LunaParseJob(response.body, job);
}

void LunaCancelSessionJob(const LunaAccount& account, const std::string& jobId) {
	if (jobId.empty())
		return;
	std::string body = "{\"timeout\":10000,\"jobId\":" + JsonQuote(jobId) + "}";
	HttpResponse response;
	std::string error;
	if (!ProxyCall(account, "cancelGameSessionJob", body, response, error))
		Log("Luna cancelGameSessionJob failed: %s", error.c_str());
}

bool LunaTerminateSession(const LunaAccount& account, const std::string& sessionId) {
	if (sessionId.empty())
		return false;
	std::string body = "{\"timeout\":10000,\"sessionIds\":[" + JsonQuote(sessionId) +
		"],\"terminationReason\":\"OVERLAY_EXIT\"}";
	HttpResponse response;
	std::string error;
	if (!ProxyCall(account, "terminateGameSession", body, response, error))
		return false;
	Json* root = JsonParse(response.body);
	if (!root)
		return false;
	bool ok = (JsonArraySize(JsonGet(root, "failedIds")) == 0 &&
		(int)JsonNumber(root, "errorCode", 0) == 0);
	JsonFree(root);
	return ok;
}
