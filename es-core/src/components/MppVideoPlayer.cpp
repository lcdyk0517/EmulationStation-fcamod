#ifdef HAVE_MPP

#include "components/MppVideoPlayer.h"
#include "components/VideoVlcComponent.h"
#include "Log.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <vector>
#include <unistd.h>
#include <dlfcn.h>
#include <SDL.h>
#include <SDL_mixer.h>

extern "C" {
#include <libavutil/macros.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavutil/channel_layout.h>
#include <libswscale/swscale.h>
#include <rockchip-rga/RgaApi.h>
#include <libswresample/swresample.h>
}

#define MODULE_TAG "es_video"	// tags MPP buffer allocations
#include <rockchip/rk_mpi.h>


// ffmpeg and MPP are loaded with dlopen on the first video instead of being
// linked: linking pulled ~90 extra shared libraries (all of libavcodec's codec
// dependencies) into every ES start, and ES must still run where they are missing.
#define MPP_VIDEO_SYMBOLS(X) \
	X(AVFORMAT, avformat_open_input) \
	X(AVFORMAT, avformat_find_stream_info) \
	X(AVFORMAT, av_find_best_stream) \
	X(AVFORMAT, av_seek_frame) \
	X(AVFORMAT, av_read_frame) \
	X(AVFORMAT, avformat_close_input) \
	X(AVCODEC, av_bsf_get_by_name) \
	X(AVCODEC, av_bsf_alloc) \
	X(AVCODEC, av_bsf_init) \
	X(AVCODEC, av_bsf_send_packet) \
	X(AVCODEC, av_bsf_receive_packet) \
	X(AVCODEC, av_bsf_flush) \
	X(AVCODEC, av_bsf_free) \
	X(AVCODEC, avcodec_parameters_copy) \
	X(AVCODEC, avcodec_find_decoder) \
	X(AVCODEC, avcodec_alloc_context3) \
	X(AVCODEC, avcodec_parameters_to_context) \
	X(AVCODEC, avcodec_open2) \
	X(AVCODEC, avcodec_send_packet) \
	X(AVCODEC, avcodec_receive_frame) \
	X(AVCODEC, avcodec_flush_buffers) \
	X(AVCODEC, avcodec_free_context) \
	X(AVCODEC, av_packet_alloc) \
	X(AVCODEC, av_packet_unref) \
	X(AVCODEC, av_packet_free) \
	X(AVCODEC, av_packet_move_ref) \
	X(AVUTIL, av_frame_alloc) \
	X(AVUTIL, av_frame_unref) \
	X(AVUTIL, av_frame_free) \
	X(AVUTIL, av_rescale_q) \
	X(SWSCALE, sws_getCachedContext) \
	X(SWSCALE, sws_scale) \
	X(SWSCALE, sws_freeContext) \
	X(SWRESAMPLE, swr_alloc_set_opts2) \
	X(SWRESAMPLE, swr_init) \
	X(SWRESAMPLE, swr_get_out_samples) \
	X(SWRESAMPLE, swr_convert) \
	X(SWRESAMPLE, swr_free) \
	X(MPP, mpp_create) \
	X(MPP, mpp_init) \
	X(MPP, mpp_destroy) \
	X(MPP, mpp_packet_init) \
	X(MPP, mpp_packet_set_pts) \
	X(MPP, mpp_packet_set_eos) \
	X(MPP, mpp_packet_deinit) \
	X(MPP, mpp_frame_get_info_change) \
	X(MPP, mpp_frame_get_buf_size) \
	X(MPP, mpp_frame_get_errinfo) \
	X(MPP, mpp_frame_get_discard) \
	X(MPP, mpp_frame_get_buffer) \
	X(MPP, mpp_frame_get_eos) \
	X(MPP, mpp_frame_deinit) \
	X(MPP, mpp_frame_get_pts) \
	X(MPP, mpp_frame_get_width) \
	X(MPP, mpp_frame_get_height) \
	X(MPP, mpp_frame_get_hor_stride) \
	X(MPP, mpp_frame_get_ver_stride) \
	X(MPP, mpp_buffer_group_get) \
	X(MPP, mpp_buffer_group_put) \
	X(MPP, mpp_buffer_group_limit_config) \
	X(MPP, mpp_buffer_get_ptr_with_caller) \
	X(MPP, mpp_buffer_get_fd_with_caller) \
	X(MPP, mpp_buffer_sync_begin_f) \
	X(MPP, mpp_buffer_sync_end_f)

