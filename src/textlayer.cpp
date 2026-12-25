#include "textlayer.h"

bool TextLayer::take(DWORD senderPid, uint64_t handle, int64_t seq, std::string& error) {
    HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, senderPid);
    if (!process) return error = "cannot reach the sender: " + hresultText(HRESULT_FROM_WIN32(GetLastError())), false;
    HANDLE mine = nullptr;
    const BOOL copied = DuplicateHandle(process, (HANDLE)(uintptr_t)handle, GetCurrentProcess(), &mine, 0, FALSE, DUPLICATE_SAME_ACCESS);
    const DWORD code = GetLastError();
    CloseHandle(process);
    if (!copied) return error = "the picture's handle is not valid: " + hresultText(HRESULT_FROM_WIN32(code)), false;

    ComPtr<ID3D11Texture2D> source;
    HRESULT hr = device.d3d->OpenSharedResource1(mine, IID_PPV_ARGS(&source));
    if (hr == E_INVALIDARG) { // what Direct3D answers for a texture of another card
        if (!across) across = std::make_unique<Across>(device);
        across->take(mine, seq);
        return true;
    }
    CloseHandle(mine);
    if (FAILED(hr)) return error = "cannot open the picture: " + hresultText(hr), false;
    return copy(source, seq, false, error);
}

bool TextLayer::copy(ComPtr<ID3D11Texture2D> source, int64_t seq, bool brought, std::string& error) {
    HRESULT hr = S_OK;
    D3D11_TEXTURE2D_DESC from, have{};
    source->GetDesc(&from);
    if (texture) texture->GetDesc(&have);
    if (have.Width != from.Width || have.Height != from.Height || have.Format != from.Format) {
        D3D11_TEXTURE2D_DESC desc{from.Width, from.Height, 1, 1, from.Format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        ComPtr<ID3D11Texture2D> t;
        ComPtr<ID3D11ShaderResourceView> v;
        hr = device.d3d->CreateTexture2D(&desc, nullptr, &t);
        if (SUCCEEDED(hr)) hr = device.d3d->CreateShaderResourceView(t.Get(), nullptr, &v);
        if (FAILED(hr)) return error = "no memory for the text: " + hresultText(hr), false;
        texture = t;
        shown = v;
    }

    ComPtr<IDXGIKeyedMutex> mutex;
    source.As(&mutex);
    if (mutex && mutex->AcquireSync(0, 100) != S_OK) return error = "the picture is still in use", false;
    Pending p{seq, nullptr, source, brought};
    D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
    device.d3d->CreateQuery(&q, &p.done);
    {
        ContextLock g(device);
        device.ctx->CopySubresourceRegion(texture.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);
        device.ctx->End(p.done.Get());
        device.ctx->Flush();
    }
    if (mutex) mutex->ReleaseSync(0);
    pending.push_back(std::move(p));
    return true;
}

std::vector<TextLayer::Done> TextLayer::finished() {
    std::vector<Done> out;
    while (auto a = across ? across->next() : std::nullopt)
        if (!a->error.empty() || !copy(a->here, a->seq, true, a->error)) out.push_back({a->seq, a->error});
    ContextLock g(device);
    while (!pending.empty() && device.ctx->GetData(pending.front().done.Get(), nullptr, 0, 0) == S_OK) {
        out.push_back({pending.front().seq, ""});
        if (pending.front().brought) across->giveBack(std::move(pending.front().source));
        pending.erase(pending.begin());
    }
    return out;
}
