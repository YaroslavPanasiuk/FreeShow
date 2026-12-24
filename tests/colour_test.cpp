// colour_test <gpu> <folder with the test clips> <folder with the labelled clips>: compares the engine's colours with those ffmpeg calculates
#include "../src/renderer.h"
#include "check.h"
#include <cmath>
#include <vector>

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

static bool near3(std::array<int, 3> a, std::array<int, 3> b, int off) {
    for (int i = 0; i < 3; i++)
        if (std::abs(a[i] - b[i]) > off) return false;
    return true;
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    auto r = Renderer::create(*d, error);
    if (!r) return std::printf("%s\n", error.c_str()), 1;
    Target t(*d, 1920, 1080);

    r->draw(t.view.Get(), 1920, 1080, nullptr, nullptr, {10, 20, 30});
    CHECK(near3(t.at(*d, 960, 540), {10, 20, 30}, 0), "fill colour changed");

    const std::string clip = std::string(argv[2]) + "/h264_1080p50_A.mp4";
    std::vector<uint8_t> expected(1920 * 1080 * 3);
    FILE* p = _popen(("ffmpeg -v error -i \"" + clip + "\" -vf \"select=eq(n\\,100),scale=in_color_matrix=bt709:in_range=tv:out_range=pc:flags=accurate_rnd+full_chroma_int,format=rgb24\" -frames:v 1 -f rawvideo -").c_str(), "rb");
    size_t got = p ? fread(expected.data(), 1, expected.size(), p) : 0;
    if (p) _pclose(p);
    CHECK(got == expected.size(), "ffmpeg gave %zu bytes", got);

    auto dec = Decoder::open(*d, wide(clip), error);
    CHECK(dec, "%s", error.c_str());
    auto f = dec ? dec->waitFor(100, 5000) : nullptr;
    CHECK(f && f->index == 100, "frame 100 not decoded");
    if (f && got == expected.size()) {
        r->draw(t.view.Get(), 1920, 1080, f.get(), nullptr, {0, 0, 0});
        const int points[][2] = {{40, 400}, {180, 400}, {380, 400}, {600, 400}, {940, 300}, {1280, 400}, {1480, 400}, {1680, 400}, {1860, 400}, {815, 670}, {1050, 670}, {1270, 670}, {815, 740}, {1050, 740}, {1700, 950}, {72, 48}, {250, 24}};
        for (auto& q : points) {
            const uint8_t* e = &expected[(q[1] * 1920 + q[0]) * 3];
            auto a = t.at(*d, q[0], q[1]);
            CHECK(near3(a, {e[0], e[1], e[2]}, 4), "at %d,%d: engine %d %d %d, ffmpeg %d %d %d", q[0], q[1], a[0], a[1], a[2], e[0], e[1], e[2]);
        }
        // a 16:9 video in a 4:3 screen: bars in the fill colour
        r->draw(t.view.Get(), 1440, 1080, f.get(), nullptr, {10, 20, 30});
        CHECK(near3(t.at(*d, 720, 60), {10, 20, 30}, 0) && near3(t.at(*d, 720, 1020), {10, 20, 30}, 0), "no bars");
        CHECK(!near3(t.at(*d, 720, 300), {10, 20, 30}, 10), "no video between the bars");
    }
    // The same green under different labels; the expected values are what Chromium shows for these files.
    // A matrix label counts only together with primaries and transfer, otherwise the height decides.
    const struct { const char* name; std::array<int, 3> rgb; } labelled[] = {{"ntsc_1080", {0, 191, 0}}, {"all709_480", {0, 161, 0}}, {"m709_480", {0, 191, 0}}, {"base720", {0, 161, 0}}};
    for (auto& l : labelled) {
        auto c = Decoder::open(*d, wide(std::string(argv[3]) + "/" + l.name + ".mp4"), error);
        auto g = c ? c->waitFor(5, 5000) : nullptr;
        CHECK(g, "%s: %s", l.name, error.c_str());
        if (!g) continue;
        r->draw(t.view.Get(), 1920, 1080, g.get(), nullptr, {0, 0, 0});
        auto a = t.at(*d, 960, 540);
        CHECK(near3(a, l.rgb, 4), "%s: engine %d %d %d, Chromium %d %d %d", l.name, a[0], a[1], a[2], l.rgb[0], l.rgb[1], l.rgb[2]);
    }
    std::printf(failures ? "colour: %d failures\n" : "colour: all passed\n", failures);
    return failures ? 1 : 0;
}
