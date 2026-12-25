#include "decoder.h"
#include "reader.h"
#include <algorithm>
#include <atomic>
#include <avrt.h>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4244 4819)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixdesc.h>
}
#pragma warning(pop)

namespace {
constexpr size_t QUEUE = 6;
constexpr ULONGLONG STUCK_MS = 3000; // decoding a few frames never takes so long
constexpr size_t IN_USE = 3; // frames the drawing side may still be reading after it moved on

std::string avText(int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

void lockContext(void* p) { static_cast<ID3D11Multithread*>(p)->Enter(); }
void unlockContext(void* p) { static_cast<ID3D11Multithread*>(p)->Leave(); }

// besides the frames kept for later: the one being decoded, the one being copied, and some that wait for their turn
constexpr int MORE_FRAMES = 4;

// FFmpeg reserves 16 frames whatever the video needs, in 4K 12 MB each
void reserveFrames(AVCodecContext* c) {
    AVBufferRef* frames = nullptr;
    if (!c->hw_device_ctx || avcodec_get_hw_frames_parameters(c, c->hw_device_ctx, AV_PIX_FMT_D3D11, &frames) < 0) return;
    auto* f = (AVHWFramesContext*)frames->data;
    // some files state too low a level
    const int kept = std::max({framesKept(c->codec_id, c->level, c->coded_width, c->coded_height), c->refs, c->has_b_frames});
    f->initial_pool_size = std::min(f->initial_pool_size, kept + MORE_FRAMES);
    if (av_hwframe_ctx_init(frames) < 0) {
        av_buffer_unref(&frames); // FFmpeg makes its own
        return;
    }
    av_buffer_unref(&c->hw_frames_ctx);
    c->hw_frames_ctx = frames;
}

int readFile(void* reader, uint8_t* to, int n) {
    const int got = static_cast<Reader*>(reader)->read(to, n);
    return got > 0 ? got : got ? AVERROR(EIO) : AVERROR_EOF;
}

int64_t seekFile(void* reader, int64_t offset, int whence) {
    auto* r = static_cast<Reader*>(reader);
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return r->size();
    r->seek(whence == SEEK_CUR ? r->place() + offset : whence == SEEK_END ? r->size() + offset : offset);
    return r->place();
}

AVPixelFormat chooseD3D11(AVCodecContext* c, const AVPixelFormat* formats) {
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; f++)
        if (*f == AV_PIX_FMT_D3D11) return reserveFrames(c), *f;
    return AV_PIX_FMT_NONE; // decoding on the processor is not part of the prototype
}
}

int framesKept(int codec, int level, int width, int height) {
    constexpr int MOST = 16;
    const auto limit = [level](std::initializer_list<std::pair<int, int64_t>> table) {
        for (auto& [upTo, value] : table)
            if (level <= upTo) return value;
        return int64_t{0};
    };
    if (level <= 0 || width <= 0 || height <= 0) return MOST;
    if (codec == AV_CODEC_ID_H264) { // table A-1, in blocks of 16x16
        const int64_t blocks = (int64_t)((width + 15) / 16) * ((height + 15) / 16);
        const int64_t most = limit({{10, 396}, {11, 900}, {20, 2376}, {21, 4752}, {30, 8100}, {31, 18000}, {32, 20480}, {41, 32768}, {42, 34816}, {50, 110400}, {52, 184320}, {62, 696320}});
        return most ? (int)std::clamp<int64_t>(most / blocks, 1, MOST) : MOST;
    }
    if (codec == AV_CODEC_ID_HEVC) { // tables A.8 and A.4.2, in pixels; the level is given times 30
        const int64_t size = (int64_t)width * height;
        const int64_t most = limit({{30, 36864}, {60, 122880}, {63, 245760}, {90, 552960}, {93, 983040}, {123, 2228224}, {156, 8912896}, {186, 35651584}});
        if (!most || size > most) return MOST;
        return size * 4 <= most ? 16 : size * 2 <= most ? 12 : size * 4 <= most * 3 ? 8 : 6;
    }
    return MOST;
}

