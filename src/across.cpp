#include "across.h"
#include <algorithm>
#include <cstring>

Across::Across(Device& d) : here(d), thread([this] { run(); }) {}

Across::~Across() {
    {
        std::lock_guard g(m);
        ending = true;
    }
    news.notify_one();
    thread.join();
    for (const Job& j : jobs) CloseHandle(j.picture);
}

void Across::take(HANDLE picture, int64_t seq) {
    {
        std::lock_guard g(m);
        jobs.push_back({picture, seq});
    }
    news.notify_one();
}

std::optional<Across::Arrived> Across::next() {
    std::lock_guard g(m);
    if (arrived.empty()) return {};
    Arrived a = std::move(arrived.front());
    arrived.pop_front();
    return a;
}

void Across::giveBack(ComPtr<ID3D11Texture2D> picture) {
    std::lock_guard g(m);
    if (free.size() < 3) free.push_back(std::move(picture));
}

void Across::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock g(m);
            news.wait(g, [this] { return ending || !jobs.empty(); });
            if (ending) return;
            job = jobs.front();
            jobs.pop_front();
        }
        Arrived a{job.seq};
        a.error = bring(job.picture, a.here);
        CloseHandle(job.picture);
        std::lock_guard g(m);
        arrived.push_back(std::move(a));
    }
}

// on the card that has it; mostly the same one as the last time
ComPtr<ID3D11Texture2D> Across::open(HANDLE picture) {
    ComPtr<ID3D11Texture2D> t;
    if (there && SUCCEEDED(there->d3d->OpenSharedResource1(picture, IID_PPV_ARGS(&t)))) return t;
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> item;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, item.ReleaseAndGetAddressOf()) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 desc;
        if (FAILED(item->GetDesc1(&desc)) || (desc.AdapterLuid.LowPart == here.luid.LowPart && desc.AdapterLuid.HighPart == here.luid.HighPart)) continue;
        std::string ignored;
        auto d = Device::createOn(item.Get(), ignored);
        if (!d || FAILED(d->d3d->OpenSharedResource1(picture, IID_PPV_ARGS(&t)))) continue;
        readable.Reset();
        there = std::move(d);
        return t;
    }
    return nullptr;
}

// a texture on our card that the processor can fill
ComPtr<ID3D11Texture2D> Across::space(const D3D11_TEXTURE2D_DESC& like) {
    {
        std::lock_guard g(m);
        while (!free.empty()) {
            ComPtr<ID3D11Texture2D> t = std::move(free.back());
            free.pop_back();
            D3D11_TEXTURE2D_DESC have;
            t->GetDesc(&have);
            if (have.Width == like.Width && have.Height == like.Height && have.Format == like.Format) return t;
        }
    }
    const D3D11_TEXTURE2D_DESC desc{like.Width, like.Height, 1, 1, like.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, 0};
    ComPtr<ID3D11Texture2D> t;
    here.d3d->CreateTexture2D(&desc, nullptr, &t);
    return t;
}

std::string Across::bring(HANDLE picture, ComPtr<ID3D11Texture2D>& result) {
    ComPtr<ID3D11Texture2D> source = open(picture);
    if (!source) return "other-gpu";
    D3D11_TEXTURE2D_DESC from, have{};
    source->GetDesc(&from);
    if (from.Format != DXGI_FORMAT_B8G8R8A8_UNORM && from.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return "the picture has an unknown format";
    if (readable) readable->GetDesc(&have);
    if (have.Width != from.Width || have.Height != from.Height || have.Format != from.Format) {
        const D3D11_TEXTURE2D_DESC desc{from.Width, from.Height, 1, 1, from.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        const HRESULT hr = there->d3d->CreateTexture2D(&desc, nullptr, readable.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return "no memory for the text: " + hresultText(hr);
    }
    ComPtr<IDXGIKeyedMutex> mutex;
    source.As(&mutex);
    if (mutex && mutex->AcquireSync(0, 100) != S_OK) return "the picture is still in use";
    there->ctx->CopySubresourceRegion(readable.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);
    if (mutex) mutex->ReleaseSync(0);
    D3D11_MAPPED_SUBRESOURCE a{}, b{};
    HRESULT hr = there->ctx->Map(readable.Get(), 0, D3D11_MAP_READ, 0, &a); // waits until it is copied
    if (FAILED(hr)) return there.reset(), readable.Reset(), "cannot read the picture: " + hresultText(hr);
    ComPtr<ID3D11Texture2D> t = space(from);
    hr = E_OUTOFMEMORY;
    if (t) {
        ContextLock g(here);
        hr = here.ctx->Map(t.Get(), 0, D3D11_MAP_WRITE, 0, &b);
    }
    if (SUCCEEDED(hr)) {
        // our card is free for others meanwhile
        const size_t line = std::min<size_t>({(size_t)from.Width * 4, a.RowPitch, b.RowPitch});
        for (UINT y = 0; y < from.Height; y++) std::memcpy((char*)b.pData + (size_t)y * b.RowPitch, (const char*)a.pData + (size_t)y * a.RowPitch, line);
        ContextLock g(here);
        here.ctx->Unmap(t.Get(), 0);
    }
    there->ctx->Unmap(readable.Get(), 0);
    if (FAILED(hr)) return "no memory for the text: " + hresultText(hr);
    result = std::move(t);
    return "";
}
