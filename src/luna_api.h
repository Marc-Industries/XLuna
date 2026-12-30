#pragma once
#include <string>
#include <utility>
#include <vector>

struct LunaMarket {
	std::string identityUrl;
	std::string codeUrl;
	std::string origin;
	std::string proxy;
	std::string marketplaceId;
	std::string locale;
	std::string country;
	std::string timezone;
	std::string cookieDomain;
};

// Default marketplace: Italy (amazon.it).
LunaMarket LunaDefaultMarket();
// Known Luna marketplaces (from AmazonAuth reference table). Returns default (Italy) if code is unknown.
LunaMarket LunaFindMarket(const std::string& code);

struct LunaCookie {
	std::string name;
	std::string value;
	std::string domain;
	std::string path;
};

struct LunaRegion {
	std::string region;
	std::string endpoint;
	std::string endpointUrl;
	int latencyMs;

	LunaRegion() : latencyMs(-1) {}
};

struct LunaProfile {
	std::string id;
	std::string name;
	std::string avatarUrl;
	bool isDefault;

	LunaProfile() : isDefault(false) {}
};

struct LunaAccount {
	LunaMarket market;
	std::string serial;          // 40-hex registration serial for Amazon MAP auth
	std::string deviceSerial;    // x-amz-device-serial-number (ubid-* cookie or 123-1234567-1234567)
	std::vector<LunaCookie> cookies;
	std::string accessToken;     // from GET <origin>/token
	std::string profileToken;    // from POST player/playerLogin
	std::string profileId;
	std::vector<LunaProfile> profiles;
	std::string selectedProfileId;
	std::string sessionId;       // x-amz-session-id (session-id cookie or 123-1234567-1234567)
	std::string tdi;             // x-amz-tdi (UUID)
	std::string customerName;
	std::string initialPageId;
	std::string initialPageType;
	std::string profilePageId;
	std::string profilePageType;
	std::vector<LunaRegion> regions;
	std::vector<std::pair<std::string, std::string> > protocolFeatures;
	// Kept in memory only for /ap/exchangetoken/cookies fallback and cancel deregistration; never written to disk.
	std::string refreshToken;

	LunaAccount()
		: market(LunaDefaultMarket()),
		  initialPageType("multistate_navigation"),
		  profilePageType("player_selection") {}
};

struct LunaGame {
	std::string gameId;
	std::string asin;
	std::string title;
	std::string pageUri;
	std::string lastPlayed;   // Provider timestamp, empty when the API does not report one
	std::string detailServiceToken;
	std::string playServiceToken;
	std::string imagePortrait;
	std::string imageLandscape;
	std::string description;
	std::string publisher;
	std::string developer;
	std::string ageRating;
	std::string offerTag;
	std::string offerIcon;
	std::vector<std::string> genres;
	std::vector<std::string> inputTypes;
	std::string playToken;
	std::string productStage;
	bool premiumOnly;

	LunaGame() : productStage("Release"), premiumOnly(false) {}
};

struct LunaShelf {
	std::string title;
	std::string rowType;
	bool recentlyPlayed;
	std::vector<LunaGame> games;

	LunaShelf() : recentlyPlayed(false) {}
};

enum LunaJobState {
	LUNA_JOB_PENDING,
	LUNA_JOB_QUEUED,
	LUNA_JOB_READY,
	LUNA_JOB_FAILED
};

struct LunaJob {
	LunaJobState state;
	int queuePosition;
	int expectedWaitSeconds;
	int retryAfterMs;
	std::string rawStatus;
	std::string answerSdp;
	std::string sessionId;
	std::string connectionId;
	std::string region;
	std::string routing;
	std::string failure;

	LunaJob()
		: state(LUNA_JOB_PENDING),
		  queuePosition(-1),
		  expectedWaitSeconds(-1),
		  retryAfterMs(1500) {}
};

enum LunaDevicePollOutcome {
	LUNA_POLL_SUCCESS,
	LUNA_POLL_PENDING,
	LUNA_POLL_RETRY,
	LUNA_POLL_REJECTED
};