// A frame as both sides see it: the decoder writes, the drawing side reads.
struct SharedFrame : VideoFrame {
    ComPtr<ID3D11Texture2D> decoderSide;
    uint64_t complete = 0; // value of the fence once the copy is done
    int64_t jump = 0;      // the number of the jump it was shown after
};

// Decoding runs on a Direct3D device of its own. On one common device the NVIDIA driver lets drawing wait for decoding,
// which made the screen miss 4 to 10 refreshes a second in 4K.
struct Decoder::Impl {
    Device& device; // the drawing side
    std::unique_ptr<Device> own;
    ComPtr<ID3D11Fence> fence, fenceSeen; // the same fence on the decoder's and on the drawing side
    uint64_t fenceValue = 0;
    std::unique_ptr<Reader> reader;
    AVIOContext* input = nullptr;
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    AVBufferRef* hw = nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    int stream = -1;
    double timeBase = 0;
    int64_t firstPts = 0;

    mutable std::mutex m;
    std::condition_variable changed;
    std::deque<std::shared_ptr<SharedFrame>> queue, recent;
    std::vector<std::shared_ptr<SharedFrame>> pool;
    std::shared_ptr<SharedFrame> current;
    int64_t jumps = 0;
    ClipInfo clip;
    DecoderStats counters;
    std::atomic<bool> stop{false};
    std::atomic<ULONGLONG> worked{GetTickCount64()}; // when the thread last came forward or got something to do
    std::optional<Start> wanted; // a jump the thread has not seen yet
    bool loop = true;
    std::thread thread;

    // only for the thread
    Start aim;
    bool aiming = false; // frames before the aim are decoded but not handed over
    AVFrame* spare = av_frame_alloc(); // the last one of them, in case the clip ends first
    double end = 0;    // of the part that is wanted
    bool past = false; // it has come to that end
    int64_t nextIndex = 0, longest = 0;
    int loops = 0;

    explicit Impl(Device& d) : device(d) {}
    ~Impl() {
        stop = true;
        changed.notify_all();
        if (reader) reader->cancel();
        if (thread.joinable()) thread.join();
        av_frame_free(&frame);
        av_frame_free(&spare);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
        avformat_close_input(&format);
        if (input) av_freep(&input->buffer);
        avio_context_free(&input);
        av_buffer_unref(&hw);
    }

    bool start(const std::wstring& path, std::string& error);
    void run();
    bool toStart();
    bool endOfClip();
    bool jumping() {
        std::lock_guard g(m);
        return wanted.has_value();
    }
    bool receive(bool& gotFrame);
    bool stuck() const { return queue.size() < QUEUE && !counters.ended && !reader->waiting() && GetTickCount64() - worked > STUCK_MS; }
    bool openSharing(std::string& error);
    std::shared_ptr<SharedFrame> takeTexture();
    bool cardDecodes(AVCodecID id, int width, int height);
    HRESULT createTexture(SharedFrame& f, UINT width, UINT height, bool deep);
    bool publish();
    void fail(const std::string& why) {
        if (own && own->lost()) return; // not the video's fault
        std::lock_guard g(m);
        if (counters.error.empty()) counters.error = why;
        changed.notify_all();
    }
};

bool Decoder::Impl::openSharing(std::string& error) {
    own = Device::createOn(device.adapter.Get(), error);
    if (!own) return false;
    D3D11_FEATURE_DATA_D3D11_OPTIONS4 can{};
    if (FAILED(own->d3d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS4, &can, sizeof can)) || !can.ExtendedNV12SharedTextureSupported) return error = "the graphics driver cannot share video frames", false;
    HANDLE h = nullptr;
    HRESULT hr = own->d3d->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence));
    if (SUCCEEDED(hr)) hr = fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &h);
    if (SUCCEEDED(hr)) hr = device.d3d->OpenSharedFence(h, IID_PPV_ARGS(&fenceSeen));
    if (h) CloseHandle(h);
    if (FAILED(hr)) return error = "the graphics driver cannot share a fence: " + hresultText(hr), false;
    return true;
}

