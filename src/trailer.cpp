// Steam MP4 trailers use a separate FFmpeg demux/decode path; game RTP remains in video.cpp.
#include "trailer.h"
#include "http.h"
#include "platform.h"
#include "video.h"
#include <xaudio2.h>
#include <errno.h>
#include <string.h>
#include <utility>
#include <vector>

#define __STDC_CONSTANT_MACROS
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/mathematics.h>
#include <libavutil/samplefmt.h>
#include <libavutil/log.h>
extern AVCodec ff_aac_decoder;
extern AVInputFormat ff_mov_demuxer;
}

namespace {

const int IO_BUFFER_SIZE = 32768;
const int AUDIO_SLOTS = 16;
const int MAX_FRAME_WIDTH = 1920;
const int MAX_FRAME_HEIGHT = 1080;
const size_t MAX_HLS_BYTES = 24 * 1024 * 1024;

struct MemoryInput {
	const unsigned char* data;
	size_t size;
	size_t pos;
};

CRITICAL_SECTION frameLock;
HANDLE trailerThread;
volatile LONG stopping;
volatile LONG paused;
TrailerState state = TRAILER_IDLE;
std::string trailerError;
std::vector<unsigned char> frameBytes;
int frameWidth, frameHeight;
unsigned int frameNumber;
bool frameReady, frameFullRange, frameBt601;
volatile LONG initialized;

struct TrailerRequest {
	std::string url;
	bool preview;
};

void EnsureInit() {
	LONG previous = InterlockedCompareExchange(&initialized, 1, 0);
	if (previous == 0) {
		InitializeCriticalSection(&frameLock);
		InterlockedExchange(&initialized, 2);
	} else {
		while (InterlockedCompareExchange(&initialized, 0, 0) != 2)
			Sleep(0);
	}
}

int ReadMemory(void* opaque, uint8_t* buffer, int size) {
	MemoryInput* input = (MemoryInput*)opaque;
	if (input->pos >= input->size)
		return AVERROR_EOF;
	size_t count = input->size - input->pos;
	if (count > (size_t)size)
		count = (size_t)size;
	memcpy(buffer, input->data + input->pos, count);
	input->pos += count;
	return (int)count;
}

int64_t SeekMemory(void* opaque, int64_t offset, int whence) {
	MemoryInput* input = (MemoryInput*)opaque;
	whence &= ~AVSEEK_FORCE;
	if (whence == AVSEEK_SIZE)
		return (int64_t)input->size;
	int64_t position;
	if (whence == SEEK_SET)
		position = offset;
	else if (whence == SEEK_CUR)
		position = (int64_t)input->pos + offset;
	else if (whence == SEEK_END)
		position = (int64_t)input->size + offset;
	else
		return AVERROR(EINVAL);
	if (position < 0 || (uint64_t)position > input->size)
		return AVERROR(EINVAL);
	input->pos = (size_t)position;
	return position;
}

std::string ResolveRedirect(const std::string& base, const std::string& location) {
	if (location.compare(0, 8, "https://") == 0)
		return location;
	std::string host, path;
	int port;
	if (!SplitUrl(base, host, port, path))
		return "";
	if (!location.empty() && location[0] == '/')
		return std::string("https://") + host + location;
	size_t slash = base.find_last_of('/');
	if (slash == std::string::npos)
		return "";
	return base.substr(0, slash + 1) + location;
}

bool FetchTrailer(const std::string& initialUrl, std::string& body, std::string& finalUrl, std::string& error) {
	std::string url = initialUrl;
	for (int redirect = 0; redirect <= 5; redirect++) {
		if (InterlockedCompareExchange(&stopping, 0, 0)) {
			error = "trailer playback was cancelled";
			return false;
		}
		HttpResponse response;
		if (!HttpRequest("GET", url, std::vector<std::string>(), "", nullptr, response, error))
			return false;
		if (response.status >= 200 && response.status < 300) {
			body.swap(response.body);
			finalUrl = url;
			if (!body.empty())
				return true;
			error = "Steam trailer response was empty";
			return false;
		}
		if (response.status < 300 || response.status >= 400 || response.location.empty()) {
			char text[80];
			_snprintf(text, sizeof(text), "Steam trailer HTTP status %d", response.status);
			text[sizeof(text) - 1] = 0;
			error = text;
			return false;
		}
		url = ResolveRedirect(url, response.location);
		if (url.empty()) {
			error = "Steam trailer returned an invalid redirect";
			return false;
		}
	}
	error = "Steam trailer redirected too many times";
	return false;
}

std::string Attribute(const std::string& line, const char* name) {
	std::string key = std::string(name) + "=";
	size_t at = line.find(key);
	if (at == std::string::npos)
		return "";
	at += key.size();
	if (at < line.size() && line[at] == '"') {
		size_t end = line.find('"', at + 1);
		return end == std::string::npos ? "" : line.substr(at + 1, end - at - 1);
	}
	size_t end = line.find(',', at);
	return line.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

bool AppendPlaylist(const std::string& playlistUrl, const std::string& playlist, std::string& media,
	size_t& totalBytes, bool preview, std::string& error) {
	bool foundSegment = false;
	double totalDuration = 0, nextDuration = 0;
	unsigned int segmentCount = 0;
	size_t at = 0;
	while (at < playlist.size()) {
		size_t end = playlist.find('\n', at);
		if (end == std::string::npos)
			end = playlist.size();
		std::string line = playlist.substr(at, end - at);
		at = end + 1;
		while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' '))
			line.erase(line.size() - 1);
		while (!line.empty() && line[0] == ' ')
			line.erase(0, 1);
		if (line.empty())
			continue;
		if (line.compare(0, 11, "#EXT-X-KEY:") == 0 && line.find("METHOD=NONE") == std::string::npos) {
			error = "encrypted Steam HLS trailers are not supported";
			return false;
		}
		if (line.compare(0, 17, "#EXT-X-BYTERANGE:") == 0) {
			error = "Steam HLS byte-range segments are not supported";
			return false;
		}
		if (line.compare(0, 8, "#EXTINF:") == 0) {
			nextDuration = atof(line.c_str() + 8);
			continue;
		}
		std::string resource;
		if (line.compare(0, 11, "#EXT-X-MAP:") == 0)
			resource = Attribute(line, "URI");
		else if (line[0] != '#') {
			if (preview && (totalDuration >= 8.0 || segmentCount >= 6))
				break;
			resource = line;
		}
		if (resource.empty())
			continue;
		std::string url = ResolveRedirect(playlistUrl, resource);
		if (url.empty()) {
			error = "Steam HLS playlist contains an invalid segment URL";
			return false;
		}
		std::string segment, finalUrl;
		if (!FetchTrailer(url, segment, finalUrl, error))
			return false;
		if (InterlockedCompareExchange(&stopping, 0, 0))
			return false;
		if (segment.size() > MAX_HLS_BYTES - totalBytes) {
			error = "Steam HLS trailer exceeds the 24 MB playback buffer";
			return false;
		}
		totalBytes += segment.size();
		media.append(segment);
		if (line[0] != '#') {
			foundSegment = true;
			totalDuration += nextDuration;
			nextDuration = 0;
			segmentCount++;
		}
	}
	if (!foundSegment) {
		error = "Steam HLS playlist contains no media segments";
		return false;
	}
	return true;
}