// High-level session and catalog API.
// Credentials and cookies stay in memory only and are never written to disk.
bool LunaDeviceLogin(LunaAccount& account);
bool LunaSignIn(LunaAccount& account, std::string& error);
bool LunaSignIn(LunaAccount& account, std::string& error, bool* authRejected);
bool LunaFetchShelves(const LunaAccount& account, std::vector<LunaShelf>& shelves, std::string& error);
bool LunaFetchGameDetail(const LunaAccount& account, LunaGame& game, std::string& error);
std::vector<LunaRegion> LunaMeasureRegions(const LunaAccount& account);
int LunaPingRegion(const std::string& origin, const LunaRegion& region);
bool LunaIsPinChallengeRequired(const LunaAccount& account, bool& required, std::string& error);
bool LunaCreateSessionJob(const LunaAccount& account, const LunaGame& game, const std::string& offerSdp,
	const std::vector<std::string>& requestedChannels, const std::vector<LunaRegion>& regions,
	std::string& jobId, std::string& error);
bool LunaCreateSessionJob(const LunaAccount& account, const LunaGame& game, const std::string& offerSdp,
	const std::vector<std::string>& requestedChannels, const std::vector<LunaRegion>& regions,
	const std::string& preferredRegion, const std::string& dataUsage,
	std::string& jobId, std::string& error);
bool LunaGetSessionJob(const LunaAccount& account, const std::string& jobId, LunaJob& job);
void LunaCancelSessionJob(const LunaAccount& account, const std::string& jobId);
bool LunaTerminateSession(const LunaAccount& account, const std::string& sessionId);

// Pure parsing and request-building helpers (also used by offline fixture tests).
std::string LunaCookieHeader(const std::vector<LunaCookie>& cookies, const std::string& host);
std::string LunaMakeGamePageUri(const std::string& title, const std::string& asin);
LunaDevicePollOutcome LunaClassifyDevicePoll(int httpStatus, const std::string& body);
bool LunaParseCodePair(const std::string& body, std::string& publicCode, std::string& privateCode,
	int& expiresIn, int& intervalSeconds);
bool LunaParseRegistration(const std::string& body, const std::string& fallbackDomain,
	std::vector<LunaCookie>& cookies, std::string& refreshToken, std::string& customerName);
bool LunaParseExchangeCookies(const std::string& body, const std::string& domain,
	std::vector<LunaCookie>& cookies);
bool LunaParseAccessToken(const std::string& body, std::string& token, std::string& invalidReason);
bool LunaParseAppConfig(const std::string& body, LunaAccount& account);
bool LunaParseProfileId(const std::string& body, std::string& profileId);
bool LunaParseProfiles(const std::string& body, std::vector<LunaProfile>& profiles);
bool LunaSelectProfile(LunaAccount& account, const std::string& profileId, std::string& error);
bool LunaParseProfileLogin(const std::string& body, std::string& profileToken);
bool LunaParseShelves(const std::string& body, const std::string& fallbackTitle,
	std::vector<LunaShelf>& shelves);
bool LunaParseGameDetail(const std::string& body, LunaGame& game);
bool LunaParseJob(const std::string& body, LunaJob& job);
bool LunaParseCreateJobResponse(const std::string& body, std::string& jobId, int& errorCode,
	std::string& errorMessage);
bool LunaParsePinChallenge(const std::string& body, bool& required);

std::string LunaBuildCodePairBody(const std::string& serial);
std::string LunaBuildRegistrationBody(const std::string& serial, const std::string& cookieDomain,
	const std::string& publicCode, const std::string& privateCode);
std::string LunaBuildCreateJobBody(const LunaAccount& account, const LunaGame& game,
	const std::string& offerSdp, const std::vector<std::string>& requestedChannels,
	const std::vector<LunaRegion>& regions, const std::string& preferredRegion,
	const std::string& dataUsage);