// 10 bits: old cards decode only 8, and only for some kinds of video
bool Decoder::Impl::cardDecodes(AVCodecID id, int width, int height) {
    const GUID* profile = id == AV_CODEC_ID_HEVC ? &D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10 : id == AV_CODEC_ID_VP9 ? &D3D11_DECODER_PROFILE_VP9_VLD_10BIT_PROFILE2 : id == AV_CODEC_ID_AV1 ? &D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0 : nullptr;
    ComPtr<ID3D11VideoDevice> video;
    BOOL can = FALSE;
    if (!profile || FAILED(own->d3d.As(&video)) || FAILED(video->CheckVideoDecoderFormat(profile, DXGI_FORMAT_P010, &can)) || !can) return false;
    const D3D11_VIDEO_DECODER_DESC desc{*profile, (UINT)width, (UINT)height, DXGI_FORMAT_P010};
    UINT ways = 0;
    if (FAILED(video->GetVideoDecoderConfigCount(&desc, &ways)) || !ways) return false; // too large
    SharedFrame trial;
    return SUCCEEDED(createTexture(trial, (width + 1) & ~1, (height + 1) & ~1, true));
}

bool Decoder::Impl::start(const std::wstring& path, std::string& error) {
    reader = Reader::open(path, error);
    if (!reader) return false;
    reader->loops(loop);
    constexpr int CHUNK = 64 * 1024;
    input = avio_alloc_context((unsigned char*)av_malloc(CHUNK), CHUNK, 0, reader.get(), readFile, nullptr, seekFile);
    format = avformat_alloc_context();
    if (!input || !format) return error = "out of memory", false;
    format->pb = input;
    int r = avformat_open_input(&format, utf8(path).c_str(), nullptr, nullptr);
    if (r < 0) return error = "cannot open the video: " + avText(r), false;
    r = avformat_find_stream_info(format, nullptr);
    if (r < 0) return error = "cannot read the video: " + avText(r), false;
    const AVCodec* decoder = nullptr;
    stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (stream < 0 || !decoder) return error = "the file has no video", false;
    AVStream* s = format->streams[stream];
    for (unsigned i = 0; i < format->nb_streams; i++) format->streams[i]->discard = (int)i == stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;

    const auto pixels = (AVPixelFormat)s->codecpar->format;
    const char* pixelName = av_get_pix_fmt_name(pixels);
    const bool deep = pixels == AV_PIX_FMT_YUV420P10LE || pixels == AV_PIX_FMT_P010LE;
    // Chromium knows how to show HDR on a normal screen
    if (s->codecpar->color_trc == AVCOL_TRC_SMPTE2084 || s->codecpar->color_trc == AVCOL_TRC_ARIB_STD_B67) return error = "video format not supported: HDR", false;
    if (!deep && pixels != AV_PIX_FMT_YUV420P && pixels != AV_PIX_FMT_YUVJ420P && pixels != AV_PIX_FMT_NV12)
        return error = std::string("video format not supported: ") + decoder->name + " " + (pixelName ? pixelName : "unknown"), false;
    bool onCard = false;
    for (int i = 0; const AVCodecHWConfig* c = avcodec_get_hw_config(decoder, i); i++)
        if (c->device_type == AV_HWDEVICE_TYPE_D3D11VA && c->pix_fmt == AV_PIX_FMT_D3D11) onCard = true;
    if (!onCard) return error = std::string("video format not supported by the graphics card: ") + decoder->name, false;

    if (!openSharing(error)) return false;
    if (deep && !cardDecodes(s->codecpar->codec_id, s->codecpar->width, s->codecpar->height)) return error = std::string("video format not supported by the graphics card: 10-bit ") + decoder->name, false;
    hw = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!hw) return error = "out of memory", false;
    auto* d3d = (AVD3D11VADeviceContext*)((AVHWDeviceContext*)hw->data)->hwctx;
    // FFmpeg releases these when its context goes
    own->d3d.Get()->AddRef();
    d3d->device = own->d3d.Get();
    d3d->lock = lockContext;
    d3d->unlock = unlockContext;
    d3d->lock_ctx = own->lock.Get();
    r = av_hwdevice_ctx_init(hw);
    if (r < 0) return error = "the graphics card cannot decode video: " + avText(r), false;

    codec = avcodec_alloc_context3(decoder);
    avcodec_parameters_to_context(codec, s->codecpar);
    codec->pkt_timebase = s->time_base;
    codec->hw_device_ctx = av_buffer_ref(hw);
    codec->get_format = chooseD3D11;
    codec->thread_count = 1; // the card does the work
    r = avcodec_open2(codec, decoder, nullptr);
    if (r < 0) return error = "cannot start the decoder: " + avText(r), false;

    timeBase = av_q2d(s->time_base);
    clip.hasSound = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
    clip.width = s->codecpar->width;
    clip.height = s->codecpar->height;
    clip.fps = av_q2d(s->avg_frame_rate.num ? s->avg_frame_rate : s->r_frame_rate);
    if (!(clip.fps > 0)) return error = "the video has no frame rate", false;
    clip.length = s->duration > 0 ? s->duration * timeBase : format->duration / (double)AV_TIME_BASE;
    clip.frames = s->nb_frames > 0 ? s->nb_frames : std::llround(format->duration / (double)AV_TIME_BASE * clip.fps);
    firstPts = s->start_time == AV_NOPTS_VALUE ? 0 : s->start_time;
    thread = std::thread([this] {
        SetThreadDescription(GetCurrentThread(), L"decoder");
        // like the drawing: on a busy PC the queue would run empty, and the video stand still
        DWORD task = 0;
        const HANDLE priority = AvSetMmThreadCharacteristicsW(L"Playback", &task);
        run();
        if (priority) AvRevertMmThreadCharacteristics(priority);
    });
    return true;
}

