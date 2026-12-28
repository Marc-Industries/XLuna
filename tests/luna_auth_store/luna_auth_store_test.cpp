#include "luna_auth_store.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

LunaMarket LunaDefaultMarket() {
	LunaMarket m;
	m.identityUrl = "https://www.amazon.it";
	m.codeUrl = "https://www.amazon.it/code";
	m.origin = "https://luna.amazon.it";
	m.proxy = "https://prod.eu.proxy.luna.amazon.dev";
	m.marketplaceId = "APJ6JRA9NG5V4";
	m.locale = "it_IT";
	m.country = "IT";
	m.timezone = "Europe/Rome";
	m.cookieDomain = ".amazon.it";
	return m;
}

LunaMarket LunaFindMarket(const std::string& code) {
	if (code == "DE") {
		LunaMarket m;
		m.identityUrl = "https://www.amazon.de";
		m.codeUrl = "https://www.amazon.de/code";
		m.origin = "https://luna.amazon.de";
		m.proxy = "https://prod.eu.proxy.luna.amazon.dev";
		m.marketplaceId = "A1PA6795UKMFR9";
		m.locale = "de_DE";
		m.country = "DE";
		m.timezone = "Europe/Berlin";
		m.cookieDomain = ".amazon.de";
		return m;
	}
	return LunaDefaultMarket();
}

namespace {

struct MockVault {
	unsigned char secret;
	bool failWrap;
	bool failUnwrap;
	bool useOverrideWrapLen;
	size_t overrideWrapLen;
	size_t overrideUnwrapLen;
	int wrapCalls;
	int unwrapCalls;

