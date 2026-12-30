#include "luna_auth_store.h"
#include "json.h"
#include "mbedtls/gcm.h"
#include "mbedtls/sha256.h"
#include <stdlib.h>
#include <string.h>
#include <vector>

#ifdef _XBOX
#include "platform.h"

extern "C" {
	BOOL XeKeysObfuscate(DWORD ObfKey, const BYTE* pbInp1, DWORD cbInp1, BYTE* pbOut, DWORD* pcbOut);
	BOOL XeKeysUnObfuscate(DWORD ObfKey, const BYTE* pbInp1, DWORD cbInp1, BYTE* pbOut, DWORD* pcbOut);
	LONG XeKeysGetConsoleID(BYTE* ConsoleID, char* szConsoleID);
}
#endif

namespace {

const char AUTH_MAGIC[4] = { 'X', 'L', 'N', 'A' };
const unsigned char AUTH_VERSION = 1;
const unsigned char AUTH_SCHEME_OBF_CONSOLE = 0;  // XeKeysObfuscate with ObfKey = 1
const unsigned char AUTH_SCHEME_OBF_ROAM = 1;     // XeKeysObfuscate with ObfKey = 0
const unsigned char AUTH_SCHEME_CONSOLE_ID = 2;   // AES key masked with SHA256(consoleId KEK || label)
const unsigned char AUTH_SCHEME_APP_BOUND = 3;    // AES key masked with SHA256(app-bound KEK || label)

const size_t HEADER_LEN = 8;
const size_t AES_KEY_LEN = 32;
const size_t NONCE_LEN = 12;
const size_t CIPHER_LEN_BYTES = 4;
const size_t TAG_LEN = 16;
const size_t MAX_WRAPPED_KEY_LEN = 256;
const size_t MAX_PLAINTEXT_LEN = 256 * 1024;
const size_t MAX_BLOB_LEN = HEADER_LEN + MAX_WRAPPED_KEY_LEN + NONCE_LEN + CIPHER_LEN_BYTES + MAX_PLAINTEXT_LEN + TAG_LEN;

#ifdef _XBOX
const DWORD XBOX_OBF_KEY_ROAM = 0;
const DWORD XBOX_OBF_KEY_CONSOLE = 1;
const char* AUTH_PATH = "game:\\luna_auth.bin";
const char* AUTH_TEMP_PATH = "game:\\luna_auth.bin.tmp";
#endif

void WipeMemory(void* p, size_t n) {
	if (!p || n == 0)
		return;
	volatile unsigned char* v = (volatile unsigned char*)p;
	for (size_t i = 0; i < n; i++)
		v[i] = 0;
}

void WipeString(std::string& s) {
	if (!s.empty())
		WipeMemory(&s[0], s.size());
	s.clear();
}

void WriteBE16(unsigned char* out, uint16_t value) {
	out[0] = (unsigned char)((value >> 8) & 0xFF);
	out[1] = (unsigned char)(value & 0xFF);
}

void WriteBE32(unsigned char* out, uint32_t value) {
	out[0] = (unsigned char)((value >> 24) & 0xFF);
	out[1] = (unsigned char)((value >> 16) & 0xFF);
	out[2] = (unsigned char)((value >> 8) & 0xFF);
	out[3] = (unsigned char)(value & 0xFF);
}

uint16_t ReadBE16(const unsigned char* in) {
	return (uint16_t)(((uint16_t)in[0] << 8) | (uint16_t)in[1]);
}

uint32_t ReadBE32(const unsigned char* in) {
	return ((uint32_t)in[0] << 24) |
		((uint32_t)in[1] << 16) |
		((uint32_t)in[2] << 8) |
		(uint32_t)in[3];
}

void AppendMember(std::string& out, const char* key, const std::string& value, bool& first) {
	if (!first)
		out += ",";
	first = false;
	out += JsonQuote(key);
	out += ":";
	out += JsonQuote(value);
}

const char* AuthSchemeName(unsigned char scheme) {
	switch (scheme) {
	case AUTH_SCHEME_OBF_CONSOLE: return "obf-console";
	case AUTH_SCHEME_OBF_ROAM: return "obf-roam";
	case AUTH_SCHEME_CONSOLE_ID: return "console-id";
	case AUTH_SCHEME_APP_BOUND: return "app-bound";
	default: return "unknown";
	}
}

bool ComputeSha256(const unsigned char* data, size_t len, unsigned char out32[32]) {
	return mbedtls_sha256_ret(data, len, out32, 0) == 0;
}

bool ComputeKeyMask(const unsigned char kek[32], unsigned char maskOut[AES_KEY_LEN]) {
	static const char label[] = "XLUNA-KEY-MASK";
	unsigned char buf[32 + sizeof(label) - 1];
	memcpy(buf, kek, 32);
	memcpy(buf + 32, label, sizeof(label) - 1);
	bool ok = ComputeSha256(buf, sizeof(buf), maskOut);
	WipeMemory(buf, sizeof(buf));
	return ok;
}

bool ComputeAppBoundKek(unsigned char kekOut[32]) {
	static const char appConst[] = "XLUNA-APP-BOUND-KEK-V1::XBOX360::AES256GCM::PERSIST";
	return ComputeSha256((const unsigned char*)appConst, sizeof(appConst) - 1, kekOut);
}

bool XorKeyWithKek(const unsigned char* inKey, size_t inLen, const unsigned char kek[32],
	unsigned char* out, size_t outCap, size_t& outLen) {
	if (!inKey || inLen != AES_KEY_LEN || !out || outCap < AES_KEY_LEN)
		return false;
	unsigned char mask[AES_KEY_LEN];
	if (!ComputeKeyMask(kek, mask))
		return false;
	for (size_t i = 0; i < AES_KEY_LEN; i++)
		out[i] = (unsigned char)(inKey[i] ^ mask[i]);
	WipeMemory(mask, sizeof(mask));
	outLen = AES_KEY_LEN;
	return true;
}

#ifdef _XBOX
bool ComputeConsoleIdKek(unsigned char kekOut[32]) {
	BYTE consoleId[16];
	char szConsoleId[32];
	memset(consoleId, 0, sizeof(consoleId));
	memset(szConsoleId, 0, sizeof(szConsoleId));
	LONG status = XeKeysGetConsoleID(consoleId, szConsoleId);
	if (status != 0) {
		Log("Luna auth: XeKeysGetConsoleID failed (status=0x%08X)", (unsigned)status);
		WipeMemory(consoleId, sizeof(consoleId));
		WipeMemory(szConsoleId, sizeof(szConsoleId));
		return false;
	}
	bool nonZero = false;
	for (int i = 0; i < 5; i++) {
		if (consoleId[i] != 0) {
			nonZero = true;
			break;
		}
	}
	if (!nonZero) {
		Log("Luna auth: XeKeysGetConsoleID returned all-zero ID");
		WipeMemory(consoleId, sizeof(consoleId));
		WipeMemory(szConsoleId, sizeof(szConsoleId));
		return false;
	}
	static const char prefix[] = "XLUNA-CONSOLE-KEK-V1";
	static const char suffix[] = "X360";
	unsigned char buf[(sizeof(prefix) - 1) + 5 + (sizeof(suffix) - 1)];
	size_t pos = 0;
	memcpy(buf + pos, prefix, sizeof(prefix) - 1);
	pos += sizeof(prefix) - 1;
	memcpy(buf + pos, consoleId, 5);
	pos += 5;
	memcpy(buf + pos, suffix, sizeof(suffix) - 1);
	pos += sizeof(suffix) - 1;
	bool ok = ComputeSha256(buf, pos, kekOut);
	WipeMemory(buf, sizeof(buf));
	WipeMemory(consoleId, sizeof(consoleId));
	WipeMemory(szConsoleId, sizeof(szConsoleId));
	return ok;
}

bool VerifyAuthFileSize(const char* path, size_t expectedSize) {
	HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		Log("Luna auth: verify reopen failed for %s (err=%u)", path, (unsigned)GetLastError());
		return false;
	}
	DWORD actual = GetFileSize(file, NULL);
	CloseHandle(file);
	if (actual == INVALID_FILE_SIZE || (size_t)actual != expectedSize) {
		Log("Luna auth: verify size mismatch for %s (got=%u expected=%u)",
			path, (unsigned)actual, (unsigned)expectedSize);
		return false;
	}
	return true;
}

