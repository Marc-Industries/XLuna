#pragma once
#include "luna_api.h"
#include <string>

struct LunaKeyWrapper {
	void* context;
	bool (*wrap)(void* context, const unsigned char* key, size_t keyLen,
		unsigned char* out, size_t outCap, size_t& outLen);
	bool (*unwrap)(void* context, const unsigned char* wrapped, size_t wrappedLen,
		unsigned char* out, size_t outCap, size_t& outLen);
};

// Encrypts and saves the Luna session to game:\luna_auth.bin (AES-256-GCM + console-bound key).
// Never writes plaintext credentials to disk.
bool LunaSaveAccount(const LunaAccount& account, std::string& error);
// Loads and decrypts game:\luna_auth.bin into account. Returns false if missing, corrupt, or from another console.
bool LunaLoadAccount(LunaAccount& account, std::string& error);
// Deletes game:\luna_auth.bin (and any leftover temp file).
bool LunaEraseSavedAccount();

// Pure serialization / AEAD helpers (usable in offline host tests).
std::string LunaSerializeAccount(const LunaAccount& account);
bool LunaDeserializeAccount(const std::string& json, LunaAccount& account);
bool LunaSealAccount(const LunaAccount& account, const LunaKeyWrapper& wrapper,
	const unsigned char* aesKey32, const unsigned char* nonce12,
	std::string& blob, std::string& error);
bool LunaOpenAccount(const std::string& blob, const LunaKeyWrapper& wrapper,
	LunaAccount& account, std::string& error);
