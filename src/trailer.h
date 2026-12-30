#pragma once
#include <string>

enum TrailerState {
	TRAILER_IDLE,
	TRAILER_LOADING,
	TRAILER_PLAYING,
	TRAILER_PAUSED,
	TRAILER_FINISHED,
	TRAILER_FAILED
};

struct TrailerFrame {
	int width, height;
	const unsigned char* planes[3];
	int pitches[3];
	unsigned int number;
	bool fullRange;
	bool bt601;
};

bool TrailerStart(const std::string& url, bool preview = false);
void TrailerStop();
void TrailerTogglePause();
TrailerState TrailerGetState(std::string& error);
bool TrailerLockFrame(TrailerFrame& frame);
void TrailerUnlockFrame();
