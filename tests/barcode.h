#pragma once
#include "../src/decoder.h"
#include "check.h"

// The clips carry their frame number as a barcode: 40 blocks across, block 1 white, blocks 2 to 13 the bits.
inline int readBarcode(Device& d, const VideoFrame& f, ComPtr<ID3D11Texture2D>& staging) {
    D3D11_TEXTURE2D_DESC desc;
    f.nv12->GetDesc(&desc);
    if (!staging) {
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(d.d3d->CreateTexture2D(&desc, nullptr, &staging)), "no staging texture");
        if (!staging) return -3;
    }
    const int block = f.width / 40;
    ContextLock g(d);
    D3D11_BOX box{0, (UINT)block & ~1u, 0, (UINT)block * 14, ((UINT)block & ~1u) + 2, 1};
    d.ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, f.nv12.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(d.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return -2;
    auto* row = (const uint8_t*)map.pData;
    int value = 0;
    if (row[block] < 180) value = -1;
    for (int k = 0; value >= 0 && k < 12; k++)
        if (row[block * (k + 2)] > 128) value |= 1 << k;
    d.ctx->Unmap(staging.Get(), 0);
    return value;
}
