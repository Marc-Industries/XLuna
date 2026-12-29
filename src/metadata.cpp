#include "metadata.h"
#include "http.h"
#include "json.h"
#include "platform.h"
#include <ctype.h>
#include <map>
#include <stdio.h>
#include <stdlib.h>
#include <vector>

namespace {

CRITICAL_SECTION g_metaLock;
bool g_metaLockReady = false;
std::map<std::string, ExternalGameMeta> g_metaCache;

const char* META_UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36";

std::string NormalizeTitle(const std::string& input) {
	std::string out;
	bool lastSpace = true;
	for (size_t i = 0; i < input.size(); i++) {
		unsigned char c = (unsigned char)input[i];
		if (c >= 'A' && c <= 'Z') {
			out += (char)(c + 32);
			lastSpace = false;
		} else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			out += (char)c;
			lastSpace = false;
		} else if (!lastSpace) {
			out += ' ';
			lastSpace = true;
		}
	}
	while (!out.empty() && out[out.size() - 1] == ' ')
		out.erase(out.size() - 1);
	return out;
}

std::string UrlEncodeSimple(const std::string& s) {
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	out.reserve(s.size() * 2);
	for (size_t i = 0; i < s.size(); i++) {
		unsigned char c = (unsigned char)s[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			(c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
			out += (char)c;
		} else if (c == ' ') {
			out += "%20";
		} else {
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

std::string StripHtml(const std::string& html) {
	std::string out;
	out.reserve(html.size());
	bool inTag = false;
	for (size_t i = 0; i < html.size(); i++) {
		char c = html[i];
		if (c == '<') {
			inTag = true;
			continue;
		}
		if (c == '>') {
			inTag = false;
			continue;
		}
		if (inTag)
			continue;
		if (c == '&') {
			if (html.compare(i, 5, "&amp;") == 0) { out += '&'; i += 4; continue; }
			if (html.compare(i, 6, "&quot;") == 0) { out += '"'; i += 5; continue; }
			if (html.compare(i, 5, "&#39;") == 0) { out += '\''; i += 4; continue; }
			if (html.compare(i, 6, "&apos;") == 0) { out += '\''; i += 5; continue; }
			if (html.compare(i, 6, "&nbsp;") == 0) { out += ' '; i += 5; continue; }
			if (html.compare(i, 4, "&lt;") == 0) { out += '<'; i += 3; continue; }
			if (html.compare(i, 4, "&gt;") == 0) { out += '>'; i += 3; continue; }
		}
		if (c == '\r' || c == '\n' || c == '\t')
			c = ' ';
		if (c == ' ' && (!out.empty() && out[out.size() - 1] == ' '))
			continue;
		out += c;
	}
	while (!out.empty() && out[0] == ' ')
		out.erase(0, 1);
	while (!out.empty() && out[out.size() - 1] == ' ')
		out.erase(out.size() - 1);
	return out;
}

std::string JoinStringArray(const Json* arr, const char* sep) {
	if (!arr || arr->type != JSON_ARRAY)
		return std::string();
	std::string out;
	for (const Json* item = arr->child; item; item = item->next) {
		if (item->type != JSON_STRING || item->text.empty())
			continue;
		if (!out.empty())
			out += sep;
		out += item->text;
	}
	return out;
}

std::string JoinGenreDescriptions(const Json* arr) {
	if (!arr || arr->type != JSON_ARRAY)
		return std::string();
	std::string out;
	for (const Json* item = arr->child; item; item = item->next) {
		if (item->type != JSON_OBJECT)
			continue;
		std::string desc = JsonString(item, "description", "");
		if (desc.empty())
			continue;
		if (!out.empty())
			out += " ";
		for (size_t i = 0; i < desc.size(); i++) {
			unsigned char c = (unsigned char)desc[i];
			if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
				out += (char)toupper(c);
		}
	}
	return out;
}

bool TitleCloseMatch(const std::string& wantedNorm, const std::string& candidateNorm) {
	if (wantedNorm.empty() || candidateNorm.empty())
		return false;
	if (wantedNorm == candidateNorm)
		return true;
	// Allow prefix match for subtitles/editions (e.g. "The Witcher 3" vs "The Witcher 3: Wild Hunt").
	if (candidateNorm.compare(0, wantedNorm.size(), wantedNorm) == 0 &&
		(candidateNorm.size() == wantedNorm.size() || candidateNorm[wantedNorm.size()] == ' '))
		return true;
	if (wantedNorm.compare(0, candidateNorm.size(), candidateNorm) == 0 &&
		(wantedNorm.size() == candidateNorm.size() || wantedNorm[candidateNorm.size()] == ' '))
		return true;
	return false;
}

bool FetchSteamAppId(const std::string& title, const std::string& wantedNorm, int& outAppId) {
	outAppId = 0;
	std::string url = "https://store.steampowered.com/api/storesearch/?term=" +
		UrlEncodeSimple(title) + "&l=english&cc=US";
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(META_UA));
	headers.push_back("Accept: application/json");
	HttpResponse resp;
	std::string err;
	if (!HttpRequest("GET", url, headers, "", nullptr, resp, err) || resp.status != 200)
		return false;

	Json* root = JsonParse(resp.body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* items = JsonGet(root, "items");
	if (items && items->type == JSON_ARRAY) {
		int bestId = 0;
		bool exact = false;
		for (Json* item = items->child; item; item = item->next) {
			if (item->type != JSON_OBJECT)
				continue;
			std::string name = JsonString(item, "name", "");
			std::string norm = NormalizeTitle(name);
			Json* idNode = JsonGet(item, "id");
			int id = (idNode && idNode->type == JSON_NUMBER) ? (int)idNode->number : 0;
			if (id <= 0)
				continue;
			if (norm == wantedNorm) {
				bestId = id;
				exact = true;
				break;
			}
			if (!exact && !bestId && TitleCloseMatch(wantedNorm, norm))
				bestId = id;
		}
		outAppId = bestId;
	}
	JsonFree(root);
	return outAppId > 0;
}

bool FetchSteamDetails(int appId, ExternalGameMeta& out) {
	char idBuf[24];
	_snprintf(idBuf, sizeof(idBuf), "%d", appId);
	idBuf[sizeof(idBuf) - 1] = 0;
	std::string url = std::string("https://store.steampowered.com/api/appdetails?appids=") +
		idBuf + "&l=english&cc=US";
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(META_UA));
	headers.push_back("Accept: application/json");
	HttpResponse resp;
	std::string err;
	if (!HttpRequest("GET", url, headers, "", nullptr, resp, err) || resp.status != 200)
		return false;

	Json* root = JsonParse(resp.body);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}
	Json* entry = JsonGet(root, idBuf);
	Json* success = entry ? JsonGet(entry, "success") : nullptr;
	Json* data = (success && success->type == JSON_BOOL && success->number != 0) ? JsonGet(entry, "data") : nullptr;
	if (!data || data->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}

	out.found = true;
	out.description = StripHtml(JsonString(data, "short_description", ""));
	out.developer = JoinStringArray(JsonGet(data, "developers"), ", ");
	out.publisher = JoinStringArray(JsonGet(data, "publishers"), ", ");
	out.heroArt = JsonString(data, "header_image", "");
	out.genres = JoinGenreDescriptions(JsonGet(data, "genres"));
	Json* meta = JsonGet(data, "metacritic");
	Json* score = meta ? JsonGet(meta, "score") : nullptr;
	if (score && score->type == JSON_NUMBER && score->number > 0 && score->number <= 100)
		out.metacritic = (int)score->number;

	JsonFree(root);
	return true;
}

}  // namespace

void MetadataInit() {
	if (!g_metaLockReady) {
		InitializeCriticalSection(&g_metaLock);
		g_metaLockReady = true;
	}
}

bool MetadataLookup(const std::string& title, ExternalGameMeta& out) {
	MetadataInit();
	out = ExternalGameMeta();
	std::string key = NormalizeTitle(title);
	if (key.empty())
		return false;

	EnterCriticalSection(&g_metaLock);
	std::map<std::string, ExternalGameMeta>::const_iterator it = g_metaCache.find(key);
	if (it != g_metaCache.end()) {
		out = it->second;
		LeaveCriticalSection(&g_metaLock);
		return out.found;
	}
	LeaveCriticalSection(&g_metaLock);

	ExternalGameMeta fetched;
	int appId = 0;
	if (FetchSteamAppId(title, key, appId)) {
		FetchSteamDetails(appId, fetched);
		Log("Metadata: '%s' -> Steam #%d (score=%d, desc=%u chars)",
			title.c_str(), appId, fetched.metacritic, (unsigned)fetched.description.size());
	}

	EnterCriticalSection(&g_metaLock);
	g_metaCache[key] = fetched;
	LeaveCriticalSection(&g_metaLock);
	out = fetched;
	return fetched.found;
}

void MetadataEnrichGame(Game& game) {
	// Only call external API dynamically when Luna metadata is missing key fields.
	bool needsDesc = game.description.size() < 40;
	bool needsRating = game.metacritic < 0;
	bool needsCredits = game.developer.empty() || game.publisher.empty();
	bool needsArt = game.hero.empty();
	if (!needsDesc && !needsRating && !needsCredits && !needsArt)
		return;

	ExternalGameMeta ext;
	if (!MetadataLookup(game.title, ext))
		return;

	if (needsDesc && !ext.description.empty())
		game.description = ext.description;
	if (needsRating && ext.metacritic >= 0)
		game.metacritic = ext.metacritic;
	if (game.developer.empty() && !ext.developer.empty())
		game.developer = ext.developer;
	if (game.publisher.empty() && !ext.publisher.empty())
		game.publisher = ext.publisher;
	if (game.genres.empty() && !ext.genres.empty())
		game.genres = ext.genres;
	if (needsArt && !ext.heroArt.empty())
		game.hero = ext.heroArt;
}
