#pragma once
#include "catalog.h"
#include <string>

// Dynamic external metadata enrichment (no API key required).
// Queries Steam Store's public search + appdetails endpoints by normalized game title
// only when metadata is missing (e.g. description, rating/Metacritic, developer, publisher).
// Results (including misses) are cached in memory for the session to avoid repeated requests.
struct ExternalGameMeta {
	bool found;
	std::string description;
	std::string developer;
	std::string publisher;
	std::string heroArt;
	std::string genres;
	int metacritic;  // -1 if unavailable

	ExternalGameMeta() : found(false), metacritic(-1) {}
};

// Initializes thread-safety structures; safe to call multiple times.
void MetadataInit();

// Fetches metadata for a game title using the cache or external API.
// Returns true if external metadata was found.
bool MetadataLookup(const std::string& title, ExternalGameMeta& out);

// Applies external metadata onto `game` only for fields that are missing or need enrichment.
// Safe on any worker/background thread.
void MetadataEnrichGame(Game& game);
