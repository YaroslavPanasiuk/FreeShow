#pragma once
#include "decoder.h"
#include <array>
#include <optional>
#include <vector>

// A small copy of the video for previews.
struct Picture {
    std::string path; // of the video it shows
    int width = 0, height = 0;
    // NV12 with the colours coded as in JPEG files, whatever the video uses: Chromium reads that one without rounding away some blue
    std::vector<uint8_t> nv12;
};

// What goes through the pipe: five numbers (mark, width, height, bytes of the path, bytes of the picture), the path, the picture.
std::string pictureBytes(const Picture& p);

// Makes the copies on the graphics card and fetches them without ever waiting for it.
class Pictures {
  public:
    static constexpr int WIDEST = 1280;
    static constexpr double EVERY = 0.030; // seconds: every second frame of 50 fps, every frame of 30 fps

    static std::unique_ptr<Pictures> create(Device& device, std::string& error);
    void want(int width, double every = EVERY); // 0 for none
    // seconds: when this frame is on screen
    void take(const VideoFrame& video, const std::string& path, double seconds);
    std::optional<Picture> ready(); // the newest one that has arrived

  private:
    explicit Pictures(Device& d) : device(d) {}
    bool resize(int w, int h);

    struct Slot {
        ComPtr<ID3D11Texture2D> luma, chroma;
        Picture picture;
        bool used = false;
    };
    Device& device;
    int wanted = 0, width = 0, height = 0;
    double last = -1, apart = EVERY;
    int64_t lastIndex = -1;
    double lastTime = -1; // of the frame in its clip
    std::string lastPath;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> lumaPixel, chromaPixel;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> luma, chroma;
    ComPtr<ID3D11RenderTargetView> lumaTarget, chromaTarget;
    std::array<Slot, 3> slots;
    size_t next = 0;
};