bool TryXboxWrapWithKey(DWORD obfKey, const unsigned char* key, size_t keyLen,
	unsigned char* out, size_t outCap, size_t& outLen) {
	DWORD wrappedLen = (DWORD)outCap;
	BOOL ok = XeKeysObfuscate(obfKey, key, (DWORD)keyLen, out, &wrappedLen);
	if (!ok || wrappedLen == 0 || wrappedLen > outCap) {
		Log("Luna auth: XeKeysObfuscate(key=%u) failed (ok=%d len=%u err=%u)",
			(unsigned)obfKey, (int)ok, (unsigned)wrappedLen, (unsigned)GetLastError());
		WipeMemory(out, outCap);
		return false;
	}

	// Verify round-trip unwrap before trusting the wrapped key on disk.
	unsigned char check[128];
	DWORD checkLen = sizeof(check);
	BOOL unOk = XeKeysUnObfuscate(obfKey, out, wrappedLen, check, &checkLen);
	bool valid = unOk && checkLen == keyLen && memcmp(check, key, keyLen) == 0;
	WipeMemory(check, sizeof(check));
	if (!valid) {
		Log("Luna auth: XeKeysUnObfuscate round-trip failed (key=%u ok=%d len=%u err=%u)",
			(unsigned)obfKey, (int)unOk, (unsigned)checkLen, (unsigned)GetLastError());
		WipeMemory(out, wrappedLen);
		return false;
	}

	outLen = (size_t)wrappedLen;
	return true;
}