enum VideoLib { AVFORMAT, AVCODEC, AVUTIL, SWSCALE, SWRESAMPLE, MPP, VIDEO_LIB_COUNT };

static const char* const sLibNames[VIDEO_LIB_COUNT] = {
	"libavformat.so." AV_STRINGIFY(LIBAVFORMAT_VERSION_MAJOR),
	"libavcodec.so." AV_STRINGIFY(LIBAVCODEC_VERSION_MAJOR),
	"libavutil.so." AV_STRINGIFY(LIBAVUTIL_VERSION_MAJOR),
	"libswscale.so." AV_STRINGIFY(LIBSWSCALE_VERSION_MAJOR),
	"libswresample.so." AV_STRINGIFY(LIBSWRESAMPLE_VERSION_MAJOR),
	"librockchip_mpp.so.1",
};

static struct
{
#define X(lib, name) decltype(&::name) name;
	MPP_VIDEO_SYMBOLS(X)
#undef X
} sLib;

#define LIB(name) sLib.name

// RGA is optional: the 2D engine converts NV12 straight from the decoder's
// buffer, so the CPU never reads the frame. Without it, swscale does the work.
typedef int (*RgaInitFn)();
typedef int (*RgaBlitFn)(rga_info_t* src, rga_info_t* dst, rga_info_t* src1);
static RgaBlitFn sRgaBlit = nullptr;

static bool loadRga()
{
	static int state = -1;
	if (state >= 0)
		return state == 1;

	state = 0;
	void* handle = dlopen("librga.so.2", RTLD_NOW | RTLD_LOCAL);
	if (!handle)
		return false;

	RgaInitFn init = (RgaInitFn)dlsym(handle, "c_RkRgaInit");
	sRgaBlit = (RgaBlitFn)dlsym(handle, "c_RkRgaBlit");
	if (!init || !sRgaBlit || init() != 0)
		return false;

	LOG(LogInfo) << "MppVideoPlayer: RGA colour conversion available";
	state = 1;
	return true;
}

