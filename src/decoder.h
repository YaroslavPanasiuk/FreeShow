#pragma once
#include "device.h"
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

enum class Matrix { BT601, BT709 };

struct VideoFrame {
    ComPtr<ID3D11Texture2D> nv12; // or P010, when deep
    ComPtr<ID3D11ShaderResourceView> luma, chroma;
    int width = 0, height = 0; // the texture can be a little larger than the picture
    int64_t index = 0;         // keeps counting over loops, starts again with 0 after a jump
    double time = 0;           // seconds since the start of the clip
    Matrix matrix = Matrix::BT709;
    bool fullRange = false;
    bool deep = false; // 10 bits, in the upper part of 16
};

struct ClipInfo {
    bool hasSound = false;
    int width = 0, height = 0;
    double fps = 0;
    int64_t frames = 0; // in one loop; an estimate until the first loop has ended
    double length = 0;  // seconds
};

struct DecoderStats {
    int64_t decoded = 0;
    int queued = 0;
    int64_t starved = 0; // asked for a frame that was not ready
    bool ended = false;  // no loop, and the last frame is decoded
    std::string error;   // set when decoding stopped
    int64_t ahead = 0;   // bytes of the file that are read already
};

// How many decoded frames a video may need again later, by the limits of its level. codec: AV_CODEC_ID_H264 (27) or HEVC (173)
int framesKept(int codec, int level, int width, int height);

// Decodes one video on the graphics card, on its own thread, in an endless loop unless told otherwise.
class Decoder {
  public:
    using Clock = std::chrono::steady_clock;
    struct Start {
        double at = 0;       // seconds
        bool moving = false; // the time went on since then, so aim at where the video should be when the first frame is ready
        Clock::time_point since{};
        double speed = 1; // of that time
        double end = 0;   // no frames from this time on, as if the clip ended there; 0 for the end of the clip
    };
    static std::unique_ptr<Decoder> open(Device& device, const std::wstring& path, std::string& error, Start start = {}, bool loop = true);
    ~Decoder();

    // the newest decoded frame not later than index; all but the last few before it are dropped. Empty until the first frame is ready.
    std::shared_ptr<VideoFrame> frameAt(int64_t index);
    // blocks until the frame with this number is ready, for tests
    std::shared_ptr<VideoFrame> waitFor(int64_t index, int timeoutMs);

    // the next frames are the ones from this time on; of several calls the last one counts
    void seek(double at, bool moving, Clock::time_point since = Clock::now());
    void seek(const Start& to);
    // before the first frame after a start or a jump is taken: their numbers begin with this one instead of 0
    void numberFrom(int64_t first);
    void setLoop(bool on); // switched on after the end, it goes on from the start

    ClipInfo info() const;
    DecoderStats stats() const;

  private:
    struct Impl;
    explicit Decoder(std::unique_ptr<Impl> p);
    std::unique_ptr<Impl> impl;
};