bool XboxWrapKey(void* context, const unsigned char* key, size_t keyLen,
	unsigned char* out, size_t outCap, size_t& outLen) {
	unsigned char* schemeOut = (unsigned char*)context;
	if (!key || keyLen != AES_KEY_LEN || !out || outCap < 128)
		return false;
	if (TryXboxWrapWithKey(XBOX_OBF_KEY_CONSOLE, key, keyLen, out, outCap, outLen)) {
		if (schemeOut) *schemeOut = AUTH_SCHEME_OBF_CONSOLE;
		return true;
	}
	if (TryXboxWrapWithKey(XBOX_OBF_KEY_ROAM, key, keyLen, out, outCap, outLen)) {
		if (schemeOut) *schemeOut = AUTH_SCHEME_OBF_ROAM;
		Log("Luna auth: using roaming XeKeysObfuscate fallback");
		return true;
	}
	unsigned char kek[32];
	if (ComputeConsoleIdKek(kek)) {
		bool ok = XorKeyWithKek(key, keyLen, kek, out, outCap, outLen);
		WipeMemory(kek, sizeof(kek));
		if (ok) {
			if (schemeOut) *schemeOut = AUTH_SCHEME_CONSOLE_ID;
			Log("Luna auth: using ConsoleID-bound key wrap fallback");
			return true;
		}
	}
	if (ComputeAppBoundKek(kek)) {
		bool ok = XorKeyWithKek(key, keyLen, kek, out, outCap, outLen);
		WipeMemory(kek, sizeof(kek));
		if (ok) {
			if (schemeOut) *schemeOut = AUTH_SCHEME_APP_BOUND;
			Log("Luna auth: using app-bound key wrap fallback");
			return true;
		}
	}
	Log("Luna auth: all key wrap schemes failed");
	return false;
}