bool BuildHlsTracks(const std::string& masterUrl, const std::string& master, const std::string& masterFinalUrl,
	std::string& videoData, std::string& audioData, bool preview, std::string& error) {
	std::string variantUrl, fallbackVariantUrl, audioUrl, audioGroup, fallbackAudioGroup;
	std::vector<std::pair<std::string, std::string> > audioGroups;
	unsigned long fallbackBandwidth = 0xFFFFFFFFUL, bestBandwidth = 0;
	size_t at = 0;
	while (at < master.size()) {
		size_t end = master.find('\n', at);
		if (end == std::string::npos)
			end = master.size();
		std::string line = master.substr(at, end - at);
		at = end + 1;
		while (!line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);
		if (line.compare(0, 18, "#EXT-X-STREAM-INF:") == 0) {
			std::string bandwidthText = Attribute(line, "BANDWIDTH");
			unsigned long bandwidth = strtoul(bandwidthText.c_str(), nullptr, 10);
			std::string group = Attribute(line, "AUDIO");
			size_t next = at;
			while (next < master.size() && (master[next] == '\r' || master[next] == '\n'))
				next++;
			size_t uriEnd = master.find_first_of("\r\n", next);
			std::string uri = master.substr(next, uriEnd == std::string::npos ? std::string::npos : uriEnd - next);
			if (!uri.empty()) {
				std::string candidateUrl = ResolveRedirect(masterFinalUrl, uri);
				if (candidateUrl.empty()) {
					error = "Steam HLS master contains an invalid variant URL";
					return false;
				}
				if (fallbackVariantUrl.empty() || (bandwidth && bandwidth < fallbackBandwidth)) {
					fallbackVariantUrl = candidateUrl;
					fallbackBandwidth = bandwidth ? bandwidth : fallbackBandwidth;
					fallbackAudioGroup = group;
				}

				std::string codecs = Attribute(line, "CODECS");
				bool h264 = codecs.empty() || codecs.find("avc1") != std::string::npos ||
					codecs.find("avc3") != std::string::npos;
				bool compatible = h264 && bandwidth <= 2500000UL;
				std::string resolution = Attribute(line, "RESOLUTION");
				size_t separator = resolution.find_first_of("xX");
				if (separator != std::string::npos) {
					int width = atoi(resolution.substr(0, separator).c_str());
					int height = atoi(resolution.substr(separator + 1).c_str());
					compatible = compatible && width > 0 && height > 0 && width <= 1280 && height <= 720;
				}
				if (compatible && (variantUrl.empty() || bandwidth > bestBandwidth)) {
					variantUrl = candidateUrl;
					bestBandwidth = bandwidth;
					audioGroup = group;
				}
			}
		} else if (line.compare(0, 13, "#EXT-X-MEDIA:") == 0 && Attribute(line, "TYPE") == "AUDIO") {
			std::string uri = Attribute(line, "URI");
			if (!uri.empty())
				audioGroups.push_back(std::make_pair(Attribute(line, "GROUP-ID"), uri));
		}
	}
	if (variantUrl.empty()) {
		variantUrl = fallbackVariantUrl;
		audioGroup = fallbackAudioGroup;
	}
	for (size_t i = 0; i < audioGroups.size(); i++) {
		if (!audioGroup.empty() && audioGroups[i].first == audioGroup) {
			audioUrl = ResolveRedirect(masterFinalUrl, audioGroups[i].second);
			if (audioUrl.empty()) {
				error = "Steam HLS master contains an invalid audio URL";
				return false;
			}
			break;
		}
	}
	std::string videoPlaylist = master, videoPlaylistUrl = masterFinalUrl;
	if (!variantUrl.empty() && !FetchTrailer(variantUrl, videoPlaylist, videoPlaylistUrl, error))
		return false;
	size_t totalBytes = 0;
	if (!AppendPlaylist(videoPlaylistUrl, videoPlaylist, videoData, totalBytes, preview, error))
		return false;
	if (!audioUrl.empty()) {
		std::string audioPlaylist, audioPlaylistUrl;
		if (!FetchTrailer(audioUrl, audioPlaylist, audioPlaylistUrl, error) ||
			!AppendPlaylist(audioPlaylistUrl, audioPlaylist, audioData, totalBytes, preview, error))
			return false;
	}
	(void)masterUrl;
	return true;
}

