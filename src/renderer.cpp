#include "renderer.h"
#include "shader_area.h"
#include "shader_blur.h"
#include "shader_mixed.h"
#include "shader_text.h"
#include "shader_vertex.h"
#include "shader_video.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
struct VideoConstants {
    float rgb[3][4];
    float used[2], lumaTexel[2];
};
// the same places as in shaders.hlsl
struct LayerConstants {
    float opacity;
    uint32_t steps;
    float mirror[2], uvAt[2], uvSize[2];
    float colours[Look::MOST][3][4];
};
struct BlurConstants {
    float along[2], sigma, level;
    float rest[sizeof(LayerConstants) / 4 - 4];
};
constexpr int MARGIN = 2;      // pixels around a small picture, so that it can be drawn larger up to its edge
constexpr int64_t KEEP = 500;  // pictures

void take(LayerConstants& k, const std::vector<ColourStep>& colours, double alpha) {
    k.opacity = (float)alpha;
    k.steps = (uint32_t)std::min(colours.size(), Look::MOST);
    for (uint32_t i = 0; i < k.steps; i++) std::memcpy(k.colours[i], colours[i].data(), sizeof k.colours[i]);
}
}

void colourMatrix(const VideoFrame& v, float out[3][4]) {
    const double kr = v.matrix == Matrix::BT709 ? 0.2126 : 0.299, kb = v.matrix == Matrix::BT709 ? 0.0722 : 0.114, kg = 1 - kr - kb;
    // what the shader reads for one step of 8-bit video; its limits are the same for 10 bits, only four times finer
    const double unit = v.deep ? 4 * 64 / 65535.0 : 1 / 255.0, most = v.deep ? 1023 / 4.0 : 255;
    const double yScale = 1 / unit / (v.fullRange ? most : 219), cScale = 1 / unit / (v.fullRange ? most : 224);
    const double yZero = v.fullRange ? 0 : 16 * unit, cZero = 128 * unit;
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
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_area, sizeof shader_area, nullptr, &r->areaPixel);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_blur, sizeof shader_blur, nullptr, &r->blurPixel);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_mixed, sizeof shader_mixed, nullptr, &r->mixedPixel);
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = d.CreateSamplerState(&s, &r->sampler);
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    if (SUCCEEDED(hr)) hr = d.CreateSamplerState(&s, &r->nothingAround);
    D3D11_RASTERIZER_DESC a{};
    a.FillMode = D3D11_FILL_SOLID;
    a.CullMode = D3D11_CULL_NONE;
    a.DepthClipEnable = a.ScissorEnable = TRUE;
    if (SUCCEEDED(hr)) hr = d.CreateRasterizerState(&a, &r->cut);
    D3D11_BLEND_DESC b{};
    b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if (SUCCEEDED(hr)) hr = d.CreateBlendState(&b, &r->over);
    D3D11_BUFFER_DESC c{sizeof(VideoConstants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &r->constants);
    c.ByteWidth = sizeof(LayerConstants);
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &r->layerConstants);
    if (FAILED(hr)) return error = "the drawing part could not start: " + hresultText(hr), nullptr;
    return r;
}

Renderer::Between* Renderer::between(int width, int height, int levels, DXGI_FORMAT format, char use) {
    for (auto& b : kept)
        if (b->width == width && b->height == height && b->levels == levels && b->format == format && b->use == use) return b->used = pictures, b.get();
    auto b = std::make_unique<Between>(Between{width, height, levels, format, use, {}, {}, pictures});
    D3D11_TEXTURE2D_DESC desc{(UINT)width, (UINT)height, (UINT)levels, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, levels > 1 ? (UINT)D3D11_RESOURCE_MISC_GENERATE_MIPS : 0u};
    ComPtr<ID3D11Texture2D> t;
    if (FAILED(device.d3d->CreateTexture2D(&desc, nullptr, &t)) || FAILED(device.d3d->CreateRenderTargetView(t.Get(), nullptr, &b->target)) || FAILED(device.d3d->CreateShaderResourceView(t.Get(), nullptr, &b->view))) return nullptr;
    kept.push_back(std::move(b));
    return kept.back().get();
}

void Renderer::pass(ID3D11RenderTargetView* target, const Rect& to, ID3D11PixelShader* pixel, bool blend) {
    auto& c = *device.ctx.Get();
    c.OMSetRenderTargets(1, &target, nullptr);
    const D3D11_VIEWPORT view{(float)to.x, (float)to.y, (float)to.w, (float)to.h, 0, 1};
    c.RSSetViewports(1, &view);
    c.PSSetShader(pixel, nullptr, 0);
    c.OMSetBlendState(blend ? over.Get() : nullptr, nullptr, 0xffffffff);
    c.Draw(3, 0);
}