bool XboxUnwrapKey(void* context, const unsigned char* wrapped, size_t wrappedLen,
	unsigned char* out, size_t outCap, size_t& outLen) {
	unsigned char* schemePtr = (unsigned char*)context;
	unsigned char scheme = schemePtr ? *schemePtr : AUTH_SCHEME_OBF_CONSOLE;
	if (!wrapped || wrappedLen == 0 || !out || outCap < AES_KEY_LEN)
		return false;

	if (scheme == AUTH_SCHEME_OBF_CONSOLE || scheme == AUTH_SCHEME_OBF_ROAM) {
		DWORD obfKey = (scheme == AUTH_SCHEME_OBF_ROAM) ? XBOX_OBF_KEY_ROAM : XBOX_OBF_KEY_CONSOLE;
		unsigned char temp[128];
		DWORD tempLen = sizeof(temp);
		BOOL ok = XeKeysUnObfuscate(obfKey, wrapped, (DWORD)wrappedLen, temp, &tempLen);
		bool valid = ok && tempLen == AES_KEY_LEN && tempLen <= outCap;
		if (valid) {
			memcpy(out, temp, tempLen);
			outLen = (size_t)tempLen;
		} else {
			Log("Luna auth: XeKeysUnObfuscate(key=%u) failed (ok=%d len=%u err=%u)",
				(unsigned)obfKey, (int)ok, (unsigned)tempLen, (unsigned)GetLastError());
		}
		WipeMemory(temp, sizeof(temp));
		return valid;
	}

	if (scheme == AUTH_SCHEME_CONSOLE_ID) {
		unsigned char kek[32];
		if (!ComputeConsoleIdKek(kek))
			return false;
		bool ok = XorKeyWithKek(wrapped, wrappedLen, kek, out, outCap, outLen);
		WipeMemory(kek, sizeof(kek));
		if (!ok)
			Log("Luna auth: ConsoleID key unwrap failed (len=%u)", (unsigned)wrappedLen);
		return ok;
	}

	if (scheme == AUTH_SCHEME_APP_BOUND) {
		unsigned char kek[32];
		if (!ComputeAppBoundKek(kek))
			return false;
		bool ok = XorKeyWithKek(wrapped, wrappedLen, kek, out, outCap, outLen);
		WipeMemory(kek, sizeof(kek));
		if (!ok)
			Log("Luna auth: app-bound key unwrap failed (len=%u)", (unsigned)wrappedLen);
		return ok;
	}

	Log("Luna auth: unsupported unwrap scheme %u", (unsigned)scheme);
	return false;
}

LunaKeyWrapper MakeXboxKeyWrapper(unsigned char* schemeSlot) {
	LunaKeyWrapper wrapper;
	wrapper.context = schemeSlot;
	wrapper.wrap = XboxWrapKey;
	wrapper.unwrap = XboxUnwrapKey;
	return wrapper;
}
#endif

}  // namespace

std::string LunaSerializeAccount(const LunaAccount& account) {
	std::string out = "{";
	bool first = true;
	AppendMember(out, "country", account.market.country, first);
	AppendMember(out, "serial", account.serial, first);
	AppendMember(out, "deviceSerial", account.deviceSerial, first);
	AppendMember(out, "sessionId", account.sessionId, first);
	AppendMember(out, "tdi", account.tdi, first);
	AppendMember(out, "customerName", account.customerName, first);
	AppendMember(out, "selectedProfileId", account.selectedProfileId, first);
	AppendMember(out, "refreshToken", account.refreshToken, first);

	out += ",\"cookies\":[";
	for (size_t i = 0; i < account.cookies.size(); i++) {
		if (i > 0)
			out += ",";
		const LunaCookie& c = account.cookies[i];
		out += "{\"name\":";
		out += JsonQuote(c.name);
		out += ",\"value\":";
		out += JsonQuote(c.value);
		out += ",\"domain\":";
		out += JsonQuote(c.domain);
		out += ",\"path\":";
		out += JsonQuote(c.path);
		out += "}";
	}
	out += "]}";
	return out;
}