void SetState(TrailerState newState, const std::string& error = "") {
	EnterCriticalSection(&frameLock);
	state = newState;
	trailerError = error;
	LeaveCriticalSection(&frameLock);
}

bool IsStopping() {
	return InterlockedCompareExchange(&stopping, 0, 0) != 0;
}

void WaitIfPaused(IXAudio2SourceVoice* voice, bool& voiceStarted) {
	while (InterlockedCompareExchange(&paused, 0, 0) && !IsStopping()) {
		if (voice && voiceStarted) {
			voice->Stop(0);
			voiceStarted = false;
		}
		Sleep(30);
	}
	if (voice && !voiceStarted && !IsStopping()) {
		voice->Start(0);
		voiceStarted = true;
	}
}

short ToPcm(const uint8_t* data, enum AVSampleFormat format) {
	if (!data)
		return 0;
	switch (format) {
	case AV_SAMPLE_FMT_U8:
	case AV_SAMPLE_FMT_U8P:
		return (short)(((int)*data - 128) << 8);
	case AV_SAMPLE_FMT_S16:
	case AV_SAMPLE_FMT_S16P: {
		short value;
		memcpy(&value, data, sizeof(value));
		return value;
	}
	case AV_SAMPLE_FMT_S32:
	case AV_SAMPLE_FMT_S32P: {
		int value;
		memcpy(&value, data, sizeof(value));
		return (short)(value >> 16);
	}
	case AV_SAMPLE_FMT_FLT:
	case AV_SAMPLE_FMT_FLTP: {
		float value;
		memcpy(&value, data, sizeof(value));
		if (value > 1.0f) value = 1.0f;
		if (value < -1.0f) value = -1.0f;
		return (short)(value * 32767.0f);
	}
	case AV_SAMPLE_FMT_DBL:
	case AV_SAMPLE_FMT_DBLP: {
		double value;
		memcpy(&value, data, sizeof(value));
		if (value > 1.0) value = 1.0;
		if (value < -1.0) value = -1.0;
		return (short)(value * 32767.0);
	}
	default:
		return 0;
	}
}