void Renderer::video(ID3D11RenderTargetView* target, const VideoFrame& v, const Rect& to, const Look& look, const std::vector<ColourStep>& colours, double alpha, bool reduced) {
    auto& c = *device.ctx.Get();
    D3D11_TEXTURE2D_DESC size;
    v.nv12->GetDesc(&size);
    VideoConstants k;
    colourMatrix(v, k.rgb);
    k.used[0] = (float)v.width / size.Width;
    k.used[1] = (float)v.height / size.Height;
    k.lumaTexel[0] = 1.f / size.Width;
    k.lumaTexel[1] = 1.f / size.Height;
    c.UpdateSubresource(constants.Get(), 0, nullptr, &k, 0, 0);
    LayerConstants l{};
    take(l, colours, alpha);
    l.mirror[0] = look.flipX;
    l.mirror[1] = look.flipY;
    c.UpdateSubresource(layerConstants.Get(), 0, nullptr, &l, 0, 0);
    ID3D11ShaderResourceView* planes[] = {v.luma.Get(), v.chroma.Get()};
    c.PSSetShaderResources(0, 2, planes);
    pass(target, to, reduced ? areaPixel.Get() : videoPixel.Get(), alpha < 1);
}

void Renderer::mixed(ID3D11RenderTargetView* target, int width, int height, ID3D11ShaderResourceView* from, const Rect& part, const std::vector<ColourStep>& colours, double alpha) {
    auto& c = *device.ctx.Get();
    LayerConstants l{};
    take(l, colours, alpha);
    l.uvAt[0] = (float)part.x, l.uvAt[1] = (float)part.y;
    l.uvSize[0] = (float)part.w, l.uvSize[1] = (float)part.h;
    c.UpdateSubresource(layerConstants.Get(), 0, nullptr, &l, 0, 0);
    // first the target, or the picture may still be bound as one
    c.OMSetRenderTargets(1, &target, nullptr);
    c.PSSetShaderResources(2, 1, &from);
    pass(target, {0, 0, (double)width, (double)height}, mixedPixel.Get(), true);
}

// A large blur is made on a smaller copy, where it is a small one. Outside the picture's area everything is transparent, as in a browser.
void Renderer::blurred(ID3D11RenderTargetView* target, int width, int height, const VideoLayer& l, const Rect& to, const Effects& e, double sigma, double alpha) {
    auto& c = *device.ctx.Get();
    const int halvings = sigma > 3 ? (int)std::ceil(std::log2(sigma / 3)) : 0;
    const int atOnce = std::min(halvings, 2), later = halvings - atOnce;
    const double shrink = 1 << halvings, first = 1 << atOnce;
    const int margin = MARGIN << later;
    const int w = (int)std::ceil(width / shrink) + 2 * MARGIN, h = (int)std::ceil(height / shrink) + 2 * MARGIN;
    Between* copy = between(w << later, h << later, later + 1, DXGI_FORMAT_R16G16B16A16_FLOAT, 'v');
    Between* half = between(w, h, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, 'a');
    Between* whole = between(w, h, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, 'b');
    if (!copy || !half || !whole) return;

    const float nothing[4] = {};
    c.ClearRenderTargetView(copy->target.Get(), nothing);
    const D3D11_RECT area{margin, margin, margin + (LONG)std::lround(width / first), margin + (LONG)std::lround(height / first)};
    c.RSSetState(cut.Get());
    c.RSSetScissorRects(1, &area);
    const Rect place{margin + to.x / first, margin + to.y / first, to.w / first, to.h / first};
    video(copy->target.Get(), *l.frame, place, l.look, e.before, 1, atOnce > 0);
    if (l.over && l.overAlpha > 0) video(copy->target.Get(), *l.over, place, l.look, e.before, std::min(l.overAlpha, 1.0), atOnce > 0);
    c.RSSetState(nullptr);

    ID3D11ShaderResourceView* none = nullptr;
    const auto step = [&](Between* into, Between* from, float x, float y, int level) {
        BlurConstants k{};
        k.along[0] = x, k.along[1] = y;
        // making it smaller and larger again blurs a little too
        const double own = sigma / shrink;
        k.sigma = (float)std::sqrt(std::max(own * own - (halvings ? 0.25 : 0), 0.01));
        k.level = (float)level;
        c.UpdateSubresource(layerConstants.Get(), 0, nullptr, &k, 0, 0);
        c.PSSetShaderResources(2, 1, &none);
        ID3D11RenderTargetView* rtv = into->target.Get();
        c.OMSetRenderTargets(1, &rtv, nullptr);
        c.PSSetShaderResources(2, 1, from->view.GetAddressOf());
        pass(rtv, {0, 0, (double)w, (double)h}, blurPixel.Get(), false);
    };
    ID3D11RenderTargetView* noTarget = nullptr;
    c.OMSetRenderTargets(1, &noTarget, nullptr);
    if (later) c.GenerateMips(copy->view.Get());
    step(half, copy, 1.f / w, 0, later);
    step(whole, half, 0, 1.f / h, 0);
    mixed(target, width, height, whole->view.Get(), {(double)MARGIN / w, (double)MARGIN / h, width / shrink / w, height / shrink / h}, e.after, alpha);
    c.PSSetShaderResources(2, 1, &none);
}