bool LunaDeserializeAccount(const std::string& json, LunaAccount& account) {
	if (json.empty())
		return false;

	Json* root = JsonParse(json);
	if (!root)
		return false;
	if (root->type != JSON_OBJECT) {
		JsonFree(root);
		return false;
	}

	LunaAccount parsed;
	std::string country = JsonString(root, "country", "");
	parsed.market = country.empty() ? LunaDefaultMarket() : LunaFindMarket(country);
	parsed.serial = JsonString(root, "serial", "");
	parsed.deviceSerial = JsonString(root, "deviceSerial", "");
	parsed.sessionId = JsonString(root, "sessionId", "");
	parsed.tdi = JsonString(root, "tdi", "");
	parsed.customerName = JsonString(root, "customerName", "");
	parsed.selectedProfileId = JsonString(root, "selectedProfileId", "");
	parsed.refreshToken = JsonString(root, "refreshToken", "");

	Json* cookiesNode = JsonGet(root, "cookies");
	if (cookiesNode) {
		if (cookiesNode->type != JSON_ARRAY) {
			JsonFree(root);
			return false;
		}
		for (Json* item = cookiesNode->child; item; item = item->next) {
			if (item->type != JSON_OBJECT) {
				JsonFree(root);
				return false;
			}
			std::string name = JsonString(item, "name", "");
			if (name.empty())
				continue;
			LunaCookie cookie;
			cookie.name = name;
			cookie.value = JsonString(item, "value", "");
			cookie.domain = JsonString(item, "domain", "");
			cookie.path = JsonString(item, "path", "/");
			parsed.cookies.push_back(cookie);
		}
	}

	JsonFree(root);

	if (parsed.cookies.empty() && parsed.refreshToken.empty())
		return false;

	account = parsed;
	return true;
}

bool LunaSealAccount(const LunaAccount& account, const LunaKeyWrapper& wrapper,
	const unsigned char* aesKey32, const unsigned char* nonce12,
	std::string& blob, std::string& error) {
	blob.clear();
	if (!wrapper.wrap || !aesKey32 || !nonce12) {
		error = "invalid auth seal arguments";
		return false;
	}

	unsigned char wrapped[MAX_WRAPPED_KEY_LEN];
	memset(wrapped, 0, sizeof(wrapped));
	size_t wrappedLen = 0;
	if (!wrapper.wrap(wrapper.context, aesKey32, AES_KEY_LEN, wrapped, sizeof(wrapped), wrappedLen)) {
		WipeMemory(wrapped, sizeof(wrapped));
		error = "key wrapping failed";
		return false;
	}
	if (wrappedLen == 0 || wrappedLen > MAX_WRAPPED_KEY_LEN || wrappedLen > 0xFFFF) {
		WipeMemory(wrapped, sizeof(wrapped));
		error = "invalid wrapped key length";
		return false;
	}

	std::string plaintext = LunaSerializeAccount(account);
	if (plaintext.empty() || plaintext.size() > MAX_PLAINTEXT_LEN) {
		WipeString(plaintext);
		WipeMemory(wrapped, sizeof(wrapped));
		error = "serialized session size out of bounds";
		return false;
	}

	unsigned char scheme = AUTH_SCHEME_OBF_CONSOLE;
#ifdef _XBOX
	if (wrapper.context)
		scheme = *(const unsigned char*)wrapper.context;
#endif
	std::string aad;
	aad.resize(HEADER_LEN + wrappedLen);
	aad[0] = AUTH_MAGIC[0];
	aad[1] = AUTH_MAGIC[1];
	aad[2] = AUTH_MAGIC[2];
	aad[3] = AUTH_MAGIC[3];
	aad[4] = (char)AUTH_VERSION;
	aad[5] = (char)scheme;
	WriteBE16((unsigned char*)&aad[6], (uint16_t)wrappedLen);
	memcpy(&aad[HEADER_LEN], wrapped, wrappedLen);

	std::string ciphertext;
	ciphertext.resize(plaintext.size());
	unsigned char tag[TAG_LEN];
	memset(tag, 0, sizeof(tag));

	mbedtls_gcm_context gcm;
	mbedtls_gcm_init(&gcm);
	int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, aesKey32, 256);
	if (rc == 0) {
		rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT,
			plaintext.size(), nonce12, NONCE_LEN,
			(const unsigned char*)aad.data(), aad.size(),
			(const unsigned char*)plaintext.data(),
			(unsigned char*)&ciphertext[0],
			TAG_LEN, tag);
	}
	mbedtls_gcm_free(&gcm);

	WipeString(plaintext);
	WipeMemory(wrapped, sizeof(wrapped));

	if (rc != 0) {
		WipeMemory(tag, sizeof(tag));
		error = "encryption failed";
		return false;
	}

	unsigned char lenBuf[CIPHER_LEN_BYTES];
	WriteBE32(lenBuf, (uint32_t)ciphertext.size());

	size_t totalSize = aad.size() + NONCE_LEN + CIPHER_LEN_BYTES + ciphertext.size() + TAG_LEN;
	blob.reserve(totalSize);
	blob.append(aad.data(), aad.size());
	blob.append((const char*)nonce12, NONCE_LEN);
	blob.append((const char*)lenBuf, CIPHER_LEN_BYTES);
	blob.append(ciphertext.data(), ciphertext.size());
	blob.append((const char*)tag, TAG_LEN);

	WipeMemory(tag, sizeof(tag));
	return true;
}

