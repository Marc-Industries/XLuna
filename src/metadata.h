#pragma once
#include "catalog.h"
#include <string>
#include <vector>

// Dynamic external metadata enrichment (no API key required).
// Queries Steam Store's public search + appdetails endpoints by normalized game title
// only when metadata is missing (e.g. description, rating/Metacritic, developer, publisher,
// release year, age rating, background art, screenshots, trailer URL).
// Results (including misses) are cached in memory and persisted to game:\meta_cache.json.
struct ExternalGameMeta {
	bool found;
	std::string description;
	std::string developer;
	std::string publisher;
	std::string heroArt;
	std::string backgroundArt;
	std::string genres;
	std::string ageRating;
	std::vector<std::string> screenshots;
	std::string trailerUrl;
	std::string trailerHlsUrl;
	bool trailerHlsChecked;
	int metacritic;   // -1 if unavailable
	int releaseYear;  // 0 if unavailable

	ExternalGameMeta() : found(false), trailerHlsChecked(false), metacritic(-1), releaseYear(0) {}
};

// Initializes thread-safety structures; safe to call multiple times.
void MetadataInit();

// Loads persisted metadata cache from game:\meta_cache.json (sets dirty = false).
void MetadataLoadCache();

// Writes compact JSON cache to game:\meta_cache.json only if dirty.
void MetadataSaveCache();

// Removes cached titles no longer present in the current catalog (marks dirty if any removed).
void MetadataPruneCache(const std::vector<std::string>& currentTitles);

// Fetches metadata for a game title using the cache or external API.
// Returns true if external metadata was found.
bool MetadataLookup(const std::string& title, ExternalGameMeta& out);

// Applies external metadata onto `game` only for fields that are missing or need enrichment.
// Safe on any worker/background thread.
void MetadataEnrichGame(Game& game);
