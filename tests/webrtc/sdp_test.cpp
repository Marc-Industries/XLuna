#include <assert.h>
#include <stdio.h>
#include <string>
#include "sdp.h"

static void TestBuildLunaOffer() {
	std::string fp = "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99";
	std::string offer = BuildLunaOfferEx("testufrag", "testpassword123456789012", fp, "192.168.1.42", 54321, 720, 60, true);
	assert(offer.find("a=group:BUNDLE 0 1 2\r\n") != std::string::npos);
	assert(offer.find("a=ice-ufrag:testufrag\r\n") != std::string::npos);
	assert(offer.find("a=ice-pwd:testpassword123456789012\r\n") != std::string::npos);
	assert(offer.find("a=fingerprint:sha-256 " + fp + "\r\n") != std::string::npos);
	assert(offer.find("a=setup:actpass\r\n") != std::string::npos);
	assert(offer.find("a=candidate:1 1 UDP 2122260223 192.168.1.42 54321 typ host\r\n") != std::string::npos);
	assert(offer.find("m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\n") != std::string::npos);
	assert(offer.find("profile-level-id=42e020\r\n") != std::string::npos);
	assert(offer.find("a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n") != std::string::npos);
	assert(offer.find("m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n") != std::string::npos);
	assert(offer.find("a=rtpmap:111 opus/48000/2\r\n") != std::string::npos);
	assert(offer.find("m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n") != std::string::npos);
	assert(offer.find("a=sctp-port:5000\r\n") != std::string::npos);

	// Round-trip via ParseLunaAnswer
	LunaAnswer parsed;
	std::string err;
	assert(ParseLunaAnswer(offer, parsed, err));
	assert(parsed.ufrag == "testufrag");
	assert(parsed.pwd == "testpassword123456789012");
	assert(parsed.fingerprint == fp);
	assert(parsed.setup == "actpass");
	assert(parsed.videoPt == 96);
	assert(parsed.rtxPt == 97);
	assert(parsed.audioPt == 111);
	assert(parsed.twccId == 3);
	assert(parsed.sctpPort == 5000);
	assert(!parsed.iceLite);
	assert(parsed.candidates.size() == 1);
	assert(parsed.candidates[0].address == "192.168.1.42");
	assert(parsed.candidates[0].port == 54321);
	assert(parsed.candidates[0].type == "host");

	// Verify basic BuildLunaOffer wrapper too
	std::string basicOffer = BuildLunaOffer("u1", "p1", fp, 50001);
	assert(basicOffer.find("a=candidate:1 1 UDP 2122260223 127.0.0.1 50001 typ host\r\n") != std::string::npos);
	assert(basicOffer.find("rmcat-transport-wide-cc") == std::string::npos);
	printf("TestBuildLunaOffer PASSED\n");
}

static void TestParseLunaAnswerRealistic() {
	// Realistic Luna answer with LF line endings, ICE-lite, multiple candidates (UDP host/srflx/relay, plus TCP and IPv6 ignored),
	// custom payload types, and RTX apt mapping.
	std::string sdp =
		"v=0\n"
		"o=- 987654321 2 IN IP4 127.0.0.1\n"
		"s=-\n"
		"t=0 0\n"
		"a=ice-lite\n"
		"a=group:BUNDLE 0 1 2\n"
		"m=video 9 UDP/TLS/RTP/SAVPF 102 103\n"
		"c=IN IP4 203.0.113.10\n"
		"a=ice-ufrag:lunaSrvUfrag\n"
		"a=ice-pwd:lunaSrvPassword0123456789\n"
		"a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\n"
		"a=setup:active\n"
		"a=mid:0\n"
		"a=extmap:5 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\n"
		"a=rtpmap:102 H264/90000\n"
		"a=rtpmap:103 rtx/90000\n"
		"a=fmtp:103 apt=102\n"
		"a=candidate:1 1 udp 2122260223 203.0.113.10 49152 typ host\n"
		"a=candidate:2 1 UDP 1686052607 198.51.100.20 50000 typ srflx raddr 10.0.0.1 rport 49152\n"
		"a=candidate:3 1 udp 41885439 192.0.2.30 3478 typ relay raddr 198.51.100.20 rport 50000\n"
		"a=candidate:4 1 tcp 1518280447 203.0.113.10 443 typ host tcptype passive\n"
		"a=candidate:5 1 udp 2122260223 2001:db8::1 49152 typ host\n"
		"m=audio 9 UDP/TLS/RTP/SAVPF 63 111\n"
		"a=mid:1\n"
		"a=rtpmap:63 red/48000/2\n"
		"a=rtpmap:111 opus/48000/2\n"
		"m=application 9 UDP/DTLS/SCTP webrtc-datachannel\n"
		"a=mid:2\n"
		"a=sctp-port:5000\n";

	LunaAnswer ans;
	std::string err;
	assert(ParseLunaAnswer(sdp, ans, err));
	assert(ans.ufrag == "lunaSrvUfrag");
	assert(ans.pwd == "lunaSrvPassword0123456789");
	assert(ans.setup == "active");
	assert(ans.iceLite == true);
	assert(ans.videoPt == 102);
	assert(ans.rtxPt == 103);
	assert(ans.audioPt == 111);
	assert(ans.twccId == 5);
	assert(ans.sctpPort == 5000);
	assert(ans.candidates.size() == 3);
	assert(ans.candidates[0].address == "203.0.113.10" && ans.candidates[0].port == 49152 && ans.candidates[0].type == "host" && ans.candidates[0].priority == 2122260223);
	assert(ans.candidates[1].address == "198.51.100.20" && ans.candidates[1].port == 50000 && ans.candidates[1].type == "srflx");
	assert(ans.candidates[2].address == "192.0.2.30" && ans.candidates[2].port == 3478 && ans.candidates[2].type == "relay");
	printf("TestParseLunaAnswerRealistic PASSED\n");
}

static void TestParseLunaAnswerMissingCreds() {
	LunaAnswer ans;
	std::string err;
	assert(!ParseLunaAnswer("v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n", ans, err));
	assert(!err.empty());
	printf("TestParseLunaAnswerMissingCreds PASSED\n");
}

static void TestParseLunaAnswerSessionLevel() {
	std::string sdp =
		"v=0\r\n"
		"a=ice-ufrag:sessUfrag\r\n"
		"a=ice-pwd:sessPassword\r\n"
		"a=fingerprint:sha-256 AA:BB:CC\r\n"
		"a=setup:passive\r\n"
		"a=extmap:7 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
		"m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
		"a=rtpmap:96 H264/90000\r\n"
		"m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
		"a=rtpmap:111 opus/48000/2\r\n";

	LunaAnswer ans;
	std::string err;
	assert(ParseLunaAnswer(sdp, ans, err));
	assert(ans.ufrag == "sessUfrag");
	assert(ans.pwd == "sessPassword");
	assert(ans.fingerprint == "AA:BB:CC");
	assert(ans.setup == "passive");
	assert(ans.twccId == 7);
	assert(ans.videoPt == 96);
	assert(ans.rtxPt == -1);
	assert(ans.audioPt == 111);
	assert(ans.candidates.empty());
	printf("TestParseLunaAnswerSessionLevel PASSED\n");
}

int main() {
	TestBuildLunaOffer();
	TestParseLunaAnswerRealistic();
	TestParseLunaAnswerMissingCreds();
	TestParseLunaAnswerSessionLevel();
	printf("ALL SDP TESTS PASSED\n");
	return 0;
}