bool LunaOpenAccount(const std::string& blob, const LunaKeyWrapper& wrapper,
	LunaAccount& account, std::string& error) {
	if (!wrapper.unwrap) {
		error = "invalid auth open arguments";
		return false;
	}

	const size_t minSize = HEADER_LEN + NONCE_LEN + CIPHER_LEN_BYTES + TAG_LEN;
	if (blob.size() < minSize || blob.size() > MAX_BLOB_LEN) {
		error = "invalid auth blob size";
		return false;
	}

	const unsigned char* data = (const unsigned char*)blob.data();
	if (memcmp(data, AUTH_MAGIC, sizeof(AUTH_MAGIC)) != 0) {
		error = "invalid auth magic";
		return false;
	}
	if (data[4] != AUTH_VERSION) {
		error = "unsupported auth version";
		return false;
	}
	if (data[5] != AUTH_SCHEME_OBF_CONSOLE &&
		data[5] != AUTH_SCHEME_OBF_ROAM &&
		data[5] != AUTH_SCHEME_CONSOLE_ID &&
		data[5] != AUTH_SCHEME_APP_BOUND) {
		error = "invalid auth header";
		return false;
	}
#ifdef _XBOX
	if (wrapper.context)
		*(unsigned char*)wrapper.context = data[5];
#endif

	size_t wrappedLen = (size_t)ReadBE16(data + 6);
	if (wrappedLen == 0 || wrappedLen > MAX_WRAPPED_KEY_LEN) {
		error = "invalid wrapped key length";
		return false;
	}
	if (blob.size() < minSize + wrappedLen) {
		error = "truncated auth blob";
		return false;
	}

	const size_t aadLen = HEADER_LEN + wrappedLen;
	const unsigned char* wrappedPtr = data + HEADER_LEN;
	const unsigned char* noncePtr = data + aadLen;
	const unsigned char* cipherLenPtr = noncePtr + NONCE_LEN;
	uint32_t cipherLen = ReadBE32(cipherLenPtr);
	if (cipherLen == 0 || (size_t)cipherLen > MAX_PLAINTEXT_LEN) {
		error = "invalid ciphertext length";
		return false;
	}

	size_t fixedSize = aadLen + NONCE_LEN + CIPHER_LEN_BYTES + TAG_LEN;
	if (blob.size() - fixedSize != (size_t)cipherLen) {
		error = "auth blob length mismatch";
		return false;
	}

	const unsigned char* cipherPtr = cipherLenPtr + CIPHER_LEN_BYTES;
	const unsigned char* tagPtr = cipherPtr + cipherLen;

	unsigned char aesKey[AES_KEY_LEN];
	memset(aesKey, 0, sizeof(aesKey));
	size_t aesKeyLen = 0;
	if (!wrapper.unwrap(wrapper.context, wrappedPtr, wrappedLen, aesKey, sizeof(aesKey), aesKeyLen) ||
		aesKeyLen != AES_KEY_LEN) {
		WipeMemory(aesKey, sizeof(aesKey));
		error = "key unwrap failed";
		return false;
	}

	std::string plaintext;
	plaintext.resize((size_t)cipherLen);

	mbedtls_gcm_context gcm;
	mbedtls_gcm_init(&gcm);
	int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, aesKey, 256);
	if (rc == 0) {
		rc = mbedtls_gcm_auth_decrypt(&gcm,
			(size_t)cipherLen,
			noncePtr, NONCE_LEN,
			data, aadLen,
			tagPtr, TAG_LEN,
			cipherPtr,
			(unsigned char*)&plaintext[0]);
	}
	mbedtls_gcm_free(&gcm);
	WipeMemory(aesKey, sizeof(aesKey));

	if (rc != 0) {
		WipeString(plaintext);
		error = "authentication failed";
		return false;
	}

	bool ok = LunaDeserializeAccount(plaintext, account);
	WipeString(plaintext);
	if (!ok) {
		error = "invalid decrypted session payload";
		return false;
	}
	return true;
}