bool SubmitAudio(IXAudio2* xaudio, IXAudio2SourceVoice*& voice, IXAudio2MasteringVoice*& master,
	const AVFrame* frame, AVCodecContext* codec, std::vector<short> slots[AUDIO_SLOTS], unsigned int& submitted,
	bool& voiceStarted) {
	if (!voice) {
		HRESULT hr = XAudio2Create(&xaudio, 0, XboxThread1);
		if (SUCCEEDED(hr))
			hr = xaudio->CreateMasteringVoice(&master);
		WAVEFORMATEX format;
		memset(&format, 0, sizeof(format));
		format.wFormatTag = WAVE_FORMAT_PCM;
		format.nChannels = 2;
		format.nSamplesPerSec = codec->sample_rate;
		format.wBitsPerSample = 16;
		format.nBlockAlign = 4;
		format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
		if (SUCCEEDED(hr))
			hr = xaudio->CreateSourceVoice(&voice, &format);
		if (FAILED(hr))
			return false;
	}

	XAUDIO2_VOICE_STATE voiceState;
	do {
		if (IsStopping())
			return false;
		WaitIfPaused(voice, voiceStarted);
		voice->GetState(&voiceState, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		if (voiceState.BuffersQueued >= AUDIO_SLOTS - 1)
			Sleep(10);
	} while (voiceState.BuffersQueued >= AUDIO_SLOTS - 1);

	int channels = codec->channels;
	if (channels < 1)
		return false;
	enum AVSampleFormat sampleFormat = (enum AVSampleFormat)frame->format;
	int bytesPerSample = av_get_bytes_per_sample(sampleFormat);
	if (bytesPerSample <= 0 || frame->nb_samples <= 0)
		return false;
	bool planar = av_sample_fmt_is_planar(sampleFormat) != 0;
	unsigned int slot = submitted % AUDIO_SLOTS;
	std::vector<short>& pcm = slots[slot];
	pcm.resize((size_t)frame->nb_samples * 2);
	for (int sample = 0; sample < frame->nb_samples; sample++) {
		for (int channel = 0; channel < 2; channel++) {
			int sourceChannel = channels == 1 ? 0 : channel;
			if (sourceChannel >= channels)
				sourceChannel = channels - 1;
			const uint8_t* source;
			if (planar)
				source = frame->extended_data[sourceChannel] + sample * bytesPerSample;
			else
				source = frame->extended_data[0] + (sample * channels + sourceChannel) * bytesPerSample;
			pcm[(size_t)sample * 2 + channel] = ToPcm(source, sampleFormat);
		}
	}
	XAUDIO2_BUFFER buffer;
	memset(&buffer, 0, sizeof(buffer));
	buffer.AudioBytes = (UINT32)(pcm.size() * sizeof(short));
	buffer.pAudioData = (const BYTE*)&pcm[0];
	if (FAILED(voice->SubmitSourceBuffer(&buffer)))
		return false;
	submitted++;
	if (!voiceStarted) {
		voice->Start(0);
		voiceStarted = true;
	}
	return true;
}

struct SeparateAudio {
	const std::string* data;
	std::string error;
	bool ok;
};

DWORD WINAPI DecodeSeparateAudio(LPVOID parameter) {
	SeparateAudio* track = (SeparateAudio*)parameter;
	MemoryInput input = { (const unsigned char*)track->data->data(), track->data->size(), 0 };
	unsigned char* ioBuffer = (unsigned char*)av_malloc(IO_BUFFER_SIZE);
	AVIOContext* io = ioBuffer ? avio_alloc_context(ioBuffer, IO_BUFFER_SIZE, 0, &input, ReadMemory, nullptr,
		SeekMemory) : nullptr;
	if (!io) {
		av_free(ioBuffer);
		track->error = "could not allocate the HLS audio buffer";
		track->ok = false;
		return 0;
	}
	AVFormatContext* format = avformat_alloc_context();
	if (!format) {
		av_freep(&io->buffer);
		av_freep(&io);
		track->error = "could not allocate the HLS audio demuxer";
		track->ok = false;
		return 0;
	}
	format->pb = io;
	format->flags |= AVFMT_FLAG_CUSTOM_IO;
	if (avformat_open_input(&format, nullptr, &ff_mov_demuxer, nullptr) < 0 ||
		avformat_find_stream_info(format, nullptr) < 0) {
		if (format) avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		track->error = "Steam HLS audio track is not a readable fMP4 stream";
		track->ok = false;
		return 0;
	}
	int audioIndex = -1;
	for (unsigned int i = 0; i < format->nb_streams; i++)
		if (format->streams[i]->codec->codec_type == AVMEDIA_TYPE_AUDIO) {
			audioIndex = (int)i;
			break;
		}
	if (audioIndex < 0) {
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		track->error = "Steam HLS playlist has no audio stream";
		track->ok = false;
		return 0;
	}
	AVCodecContext* codec = format->streams[audioIndex]->codec;
	codec->thread_count = 1;
	codec->thread_type = 0;
	AVCodec* decoder = avcodec_find_decoder(codec->codec_id);
	codec->request_channels = 2;
	if (!decoder || avcodec_open2(codec, decoder, nullptr) < 0) {
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		track->error = "could not open the HLS audio decoder";
		track->ok = false;
		return 0;
	}
	AVFrame* frame = avcodec_alloc_frame();
	if (!frame) {
		avcodec_close(codec);
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		track->error = "could not allocate an HLS audio frame";
		track->ok = false;
		return 0;
	}

	IXAudio2* xaudio = nullptr;
	IXAudio2MasteringVoice* master = nullptr;
	IXAudio2SourceVoice* voice = nullptr;
	std::vector<short> slots[AUDIO_SLOTS];
	unsigned int submitted = 0;
	bool voiceStarted = false, ok = true;
	AVPacket packet;
	av_init_packet(&packet);
	while (!IsStopping() && av_read_frame(format, &packet) >= 0) {
		if (packet.stream_index == audioIndex) {
			int gotFrame = 0;
			if (avcodec_decode_audio4(codec, frame, &gotFrame, &packet) >= 0 && gotFrame &&
				!SubmitAudio(xaudio, voice, master, frame, codec, slots, submitted, voiceStarted)) {
				if (!IsStopping()) {
					track->error = "could not play the HLS trailer audio";
					ok = false;
				}
			}
		}
		av_free_packet(&packet);
		if (!ok)
			break;
	}
	if (voice) {
		voice->Stop(0);
		voice->DestroyVoice();
	}
	if (master) master->DestroyVoice();
	if (xaudio) xaudio->Release();
	avcodec_free_frame(&frame);
	avcodec_close(codec);
	avformat_close_input(&format);
	av_freep(&io->buffer);
	av_freep(&io);
	track->ok = ok && !IsStopping();
	return 0;
}

bool StoreVideoFrame(const AVFrame* frame) {
	int width = frame->width, height = frame->height;
	if (width <= 0 || height <= 0 || width > MAX_FRAME_WIDTH || height > MAX_FRAME_HEIGHT ||
		(frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P))
		return false;
	size_t ySize = (size_t)width * height;
	size_t cSize = (size_t)(width / 2) * (height / 2);
	EnterCriticalSection(&frameLock);
	frameBytes.resize(ySize + cSize * 2);
	unsigned char* dst[3] = { &frameBytes[0], &frameBytes[ySize], &frameBytes[ySize + cSize] };
	int widths[3] = { width, width / 2, width / 2 };
	int heights[3] = { height, height / 2, height / 2 };
	for (int plane = 0; plane < 3; plane++) {
		for (int y = 0; y < heights[plane]; y++)
			memcpy(dst[plane] + y * widths[plane], frame->data[plane] + y * frame->linesize[plane], widths[plane]);
	}
	frameWidth = width;
	frameHeight = height;
	frameNumber++;
	frameFullRange = frame->format == AV_PIX_FMT_YUVJ420P;
	frameBt601 = height <= 576;
	frameReady = true;
	LeaveCriticalSection(&frameLock);
	return true;
}

bool DecodeTrailer(const std::string& body, const std::string& separateAudioBody, bool preview, std::string& error) {
	Log("Trailer: opening demuxer (preview=%d, video-bytes=%u, audio-bytes=%u)",
		preview ? 1 : 0, (unsigned int)body.size(), (unsigned int)separateAudioBody.size());
	LogFlush();
	MemoryInput input = { (const unsigned char*)body.data(), body.size(), 0 };
	unsigned char* ioBuffer = (unsigned char*)av_malloc(IO_BUFFER_SIZE);
	AVIOContext* io = ioBuffer ? avio_alloc_context(ioBuffer, IO_BUFFER_SIZE, 0, &input, ReadMemory, nullptr,
		SeekMemory) : nullptr;
	if (!io) {
		av_free(ioBuffer);
		error = "could not allocate the trailer input buffer";
		return false;
	}
	AVFormatContext* format = avformat_alloc_context();
	if (!format) {
		av_freep(&io->buffer);
		av_freep(&io);
		error = "could not allocate the trailer demuxer";
		return false;
	}
	format->pb = io;
	format->flags |= AVFMT_FLAG_CUSTOM_IO;
	if (avformat_open_input(&format, nullptr, &ff_mov_demuxer, nullptr) < 0 ||
		avformat_find_stream_info(format, nullptr) < 0) {
		if (format)
			avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		error = "Steam trailer is not a readable MP4";
		return false;
	}
	Log("Trailer: demuxer opened (%u streams)", format->nb_streams);
	LogFlush();

	int videoIndex = -1, audioIndex = -1;
	for (unsigned int i = 0; i < format->nb_streams; i++) {
		if (videoIndex < 0 && format->streams[i]->codec->codec_type == AVMEDIA_TYPE_VIDEO)
			videoIndex = (int)i;
		if (!preview && audioIndex < 0 && format->streams[i]->codec->codec_type == AVMEDIA_TYPE_AUDIO)
			audioIndex = (int)i;
	}
	if (videoIndex < 0) {
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		error = "Steam trailer has no video stream";
		return false;
	}
	Log("Trailer: video stream selected (%dx%d, codec=%d)", format->streams[videoIndex]->codec->width,
		format->streams[videoIndex]->codec->height, format->streams[videoIndex]->codec->codec_id);
	LogFlush();
	if (preview || !separateAudioBody.empty())
		audioIndex = -1;
	AVCodecContext* video = format->streams[videoIndex]->codec;
	video->thread_count = 1;
	video->thread_type = 0;
	Log("Trailer: opening video decoder single-threaded");
	LogFlush();
	AVCodec* videoCodec = avcodec_find_decoder(video->codec_id);
	if (!videoCodec || avcodec_open2(video, videoCodec, nullptr) < 0) {
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		error = "could not open the trailer video decoder";
		return false;
	}
	Log("Trailer: video decoder opened");
	LogFlush();
	AVCodecContext* audio = audioIndex >= 0 ? format->streams[audioIndex]->codec : nullptr;
	if (audio) {
		audio->thread_count = 1;
		audio->thread_type = 0;
		audio->request_channels = 2;
		AVCodec* audioCodec = avcodec_find_decoder(audio->codec_id);
		if (!audioCodec || avcodec_open2(audio, audioCodec, nullptr) < 0)
			audio = nullptr;
	}
	AVFrame* videoFrame = avcodec_alloc_frame();
	AVFrame* audioFrame = avcodec_alloc_frame();
	if (!videoFrame || !audioFrame) {
		if (videoFrame) avcodec_free_frame(&videoFrame);
		if (audioFrame) avcodec_free_frame(&audioFrame);
		if (audio) avcodec_close(audio);
		avcodec_close(video);
		avformat_close_input(&format);
		av_freep(&io->buffer);
		av_freep(&io);
		error = "could not allocate a trailer frame";
		return false;
	}
	Log("Trailer: decoder frames allocated");
	LogFlush();

	IXAudio2* xaudio = nullptr;
	IXAudio2MasteringVoice* master = nullptr;
	IXAudio2SourceVoice* voice = nullptr;
	std::vector<short> audioSlots[AUDIO_SLOTS];
	unsigned int submitted = 0;
	bool voiceStarted = false, haveVideoTime = false, notifiedPlaying = false;
	int64_t firstVideoMs = 0;
	DWORD wallStart = 0;
	AVRational milliseconds;
	milliseconds.num = 1;
	milliseconds.den = 1000;
	AVPacket packet;
	av_init_packet(&packet);
	bool ok = true;
	bool loggedFirstFrame = false;
	bool loggedFirstPacket = false;
	SeparateAudio separateAudio;
	separateAudio.data = &separateAudioBody;
	separateAudio.ok = true;
	HANDLE separateAudioThread = nullptr;
	if (!preview && !separateAudioBody.empty()) {
		separateAudioThread = CreateThread(nullptr, 256 * 1024, DecodeSeparateAudio, &separateAudio,
			CREATE_SUSPENDED, nullptr);
		if (!separateAudioThread) {
			avcodec_free_frame(&videoFrame);
			avcodec_free_frame(&audioFrame);
			avcodec_close(video);
			avformat_close_input(&format);
			av_freep(&io->buffer);
			av_freep(&io);
			error = "could not create the HLS audio decoder thread";
			return false;
		}
		XSetThreadProcessor(separateAudioThread, 2);
		ResumeThread(separateAudioThread);
	}
	Log("Trailer: entering decode loop");
	LogFlush();
	while (!IsStopping() && av_read_frame(format, &packet) >= 0) {
		WaitIfPaused(voice, voiceStarted);
		if (packet.stream_index == videoIndex) {
			if (!loggedFirstPacket) {
				Log("Trailer: first video packet (%d bytes)", packet.size);
				LogFlush();
			}
			int gotFrame = 0;
			avcodec_decode_video2(video, videoFrame, &gotFrame, &packet);
			if (!loggedFirstPacket) {
				Log("Trailer: first video packet decoded (frame=%d)", gotFrame);
				LogFlush();
				loggedFirstPacket = true;
			}
			if (gotFrame) {
				if (!loggedFirstFrame) {
					Log("Trailer: first frame decoded (%dx%d, format=%d)", videoFrame->width,
						videoFrame->height, videoFrame->format);
					LogFlush();
					loggedFirstFrame = true;
				}
				int64_t pts = videoFrame->pkt_pts;
				if (pts != AV_NOPTS_VALUE) {
					int64_t videoMs = av_rescale_q(pts, format->streams[videoIndex]->time_base,
						milliseconds);
					if (!haveVideoTime) {
						firstVideoMs = videoMs;
						wallStart = Ms();
						haveVideoTime = true;
					}
					if (preview && videoMs - firstVideoMs >= 8000) {
						av_free_packet(&packet);
						break;
					}
					DWORD target = wallStart + (DWORD)(videoMs - firstVideoMs);
					while (!IsStopping() && (LONG)(target - Ms()) > 0) {
						WaitIfPaused(voice, voiceStarted);
						if (!IsStopping())
							Sleep(5);
					}
				}
				if (!StoreVideoFrame(videoFrame)) {
					error = "the trailer uses an unsupported video format or resolution";
					ok = false;
					av_free_packet(&packet);
					break;
				}
				if (!notifiedPlaying) {
					SetState(TRAILER_PLAYING);
					notifiedPlaying = true;
				}
			}
		} else if (packet.stream_index == audioIndex && audio) {
			int gotFrame = 0;
			if (avcodec_decode_audio4(audio, audioFrame, &gotFrame, &packet) >= 0 && gotFrame &&
				!SubmitAudio(xaudio, voice, master, audioFrame, audio, audioSlots, submitted, voiceStarted)) {
				if (!IsStopping()) {
					error = "could not start trailer audio playback";
					ok = false;
				}
			}
		}
		av_free_packet(&packet);
	}
	if (separateAudioThread) {
		WaitForSingleObject(separateAudioThread, INFINITE);
		CloseHandle(separateAudioThread);
		if (!separateAudio.ok && !IsStopping()) {
			error = separateAudio.error;
			ok = false;
		}
	}
	if (voice) {
		voice->Stop(0);
		voice->DestroyVoice();
	}
	if (master)
		master->DestroyVoice();
	if (xaudio)
		xaudio->Release();
	avcodec_free_frame(&videoFrame);
	avcodec_free_frame(&audioFrame);
	if (audio)
		avcodec_close(audio);
	avcodec_close(video);
	avformat_close_input(&format);
	av_freep(&io->buffer);
	av_freep(&io);
	return ok && !IsStopping();
}

DWORD WINAPI TrailerThread(LPVOID parameter) {
	TrailerRequest* request = (TrailerRequest*)parameter;
	std::string url = request->url;
	bool preview = request->preview;
	delete request;
	Log("Trailer: worker started (preview=%d)", preview ? 1 : 0);
	LogFlush();
	VideoFfmpegInit();
	Log("Trailer: FFmpeg initialized");
	LogFlush();
	static bool aacRegistered = false;
	if (!aacRegistered) {
		avcodec_register(&ff_aac_decoder);
		aacRegistered = true;
	}
	std::string body, finalUrl, error, videoData, audioData;
	bool ok = FetchTrailer(url, body, finalUrl, error);
	Log("Trailer: initial fetch %s (%u bytes)", ok ? "completed" : "failed",
		(unsigned int)body.size());
	if (!ok)
		Log("Trailer: fetch error: %s", error.c_str());
	LogFlush();
	if (ok && !IsStopping()) {
		if (body.find("#EXTM3U") != std::string::npos) {
			Log("Trailer: HLS manifest received");
			LogFlush();
			ok = BuildHlsTracks(finalUrl, body, finalUrl, videoData, audioData, preview, error);
			Log("Trailer: HLS track build %s (video=%u bytes, audio=%u bytes)",
				ok ? "completed" : "failed", (unsigned int)videoData.size(), (unsigned int)audioData.size());
			if (!ok)
				Log("Trailer: HLS error: %s", error.c_str());
			LogFlush();
			if (ok)
				ok = DecodeTrailer(videoData, audioData, preview, error);
		} else {
			Log("Trailer: MP4 body received");
			LogFlush();
			ok = DecodeTrailer(body, "", preview, error);
		}
	}
	Log("Trailer: worker finished (%s)%s%s", ok ? "ok" : "failed",
		error.empty() ? "" : ": ", error.empty() ? "" : error.c_str());
	LogFlush();
	if (!IsStopping())
		SetState(ok ? TRAILER_FINISHED : TRAILER_FAILED, error);
	return 0;
}

}  // namespace

