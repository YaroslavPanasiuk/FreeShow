#include "pictures.h"
#include "renderer.h"
#include "shader_smallChroma.h"
#include "shader_smallLuma.h"
#include "shader_vertex.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
// the same places as in shaders.hlsl
struct Constants {
    float rgb[3][4];
    float used[2], lumaTexel[2];
};
}

std::string pictureBytes(const Picture& p) {
    const uint32_t head[5] = {0x43505346, (uint32_t)p.width, (uint32_t)p.height, (uint32_t)p.path.size(), (uint32_t)p.nv12.size()};
    std::string out;
    out.reserve(sizeof head + p.path.size() + p.nv12.size());
    out.append((const char*)head, sizeof head).append(p.path).append((const char*)p.nv12.data(), p.nv12.size());
    return out;
}

std::unique_ptr<Pictures> Pictures::create(Device& device, std::string& error) {
    std::unique_ptr<Pictures> p(new Pictures(device));
    auto& d = *device.d3d.Get();
    HRESULT hr = d.CreateVertexShader(shader_vertex, sizeof shader_vertex, nullptr, &p->vertex);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_smallLuma, sizeof shader_smallLuma, nullptr, &p->lumaPixel);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_smallChroma, sizeof shader_smallChroma, nullptr, &p->chromaPixel);
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = d.CreateSamplerState(&s, &p->sampler);
    D3D11_BUFFER_DESC c{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &p->constants);
    if (FAILED(hr)) return error = "the small pictures could not start: " + hresultText(hr), nullptr;
    return p;
}

void Pictures::want(int w, double every) {
    apart = every;
    if (w == wanted) return;
    wanted = w;
    lastIndex = -1;
    if (w) return;
    // nothing asked for: no memory either
    slots = {};
    luma = chroma = nullptr;
    lumaTarget = chromaTarget = nullptr;
    width = height = 0;
}

bool Pictures::resize(int w, int h) {
    if (w == width && h == height) return true;
    slots = {};
    width = height = 0;
    auto& d = *device.d3d.Get();
    D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_TEXTURE2D_DESC half = desc;
    half.Width /= 2;
    half.Height /= 2;
    half.Format = DXGI_FORMAT_R8G8_UNORM;
    HRESULT hr = d.CreateTexture2D(&desc, nullptr, luma.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = d.CreateTexture2D(&half, nullptr, chroma.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = d.CreateRenderTargetView(luma.Get(), nullptr, lumaTarget.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = d.CreateRenderTargetView(chroma.Get(), nullptr, chromaTarget.ReleaseAndGetAddressOf());
    for (auto* t : {&desc, &half}) {
        t->Usage = D3D11_USAGE_STAGING;
        t->BindFlags = 0;
        t->CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    }
    for (auto& s : slots) {
        if (SUCCEEDED(hr)) hr = d.CreateTexture2D(&desc, nullptr, &s.luma);
        if (SUCCEEDED(hr)) hr = d.CreateTexture2D(&half, nullptr, &s.chroma);
    }
    if (FAILED(hr)) return false;
    width = w;
    height = h;
    return true;
}

void Pictures::take(const VideoFrame& v, const std::string& path, double seconds) {
    if (!wanted || !v.luma || v.width < 2 || v.height < 2) return;
    const bool other = path != lastPath || v.index < lastIndex || (v.index == lastIndex && v.time != lastTime);
    if (!other && (v.index == lastIndex || (lastIndex >= 0 && seconds - last < apart))) return;
    const int w = std::max(2, std::min({wanted, v.width, WIDEST}) & ~1);
    const int h = std::max(2, (int)std::lround((double)w * v.height / v.width / 2) * 2);
    if (!resize(w, h)) return;
    Slot& slot = slots[next];
    if (slot.used) return; // the graphics card is behind; the next frame will do

    D3D11_TEXTURE2D_DESC size;
    v.nv12->GetDesc(&size);
    Constants k;
    colourMatrix(v, k.rgb);
    k.used[0] = (float)v.width / size.Width;
    k.used[1] = (float)v.height / size.Height;
    k.lumaTexel[0] = 1.f / size.Width;
    k.lumaTexel[1] = 1.f / size.Height;
    {
        ContextLock g(device);
        auto& c = *device.ctx.Get();
        c.UpdateSubresource(constants.Get(), 0, nullptr, &k, 0, 0);
        c.IASetInputLayout(nullptr);
        c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c.VSSetShader(vertex.Get(), nullptr, 0);
        c.PSSetSamplers(0, 1, sampler.GetAddressOf());
        c.PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        c.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ID3D11ShaderResourceView* planes[] = {v.luma.Get(), v.chroma.Get()};
        const struct { ID3D11RenderTargetView* target; ID3D11PixelShader* pixel; int part; } steps[] = {{lumaTarget.Get(), lumaPixel.Get(), 1}, {chromaTarget.Get(), chromaPixel.Get(), 2}};
        for (auto& s : steps) {
            c.OMSetRenderTargets(1, &s.target, nullptr);
            c.PSSetShaderResources(0, 2, planes);
            const D3D11_VIEWPORT view{0, 0, (float)(w / s.part), (float)(h / s.part), 0, 1};
            c.RSSetViewports(1, &view);
            c.PSSetShader(s.pixel, nullptr, 0);
            c.Draw(3, 0);
        }
        ID3D11ShaderResourceView* none[2] = {};
        c.PSSetShaderResources(0, 2, none);
        ID3D11RenderTargetView* noTarget = nullptr;
        c.OMSetRenderTargets(1, &noTarget, nullptr);
        c.CopyResource(slot.luma.Get(), luma.Get());
        c.CopyResource(slot.chroma.Get(), chroma.Get());
        c.Flush();
    }
    slot.used = true;
    slot.picture = {path, w, h, {}};
    next = (next + 1) % slots.size();
    last = seconds;
    lastIndex = v.index;
    lastTime = v.time;
    lastPath = path;
}

std::optional<Picture> Pictures::ready() {
    std::optional<Picture> newest;
    // the oldest is the one that would be filled next
    for (size_t i = 0; i < slots.size(); i++) {
        Slot& s = slots[(next + i) % slots.size()];
        if (!s.used) continue;
        ContextLock g(device);
        auto& c = *device.ctx.Get();
        D3D11_MAPPED_SUBRESOURCE y{}, uv{};
        // the colour plane was copied last, so with it the other one is there too
        if (c.Map(s.chroma.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &uv) != S_OK) break;
        if (c.Map(s.luma.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &y) != S_OK) {
            c.Unmap(s.chroma.Get(), 0);
            break;
        }
        Picture p = std::move(s.picture);
        p.nv12.resize((size_t)p.width * p.height * 3 / 2);
        uint8_t* to = p.nv12.data();
        for (int row = 0; row < p.height; row++, to += p.width) std::memcpy(to, (const uint8_t*)y.pData + (size_t)row * y.RowPitch, p.width);
        for (int row = 0; row < p.height / 2; row++, to += p.width) std::memcpy(to, (const uint8_t*)uv.pData + (size_t)row * uv.RowPitch, p.width);
        c.Unmap(s.luma.Get(), 0);
        c.Unmap(s.chroma.Get(), 0);
        s.used = false;
        newest = std::move(p);
    }
    return newest;
}
