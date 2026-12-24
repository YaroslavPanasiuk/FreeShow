#include "frames.h"
#include "shader_packed.h"
#include "shader_vertex.h"
#include <cstring>
#include <json.hpp>
#include <random>
#include <timeapi.h>

using nlohmann::json;

std::unique_ptr<Frames> Frames::create(Device& device, const StreamMsg& s, Tell tell, std::string& error) {
    std::unique_ptr<Frames> f(new Frames(device, s, std::move(tell)));
    auto& d = *device.d3d.Get();
    D3D11_TEXTURE2D_DESC t{(UINT)s.width / 2, (UINT)s.height, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    HRESULT hr = d.CreateTexture2D(&t, nullptr, &f->packed);
    if (SUCCEEDED(hr)) hr = d.CreateRenderTargetView(f->packed.Get(), nullptr, &f->target);
    t.Usage = D3D11_USAGE_STAGING;
    t.BindFlags = 0;
    t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& slot : f->slots)
        if (SUCCEEDED(hr)) hr = d.CreateTexture2D(&t, nullptr, &slot.staging);
    if (SUCCEEDED(hr)) hr = d.CreateVertexShader(shader_vertex, sizeof shader_vertex, nullptr, &f->vertex);
    if (SUCCEEDED(hr)) hr = d.CreatePixelShader(shader_packed, sizeof shader_packed, nullptr, &f->pixel);
    D3D11_SAMPLER_DESC smooth{};
    smooth.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smooth.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = d.CreateSamplerState(&smooth, &f->sampler);
    D3D11_BUFFER_DESC c{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (SUCCEEDED(hr)) hr = d.CreateBuffer(&c, nullptr, &f->constants);
    if (FAILED(hr)) return error = "the pictures for sending could not start: " + hresultText(hr), nullptr;

    // a new name each time: a reader may still hold the memory of an earlier stream
    std::random_device random;
    char text[64];
    std::snprintf(text, sizeof text, "fsengine-%lx-%08x%08x", GetCurrentProcessId(), random(), random());
    f->name = text;
    f->slotBytes = (size_t)s.width * 2 * s.height;
    const uint64_t bytes = f->slotBytes * SLOTS;
    f->mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, (DWORD)(bytes >> 32), (DWORD)bytes, wide(f->name).c_str());
    if (f->mapping) f->memory = (uint8_t*)MapViewOfFile(f->mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
    if (!f->memory) return error = "no shared memory: " + hresultText(HRESULT_FROM_WIN32(GetLastError())), nullptr;
    f->thread = std::thread([p = f.get()] { p->run(); });
    return f;
}

Frames::~Frames() {
    {
        std::lock_guard g(m);
        ending = true;
    }
    news.notify_one();
    if (thread.joinable()) thread.join();
    if (memory) UnmapViewOfFile(memory);
    if (mapping) CloseHandle(mapping);
}

std::string Frames::announcement(double fps) const {
    return json{{"type", "frames"}, {"id", stream.id}, {"memory", name}, {"slotBytes", slotBytes}, {"slots", SLOTS}, {"width", stream.width}, {"height", stream.height}, {"fps", fps}}.dump();
}

bool Frames::take(ID3D11Texture2D* picture) {
    int place = -1;
    {
        std::lock_guard g(m);
        for (int i = 0; i < SLOTS && place < 0; i++)
            if (slots[i].state == FREE) place = i;
    }
    ComPtr<ID3D11ShaderResourceView> view;
    if (place < 0 || FAILED(device.d3d->CreateShaderResourceView(picture, nullptr, &view))) return leftOut++, false;

    D3D11_TEXTURE2D_DESC from;
    picture->GetDesc(&from);
    const float scale[4] = {(float)from.Width / stream.width, (float)from.Height / stream.height};
    {
        ContextLock g(device);
        auto& c = *device.ctx.Get();
        c.UpdateSubresource(constants.Get(), 0, nullptr, scale, 0, 0);
        c.OMSetRenderTargets(1, target.GetAddressOf(), nullptr); // before it is read, so it is no target any more
        c.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        const D3D11_VIEWPORT area{0, 0, stream.width / 2.f, (float)stream.height, 0, 1};
        c.RSSetViewports(1, &area);
        c.IASetInputLayout(nullptr);
        c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c.VSSetShader(vertex.Get(), nullptr, 0);
        c.PSSetShader(pixel.Get(), nullptr, 0);
        c.PSSetSamplers(0, 1, sampler.GetAddressOf());
        c.PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        c.PSSetShaderResources(3, 1, view.GetAddressOf());
        c.Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        c.PSSetShaderResources(3, 1, &none);
        ID3D11RenderTargetView* noTarget = nullptr;
        c.OMSetRenderTargets(1, &noTarget, nullptr);
        c.CopyResource(slots[place].staging.Get(), packed.Get());
        c.Flush();
    }
    {
        std::lock_guard g(m);
        slots[place].state = WAITING;
        waiting.push_back(place);
    }
    news.notify_one();
    return true;
}

void Frames::done(int slot) {
    if (slot < 0 || slot >= SLOTS) return;
    std::lock_guard g(m);
    if (slots[slot].state == GIVEN) slots[slot].state = FREE;
}

void Frames::allDone() {
    for (int i = 0; i < SLOTS; i++) done(i);
}

void Frames::run() {
    timeBeginPeriod(1); // otherwise a short sleep takes up to 16 ms
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    for (;;) {
        int place;
        {
            std::unique_lock g(m);
            news.wait(g, [this] { return ending || !waiting.empty(); });
            if (ending) break;
            place = waiting.front();
        }
        auto* staging = slots[place].staging.Get();
        D3D11_MAPPED_SUBRESOURCE from{};
        HRESULT hr;
        {
            ContextLock g(device);
            hr = device.ctx->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &from);
        }
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
            Sleep(1);
            continue;
        }
        if (SUCCEEDED(hr)) {
            // the context is free meanwhile
            const size_t row = (size_t)stream.width * 2;
            uint8_t* to = memory + slotBytes * place;
            for (int y = 0; y < stream.height; y++) std::memcpy(to + row * y, (const uint8_t*)from.pData + (size_t)from.RowPitch * y, row);
            ContextLock g(device);
            device.ctx->Unmap(staging, 0);
        }
        {
            std::lock_guard g(m);
            waiting.pop_front();
            slots[place].state = SUCCEEDED(hr) ? GIVEN : FREE;
        }
        if (FAILED(hr)) {
            leftOut++;
            continue;
        }
        given++;
        tell(json{{"type", "frame"}, {"id", stream.id}, {"slot", place}, {"memory", name}}.dump());
    }
    timeEndPeriod(1);
}