bool LunaSaveAccount(const LunaAccount& account, std::string& error) {
#ifdef _XBOX
	if (account.cookies.empty() && account.refreshToken.empty()) {
		error = "no credentials to save";
		return false;
	}

	unsigned char aesKey[AES_KEY_LEN];
	unsigned char nonce[NONCE_LEN];
	RandomBytes(aesKey, sizeof(aesKey));
	RandomBytes(nonce, sizeof(nonce));

	std::string blob;
	unsigned char scheme = AUTH_SCHEME_OBF_CONSOLE;
	LunaKeyWrapper wrapper = MakeXboxKeyWrapper(&scheme);
	bool sealed = LunaSealAccount(account, wrapper, aesKey, nonce, blob, error);
	WipeMemory(aesKey, sizeof(aesKey));
	WipeMemory(nonce, sizeof(nonce));
	if (!sealed) {
		Log("Luna auth: failed to encrypt session (%s)", error.c_str());
		return false;
	}

	if (!WriteFileString(AUTH_TEMP_PATH, blob)) {
		DWORD err = GetLastError();
		DeleteFileA(AUTH_TEMP_PATH);
		// Fallback to direct write if temp creation failed on game: drive
		if (!WriteFileString(AUTH_PATH, blob) || !VerifyAuthFileSize(AUTH_PATH, blob.size())) {
			DWORD err2 = GetLastError();
			error = "failed to write encrypted session";
			Log("Luna auth: failed to write encrypted session (tmp err=%u, direct err=%u, scheme=%u/%s)",
				(unsigned)err, (unsigned)err2, (unsigned)scheme, AuthSchemeName(scheme));
			return false;
		}
		Log("Luna auth: saved encrypted session (direct write, %u bytes, scheme=%u/%s)",
			(unsigned)blob.size(), (unsigned)scheme, AuthSchemeName(scheme));
		return true;
	}
	if (!VerifyAuthFileSize(AUTH_TEMP_PATH, blob.size())) {
		DeleteFileA(AUTH_TEMP_PATH);
		if (!WriteFileString(AUTH_PATH, blob) || !VerifyAuthFileSize(AUTH_PATH, blob.size())) {
			error = "failed to verify encrypted session";
			Log("Luna auth: temp and direct write verification failed (scheme=%u/%s)",
				(unsigned)scheme, AuthSchemeName(scheme));
			return false;
		}
		Log("Luna auth: saved encrypted session (direct write after temp verify failure, %u bytes, scheme=%u/%s)",
			(unsigned)blob.size(), (unsigned)scheme, AuthSchemeName(scheme));
		return true;
	}
	if (GetFileAttributesA(AUTH_PATH) != (DWORD)-1) {
		SetFileAttributesA(AUTH_PATH, FILE_ATTRIBUTE_NORMAL);
		if (!DeleteFileA(AUTH_PATH)) {
			DWORD delErr = GetLastError();
			Log("Luna auth: warning, could not remove old session file (err=%u)", (unsigned)delErr);
		}
	}
	if (!MoveFileA(AUTH_TEMP_PATH, AUTH_PATH)) {
		DWORD moveErr = GetLastError();
		if (!WriteFileString(AUTH_PATH, blob) || !VerifyAuthFileSize(AUTH_PATH, blob.size())) {
			DWORD writeErr = GetLastError();
			DeleteFileA(AUTH_TEMP_PATH);
			error = "failed to finalize encrypted session";
			Log("Luna auth: failed to finalize session (move err=%u, direct err=%u, scheme=%u/%s)",
				(unsigned)moveErr, (unsigned)writeErr, (unsigned)scheme, AuthSchemeName(scheme));
			return false;
		}
		DeleteFileA(AUTH_TEMP_PATH);
		Log("Luna auth: saved encrypted session (direct fallback, %u bytes, scheme=%u/%s)",
			(unsigned)blob.size(), (unsigned)scheme, AuthSchemeName(scheme));
		return true;
	}
	if (!VerifyAuthFileSize(AUTH_PATH, blob.size())) {
		error = "failed to verify saved session";
		Log("Luna auth: saved session verification failed after move (scheme=%u/%s)",
			(unsigned)scheme, AuthSchemeName(scheme));
		return false;
	}
	Log("Luna auth: saved encrypted session (%u bytes, scheme=%u/%s)",
		(unsigned)blob.size(), (unsigned)scheme, AuthSchemeName(scheme));
	return true;
#else
	(void)account;
	error = "console key vault unavailable on host";
	return false;
#endif
}

