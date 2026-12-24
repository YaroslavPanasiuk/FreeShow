#include "renderer.h"
#include "shader_text.h"
#include "shader_vertex.h"
#include "shader_video.h"
#include <algorithm>
#include <cmath>

namespace {
struct VideoConstants {
    float rgb[3][4];
    float used[2], lumaTexel[2];
};
}

void colourMatrix(const VideoFrame& v, float out[3][4]) {
    const double kr = v.matrix == Matrix::BT709 ? 0.2126 : 0.299, kb = v.matrix == Matrix::BT709 ? 0.0722 : 0.114, kg = 1 - kr - kb;
    const double yScale = v.fullRange ? 1 : 255.0 / 219, cScale = v.fullRange ? 1 : 255.0 / 224;
    const double yZero = v.fullRange ? 0 : 16.0 / 255, cZero = 128.0 / 255;
    const double factors[3][2] = {{0, 2 * (1 - kr)}, {-2 * (1 - kb) * kb / kg, -2 * (1 - kr) * kr / kg}, {2 * (1 - kb), 0}};
    for (int i = 0; i < 3; i++) {
        const double cb = factors[i][0] * cScale, cr = factors[i][1] * cScale;
        out[i][0] = (float)yScale;
        out[i][1] = (float)cb;
        out[i][2] = (float)cr;
        out[i][3] = (float)(-yScale * yZero - (cb + cr) * cZero);
    }
}

std::unique_ptr<Renderer> Renderer::create(Device& device, std::string& error) {
    std::unique_ptr<Renderer> r(new Renderer(device));
    auto& d = *device.d3d.Get();
    HRESULT hr = d.CreateVertexShader(shader_vertex, sizeof shader_vertex, nullptr, &r->vertex);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_video, sizeof shader_video, nullptr, &r->videoPixel);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_text, sizeof shader_text, nullptr, &r->textPixel);
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = d.CreateSamplerState(&s, &r->sampler);
    D3D11_BLEND_DESC b{};
    b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if (SUCCEEDED(hr)) hr = d.CreateBlendState(&b, &r->over);
    D3D11_BUFFER_DESC c{sizeof(VideoConstants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &r->constants);
    c.ByteWidth = 16;
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &r->opacity);
    if (FAILED(hr)) return error = "the drawing part could not start: " + hresultText(hr), nullptr;
    return r;
}

void Renderer::draw(ID3D11RenderTargetView* target, int width, int height, const std::vector<VideoLayer>& videos, ID3D11ShaderResourceView* text, std::array<uint8_t, 3> fill) {
    ContextLock g(device);
    auto& c = *device.ctx.Get();
    const float clear[4] = {fill[0] / 255.f, fill[1] / 255.f, fill[2] / 255.f, 1};
    c.ClearRenderTargetView(target, clear);
    c.OMSetRenderTargets(1, &target, nullptr);
    c.IASetInputLayout(nullptr);
    c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c.VSSetShader(vertex.Get(), nullptr, 0);
    c.PSSetSamplers(0, 1, sampler.GetAddressOf());

    for (const auto& [video, alpha, fit] : videos) {
        if (!video || !video->luma || alpha <= 0) continue;
        D3D11_TEXTURE2D_DESC size;
        video->nv12->GetDesc(&size);
        VideoConstants k;
        colourMatrix(*video, k.rgb);
        k.used[0] = (float)video->width / size.Width;
        k.used[1] = (float)video->height / size.Height;
        k.lumaTexel[0] = 1.f / size.Width;
        k.lumaTexel[1] = 1.f / size.Height;
        c.UpdateSubresource(constants.Get(), 0, nullptr, &k, 0, 0);
        // the whole video as large as it fits, or so large that it leaves no bars, or stretched
        const double across = (double)width / video->width, down = (double)height / video->height;
        const double scale = fit == Fit::Cover ? std::max(across, down) : std::min(across, down);
        const float w = (float)std::round(video->width * (fit == Fit::Fill ? across : scale)), h = (float)std::round(video->height * (fit == Fit::Fill ? down : scale));
        D3D11_VIEWPORT view{std::floor((width - w) / 2), std::floor((height - h) / 2), w, h, 0, 1};
        c.RSSetViewports(1, &view);
        ID3D11ShaderResourceView* planes[] = {video->luma.Get(), video->chroma.Get()};
        c.PSSetShaderResources(0, 2, planes);
        const float see[4] = {(float)std::min(alpha, 1.0)};
        c.UpdateSubresource(opacity.Get(), 0, nullptr, see, 0, 0);
        ID3D11Buffer* buffers[] = {constants.Get(), opacity.Get()};
        c.PSSetConstantBuffers(0, 2, buffers);
        c.PSSetShader(videoPixel.Get(), nullptr, 0);
        c.OMSetBlendState(alpha < 1 ? over.Get() : nullptr, nullptr, 0xffffffff);
        c.Draw(3, 0);
    }
    if (text) {
        D3D11_VIEWPORT view{0, 0, (float)width, (float)height, 0, 1};
        c.RSSetViewports(1, &view);
        c.PSSetShaderResources(2, 1, &text);
        c.PSSetShader(textPixel.Get(), nullptr, 0);
        c.OMSetBlendState(over.Get(), nullptr, 0xffffffff);
        c.Draw(3, 0);
    }
    // the decoder writes into these textures next
    ID3D11ShaderResourceView* none[3] = {};
    c.PSSetShaderResources(0, 3, none);
    ID3D11RenderTargetView* noTarget = nullptr;
    c.OMSetRenderTargets(1, &noTarget, nullptr);
}
