#pragma once
#include "../src/device.h"
#include <algorithm>
#include <array>
#include <cmath>

// A picture to draw into and read back.
struct Target {
    ComPtr<ID3D11Texture2D> texture, staging;
    ComPtr<ID3D11RenderTargetView> view;
    Target(Device& d, UINT w, UINT h) {
        D3D11_TEXTURE2D_DESC desc{w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        d.d3d->CreateTexture2D(&desc, nullptr, &texture);
        d.d3d->CreateRenderTargetView(texture.Get(), nullptr, &view);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.d3d->CreateTexture2D(&desc, nullptr, &staging);
    }
    // the mean of a square of pixels that starts here
    std::array<int, 3> mean(Device& d, int x, int y, int size) {
        std::array<int, 3> sum{};
        for (int i = 0; i < size * size; i++) {
            auto one = at(d, x + i % size, y + i / size);
            for (int k = 0; k < 3; k++) sum[k] += one[k];
        }
        for (int& v : sum) v = (int)std::lround((double)v / (size * size));
        return sum;
    }
    std::array<int, 3> at(Device& d, int x, int y) {
        ContextLock g(d);
        d.ctx->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        d.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m);
        auto* p = (const uint8_t*)m.pData + y * m.RowPitch + x * 4;
        std::array<int, 3> rgb{p[2], p[1], p[0]};
        d.ctx->Unmap(staging.Get(), 0);
        return rgb;
    }
};

inline bool near3(std::array<int, 3> a, std::array<int, 3> b, int off) {
    for (int i = 0; i < 3; i++)
        if (std::abs(a[i] - b[i]) > off) return false;
    return true;
}