// Loads everything once; false (and VLC playback) if anything is missing.
static bool loadVideoLibs()
{
	static int state = -1; // -1 not tried, 0 failed, 1 loaded
	if (state >= 0)
		return state == 1;

	state = 0;
	void* handles[VIDEO_LIB_COUNT];
	for (int i = 0; i < VIDEO_LIB_COUNT; i++)
	{
		handles[i] = dlopen(sLibNames[i], RTLD_NOW | RTLD_LOCAL);
		if (!handles[i] && i == MPP)
			handles[i] = dlopen("librockchip_mpp.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!handles[i])
		{
			LOG(LogInfo) << "MppVideoPlayer: " << sLibNames[i] << " not available, using VLC";
			return false;
		}
	}

#define X(lib, name) \
	sLib.name = (decltype(sLib.name))dlsym(handles[lib], #name); \
	if (!sLib.name) { LOG(LogWarning) << "MppVideoPlayer: missing symbol " #name ", using VLC"; return false; }
	MPP_VIDEO_SYMBOLS(X)
#undef X

	state = 1;
	return true;
}

#define MPP_DEVICE		"/dev/mpp_service"
#define FRAME_BUFFERS	20		// H.264 DPB (16) + frames in flight
#define LATE_DROP_MS	100		// frames later than this are skipped instead of shown
// Sound starts and stops with a 10 ms fade: cut in or off mid-wave it clicks.
#define AUDIO_FADE_FRAMES	441
#define AUDIO_TAIL_FRAMES	66150	// queued sound kept for the fade-out (1.5 s, more than AUDIO_LEAD_MS)
// The device is closed only after the fade-out has played: about 230 ms of
// sound sits in the device's own buffer beyond the queue (measured on the
// R36 Ultra), and closing drops it, cut off mid-wave (a click).
#define AUDIO_CLOSE_MS		400
// A reader thread reads the file and decodes the sound until this much is
// queued; video packets wait for the video thread in order, at most
// MAX_PENDING_VIDEO of them. The video thread waits for each frame's time and
// can block on the VPU or the display: with one thread for both the sound
// queue ran dry then, and the device played 1024 samples of silence (a click).
#define AUDIO_LEAD_MS		500
#define MAX_PENDING_VIDEO	240

static long long nowMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool MppVideoPlayer::isAvailable()
{
	return access(MPP_DEVICE, R_OK | W_OK) == 0 && loadVideoLibs();
}

MppVideoPlayer* MppVideoPlayer::open(const std::string& path)
{
	if (!isAvailable())
		return nullptr;

	MppVideoPlayer* player = new MppVideoPlayer();
	if (!player->openFile(path) || !player->initDecoder())
	{
		delete player;
		return nullptr;
	}

	return player;
}

MppVideoPlayer::MppVideoPlayer() :
	mFormat(nullptr), mBsf(nullptr), mAudioCodec(nullptr), mPacket(nullptr), mAudioFrame(nullptr),
	mSws(nullptr), mSwr(nullptr), mVideoStream(-1), mAudioStream(-1), mWidth(0), mHeight(0),
	mMpp(nullptr), mMpi(nullptr), mFrameGroup(nullptr), mFrameEos(false),
	mAudioDevice(0), mFadeIn(0), mAudioRate(44100), mWithAudio(false), mUseRga(true), mContext(nullptr), mOutWidth(0), mOutHeight(0), mStartTime(0),
	mClockStart(-1), mFirstPts(0), mStop(false), mEnded(false), mRestart(false)
{
}

MppVideoPlayer::~MppVideoPlayer()
{
	{
		std::unique_lock<std::mutex> lock(mLock);
		mStop = true;
	}
	mWake.notify_all();

	if (mThread.joinable())
		mThread.join();

	if (mMix)
		closeMix();
	else if (mAudioDevice)
		closeAudio();

	if (mMpp)
		LIB(mpp_destroy)((MppCtx)mMpp);

	if (mFrameGroup)
		LIB(mpp_buffer_group_put)((MppBufferGroup)mFrameGroup);

	LIB(sws_freeContext)(mSws);
	LIB(swr_free)(&mSwr);
	LIB(av_frame_free)(&mAudioFrame);
	LIB(av_packet_free)(&mPacket);
	LIB(avcodec_free_context)(&mAudioCodec);
	LIB(av_bsf_free)(&mBsf);
	LIB(avformat_close_input)(&mFormat);
}

bool MppVideoPlayer::openFile(const std::string& path)
{
	if (LIB(avformat_open_input)(&mFormat, path.c_str(), nullptr, nullptr) < 0)
		return false;

	if (LIB(avformat_find_stream_info)(mFormat, nullptr) < 0)
		return false;

	mVideoStream = LIB(av_find_best_stream)(mFormat, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
	if (mVideoStream < 0)
		return false;

	AVCodecParameters* par = mFormat->streams[mVideoStream]->codecpar;
	if (par->codec_id != AV_CODEC_ID_H264 || par->width <= 0 || par->height <= 0)
		return false;

	mWidth = par->width;
	mHeight = par->height;
	mAudioStream = LIB(av_find_best_stream)(mFormat, AVMEDIA_TYPE_AUDIO, -1, mVideoStream, nullptr, 0);

	// MPP wants Annex-B start codes; MP4 stores length-prefixed NAL units
	const AVBitStreamFilter* filter = LIB(av_bsf_get_by_name)("h264_mp4toannexb");
	if (!filter || LIB(av_bsf_alloc)(filter, &mBsf) < 0)
		return false;

	LIB(avcodec_parameters_copy)(mBsf->par_in, par);
	mBsf->time_base_in = mFormat->streams[mVideoStream]->time_base;
	if (LIB(av_bsf_init)(mBsf) < 0)
		return false;

	mPacket = LIB(av_packet_alloc)();
	return mPacket != nullptr;
}

bool MppVideoPlayer::initDecoder()
{
	MppCtx ctx = nullptr;
	MppApi* mpi = nullptr;

	if (LIB(mpp_create)(&ctx, &mpi) != MPP_OK)
		return false;

	mMpp = ctx;
	mMpi = mpi;

	// packets are whole access units from the demuxer, no parsing needed
	RK_U32 split = 0;
	mpi->control(ctx, MPP_DEC_SET_PARSER_SPLIT_MODE, &split);

	if (LIB(mpp_init)(ctx, MPP_CTX_DEC, MPP_VIDEO_CodingAVC) != MPP_OK)
	{
		LOG(LogWarning) << "MppVideoPlayer: mpp_init failed, falling back to VLC";
		return false;
	}

	return true;
}

// Video sound goes into ES's own SDL_mixer output instead of a second SDL
// audio device: with its own device (a second ALSA dmix client) the sound had
// a faint chirring on the speaker although the samples it wrote were exact;
// VLC, which ES used before, has no second SDL device either. SDL_mixer calls
// the post-mix hook in its audio thread; each player feeds a stream.
struct MixStream
{
	std::mutex				lock;
	std::deque<int16_t>		samples;		// interleaved stereo S16
	bool					paused = true;	// until the first frame is shown
	bool					closing = false;// removed once its fade-out has played
};

static std::mutex sMixLock;
static std::vector< std::shared_ptr<MixStream> > sMixStreams;

static void mixVideoSound(void* /*udata*/, Uint8* stream, int len)
{
	int16_t* out = (int16_t*)stream;
	const size_t n = (size_t)len / 2;

	std::lock_guard<std::mutex> guard(sMixLock);
	for (auto it = sMixStreams.begin(); it != sMixStreams.end(); )
	{
		MixStream& s = **it;
		bool finished;
		{
			std::lock_guard<std::mutex> lock(s.lock);
			if (!s.paused)
			{
				const size_t m = std::min(n, s.samples.size());
				for (size_t i = 0; i < m; i++)
				{
					const int v = out[i] + s.samples[i];
					out[i] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
				}
				s.samples.erase(s.samples.begin(), s.samples.begin() + m);
			}
			finished = s.closing && (s.paused || s.samples.empty());
		}
		it = finished ? sMixStreams.erase(it) : it + 1;
	}
}

void MppVideoPlayer::closeMix()
{
	{
		std::lock_guard<std::mutex> lock(mMix->lock);
		// what is still queued fades out over its first 10 ms; the rest is dropped
		const size_t n = std::min<size_t>(mMix->samples.size() / 2, AUDIO_FADE_FRAMES);
		mMix->samples.resize(n * 2);
		for (size_t i = 0; i < n; i++)
		{
			const int g = (int)(n - i);
			mMix->samples[2 * i] = (int16_t)(mMix->samples[2 * i] * g / (int)n);
			mMix->samples[2 * i + 1] = (int16_t)(mMix->samples[2 * i + 1] * g / (int)n);
		}
		mMix->closing = true;
	}
	mMix.reset();
}

bool MppVideoPlayer::initAudio()
{
	AVCodecParameters* par = mFormat->streams[mAudioStream]->codecpar;
	const AVCodec* codec = LIB(avcodec_find_decoder)(par->codec_id);
	if (!codec)
		return false;

	mAudioCodec = LIB(avcodec_alloc_context3)(codec);
	if (!mAudioCodec || LIB(avcodec_parameters_to_context)(mAudioCodec, par) < 0 || LIB(avcodec_open2)(mAudioCodec, codec, nullptr) < 0)
		return false;

	int mixFreq = 0, mixChannels = 0;
	Uint16 mixFormat = 0;
	if (Mix_QuerySpec(&mixFreq, &mixFormat, &mixChannels) && mixFormat == AUDIO_S16SYS && mixChannels == 2)
	{
		mMix = std::make_shared<MixStream>();
		{
			std::lock_guard<std::mutex> guard(sMixLock);
			sMixStreams.push_back(mMix);
		}
		Mix_SetPostMix(mixVideoSound, nullptr);
		mAudioRate = mixFreq;
	}
	else
	{
		// ES's mixer is not open (sounds off): a device of our own
		SDL_AudioSpec want, have;
		SDL_zero(want);
		want.freq = mAudioCodec->sample_rate > 0 ? mAudioCodec->sample_rate : 44100;
		want.format = AUDIO_S16SYS;
		want.channels = 2;
		want.samples = 1024;

		mAudioDevice = SDL_OpenAudioDevice(nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
		if (!mAudioDevice)
		{
			LOG(LogWarning) << "MppVideoPlayer: no audio device: " << SDL_GetError();
			return false;
		}
		mAudioRate = have.freq;
	}

	AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
	if (LIB(swr_alloc_set_opts2)(&mSwr, &stereo, AV_SAMPLE_FMT_S16, mAudioRate,
		&mAudioCodec->ch_layout, mAudioCodec->sample_fmt, mAudioCodec->sample_rate, 0, nullptr) < 0 || LIB(swr_init)(mSwr) < 0)
		return false;

	mAudioFrame = LIB(av_frame_alloc)();
	return mAudioFrame != nullptr;
}

void MppVideoPlayer::start(VideoContext* ctx, int outWidth, int outHeight, bool withAudio, double startTime)
{
	mContext = ctx;
	mOutWidth = outWidth;
	mOutHeight = outHeight;
	mStartTime = startTime;
	mWithAudio = withAudio && hasAudio() && initAudio();

	mThread = std::thread(&MppVideoPlayer::threadProc, this);
}

void MppVideoPlayer::restart()
{
	{
		std::unique_lock<std::mutex> lock(mLock);
		mRestart = true;
	}
	mWake.notify_all();
}

void MppVideoPlayer::threadProc()
{
	while (!mStop)
	{
		playOnce();

		std::unique_lock<std::mutex> lock(mLock);
		if (mStop)
			break;

		mEnded = true;
		mWake.wait(lock, [this] { return mStop || mRestart; });
		if (mStop)
			break;

		mRestart = false;
		mEnded = false;
		mStartTime = 0;
		lock.unlock();

		rewind();
	}
}

bool MppVideoPlayer::playOnce()
{
	if (mStartTime > 0)
		LIB(av_seek_frame)(mFormat, -1, (int64_t)(mStartTime * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);

	std::deque<AVPacket*> queue; // video packets for this thread
	std::mutex queueLock;
	std::condition_variable queueCond;
	bool eof = false;

	auto audioLeadMs = [this]() -> long long {
		if (mWithAudio && mMix)
		{
			std::lock_guard<std::mutex> lock(mMix->lock);
			return (long long)(mMix->samples.size() / 2) * 1000 / mAudioRate;
		}
		if (!mWithAudio || !mAudioDevice)
			return 0;
		return (long long)SDL_GetQueuedAudioSize(mAudioDevice) * 1000 / ((long long)mAudioRate * 4);
	};

	// reader: decodes the sound ahead and queues the video packets; the sound
	// queue only shrinks with time, so the conditions are checked every 10 ms
	std::thread reader([&]() {
		while (!mStop)
		{
			{
				std::unique_lock<std::mutex> lock(queueLock);
				auto wanted = [&]() {
					return queue.size() < MAX_PENDING_VIDEO &&
						((mWithAudio && audioLeadMs() < AUDIO_LEAD_MS) || queue.size() < 8);
				};
				queueCond.wait_for(lock, std::chrono::milliseconds(10), [&] { return mStop.load() || wanted(); });
				if (mStop)
					break;
				if (!wanted())
					continue;
			}

			if (LIB(av_read_frame)(mFormat, mPacket) < 0)
				break;

			if (mPacket->stream_index == mVideoStream)
			{
				AVPacket* p = LIB(av_packet_alloc)();
				LIB(av_packet_move_ref)(p, mPacket);
				std::unique_lock<std::mutex> lock(queueLock);
				queue.push_back(p);
				queueCond.notify_all();
			}
			else if (mWithAudio && mPacket->stream_index == mAudioStream)
				decodeAudio(mPacket);

			LIB(av_packet_unref)(mPacket);
		}

		std::unique_lock<std::mutex> lock(queueLock);
		eof = true;
		queueCond.notify_all();
	});

	AVPacket* out = LIB(av_packet_alloc)();

	while (!mStop)
	{
		AVPacket* p = nullptr;
		{
			std::unique_lock<std::mutex> lock(queueLock);
			queueCond.wait_for(lock, std::chrono::milliseconds(10), [&] { return mStop.load() || !queue.empty() || eof; });
			if (queue.empty())
			{
				if (eof)
					break;
				continue;
			}
			p = queue.front();
			queue.pop_front();
			queueCond.notify_all();
		}

		if (LIB(av_bsf_send_packet)(mBsf, p) == 0)
		{
			while (!mStop && LIB(av_bsf_receive_packet)(mBsf, out) == 0)
			{
				sendVideoPacket(out, false);
				LIB(av_packet_unref)(out);
			}
		}
		LIB(av_packet_free)(&p);
	}

	reader.join();
	for (AVPacket* p : queue)
		LIB(av_packet_free)(&p);
	LIB(av_packet_free)(&out);

	if (mStop)
		return false;

	// flush: everything still queued in the decoder is shown before the end
	sendVideoPacket(nullptr, true);
	drainFrames(true);
	return true;
}

bool MppVideoPlayer::sendVideoPacket(AVPacket* pkt, bool eos)
{
	MppCtx ctx = (MppCtx)mMpp;
	MppApi* mpi = (MppApi*)mMpi;

	MppPacket packet = nullptr;
	if (pkt)
	{
		LIB(mpp_packet_init)(&packet, pkt->data, pkt->size);
		AVRational tb = mFormat->streams[mVideoStream]->time_base;
		int64_t pts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
		LIB(mpp_packet_set_pts)(packet, pts != AV_NOPTS_VALUE ? LIB(av_rescale_q)(pts, tb, AVRational{ 1, 1000000 }) : 0);
	}
	else
		LIB(mpp_packet_init)(&packet, nullptr, 0);

	if (eos)
		LIB(mpp_packet_set_eos)(packet);

	// plain memory packets are copied by MPP, so this buffer can be freed afterwards
	bool sent = false;
	while (!mStop)
	{
		if (mpi->decode_put_packet(ctx, packet) == MPP_OK)
		{
			sent = true;
			break;
		}

		// input queue full: take frames out, then retry
		drainFrames(false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}

	LIB(mpp_packet_deinit)(&packet);
	drainFrames(false);
	return sent;
}

bool MppVideoPlayer::drainFrames(bool waitForEos)
{
	MppCtx ctx = (MppCtx)mMpp;
	MppApi* mpi = (MppApi*)mMpi;
	long long deadline = nowMs() + 2000;

	while (!mStop)
	{
		MppFrame frame = nullptr;
		MPP_RET ret = mpi->decode_get_frame(ctx, &frame);

		if (ret != MPP_OK || !frame)
		{
			if (waitForEos && !mFrameEos && nowMs() < deadline)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}
			return mFrameEos;
		}

		if (LIB(mpp_frame_get_info_change)(frame))
		{
			// first frame (or a resolution change): give the decoder its frame buffers
			if (!mFrameGroup)
			{
				MppBufferGroup group = nullptr;
				// cachable: the NV12 -> RGBA conversion reads every pixel on the CPU
				if (LIB(mpp_buffer_group_get)(&group, (MppBufferType)(MPP_BUFFER_TYPE_ION | MPP_BUFFER_FLAGS_CACHABLE), MPP_BUFFER_INTERNAL, MODULE_TAG, __FUNCTION__) != MPP_OK &&
					LIB(mpp_buffer_group_get)(&group, MPP_BUFFER_TYPE_ION, MPP_BUFFER_INTERNAL, MODULE_TAG, __FUNCTION__) != MPP_OK)
				{
					LOG(LogError) << "MppVideoPlayer: no frame buffer group";
					LIB(mpp_frame_deinit)(&frame);
					mStop = true;
					return false;
				}
				mFrameGroup = group;
			}

			LIB(mpp_buffer_group_limit_config)((MppBufferGroup)mFrameGroup, LIB(mpp_frame_get_buf_size)(frame), FRAME_BUFFERS);
			mpi->control(ctx, MPP_DEC_SET_EXT_BUF_GROUP, mFrameGroup);
			mpi->control(ctx, MPP_DEC_SET_INFO_CHANGE_READY, nullptr);
		}
		else if (!LIB(mpp_frame_get_errinfo)(frame) && !LIB(mpp_frame_get_discard)(frame) && LIB(mpp_frame_get_buffer)(frame))
			presentFrame(frame);

		if (LIB(mpp_frame_get_eos)(frame))
			mFrameEos = true;

		LIB(mpp_frame_deinit)(&frame);
	}

	return mFrameEos;
}

void MppVideoPlayer::presentFrame(void* f)
{
	MppFrame frame = (MppFrame)f;
	long long pts = LIB(mpp_frame_get_pts)(frame) / 1000; // ms

	if (mClockStart < 0)
	{
		mClockStart = nowMs();
		mFirstPts = pts;
		if (mMix)
		{
			std::lock_guard<std::mutex> lock(mMix->lock);
			mMix->paused = false;
		}
		else if (mAudioDevice)
			SDL_PauseAudioDevice(mAudioDevice, 0);
	}

	long long target = mClockStart + (pts - mFirstPts);
	long long now = nowMs();

	if (now > target + LATE_DROP_MS)
		return;

	if (target > now)
	{
		std::unique_lock<std::mutex> lock(mLock);
		mWake.wait_for(lock, std::chrono::milliseconds(target - now), [this] { return mStop.load(); });
		if (mStop)
			return;
	}

	int width = LIB(mpp_frame_get_width)(frame);
	int height = LIB(mpp_frame_get_height)(frame);
	int hstride = LIB(mpp_frame_get_hor_stride)(frame);
	int vstride = LIB(mpp_frame_get_ver_stride)(frame);
	MppBuffer buffer = LIB(mpp_frame_get_buffer)(frame);

	// same double-buffer protocol as the VLC lock/unlock callbacks
	VideoContext* c = mContext;

	bool useRga = mUseRga && loadRga();
	int rgaFd = useRga ? LIB(mpp_buffer_get_fd_with_caller)(buffer, __FUNCTION__) : -1;
	if (useRga && rgaFd >= 0)
	{
		int target_surface = c->surfaceId ^ 1;
		c->mutexes[target_surface].lock();
		c->hasFrame[target_surface] = false;

		rga_info_t src;
		memset(&src, 0, sizeof(src));
		src.fd = rgaFd;
		src.mmuFlag = 1;
		src.scale_mode = 2;
		src.rect.width = width & ~1;
		src.rect.height = height & ~1;
		src.rect.wstride = hstride;
		src.rect.hstride = vstride;
		src.rect.format = RK_FORMAT_YCbCr_420_SP;

		rga_info_t dst;
		memset(&dst, 0, sizeof(dst));
		dst.fd = -1;
		dst.virAddr = c->surfaces[target_surface];
		dst.mmuFlag = 1;
		dst.rect.width = mOutWidth;
		dst.rect.height = mOutHeight;
		dst.rect.wstride = mOutWidth;
		dst.rect.hstride = mOutHeight;
		dst.rect.format = RK_FORMAT_RGBA_8888;

		bool blitted = sRgaBlit(&src, &dst, nullptr) == 0;
		if (blitted)
		{
			c->surfaceId = target_surface;
			c->hasFrame[target_surface] = true;
			c->mutexes[target_surface].unlock();

			if (c->valid && c->component != nullptr && !c->component->isPlaying() && c->component->isWaitingForVideoToStart())
				c->component->onVideoStarted();
			return;
		}

		c->mutexes[target_surface].unlock();
		LOG(LogWarning) << "MppVideoPlayer: RGA blit failed, using swscale";
		mUseRga = false;
	}

	unsigned char* base = (unsigned char*)LIB(mpp_buffer_get_ptr_with_caller)(buffer, __FUNCTION__);
	if (!base)
		return;

	mSws = LIB(sws_getCachedContext)(mSws, width, height, AV_PIX_FMT_NV12, mOutWidth, mOutHeight, AV_PIX_FMT_RGBA,
		(width == mOutWidth && height == mOutHeight) ? SWS_POINT : SWS_BILINEAR, nullptr, nullptr, nullptr);
	if (!mSws)
		return;

	const uint8_t* src[2] = { base, base + (size_t)hstride * vstride };
	const int srcStride[2] = { hstride, hstride };

	int target_surface = c->surfaceId ^ 1;
	c->mutexes[target_surface].lock();
	c->hasFrame[target_surface] = false;

	uint8_t* dst[1] = { c->surfaces[target_surface] };
	const int dstStride[1] = { mOutWidth * 4 };

	LIB(mpp_buffer_sync_begin_f)(buffer, 0, __FUNCTION__);
	LIB(sws_scale)(mSws, src, srcStride, 0, height, dst, dstStride);
	LIB(mpp_buffer_sync_end_f)(buffer, 0, __FUNCTION__);

	c->surfaceId = target_surface;
	c->hasFrame[target_surface] = true;
	c->mutexes[target_surface].unlock();

	if (c->valid && c->component != nullptr && !c->component->isPlaying() && c->component->isWaitingForVideoToStart())
		c->component->onVideoStarted();
}

void MppVideoPlayer::decodeAudio(AVPacket* pkt)
{
	if (!mAudioCodec || LIB(avcodec_send_packet)(mAudioCodec, pkt) < 0)
		return;

	while (LIB(avcodec_receive_frame)(mAudioCodec, mAudioFrame) == 0)
	{
		int outSamples = LIB(swr_get_out_samples)(mSwr, mAudioFrame->nb_samples);
		if (outSamples > 0)
		{
			std::vector<uint8_t> buf((size_t)outSamples * 4);
			uint8_t* out[1] = { buf.data() };
			int n = LIB(swr_convert)(mSwr, out, outSamples, (const uint8_t**)mAudioFrame->extended_data, mAudioFrame->nb_samples);
			if (n > 0)
			{
				int16_t* s = (int16_t*)buf.data();
				for (int i = 0; i < n && mFadeIn < AUDIO_FADE_FRAMES; i++, mFadeIn++)
				{
					s[2 * i] = (int16_t)(s[2 * i] * mFadeIn / AUDIO_FADE_FRAMES);
					s[2 * i + 1] = (int16_t)(s[2 * i + 1] * mFadeIn / AUDIO_FADE_FRAMES);
				}

				mAudioTail.insert(mAudioTail.end(), s, s + n * 2);
				if (mAudioTail.size() > AUDIO_TAIL_FRAMES * 2)
					mAudioTail.erase(mAudioTail.begin(), mAudioTail.end() - AUDIO_TAIL_FRAMES * 2);

				if (mMix)
				{
					std::lock_guard<std::mutex> lock(mMix->lock);
					mMix->samples.insert(mMix->samples.end(), s, s + n * 2);
				}
				else
					SDL_QueueAudio(mAudioDevice, buf.data(), (Uint32)n * 4);
			}
		}
		LIB(av_frame_unref)(mAudioFrame);
	}
}

// Stops the sound with a fade instead of cutting it: what is still queued is
// taken back, its first 10 ms are queued again fading to silence, and the
// device is closed once that has played, off the UI thread.
void MppVideoPlayer::closeAudio()
{
	const SDL_AudioDeviceID dev = mAudioDevice;
	mAudioDevice = 0;

	bool faded = false;
	SDL_LockAudioDevice(dev);
	const size_t queued = SDL_GetQueuedAudioSize(dev) / 4;
	const size_t tail = mAudioTail.size() / 2;
	if (SDL_GetAudioDeviceStatus(dev) == SDL_AUDIO_PLAYING && queued > 0 && queued <= tail)
	{
		const size_t first = tail - queued;
		const size_t n = std::min<size_t>(queued, AUDIO_FADE_FRAMES);
		std::vector<int16_t> fade(mAudioTail.begin() + first * 2, mAudioTail.begin() + (first + n) * 2);
		for (size_t i = 0; i < n; i++)
		{
			const int g = (int)(n - i);
			fade[2 * i] = (int16_t)(fade[2 * i] * g / (int)n);
			fade[2 * i + 1] = (int16_t)(fade[2 * i + 1] * g / (int)n);
		}
		SDL_ClearQueuedAudio(dev);
		SDL_QueueAudio(dev, fade.data(), (Uint32)(n * 4));
		faded = true;
	}
	SDL_UnlockAudioDevice(dev);

	if (!faded)
	{
		SDL_CloseAudioDevice(dev);
		return;
	}

	std::thread([dev] { SDL_Delay(AUDIO_CLOSE_MS); SDL_CloseAudioDevice(dev); }).detach();
}

void MppVideoPlayer::rewind()
{
	LIB(av_seek_frame)(mFormat, mVideoStream, 0, AVSEEK_FLAG_BACKWARD);
	LIB(av_bsf_flush)(mBsf);
	((MppApi*)mMpi)->reset((MppCtx)mMpp);

	mFrameEos = false;
	mClockStart = -1;

	if (mMix)
	{
		std::lock_guard<std::mutex> lock(mMix->lock);
		mMix->paused = true;
		mMix->samples.clear();
	}
	else if (mAudioDevice)
	{
		SDL_PauseAudioDevice(mAudioDevice, 1);
		SDL_ClearQueuedAudio(mAudioDevice);
	}
	mAudioTail.clear();
	mFadeIn = 0;
	if (mAudioCodec)
		LIB(avcodec_flush_buffers)(mAudioCodec);
	if (mSwr)
		LIB(swr_init)(mSwr);
}

#endif // HAVE_MPP
