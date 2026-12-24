// text_test <gpu>: hands the engine a shared picture the way Electron does
#include "../src/renderer.h"
#include "../src/textlayer.h"
#include "check.h"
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
    std::vector<int64_t> done;
    for (int i = 0; i < 200 && done.empty(); i++, Sleep(5)) done = text.finished();
    CHECK(done.size() == 1 && done[0] == 7, "the copy was not reported");
    CHECK(text.view(), "no text to draw");

    D3D11_TEXTURE2D_DESC desc{64, 64, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> view;
    engine->d3d->CreateTexture2D(&desc, nullptr, &target);
    engine->d3d->CreateRenderTargetView(target.Get(), nullptr, &view);
    renderer->draw(view.Get(), 64, 64, nullptr, text.view(), {0, 0, 200});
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

    if (auto other = Device::create(std::string(argv[1]) == "nvidia" ? "intel" : "nvidia", error)) {
        ComPtr<ID3D11Texture2D> far_;
        HANDLE f = sharedPicture(*other, 64, 0xffffffff, far_);
        CHECK(!text.take(GetCurrentProcessId(), (uint64_t)(uintptr_t)f, 10, error) && error == "other-gpu", "other card: %s", error.c_str());
        CHECK(text.view(), "the last text must stay");
    } else std::printf("  only one graphics card: other-gpu not tested\n");
    std::printf(failures ? "text: %d failures\n" : "text: all passed\n", failures);
    return failures ? 1 : 0;
}