bool TrailerStart(const std::string& url, bool preview) {
	if (url.empty())
		return false;
	TrailerStop();
	Log("Trailer: starting %s", preview ? "preview" : "manual playback");
	LogFlush();
	EnsureInit();
	InterlockedExchange(&stopping, 0);
	InterlockedExchange(&paused, 0);
	EnterCriticalSection(&frameLock);
	frameBytes.clear();
	frameWidth = frameHeight = 0;
	frameNumber = 0;
	frameReady = false;
	state = TRAILER_LOADING;
	trailerError.clear();
	LeaveCriticalSection(&frameLock);
	TrailerRequest* request = new TrailerRequest;
	request->url = url;
	request->preview = preview;
	trailerThread = CreateThread(nullptr, 256 * 1024, TrailerThread, request, CREATE_SUSPENDED, nullptr);
	if (!trailerThread) {
		delete request;
		SetState(TRAILER_FAILED, "could not create trailer playback thread");
		return false;
	}
	XSetThreadProcessor(trailerThread, 3);
	ResumeThread(trailerThread);
	Log("Trailer: worker thread started");
	LogFlush();
	return true;
}

void TrailerStop() {
	if (!trailerThread)
		return;
	EnsureInit();
	InterlockedExchange(&stopping, 1);
	if (WaitForSingleObject(trailerThread, INFINITE) == WAIT_OBJECT_0)
		CloseHandle(trailerThread);
	trailerThread = nullptr;
	InterlockedExchange(&stopping, 0);
	InterlockedExchange(&paused, 0);
	EnterCriticalSection(&frameLock);
	frameBytes.clear();
	frameReady = false;
	state = TRAILER_IDLE;
	trailerError.clear();
	LeaveCriticalSection(&frameLock);
}

