#include "metadata.h"
#include "http.h"
#include "json.h"
#include "platform.h"
#include <ctype.h>
#include <map>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <vector>

namespace {

CRITICAL_SECTION g_metaLock;
bool g_metaLockReady = false;
std::map<std::string, ExternalGameMeta> g_metaCache;
bool g_metaCacheDirty = false;

const char* META_CACHE_PATH = "game:\\meta_cache.json";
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

int ExtractYear(const std::string& dateStr) {
	int run = 0;
	for (size_t i = 0; i < dateStr.size(); i++) {
		char c = dateStr[i];
		if (c >= '0' && c <= '9') {
			run++;
			if (run == 4) {
				bool nextIsDigit = (i + 1 < dateStr.size() && dateStr[i + 1] >= '0' && dateStr[i + 1] <= '9');
				if (!nextIsDigit) {
					int y = (dateStr[i - 3] - '0') * 1000 +
						(dateStr[i - 2] - '0') * 100 +
						(dateStr[i - 1] - '0') * 10 +
						(dateStr[i] - '0');
					if (y >= 1970 && y <= 2100)
						return y;
				}
			}
		} else {
			run = 0;
		}
	}
	return 0;
}

std::string FormatAgeRating(const Json* ageNode) {
	if (!ageNode)
		return std::string();
	int age = 0;
	if (ageNode->type == JSON_NUMBER)
		age = (int)ageNode->number;
	else if (ageNode->type == JSON_STRING)
		age = atoi(ageNode->text.c_str());
	if (age <= 0)
		return std::string();
	if (age >= 18) return "PEGI 18";
	if (age >= 16) return "PEGI 16";
	if (age >= 12) return "PEGI 12";
	if (age >= 7) return "PEGI 7";
	return "PEGI 3";
}

void AppendJsonField(std::string& out, const char* key, const std::string& value, bool& first) {
	if (value.empty())
		return;
	if (!first) out += ",";
	first = false;
	out += JsonQuote(key);
	out += ":";
	out += JsonQuote(value);
}

std::string SerializeMetaCache(const std::map<std::string, ExternalGameMeta>& cache) {
	std::string out = "{";
	bool firstEntry = true;
	std::map<std::string, ExternalGameMeta>::const_iterator it;
	for (it = cache.begin(); it != cache.end(); ++it) {
		if (!firstEntry) out += ",";
		firstEntry = false;
		const ExternalGameMeta& m = it->second;
		out += JsonQuote(it->first);
		out += ":{";
		out += m.found ? "\"f\":true" : "\"f\":false";
		out += m.trailerHlsChecked ? ",\"thc\":true" : ",\"thc\":false";
		bool first = false;
		if (m.found) {
			AppendJsonField(out, "d", m.description, first);
			AppendJsonField(out, "dev", m.developer, first);
			AppendJsonField(out, "pub", m.publisher, first);
			AppendJsonField(out, "h", m.heroArt, first);
			AppendJsonField(out, "bg", m.backgroundArt, first);
			AppendJsonField(out, "g", m.genres, first);
			AppendJsonField(out, "ar", m.ageRating, first);
			AppendJsonField(out, "tr", m.trailerUrl, first);
			AppendJsonField(out, "th", m.trailerHlsUrl, first);
			if (m.metacritic >= 0) {
				char buf[16];
				_snprintf(buf, sizeof(buf), "%d", m.metacritic);
				buf[sizeof(buf) - 1] = 0;
				out += ",\"mc\":";
				out += buf;
			}
			if (m.releaseYear > 0) {
				char buf[16];
				_snprintf(buf, sizeof(buf), "%d", m.releaseYear);
				buf[sizeof(buf) - 1] = 0;
				out += ",\"ry\":";
				out += buf;
			}
			if (!m.screenshots.empty()) {
				out += ",\"ss\":[";
				for (size_t i = 0; i < m.screenshots.size(); i++) {
					if (i > 0) out += ",";
					out += JsonQuote(m.screenshots[i]);
				}
				out += "]";
			}
		}
		out += "}";
	}
	out += "}";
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

bool FetchSteamAppId(const std::string& title, const std::string& wantedNorm, int& outAppId, bool& outAnswered) {
	outAppId = 0;
	outAnswered = false;
	std::string url = "https://store.steampowered.com/api/storesearch/?term=" +
		UrlEncodeSimple(title) + "&l=english&cc=US";
	std::vector<std::string> headers;
	headers.push_back("User-Agent: " + std::string(META_UA));
	headers.push_back("Accept: application/json");
	HttpResponse resp;
	std::string err;
	if (!HttpRequest("GET", url, headers, "", nullptr, resp, err) || resp.status != 200)
		return false;

	outAnswered = true;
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
	out.trailerHlsChecked = true;
	out.description = StripHtml(JsonString(data, "short_description", ""));
	out.developer = JoinStringArray(JsonGet(data, "developers"), ", ");
	out.publisher = JoinStringArray(JsonGet(data, "publishers"), ", ");
	out.heroArt = JsonString(data, "header_image", "");
	out.backgroundArt = JsonString(data, "background", "");
	if (out.backgroundArt.empty())
		out.backgroundArt = JsonString(data, "background_raw", "");
	out.genres = JoinGenreDescriptions(JsonGet(data, "genres"));
	out.ageRating = FormatAgeRating(JsonGet(data, "required_age"));

	Json* rel = JsonGet(data, "release_date");
	if (rel && rel->type == JSON_OBJECT)
		out.releaseYear = ExtractYear(JsonString(rel, "date", ""));

	Json* shots = JsonGet(data, "screenshots");
	if (shots && shots->type == JSON_ARRAY) {
		for (Json* s = shots->child; s && out.screenshots.size() < 4; s = s->next) {
			if (s->type != JSON_OBJECT)
				continue;
			std::string shotUrl = JsonString(s, "path_thumbnail", "");
			if (shotUrl.empty())
				shotUrl = JsonString(s, "path_full", "");
			if (!shotUrl.empty())
				out.screenshots.push_back(shotUrl);
		}
	}

	Json* movies = JsonGet(data, "movies");
	if (movies && movies->type == JSON_ARRAY) {
		for (Json* m = movies->child; m; m = m->next) {
			if (m->type != JSON_OBJECT)
				continue;
			Json* mp4 = JsonGet(m, "mp4");
			if (!mp4 || mp4->type != JSON_OBJECT)
				continue;
			std::string url480 = JsonString(mp4, "480", "");
			if (!url480.empty()) {
				out.trailerUrl = url480;
				break;
			}
			std::string urlMax = JsonString(mp4, "max", "");
			if (!urlMax.empty()) {
				out.trailerUrl = urlMax;
				break;
			}
		}
		for (Json* m = movies->child; m; m = m->next) {
			if (m->type != JSON_OBJECT)
				continue;
			out.trailerHlsUrl = JsonString(m, "hls_h264", "");
			if (out.trailerHlsUrl.empty()) {
				Json* hls = JsonGet(m, "hls_h264");
				if (hls && hls->type == JSON_OBJECT) {
					out.trailerHlsUrl = JsonString(hls, "480", "");
					if (out.trailerHlsUrl.empty())
						out.trailerHlsUrl = JsonString(hls, "max", "");
				}
			}
			if (!out.trailerHlsUrl.empty())
				break;
		}
	}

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

void MetadataLoadCache() {
	MetadataInit();
	std::string text;
	if (!ReadFileString(META_CACHE_PATH, text) || text.empty()) {
		EnterCriticalSection(&g_metaLock);
		g_metaCacheDirty = false;
		LeaveCriticalSection(&g_metaLock);
		return;
	}
	Json* root = JsonParse(text);
	if (!root || root->type != JSON_OBJECT) {
		JsonFree(root);
		Log("Metadata: failed to parse %s", META_CACHE_PATH);
		EnterCriticalSection(&g_metaLock);
		g_metaCacheDirty = false;
		LeaveCriticalSection(&g_metaLock);
		return;
	}

	std::map<std::string, ExternalGameMeta> loaded;
	for (Json* entry = root->child; entry; entry = entry->next) {
		if (entry->type != JSON_OBJECT || entry->key.empty())
			continue;
		ExternalGameMeta m;
		Json* foundNode = JsonGet(entry, "f");
		m.found = (foundNode && foundNode->type == JSON_BOOL && foundNode->number != 0);
		if (m.found) {
			m.description = JsonString(entry, "d", "");
			m.developer = JsonString(entry, "dev", "");
			m.publisher = JsonString(entry, "pub", "");
			m.heroArt = JsonString(entry, "h", "");
			m.backgroundArt = JsonString(entry, "bg", "");
			m.genres = JsonString(entry, "g", "");
			m.ageRating = JsonString(entry, "ar", "");
			m.trailerUrl = JsonString(entry, "tr", "");
			m.trailerHlsUrl = JsonString(entry, "th", "");
			Json* hlsChecked = JsonGet(entry, "thc");
			m.trailerHlsChecked = hlsChecked && hlsChecked->type == JSON_BOOL && hlsChecked->number != 0;
			Json* mcNode = JsonGet(entry, "mc");
			if (mcNode && mcNode->type == JSON_NUMBER && mcNode->number >= 0 && mcNode->number <= 100)
				m.metacritic = (int)mcNode->number;
			Json* ryNode = JsonGet(entry, "ry");
			if (ryNode && ryNode->type == JSON_NUMBER && ryNode->number >= 1970 && ryNode->number <= 2100)
				m.releaseYear = (int)ryNode->number;
			Json* ssNode = JsonGet(entry, "ss");
			if (ssNode && ssNode->type == JSON_ARRAY) {
				for (Json* s = ssNode->child; s && m.screenshots.size() < 4; s = s->next) {
					if (s->type == JSON_STRING && !s->text.empty())
						m.screenshots.push_back(s->text);
				}
			}
		}
		loaded[entry->key] = m;
	}
	JsonFree(root);

	EnterCriticalSection(&g_metaLock);
	g_metaCache.swap(loaded);
	g_metaCacheDirty = false;
	size_t count = g_metaCache.size();
	LeaveCriticalSection(&g_metaLock);
	Log("Metadata: loaded %u cached entries from %s", (unsigned)count, META_CACHE_PATH);
}

void MetadataSaveCache() {
	MetadataInit();
	std::string json;
	size_t count = 0;
	EnterCriticalSection(&g_metaLock);
	if (!g_metaCacheDirty) {
		LeaveCriticalSection(&g_metaLock);
		return;
	}
	json = SerializeMetaCache(g_metaCache);
	count = g_metaCache.size();
	g_metaCacheDirty = false;
	LeaveCriticalSection(&g_metaLock);

	if (WriteFileString(META_CACHE_PATH, json)) {
		Log("Metadata: saved %u cached entries (%u bytes) to %s",
			(unsigned)count, (unsigned)json.size(), META_CACHE_PATH);
	} else {
		EnterCriticalSection(&g_metaLock);
		g_metaCacheDirty = true;
		LeaveCriticalSection(&g_metaLock);
		Log("Metadata: failed to write %s (err=%u)", META_CACHE_PATH, (unsigned)GetLastError());
	}
}

void MetadataPruneCache(const std::vector<std::string>& currentTitles) {
	MetadataInit();
	std::set<std::string> keep;
	for (size_t i = 0; i < currentTitles.size(); i++) {
		std::string key = NormalizeTitle(currentTitles[i]);
		if (!key.empty())
			keep.insert(key);
	}
	if (keep.empty())
		return;

	size_t removed = 0;
	EnterCriticalSection(&g_metaLock);
	std::map<std::string, ExternalGameMeta>::iterator it = g_metaCache.begin();
	while (it != g_metaCache.end()) {
		if (keep.find(it->first) == keep.end()) {
			std::map<std::string, ExternalGameMeta>::iterator eraseIt = it++;
			g_metaCache.erase(eraseIt);
			removed++;
		} else {
			++it;
		}
	}
	if (removed > 0)
		g_metaCacheDirty = true;
	LeaveCriticalSection(&g_metaLock);
	if (removed > 0)
		Log("Metadata: pruned %u stale cache entries", (unsigned)removed);
}

bool MetadataLookup(const std::string& title, ExternalGameMeta& out) {
	MetadataInit();
	out = ExternalGameMeta();
	std::string key = NormalizeTitle(title);
	if (key.empty())
		return false;

	EnterCriticalSection(&g_metaLock);
	std::map<std::string, ExternalGameMeta>::const_iterator it = g_metaCache.find(key);
	ExternalGameMeta staleCached;
	bool refreshTrailer = false;
	if (it != g_metaCache.end()) {
		out = it->second;
		refreshTrailer = out.found && !out.trailerHlsChecked;
		if (!refreshTrailer) {
			LeaveCriticalSection(&g_metaLock);
			return out.found;
		}
		staleCached = out;
	}
	LeaveCriticalSection(&g_metaLock);

	ExternalGameMeta fetched;
	int appId = 0;
	bool answered = false;
	if (FetchSteamAppId(title, key, appId, answered)) {
		FetchSteamDetails(appId, fetched);
		Log("Metadata: '%s' -> Steam #%d (score=%d, year=%d, shots=%u, trailer=%d, desc=%u chars)",
			title.c_str(), appId, fetched.metacritic, fetched.releaseYear,
			(unsigned)fetched.screenshots.size(),
			fetched.trailerUrl.empty() && fetched.trailerHlsUrl.empty() ? 0 : 1,
			(unsigned)fetched.description.size());
	}
	if (refreshTrailer && !fetched.found)
		fetched = staleCached;

	EnterCriticalSection(&g_metaLock);
	g_metaCache[key] = fetched;
	if (fetched.found || answered)
		g_metaCacheDirty = true;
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
	bool needsExtra = game.releaseYear <= 0 || game.ageRating.empty() ||
		game.screenshots.empty() || game.trailerUrl.empty() || game.trailerHlsUrl.empty();
	if (!needsDesc && !needsRating && !needsCredits && !needsArt && !needsExtra)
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
	if (needsArt) {
		if (!ext.backgroundArt.empty())
			game.hero = ext.backgroundArt;
		else if (!ext.heroArt.empty())
			game.hero = ext.heroArt;
	} else if (!ext.backgroundArt.empty() && game.hero == ext.heroArt) {
		game.hero = ext.backgroundArt;
	}
	if (game.releaseYear <= 0 && ext.releaseYear > 0)
		game.releaseYear = ext.releaseYear;
	if (game.ageRating.empty() && !ext.ageRating.empty())
		game.ageRating = ext.ageRating;
	if (game.screenshots.empty() && !ext.screenshots.empty())
		game.screenshots = ext.screenshots;
	if (game.trailerUrl.empty() && !ext.trailerUrl.empty())
		game.trailerUrl = ext.trailerUrl;
	if (game.trailerHlsUrl.empty() && !ext.trailerHlsUrl.empty())
		game.trailerHlsUrl = ext.trailerHlsUrl;
}
