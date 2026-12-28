#pragma once
#include <string>
#include <vector>

// What XLuna needs from NVIDIA's offer. The server is ICE-lite and bundles every media line on one UDP port.
struct Offer {
	std::string ufrag, pwd;
	std::string fingerprint;            // "AA:BB:..." of the server's DTLS certificate, SHA-256
	int port;                           // the bundled media port from the m= lines
	std::vector<std::string> kinds;     // m= line kinds in order: audio, video, application
	std::vector<std::string> mids;
	std::vector<std::string> directions;
	int videoPt, rtxPt, audioPt;        // H.264 Constrained Baseline, its RTX and Opus
	std::string videoFmtp;
	int twccId;                         // RTP header extension id of the transport-wide sequence number, or 0
	int riThresholdMs;                  // a=ri.* input capabilities, echoed back in the nvstSdp
	std::string riHidMask, riGamepadMask, riHidPrMask;
};

bool ParseOffer(const std::string& sdp, Offer& offer, std::string& error);
std::vector<std::string> Lines(const std::string& text);

// Our side of the session
struct Answer {
	std::string ufrag, pwd, fingerprint;
	int width, height, fps, maxKbps;
	int slices;    // slices per picture to ask the encoder for, one per decoder thread
};

// The standard WebRTC answer, one section per offered m= line
std::string BuildAnswer(const Offer& offer, const Answer& answer);
// The NVST parameter blob sent next to the answer, following OpenNOW-vita's build_nvst_sdp_from_answer
std::string BuildNvstSdp(const Offer& offer, const Answer& answer);

// Luna-compatible local SDP offer builder
std::string BuildLunaOffer(const std::string& ufrag, const std::string& pwd, const std::string& fingerprint, int localPort);
std::string BuildLunaOfferEx(const std::string& ufrag, const std::string& pwd, const std::string& fingerprint,
	const std::string& localIp, int localPort, int height, int fps, bool transportCc);

struct LunaCandidate {
	std::string foundation;
	int component;
	std::string protocol;
	int priority;
	std::string address;
	int port;
	std::string type; // host/srflx/relay
};

struct LunaAnswer {
	std::string ufrag, pwd, fingerprint;
	std::string setup; // actpass/active/passive
	int videoPt, rtxPt, audioPt;
	int twccId;
	int sctpPort;
	bool iceLite;
	std::vector<LunaCandidate> candidates;
};

bool ParseLunaAnswer(const std::string& sdp, LunaAnswer& out, std::string& error);