bool LunaLoadAccount(LunaAccount& account, std::string& error) {
#ifdef _XBOX
	HANDLE file = CreateFileA(AUTH_PATH, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		error = "no saved session";
		return false;
	}
	DWORD size = GetFileSize(file, NULL);
	if (size == INVALID_FILE_SIZE || size == 0 || size > MAX_BLOB_LEN) {
		CloseHandle(file);
		error = "invalid saved session size";
		Log("Luna auth: failed to decrypt saved session");
		return false;
	}
	std::string blob;
	blob.resize((size_t)size);
	DWORD read = 0;
	BOOL readOk = ReadFile(file, &blob[0], size, &read, NULL);
	CloseHandle(file);
	if (!readOk || read != size) {
		error = "failed to read saved session";
		Log("Luna auth: failed to decrypt saved session");
		return false;
	}

	unsigned char scheme = AUTH_SCHEME_OBF_CONSOLE;
	LunaKeyWrapper wrapper = MakeXboxKeyWrapper(&scheme);
	if (!LunaOpenAccount(blob, wrapper, account, error)) {
		Log("Luna auth: failed to decrypt saved session (%s, scheme=%u/%s, size=%u)",
			error.c_str(), (unsigned)scheme, AuthSchemeName(scheme), (unsigned)blob.size());
		return false;
	}
	Log("Luna auth: loaded encrypted session (%u bytes, scheme=%u/%s, cookies=%u, hasRefresh=%d)",
		(unsigned)blob.size(), (unsigned)scheme, AuthSchemeName(scheme),
		(unsigned)account.cookies.size(), account.refreshToken.empty() ? 0 : 1);
	return true;
#else
	(void)account;
	error = "console key vault unavailable on host";
	return false;
#endif
}

bool LunaEraseSavedAccount() {
#ifdef _XBOX
	bool ok = true;
	if (!DeleteFileA(AUTH_PATH)) {
		DWORD err = GetLastError();
		if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
			ok = false;
	}
	if (!DeleteFileA(AUTH_TEMP_PATH)) {
		DWORD err = GetLastError();
		if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
			ok = false;
	}
	if (ok)
		Log("Luna auth: erased saved session");
	else
		Log("Luna auth: failed to erase saved session");
	return ok;
#else
	return false;
#endif
}