void TrailerTogglePause() {
	EnsureInit();
	std::string error;
	TrailerState current = TrailerGetState(error);
	if (current == TRAILER_PLAYING)
		InterlockedExchange(&paused, 1);
	else if (current == TRAILER_PAUSED)
		InterlockedExchange(&paused, 0);
}

TrailerState TrailerGetState(std::string& error) {
	EnsureInit();
	EnterCriticalSection(&frameLock);
	TrailerState current = state;
	error = trailerError;
	if (current == TRAILER_PLAYING && InterlockedCompareExchange(&paused, 0, 0))
		current = TRAILER_PAUSED;
	LeaveCriticalSection(&frameLock);
	return current;
}

bool TrailerLockFrame(TrailerFrame& frame) {
	EnsureInit();
	EnterCriticalSection(&frameLock);
	if (!frameReady) {
		LeaveCriticalSection(&frameLock);
		return false;
	}
	size_t ySize = (size_t)frameWidth * frameHeight;
	size_t cSize = (size_t)(frameWidth / 2) * (frameHeight / 2);
	frame.width = frameWidth;
	frame.height = frameHeight;
	frame.planes[0] = &frameBytes[0];
	frame.planes[1] = &frameBytes[ySize];
	frame.planes[2] = &frameBytes[ySize + cSize];
	frame.pitches[0] = frameWidth;
	frame.pitches[1] = frame.pitches[2] = frameWidth / 2;
	frame.number = frameNumber;
	frame.fullRange = frameFullRange;
	frame.bt601 = frameBt601;
	return true;
}

void TrailerUnlockFrame() {
	LeaveCriticalSection(&frameLock);
}
