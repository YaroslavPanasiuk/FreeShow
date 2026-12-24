#pragma once
#include "device.h"
#include <cstdint>
#include <memory>
#include <string>

enum class Matrix { BT601, BT709 };

struct VideoFrame {
    ComPtr<ID3D11Texture2D> nv12;
    ComPtr<ID3D11ShaderResourceView> luma, chroma;
    int width = 0, height = 0; // the texture can be a little larger than the picture
    int64_t index = 0;         // keeps counting over loops
    Matrix matrix = Matrix::BT709;
    bool fullRange = false;
};

struct ClipInfo {
    int width = 0, height = 0;
    double fps = 0;
    int64_t frames = 0; // in one loop; an estimate until the first loop has ended
};

struct DecoderStats {
    int64_t decoded = 0;
    int queued = 0;
    int64_t starved = 0; // asked for a frame that was not ready
    std::string error;   // set when decoding stopped
};

// Decodes one video on the graphics card, on its own thread, in an endless loop.
class Decoder {
  public:
    static std::unique_ptr<Decoder> open(Device& device, const std::wstring& path, std::string& error);
    ~Decoder();

    // the newest decoded frame not later than index; older ones are dropped. Empty until the first frame is ready.
    std::shared_ptr<VideoFrame> frameAt(int64_t index);
    // blocks until the frame with this number is ready, for tests
    std::shared_ptr<VideoFrame> waitFor(int64_t index, int timeoutMs);

    ClipInfo info() const;
    DecoderStats stats() const;

  private:
    struct Impl;
    explicit Decoder(std::unique_ptr<Impl> p);
    std::unique_ptr<Impl> impl;
};