// a texture nobody shows or waits for any more, or a new one
std::shared_ptr<SharedFrame> Decoder::Impl::takeTexture() {
    std::unique_lock g(m);
    changed.wait(g, [&] { return stop || wanted || queue.size() < QUEUE; });
    if (stop || wanted) return nullptr;
    for (auto& f : pool)
        if (f.use_count() == 1) return f;
    return pool.emplace_back(std::make_shared<SharedFrame>());
}

HRESULT Decoder::Impl::createTexture(SharedFrame& f, UINT width, UINT height, bool deep) {
    D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, deep ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
    D3D11_SHADER_RESOURCE_VIEW_DESC y{deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D};
    y.Texture2D.MipLevels = 1;
    D3D11_SHADER_RESOURCE_VIEW_DESC uv = y;
    uv.Format = deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    ComPtr<IDXGIResource1> shared;
    HANDLE h = nullptr;
    HRESULT hr = own->d3d->CreateTexture2D(&desc, nullptr, f.decoderSide.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = f.decoderSide.As(&shared);
    if (SUCCEEDED(hr)) hr = shared->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h);
    if (SUCCEEDED(hr)) hr = device.d3d->OpenSharedResource1(h, IID_PPV_ARGS(f.nv12.ReleaseAndGetAddressOf()));
    if (h) CloseHandle(h);
    if (SUCCEEDED(hr)) hr = device.d3d->CreateShaderResourceView(f.nv12.Get(), &y, f.luma.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = device.d3d->CreateShaderResourceView(f.nv12.Get(), &uv, f.chroma.ReleaseAndGetAddressOf());
    return hr;
}

bool Decoder::Impl::publish() {
    auto* source = (ID3D11Texture2D*)frame->data[0];
    const UINT slice = (UINT)(intptr_t)frame->data[1];
    auto out = takeTexture();
    if (!out) return !stop; // a jump: nobody wants this frame any more

    D3D11_TEXTURE2D_DESC from, have{};
    source->GetDesc(&from);
    if (from.Format != DXGI_FORMAT_NV12 && from.Format != DXGI_FORMAT_P010) return fail("video format not supported: not 4:2:0 with 8 or 10 bits"), false;
    const bool deep = from.Format == DXGI_FORMAT_P010;
    if (out->decoderSide) out->decoderSide->GetDesc(&have);
    if (have.Width != from.Width || have.Height != from.Height || have.Format != from.Format) {
        const HRESULT hr = createTexture(*out, from.Width, from.Height, deep);
        if (FAILED(hr)) return fail("no memory for a video frame: " + hresultText(hr)), false;
    }
    {
        ContextLock g(*own);
        own->ctx->CopySubresourceRegion(out->decoderSide.Get(), 0, 0, 0, 0, source, slice, nullptr);
        out->complete = ++fenceValue;
        own->ctx->Signal(fence.Get(), out->complete);
        own->ctx->Flush();
    }
    out->width = frame->width;
    out->height = frame->height;
    out->fullRange = frame->color_range == AVCOL_RANGE_JPEG;
    out->deep = deep;
    // as Chromium does it, so a clip looks the same in FreeShow's preview: an incomplete label does not count
    const bool labelled = frame->colorspace != AVCOL_SPC_UNSPECIFIED && frame->color_primaries != AVCOL_PRI_UNSPECIFIED && frame->color_trc != AVCOL_TRC_UNSPECIFIED;
    const bool sd = frame->colorspace == AVCOL_SPC_BT470BG || frame->colorspace == AVCOL_SPC_SMPTE170M;
    out->matrix = (labelled ? sd : frame->height < 720) ? Matrix::BT601 : Matrix::BT709;
    std::lock_guard g(m);
    if (wanted) return true;
    // frames leave the decoder in display order, so counting them is exact also for clips with uneven times
    out->index = nextIndex++;
    const int64_t pts = frame->pts == AV_NOPTS_VALUE ? 0 : frame->pts - firstPts;
    out->time = (loops && longest ? pts % longest : pts) * timeBase;
    counters.decoded++;
    queue.push_back(out);
    changed.notify_all();
    return true;
}

bool Decoder::Impl::receive(bool& gotFrame) {
    gotFrame = false;
    worked = GetTickCount64();
    int r = avcodec_receive_frame(codec, frame);
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
    if (r < 0) return fail("decoding failed: " + avText(r)), false;
    gotFrame = true;
    if (frame->format != AV_PIX_FMT_D3D11) return fail("the graphics card did not decode this video"), false;
    // before the aim: that can lie behind the end by now, and then the last frame is wanted
    if (end > 0 && frame->pts != AV_NOPTS_VALUE && (frame->pts - firstPts) * timeBase > end - 0.5 / clip.fps) {
        past = true;
        av_frame_unref(frame);
        return true;
    }
    if (aiming && frame->pts != AV_NOPTS_VALUE) {
        const double due = aim.at + (aim.moving ? std::chrono::duration<double>(Clock::now() - aim.since).count() * aim.speed : 0);
        if ((frame->pts - firstPts) * timeBase < due - 0.5 / clip.fps) {
            av_frame_unref(spare);
            av_frame_move_ref(spare, frame);
            return true;
        }
    }
    aiming = false;
    bool ok = publish();
    av_frame_unref(frame);
    return ok;
}

bool Decoder::Impl::toStart() {
    const int r = av_seek_frame(format, stream, firstPts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) return fail("cannot go back to the start of the video: " + avText(r)), false;
    return true;
}

// the last frames come out of the decoder, then it waits
bool Decoder::Impl::endOfClip() {
    avcodec_send_packet(codec, nullptr);
    for (bool got = true; got && !stop;)
        if (!receive(got)) return false;
    avcodec_flush_buffers(codec);
    if (aiming && spare->buf[0]) { // aimed behind the end
        aiming = false;
        av_frame_unref(frame);
        av_frame_move_ref(frame, spare);
        const bool ok = publish();
        av_frame_unref(frame);
        if (!ok) return false;
    }
    std::unique_lock g(m);
    counters.ended = !wanted;
    changed.wait(g, [&] { return stop || wanted || loop; });
    counters.ended = false;
    return !stop;
}

void Decoder::Impl::run() {
    int64_t inThisLoop = 0, shift = 0;
    double back = -1; // seconds before the aim where the search for a key frame began; -1 when there is nothing to check
    while (!stop) {
        bool jump = false, looping;
        {
            std::lock_guard g(m);
            looping = loop;
            if (wanted) {
                jump = true;
                aim = *wanted;
                wanted.reset();
                nextIndex = 0;
            }
        }
        if (jump) {
            if (looping && loops && longest) aim.at = std::fmod(aim.at, longest * timeBase);
            avcodec_flush_buffers(codec);
            av_frame_unref(spare);
            aiming = true;
            past = false;
            end = aim.end > aim.at ? aim.end : 0; // started behind it, the clip runs to its own end
            shift = 0;
            inThisLoop = 1; // the end may be near
            back = 0;
            if (av_seek_frame(format, stream, firstPts + std::llround(aim.at / timeBase), AVSEEK_FLAG_BACKWARD) < 0) {
                back = -1;
                if (!toStart()) return;
            }
        }
        if (past) {
            avcodec_flush_buffers(codec); // what is still in there comes later than the end
            if (!endOfClip()) return;
            if (jumping()) continue;
            past = false;
            end = 0;
            if (!toStart()) return;
            continue;
        }
        int r = av_read_frame(format, packet);
        worked = GetTickCount64();
        if (r == AVERROR_EOF) {
            if (!inThisLoop) return fail("the video holds no frames");
            if (!loops++) {
                std::lock_guard g(m);
                clip.frames = std::llround(longest * timeBase * clip.fps);
            }
            if (!looping) {
                if (!endOfClip()) return;
                if (jumping()) continue;
            }
            // go on from the start without resetting the decoder: the first picture is independent of the last ones
            shift += longest;
            inThisLoop = 0;
            if (!toStart()) return;
            continue;
        }
        if (r < 0) return fail("cannot read the video: " + avText(r));
        if (packet->stream_index != stream) {
            av_packet_unref(packet);
            continue;
        }
        // files are searched by decoding time, so the key frame found can be shown after the aim
        if (back >= 0 && packet->pts != AV_NOPTS_VALUE && (packet->pts - firstPts) * timeBase > aim.at + 0.5 / clip.fps) {
            av_packet_unref(packet);
            back = back ? back * 2 : 0.5;
            if (aim.at <= back || av_seek_frame(format, stream, firstPts + std::llround((aim.at - back) / timeBase), AVSEEK_FLAG_BACKWARD) < 0) {
                back = -1;
                if (!toStart()) return;
            }
            continue;
        }
        back = -1;
        inThisLoop++;
        if (packet->pts != AV_NOPTS_VALUE) {
            const int64_t length = packet->duration > 0 ? packet->duration : std::llround(1 / clip.fps / timeBase);
            longest = std::max(longest, packet->pts - firstPts + length);
            packet->pts += shift;
        }
        if (packet->dts != AV_NOPTS_VALUE) packet->dts += shift;
        while (!stop) {
            r = avcodec_send_packet(codec, packet);
            if (r != AVERROR(EAGAIN)) break;
            bool got;
            if (!receive(got)) return;
        }
        av_packet_unref(packet);
        if (r < 0 && r != AVERROR(EAGAIN)) return fail("decoding failed: " + avText(r));
        for (bool got = true; got && !stop;)
            if (!receive(got)) return;
    }
}

Decoder::Decoder(std::unique_ptr<Impl> p) : impl(std::move(p)) {}
Decoder::~Decoder() = default;

std::unique_ptr<Decoder> Decoder::open(Device& device, const std::wstring& path, std::string& error, Start start, bool loop) {
    av_log_set_level(AV_LOG_FATAL);
    auto p = std::make_unique<Impl>(device);
    p->loop = loop;
    if (start.at > 0) p->wanted = start;
    p->end = start.end;
    if (!p->start(path, error)) return nullptr;
    return std::unique_ptr<Decoder>(new Decoder(std::move(p)));
}

std::shared_ptr<VideoFrame> Decoder::frameAt(int64_t index) {
    std::lock_guard g(impl->m);
    bool moved = false;
    const uint64_t complete = impl->fenceSeen->GetCompletedValue();
    while (!impl->queue.empty() && impl->queue.front()->index <= index && impl->queue.front()->complete <= complete) {
        // the card may still be drawing the last ones, so the decoder must not write into them yet
        if (impl->current) impl->recent.push_back(impl->current);
        if (impl->recent.size() > IN_USE) impl->recent.pop_front();
        impl->current = impl->queue.front();
        impl->current->jump = impl->jumps;
        impl->queue.pop_front();
        moved = true;
    }
    if (moved) impl->worked = GetTickCount64(), impl->changed.notify_all();
    if (!impl->current || impl->current->index < index) impl->counters.starved++;
    // another screen may be a frame ahead
    if (impl->current && impl->current->index > index)
        for (auto f = impl->recent.rbegin(); f != impl->recent.rend(); ++f)
            if ((*f)->jump == impl->jumps && (*f)->index <= index) return *f;
    return impl->current;
}

std::shared_ptr<VideoFrame> Decoder::waitFor(int64_t index, int timeoutMs) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        auto f = frameAt(index); // also lets the earlier frames go, so the decoder can move on
        if (f && f->index >= index) return f;
        std::unique_lock g(impl->m);
        if (std::chrono::steady_clock::now() > until || (impl->queue.empty() && !impl->counters.error.empty())) return nullptr;
        impl->changed.wait_for(g, std::chrono::milliseconds(1)); // the card finishes a frame without telling us
    }
}

