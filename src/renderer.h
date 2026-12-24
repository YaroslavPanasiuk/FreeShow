#pragma once
#include "decoder.h"
#include "scene.h"
#include <array>
#include <vector>

// the factors that turn a frame's YCbCr values into RGB
void colourMatrix(const VideoFrame& v, float out[3][4]);

struct VideoLayer {
    const VideoFrame* frame; // may be null
    double alpha;
    Fit fit = Fit::Contain;
};

// Draws one picture: fill colour, videos fitted into it, text on top. Several outputs can share it.
class Renderer {
  public:
    static std::unique_ptr<Renderer> create(Device& device, std::string& error);
    // videos bottom to top; text may be null
    void draw(ID3D11RenderTargetView* target, int width, int height, const std::vector<VideoLayer>& videos, ID3D11ShaderResourceView* text, std::array<uint8_t, 3> fill);

  private:
    explicit Renderer(Device& d) : device(d) {}
    Device& device;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> videoPixel, textPixel;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> over;
    ComPtr<ID3D11Buffer> constants, opacity;
};
