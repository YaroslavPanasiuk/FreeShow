// text_test <gpu>: hands the engine a shared picture the way Electron does
#include "../src/renderer.h"
#include "../src/textlayer.h"
#include "check.h"
#include <algorithm>
#include <chrono>
#include <cmath>

static HANDLE sharedPicture(Device& d, UINT size, uint32_t bgra, ComPtr<ID3D11Texture2D>& keep) {
    std::vector<uint32_t> pixels(size * size, bgra);
    D3D11_SUBRESOURCE_DATA data{pixels.data(), size * 4, 0};
    D3D11_TEXTURE2D_DESC desc{size, size, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
    HRESULT hr = d.d3d->CreateTexture2D(&desc, &data, &keep);
    CHECK(SUCCEEDED(hr), "shared texture: %s", hresultText(hr).c_str());
    d.ctx->Flush();
    ComPtr<IDXGIResource1> r;
    HANDLE h = nullptr;
    if (keep && SUCCEEDED(keep.As(&r))) r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &h);
    return h;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::string error;
    auto engine = Device::create(argv[1], error), chromium = Device::create(argv[1], error);
    if (!engine || !chromium) return std::printf("%s\n", error.c_str()), 1;
    auto renderer = Renderer::create(*engine, error);
    TextLayer text(*engine);

    // half-transparent white, colours already multiplied by the opacity
    ComPtr<ID3D11Texture2D> keep;
    HANDLE h = sharedPicture(*chromium, 64, 0x80808080, keep);
    CHECK(text.take(GetCurrentProcessId(), (uint64_t)(uintptr_t)h, 7, error), "%s", error.c_str());
    std::vector<TextLayer::Done> done;
    for (int i = 0; i < 200 && done.empty(); i++, Sleep(5)) done = text.finished();
    CHECK(done.size() == 1 && done[0].seq == 7 && done[0].error.empty(), "the copy was not reported");
    CHECK(text.view(), "no text to draw");

    D3D11_TEXTURE2D_DESC desc{64, 64, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> view;
    engine->d3d->CreateTexture2D(&desc, nullptr, &target);
    engine->d3d->CreateRenderTargetView(target.Get(), nullptr, &view);
    renderer->draw(view.Get(), 64, 64, {}, text.view(), {0, 0, 200});
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    engine->d3d->CreateTexture2D(&desc, nullptr, &staging);
    engine->ctx->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    engine->ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m);
    auto* p = (const uint8_t*)m.pData + 32 * m.RowPitch + 32 * 4;
    CHECK(std::abs(p[2] - 128) <= 2 && std::abs(p[1] - 128) <= 2 && std::abs(p[0] - 228) <= 2, "blend gives %d %d %d", p[2], p[1], p[0]);

    CHECK(!text.take(GetCurrentProcessId(), 0xdeadbee0, 8, error) && error.find("not valid") != std::string::npos, "bad handle: %s", error.c_str());
    CHECK(!text.take(4, 1234, 9, error) && error.find("cannot reach") != std::string::npos, "foreign process: %s", error.c_str());

    // FreeShow draws on the other card, and the engine on the one of the screen
    if (auto other = Device::create(std::string(argv[1]) == "nvidia" ? "intel" : "nvidia", error)) {
        const auto pixel = [&] {
            renderer->draw(view.Get(), 64, 64, {}, text.view(), {0, 0, 0});
            engine->ctx->CopyResource(staging.Get(), target.Get());
            D3D11_MAPPED_SUBRESOURCE q{};
            engine->ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &q);
            const uint32_t v = *(const uint32_t*)((const uint8_t*)q.pData + 32 * q.RowPitch + 32 * 4) & 0xffffff;
            engine->ctx->Unmap(staging.Get(), 0);
            return v;
        };
        engine->ctx->Unmap(staging.Get(), 0);
        // as large as a 4K screen; the first one also starts the other card
        const uint32_t colours[] = {0xff102030, 0xff405060, 0xff708090, 0xffa0b0c0};
        for (int i = 0; i < 4; i++) {
            ComPtr<ID3D11Texture2D> far_;
            HANDLE f = sharedPicture(*other, 3840, colours[i], far_);
            const auto from = std::chrono::steady_clock::now();
            const auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); };
            CHECK(text.take(GetCurrentProcessId(), (uint64_t)(uintptr_t)f, 20 + i, error), "other card: %s", error.c_str());
            const double held = ms();
            done.clear();
            double longest = 0;
            while (done.empty() && ms() < 3000) {
                const double t = ms();
                done = text.finished();
                longest = std::max(longest, ms() - t);
                Sleep(1);
            }
            std::printf("  from the other card: %.0f ms, drawing waits %.1f ms\n", ms(), std::max(held, longest));
            CHECK(done.size() == 1 && done[0].seq == 20 + i && done[0].error.empty(), "%zu %s", done.size(), done.empty() ? "" : done[0].error.c_str());
            CHECK(std::max(held, longest) < 8, "drawing waited %.1f ms", std::max(held, longest));
            CHECK(pixel() == (colours[i] & 0xffffff), "picture %d: %06x", i, pixel());
        }
    } else std::printf("  only one graphics card: the other one is not tested\n");
    std::printf(failures ? "text: %d failures\n" : "text: all passed\n", failures);
    return failures ? 1 : 0;
}