void Decoder::seek(double at, bool moving, Clock::time_point since) { seek({at, moving, since}); }

void Decoder::seek(const Start& to) {
    std::lock_guard g(impl->m);
    impl->wanted = to;
    impl->wanted->at = std::max(0.0, to.at);
    impl->counters.ended = false;
    impl->jumps++;
    impl->worked = GetTickCount64();
    impl->queue.clear();
    if (impl->current) impl->recent.push_back(std::move(impl->current)); // still being drawn
    impl->current = nullptr;
    impl->changed.notify_all();
}

void Decoder::numberFrom(int64_t first) {
    std::lock_guard g(impl->m);
    for (auto& f : impl->queue) f->index += first;
    impl->nextIndex += first;
}

void Decoder::setLoop(bool on) {
    std::lock_guard g(impl->m);
    if (on && !impl->loop) impl->worked = GetTickCount64();
    impl->loop = on;
    impl->reader->loops(on);
    impl->changed.notify_all();
}

ClipInfo Decoder::info() const {
    std::lock_guard g(impl->m);
    return impl->clip;
}

DecoderStats Decoder::stats() const {
    std::lock_guard g(impl->m);
    DecoderStats s = impl->counters;
    s.queued = (int)impl->queue.size();
    s.ahead = impl->reader->ready();
    if (s.error.empty() && impl->stuck()) s.error = "the graphics card stopped decoding";
    return s;
}
