#pragma once
#include "decoder.h"
#include "scene.h"
#include <array>
#include <memory>
#include <vector>

// the factors that turn a frame's YCbCr values into RGB
void colourMatrix(const VideoFrame& v, float out[3][4]);

struct VideoLayer {
    const VideoFrame* frame; // may be null
    double alpha;
    Look look;
    const VideoFrame* over = nullptr; // fades in on top of the frame, with the same look
    double overAlpha = 0;
};

// Draws one picture: fill colour, videos fitted into it, text on top. Several outputs can share it.
class Renderer {
  public:
    static std::unique_ptr<Renderer> create(Device& device, std::string& error);
    // videos bottom to top; text may be null
    void draw(ID3D11RenderTargetView* target, int width, int height, const std::vector<VideoLayer>& videos, ID3D11ShaderResourceView* text, std::array<uint8_t, 3> fill);

  private:
    struct Rect {
        double x, y, w, h;
    };
    // a picture on the way, kept for the next time
    struct Between {
        int width, height, levels;
        DXGI_FORMAT format;
        char use;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> view;
        int64_t used;
    };
    explicit Renderer(Device& d) : device(d) {}
    void video(ID3D11RenderTargetView* target, const VideoFrame& v, const Rect& to, const Look& look, const std::vector<ColourStep>& colours, double alpha, bool reduced);
    void mixed(ID3D11RenderTargetView* target, int width, int height, ID3D11ShaderResourceView* from, const Rect& part, const std::vector<ColourStep>& colours, double alpha);
    void blurred(ID3D11RenderTargetView* target, int width, int height, const VideoLayer& l, const Rect& to, const Effects& e, double sigma, double alpha);
    void layer(ID3D11RenderTargetView* target, int width, int height, const VideoLayer& l, const Effects& e, double alpha);
    Between* between(int width, int height, int levels, DXGI_FORMAT format, char use);
    void pass(ID3D11RenderTargetView* target, const Rect& to, ID3D11PixelShader* pixel, bool over);
    Device& device;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> videoPixel, textPixel, areaPixel, blurPixel, mixedPixel;
    ComPtr<ID3D11SamplerState> sampler, nothingAround;
    ComPtr<ID3D11BlendState> over;
    ComPtr<ID3D11RasterizerState> cut;
    ComPtr<ID3D11Buffer> constants, layerConstants;
    std::vector<std::unique_ptr<Between>> kept;
    int64_t pictures = 0;
};
