// The page may be drawn on another graphics card than the one Windows gives by default (a laptop with two of
// them, Chromium started with --force_high_performance_gpu). Its pictures have to arrive all the same.
// Usage: other_card <vendor id in hex: 10de, 8086, 1002>. Includes the addon's own code, like on12_harness.
#include "../src/readback_win.cc"
#include <dxgi1_6.h>
#include <string>

using namespace osrcap;

static int failures = 0;
#define CHECK(ok, ...) \
    if (!(ok)) failures++, std::printf("FAIL line %d: " #ok " | ", __LINE__), std::printf(__VA_ARGS__), std::printf("\n")

struct Page {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    ComPtr<ID3D11Texture2D> picture(uint32_t size, uint32_t colour, HANDLE& handle) {
        std::vector<uint32_t> pixels((size_t)size * size, colour);
        D3D11_TEXTURE2D_DESC d{size, size, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0,
                               D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE};
        ComPtr<ID3D11Texture2D> t;
        ComPtr<IDXGIResource1> r;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &t)) || FAILED(t.As(&r)) || FAILED(r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &handle))) return nullptr;
        context->UpdateSubresource(t.Get(), 0, nullptr, pixels.data(), size * 4, 0);
        ComPtr<ID3D11Query> q;
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
        device->CreateQuery(&qd, &q);
        context->End(q.Get());
        while (context->GetData(q.Get(), nullptr, 0, 0) == S_FALSE) Sleep(1);
        return t;
    }
};

int main(int argc, char** argv) {
    const UINT vendor = argc > 1 ? (UINT)std::stoul(argv[1], nullptr, 16) : 0x10de;
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    Page page;
    for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        adapter->GetDesc1(&d);
        if (d.VendorId != vendor) continue;
        std::printf("the page is on %ls, number %u\n", d.Description, i);
        D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &page.device, nullptr, &page.context);
        break;
    }
    if (!page.device) return std::printf("no such card, not tested\n"), 0;

    // several outputs at once, as FreeShow reads them
    std::vector<std::thread> threads;
    std::mutex m;
    for (int t = 0; t < 4; t++) threads.emplace_back([&, t] {
        for (uint32_t i = 0; i < 20; i++) {
            const uint32_t colour = 0xff000000 | (t * 50 + 10) << 16 | (i * 10 + 5) << 8 | 77;
            HANDLE h = nullptr;
            ComPtr<ID3D11Texture2D> tex;
            {
                std::lock_guard<std::mutex> g(m);
                tex = page.picture(640, colour, h);
            }
            std::vector<uint8_t> out;
            std::string err;
            const bool ok = tex && ReadbackHandle((uintptr_t)h, 640, 640, 0, out, err);
            const uint32_t got = ok ? ((const uint32_t*)out.data())[320 * 640 + 320] : 0;
            CloseHandle(h);
            std::lock_guard<std::mutex> g(m);
            CHECK(ok, "output %d picture %u: %s", t, i, err.c_str());
            if (ok) CHECK(got == colour, "output %d picture %u: %08x, not %08x", t, i, got, colour);
            if (!ok) return;
        }
    });
    for (auto& t : threads) t.join();
    std::printf("read back with %s\n", ReadbackBackend());
    if (!std::getenv("FS_READBACK")) CHECK(std::string(ReadbackBackend()) == "d3d11on12", "the slower way");

    // a picture that is gone is an error, and not a search through the cards every time
    std::vector<uint8_t> out;
    std::string err;
    const auto from = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) CHECK(!ReadbackHandle(0x7ffc, 640, 640, 0, out, err), "a handle that does not exist");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    CHECK(ms < 1000, "%.0f ms for 20 broken handles", ms);
    std::printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures != 0;
}
