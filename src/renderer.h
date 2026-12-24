#pragma once
#include "decoder.h"
#include <array>

// the factors that turn a frame's YCbCr values into RGB
void colourMatrix(const VideoFrame& v, float out[3][4]);

// Draws one picture: fill colour, video fitted into it, text on top.
class Renderer {
  public:
    static std::unique_ptr<Renderer> create(Device& device, std::string& error);
    // video and text may be null
    void draw(ID3D11RenderTargetView* target, int width, int height, const VideoFrame* video, ID3D11ShaderResourceView* text, std::array<uint8_t, 3> fill);

  private:
    explicit Renderer(Device& d) : device(d) {}
    Device& device;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> videoPixel, textPixel;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> over;
    ComPtr<ID3D11Buffer> constants;
};