void Renderer::layer(ID3D11RenderTargetView* target, int width, int height, const VideoLayer& l, const Effects& e, double alpha) {
    // the whole video as large as it fits, or so large that it leaves no bars, or stretched
    const auto place = [&](Fit fit) {
        const double across = (double)width / l.frame->width, down = (double)height / l.frame->height;
        const double scale = fit == Fit::Cover ? std::max(across, down) : std::min(across, down);
        const double w = std::round(l.frame->width * (fit == Fit::Fill ? across : scale)), h = std::round(l.frame->height * (fit == Fit::Fill ? down : scale));
        const double at = l.look.fit == Fit::Cover ? l.look.at : 0.5;
        Rect r{std::floor((width - w) * at), std::floor((height - h) * at), w, h};
        if (l.look.flipX) r.x = width - r.x - w;
        if (l.look.flipY) r.y = height - r.y - h;
        return r;
    };
    const bool bars = l.look.fit == Fit::Blur && std::abs((double)width / height - (double)l.frame->width / l.frame->height) > 0.01;
    if (bars) blurred(target, width, height, l, place(Fit::Cover), e, std::max(std::hypot(e.blur, l.look.behindBlur), 0.1), alpha * l.look.behindOpacity);
    const Rect to = place(l.look.fit);
    if (e.blur > 0) return blurred(target, width, height, l, to, e, e.blur, alpha);
    video(target, *l.frame, to, l.look, e.before, alpha, false);
    if (l.over && l.overAlpha > 0) video(target, *l.over, to, l.look, e.before, alpha * std::min(l.overAlpha, 1.0), false);
}

void Renderer::draw(ID3D11RenderTargetView* target, int width, int height, const std::vector<VideoLayer>& videos, ID3D11ShaderResourceView* text, std::array<uint8_t, 3> fill) {
    ContextLock g(device);
    auto& c = *device.ctx.Get();
    pictures++;
    std::erase_if(kept, [&](auto& b) { return pictures - b->used > KEEP; });
    const float clear[4] = {fill[0] / 255.f, fill[1] / 255.f, fill[2] / 255.f, 1};
    c.ClearRenderTargetView(target, clear);
    c.IASetInputLayout(nullptr);
    c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c.VSSetShader(vertex.Get(), nullptr, 0);
    ID3D11SamplerState* samplers[] = {sampler.Get(), nothingAround.Get()};
    c.PSSetSamplers(0, 2, samplers);
    ID3D11Buffer* buffers[] = {constants.Get(), layerConstants.Get()};
    c.PSSetConstantBuffers(0, 2, buffers);

    ID3D11ShaderResourceView* none[3] = {};
    for (const VideoLayer& l : videos) {
        if (!l.frame || !l.frame->luma || l.alpha <= 0) continue;
        const Effects e = effectsOf(l.look.filters);
        const double alpha = std::min(l.alpha, 1.0) * e.opacity;
        const bool several = (l.look.fit == Fit::Blur) || (l.over && l.overAlpha > 0 && !e.blur);
        Between* whole = several && alpha < 1 ? between(width, height, 1, DXGI_FORMAT_B8G8R8A8_UNORM, 'g') : nullptr;
        if (!whole) {
            layer(target, width, height, l, e, alpha);
            continue;
        }
        const float nothing[4] = {};
        c.ClearRenderTargetView(whole->target.Get(), nothing);
        layer(whole->target.Get(), width, height, l, e, 1);
        mixed(target, width, height, whole->view.Get(), {0, 0, 1, 1}, {}, alpha);
        c.PSSetShaderResources(2, 1, none);
    }
    if (text) {
        c.PSSetShaderResources(2, 1, &text);
        pass(target, {0, 0, (double)width, (double)height}, textPixel.Get(), true);
    }
    // the decoder writes into these textures next
    c.PSSetShaderResources(0, 3, none);
    ID3D11RenderTargetView* noTarget = nullptr;
    c.OMSetRenderTargets(1, &noTarget, nullptr);
}