	MockVault()
		: secret(0xA5),
		  failWrap(false),
		  failUnwrap(false),
		  useOverrideWrapLen(false),
		  overrideWrapLen(0),
		  overrideUnwrapLen(0),
		  wrapCalls(0),
		  unwrapCalls(0) {}
};

bool MockWrap(void* context, const unsigned char* key, size_t keyLen,
	unsigned char* out, size_t outCap, size_t& outLen) {
	MockVault* v = (MockVault*)context;
	v->wrapCalls++;
	if (v->failWrap)
		return false;
	if (v->useOverrideWrapLen) {
		outLen = v->overrideWrapLen;
		return true;
	}
	const size_t needed = 24 + keyLen;
	if (outCap < needed)
		return false;
	for (size_t i = 0; i < 24; i++)
		out[i] = (unsigned char)(0xE0 ^ (unsigned char)i ^ v->secret);
	for (size_t i = 0; i < keyLen; i++)
		out[24 + i] = (unsigned char)(key[i] ^ v->secret ^ (unsigned char)(i * 7));
	outLen = needed;
	return true;
}

bool MockUnwrap(void* context, const unsigned char* wrapped, size_t wrappedLen,
	unsigned char* out, size_t outCap, size_t& outLen) {
	MockVault* v = (MockVault*)context;
	v->unwrapCalls++;
	if (v->failUnwrap)
		return false;
	if (v->overrideUnwrapLen != 0) {
		if (v->overrideUnwrapLen <= outCap)
			memset(out, 0x42, v->overrideUnwrapLen);
		outLen = v->overrideUnwrapLen;
		return true;
	}
	if (wrappedLen <= 24)
		return false;
	size_t keyLen = wrappedLen - 24;
	if (outCap < keyLen)
		return false;
	for (size_t i = 0; i < keyLen; i++)
		out[i] = (unsigned char)(wrapped[24 + i] ^ v->secret ^ (unsigned char)(i * 7));
	outLen = keyLen;
	return true;
}

LunaKeyWrapper MakeWrapper(MockVault& vault) {
	LunaKeyWrapper w;
	w.context = &vault;
	w.wrap = MockWrap;
	w.unwrap = MockUnwrap;
	return w;
}

LunaAccount MakeSampleAccount() {
	LunaAccount acc;
	acc.market = LunaFindMarket("DE");
	acc.serial = "0123456789abcdef0123456789abcdef01234567";
	acc.deviceSerial = "279-1234567-8901234";
	acc.sessionId = "259-7654321-0123456";
	acc.tdi = "11111111-2222-3333-4444-555555555555";
	acc.customerName = "Mario \"Test\" \\ Rossi\tJr";
	acc.refreshToken = "Atnr|SECRET_REFRESH_TOKEN_WITH_SPECIAL_\"\\/+=\n\tCHARS";
	acc.accessToken = "TRANSIENT_ACCESS_TOKEN_MUST_NOT_SAVE";
	acc.profileToken = "TRANSIENT_PROFILE_TOKEN_MUST_NOT_SAVE";
	acc.profileId = "TRANSIENT_PROFILE_ID";

	LunaRegion r;
	r.region = "eu-west-1";
	r.endpoint = "test";
	r.endpointUrl = "https://example.invalid";
	r.latencyMs = 25;
	acc.regions.push_back(r);
	acc.protocolFeatures.push_back(std::make_pair(std::string("feat"), std::string("on")));

	LunaCookie c1;
	c1.name = "session-id";
	c1.value = "COOKIE_ONE_VALUE_\"\\;foo=bar";
	c1.domain = ".amazon.de";
	c1.path = "/";
	acc.cookies.push_back(c1);

	LunaCookie c2;
	c2.name = "at-acbde";
	c2.value = "Atza|COOKIE_TWO_SUPER_SECRET_TOKEN\tLINE\nEND";
	c2.domain = ".amazon.de";
	c2.path = "/luna";
	acc.cookies.push_back(c2);

	LunaCookie c3;
	c3.name = "ubid-acbde";
	c3.value = "279-0000000-1111111";
	c3.domain = "luna.amazon.de";
	c3.path = "/";
	acc.cookies.push_back(c3);

	return acc;
}

void CheckAccountMatches(const LunaAccount& expected, const LunaAccount& actual) {
	CHECK(actual.market.country == expected.market.country);
	CHECK(actual.market.origin == expected.market.origin);
	CHECK(actual.market.marketplaceId == expected.market.marketplaceId);
	CHECK(actual.serial == expected.serial);
	CHECK(actual.deviceSerial == expected.deviceSerial);
	CHECK(actual.sessionId == expected.sessionId);
	CHECK(actual.tdi == expected.tdi);
	CHECK(actual.customerName == expected.customerName);
	CHECK(actual.refreshToken == expected.refreshToken);
	CHECK(actual.cookies.size() == expected.cookies.size());
	for (size_t i = 0; i < expected.cookies.size(); i++) {
		CHECK(actual.cookies[i].name == expected.cookies[i].name);
		CHECK(actual.cookies[i].value == expected.cookies[i].value);
		CHECK(actual.cookies[i].domain == expected.cookies[i].domain);
		CHECK(actual.cookies[i].path == expected.cookies[i].path);
	}
	// Transient fields must never be persisted or restored.
	CHECK(actual.accessToken.empty());
	CHECK(actual.profileToken.empty());
	CHECK(actual.profileId.empty());
	CHECK(actual.regions.empty());
	CHECK(actual.protocolFeatures.empty());
}

void MakeTestKeyAndNonce(unsigned char key[32], unsigned char nonce[12]) {
	for (int i = 0; i < 32; i++)
		key[i] = (unsigned char)(0x10 + i * 5);
	for (int i = 0; i < 12; i++)
		nonce[i] = (unsigned char)(0x90 + i * 3);
}

void TestSerializeRoundTrip() {
	LunaAccount src = MakeSampleAccount();
	std::string json = LunaSerializeAccount(src);
	CHECK(!json.empty());
	CHECK(json.find("TRANSIENT_ACCESS_TOKEN_MUST_NOT_SAVE") == std::string::npos);
	CHECK(json.find("TRANSIENT_PROFILE_TOKEN_MUST_NOT_SAVE") == std::string::npos);
	CHECK(json.find("TRANSIENT_PROFILE_ID") == std::string::npos);
	CHECK(json.find("eu-west-1") == std::string::npos);

	LunaAccount dst;
	CHECK(LunaDeserializeAccount(json, dst));
	CheckAccountMatches(src, dst);

	// Unknown or missing country falls back to default market (IT).
	LunaAccount fallback;
	CHECK(LunaDeserializeAccount("{\"country\":\"XX\",\"refreshToken\":\"tok\"}", fallback));
	CHECK(fallback.market.country == "IT");
	CHECK(fallback.refreshToken == "tok");

	// Reject malformed / empty-credential payloads.
	LunaAccount untouched;
	untouched.serial = "KEEP_ME";
	CHECK(!LunaDeserializeAccount("", untouched));
	CHECK(!LunaDeserializeAccount("not-json", untouched));
	CHECK(!LunaDeserializeAccount("[]", untouched));
	CHECK(!LunaDeserializeAccount("{\"cookies\":\"bad\"}", untouched));
	CHECK(!LunaDeserializeAccount("{\"cookies\":[123]}", untouched));
	CHECK(!LunaDeserializeAccount("{\"country\":\"DE\",\"cookies\":[]}", untouched));
	CHECK(untouched.serial == "KEEP_ME");
}

void TestSealOpenAndNoPlaintext() {
	LunaAccount src = MakeSampleAccount();
	MockVault vault;
	LunaKeyWrapper wrapper = MakeWrapper(vault);

	unsigned char key[32];
	unsigned char nonce[12];
	MakeTestKeyAndNonce(key, nonce);

	std::string blob;
	std::string error;
	CHECK(LunaSealAccount(src, wrapper, key, nonce, blob, error));
	CHECK(error.empty());
	CHECK(vault.wrapCalls == 1);

	// Verify binary header layout.
	CHECK(blob.size() > 8 + 56 + 12 + 4 + 16);
	const unsigned char* b = (const unsigned char*)blob.data();
	CHECK(b[0] == 'X' && b[1] == 'L' && b[2] == 'N' && b[3] == 'A');
	CHECK(b[4] == 1);
	CHECK(b[5] == 0);
	size_t wrappedLen = ((size_t)b[6] << 8) | (size_t)b[7];
	CHECK(wrappedLen == 56);
	size_t nonceOff = 8 + wrappedLen;
	CHECK(memcmp(b + nonceOff, nonce, 12) == 0);
	size_t cipherLenOff = nonceOff + 12;
	size_t cipherLen = ((size_t)b[cipherLenOff] << 24) |
		((size_t)b[cipherLenOff + 1] << 16) |
		((size_t)b[cipherLenOff + 2] << 8) |
		(size_t)b[cipherLenOff + 3];
	CHECK(blob.size() == 8 + wrappedLen + 12 + 4 + cipherLen + 16);

	// Ensure no plaintext secrets or identifiers appear anywhere in the blob.
	CHECK(blob.find("SECRET_REFRESH_TOKEN") == std::string::npos);
	CHECK(blob.find("COOKIE_ONE_VALUE") == std::string::npos);
	CHECK(blob.find("COOKIE_TWO_SUPER_SECRET_TOKEN") == std::string::npos);
	CHECK(blob.find("TRANSIENT_ACCESS_TOKEN") == std::string::npos);
	CHECK(blob.find("TRANSIENT_PROFILE_TOKEN") == std::string::npos);
	CHECK(blob.find("session-id") == std::string::npos);
	CHECK(blob.find("at-acbde") == std::string::npos);
	CHECK(blob.find("ubid-acbde") == std::string::npos);
	CHECK(blob.find(src.serial) == std::string::npos);
	CHECK(blob.find(src.deviceSerial) == std::string::npos);
	CHECK(blob.find(src.sessionId) == std::string::npos);
	CHECK(blob.find(src.tdi) == std::string::npos);
	CHECK(blob.find("Mario") == std::string::npos);
	CHECK(blob.find(std::string((const char*)key, 32)) == std::string::npos);

	// Round-trip open succeeds.
	LunaAccount opened;
	CHECK(LunaOpenAccount(blob, wrapper, opened, error));
	CHECK(vault.unwrapCalls == 1);
	CheckAccountMatches(src, opened);
}

void TestTamperDetection() {
	LunaAccount src = MakeSampleAccount();
	MockVault vault;
	LunaKeyWrapper wrapper = MakeWrapper(vault);

	unsigned char key[32];
	unsigned char nonce[12];
	MakeTestKeyAndNonce(key, nonce);

	std::string blob;
	std::string error;
	CHECK(LunaSealAccount(src, wrapper, key, nonce, blob, error));

	const unsigned char* b = (const unsigned char*)blob.data();
	size_t wrappedLen = ((size_t)b[6] << 8) | (size_t)b[7];
	size_t wrappedOff = 8;
	size_t nonceOff = wrappedOff + wrappedLen;
	size_t cipherLenOff = nonceOff + 12;
	size_t cipherOff = cipherLenOff + 4;
	size_t cipherLen = blob.size() - cipherOff - 16;
	size_t tagOff = cipherOff + cipherLen;

	size_t flipOffsets[] = {
		0,                  // magic
		4,                  // version
		5,                  // reserved
		7,                  // wrappedKeyLen
		wrappedOff + 5,     // wrapped key header
		wrappedOff + 30,    // wrapped key body
		nonceOff + 3,       // nonce
		cipherLenOff + 3,   // cipherLen
		cipherOff,          // first byte of ciphertext
		cipherOff + cipherLen / 2, // middle of ciphertext
		cipherOff + cipherLen - 1, // last byte of ciphertext
		tagOff,             // first byte of tag
		tagOff + 15         // last byte of tag
	};
	for (size_t i = 0; i < sizeof(flipOffsets) / sizeof(flipOffsets[0]); i++) {
		std::string tampered = blob;
		tampered[flipOffsets[i]] = (char)(tampered[flipOffsets[i]] ^ 0x01);
		LunaAccount out;
		out.serial = "UNCHANGED";
		error.clear();
		CHECK(!LunaOpenAccount(tampered, wrapper, out, error));
		CHECK(!error.empty());
		CHECK(out.serial == "UNCHANGED");
	}

	// Truncation and trailing garbage must fail.
	{
		std::string truncated = blob.substr(0, blob.size() - 1);
		LunaAccount out;
		CHECK(!LunaOpenAccount(truncated, wrapper, out, error));
	}
	{
		std::string extended = blob;
		extended += (char)0x00;
		LunaAccount out;
		CHECK(!LunaOpenAccount(extended, wrapper, out, error));
	}

	// Wrong unwrap key (simulating another Xbox 360 console).
	{
		MockVault otherConsole;
		otherConsole.secret = 0x3C;
		LunaKeyWrapper otherWrapper = MakeWrapper(otherConsole);
		LunaAccount out;
		out.serial = "UNCHANGED";
		error.clear();
		CHECK(!LunaOpenAccount(blob, otherWrapper, out, error));
		CHECK(out.serial == "UNCHANGED");
	}
}

void TestWrapperFailures() {
	LunaAccount src = MakeSampleAccount();
	unsigned char key[32];
	unsigned char nonce[12];
	MakeTestKeyAndNonce(key, nonce);

	// Wrap returns false.
	{
		MockVault vault;
		vault.failWrap = true;
		LunaKeyWrapper wrapper = MakeWrapper(vault);
		std::string blob = "SHOULD_BE_CLEARED";
		std::string error;
		CHECK(!LunaSealAccount(src, wrapper, key, nonce, blob, error));
		CHECK(blob.empty());
		CHECK(!error.empty());
	}

	// Wrap returns invalid length (0 and > max).
	{
		MockVault vault;
		vault.useOverrideWrapLen = true;
		vault.overrideWrapLen = 0;
		LunaKeyWrapper wrapper = MakeWrapper(vault);
		std::string blob;
		std::string error;
		CHECK(!LunaSealAccount(src, wrapper, key, nonce, blob, error));
		CHECK(blob.empty());

		vault.overrideWrapLen = 300;
		CHECK(!LunaSealAccount(src, wrapper, key, nonce, blob, error));
		CHECK(blob.empty());
	}

	// Valid blob, then unwrap returns false or wrong key length.
	MockVault good;
	LunaKeyWrapper goodWrapper = MakeWrapper(good);
	std::string blob;
	std::string error;
	CHECK(LunaSealAccount(src, goodWrapper, key, nonce, blob, error));

	{
		MockVault bad;
		bad.failUnwrap = true;
		LunaKeyWrapper badWrapper = MakeWrapper(bad);
		LunaAccount out;
		out.serial = "UNCHANGED";
		CHECK(!LunaOpenAccount(blob, badWrapper, out, error));
		CHECK(out.serial == "UNCHANGED");
	}
	{
		MockVault bad;
		bad.overrideUnwrapLen = 16;
		LunaKeyWrapper badWrapper = MakeWrapper(bad);
		LunaAccount out;
		out.serial = "UNCHANGED";
		CHECK(!LunaOpenAccount(blob, badWrapper, out, error));
		CHECK(out.serial == "UNCHANGED");
	}

	// Host save/load/erase must fail closed without writing plaintext.
	{
		std::string saveErr;
		CHECK(!LunaSaveAccount(src, saveErr));
		LunaAccount loaded;
		std::string loadErr;
		CHECK(!LunaLoadAccount(loaded, loadErr));
		CHECK(!LunaEraseSavedAccount());
	}
}

}  // namespace

int main() {
	TestSerializeRoundTrip();
	TestSealOpenAndNoPlaintext();
	TestTamperDetection();
	TestWrapperFailures();
	printf("luna_auth_store_test: ALL TESTS PASSED\n");
	return 0;
}
