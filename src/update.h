#pragma once
#include <string>

// This build's version, the same as its release tag without the "v"
#define XLUNA_VERSION "1.2.1"
// Where players download releases, shown when a newer one is out
#define XLUNA_RELEASES "github.com/Marc-Industries/XLuna/releases"

// Updates are optional: the check only runs while Check for updates is on, and nothing installs until the player
// picks Update in Settings and confirms.
enum UpdateState {
	UPDATE_IDLE,        // not checked (checks are off)
	UPDATE_CHECKING,
	UPDATE_CURRENT,     // this is the latest release
	UPDATE_FAILED,      // GitHub didn't answer
	UPDATE_AVAILABLE    // a newer release is out: UpdateAvailable has its version
};

// Asks GitHub for the latest release on a thread of its own, after TlsInit. Only the first call does anything.
void UpdateCheckStart();
// The basename of the XEX that main will relaunch (for example default.xex or XLuna.xex).
void UpdateSetRunningImage(const char* filename);
UpdateState UpdateGetState();
// The newer release's version ("0.1.4"), or empty while there's none or the check hasn't finished
std::string UpdateAvailable();
// Whether that release has an XEX the app can install itself (older releases only have the zip)
bool UpdateInstallable();
// Worker thread, once the player confirmed: downloads the new XEX, checks its size and SHA-256 against GitHub's and
// swaps it in at the running XEX's path, keeping this version as <filename>.old. True when the app should restart.
bool UpdateInstall(std::string& error);
